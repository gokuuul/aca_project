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

#include "mem/alloy_store.hh"

#include <cstring>

#include "base/logging.hh"

namespace gem5
{

namespace memory
{

namespace
{

uint64_t
loadWord(const uint8_t *p)
{
    // the tag word is little-endian (AlloyAddrMap)
    uint64_t w = 0;
    for (int i = 7; i >= 0; --i)
        w = (w << 8) | p[i];
    return w;
}

void
storeWord(uint8_t *p, uint64_t w)
{
    for (int i = 0; i < 8; ++i, w >>= 8)
        p[i] = w & 0xff;
}

} // anonymous namespace

AlloyStore::AlloyStore(const AlloyAddrMap &_map, unsigned _pc)
    : map(_map), pc(_pc), store(_map.pcBytes(), 0)
{
    fatal_if(map.tagWordBytes() != 8,
             "AlloyStore: the tag word must be 8 bytes");
}

uint64_t
AlloyStore::tadOffset(const AlloyLocation &loc) const
{
    panic_if(loc.pc != pc || loc.slot >= map.tadsPerRow(),
             "AlloyStore %d: set %d (pc %d, slot %d) is not here", pc,
             loc.set, loc.pc, loc.slot);
    return map.pcRowAddr(loc) + map.tadOffset(loc.slot);
}

AlloyStore::Tad
AlloyStore::readTad(const AlloyLocation &loc) const
{
    const uint8_t *p = &store[tadOffset(loc)];
    Tad t;
    map.decodeTagWord(loadWord(p), t.tag, t.valid, t.dirty);
    t.line = p + map.tagWordBytes();
    return t;
}

void
AlloyStore::writeTad(const AlloyLocation &loc, bool valid, bool dirty,
                     const uint8_t *line)
{
    uint8_t *p = &store[tadOffset(loc)];
    storeWord(p, map.encodeTagWord(loc.tag, valid, dirty));
    std::memcpy(p + map.tagWordBytes(), line, map.lineBytes());
}

bool
AlloyStore::functionalWrite(const AlloyLocation &loc, unsigned offset,
                            unsigned size, const uint8_t *in)
{
    panic_if(offset + size > map.lineBytes(),
             "AlloyStore %d: functional write leaves the line", pc);
    const Tad t = readTad(loc);
    if (!t.valid || t.tag != loc.tag)
        return false;
    std::memcpy(&store[tadOffset(loc)] + map.tagWordBytes() + offset, in,
                size);
    return true;
}

void
AlloyStore::writeTagWord(const AlloyLocation &loc, uint64_t tag,
                         bool valid, bool dirty)
{
    storeWord(&store[tadOffset(loc)], map.encodeTagWord(tag, valid, dirty));
}

AlloyStore::RowStorage
AlloyStore::rowStorage(unsigned bg, unsigned bank, uint64_t row)
{
    panic_if(bg >= map.bankGroups() || bank >= map.banksPerGroup() ||
             row >= map.rowsPerBank(),
             "AlloyStore %d: no row %d/%d/%d", pc, bg, bank, row);
    AlloyLocation loc = map.setLocation(
        map.rowId(pc, bg, bank, row) * map.tadsPerRow());
    return RowStorage{&store[map.pcRowAddr(loc)], map.rowBytes()};
}

} // namespace memory
} // namespace gem5
