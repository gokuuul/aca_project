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
 * Address mapping of the Native DRAM Cache (NDC).
 *
 * NDC Sec. V-A / Fig. 11b, as fixed in NDC_TASK Sec. 4.4 (defaults):
 *   PA[5:0]   line offset
 *   PA[6]     pseudo-channel
 *   PA[7]     bank group bit 0
 *   PA[11:8]  low tag (NDC16): the 16 lines of a 4 KiB page that share
 *             PA[7:6] go to ONE set, so a page never conflicts
 *   PA[13:12] channel: chosen by the managers' address ranges and removed
 *             (AddrRange::removeIntlvBits) before this mapping sees the
 *             address, so it works on the manager's LOCAL address
 *   above:    bank group bit 1, then bank in group, then row
 *             (NDC_TASK Sec. 4.4; the paper does not fix this order)
 *   rest:     high tag
 *
 * NDC8 (assumption, NDC_TASK Sec. 4.4): 8 ways, two half-row sets per
 * 1 KiB row; the highest low bit (PA[11]) picks the half, the low tag is
 * PA[10:8].
 *
 * Device address. One set lives in one DRAM row (NDC16) or half row
 * (NDC8) of one pseudo-channel. The device address of a set is the byte
 * address of its first way inside the channel, laid out so that gem5's
 * standard RoRaBaCoCh decode of each pseudo-channel finds the right bank
 * group, bank and row:
 *   pseudo-channel-local address = set_in_pc * set_bytes + way * 64
 *   set_in_pc = ((row * banks_per_group + bank) * bank_groups + bg)
 *               * halves + half
 *   device address = that local address with the pseudo-channel bit
 *                    inserted at bit 6 (where HBMCtrl splits)
 * so gem5's bank number is bank * bank_groups + bg and its bank group
 * (bank % bank_groups) is bg.
 *
 * Plain C++ (no SimObject) so that it can be unit tested on its own.
 */

#ifndef __MEM_NDC_ADDR_MAP_HH__
#define __MEM_NDC_ADDR_MAP_HH__

#include <cstdint>
#include <string>
#include <vector>

#include "base/types.hh"

namespace gem5
{

namespace memory
{

/** Where a line goes in the NDC: the set (as DRAM coordinates) and its
 *  tag. */
struct NDCLocation
{
    unsigned pc = 0;        ///< pseudo-channel
    unsigned bg = 0;        ///< bank group
    unsigned bank = 0;      ///< bank inside the bank group
    uint64_t row = 0;       ///< DRAM row
    unsigned half = 0;      ///< which half of the row (NDC8), else 0
    uint64_t tag = 0;       ///< low tag | high tag << low_tag_bits

    bool
    sameSet(const NDCLocation &o) const
    {
        return pc == o.pc && bg == o.bg && bank == o.bank && row == o.row &&
               half == o.half;
    }
};

class NDCAddrMap
{
  public:
    struct Params
    {
        unsigned ways = 16;               ///< 16 (NDC16) or 8 (NDC8)
        unsigned lineBytes = 64;
        unsigned rowBytes = 1024;
        unsigned bankGroups = 4;
        unsigned banksPerGroup = 4;
        unsigned pseudoChannels = 2;
        uint64_t pcBytes = 128ULL << 20;  ///< cache bytes per pseudo-channel
        uint64_t localBytes = 512ULL << 20; ///< manager's main memory slice
        unsigned pageBits = 12;           ///< 4 KiB pages
        unsigned pcBit = 6;               ///< PA bit of the pseudo-channel
        unsigned bg0Bit = 7;              ///< PA bit of bank group bit 0
    };

    explicit NDCAddrMap(const Params &p);

    /** Set and tag of the line holding local address addr. */
    NDCLocation map(Addr local_addr) const;

    /** Device address (in the channel) of way @p way of the set. */
    Addr deviceAddr(const NDCLocation &loc, unsigned way = 0) const;

    /** DRAM coordinates of a device address (the inverse, without tag). */
    NDCLocation decodeDevice(Addr dev_addr) const;

    /** Local address of the line with this set and tag (rebuilds a victim's
     *  address; the manager adds the channel interleave bits back). */
    Addr lineAddr(const NDCLocation &loc) const;

    /** Set number inside the pseudo-channel, 0 .. setsPerPC() - 1. */
    uint64_t setInPC(const NDCLocation &loc) const;

    /** Coordinates of set number @p set_in_pc of pseudo-channel @p pc
     *  (the inverse of setInPC; the tag is left 0). */
    NDCLocation setLocation(unsigned pc, uint64_t set_in_pc) const;

    unsigned tagBits() const { return lowTagBits + highTagBits; }
    unsigned bankGroups() const { return p.bankGroups; }
    unsigned banksPerGroup() const { return p.banksPerGroup; }
    unsigned ways() const { return p.ways; }
    unsigned halves() const { return nHalves; }
    uint64_t rowsPerBank() const { return nRows; }
    uint64_t setsPerPC() const;
    unsigned setBytes() const { return p.rowBytes / nHalves; }
    uint64_t localBytes() const { return p.localBytes; }

    /** One line describing the bit assignment, for logs and tests. */
    std::string describe() const;

  private:
    const Params p;
    unsigned lineBits;
    unsigned nHalves;           ///< sets per row: 1 (NDC16) or 2 (NDC8)
    uint64_t nRows;             ///< rows per bank
    unsigned bg1Bits, bankBits, rowBits;
    std::vector<unsigned> lowTagPos;  ///< PA bits of the low tag
    std::vector<unsigned> halfPos;    ///< PA bits picking the half row
    unsigned lowTagBits;
    unsigned highTagBits;
    unsigned upperIndexLsb;      ///< first bit above the page offset used
};

} // namespace memory
} // namespace gem5

#endif // __MEM_NDC_ADDR_MAP_HH__
