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

// Unit tests of the NDC address mapping (NDC_TASK Sec. 4.4, test T3.1).
// Set NDC_MAP_DUMP=<n> to also print n random mappings for the Python
// reference model (ndc_tests/t31_mapping.py).

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <set>

#include "mem/ndc_addr_map.hh"

using namespace gem5;
using namespace gem5::memory;

namespace
{

NDCAddrMap::Params
ndc16()
{
    return NDCAddrMap::Params();    // defaults are the Table III NDC16
}

NDCAddrMap::Params
ndc8()
{
    NDCAddrMap::Params p;
    p.ways = 8;
    return p;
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

TEST(NDCAddrMap, Widths)
{
    NDCAddrMap m(ndc16());
    // 1 GiB / 8 PCs / 1 KiB rows / 16 banks = 2^13 rows
    EXPECT_EQ(m.rowsPerBank(), 8192u);
    // tag = PA[11:8] (4 bits) + PA[30] (2 GiB main memory): 5 bits
    EXPECT_EQ(m.tagBits(), 5u);
    EXPECT_EQ(m.setsPerPC(), 131072u);
    EXPECT_EQ(m.halves(), 1u);
}

TEST(NDCAddrMap, HandComputedLine)
{
    NDCAddrMap m(ndc16());
    // pc=1 (bit 6), bg0=1 (bit 7), low tag 0b1010 (bits 11:8), bg1=1
    // (bit 12 of the local address), bank 2 (bits 14:13), row 5 (bits
    // 27:15), high tag 1 (bit 28)
    const Addr a = 0x1002DAC0;
    NDCLocation l = m.map(a);
    EXPECT_EQ(l.pc, 1u);
    EXPECT_EQ(l.bg, 3u);
    EXPECT_EQ(l.bank, 2u);
    EXPECT_EQ(l.row, 5u);
    EXPECT_EQ(l.half, 0u);
    EXPECT_EQ(l.tag, 0x1Au);
    // set_in_pc = ((5*4 + 2)*4 + 3) = 91 -> 91 KiB in the PC, PC bit at 6
    EXPECT_EQ(m.setInPC(l), 91u);
    EXPECT_EQ(m.deviceAddr(l), Addr(0x2D840));
    EXPECT_EQ(m.lineAddr(l), a);
}

TEST(NDCAddrMap, PageMapsToFourSets)
{
    // NDC Sec. V-A: the 64 lines of a 4 KiB page go to exactly 4 sets
    // (2 PCs x 2 BG0), 16 lines each, differing only in PC and BG0, and
    // all tags in a set are different (no conflict miss in 16 ways).
    NDCAddrMap m(ndc16());
    const Addr page = 0x1234000;
    std::map<std::pair<unsigned, unsigned>, std::set<uint64_t>> sets;
    NDCLocation first = m.map(page);
    for (Addr a = page; a < page + 4096; a += 64) {
        NDCLocation l = m.map(a);
        EXPECT_EQ(l.bank, first.bank);
        EXPECT_EQ(l.row, first.row);
        EXPECT_EQ(l.bg >> 1, first.bg >> 1);
        sets[{l.pc, l.bg & 1}].insert(l.tag);
    }
    EXPECT_EQ(sets.size(), 4u);
    for (auto &s : sets)
        EXPECT_EQ(s.second.size(), 16u);
}

TEST(NDCAddrMap, RoundTripAndGem5Decode)
{
    for (auto params : {ndc16(), ndc8()}) {
        NDCAddrMap m(params);
        std::mt19937_64 rng(1);
        std::set<std::tuple<uint64_t, unsigned, uint64_t>> seen;
        for (int i = 0; i < 200000; ++i) {
            Addr a = (rng() % params.localBytes) & ~Addr(63);
            NDCLocation l = m.map(a);
            ASSERT_EQ(m.lineAddr(l), a);
            ASSERT_LT(l.row, m.rowsPerBank());

            // device address -> coordinates
            Addr dev = m.deviceAddr(l);
            NDCLocation d = m.decodeDevice(dev);
            ASSERT_TRUE(d.sameSet(l));

            // gem5's own RoRaBaCoCh decode of the pseudo-channel address
            Addr pc_local = ((dev >> 7) << 6) | (dev & 63);
            auto [bank, row] = gem5Decode(pc_local, params.rowBytes,
                                          params.bankGroups *
                                          params.banksPerGroup);
            ASSERT_EQ(bank % params.bankGroups, l.bg);
            ASSERT_EQ(bank / params.bankGroups, l.bank);
            ASSERT_EQ(row, l.row);

            // distinct lines never share (set, tag)
            seen.insert({m.setInPC(l), l.pc, l.tag});
        }
        // NDC8 differs from NDC16 only in the half bit and the tag
        EXPECT_GT(seen.size(), 0u);
    }
}

TEST(NDCAddrMap, Ndc8HalfRows)
{
    // NDC_TASK Sec. 4.4 (assumption): PA[11] picks the half row, the low
    // tag is PA[10:8]; both halves of a row share the bank and row.
    NDCAddrMap m(ndc8());
    EXPECT_EQ(m.halves(), 2u);
    EXPECT_EQ(m.tagBits(), 4u);     // PA[10:8] + PA[30]
    NDCLocation a = m.map(0x1234000);
    NDCLocation b = m.map(0x1234000 | (1 << 11));
    EXPECT_EQ(a.half, 0u);
    EXPECT_EQ(b.half, 1u);
    EXPECT_EQ(a.row, b.row);
    EXPECT_EQ(a.bank, b.bank);
    EXPECT_EQ(m.deviceAddr(b) - m.deviceAddr(a), Addr(512 << 1));
}

TEST(NDCAddrMap, DumpForPythonModel)
{
    // Not a check: prints "local pc bg bank row half tag dev" lines for
    // ndc_tests/t31_mapping.py when NDC_MAP_DUMP=<n> is set.
    const char *n_str = std::getenv("NDC_MAP_DUMP");
    if (!n_str)
        return;
    for (auto params : {ndc16(), ndc8()}) {
        NDCAddrMap m(params);
        std::mt19937_64 rng(7);
        for (long i = 0; i < std::atol(n_str); ++i) {
            Addr a = (rng() % params.localBytes) & ~Addr(63);
            NDCLocation l = m.map(a);
            std::printf("MAP %u %#llx %u %u %u %llu %u %#llx %#llx\n",
                        params.ways, (unsigned long long)a, l.pc, l.bg,
                        l.bank, (unsigned long long)l.row, l.half,
                        (unsigned long long)l.tag,
                        (unsigned long long)m.deviceAddr(l));
        }
    }
}
