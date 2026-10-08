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

#include "mem/ndc_addr_map.hh"

#include <sstream>

#include "base/bitfield.hh"
#include "base/intmath.hh"
#include "base/logging.hh"

namespace gem5
{

namespace memory
{

NDCAddrMap::NDCAddrMap(const Params &_p) : p(_p)
{
    fatal_if(!isPowerOf2(p.ways) || !isPowerOf2(p.lineBytes) ||
             !isPowerOf2(p.rowBytes) || !isPowerOf2(p.bankGroups) ||
             !isPowerOf2(p.banksPerGroup) || !isPowerOf2(p.pcBytes) ||
             !isPowerOf2(p.localBytes),
             "NDCAddrMap: sizes must be powers of two");
    fatal_if(p.pseudoChannels != 2,
             "NDCAddrMap: one HBM channel has two pseudo-channels");
    lineBits = floorLog2(p.lineBytes);
    // NDC16: a set fills a row; NDC8: two half-row sets per row
    nHalves = p.rowBytes / (p.ways * p.lineBytes);
    fatal_if(nHalves < 1 || nHalves * p.ways * p.lineBytes != p.rowBytes,
             "NDCAddrMap: ways x line must be the row or half of it");

    // Low page-offset bits other than the pseudo-channel and BG0 bits: the
    // lowest log2(ways) are the low tag (NDC Sec. V-A: PA[11:8] for
    // NDC16), any remaining ones pick the half row (NDC8: PA[11]).
    for (unsigned b = lineBits; b < p.pageBits; ++b) {
        if (b == p.pcBit || b == p.bg0Bit)
            continue;
        if (lowTagPos.size() < floorLog2(p.ways))
            lowTagPos.push_back(b);
        else
            halfPos.push_back(b);
    }
    lowTagBits = lowTagPos.size();
    fatal_if(lowTagBits != floorLog2(p.ways) ||
             (1u << halfPos.size()) != nHalves,
             "NDCAddrMap: page offset bits do not fit %d ways", p.ways);

    // Sets above the page offset: BG bit 1 .., bank, row
    bg1Bits = floorLog2(p.bankGroups) - 1;
    bankBits = floorLog2(p.banksPerGroup);
    nRows = p.pcBytes / p.rowBytes / (p.bankGroups * p.banksPerGroup);
    fatal_if(nRows == 0 || !isPowerOf2(nRows), "NDCAddrMap: bad row count");
    rowBits = floorLog2(nRows);
    upperIndexLsb = p.pageBits;

    // High tag: every local address bit above the index
    const unsigned local_bits = floorLog2(p.localBytes);
    const unsigned index_top = upperIndexLsb + bg1Bits + bankBits + rowBits;
    fatal_if(local_bits < index_top,
             "NDCAddrMap: main memory slice smaller than the cache");
    highTagBits = local_bits - index_top;
}

uint64_t
NDCAddrMap::setsPerPC() const
{
    return nRows * p.bankGroups * p.banksPerGroup * nHalves;
}

NDCLocation
NDCAddrMap::map(Addr a) const
{
    NDCLocation loc;
    loc.pc = bits(a, p.pcBit);
    unsigned bg0 = bits(a, p.bg0Bit);

    uint64_t low_tag = 0;
    for (unsigned i = 0; i < lowTagPos.size(); ++i)
        low_tag |= uint64_t(bits(a, lowTagPos[i])) << i;
    for (unsigned i = 0; i < halfPos.size(); ++i)
        loc.half |= bits(a, halfPos[i]) << i;

    unsigned pos = upperIndexLsb;
    unsigned bg1 = bg1Bits ? bits(a, pos + bg1Bits - 1, pos) : 0;
    pos += bg1Bits;
    loc.bank = bankBits ? bits(a, pos + bankBits - 1, pos) : 0;
    pos += bankBits;
    loc.row = rowBits ? bits(a, pos + rowBits - 1, pos) : 0;
    pos += rowBits;
    uint64_t high_tag = highTagBits ? bits(a, pos + highTagBits - 1, pos)
                                    : 0;

    loc.bg = bg0 | (bg1 << 1);
    loc.tag = low_tag | (high_tag << lowTagBits);
    return loc;
}

uint64_t
NDCAddrMap::setInPC(const NDCLocation &loc) const
{
    return ((loc.row * p.banksPerGroup + loc.bank) * p.bankGroups + loc.bg)
           * nHalves + loc.half;
}

Addr
NDCAddrMap::deviceAddr(const NDCLocation &loc, unsigned way) const
{
    // address inside the pseudo-channel, then the pseudo-channel bit
    // inserted at bit 6, where HBMCtrl splits the two pseudo-channels
    Addr pc_local = setInPC(loc) * setBytes() + Addr(way) * p.lineBytes;
    Addr low = pc_local & mask(6);
    Addr high = pc_local >> 6;
    return (high << 7) | (Addr(loc.pc) << 6) | low;
}

NDCLocation
NDCAddrMap::setLocation(unsigned pc, uint64_t s) const
{
    NDCLocation loc;
    loc.pc = pc;
    loc.half = s % nHalves;
    s /= nHalves;
    loc.bg = s % p.bankGroups;
    s /= p.bankGroups;
    loc.bank = s % p.banksPerGroup;
    loc.row = s / p.banksPerGroup;
    return loc;
}

NDCLocation
NDCAddrMap::decodeDevice(Addr dev) const
{
    Addr pc_local = ((dev >> 7) << 6) | (dev & mask(6));
    return setLocation(bits(dev, 6), pc_local / setBytes());
}

Addr
NDCAddrMap::lineAddr(const NDCLocation &loc) const
{
    Addr a = 0;
    a |= Addr(loc.pc) << p.pcBit;
    a |= Addr(loc.bg & 1) << p.bg0Bit;
    for (unsigned i = 0; i < lowTagPos.size(); ++i)
        a |= Addr((loc.tag >> i) & 1) << lowTagPos[i];
    for (unsigned i = 0; i < halfPos.size(); ++i)
        a |= Addr((loc.half >> i) & 1) << halfPos[i];
    unsigned pos = upperIndexLsb;
    a |= Addr(loc.bg >> 1) << pos;
    pos += bg1Bits;
    a |= Addr(loc.bank) << pos;
    pos += bankBits;
    a |= Addr(loc.row) << pos;
    pos += rowBits;
    a |= Addr(loc.tag >> lowTagBits) << pos;
    return a;
}

std::string
NDCAddrMap::describe() const
{
    std::ostringstream os;
    os << "ways " << p.ways << ", halves " << nHalves << ", pc bit "
       << p.pcBit << ", bg0 bit " << p.bg0Bit << ", low tag bits {";
    for (auto b : lowTagPos)
        os << " " << b;
    os << " }, half bits {";
    for (auto b : halfPos)
        os << " " << b;
    os << " }, bg1 " << bg1Bits << " bit(s) from " << upperIndexLsb
       << ", bank " << bankBits << ", row " << rowBits << ", high tag "
       << highTagBits << ", tag " << tagBits() << " bits";
    return os.str();
}

} // namespace memory
} // namespace gem5
