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
 * The Alloy Cache HBM3 controller: one HBM3 channel (two Alloy pseudo-
 * channels) with the scheduling rules a cache with decisions at DRAM
 * issue needs (the same rules as the NDC controller, without NDC's
 * credits and RES):
 *  - each pseudo-channel owns its own slice of the channel's address
 *    space, so a request goes to the pseudo-channel whose range holds it
 *    (gem5 splits on address bit 6, which would cut a TAD window);
 *  - no write merging and no reads served from the write queue: TAD
 *    windows of neighbouring sets share bursts, and the stored TAD is
 *    read or written only when its command issues;
 *  - a TAD write is answered after its last burst issues, not on
 *    enqueue, so the manager keeps the set busy until then;
 *  - a TAD write that something waits for (urgent) is written as soon as
 *    no read waits, as for NDC (A3.12).
 * Every packet it receives must carry an AlloyCmd.
 */

#ifndef __MEM_ALLOY_HBM_CTRL_HH__
#define __MEM_ALLOY_HBM_CTRL_HH__

#include "base/statistics.hh"
#include "mem/alloy_cmd.hh"
#include "mem/alloy_dram_interface.hh"
#include "mem/hbm_ctrl.hh"
#include "params/AlloyHBMCtrl.hh"

namespace gem5
{

namespace memory
{

class AlloyHBMCtrl : public HBMCtrl
{
  public:
    AlloyHBMCtrl(const AlloyHBMCtrlParams &p);

    AlloyDRAMInterface *
    alloyInterface(unsigned pc) const
    {
        return pc == 0 ? alloyPC0 : alloyPC1;
    }

    /** The manager marked a queued WR of this pseudo-channel urgent. */
    void urgentWrite(unsigned pc) { kick(pc); }

  protected:
    bool isPC0(PacketPtr pkt) const override;

    Tick recvAtomic(PacketPtr pkt) override;

    bool addToReadQueue(PacketPtr pkt, unsigned int pkt_count,
                        MemInterface *mem_intr) override;
    void addToWriteQueue(PacketPtr pkt, unsigned int pkt_count,
                         MemInterface *mem_intr) override;

    Tick doBurstAccess(MemPacket *mem_pkt, MemInterface *mem_intr) override;

    void processNextReqEvent(MemInterface *mem_intr,
                             MemPacketQueue &resp_queue,
                             EventFunctionWrapper &resp_event,
                             EventFunctionWrapper &next_req_event,
                             bool &retry_wr_req) override;

  private:
    /** Queue the bursts of one TAD command. */
    void enqueue(PacketPtr pkt, unsigned pkt_count, MemInterface *mem_intr,
                 bool is_read);

    /** Run the scheduler of a pseudo-channel if it is idle. */
    void kick(unsigned pc);

    AlloyDRAMInterface *alloyPC0;
    AlloyDRAMInterface *alloyPC1;
    const bool eagerWrites;

    struct AlloyCtrlStats : public statistics::Group
    {
        AlloyCtrlStats(AlloyHBMCtrl &ctrl);

        statistics::Scalar wrResponses;
        statistics::Scalar urgentWriteSwitches;
    } alloyStats;
};

} // namespace memory
} // namespace gem5

#endif // __MEM_ALLOY_HBM_CTRL_HH__
