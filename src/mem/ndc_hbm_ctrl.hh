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
 * The NDC HBM3 controller: one HBM3 channel (two NDC pseudo-channels)
 * with the command scheduling of the NDC controller (NDC_TASK Sec. 4.3,
 * 7.3):
 *  - no write merging and no reads served from the write queue;
 *  - write responses (hit / clean / dirty) at CL - 1 + 1.25 ns after the
 *    WR issues, not on enqueue;
 *  - one credit per victim-buffer entry, per bank group and
 *    pseudo-channel; a WR issues only with a credit;
 *  - RES: created when a dirty write response comes back, first in read
 *    mode, and the bus turns to read for it if a WR waits for a credit.
 *    The rescued victim goes to the manager as a response it did not ask
 *    for, carrying an NDCCmd of kind RES.
 * Every packet it receives must carry an NDCCmd.
 */

#ifndef __MEM_NDC_HBM_CTRL_HH__
#define __MEM_NDC_HBM_CTRL_HH__

#include <map>
#include <vector>

#include "base/statistics.hh"
#include "mem/hbm_ctrl.hh"
#include "mem/ndc_cmd.hh"
#include "mem/ndc_dram_interface.hh"
#include "params/NDCHBMCtrl.hh"

namespace gem5
{

namespace memory
{

class NDCHBMCtrl : public HBMCtrl
{
  public:
    NDCHBMCtrl(const NDCHBMCtrlParams &p);

    bool
    hasCredit(unsigned pc, unsigned bg) const
    {
        return credits[pc][bg] > 0;
    }

    NDCDRAMInterface *
    ndcInterface(unsigned pc) const
    {
        return pc == 0 ? ndcPC0 : ndcPC1;
    }

    bool allIntfDrained() const override;

    /** The manager marked a queued WR of this pseudo-channel urgent. */
    void urgentWrite(unsigned pc) { kick(pc); }

  protected:
    Tick recvAtomic(PacketPtr pkt) override;

    bool addToReadQueue(PacketPtr pkt, unsigned int pkt_count,
                        MemInterface *mem_intr) override;
    void addToWriteQueue(PacketPtr pkt, unsigned int pkt_count,
                         MemInterface *mem_intr) override;

    Tick doBurstAccess(MemPacket *mem_pkt, MemInterface *mem_intr) override;

    MemPacketQueue::iterator
    chooseNext(MemPacketQueue &queue, Tick extra_col_delay,
               MemInterface *mem_intr) override;

    void processNextReqEvent(MemInterface *mem_intr,
                             MemPacketQueue &resp_queue,
                             EventFunctionWrapper &resp_event,
                             EventFunctionWrapper &next_req_event,
                             bool &retry_wr_req) override;

  private:
    /** Queue the bursts of one 64 B NDC command. */
    void enqueue(PacketPtr pkt, unsigned pkt_count, MemInterface *mem_intr,
                 bool is_read);

    /** Make a RES for a victim of the set's bank group and queue it. */
    void createRes(unsigned pc, const NDCLocation &set);

    /** Run the scheduler of a pseudo-channel if it is idle. */
    void kick(unsigned pc);

    /** What the controller does when a WR's cache response arrives. */
    struct Action
    {
        bool dirty;         ///< dirty eviction: create a RES
        unsigned pc;
        NDCLocation loc;    ///< the WR's set
    };
    std::multimap<Tick, Action> actions;
    void addAction(Tick when, const Action &a);
    void processActions();
    EventFunctionWrapper actionEvent;

    NDCDRAMInterface *ndcPC0;
    NDCDRAMInterface *ndcPC1;

    /** Free credits, [pseudo-channel][bank group]. */
    std::vector<std::vector<unsigned>> credits;
    /** RES queued and not yet issued, per pseudo-channel. */
    std::vector<unsigned> resQueued;

    const RequestorID resRequestor;
    const bool eagerWrites;

    struct NDCCtrlStats : public statistics::Group
    {
        NDCCtrlStats(NDCHBMCtrl &ctrl);

        statistics::Scalar creditWaitTicks;
        statistics::Scalar creditWaitedWrs;
        statistics::Scalar creditWaitMax;
        statistics::Scalar creditTurnarounds;
        statistics::Scalar resCreated;
        statistics::Scalar wrResponses;
        statistics::Scalar urgentWriteSwitches;
        statistics::Formula avgCreditWait;
    } ndcStats;
};

} // namespace memory
} // namespace gem5

#endif // __MEM_NDC_HBM_CTRL_HH__
