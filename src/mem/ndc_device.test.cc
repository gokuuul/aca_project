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

// Device-level unit tests of the NDC logic (T3.3 set conflict, T3.4
// replacement priority, reads and the victim buffer, stored metadata).

#include <gtest/gtest.h>

#include <cstring>
#include <map>
#include <random>

#include "mem/ndc_device.hh"

using namespace gem5;
using namespace gem5::memory;

namespace
{

/** A small device (1 MiB per pseudo-channel) so tests run fast; the
 *  logic does not depend on the size. */
NDCAddrMap::Params
smallMap()
{
    NDCAddrMap::Params p;
    p.pcBytes = 1 << 20;
    p.localBytes = 16 << 20;
    return p;
}

struct Fixture
{
    NDCAddrMap map{smallMap()};
    std::mt19937 rng{3};
    NDCDevice dev{map, 0, 16,
                  [this](unsigned n) { return unsigned(rng() % n); }};

    /** Line address of tag t in the set of base (same pc/bg/bank/row). */
    NDCLocation
    line(uint64_t t, Addr base = 0x23400)
    {
        NDCLocation l = map.map(base);
        l.pc = 0;
        l.tag = t;
        return l;
    }

    static void
    fill(uint8_t *buf, uint8_t v)
    {
        std::memset(buf, v, NDCDevice::LINE);
    }
};

} // anonymous namespace

TEST(NDCDevice, ReadMissThenHitAfterFill)
{
    Fixture f;
    uint8_t in[64], out[64];
    int way;
    NDCLocation l = f.line(5);
    EXPECT_EQ(f.dev.read(l, out, way), NDCDevice::ReadResult::Miss);
    Fixture::fill(in, 0xab);
    EXPECT_EQ(f.dev.write(l, in, false, way),
              NDCDevice::WriteResult::MissInvalid);
    EXPECT_FALSE(f.dev.dirty(l, way));          // a fill writes D = 0
    EXPECT_EQ(f.dev.read(l, out, way), NDCDevice::ReadResult::Hit);
    EXPECT_EQ(std::memcmp(in, out, 64), 0);
}

TEST(NDCDevice, SetConflictClean)
{
    // T3.3: 17 lines in one set: 16 fit, the 17th evicts exactly one;
    // all clean -> nothing goes to the victim buffer.
    Fixture f;
    uint8_t in[64];
    int way;
    for (uint64_t t = 0; t < 16; ++t) {
        Fixture::fill(in, t);
        EXPECT_EQ(f.dev.write(f.line(t), in, false, way),
                  NDCDevice::WriteResult::MissInvalid);
    }
    EXPECT_EQ(f.dev.write(f.line(16), in, false, way),
              NDCDevice::WriteResult::MissClean);
    EXPECT_EQ(f.dev.vbOccupancy(f.line(0).bg), 0u);
    unsigned present = 0;
    uint8_t out[64];
    for (uint64_t t = 0; t <= 16; ++t) {
        int w;
        present += f.dev.read(f.line(t), out, w) ==
                   NDCDevice::ReadResult::Hit;
    }
    EXPECT_EQ(present, 16u);
}

TEST(NDCDevice, SetConflictDirtyGoesToVictimBuffer)
{
    // T3.3 dirty: the 17th line evicts one dirty line into the victim
    // buffer; it can still be read (VB hit) and is rescued exactly once.
    Fixture f;
    uint8_t in[64], out[64];
    int way;
    for (uint64_t t = 0; t < 16; ++t) {
        Fixture::fill(in, 0x10 + t);
        f.dev.write(f.line(t), in, true, way);
    }
    Fixture::fill(in, 0xee);
    EXPECT_EQ(f.dev.write(f.line(16), in, true, way),
              NDCDevice::WriteResult::MissDirty);
    unsigned bg = f.line(0).bg;
    ASSERT_EQ(f.dev.vbOccupancy(bg), 1u);

    // find the victim: the one tag 0..15 that is no longer in the set
    NDCDevice::Victim v;
    uint64_t gone = 99;
    for (uint64_t t = 0; t < 16; ++t) {
        int w;
        auto r = f.dev.read(f.line(t), out, w);
        if (r == NDCDevice::ReadResult::VBHit) {
            gone = t;
            EXPECT_EQ(out[0], 0x10 + t);    // up-to-date data from the VB
        }
    }
    ASSERT_NE(gone, 99u);
    ASSERT_TRUE(f.dev.rescue(bg, v));
    EXPECT_EQ(v.loc.tag, gone);
    EXPECT_EQ(v.data[0], 0x10 + gone);
    EXPECT_FALSE(f.dev.rescue(bg, v));
}

TEST(NDCDevice, RescuedVictimInFlight)
{
    // Between RES issue and its arrival at the manager the victim is in
    // neither the set nor the victim buffer: a RD misses, but functional
    // accesses and write-back still see it until delivered().
    Fixture f;
    uint8_t in[64], out[64];
    int way;
    for (uint64_t t = 0; t < 16; ++t) {
        Fixture::fill(in, 0x10 + t);
        f.dev.write(f.line(t), in, true, way);
    }
    Fixture::fill(in, 0xee);
    f.dev.write(f.line(16), in, true, way);
    const unsigned bg = f.line(0).bg;
    NDCDevice::Victim v;
    ASSERT_TRUE(f.dev.rescue(bg, v));
    EXPECT_EQ(f.dev.read(f.line(v.loc.tag), out, way),
              NDCDevice::ReadResult::Miss);
    ASSERT_TRUE(f.dev.functionalRead(f.line(v.loc.tag), out));
    EXPECT_EQ(out[0], 0x10 + v.loc.tag);
    uint8_t patch = 0x55;
    EXPECT_TRUE(f.dev.functionalWrite(f.line(v.loc.tag), &patch, 3, 1));
    unsigned seen = 0;
    f.dev.forEachDirty([&](const NDCLocation &d, const uint8_t *data) {
        if (d.tag == v.loc.tag) {
            EXPECT_EQ(data[3], 0x55);
            ++seen;
        }
    });
    EXPECT_EQ(seen, 1u);
    f.dev.delivered(v.loc, out);
    EXPECT_EQ(out[3], 0x55);
    EXPECT_EQ(f.dev.inFlight(), 0u);
    EXPECT_FALSE(f.dev.functionalRead(f.line(v.loc.tag), out));
}

TEST(NDCDevice, ReplacementPriority)
{
    // T3.4: the victim always comes from the best non-empty class
    // (invalid, then clean, then dirty), at random inside the class.
    Fixture f;
    uint8_t in[64];
    int way;
    // 4 dirty, 12 clean
    for (uint64_t t = 0; t < 16; ++t)
        f.dev.write(f.line(t), in, t < 4, way);
    std::map<int, int> picked;
    for (int i = 0; i < 2000; ++i) {
        Fixture g;
        for (uint64_t t = 0; t < 16; ++t)
            g.dev.write(g.line(t), in, t < 4, way);
        g.rng.seed(i);
        auto r = g.dev.write(g.line(100), in, true, way);
        ASSERT_EQ(r, NDCDevice::WriteResult::MissClean);
        ASSERT_FALSE(g.dev.dirty(g.line(100), way) == false);
        picked[way]++;
    }
    // every clean way (the ones that held tags 4..15) was picked, none of
    // the dirty ones; roughly uniform
    for (auto &p : picked)
        EXPECT_GT(p.second, 2000 / 12 / 3);
    EXPECT_EQ(picked.size(), 12u);

    // all dirty -> dirty class, the victim goes to the VB
    Fixture h;
    for (uint64_t t = 0; t < 16; ++t)
        h.dev.write(h.line(t), in, true, way);
    EXPECT_EQ(h.dev.write(h.line(100), in, true, way),
              NDCDevice::WriteResult::MissDirty);
}

TEST(NDCDevice, SetHitWinsOverVictimBuffer)
{
    // NDC_TASK Sec. 7.2: a newer copy written back into the set wins over
    // the older copy still waiting in the victim buffer.
    Fixture f;
    uint8_t in[64], out[64];
    int way;
    for (uint64_t t = 0; t < 16; ++t) {
        Fixture::fill(in, 0x10 + t);
        f.dev.write(f.line(t), in, true, way);
    }
    Fixture::fill(in, 0xee);
    f.dev.write(f.line(16), in, true, way);      // one dirty line -> VB
    uint64_t gone = 99;
    for (uint64_t t = 0; t < 16; ++t) {
        int w;
        if (f.dev.read(f.line(t), out, w) == NDCDevice::ReadResult::VBHit)
            gone = t;
    }
    ASSERT_NE(gone, 99u);
    // write the victim line again: it goes into the set (evicting another)
    Fixture::fill(in, 0x77);
    f.dev.write(f.line(gone), in, true, way);
    int w;
    EXPECT_EQ(f.dev.read(f.line(gone), out, w), NDCDevice::ReadResult::Hit);
    EXPECT_EQ(out[0], 0x77);
}

TEST(NDCDevice, DecisionsReadTheStoredBytes)
{
    // NDC_TASK Sec. 7.1: a flipped V bit in the stored metadata changes
    // the next tag compare.
    Fixture f;
    uint8_t in[64], out[64];
    int way;
    NDCLocation l = f.line(7);
    f.dev.write(l, in, false, way);
    ASSERT_EQ(f.dev.read(l, out, way), NDCDevice::ReadResult::Hit);
    f.dev.metadataStore()[f.dev.metadataOffset(l, way) + 2] ^= 1;  // V
    EXPECT_EQ(f.dev.read(l, out, way), NDCDevice::ReadResult::Miss);
}

TEST(NDCDevice, RowStorageIsWhatDecisionsRead)
{
    // NDC_TASK Sec. 7.1: one function gives a row's data and metadata
    // bytes; bits flipped through it change the next decision and data.
    Fixture f;
    uint8_t in[64], out[64];
    int way;
    NDCLocation l = f.line(9);
    Fixture::fill(in, 0x00);
    f.dev.write(l, in, true, way);
    NDCDevice::RowStorage s = f.dev.rowStorage(l.bg, l.bank, l.row);
    EXPECT_EQ(s.dataBytes, 1024u);
    EXPECT_EQ(s.metadataBytes, 16u * NDCDevice::METADATA_BYTES_PER_WAY);
    EXPECT_EQ(s.data, f.dev.dataStore() + f.dev.dataOffset(l, 0));
    s.data[way * 64 + 5] ^= 0x10;                   // flip a data bit
    ASSERT_EQ(f.dev.read(l, out, way), NDCDevice::ReadResult::Hit);
    EXPECT_EQ(out[5], 0x10);
    s.metadata[way * NDCDevice::METADATA_BYTES_PER_WAY + 0] ^= 0x01;                // flip a tag bit
    EXPECT_EQ(f.dev.read(l, out, way), NDCDevice::ReadResult::Miss);
}

TEST(NDCDevice, FunctionalAndWriteback)
{
    Fixture f;
    uint8_t in[64], out[64];
    int way;
    NDCLocation l = f.line(3);
    Fixture::fill(in, 1);
    f.dev.write(l, in, true, way);
    uint8_t patch[4] = {9, 9, 9, 9};
    EXPECT_TRUE(f.dev.functionalWrite(l, patch, 8, 4));
    ASSERT_TRUE(f.dev.functionalRead(l, out));
    EXPECT_EQ(out[7], 1);
    EXPECT_EQ(out[8], 9);
    unsigned dirty = 0;
    f.dev.forEachDirty([&](const NDCLocation &d, const uint8_t *data) {
        EXPECT_TRUE(d.sameSet(l));
        EXPECT_EQ(d.tag, l.tag);
        EXPECT_EQ(data[8], 9);
        ++dirty;
    });
    EXPECT_EQ(dirty, 1u);
    f.dev.markAllClean();
    EXPECT_FALSE(f.dev.dirty(l, way));
    f.dev.invalidateAll();
    EXPECT_EQ(f.dev.read(l, out, way), NDCDevice::ReadResult::Miss);
}

TEST(NDCDevice, CleanVictimWithDirtyFlag)
{
    // Phase 4-mini item 2 (diagnostic): paper rule evicts a clean line
    // while a dirty one stays; the flag says so
    Fixture f;
    uint8_t in[64] = {};
    int way;
    for (uint64_t t = 0; t < 16; ++t)
        f.dev.write(f.line(t), in, t == 15, way);   // one dirty line
    EXPECT_EQ(f.dev.write(f.line(16), in, false, way),
              NDCDevice::WriteResult::MissClean);
    EXPECT_TRUE(f.dev.lastCleanVictimWithDirty);

    Fixture g;                                      // all clean
    for (uint64_t t = 0; t < 16; ++t)
        g.dev.write(g.line(t), in, false, way);
    g.dev.write(g.line(16), in, false, way);
    EXPECT_FALSE(g.dev.lastCleanVictimWithDirty);
}

TEST(NDCDevice, DiagnosticLruEvictsLeastRecentlyUsed)
{
    Fixture f;
    f.dev.setReplacement(NDCDevice::Replacement::LRU);
    uint8_t in[64] = {}, out[64];
    int way;
    for (uint64_t t = 0; t < 16; ++t)
        f.dev.write(f.line(t), in, false, way);
    f.dev.read(f.line(0), out, way);                // 1 is now the LRU
    f.dev.write(f.line(16), in, false, way);
    EXPECT_EQ(f.dev.read(f.line(1), out, way), NDCDevice::ReadResult::Miss);
    EXPECT_EQ(f.dev.read(f.line(0), out, way), NDCDevice::ReadResult::Hit);
}

TEST(NDCDevice, DiagnosticRandomIgnoresCleanDirty)
{
    // 15 clean + 1 dirty: the paper rule never evicts the dirty line, the
    // random variant sometimes does
    unsigned dirty_evictions = 0;
    for (int trial = 0; trial < 200; ++trial) {
        Fixture f;
        f.rng.seed(trial);
        f.dev.setReplacement(NDCDevice::Replacement::Random);
        uint8_t in[64] = {};
        int way;
        for (uint64_t t = 0; t < 16; ++t)
            f.dev.write(f.line(t), in, t == 15, way);
        dirty_evictions += f.dev.write(f.line(16), in, false, way) ==
                           NDCDevice::WriteResult::MissDirty;
    }
    EXPECT_GT(dirty_evictions, 0u);
    EXPECT_LT(dirty_evictions, 200u);
}

TEST(NDCDevice, SetOccupancyHistogram)
{
    Fixture f;
    const auto empty = f.dev.setOccupancy();
    ASSERT_EQ(empty.size(), f.map.ways() + 1);
    const uint64_t sets = empty[0];
    EXPECT_EQ(sets, f.map.setsPerPC());
    uint8_t in[64] = {};
    int way;
    for (uint64_t t = 0; t < 3; ++t)
        f.dev.write(f.line(t), in, false, way);
    const auto h = f.dev.setOccupancy();
    EXPECT_EQ(h[3], 1u);
    EXPECT_EQ(h[0], sets - 1);
}
