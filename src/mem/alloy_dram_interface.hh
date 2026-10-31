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
 * One Alloy Cache HBM3 pseudo-channel: a DRAMInterface whose rows hold
 * 14 TADs each (Qureshi and Loh, MICRO 2012, Sec. 4.1).
 *
 * Every TAD access keeps gem5's normal bank and bus timing (the base
 * doBurstAccess; every ACT stays on the normal path, so a RowPress model
 * in DRAMInterface sees them). A TAD access is its 3 aligned 32 B bursts;
 * at the first one to issue, the interface reads (RD: tag word compare,
 * snapshot of the line) or writes (WR: the TAD's 72 B) the stored bytes
 * and records the result in the packet's AlloyCmd. The other bursts are
 * timing only. Alloy needs no compare delay: the tag comes out with the
 * data and the controller compares it (Alloy Sec. 4.3).
 *
 * The bytes live in an AlloyStore owned by this interface; its own
 * AbstractMemory is null (as NDC, assumption A3.5).
 */

#ifndef __MEM_ALLOY_DRAM_INTERFACE_HH__
#define __MEM_ALLOY_DRAM_INTERFACE_HH__

#include <memory>
#include <vector>

#include "base/random.hh"
#include "base/statistics.hh"
#include "mem/alloy_addr_map.hh"
#include "mem/alloy_cmd.hh"
#include "mem/alloy_store.hh"
#include "mem/dram_interface.hh"
#include "params/AlloyDRAMInterface.hh"

namespace gem5
{

namespace memory
{

class AlloyDRAMInterface : public DRAMInterface
{
  public:
    AlloyDRAMInterface(const AlloyDRAMInterfaceParams &p);

    void init() override;
    void startup() override;

    AlloyStore &store() { return *st; }
    const AlloyAddrMap &addrMap() const { return map; }

    /** RowPress injector (R4): flip one bit of a victim row's real TAD
     *  bytes, return the field it held. */
    RowPressField injectRowPressFlip(unsigned gem5_bank, uint64_t row);

    /** The stored bytes of a DRAM row, given as gem5 sees it at an ACT
     *  (its bank number, bank * bank_groups + bank group, and row) in this
     *  interface's pseudo-channel. A RowPress model flips bits through
     *  this; AlloyAddrMap::fieldOf() says what each bit holds. */
    AlloyStore::RowStorage
    rowStorage(unsigned gem5_bank, uint64_t row)
    {
        return st->rowStorage(gem5_bank % map.bankGroups(),
                              gem5_bank / map.bankGroups(), row);
    }

    /** Flip bit @p bit of a DRAM row (gem5 bank number and row, as for
     *  rowStorage): a read-disturbance flip or an injected fault. The next
     *  command that reads the row sees it. */
    void flipBit(unsigned gem5_bank, uint64_t row, unsigned bit);

    std::pair<Tick, Tick>
    doBurstAccess(MemPacket *mem_pkt, Tick next_burst_at,
                  const std::vector<MemPacketQueue> &queue) override;

  private:
    /** A bit flip scheduled by the alloy_flips parameter. */
    struct ScheduledFlip
    {
        Tick when;
        unsigned bank;
        uint64_t row;
        unsigned bit;
    };
    std::vector<ScheduledFlip> scheduledFlips;  ///< in time order
    size_t nextFlip = 0;
    void processFlips();
    EventFunctionWrapper flipEvent;

    /** Read or write the stored TAD; once per TAD access, at its first
     *  burst. */
    void decide(MemPacket *mem_pkt, AlloyCmd &cmd, Tick cmd_at,
                bool row_hit);

    const AlloyAddrMap map;
    Random::RandomPtr rng = Random::genRandom(1);
    /** Built in init(), once the pseudo-channel number is known. */
    std::unique_ptr<AlloyStore> st;

    struct AlloyStats : public statistics::Group
    {
        AlloyStats(AlloyDRAMInterface &intf);

        statistics::Scalar rdHits;
        statistics::Scalar rdHitsRowHit;
        statistics::Scalar rdHitsRowMiss;
        statistics::Scalar rdMisses;
        statistics::Scalar rdMissesRowHit;
        statistics::Scalar rdMissValidVictim;
        statistics::Scalar rdMissDirtyVictim;
        statistics::Scalar wrs;
        statistics::Scalar wrsRowHit;
        statistics::Scalar wrsDirty;
        statistics::Scalar tadBursts;
        statistics::Scalar flips;
        statistics::Vector flipsByField;
    } alloyStats;
};

} // namespace memory
} // namespace gem5

#endif // __MEM_ALLOY_DRAM_INTERFACE_HH__
