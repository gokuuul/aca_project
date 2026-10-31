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

#include "mem/ndc_dram_interface.hh"

#include <algorithm>
#include <cstring>
#include <string>

#include "base/cprintf.hh"
#include "base/trace.hh"
#include "debug/NDC.hh"
#include "debug/NDCBurst.hh"
#include "mem/ndc_hbm_ctrl.hh"

namespace gem5
{

namespace memory
{

namespace
{

/** NDC mapping parameters from the DRAM geometry and the NDC params. */
NDCAddrMap::Params
mapParams(const NDCDRAMInterfaceParams &p)
{
    NDCAddrMap::Params m;
    m.ways = p.ndc_ways;
    m.lineBytes = NDCDevice::LINE;
    m.rowBytes = p.device_rowbuffer_size * p.devices_per_rank;
    m.bankGroups = p.bank_groups_per_rank;
    m.banksPerGroup = p.banks_per_rank / p.bank_groups_per_rank;
    m.pseudoChannels = 2;
    m.pcBytes = p.device_size * p.devices_per_rank * p.ranks_per_channel;
    m.localBytes = p.ndc_local_bytes;
    m.pageBits = p.ndc_page_bits;
    m.pcBit = p.ndc_pc_bit;
    m.bg0Bit = p.ndc_bg0_bit;
    return m;
}

/** One-word result for the NDC trace. */
const char *
traceResult(NDCCmd::Result r)
{
    switch (r) {
      case NDCCmd::Result::Hit: return "hit";
      case NDCCmd::Result::VBHit: return "vbhit";
      case NDCCmd::Result::Miss: return "miss";
      case NDCCmd::Result::WrHit: return "wrhit";
      case NDCCmd::Result::WrMissInvalid: return "invalid";
      case NDCCmd::Result::WrMissClean: return "clean";
      case NDCCmd::Result::WrMissDirty: return "dirty";
      case NDCCmd::Result::Rescued: return "rescued";
      default: return "none";
    }
}

bool
isRes(const MemPacket *pkt)
{
    return pkt->pkt->getExtension<NDCCmd>()->kind == NDCCmd::Kind::RES;
}

NDCDevice::Replacement
replacementOf(const std::string &name)
{
    if (name == "paper")
        return NDCDevice::Replacement::Paper;
    if (name == "random")
        return NDCDevice::Replacement::Random;
    fatal_if(name != "lru", "ndc_diag_replacement: paper, random or lru, "
             "not %s", name);
    return NDCDevice::Replacement::LRU;
}

} // anonymous namespace

NDCDRAMInterface::NDCDRAMInterface(const NDCDRAMInterfaceParams &p)
    : DRAMInterface(p),
      map(mapParams(p)),
      vbSize(p.ndc_vb_entries),
      replacement(replacementOf(p.ndc_diag_replacement)),
      compareDelay(p.ndc_compare_delay),
      tagBeats(p.ndc_tag_beats),
      dirtyEvictExtraDelay(p.ndc_dirty_evict_extra_delay),
      rng(Random::genRandom(p.ndc_seed)),
      lastColAt(p.bank_groups_per_rank, 0),
      lastColWrite(p.bank_groups_per_rank, false),
      lastColValid(p.bank_groups_per_rank, false),
      ndcStats(*this)
{
    fatal_if(p.bank_groups_per_rank == 0,
             "NDC interface %s needs bank groups (one victim buffer each)",
             name());
    fatal_if(p.burst_length * p.device_bus_width / 8 * 2 != NDCDevice::LINE,
             "NDC interface %s: a 64 B line must be two bursts", name());
}

void
NDCDRAMInterface::init()
{
    DRAMInterface::init();
    // the pseudo-channel number is set by the controller (setCtrl)
    dev = std::make_unique<NDCDevice>(
        map, pseudoChannel, vbSize,
        [this](unsigned n) { return rng->random<unsigned>(0, n - 1); });
    dev->setReplacement(replacement);
    // RowPress flip model (R4, R5): arm the shared model with an injector
    // that flips a bit of a victim row's real data/metadata bytes
    if (rowPressEnable) {
        enableRowPress([this](unsigned bank, uint64_t row) {
            return injectRowPressFlip(bank, row);
        });
    }
    inform("%s: NDC pseudo-channel %d, %s", name(), pseudoChannel,
           map.describe());
}

RowPressField
NDCDRAMInterface::injectRowPressFlip(unsigned gem5_bank, uint64_t row)
{
    NDCDevice::RowStorage s = rowStorage(gem5_bank, row);
    const uint64_t data_bits = s.dataBytes * 8;

    // rowpress_target restricts where the disturbed bit lands (a
    // sensitivity knob): metadata = a live tag/valid/dirty bit of a random
    // way; data = a random data bit; all = uniform over the whole row
    if (rowPressTarget == RowPressTarget::Metadata) {
        // live metadata bits per way: the tag (map.tagBits()), V, D
        const unsigned ways = s.metadataBytes /
            NDCDevice::METADATA_BYTES_PER_WAY;
        const unsigned tagb = map.tagBits();
        const unsigned per_way = tagb + 2;              // tag + V + D
        const uint64_t pick = rng->random<uint64_t>(0, ways * per_way - 1);
        const unsigned way = pick / per_way;
        const unsigned f = pick % per_way;
        uint8_t *m = &s.metadata[way * NDCDevice::METADATA_BYTES_PER_WAY];
        if (f < tagb) {                                  // a tag bit
            m[f / 8] ^= uint8_t(1) << (f % 8);
            return RowPressField::Tag;
        }
        // byte 2 holds V (bit 0) and D (bit 1) (ndc_device.cc)
        m[2] ^= uint8_t(1) << (f - tagb);
        return (f == tagb) ? RowPressField::Valid : RowPressField::Dirty;
    }
    if (rowPressTarget == RowPressTarget::Data) {
        const uint64_t bit = rng->random<uint64_t>(0, data_bits - 1);
        s.data[bit / 8] ^= uint8_t(1) << (bit % 8);
        return RowPressField::Data;
    }

    // one uniformly random bit of the victim row (data + metadata), as
    // the real device would be disturbed; classify what it held
    const uint64_t total = data_bits + s.metadataBytes * 8;
    const uint64_t bit = rng->random<uint64_t>(0, total - 1);
    if (bit < data_bits) {
        s.data[bit / 8] ^= uint8_t(1) << (bit % 8);
        return RowPressField::Data;
    }
    const uint64_t mb = bit - data_bits;
    s.metadata[mb / 8] ^= uint8_t(1) << (mb % 8);
    // metadata is METADATA_BYTES_PER_WAY per way: bytes 0-1 tag, byte 2
    // holds V (bit 0) and D (bit 1), the rest unused (ndc_device.cc)
    const unsigned byte_in_way = (mb / 8) % NDCDevice::METADATA_BYTES_PER_WAY;
    if (byte_in_way < 2)
        return RowPressField::Tag;
    if (byte_in_way == 2) {
        if (mb % 8 == 0) return RowPressField::Valid;
        if (mb % 8 == 1) return RowPressField::Dirty;
    }
    return RowPressField::Other;
}

bool
NDCDRAMInterface::creditBlocked(const MemPacket *pkt) const
{
    if (pkt->isRead())
        return false;
    auto cmd = pkt->pkt->getExtension<NDCCmd>();
    // the second burst of a WR: the credit was taken at the first
    if (cmd->decided)
        return false;
    // NDC Sec. IV-C, Fig. 12: a WR needs a credit of its bank group
    if (ndcCtrl->hasCredit(pseudoChannel, cmd->loc.bg))
        return false;
    if (cmd->creditWaitStart == MaxTick)
        cmd->creditWaitStart = curTick();
    return true;
}

bool
NDCDRAMInterface::burstReady(MemPacket *pkt) const
{
    return DRAMInterface::burstReady(pkt) && !creditBlocked(pkt);
}

std::pair<MemPacketQueue::iterator, Tick>
NDCDRAMInterface::chooseNextFRFCFS(MemPacketQueue &queue,
                                   Tick min_col_at) const
{
    // NDC_TASK Sec. 7.3: a waiting RES goes first in read mode, oldest
    // first (it needs no bank, so only the rank state matters)
    for (auto i = queue.begin(); i != queue.end(); ++i) {
        MemPacket *p = *i;
        if (p->pseudoChannel == pseudoChannel && p->isRead() && isRes(p) &&
            DRAMInterface::burstReady(p)) {
            return std::make_pair(i, min_col_at);
        }
    }

    // NDC_TASK Sec. 7.3: a WR without a credit is not a candidate. Take
    // such WRs out before FR-FCFS: its bank-preparation search
    // (minBankPrep) looks at every queued packet, so a blocked WR could
    // otherwise hide a ready one.
    MemPacketQueue eligible;
    bool any_blocked = false;
    for (MemPacket *p : queue) {
        if (p->pseudoChannel == pseudoChannel && creditBlocked(p))
            any_blocked = true;
        else
            eligible.push_back(p);
    }
    if (!any_blocked)
        return DRAMInterface::chooseNextFRFCFS(queue, min_col_at);

    auto [sel, col_at] = DRAMInterface::chooseNextFRFCFS(eligible,
                                                         min_col_at);
    if (sel == eligible.end())
        return std::make_pair(queue.end(), col_at);
    return std::make_pair(std::find(queue.begin(), queue.end(), *sel),
                          col_at);
}

void
NDCDRAMInterface::noteColumn(unsigned bg, Tick cmd_at, bool is_write)
{
    if (!lastColValid[bg] || cmd_at >= lastColAt[bg]) {
        lastColAt[bg] = cmd_at;
        lastColWrite[bg] = is_write;
        lastColValid[bg] = true;
    }
}

void
NDCDRAMInterface::decide(MemPacket *mem_pkt, NDCCmd &cmd, Tick cmd_at,
                         bool row_hit)
{
    PacketPtr pkt = mem_pkt->pkt;
    panic_if(pkt->getSize() != NDCDevice::LINE ||
             (pkt->getAddr() % NDCDevice::LINE) != 0,
             "NDC %s: %s is not one aligned 64 B line", name(),
             pkt->print());
    // the device address must be the set the manager computed
    NDCLocation set = map.decodeDevice(pkt->getAddr());
    panic_if(!set.sameSet(cmd.loc) || cmd.loc.pc != pseudoChannel,
             "NDC %s: device address %#x is not the set of the command",
             name(), pkt->getAddr());

    // NDC_TASK Sec. 7.2: one decision per 64 B access, at the first burst
    cmd.decided = true;
    cmd.issueTick = cmd_at;
    const unsigned bg = cmd.loc.bg;
    uint64_t victim_tag = 0;

    if (cmd.kind == NDCCmd::Kind::RD) {
        // NDC Sec. IV-A: tag compare with every way, then the victim
        // buffer (Sec. IV-C); a hit snapshots the line into the packet
        switch (dev->read(cmd.loc, pkt->getPtr<uint8_t>(), cmd.way)) {
          case NDCDevice::ReadResult::Hit:
            cmd.result = NDCCmd::Result::Hit;
            ++ndcStats.rdHits;
            if (row_hit)
                ++ndcStats.rdHitsRowHit;
            else
                ++ndcStats.rdHitsRowMiss;
            break;
          case NDCDevice::ReadResult::VBHit:
            cmd.result = NDCCmd::Result::VBHit;
            ++ndcStats.rdVBHits;
            break;
          case NDCDevice::ReadResult::Miss:
            cmd.result = NDCCmd::Result::Miss;
            ++ndcStats.rdMisses;
            break;
        }
    } else {
        assert(cmd.kind == NDCCmd::Kind::WR);
        // NDC Sec. IV-C: hit way, else victim invalid > clean > dirty; a
        // dirty victim moves to the bank group's victim buffer first
        switch (dev->write(cmd.loc, pkt->getConstPtr<uint8_t>(), cmd.dirty,
                           cmd.way, &victim_tag)) {
          case NDCDevice::WriteResult::Hit:
            cmd.result = NDCCmd::Result::WrHit;
            ++ndcStats.wrHits;
            if (row_hit)
                ++ndcStats.wrHitsRowHit;
            break;
          case NDCDevice::WriteResult::MissInvalid:
            cmd.result = NDCCmd::Result::WrMissInvalid;
            ++ndcStats.wrMissInvalid;
            break;
          case NDCDevice::WriteResult::MissClean:
            cmd.result = NDCCmd::Result::WrMissClean;
            ++ndcStats.wrMissClean;
            if (dev->lastCleanVictimWithDirty)
                ++ndcStats.cleanVictimsWithDirty;
            break;
          case NDCDevice::WriteResult::MissDirty:
            cmd.result = NDCCmd::Result::WrMissDirty;
            ++ndcStats.wrMissDirty;
            break;
        }
        const unsigned occ = dev->vbOccupancy(bg);
        ndcStats.vbOccupancy.sample(occ);
        if (occ > ndcStats.vbOccupancyMax.value())
            ndcStats.vbOccupancyMax = occ;
    }

    // NDC trace (NDC_TASK Sec. 8, T3.10): one line per command at its
    // DRAM issue tick; addresses are the manager's local line addresses
    std::string victim = "-";
    if (cmd.result == NDCCmd::Result::WrMissClean ||
        cmd.result == NDCCmd::Result::WrMissDirty) {
        NDCLocation v = cmd.loc;
        v.tag = victim_tag;
        victim = csprintf("%#x/%#x", victim_tag, map.lineAddr(v));
    }
    DPRINTF(NDC, "cmd %s at %llu pc %d bg %d bank %d row %d half %d set %d "
            "tag %#x line %#x result %s way %d dirty %d rowhit %d victim %s "
            "vb %d\n", NDCCmd::kindName(cmd.kind), cmd_at, cmd.loc.pc, bg,
            cmd.loc.bank, cmd.loc.row, cmd.loc.half, map.setInPC(cmd.loc),
            cmd.loc.tag, map.lineAddr(cmd.loc), traceResult(cmd.result),
            cmd.way, cmd.dirty, row_hit, victim, dev->vbOccupancy(bg));
}

std::pair<Tick, Tick>
NDCDRAMInterface::doBurstAccess(MemPacket *mem_pkt, Tick next_burst_at,
                                const std::vector<MemPacketQueue> &queue)
{
    auto cmd = mem_pkt->pkt->getExtension<NDCCmd>();
    panic_if(!cmd, "NDC %s: %s has no NDC command", name(),
             mem_pkt->pkt->print());

    if (cmd->kind == NDCCmd::Kind::RES)
        return resBurstAccess(mem_pkt, *cmd, next_burst_at);

    const Bank &bank_ref = ranks[mem_pkt->rank]->banks[mem_pkt->bank];
    const bool row_hit = bank_ref.openRow == mem_pkt->row;
    const bool first = !cmd->decided;

    // normal bank and bus timing (ACT/PRE, tCCD, turnaround), D2
    Tick cmd_at, next_at;
    std::tie(cmd_at, next_at) =
        DRAMInterface::doBurstAccess(mem_pkt, next_burst_at, queue);
    noteColumn(bank_ref.bankgr, cmd_at, !mem_pkt->isRead());

    DPRINTF(NDCBurst, "burst %s at %llu line %#x first %d\n",
            NDCCmd::kindName(cmd->kind), cmd_at, map.lineAddr(cmd->loc),
            first);
    if (first) {
        decide(mem_pkt, *cmd, cmd_at, row_hit);
        // Q8 (A0.6): optional extra bus beats to send the tag, off by
        // default
        next_at += tagBeats * tCK / 2;
    }

    if (mem_pkt->isRead()) {
        const Tick old_ready = mem_pkt->readyTime;
        if (cmd->result == NDCCmd::Result::Miss) {
            // NDC Sec. IV-A, D2: on a miss neither RD burst uses the data
            // bus; the miss response comes CL - 1 + 1.25 ns after the
            // first RD
            mem_pkt->readyTime = std::max(curTick(),
                                          cmd->issueTick + crDelay());
            stats.dramBytesRead -= burstSize;
            ++ndcStats.rdMissBursts;
        } else {
            // NDC Sec. IV-A: hit data at CL + 1.25 ns
            mem_pkt->readyTime += compareDelay;
        }
        stats.totMemAccLat -= old_ready - mem_pkt->entryTime;
        stats.totMemAccLat += mem_pkt->readyTime - mem_pkt->entryTime;
    } else if (first && cmd->result == NDCCmd::Result::WrMissDirty &&
               dirtyEvictExtraDelay > 0) {
        // Q14: optional extra same-bank-group gap after a WR that moved a
        // dirty victim (the paper says it fits in tCCD_L_WR; default 0)
        for (auto &b : ranks[mem_pkt->rank]->banks) {
            if (b.bankgr != bank_ref.bankgr)
                continue;
            b.rdAllowedAt = std::max(b.rdAllowedAt, cmd_at +
                std::max(tCCD_L, wrToRdDlySameBG) + dirtyEvictExtraDelay);
            b.wrAllowedAt = std::max(b.wrAllowedAt,
                cmd_at + tCCD_L_WR + dirtyEvictExtraDelay);
        }
    }
    return std::make_pair(cmd_at, next_at);
}

std::pair<Tick, Tick>
NDCDRAMInterface::resBurstAccess(MemPacket *mem_pkt, NDCCmd &cmd,
                                 Tick next_burst_at)
{
    Rank &rank_ref = *ranks[mem_pkt->rank];
    assert(rank_ref.inRefIdleState());
    if (rank_ref.inLowPowerState) {
        assert(rank_ref.pwrState != PWR_SREF);
        rank_ref.scheduleWakeUpEvent(tXP);
    }

    const unsigned bg = cmd.loc.bg;
    const Tick burst_gap = tBURST_MIN;

    // NDC_TASK Sec. 7.3: RES needs no ACT/PRE and leaves the rows open, but
    // it is a read-direction column transfer: tCCD to its bank group and
    // the write-to-read turnaround after writes (same table as the base
    // doBurstAccess)
    Tick cmd_at = std::max(next_burst_at, curTick());
    for (unsigned g = 0; g < lastColAt.size(); ++g) {
        if (!lastColValid[g])
            continue;
        Tick gap;
        if (g == bg)
            gap = lastColWrite[g] ? std::max(tCCD_L, wrToRdDlySameBG)
                                  : tCCD_L;
        else
            gap = lastColWrite[g] ? writeToReadDelay() : burst_gap;
        cmd_at = std::max(cmd_at, lastColAt[g] + gap);
    }
    cmd_at = ctrl->verifySingleCmd(cmd_at, maxCommandsPerWindow, false);

    if (!cmd.decided) {
        // NDC Sec. IV-C: read one victim (data + metadata) out of the bank
        // group's victim buffer, oldest first
        cmd.decided = true;
        cmd.issueTick = cmd_at;
        NDCDevice::Victim v;
        panic_if(!dev->rescue(bg, v),
                 "NDC %s: RES for bank group %d with an empty victim buffer",
                 name(), bg);
        std::memcpy(mem_pkt->pkt->getPtr<uint8_t>(), v.data,
                    NDCDevice::LINE);
        cmd.loc = v.loc;
        cmd.result = NDCCmd::Result::Rescued;
        ++ndcStats.resIssued;
        DPRINTF(NDC, "cmd RES at %llu pc %d bg %d bank %d row %d half %d "
                "set %d tag %#x line %#x result rescued way -1 dirty 1 "
                "rowhit 0 victim - vb %d\n", cmd_at, cmd.loc.pc, bg,
                cmd.loc.bank, cmd.loc.row, cmd.loc.half,
                map.setInPC(cmd.loc), cmd.loc.tag, map.lineAddr(cmd.loc),
                dev->vbOccupancy(bg));
    }

    DPRINTF(NDCBurst, "burst RES at %llu line %#x first %d\n", cmd_at,
            map.lineAddr(cmd.loc), cmd.burstsIssued == 0);
    // NDC_TASK Sec. 7.3: RES latency CL (assumption)
    mem_pkt->readyTime = cmd_at + tRL + tBURST;
    rank_ref.lastBurstTick = cmd_at;

    // later column commands see this read-direction burst, as after a RD
    for (int j = 0; j < ranksPerChannel; j++) {
        for (auto &b : ranks[j]->banks) {
            Tick to_rd, to_wr;
            if (j != mem_pkt->rank) {
                to_rd = to_wr = rankToRankDelay();
            } else if (bankGroupArch && b.bankgr == bg) {
                to_rd = tCCD_L;
                to_wr = std::max(tCCD_L, rdToWrDlySameBG);
            } else {
                to_rd = burst_gap;
                to_wr = readToWriteDelay();
            }
            b.rdAllowedAt = std::max(b.rdAllowedAt, cmd_at + to_rd);
            b.wrAllowedAt = std::max(b.wrAllowedAt, cmd_at + to_wr);
        }
    }
    noteColumn(bg, cmd_at, false);
    activeRank = mem_pkt->rank;

    // the response queue entry is an outstanding rank event, as for a RD
    ++rank_ref.outstandingEvents;
    stats.readBursts++;
    stats.dramBytesRead += burstSize;
    stats.totMemAccLat += mem_pkt->readyTime - mem_pkt->entryTime;
    stats.totQLat += cmd_at - mem_pkt->entryTime;
    stats.totBusLat += tBURST;

    return std::make_pair(cmd_at, cmd_at + burst_gap);
}

NDCDRAMInterface::NDCStats::NDCStats(NDCDRAMInterface &intf)
    : statistics::Group(&intf, "ndc"),
      intf(intf),
      ADD_STAT(rdHits, statistics::units::Count::get(),
               "RD hits in the set"),
      ADD_STAT(rdHitsRowHit, statistics::units::Count::get(),
               "RD hits in the set with a row-buffer hit"),
      ADD_STAT(rdHitsRowMiss, statistics::units::Count::get(),
               "RD hits in the set with a row-buffer miss"),
      ADD_STAT(rdVBHits, statistics::units::Count::get(),
               "RD hits in the victim buffer"),
      ADD_STAT(rdMisses, statistics::units::Count::get(), "RD misses"),
      ADD_STAT(rdMissBursts, statistics::units::Count::get(),
               "RD bursts of misses (no data bus)"),
      ADD_STAT(wrHits, statistics::units::Count::get(), "WR hits"),
      ADD_STAT(wrHitsRowHit, statistics::units::Count::get(),
               "WR hits with a row-buffer hit"),
      ADD_STAT(wrMissInvalid, statistics::units::Count::get(),
               "WR misses into an invalid way"),
      ADD_STAT(wrMissClean, statistics::units::Count::get(),
               "WR misses with a clean eviction"),
      ADD_STAT(wrMissDirty, statistics::units::Count::get(),
               "WR misses with a dirty eviction (victim buffer)"),
      ADD_STAT(resIssued, statistics::units::Count::get(),
               "RES commands issued"),
      ADD_STAT(vbOccupancy, statistics::units::Count::get(),
               "victim buffer occupancy of the bank group after each WR"),
      ADD_STAT(vbOccupancyMax, statistics::units::Count::get(),
               "largest victim buffer occupancy"),
      ADD_STAT(cleanVictimsWithDirty, statistics::units::Count::get(),
               "WR misses that evicted a clean line while the set held "
               "dirty lines (diagnostic)"),
      ADD_STAT(setOccupancy, statistics::units::Count::get(),
               "sets holding n valid lines, n = 0..ways, at the dump "
               "(diagnostic)")
{
    vbOccupancy.init(0, intf.vbSize, 1);
    setOccupancy.init(intf.map.ways() + 1);
}

void
NDCDRAMInterface::NDCStats::preDumpStats()
{
    statistics::Group::preDumpStats();
    if (!intf.dev)
        return;
    const std::vector<uint64_t> hist = intf.dev->setOccupancy();
    for (size_t n = 0; n < hist.size(); ++n)
        setOccupancy[n] = hist[n];
}

} // namespace memory
} // namespace gem5
