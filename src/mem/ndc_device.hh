/*
 * Copyright (c) 2026 The Regents of the University of California
 * All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions are
 * met: redistributions of source code must retain the above copyright
 * notice, this list of conditions and the following disclaimer;
 * redistributions in binary form must reproduce the above copyright
 * notice, this list of conditions and the following disclaimer in the
 * documentation and/or other materials provided with the distribution;
 * neither the name of the copyright holders nor the names of its
 * contributors may be used to endorse or promote products derived from
 * this software without specific prior written permission.
 *
 * THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
 * "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
 * LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
 * A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 * OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 * SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 * LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 * DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 * THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 * (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 * OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
 */

/**
 * @file
 * The cache logic that NDC puts inside the DRAM: for ONE pseudo-channel,
 * the stored data and metadata of every set, the tag compare, the victim
 * choice and the victim buffers (NDC Sec. IV, NDC_TASK Sec. 4.2).
 *
 * Plain C++ with its own byte stores, so it can be unit tested on its own;
 * NDCDRAMInterface calls it when a column command issues (NDC_TASK
 * Sec. 7.2: decisions happen in DRAM issue order).
 *
 * Storage (NDC_TASK Sec. 7.1): real bytes.
 *   data      set_bytes per set: way w of set s at s * set_bytes + w * 64
 *             (the same layout as the device address inside the
 *             pseudo-channel, see NDCAddrMap)
 *   metadata  METADATA_BYTES_PER_WAY per way, after one another, per set
 *             at s * ways * 4 + w * 4 (the "MD-MAT" of the row):
 *               byte 0..1  tag (little endian, at most 16 bits)
 *               byte 2     bit 0 = V (valid), bit 1 = D (dirty)
 *               byte 3     unused
 * Every decision reads these bytes, so a flipped bit changes behaviour.
 */

#ifndef __MEM_NDC_DEVICE_HH__
#define __MEM_NDC_DEVICE_HH__

#include <cstdint>
#include <deque>
#include <functional>
#include <vector>

#include "mem/ndc_addr_map.hh"

namespace gem5
{

namespace memory
{

class NDCDevice
{
  public:
    static constexpr unsigned LINE = 64;
    static constexpr unsigned METADATA_BYTES_PER_WAY = 6;  // NDC paper: 6 B/way = 96 B/set

    /** pick(n) returns a uniformly random integer in [0, n). */
    using RandomPick = std::function<unsigned(unsigned)>;

    /** Result of an RD (tag check + read). */
    enum class ReadResult { Hit, VBHit, Miss };

    /** Result of a WR (write or fill). */
    enum class WriteResult { Hit, MissInvalid, MissClean, MissDirty };

    /** A dirty line moved to a victim buffer (NDC Sec. IV-C). */
    struct Victim
    {
        NDCLocation loc;            ///< its set and tag
        uint8_t data[LINE];
    };

    /** The device of pseudo-channel @p pc. */
    NDCDevice(const NDCAddrMap &map, unsigned pc, unsigned vb_entries,
              RandomPick pick);

    /**
     * RD with a tag (NDC Sec. IV-A). Compares with every way of the set
     * and with the victim buffer of the set's bank group; a hit in the set
     * wins (NDC_TASK Sec. 7.2). On a hit, copies the 64 B line to @p out.
     */
    ReadResult read(const NDCLocation &loc, uint8_t *out, int &way);

    /**
     * WR (CPU write with dirty = true, fill with dirty = false; NDC_TASK
     * Sec. 4.3). On a miss the target way is the first non-empty class of
     * invalid, clean, dirty ways, at random inside the class (NDC Sec.
     * IV-C). A dirty victim first moves to the victim buffer.
     * The caller must hold a credit for the bank group (the victim buffer
     * never overflows; a full buffer panics). On a clean or dirty eviction
     * @p victim_tag (if given) gets the evicted line's tag.
     */
    WriteResult write(const NDCLocation &loc, const uint8_t *in, bool dirty,
                      int &way, uint64_t *victim_tag = nullptr);

    /** RES: take the oldest victim of bank group bg's buffer. The line
     *  stays on an in-flight list (seen only by functional accesses and
     *  write-back, never by a tag compare) until delivered(). */
    bool rescue(unsigned bg, Victim &out);

    /** The manager has received the RES carrying this victim; @p out
     *  gets the in-flight copy (functional writes during the trip update
     *  it, not the packet). */
    void delivered(const NDCLocation &loc, uint8_t *out);
    unsigned inFlight() const { return rescued.size(); }

    unsigned vbOccupancy(unsigned bg) const { return vbs[bg].size(); }
    unsigned vbEntries() const { return vbSize; }

    // --- functional access (NDC_TASK Sec. 7.1), no state change ---------

    /** Newest copy of the line in this device: the set, then the victim
     *  buffer, then rescued victims still in flight. */
    bool functionalRead(const NDCLocation &loc, uint8_t *out) const;
    /** Update every copy of the line in this device (set, victim buffer,
     *  in flight); returns whether any copy was found. */
    bool functionalWrite(const NDCLocation &loc, const uint8_t *in,
                         unsigned offset, unsigned size);

    /** All dirty lines, oldest copies first (in flight, victim buffers,
     *  sets), so a caller that writes them in order keeps the newest:
     *  memWriteback(). */
    void forEachDirty(
        const std::function<void(const NDCLocation &, const uint8_t *)>
        &fn) const;
    /** Clear D of every way (after a write-back) and empty the victim
     *  buffers and the in-flight list. */
    void markAllClean();
    /** Clear V of every way: memInvalidate(). */
    void invalidateAll();

    // --- metadata and data locations (NDC_TASK Sec. 7.1) ----------------

    /** The stored bytes of one DRAM row of this pseudo-channel. */
    struct RowStorage
    {
        uint8_t *data;              ///< ways x 64 B of every set in the row
        uint64_t dataBytes;         ///< = the row size (1 KiB)
        uint8_t *metadata;          ///< 4 B per way: tag (16 bit LE), V|D
        uint64_t metadataBytes;     ///< = ways x halves x 4
    };

    /**
     * NDC_TASK Sec. 7.1: THE function that gives the data and metadata
     * bytes of any (bank group, bank in group, row) of this pseudo-channel
     * (the channel and pseudo-channel are the device instance). Every
     * decision reads these bytes, so a bit flipped through the returned
     * pointers (a later RowHammer/RowPress model) changes later hits,
     * misses, victims and data. NDC8: the row's two half-row sets are
     * adjacent, so both ranges stay contiguous. The per-way offsets below
     * index into the same storage.
     */
    RowStorage rowStorage(unsigned bg, unsigned bank, uint64_t row);

    /** Byte offset of way @p way of the set in the data store. */
    uint64_t dataOffset(const NDCLocation &loc, unsigned way) const;
    /** Byte offset of the metadata of way @p way of the set. */
    uint64_t metadataOffset(const NDCLocation &loc, unsigned way) const;

    uint8_t *dataStore() { return data.data(); }
    uint8_t *metadataStore() { return metadata.data(); }
    uint64_t dataBytes() const { return data.size(); }
    uint64_t metadataBytes() const { return metadata.size(); }

    // way metadata, read from / written to the stored bytes
    bool valid(const NDCLocation &loc, unsigned way) const;
    bool dirty(const NDCLocation &loc, unsigned way) const;
    uint64_t tag(const NDCLocation &loc, unsigned way) const;

    /** Victim choice among valid ways: Paper is NDC Sec. IV-C (clean
     *  before dirty, random inside the class) and the default; Random
     *  (ignores clean/dirty) and LRU are diagnostic-only variants
     *  (Phase 4-mini item 2). An invalid way is always taken first. */
    enum class Replacement { Paper, Random, LRU };
    void setReplacement(Replacement r);

    /** Diagnostic: the last write() evicted a clean line while the set
     *  still held dirty lines. */
    bool lastCleanVictimWithDirty = false;

    /** Diagnostic: element n = number of sets of this pseudo-channel that
     *  hold n valid lines. */
    std::vector<uint64_t> setOccupancy() const;

  private:
    /** LRU variant: mark the way as most recently used. */
    void touch(const NDCLocation &loc, unsigned way);
    void setMetadata(const NDCLocation &loc, unsigned way, uint64_t tag,
                     bool valid, bool dirty);
    int findWay(const NDCLocation &loc) const;
    /** Victim buffer entry holding this line, newest first, or -1. */
    int findInVB(const NDCLocation &loc) const;

    const NDCAddrMap &map;
    const unsigned pc;
    const unsigned vbSize;
    RandomPick pick;
    std::vector<uint8_t> data;
    std::vector<uint8_t> metadata;
    /** One victim buffer per bank group, oldest first. */
    std::vector<std::deque<Victim>> vbs;
    /** Rescued victims not yet received by the manager, oldest first. */
    std::deque<Victim> rescued;

    Replacement replacement = Replacement::Paper;
    /** LRU variant only: last use of each (set, way). */
    std::vector<uint64_t> lastUse;
    uint64_t useClock = 0;
};

} // namespace memory
} // namespace gem5

#endif // __MEM_NDC_DEVICE_HH__
