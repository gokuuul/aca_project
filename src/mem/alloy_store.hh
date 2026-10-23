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
 * The stored bytes of one Alloy Cache pseudo-channel: every DRAM row is
 * 1 KiB of real bytes holding 14 TADs (tag word + line, Alloy Sec. 4.1)
 * at the offsets AlloyAddrMap gives, in the order gem5 addresses the
 * pseudo-channel (pc-local address = row base + byte in the row).
 *
 * Every Alloy decision reads these bytes, so a bit flipped through
 * rowStorage() (the later RowPress model) changes later hits, misses,
 * victims and data. Kept outside the interface's AbstractMemory, which
 * stays null: its range is not in the system address map, which gem5's
 * PhysicalMemory cannot back (as NDC, assumption A3.5).
 *
 * Plain C++ (no SimObject) so that it can be unit tested on its own.
 */

#ifndef __MEM_ALLOY_STORE_HH__
#define __MEM_ALLOY_STORE_HH__

#include <cstdint>
#include <vector>

#include "mem/alloy_addr_map.hh"

namespace gem5
{

namespace memory
{

class AlloyStore
{
  public:
    /** One stored TAD, decoded. */
    struct Tad
    {
        uint64_t tag = 0;
        bool valid = false;
        bool dirty = false;
        const uint8_t *line = nullptr;  ///< the 64 B line, in the store
    };

    /** The stored bytes of one DRAM row. */
    struct RowStorage
    {
        uint8_t *bytes;         ///< the whole row, TADs at 72 B steps
        uint64_t size;          ///< the row size (1 KiB)
    };

    /** The store of pseudo-channel @p pc, all bytes 0 (every V = 0). */
    AlloyStore(const AlloyAddrMap &map, unsigned pc);

    /** The TAD of @p loc's set, as stored now. */
    Tad readTad(const AlloyLocation &loc) const;

    /** Write the TAD of @p loc's set: tag word (loc.tag, valid, dirty)
     *  and the 64 B @p line. Only the TAD's 72 B change; the neighbours
     *  that share its first and last bursts keep their bytes. */
    void writeTad(const AlloyLocation &loc, bool valid, bool dirty,
                  const uint8_t *line);

    /** Functional write of @p size bytes at @p offset into the line of
     *  @p loc's set, if its TAD holds that line (valid, tag = loc.tag);
     *  returns whether it did. */
    bool functionalWrite(const AlloyLocation &loc, unsigned offset,
                         unsigned size, const uint8_t *in);

    /** Rewrite only the tag word of @p loc's set, keeping its line
     *  (memWriteback marks lines clean, memInvalidate clears V). */
    void writeTagWord(const AlloyLocation &loc, uint64_t tag, bool valid,
                      bool dirty);

    /**
     * THE function that gives the stored bytes of a DRAM row of this
     * pseudo-channel, by (bank group, bank in group, row): a RowPress
     * model flips bits through it. Bit b of the row is bit b % 8 of byte
     * b / 8; AlloyAddrMap::fieldOf(b) says what it holds.
     */
    RowStorage rowStorage(unsigned bg, unsigned bank, uint64_t row);

    /** Call @p fn(loc with tag, tad) for every valid TAD (functional
     *  writeback, statistics). */
    template <typename Fn>
    void
    forEachValid(Fn fn) const
    {
        for (uint64_t r = 0; r < map.rowIds(); ++r) {
            if (r % map.pseudoChannels() != pc)
                continue;
            for (unsigned s = 0; s < map.tadsPerRow(); ++s) {
                AlloyLocation loc = map.setLocation(r * map.tadsPerRow() +
                                                    s);
                Tad t = readTad(loc);
                if (!t.valid)
                    continue;
                loc.tag = t.tag;
                fn(loc, t);
            }
        }
    }

    unsigned pseudoChannel() const { return pc; }
    uint64_t bytes() const { return store.size(); }

  private:
    /** Byte offset of @p loc's TAD in the store. */
    uint64_t tadOffset(const AlloyLocation &loc) const;

    const AlloyAddrMap &map;
    const unsigned pc;
    std::vector<uint8_t> store;
};

} // namespace memory
} // namespace gem5

#endif // __MEM_ALLOY_STORE_HH__
