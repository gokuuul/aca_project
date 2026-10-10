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

#include "mem/ndc_device.hh"

#include <cassert>
#include <cstring>

#include "base/logging.hh"

namespace gem5
{

namespace memory
{

namespace
{
constexpr uint8_t FLAG_V = 1;
constexpr uint8_t FLAG_D = 2;
} // anonymous namespace

NDCDevice::NDCDevice(const NDCAddrMap &_map, unsigned _pc,
                     unsigned vb_entries, RandomPick _pick)
    : map(_map), pc(_pc), vbSize(vb_entries), pick(std::move(_pick)),
      data(map.setsPerPC() * map.setBytes(), 0),
      metadata(map.setsPerPC() * map.ways() * METADATA_BYTES_PER_WAY, 0),
      vbs(map.bankGroups())
{
    fatal_if(map.tagBits() > 16,
             "NDCDevice: the stored tag has 16 bits, %d needed",
             map.tagBits());
    fatal_if(vbSize == 0, "NDCDevice: the victim buffer needs entries");
}

uint64_t
NDCDevice::dataOffset(const NDCLocation &loc, unsigned way) const
{
    return map.setInPC(loc) * map.setBytes() + uint64_t(way) * LINE;
}

NDCDevice::RowStorage
NDCDevice::rowStorage(unsigned bg, unsigned bank, uint64_t row)
{
    panic_if(bg >= map.bankGroups() || bank >= map.banksPerGroup() ||
             row >= map.rowsPerBank(), "NDCDevice: no row %d/%d/%d", bg,
             bank, row);
    NDCLocation loc;
    loc.pc = pc;
    loc.bg = bg;
    loc.bank = bank;
    loc.row = row;
    loc.half = 0;           // the row's first set; the others follow it
    RowStorage s;
    s.data = &data[dataOffset(loc, 0)];
    s.dataBytes = uint64_t(map.halves()) * map.setBytes();
    s.metadata = &metadata[metadataOffset(loc, 0)];
    s.metadataBytes = uint64_t(map.halves()) * map.ways() *
                      METADATA_BYTES_PER_WAY;
    return s;
}

uint64_t
NDCDevice::metadataOffset(const NDCLocation &loc, unsigned way) const
{
    return (map.setInPC(loc) * map.ways() + way) * METADATA_BYTES_PER_WAY;
}

bool
NDCDevice::valid(const NDCLocation &loc, unsigned way) const
{
    return metadata[metadataOffset(loc, way) + 2] & FLAG_V;
}

bool
NDCDevice::dirty(const NDCLocation &loc, unsigned way) const
{
    return metadata[metadataOffset(loc, way) + 2] & FLAG_D;
}

uint64_t
NDCDevice::tag(const NDCLocation &loc, unsigned way) const
{
    const uint8_t *m = &metadata[metadataOffset(loc, way)];
    return uint64_t(m[0]) | (uint64_t(m[1]) << 8);
}

void
NDCDevice::setMetadata(const NDCLocation &loc, unsigned way, uint64_t tag,
                       bool v, bool d)
{
    uint8_t *m = &metadata[metadataOffset(loc, way)];
    m[0] = tag & 0xff;
    m[1] = (tag >> 8) & 0xff;
    m[2] = (v ? FLAG_V : 0) | (d ? FLAG_D : 0);
}

int
NDCDevice::findWay(const NDCLocation &loc) const
{
    // tag compare against every way of the set (NDC Sec. IV-A)
    for (unsigned w = 0; w < map.ways(); ++w) {
        if (valid(loc, w) && tag(loc, w) == loc.tag)
            return w;
    }
    return -1;
}

int
NDCDevice::findInVB(const NDCLocation &loc) const
{
    // NDC Sec. IV-C: every RD/WR is also compared with the victim buffer
    const auto &vb = vbs[loc.bg];
    for (int i = int(vb.size()) - 1; i >= 0; --i) {
        if (vb[i].loc.sameSet(loc) && vb[i].loc.tag == loc.tag)
            return i;
    }
    return -1;
}

NDCDevice::ReadResult
NDCDevice::read(const NDCLocation &loc, uint8_t *out, int &way)
{
    // NDC_TASK Sec. 7.2: a hit in the set wins over the victim buffer
    way = findWay(loc);
    if (way >= 0) {
        std::memcpy(out, &data[dataOffset(loc, way)], LINE);
        touch(loc, way);
        return ReadResult::Hit;
    }
    int vb_idx = findInVB(loc);
    if (vb_idx >= 0) {
        std::memcpy(out, vbs[loc.bg][vb_idx].data, LINE);
        return ReadResult::VBHit;
    }
    return ReadResult::Miss;
}

NDCDevice::WriteResult
NDCDevice::write(const NDCLocation &loc, const uint8_t *in, bool d,
                 int &way, uint64_t *victim_tag)
{
    way = findWay(loc);
    WriteResult result = WriteResult::Hit;
    lastCleanVictimWithDirty = false;
    if (way >= 0) {
        // write hit: keep D if the line was already dirty (a fill never
        // hits: it follows an RD miss, but keep the rule simple and safe)
        d = d || dirty(loc, way);
    } else {
        std::vector<unsigned> invalid, clean, dirty_ways;
        for (unsigned w = 0; w < map.ways(); ++w) {
            if (!valid(loc, w))
                invalid.push_back(w);
            else if (!dirty(loc, w))
                clean.push_back(w);
            else
                dirty_ways.push_back(w);
        }
        if (!invalid.empty()) {
            way = invalid[pick(invalid.size())];
        } else if (replacement == Replacement::Paper) {
            // NDC Sec. IV-C: victim priority invalid > clean > dirty,
            // random inside the class
            const std::vector<unsigned> &cls =
                !clean.empty() ? clean : dirty_ways;
            way = cls[pick(cls.size())];
        } else if (replacement == Replacement::Random) {
            way = pick(map.ways());     // diagnostic: ignores clean/dirty
        } else {
            way = 0;                    // diagnostic: least recently used
            for (unsigned w = 1; w < map.ways(); ++w) {
                if (lastUse[metadataOffset(loc, w) / METADATA_BYTES_PER_WAY] <
                    lastUse[metadataOffset(loc, way) /
                            METADATA_BYTES_PER_WAY])
                    way = w;
            }
        }
        lastCleanVictimWithDirty = invalid.empty() && !dirty(loc, way) &&
                                   !dirty_ways.empty();
        if (victim_tag && invalid.empty())
            *victim_tag = tag(loc, way);
        if (!invalid.empty()) {
            result = WriteResult::MissInvalid;
        } else if (!dirty(loc, way)) {
            result = WriteResult::MissClean;
        } else {
            // NDC Sec. IV-C: the dirty victim (data + metadata) moves to
            // the victim buffer of the bank group before the new data is
            // written
            auto &vb = vbs[loc.bg];
            panic_if(vb.size() >= vbSize,
                     "NDC victim buffer of bank group %d overflowed "
                     "(credits must prevent this)", loc.bg);
            Victim v;
            v.loc = loc;
            v.loc.tag = tag(loc, way);
            std::memcpy(v.data, &data[dataOffset(loc, way)], LINE);
            vb.push_back(v);
            result = WriteResult::MissDirty;
        }
    }
    std::memcpy(&data[dataOffset(loc, way)], in, LINE);
    setMetadata(loc, way, loc.tag, true, d);
    touch(loc, way);
    return result;
}

void
NDCDevice::setReplacement(Replacement r)
{
    replacement = r;
    if (r == Replacement::LRU)
        lastUse.assign(metadata.size() / METADATA_BYTES_PER_WAY, 0);
}

void
NDCDevice::touch(const NDCLocation &loc, unsigned way)
{
    if (replacement == Replacement::LRU)
        lastUse[metadataOffset(loc, way) / METADATA_BYTES_PER_WAY] =
            ++useClock;
}

std::vector<uint64_t>
NDCDevice::setOccupancy() const
{
    const unsigned ways = map.ways();
    std::vector<uint64_t> hist(ways + 1, 0);
    for (uint64_t s = 0; s < map.setsPerPC(); ++s) {
        unsigned n = 0;
        for (unsigned w = 0; w < ways; ++w)
            n += metadata[(s * ways + w) * METADATA_BYTES_PER_WAY + 2] &
                 FLAG_V;
        ++hist[n];
    }
    return hist;
}

bool
NDCDevice::rescue(unsigned bg, Victim &out)
{
    auto &vb = vbs[bg];
    if (vb.empty())
        return false;
    out = vb.front();
    vb.pop_front();
    rescued.push_back(out);
    return true;
}

void
NDCDevice::delivered(const NDCLocation &loc, uint8_t *out)
{
    for (auto it = rescued.begin(); it != rescued.end(); ++it) {
        if (it->loc.sameSet(loc) && it->loc.tag == loc.tag) {
            std::memcpy(out, it->data, LINE);
            rescued.erase(it);
            return;
        }
    }
    panic("NDCDevice: delivered victim tag %#x is not in flight", loc.tag);
}

bool
NDCDevice::functionalRead(const NDCLocation &loc, uint8_t *out) const
{
    int way = findWay(loc);
    if (way >= 0) {
        std::memcpy(out, &data[dataOffset(loc, way)], LINE);
        return true;
    }
    int vb_idx = findInVB(loc);
    if (vb_idx >= 0) {
        std::memcpy(out, vbs[loc.bg][vb_idx].data, LINE);
        return true;
    }
    for (auto it = rescued.rbegin(); it != rescued.rend(); ++it) {
        if (it->loc.sameSet(loc) && it->loc.tag == loc.tag) {
            std::memcpy(out, it->data, LINE);
            return true;
        }
    }
    return false;
}

bool
NDCDevice::functionalWrite(const NDCLocation &loc, const uint8_t *in,
                           unsigned offset, unsigned size)
{
    assert(offset + size <= LINE);
    bool found = false;
    int way = findWay(loc);
    if (way >= 0) {
        std::memcpy(&data[dataOffset(loc, way) + offset], in, size);
        found = true;
    }
    for (auto &v : vbs[loc.bg]) {
        if (v.loc.sameSet(loc) && v.loc.tag == loc.tag) {
            std::memcpy(v.data + offset, in, size);
            found = true;
        }
    }
    for (auto &v : rescued) {
        if (v.loc.sameSet(loc) && v.loc.tag == loc.tag) {
            std::memcpy(v.data + offset, in, size);
            found = true;
        }
    }
    return found;
}

void
NDCDevice::forEachDirty(
    const std::function<void(const NDCLocation &, const uint8_t *)> &fn)
    const
{
    // in flight and victim buffers first (older copies), then the sets
    // (newest)
    for (const auto &v : rescued)
        fn(v.loc, v.data);
    for (const auto &vb : vbs) {
        for (const auto &v : vb)
            fn(v.loc, v.data);
    }
    for (uint64_t s = 0; s < map.setsPerPC(); ++s) {
        for (unsigned w = 0; w < map.ways(); ++w) {
            const uint8_t *m =
                &metadata[(s * map.ways() + w) * METADATA_BYTES_PER_WAY];
            if ((m[2] & FLAG_V) && (m[2] & FLAG_D)) {
                NDCLocation loc = map.setLocation(pc, s);
                loc.tag = uint64_t(m[0]) | (uint64_t(m[1]) << 8);
                fn(loc, &data[s * map.setBytes() + w * LINE]);
            }
        }
    }
}

void
NDCDevice::markAllClean()
{
    for (uint64_t i = 2; i < metadata.size(); i += METADATA_BYTES_PER_WAY)
        metadata[i] &= ~FLAG_D;
    for (auto &vb : vbs)
        vb.clear();
    rescued.clear();
}

void
NDCDevice::invalidateAll()
{
    for (uint64_t i = 2; i < metadata.size(); i += METADATA_BYTES_PER_WAY)
        metadata[i] &= ~(FLAG_V | FLAG_D);
}

} // namespace memory
} // namespace gem5
