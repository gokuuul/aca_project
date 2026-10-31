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

/**
 * @file
 * One NDC HBM3 pseudo-channel: a DRAMInterface with the NDC device logic
 * "inside the DRAM" (NDC_TASK Sec. 7.2).
 *
 * Every RD/WR keeps gem5's normal bank and bus timing (the base
 * doBurstAccess; every ACT stays on the normal path, Sec. 7.1). At the
 * first 32 B burst of a 64 B access the device decides (tag compare, victim
 * choice, data and metadata update, data snapshot) and records the result
 * in the packet's NDCCmd; the second burst is timing only (Sec. 7.2, D2).
 * RES has its own bus-only path: no ACT/PRE, rows stay open (Sec. 7.3).
 *
 * The cache data and metadata are real bytes in the NDCDevice owned by
 * this interface. The interface's own AbstractMemory is null: its range is
 * interleaved on the pseudo-channel bit and is not in the system address
 * map, which gem5's PhysicalMemory cannot back (assumption A3.5).
 */

#ifndef __MEM_NDC_DRAM_INTERFACE_HH__
#define __MEM_NDC_DRAM_INTERFACE_HH__

#include <memory>
#include <vector>

#include "base/random.hh"
#include "base/statistics.hh"
#include "mem/dram_interface.hh"
#include "mem/ndc_addr_map.hh"
#include "mem/ndc_cmd.hh"
#include "mem/ndc_device.hh"
#include "params/NDCDRAMInterface.hh"

namespace gem5
{

namespace memory
{

class NDCHBMCtrl;

class NDCDRAMInterface : public DRAMInterface
{
  public:
    NDCDRAMInterface(const NDCDRAMInterfaceParams &p);

    void init() override;

    /** The NDC controller, for the credit check in burstReady. */
    void setNDCCtrl(const NDCHBMCtrl *c) { ndcCtrl = c; }

    NDCDevice &device() { return *dev; }

    /** NDC_TASK Sec. 7.1: data and metadata bytes of a DRAM row, given as
     *  gem5 sees it at an ACT (its bank number, bank * bank_groups + bank
     *  group, and row) in this interface's channel and pseudo-channel. A
     *  RowHammer/RowPress model flips bits through this, not through the
     *  (null) backing store. */
    NDCDevice::RowStorage
    rowStorage(unsigned gem5_bank, uint64_t row)
    {
        return dev->rowStorage(gem5_bank % map.bankGroups(),
                               gem5_bank / map.bankGroups(), row);
    }
    const NDCAddrMap &addrMap() const { return map; }
    unsigned vbEntries() const { return vbSize; }

    /** RowPress injector (R4): flip one bit of a victim row's real
     *  data/metadata bytes, return the field it held. */
    RowPressField injectRowPressFlip(unsigned gem5_bank, uint64_t row);

    /** Cache response (CR pin) delay after the column command:
     *  CL - 1 tCK + compare delay (NDC_TASK Sec. 4.2, 7.3). */
    Tick crDelay() const { return tRL - tCK + compareDelay; }

    /** A WR that has not issued yet and whose bank group has no credit. */
    bool creditBlocked(const MemPacket *pkt) const;

    std::pair<Tick, Tick>
    doBurstAccess(MemPacket *mem_pkt, Tick next_burst_at,
                  const std::vector<MemPacketQueue> &queue) override;

    bool burstReady(MemPacket *pkt) const override;

    std::pair<MemPacketQueue::iterator, Tick>
    chooseNextFRFCFS(MemPacketQueue &queue, Tick min_col_at) const override;

  private:
    /** Tag compare, victim choice, data and metadata update, snapshot;
     *  once per 64 B access, at its first burst (NDC_TASK Sec. 7.2). */
    void decide(MemPacket *mem_pkt, NDCCmd &cmd, Tick cmd_at, bool row_hit);

    /** RES burst: bus timing only, no ACT/PRE (NDC_TASK Sec. 7.3). */
    std::pair<Tick, Tick> resBurstAccess(MemPacket *mem_pkt, NDCCmd &cmd,
                                         Tick next_burst_at);

    /** Remember the last column command of each bank group, so a RES can
     *  respect tCCD and the bus turnaround without a bank. */
    void noteColumn(unsigned bg, Tick cmd_at, bool is_write);

    const NDCAddrMap map;
    const unsigned vbSize;
    const NDCDevice::Replacement replacement;
    const Tick compareDelay;
    const unsigned tagBeats;
    const Tick dirtyEvictExtraDelay;
    Random::RandomPtr rng;
    /** Built in init(), once the pseudo-channel number is known. */
    std::unique_ptr<NDCDevice> dev;
    const NDCHBMCtrl *ndcCtrl = nullptr;

    std::vector<Tick> lastColAt;
    std::vector<bool> lastColWrite;
    std::vector<bool> lastColValid;

    struct NDCStats : public statistics::Group
    {
        NDCStats(NDCDRAMInterface &intf);
        /** Fills setOccupancy from the device (diagnostic). */
        void preDumpStats() override;

        NDCDRAMInterface &intf;

        statistics::Scalar rdHits;
        statistics::Scalar rdHitsRowHit;
        statistics::Scalar rdHitsRowMiss;
        statistics::Scalar rdVBHits;
        statistics::Scalar rdMisses;
        statistics::Scalar rdMissBursts;
        statistics::Scalar wrHits;
        statistics::Scalar wrHitsRowHit;
        statistics::Scalar wrMissInvalid;
        statistics::Scalar wrMissClean;
        statistics::Scalar wrMissDirty;
        statistics::Scalar resIssued;
        statistics::Distribution vbOccupancy;
        statistics::Scalar vbOccupancyMax;
        // diagnostics (Phase 4-mini item 2)
        statistics::Scalar cleanVictimsWithDirty;
        statistics::Vector setOccupancy;
    } ndcStats;
};

} // namespace memory
} // namespace gem5

#endif // __MEM_NDC_DRAM_INTERFACE_HH__
