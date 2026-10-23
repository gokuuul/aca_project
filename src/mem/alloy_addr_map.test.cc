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

// Unit tests of the Alloy Cache mapping and row layout (Alloy plan step 2,
// test A1). Set ALLOY_MAP_DUMP=<n> to also print n random mappings for the
// Python reference model (ndc_tests/a1_mapping.py).

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <set>

#include "mem/alloy_addr_map.hh"

using namespace gem5;
using namespace gem5::memory;

namespace
{

AlloyAddrMap::Params
table3()
{
    return AlloyAddrMap::Params();  // defaults are one Table III channel
}

/** gem5's RoRaBaCoCh decode of one pseudo-channel (1 rank, 1 channel):
 *  column, then bank, then row. Returns {bank, row}; gem5's bank group
 *  is bank % bank_groups (dram_interface.cc). */
std::pair<unsigned, uint64_t>
gem5Decode(Addr pc_local, unsigned row_bytes, unsigned banks)
{
    uint64_t r = pc_local / row_bytes;
    return {unsigned(r % banks), r / banks};
}

} // anonymous namespace

TEST(AlloyAddrMap, Widths)
{
    AlloyAddrMap m(table3());
    EXPECT_EQ(m.tadBytes(), 72u);
    EXPECT_EQ(m.tadsPerRow(), 14u);         // 1 KiB / 72 B
    EXPECT_EQ(m.rowIds(), 262144u);         // 256 MiB / 1 KiB
    EXPECT_EQ(m.rowsPerBank(), 8192u);      // / (2 PCs x 16 banks)
    EXPECT_EQ(m.sets(), 3670016u);          // 14 x 262144
    // 8 Mi lines per manager / S: tags 0, 1, 2
    EXPECT_EQ(m.liveTagBits(), 2u);
    EXPECT_EQ(m.tagBits(), 2u);
    EXPECT_EQ(m.windowBurstCount(), 3u);
    EXPECT_EQ(m.windowBytes(), 96u);
}

TEST(AlloyAddrMap, HandComputedLine)
{
    AlloyAddrMap m(table3());
    // line = S + 14 * 37 + 5: set 523, tag 1, row id 37, slot 5
    const Addr a = Addr(3670016 + 523) * 64;
    EXPECT_EQ(a, Addr(0xE0082C0));
    AlloyLocation l = m.map(a);
    EXPECT_EQ(l.set, 523u);
    EXPECT_EQ(l.tag, 1u);
    EXPECT_EQ(l.rowId, 37u);
    EXPECT_EQ(l.slot, 5u);
    // row id 37: pc 1; 18 -> bg 2; 4 -> bank 0, row 1
    EXPECT_EQ(l.pc, 1u);
    EXPECT_EQ(l.bg, 2u);
    EXPECT_EQ(l.bank, 0u);
    EXPECT_EQ(l.row, 1u);
    // TAD at byte 360; bursts from byte 352 (11 x 32) to 447
    EXPECT_EQ(m.tadOffset(l.slot), 360u);
    EXPECT_EQ(m.windowOffset(l.slot), 352u);
    // (row 1 x 16 banks + bank 0 x 4 + bg 2) x 1 KiB + 352
    EXPECT_EQ(m.pcLocalAddr(l), Addr(18 * 1024 + 352));
    // pseudo-channel 1 owns [128 MiB, 256 MiB) of the channel
    EXPECT_EQ(m.pcBytes(), uint64_t(128) << 20);
    EXPECT_EQ(m.deviceAddr(l), (Addr(128) << 20) + 18 * 1024 + 352);
    EXPECT_EQ(m.lineAddr(l.set, l.tag), a);
}

TEST(AlloyAddrMap, DeviceAddrRoundTrip)
{
    AlloyAddrMap m(table3());
    std::mt19937_64 rng(3);
    for (int i = 0; i < 200000; ++i) {
        AlloyLocation l = m.setLocation(rng() % m.sets());
        Addr dev = m.deviceAddr(l);
        ASSERT_LT(dev, 2 * m.pcBytes());
        AlloyLocation d = m.decodeDevice(dev);
        ASSERT_EQ(d.set, l.set);
        ASSERT_EQ(d.pc, l.pc);
        ASSERT_EQ(d.slot, l.slot);
    }
    // an address inside a window, not at its start, is no TAD
    EXPECT_EQ(m.decodeDevice(m.deviceAddr(m.setLocation(0)) + 32).slot,
              m.tadsPerRow());
}

TEST(AlloyAddrMap, ConsecutiveLinesFillARow)
{
    // Alloy Fig. 5: consecutive lines go to consecutive TADs of one row,
    // so a sequential walk stays in one row for 14 lines
    AlloyAddrMap m(table3());
    for (unsigned i = 0; i < 14; ++i) {
        AlloyLocation l = m.map(Addr(i) * 64);
        EXPECT_EQ(l.rowId, 0u);
        EXPECT_EQ(l.slot, i);
    }
    EXPECT_EQ(m.map(14 * 64).rowId, 1u);
    EXPECT_EQ(m.map(14 * 64).slot, 0u);
}

TEST(AlloyAddrMap, EveryTadFitsThreeBursts)
{
    AlloyAddrMap m(table3());
    std::set<unsigned> windows;
    for (unsigned s = 0; s < m.tadsPerRow(); ++s) {
        const unsigned w = m.windowOffset(s);
        EXPECT_EQ(w % 32, 0u);
        EXPECT_LE(w, m.tadOffset(s));
        EXPECT_LE(m.tadOffset(s) + m.tadBytes(), w + m.windowBytes());
        EXPECT_LE(w + m.windowBytes(), m.rowBytes());
        windows.insert(w);
    }
    // each slot has its own window start
    EXPECT_EQ(windows.size(), m.tadsPerRow());
}

TEST(AlloyAddrMap, RoundTripAndGem5Decode)
{
    AlloyAddrMap m(table3());
    std::mt19937_64 rng(1);
    for (int i = 0; i < 200000; ++i) {
        Addr a = (rng() % m.localBytes()) & ~Addr(63);
        AlloyLocation l = m.map(a);
        ASSERT_EQ(m.lineAddr(l.set, l.tag), a);
        ASSERT_LT(l.set, m.sets());
        ASSERT_LT(l.row, m.rowsPerBank());
        ASSERT_EQ(m.rowId(l.pc, l.bg, l.bank, l.row), l.rowId);

        auto [bank, row] = gem5Decode(m.pcLocalAddr(l), m.rowBytes(), 16);
        ASSERT_EQ(bank % 4, l.bg);
        ASSERT_EQ(bank / 4, l.bank);
        ASSERT_EQ(row, l.row);
    }
}

TEST(AlloyAddrMap, Neighbours)
{
    // same pseudo-channel, bank group and bank; DRAM row +- 1
    AlloyAddrMap m(table3());
    AlloyLocation l = m.setLocation(100 * 14);
    std::vector<uint64_t> n = m.neighbours(l.rowId);
    ASSERT_EQ(n.size(), 2u);
    for (uint64_t r : n) {
        AlloyLocation o = m.setLocation(r * 14);
        EXPECT_EQ(o.pc, l.pc);
        EXPECT_EQ(o.bg, l.bg);
        EXPECT_EQ(o.bank, l.bank);
        EXPECT_EQ(o.row + 1 == l.row || l.row + 1 == o.row, true);
    }
    EXPECT_EQ(m.neighbours(0).size(), 1u);
    EXPECT_EQ(m.neighbours(m.rowIds() - 1).size(), 1u);
}

TEST(AlloyAddrMap, FieldMap)
{
    AlloyAddrMap m(table3());
    std::map<AlloyField, unsigned> count;
    for (unsigned b = 0; b < m.rowBytes() * 8; ++b) {
        int slot;
        AlloyField f = m.fieldOf(b, slot);
        ++count[f];
        if (f != AlloyField::RowUnused) {
            ASSERT_EQ(unsigned(slot), b / (72 * 8));
        }
    }
    EXPECT_EQ(count[AlloyField::TagLive], 14u * 2);
    EXPECT_EQ(count[AlloyField::TagUnused], 0u);
    EXPECT_EQ(count[AlloyField::Valid], 14u);
    EXPECT_EQ(count[AlloyField::Dirty], 14u);
    EXPECT_EQ(count[AlloyField::WordUnused], 14u * 60);
    EXPECT_EQ(count[AlloyField::Data], 14u * 512);
    EXPECT_EQ(count[AlloyField::RowUnused], 128u);

    // with the paper's 42-bit stored tag, 40 of them are unused
    AlloyAddrMap::Params p = table3();
    p.tagBits = 42;
    AlloyAddrMap m42(p);
    int slot;
    EXPECT_EQ(m42.fieldOf(1, slot), AlloyField::TagLive);
    EXPECT_EQ(m42.fieldOf(2, slot), AlloyField::TagUnused);
    EXPECT_EQ(m42.fieldOf(42, slot), AlloyField::Valid);
    EXPECT_EQ(m42.fieldOf(43, slot), AlloyField::Dirty);
    EXPECT_EQ(m42.fieldOf(44, slot), AlloyField::WordUnused);
}

TEST(AlloyAddrMap, TagWord)
{
    AlloyAddrMap m(table3());
    uint64_t tag;
    bool v, d;
    const uint64_t w = m.encodeTagWord(2, true, false);
    EXPECT_EQ(w, uint64_t(0b0110));
    m.decodeTagWord(w, tag, v, d);
    EXPECT_EQ(tag, 2u);
    EXPECT_TRUE(v);
    EXPECT_FALSE(d);
    // a flipped dirty bit reads back as dirty
    m.decodeTagWord(w ^ (1 << 3), tag, v, d);
    EXPECT_TRUE(d);
}

TEST(AlloyAddrMap, DumpForPythonModel)
{
    // Not a check: prints "local set tag rowid slot pc bg bank row
    // devaddr" lines for ndc_tests/a1_mapping.py when ALLOY_MAP_DUMP=<n>
    // is set.
    const char *n_str = std::getenv("ALLOY_MAP_DUMP");
    if (!n_str)
        return;
    AlloyAddrMap m(table3());
    std::mt19937_64 rng(7);
    for (long i = 0; i < std::atol(n_str); ++i) {
        Addr a = (rng() % m.localBytes()) & ~Addr(63);
        AlloyLocation l = m.map(a);
        std::printf("MAP %#llx %llu %llu %llu %u %u %u %u %llu %#llx\n",
                    (unsigned long long)a, (unsigned long long)l.set,
                    (unsigned long long)l.tag, (unsigned long long)l.rowId,
                    l.slot, l.pc, l.bg, l.bank, (unsigned long long)l.row,
                    (unsigned long long)m.deviceAddr(l));
    }
}
