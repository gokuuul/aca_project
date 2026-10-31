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

#include "mem/alloy_dram_interface.hh"

#include <algorithm>
#include <cstring>
#include <sstream>

#include "base/trace.hh"
#include "debug/Alloy.hh"
#include "debug/AlloyBurst.hh"

namespace gem5
{

namespace memory
{

namespace
{

/** Alloy mapping parameters of one channel from the DRAM geometry of one
 *  of its pseudo-channels and the Alloy params. */
AlloyAddrMap::Params
mapParams(const AlloyDRAMInterfaceParams &p)
{
    AlloyAddrMap::Params m;
    m.lineBytes = AlloyCmd::lineBytes;
    m.tagWordBytes = 8;
    m.rowBytes = p.device_rowbuffer_size * p.devices_per_rank;
    m.burstBytes = p.burst_length * p.device_bus_width / 8 *
                   p.devices_per_rank;
    m.bankGroups = p.bank_groups_per_rank;
    m.banksPerGroup = p.banks_per_rank / p.bank_groups_per_rank;
    m.pseudoChannels = 2;
    m.chanBytes = 2 * p.device_size * p.devices_per_rank *
                  p.ranks_per_channel;
    m.localBytes = p.alloy_local_bytes;
    m.tagBits = p.alloy_tag_bits;
    return m;
}

} // anonymous namespace

AlloyDRAMInterface::AlloyDRAMInterface(const AlloyDRAMInterfaceParams &p)
    : DRAMInterface(p),
      map(mapParams(p)),
      flipEvent([this] { processFlips(); }, name() + ".flipEvent"),
      alloyStats(*this)
{
    // test / fault injection: "tick bank row bit" per flip
    for (const std::string &f : p.alloy_flips) {
        std::istringstream in(f);
        ScheduledFlip sf;
        fatal_if(!(in >> sf.when >> sf.bank >> sf.row >> sf.bit),
                 "Alloy interface %s: alloy_flips entry '%s' is not "
                 "'tick bank row bit'", name(), f);
        scheduledFlips.push_back(sf);
    }
    std::stable_sort(scheduledFlips.begin(), scheduledFlips.end(),
                     [](const ScheduledFlip &a, const ScheduledFlip &b) {
                         return a.when < b.when;
                     });
    fatal_if(p.bank_groups_per_rank == 0,
             "Alloy interface %s needs bank groups", name());
    fatal_if(p.ranks_per_channel != 1,
             "Alloy interface %s: one rank per pseudo-channel", name());
}

void
AlloyDRAMInterface::init()
{
    DRAMInterface::init();
    // the pseudo-channel number is set by the controller (setCtrl); its
    // range must be its own slice of the channel (AlloyAddrMap)
    const AddrRange &r = getAddrRange();
    fatal_if(r.interleaved() || r.start() != pseudoChannel * map.pcBytes() ||
             r.size() != map.pcBytes(),
             "Alloy interface %s (pseudo-channel %d): range %s is not "
             "[%#x, %#x)", name(), pseudoChannel, r.to_string(),
             pseudoChannel * map.pcBytes(),
             (pseudoChannel + 1) * map.pcBytes());
    st = std::make_unique<AlloyStore>(map, pseudoChannel);
    // RowPress flip model (R4, R5): the SAME model as NDC, armed with an
    // injector that flips a bit of a victim row's real TAD bytes
    if (rowPressEnable) {
        enableRowPress([this](unsigned bank, uint64_t row) {
            return injectRowPressFlip(bank, row);
        });
    }
    inform("%s: Alloy pseudo-channel %d, %s", name(), pseudoChannel,
           map.describe());
}

RowPressField
AlloyDRAMInterface::injectRowPressFlip(unsigned gem5_bank, uint64_t row)
{
    AlloyStore::RowStorage s = rowStorage(gem5_bank, row);

    // rowpress_target restricts where the disturbed bit lands (a
    // sensitivity knob). Alloy's metadata is the tag word at the start of
    // each 72 B TAD: bits [0, tagBits) tag, [tagBits] V, [tagBits+1] D.
    if (rowPressTarget == RowPressTarget::Metadata) {
        const unsigned per_tad = map.liveTagBits() + 2;      // tag + V + D
        const uint64_t pick =
            rng->random<uint64_t>(0, map.tadsPerRow() * per_tad - 1);
        const unsigned slot = pick / per_tad;
        const unsigned f = pick % per_tad;
        const uint64_t base = uint64_t(map.tadOffset(slot)) * 8;
        s.bytes[(base + f) / 8] ^= uint8_t(1) << ((base + f) % 8);
        if (f < map.liveTagBits()) return RowPressField::Tag;
        return (f == map.liveTagBits()) ? RowPressField::Valid
                                        : RowPressField::Dirty;
    }
    if (rowPressTarget == RowPressTarget::Data) {
        // a random data byte of a random TAD (skip its 8 B tag word)
        const unsigned slot =
            rng->random<unsigned>(0, map.tadsPerRow() - 1);
        const uint64_t base =
            uint64_t(map.tadOffset(slot) + map.tagWordBytes()) * 8;
        const uint64_t bit = base +
            rng->random<uint64_t>(0, map.lineBytes() * 8 - 1);
        s.bytes[bit / 8] ^= uint8_t(1) << (bit % 8);
        return RowPressField::Data;
    }

    // one uniformly random bit of the victim row's 1 KiB of TAD bytes
    // (tags interleaved with data); classify what it held via fieldOf
    const uint64_t bit = rng->random<uint64_t>(0, s.size * 8 - 1);
    s.bytes[bit / 8] ^= uint8_t(1) << (bit % 8);
    int slot;
    switch (map.fieldOf(bit, slot)) {
      case AlloyField::TagLive:
      case AlloyField::TagUnused: return RowPressField::Tag;
      case AlloyField::Valid:     return RowPressField::Valid;
      case AlloyField::Dirty:     return RowPressField::Dirty;
      case AlloyField::Data:      return RowPressField::Data;
      default:                    return RowPressField::Other;
    }
}

void
AlloyDRAMInterface::startup()
{
    DRAMInterface::startup();
    // skip flips already in the past (a restored checkpoint)
    while (nextFlip < scheduledFlips.size() &&
           scheduledFlips[nextFlip].when < curTick())
        ++nextFlip;
    if (nextFlip < scheduledFlips.size())
        schedule(flipEvent, scheduledFlips[nextFlip].when);
}

void
AlloyDRAMInterface::processFlips()
{
    while (nextFlip < scheduledFlips.size() &&
           scheduledFlips[nextFlip].when <= curTick()) {
        const ScheduledFlip &f = scheduledFlips[nextFlip++];
        flipBit(f.bank, f.row, f.bit);
    }
    if (nextFlip < scheduledFlips.size())
        schedule(flipEvent, scheduledFlips[nextFlip].when);
}

void
AlloyDRAMInterface::flipBit(unsigned gem5_bank, uint64_t row, unsigned bit)
{
    AlloyStore::RowStorage r = rowStorage(gem5_bank, row);
    panic_if(bit >= r.size * 8, "Alloy %s: no bit %d in a row", name(),
             bit);
    r.bytes[bit / 8] ^= uint8_t(1) << (bit % 8);
    int slot;
    const AlloyField f = map.fieldOf(bit, slot);
    ++alloyStats.flips;
    ++alloyStats.flipsByField[unsigned(f)];
    DPRINTF(Alloy, "flip at %llu bank %d row %d bit %d field %s slot %d\n",
            curTick(), gem5_bank, row, bit, alloyFieldName(f), slot);
}

std::pair<Tick, Tick>
AlloyDRAMInterface::doBurstAccess(MemPacket *mem_pkt, Tick next_burst_at,
                                  const std::vector<MemPacketQueue> &queue)
{
    auto cmd = mem_pkt->pkt->getExtension<AlloyCmd>();
    panic_if(!cmd, "Alloy %s: %s has no Alloy command", name(),
             mem_pkt->pkt->print());

    const Bank &bank_ref = ranks[mem_pkt->rank]->banks[mem_pkt->bank];
    const bool row_hit = bank_ref.openRow == mem_pkt->row;
    const bool first = !cmd->decided;

    // normal bank and bus timing (ACT/PRE, tCCD, turnaround)
    Tick cmd_at, next_at;
    std::tie(cmd_at, next_at) =
        DRAMInterface::doBurstAccess(mem_pkt, next_burst_at, queue);
    ++cmd->burstsIssued;
    ++alloyStats.tadBursts;

    DPRINTF(AlloyBurst, "burst %s at %llu set %d burst %d first %d\n",
            AlloyCmd::kindName(cmd->kind), cmd_at, cmd->loc.set,
            cmd->burstsIssued, first);
    if (first)
        decide(mem_pkt, *cmd, cmd_at, row_hit);
    return std::make_pair(cmd_at, next_at);
}

void
AlloyDRAMInterface::decide(MemPacket *mem_pkt, AlloyCmd &cmd, Tick cmd_at,
                           bool row_hit)
{
    PacketPtr pkt = mem_pkt->pkt;
    panic_if(pkt->getSize() != map.windowBytes(),
             "Alloy %s: %s is not one TAD window of %d B", name(),
             pkt->print(), map.windowBytes());
    // the device address must be the TAD window of the command's set
    const AlloyLocation dev = map.decodeDevice(pkt->getAddr());
    panic_if(dev.set != cmd.loc.set || cmd.loc.pc != pseudoChannel,
             "Alloy %s: device address %#x is not the TAD of set %d",
             name(), pkt->getAddr(), cmd.loc.set);

    // Alloy Sec. 4.1: one TAD streams out (or in) per access, decided at
    // its first burst
    cmd.decided = true;
    cmd.issueTick = cmd_at;
    cmd.rowHit = row_hit;

    if (cmd.kind == AlloyCmd::Kind::RD) {
        // Alloy Sec. 4.1: the tag that comes with the data is compared
        // with the line's; the whole stored tag field must match
        const AlloyStore::Tad t = st->readTad(cmd.loc);
        cmd.storedTag = t.tag;
        cmd.storedValid = t.valid;
        cmd.storedDirty = t.dirty;
        std::memcpy(cmd.snapshot.data(), t.line, AlloyCmd::lineBytes);
        if (t.valid && t.tag == cmd.loc.tag) {
            cmd.result = AlloyCmd::Result::Hit;
            ++alloyStats.rdHits;
            if (row_hit)
                ++alloyStats.rdHitsRowHit;
            else
                ++alloyStats.rdHitsRowMiss;
        } else {
            cmd.result = AlloyCmd::Result::Miss;
            ++alloyStats.rdMisses;
            if (row_hit)
                ++alloyStats.rdMissesRowHit;
            if (t.valid)
                ++alloyStats.rdMissValidVictim;
            if (t.valid && t.dirty)
                ++alloyStats.rdMissDirtyVictim;
        }
    } else {
        // a fill (D = 0) or a CPU write (D = 1); only this TAD's 72 B
        // change
        st->writeTad(cmd.loc, true, cmd.dirty, cmd.data.data());
        cmd.result = AlloyCmd::Result::Written;
        ++alloyStats.wrs;
        if (row_hit)
            ++alloyStats.wrsRowHit;
        if (cmd.dirty)
            ++alloyStats.wrsDirty;
    }

    // Alloy trace: one line per command at its DRAM issue tick, in issue
    // order; line addresses are the manager's local line addresses
    DPRINTF(Alloy, "cmd %s at %llu pc %d bg %d bank %d row %d rowid %d "
            "slot %d set %d tag %#x line %#x result %s stored %#x/%d/%d "
            "dirty %d rowhit %d\n", AlloyCmd::kindName(cmd.kind), cmd_at,
            cmd.loc.pc, cmd.loc.bg, cmd.loc.bank, cmd.loc.row,
            cmd.loc.rowId, cmd.loc.slot, cmd.loc.set, cmd.loc.tag,
            map.lineAddr(cmd.loc.set, cmd.loc.tag),
            AlloyCmd::resultName(cmd.result), cmd.storedTag,
            cmd.storedValid, cmd.storedDirty, cmd.dirty, row_hit);
}

AlloyDRAMInterface::AlloyStats::AlloyStats(AlloyDRAMInterface &intf)
    : statistics::Group(&intf, "alloy"),
      ADD_STAT(rdHits, statistics::units::Count::get(), "TAD RD hits"),
      ADD_STAT(rdHitsRowHit, statistics::units::Count::get(),
               "TAD RD hits with a row-buffer hit"),
      ADD_STAT(rdHitsRowMiss, statistics::units::Count::get(),
               "TAD RD hits with a row-buffer miss"),
      ADD_STAT(rdMisses, statistics::units::Count::get(), "TAD RD misses"),
      ADD_STAT(rdMissesRowHit, statistics::units::Count::get(),
               "TAD RD misses with a row-buffer hit"),
      ADD_STAT(rdMissValidVictim, statistics::units::Count::get(),
               "TAD RD misses whose TAD held another valid line"),
      ADD_STAT(rdMissDirtyVictim, statistics::units::Count::get(),
               "TAD RD misses whose TAD held another dirty line"),
      ADD_STAT(wrs, statistics::units::Count::get(), "TAD WRs"),
      ADD_STAT(wrsRowHit, statistics::units::Count::get(),
               "TAD WRs with a row-buffer hit"),
      ADD_STAT(wrsDirty, statistics::units::Count::get(),
               "TAD WRs of CPU writes (D = 1)"),
      ADD_STAT(tadBursts, statistics::units::Count::get(),
               "32 B bursts of TAD accesses (3 per access)"),
      ADD_STAT(flips, statistics::units::Count::get(),
               "bits flipped in this pseudo-channel's rows"),
      ADD_STAT(flipsByField, statistics::units::Count::get(),
               "bits flipped, by what the bit held")
{
    flipsByField.init(unsigned(AlloyField::RowUnused) + 1);
    for (unsigned f = 0; f <= unsigned(AlloyField::RowUnused); ++f)
        flipsByField.subname(f, alloyFieldName(AlloyField(f)));
}

} // namespace memory
} // namespace gem5
