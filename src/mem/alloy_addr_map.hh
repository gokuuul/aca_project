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
 * Address mapping and row layout of the Alloy Cache (Qureshi and Loh,
 * MICRO 2012) on the Table III HBM3 DRAM cache.
 *
 * Organisation (Alloy Sec. 4.1, Fig. 5): direct-mapped; each set is one
 * TAD (tag and data): an 8 B tag word followed by the 64 B line, 72 B.
 * An HBM3 row is 1 KiB, so it holds 14 TADs (1008 B; the paper has 28 in
 * a 2 KiB row); bytes 1008..1023 are unused.
 *
 * Index (Alloy Sec. 4.1: a non-power-of-two number of sets, so modulo
 * indexing and full tags), on the manager's LOCAL line address (the
 * channel interleave bits PA[13:12] already removed):
 *   set  = line % S,  tag = line / S,      S = 14 x row ids
 *   row id = set / 14,  slot = set % 14
 *
 * Row placement (assumption): consecutive row ids go to alternating
 * pseudo-channels, then bank groups, then banks, then DRAM rows:
 *   pc = id % 2, bg = (id / 2) % 4, bank = (id / 8) % 4, row = id / 32
 * so physically adjacent rows (same bank, DRAM row +- 1) are row ids
 * id +- 32.
 *
 * Bursts (Alloy Sec. 4.1 restricts transfers to bus-aligned units): an
 * HBM3 pseudo-channel moves 32 B per burst, and the aligned 32 B bursts
 * covering any 72 B TAD are always exactly three (96 B), since a TAD
 * starts at 0, 8, 16 or 24 bytes into its first burst.
 *
 * Device address. Each pseudo-channel has its own, non-interleaved
 * address range in the channel: pseudo-channel pc owns [pc x P, (pc + 1)
 * x P), P = cache bytes per pseudo-channel (not gem5's HBMCtrl split on
 * address bit 6, which would cut a 96 B TAD window in two). A TAD access
 * goes to the address of its burst window:
 *   device address   = pc x P + pc-local address
 *   pc-local address = (row * banks + bank * bank_groups + bg) * row_bytes
 *                      + window start
 * so gem5's standard RoRaBaCoCh decode finds the right bank group, bank
 * and row (gem5's bank number is bank * bank_groups + bg).
 *
 * Tag word (8 B, little-endian; layout is an assumption): bits [0, T) the
 * tag, bit T valid, bit T + 1 dirty, the rest stored as 0. T is the live
 * tag width by default, or a configured stored width (42 in Alloy Sec.
 * 4.1). The comparator checks the whole stored tag field.
 *
 * Plain C++ (no SimObject) so that it can be unit tested on its own.
 */

#ifndef __MEM_ALLOY_ADDR_MAP_HH__
#define __MEM_ALLOY_ADDR_MAP_HH__

#include <cstdint>
#include <string>
#include <vector>

#include "base/types.hh"

namespace gem5
{

namespace memory
{

/** Where a line goes in the Alloy Cache: its set and tag, and where that
 *  set's TAD lives in the DRAM. */
struct AlloyLocation
{
    uint64_t set = 0;       ///< set number in the channel, 0 .. S - 1
    uint64_t tag = 0;       ///< line / S
    uint64_t rowId = 0;     ///< set / TADs per row
    unsigned slot = 0;      ///< TAD slot in the row
    unsigned pc = 0;        ///< pseudo-channel
    unsigned bg = 0;        ///< bank group
    unsigned bank = 0;      ///< bank inside the bank group
    uint64_t row = 0;       ///< DRAM row in the bank

    bool sameSet(const AlloyLocation &o) const { return set == o.set; }
};

/** What one bit of a row holds (for the RowPress field map). */
enum class AlloyField
{
    TagLive,        ///< a tag bit that can be non-zero
    TagUnused,      ///< a stored tag bit above the live width
    Valid,
    Dirty,
    WordUnused,     ///< rest of the 8 B tag word
    Data,
    RowUnused       ///< bytes after the last TAD
};

const char *alloyFieldName(AlloyField f);

class AlloyAddrMap
{
  public:
    struct Params
    {
        unsigned lineBytes = 64;
        unsigned tagWordBytes = 8;
        unsigned rowBytes = 1024;
        unsigned burstBytes = 32;
        unsigned bankGroups = 4;
        unsigned banksPerGroup = 4;
        unsigned pseudoChannels = 2;
        uint64_t chanBytes = 256ULL << 20;  ///< cache bytes per channel
        uint64_t localBytes = 512ULL << 20; ///< manager's main memory slice
        unsigned tagBits = 0;               ///< stored width, 0 = live
    };

    explicit AlloyAddrMap(const Params &p);

    /** Set, tag and TAD location of the line holding local address addr. */
    AlloyLocation map(Addr local_addr) const;

    /** Location of set @p set (tag left 0). */
    AlloyLocation setLocation(uint64_t set) const;

    /** Local address of the line with this set and tag (rebuilds a
     *  victim's address; the manager adds the channel bits back). */
    Addr lineAddr(uint64_t set, uint64_t tag) const;

    /** Row id of DRAM coordinates (the inverse of the row placement). */
    uint64_t rowId(unsigned pc, unsigned bg, unsigned bank,
                   uint64_t row) const;

    /** Row ids physically next to @p row_id (same bank, row +- 1). */
    std::vector<uint64_t> neighbours(uint64_t row_id) const;

    /** Byte offset of TAD @p slot in its row. */
    unsigned tadOffset(unsigned slot) const { return slot * tadBytes(); }
    /** Byte offset in the row of the first burst covering TAD @p slot. */
    unsigned windowOffset(unsigned slot) const;
    /** Bytes moved per TAD access (3 bursts). */
    unsigned windowBytes() const { return windowBursts * p.burstBytes; }
    unsigned windowBurstCount() const { return windowBursts; }

    /** Address of the TAD's burst window in its pseudo-channel. */
    Addr pcLocalAddr(const AlloyLocation &loc) const;
    /** Byte address of the start of a row in its pseudo-channel. */
    Addr pcRowAddr(const AlloyLocation &loc) const;

    /** Cache bytes per pseudo-channel. */
    uint64_t pcBytes() const { return p.chanBytes / p.pseudoChannels; }
    /** Device address (in the channel) of the TAD's burst window: pseudo-
     *  channel pc owns [pc x pcBytes, (pc + 1) x pcBytes), so gem5's
     *  getCtrlAddr() gives the pseudo-channel-local address. */
    Addr deviceAddr(const AlloyLocation &loc) const;
    /** Set and DRAM coordinates of a device address (the inverse of
     *  deviceAddr, tag left 0); slot is tadsPerRow() if the address is no
     *  TAD's window start. */
    AlloyLocation decodeDevice(Addr dev_addr) const;

    /** Slot and field of bit @p bit of a row; slot is -1 for RowUnused. */
    AlloyField fieldOf(unsigned bit, int &slot) const;

    /** Tag word of (tag, valid, dirty), and back. */
    uint64_t encodeTagWord(uint64_t tag, bool valid, bool dirty) const;
    void decodeTagWord(uint64_t word, uint64_t &tag, bool &valid,
                       bool &dirty) const;

    unsigned lineBytes() const { return p.lineBytes; }
    unsigned tadBytes() const { return p.tagWordBytes + p.lineBytes; }
    unsigned tagWordBytes() const { return p.tagWordBytes; }
    unsigned rowBytes() const { return p.rowBytes; }
    unsigned tadsPerRow() const { return nTads; }
    unsigned tagBits() const { return storedTagBits; }
    unsigned liveTagBits() const { return nLiveTagBits; }
    uint64_t rowIds() const { return nRowIds; }
    uint64_t rowsPerBank() const { return nRows; }
    uint64_t sets() const { return nSets; }
    uint64_t localBytes() const { return p.localBytes; }
    unsigned bankGroups() const { return p.bankGroups; }
    unsigned banksPerGroup() const { return p.banksPerGroup; }
    unsigned pseudoChannels() const { return p.pseudoChannels; }

    /** One line describing the layout, for logs and tests. */
    std::string describe() const;

  private:
    const Params p;
    unsigned nTads;             ///< TADs per row (14)
    uint64_t nRowIds;           ///< rows in the channel
    uint64_t nRows;             ///< rows per bank
    uint64_t nSets;             ///< S
    unsigned nLiveTagBits;
    unsigned storedTagBits;
    unsigned windowBursts;      ///< bursts per TAD access (3)
};

} // namespace memory
} // namespace gem5

#endif // __MEM_ALLOY_ADDR_MAP_HH__
