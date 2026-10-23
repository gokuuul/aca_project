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

#include "mem/alloy_addr_map.hh"

#include <algorithm>
#include <sstream>

#include "base/intmath.hh"
#include "base/logging.hh"

namespace gem5
{

namespace memory
{

const char *
alloyFieldName(AlloyField f)
{
    switch (f) {
      case AlloyField::TagLive: return "TagLive";
      case AlloyField::TagUnused: return "TagUnused";
      case AlloyField::Valid: return "V";
      case AlloyField::Dirty: return "D";
      case AlloyField::WordUnused: return "WordUnused";
      case AlloyField::Data: return "Data";
      case AlloyField::RowUnused: return "RowUnused";
    }
    return "?";
}

AlloyAddrMap::AlloyAddrMap(const Params &_p) : p(_p)
{
    fatal_if(!isPowerOf2(p.lineBytes) || !isPowerOf2(p.rowBytes) ||
             !isPowerOf2(p.burstBytes) || !isPowerOf2(p.bankGroups) ||
             !isPowerOf2(p.banksPerGroup),
             "AlloyAddrMap: line, row, burst and bank sizes must be "
             "powers of two");
    fatal_if(p.pseudoChannels != 2,
             "AlloyAddrMap: one HBM channel has two pseudo-channels");
    // Alloy Sec. 4.1: as many whole TADs as fit in a row (14 in 1 KiB)
    nTads = p.rowBytes / tadBytes();
    fatal_if(nTads == 0, "AlloyAddrMap: a TAD does not fit in a row");

    nRowIds = p.chanBytes / p.rowBytes;
    const uint64_t banks = uint64_t(p.pseudoChannels) * p.bankGroups *
                           p.banksPerGroup;
    nRows = nRowIds / banks;
    fatal_if(nRows == 0 || nRows * banks * p.rowBytes != p.chanBytes,
             "AlloyAddrMap: the channel is not a whole number of rows "
             "per bank");
    nSets = uint64_t(nTads) * nRowIds;

    // Alloy Sec. 4.1: full tags, as the set count is not a power of two
    const uint64_t lines = p.localBytes / p.lineBytes;
    fatal_if(lines < nSets,
             "AlloyAddrMap: main memory slice smaller than the cache");
    nLiveTagBits = std::max(1, ceilLog2((lines - 1) / nSets + 1));
    storedTagBits = p.tagBits ? p.tagBits : nLiveTagBits;
    fatal_if(storedTagBits < nLiveTagBits ||
             storedTagBits + 2 > p.tagWordBytes * 8,
             "AlloyAddrMap: stored tag width %d does not fit (live %d)",
             storedTagBits, nLiveTagBits);

    // the aligned bursts covering any TAD; the worst start is the one
    // furthest into its first burst
    windowBursts = 0;
    for (unsigned s = 0; s < nTads; ++s) {
        const unsigned first = tadOffset(s) / p.burstBytes;
        const unsigned last = (tadOffset(s) + tadBytes() - 1) /
                              p.burstBytes;
        windowBursts = std::max(windowBursts, last - first + 1);
    }
    for (unsigned s = 0; s < nTads; ++s) {
        fatal_if(windowOffset(s) + windowBytes() > p.rowBytes,
                 "AlloyAddrMap: TAD %d's burst window leaves the row", s);
    }
}

AlloyLocation
AlloyAddrMap::setLocation(uint64_t set) const
{
    AlloyLocation loc;
    loc.set = set;
    loc.rowId = set / nTads;
    loc.slot = set % nTads;
    // row placement: pseudo-channel, bank group, bank, then DRAM row
    uint64_t r = loc.rowId;
    loc.pc = r % p.pseudoChannels;
    r /= p.pseudoChannels;
    loc.bg = r % p.bankGroups;
    r /= p.bankGroups;
    loc.bank = r % p.banksPerGroup;
    loc.row = r / p.banksPerGroup;
    return loc;
}

AlloyLocation
AlloyAddrMap::map(Addr local_addr) const
{
    const uint64_t line = local_addr / p.lineBytes;
    AlloyLocation loc = setLocation(line % nSets);
    loc.tag = line / nSets;
    return loc;
}

Addr
AlloyAddrMap::lineAddr(uint64_t set, uint64_t tag) const
{
    return Addr(tag * nSets + set) * p.lineBytes;
}

uint64_t
AlloyAddrMap::rowId(unsigned pc, unsigned bg, unsigned bank,
                    uint64_t row) const
{
    return ((row * p.banksPerGroup + bank) * p.bankGroups + bg) *
           p.pseudoChannels + pc;
}

std::vector<uint64_t>
AlloyAddrMap::neighbours(uint64_t row_id) const
{
    const uint64_t step = uint64_t(p.pseudoChannels) * p.bankGroups *
                          p.banksPerGroup;
    std::vector<uint64_t> n;
    if (row_id >= step)
        n.push_back(row_id - step);
    if (row_id + step < nRowIds)
        n.push_back(row_id + step);
    return n;
}

unsigned
AlloyAddrMap::windowOffset(unsigned slot) const
{
    return tadOffset(slot) / p.burstBytes * p.burstBytes;
}

Addr
AlloyAddrMap::pcRowAddr(const AlloyLocation &loc) const
{
    const uint64_t banks = uint64_t(p.bankGroups) * p.banksPerGroup;
    const uint64_t b = uint64_t(loc.bank) * p.bankGroups + loc.bg;
    return Addr(loc.row * banks + b) * p.rowBytes;
}

Addr
AlloyAddrMap::pcLocalAddr(const AlloyLocation &loc) const
{
    return pcRowAddr(loc) + windowOffset(loc.slot);
}

Addr
AlloyAddrMap::deviceAddr(const AlloyLocation &loc) const
{
    return Addr(loc.pc) * pcBytes() + pcLocalAddr(loc);
}

AlloyLocation
AlloyAddrMap::decodeDevice(Addr dev_addr) const
{
    AlloyLocation loc;
    loc.pc = dev_addr / pcBytes();
    const Addr off = dev_addr % pcBytes();
    const uint64_t banks = uint64_t(p.bankGroups) * p.banksPerGroup;
    const uint64_t rr = off / p.rowBytes;
    const unsigned b = rr % banks;
    loc.bg = b % p.bankGroups;
    loc.bank = b / p.bankGroups;
    loc.row = rr / banks;
    loc.rowId = rowId(loc.pc, loc.bg, loc.bank, loc.row);
    loc.slot = nTads;
    for (unsigned s = 0; s < nTads; ++s) {
        if (windowOffset(s) == off % p.rowBytes)
            loc.slot = s;
    }
    loc.set = loc.rowId * nTads + loc.slot;
    return loc;
}

AlloyField
AlloyAddrMap::fieldOf(unsigned bit, int &slot) const
{
    const unsigned tad_bits = tadBytes() * 8;
    if (bit >= nTads * tad_bits) {
        slot = -1;
        return AlloyField::RowUnused;
    }
    slot = bit / tad_bits;
    const unsigned b = bit % tad_bits;
    if (b >= p.tagWordBytes * 8)
        return AlloyField::Data;
    if (b < nLiveTagBits)
        return AlloyField::TagLive;
    if (b < storedTagBits)
        return AlloyField::TagUnused;
    if (b == storedTagBits)
        return AlloyField::Valid;
    if (b == storedTagBits + 1)
        return AlloyField::Dirty;
    return AlloyField::WordUnused;
}

uint64_t
AlloyAddrMap::encodeTagWord(uint64_t tag, bool valid, bool dirty) const
{
    panic_if(tag >> storedTagBits, "AlloyAddrMap: tag %#x too wide", tag);
    return tag | (uint64_t(valid) << storedTagBits) |
           (uint64_t(dirty) << (storedTagBits + 1));
}

void
AlloyAddrMap::decodeTagWord(uint64_t word, uint64_t &tag, bool &valid,
                            bool &dirty) const
{
    tag = word & ((uint64_t(1) << storedTagBits) - 1);
    valid = (word >> storedTagBits) & 1;
    dirty = (word >> (storedTagBits + 1)) & 1;
}

std::string
AlloyAddrMap::describe() const
{
    std::ostringstream s;
    s << "Alloy: " << nTads << " TADs x " << tadBytes() << " B per "
      << p.rowBytes << " B row, " << nRowIds << " rows (" << nRows
      << " per bank), " << nSets << " sets, tag " << nLiveTagBits
      << " live / " << storedTagBits << " stored bits, "
      << windowBursts << " x " << p.burstBytes << " B bursts per TAD";
    return s.str();
}

} // namespace memory
} // namespace gem5
