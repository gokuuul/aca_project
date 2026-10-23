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

// Unit tests of the Alloy Cache row store (Alloy plan step 4): TAD reads
// and writes, neighbouring TADs that share a burst, and bits flipped
// through rowStorage() changing the next decision (step 9 interface).

#include <gtest/gtest.h>

#include <array>
#include <cstring>

#include "mem/alloy_store.hh"

using namespace gem5;
using namespace gem5::memory;

namespace
{

std::array<uint8_t, 64>
lineOf(uint8_t v)
{
    std::array<uint8_t, 64> l;
    l.fill(v);
    return l;
}

/** The location of (row id, slot) with tag @p tag. */
AlloyLocation
at(const AlloyAddrMap &m, uint64_t row_id, unsigned slot, uint64_t tag)
{
    AlloyLocation l = m.setLocation(row_id * m.tadsPerRow() + slot);
    l.tag = tag;
    return l;
}

/** Flip bit @p bit of the row holding @p l. */
void
flip(AlloyStore &s, const AlloyLocation &l, unsigned bit)
{
    AlloyStore::RowStorage r = s.rowStorage(l.bg, l.bank, l.row);
    ASSERT_LT(bit / 8, r.size);
    r.bytes[bit / 8] ^= 1 << (bit % 8);
}

} // anonymous namespace

TEST(AlloyStore, StartsInvalid)
{
    AlloyAddrMap m{AlloyAddrMap::Params()};
    AlloyStore s(m, 1);
    EXPECT_EQ(s.bytes(), uint64_t(128) << 20);
    EXPECT_FALSE(s.readTad(at(m, 37, 5, 0)).valid);
}

TEST(AlloyStore, WriteReadRoundTrip)
{
    AlloyAddrMap m{AlloyAddrMap::Params()};
    AlloyStore s(m, 1);
    AlloyLocation l = at(m, 37, 5, 2);
    auto d = lineOf(0xab);
    s.writeTad(l, true, true, d.data());
    AlloyStore::Tad t = s.readTad(l);
    EXPECT_TRUE(t.valid);
    EXPECT_TRUE(t.dirty);
    EXPECT_EQ(t.tag, 2u);
    EXPECT_EQ(std::memcmp(t.line, d.data(), 64), 0);

    s.writeTagWord(l, 2, true, false);      // memWriteback: clean
    t = s.readTad(l);
    EXPECT_FALSE(t.dirty);
    EXPECT_EQ(std::memcmp(t.line, d.data(), 64), 0);
}

TEST(AlloyStore, NeighboursSharingABurstKeepTheirBytes)
{
    // slots 0 (bytes 0..71) and 1 (72..143) share the burst 64..95
    AlloyAddrMap m{AlloyAddrMap::Params()};
    AlloyStore s(m, 0);
    for (unsigned slot = 0; slot < m.tadsPerRow(); ++slot) {
        auto d = lineOf(slot + 1);
        s.writeTad(at(m, 40, slot, slot % 3), true, slot % 2, d.data());
    }
    for (unsigned slot = 0; slot < m.tadsPerRow(); ++slot) {
        AlloyStore::Tad t = s.readTad(at(m, 40, slot, 0));
        auto d = lineOf(slot + 1);
        EXPECT_TRUE(t.valid);
        EXPECT_EQ(t.tag, slot % 3);
        EXPECT_EQ(t.dirty, bool(slot % 2));
        EXPECT_EQ(std::memcmp(t.line, d.data(), 64), 0) << "slot " << slot;
    }
    // the unused end of the row stays 0
    AlloyLocation l = at(m, 40, 0, 0);
    AlloyStore::RowStorage r = s.rowStorage(l.bg, l.bank, l.row);
    for (unsigned b = m.tadsPerRow() * 72; b < r.size; ++b)
        EXPECT_EQ(r.bytes[b], 0);
}

TEST(AlloyStore, RowStorageLayoutMatchesFieldMap)
{
    AlloyAddrMap m{AlloyAddrMap::Params()};
    AlloyStore s(m, 1);
    AlloyLocation l = at(m, 37, 5, 2);
    auto d = lineOf(0x5a);
    s.writeTad(l, true, false, d.data());
    AlloyStore::RowStorage r = s.rowStorage(l.bg, l.bank, l.row);
    // TAD 5 starts at byte 360: tag word 2 | V << 2 = 0b0110, then data
    EXPECT_EQ(r.bytes[360], 0b0110);
    EXPECT_EQ(r.bytes[368], 0x5a);
    int slot;
    EXPECT_EQ(m.fieldOf(360 * 8 + 1, slot), AlloyField::TagLive);
    EXPECT_EQ(slot, 5);
    EXPECT_EQ(m.fieldOf(360 * 8 + 2, slot), AlloyField::Valid);
    EXPECT_EQ(m.fieldOf(368 * 8, slot), AlloyField::Data);
}

TEST(AlloyStore, FlipsChangeTheNextRead)
{
    AlloyAddrMap m{AlloyAddrMap::Params()};
    AlloyStore s(m, 1);
    AlloyLocation l = at(m, 37, 5, 2);
    auto d = lineOf(0);
    s.writeTad(l, true, true, d.data());
    const unsigned base = 5 * 72 * 8;

    flip(s, l, base + 0);                   // live tag bit 0: 2 -> 3
    EXPECT_EQ(s.readTad(l).tag, 3u);        // a false miss for tag 2
    flip(s, l, base + 0);

    flip(s, l, base + 3);                   // D 1 -> 0: a lost write
    EXPECT_FALSE(s.readTad(l).dirty);
    flip(s, l, base + 3);

    flip(s, l, base + 2);                   // V 1 -> 0: the line is gone
    EXPECT_FALSE(s.readTad(l).valid);
    flip(s, l, base + 2);

    flip(s, l, base + 64 + 7);              // data byte 0, bit 7
    EXPECT_EQ(s.readTad(l).line[0], 0x80);

    // a flip in the next row id's row does not touch this TAD
    AlloyLocation n = at(m, 39, 5, 2);
    flip(s, n, base + 2);
    EXPECT_TRUE(s.readTad(l).valid);
}

TEST(AlloyStore, FunctionalWriteOnlyIntoTheSameLine)
{
    AlloyAddrMap m{AlloyAddrMap::Params()};
    AlloyStore s(m, 1);
    AlloyLocation l = at(m, 37, 5, 2);
    auto d = lineOf(0);
    s.writeTad(l, true, false, d.data());
    const uint8_t v[2] = {7, 9};
    EXPECT_TRUE(s.functionalWrite(l, 10, 2, v));
    EXPECT_EQ(s.readTad(l).line[10], 7);
    EXPECT_EQ(s.readTad(l).line[11], 9);
    AlloyLocation other = l;
    other.tag = 1;                          // same set, another line
    EXPECT_FALSE(s.functionalWrite(other, 0, 2, v));
    EXPECT_EQ(s.readTad(l).line[0], 0);
}

TEST(AlloyStore, ForEachValid)
{
    AlloyAddrMap m{AlloyAddrMap::Params()};
    AlloyStore s(m, 0);
    auto d = lineOf(1);
    s.writeTad(at(m, 0, 3, 1), true, false, d.data());
    s.writeTad(at(m, 2, 13, 2), true, true, d.data());
    unsigned n = 0;
    s.forEachValid([&](const AlloyLocation &l, const AlloyStore::Tad &t) {
        ++n;
        EXPECT_EQ(l.tag, t.tag);
        EXPECT_TRUE(l.set == 3 || l.set == 2 * 14 + 13);
    });
    EXPECT_EQ(n, 2u);
}
