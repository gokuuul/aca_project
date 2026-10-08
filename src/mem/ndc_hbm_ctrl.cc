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

#include "mem/ndc_hbm_ctrl.hh"

#include "base/intmath.hh"
#include "base/trace.hh"
#include "debug/NDC.hh"
#include "mem/ndc_manager.hh"
#include "sim/system.hh"

namespace gem5
{

namespace memory
{

NDCHBMCtrl::NDCHBMCtrl(const NDCHBMCtrlParams &p)
    : HBMCtrl(p),
      actionEvent([this] { processActions(); }, name() + ".actionEvent"),
      ndcPC0(dynamic_cast<NDCDRAMInterface *>(pc0Int)),
      ndcPC1(dynamic_cast<NDCDRAMInterface *>(pc1Int)),
      resQueued(2, 0),
      resRequestor(p.system->getRequestorId(this, "res")),
      eagerWrites(p.ndc_eager_writes),
      ndcStats(*this)
{
    fatal_if(!ndcPC0 || !ndcPC1,
             "NDC controller %s needs two NDCDRAMInterfaces", name());
    fatal_if(!p.ndc_manager, "NDC controller %s needs its manager", name());
    p.ndc_manager->setController(this);
    if (eagerWrites)
        writeLowThreshold = 0;          // A3.12: write whenever idle
    // NDC Fig. 12 INIT: one credit counter per victim buffer, at its size
    for (NDCDRAMInterface *intf : {ndcPC0, ndcPC1}) {
        intf->setNDCCtrl(this);
        credits.emplace_back(intf->addrMap().bankGroups(),
                             intf->vbEntries());
    }
}

Tick
NDCHBMCtrl::recvAtomic(PacketPtr pkt)
{
    panic("NDC controller %s: atomic accesses go through the NDC manager, "
          "which calls the device directly (%s)", name(), pkt->print());
}

void
NDCHBMCtrl::enqueue(PacketPtr pkt, unsigned pkt_count,
                    MemInterface *mem_intr, bool is_read)
{
    auto cmd = pkt->getExtension<NDCCmd>();
    panic_if(!cmd, "NDC controller %s: %s has no NDC command", name(),
             pkt->print());
    panic_if(pkt->getSize() != NDCDevice::LINE ||
             (pkt->getAddr() % NDCDevice::LINE) != 0,
             "NDC controller %s: %s is not one aligned 64 B line", name(),
             pkt->print());
    cmd->bursts = pkt_count;

    const uint32_t burst_size = mem_intr->bytesPerBurst();
    BurstHelper *helper = (is_read && pkt_count > 1) ?
                          new BurstHelper(pkt_count) : nullptr;
    Addr addr = pkt->getAddr();
    for (unsigned n = 0; n < pkt_count; ++n, addr += burst_size) {
        MemPacket *mem_pkt = mem_intr->decodePacket(
            pkt, addr, burst_size, is_read, mem_intr->pseudoChannel);
        mem_intr->setupRank(mem_pkt->rank, is_read);
        mem_pkt->readyTime = MaxTick;
        if (is_read) {
            mem_pkt->burstHelper = helper;
            stats.readPktSize[ceilLog2(burst_size)]++;
            stats.readBursts++;
            stats.requestorReadAccesses[pkt->requestorId()]++;
            readQueue[mem_pkt->qosValue()].push_back(mem_pkt);
            logRequest(MemCtrl::READ, pkt->requestorId(), pkt->qosValue(),
                       mem_pkt->addr, 1);
            mem_intr->readQueueSize++;
            stats.avgRdQLen = totalReadQueueSize + respQueue.size();
        } else {
            stats.writePktSize[ceilLog2(burst_size)]++;
            stats.writeBursts++;
            stats.requestorWriteAccesses[pkt->requestorId()]++;
            writeQueue[mem_pkt->qosValue()].push_back(mem_pkt);
            logRequest(MemCtrl::WRITE, pkt->requestorId(), pkt->qosValue(),
                       mem_pkt->addr, 1);
            mem_intr->writeQueueSize++;
            stats.avgWrQLen = totalWriteQueueSize;
        }
    }
}

bool
NDCHBMCtrl::addToReadQueue(PacketPtr pkt, unsigned int pkt_count,
                           MemInterface *mem_intr)
{
    // NDC_TASK Sec. 7.3: never served from the write queue
    enqueue(pkt, pkt_count, mem_intr, true);
    return false;
}

void
NDCHBMCtrl::addToWriteQueue(PacketPtr pkt, unsigned int pkt_count,
                            MemInterface *mem_intr)
{
    // NDC_TASK Sec. 7.3: no write merging, and no response on enqueue (it
    // is sent after the WR issues, see doBurstAccess)
    enqueue(pkt, pkt_count, mem_intr, false);
}

void
NDCHBMCtrl::kick(unsigned pc)
{
    if (!requestEventScheduled(pc))
        restartScheduler(curTick(), pc);
}

void
NDCHBMCtrl::createRes(unsigned pc, const NDCLocation &set)
{
    // the RES packet addresses the WR's set: that gives the pseudo-channel
    // and bank group; the device returns the oldest victim of that bank
    // group and the result names it
    NDCDRAMInterface *intf = ndcInterface(pc);
    RequestPtr req = std::make_shared<Request>(
        intf->addrMap().deviceAddr(set, 0), NDCDevice::LINE, 0,
        resRequestor);
    PacketPtr pkt = new Packet(req, MemCmd::ReadReq);
    pkt->allocate();
    auto cmd = std::make_shared<NDCCmd>();
    cmd->kind = NDCCmd::Kind::RES;
    cmd->loc = set;
    pkt->setExtension(cmd);

    enqueue(pkt, divCeil(NDCDevice::LINE, intf->bytesPerBurst()), intf,
            true);
    ++resQueued[pc];
    ++ndcStats.resCreated;
    kick(pc);
}

void
NDCHBMCtrl::addAction(Tick when, const Action &a)
{
    actions.emplace(when, a);
    if (!actionEvent.scheduled())
        schedule(actionEvent, when);
    else if (actionEvent.when() > when)
        reschedule(actionEvent, when);
}

void
NDCHBMCtrl::processActions()
{
    while (!actions.empty() && actions.begin()->first <= curTick()) {
        Action a = actions.begin()->second;
        actions.erase(actions.begin());
        if (a.dirty) {
            // NDC Fig. 12: dirty response -> send RES when the bus is free
            createRes(a.pc, a.loc);
        } else {
            // NDC Fig. 12: hit or clean response -> give the credit back
            ++credits[a.pc][a.loc.bg];
            assert(credits[a.pc][a.loc.bg] <=
                   ndcInterface(a.pc)->vbEntries());
            kick(a.pc);
        }
    }
    if (!actions.empty()) {
        schedule(actionEvent, actions.begin()->first);
    } else if (drainState() == DrainState::Draining) {
        // let the schedulers see that nothing is left
        kick(0);
        kick(1);
    }
}

Tick
NDCHBMCtrl::doBurstAccess(MemPacket *mem_pkt, MemInterface *mem_intr)
{
    auto cmd = mem_pkt->pkt->getExtension<NDCCmd>();
    const bool first = !cmd->decided;
    const unsigned pc = mem_intr->pseudoChannel;
    NDCDRAMInterface *intf = ndcInterface(pc);

    // the interface decides at the first burst (NDC_TASK Sec. 7.2)
    Tick cmd_at = HBMCtrl::doBurstAccess(mem_pkt, mem_intr);
    ++cmd->burstsIssued;

    if (first) {
        const unsigned bg = cmd->loc.bg;
        if (cmd->kind == NDCCmd::Kind::WR) {
            // NDC Fig. 12: take the bank group's credit when the WR issues
            panic_if(credits[pc][bg] == 0,
                     "NDC controller %s: WR issued without a credit", name());
            --credits[pc][bg];
            if (cmd->creditWaitStart != MaxTick) {
                const Tick wait = curTick() - cmd->creditWaitStart;
                ndcStats.creditWaitTicks += wait;
                ++ndcStats.creditWaitedWrs;
                if (wait > ndcStats.creditWaitMax.value())
                    ndcStats.creditWaitMax = wait;
            }
            // NDC Sec. IV-C: the cache response at CL - 1 + 1.25 ns tells
            // the controller hit/clean (credit back) or dirty (RES)
            addAction(cmd->issueTick + intf->crDelay(),
                      {cmd->result == NDCCmd::Result::WrMissDirty, pc,
                       cmd->loc});
        } else if (cmd->kind == NDCCmd::Kind::RES) {
            // NDC Fig. 12: the credit comes back when the RES issues
            ++credits[pc][bg];
            assert(credits[pc][bg] <= intf->vbEntries());
            assert(resQueued[pc] > 0);
            --resQueued[pc];
        }
    }

    if (mem_pkt->isRead()) {
        // gem5's response queue must stay in readyTime order; a miss
        // response (CL - 1 + 1.25 ns, D2) can be earlier than the data of
        // a hit issued just before it
        auto &resp_queue = pc == 0 ? respQueue : respQueuePC1;
        if (!resp_queue.empty()) {
            mem_pkt->readyTime = std::max(mem_pkt->readyTime,
                                          resp_queue.back()->readyTime);
        }
    } else if (cmd->burstsIssued == cmd->bursts) {
        // NDC_TASK Sec. 7.3: write response at CL - 1 + 1.25 ns after the
        // WR issues; sent once its last burst has issued, so the packet
        // is no longer referenced by the write queue
        PacketPtr pkt = mem_pkt->pkt;
        panic_if(!pkt->needsResponse(),
                 "NDC controller %s: a WR must need a response", name());
        Tick when = std::max(curTick(), cmd->issueTick + intf->crDelay()) +
                    frontendLatency + backendLatency + pkt->headerDelay +
                    pkt->payloadDelay;
        pkt->headerDelay = pkt->payloadDelay = 0;
        pkt->makeResponse();
        port.schedTimingResp(pkt, when);
        ++ndcStats.wrResponses;
    }
    return cmd_at;
}

MemPacketQueue::iterator
NDCHBMCtrl::chooseNext(MemPacketQueue &queue, Tick extra_col_delay,
                       MemInterface *mem_intr)
{
    auto ret = HBMCtrl::chooseNext(queue, extra_col_delay, mem_intr);
    if (ret != queue.end() || mem_intr->busState != MemCtrl::WRITE)
        return ret;

    // NDC_TASK Sec. 7.3: no WR can issue, one waits for a credit, and a
    // RES is queued: turn the bus to read so the RES issues first,
    // otherwise nothing frees the credit
    const unsigned pc = mem_intr->pseudoChannel;
    if (resQueued[pc] == 0)
        return ret;
    NDCDRAMInterface *intf = ndcInterface(pc);
    for (const MemPacket *p : queue) {
        if (p->pseudoChannel == pc && intf->creditBlocked(p)) {
            mem_intr->busStateNext = MemCtrl::READ;
            ++ndcStats.creditTurnarounds;
            // processNextReqEvent returns without rescheduling itself
            kick(pc);
            break;
        }
    }
    return ret;
}

void
NDCHBMCtrl::processNextReqEvent(MemInterface *mem_intr,
                                MemPacketQueue &resp_queue,
                                EventFunctionWrapper &resp_event,
                                EventFunctionWrapper &next_req_event,
                                bool &retry_wr_req)
{
    // A3.12: gem5 writes only once the write queue passes its threshold
    // (or while draining). An NDC WR is answered only after it issues, so
    // a WR that something waits for is written as soon as no read waits.
    if (!eagerWrites && mem_intr->busStateNext == MemCtrl::READ &&
        mem_intr->readQueueSize == 0 && mem_intr->writeQueueSize > 0) {
        for (const auto &queue : writeQueue) {
            bool urgent = false;
            for (const MemPacket *p : queue) {
                if (p->pseudoChannel == mem_intr->pseudoChannel &&
                    p->pkt->getExtension<NDCCmd>()->urgent) {
                    urgent = true;
                    break;
                }
            }
            if (urgent) {
                mem_intr->busStateNext = MemCtrl::WRITE;
                ++ndcStats.urgentWriteSwitches;
                break;
            }
        }
    }
    HBMCtrl::processNextReqEvent(mem_intr, resp_queue, resp_event,
                                 next_req_event, retry_wr_req);
}

bool
NDCHBMCtrl::allIntfDrained() const
{
    // NDC_TASK Sec. 7.1: not drained while a cache response is pending or
    // a victim buffer holds a line (every credit must be back)
    if (!actions.empty())
        return false;
    for (unsigned pc = 0; pc < credits.size(); ++pc) {
        for (unsigned c : credits[pc]) {
            if (c != ndcInterface(pc)->vbEntries())
                return false;
        }
    }
    return HBMCtrl::allIntfDrained();
}

NDCHBMCtrl::NDCCtrlStats::NDCCtrlStats(NDCHBMCtrl &ctrl)
    : statistics::Group(&ctrl, "ndc"),
      ADD_STAT(creditWaitTicks, statistics::units::Tick::get(),
               "total time WRs waited for a credit"),
      ADD_STAT(creditWaitedWrs, statistics::units::Count::get(),
               "WRs that waited for a credit"),
      ADD_STAT(creditWaitMax, statistics::units::Tick::get(),
               "longest credit wait of a WR"),
      ADD_STAT(creditTurnarounds, statistics::units::Count::get(),
               "bus turns to read because a WR waited for a credit"),
      ADD_STAT(resCreated, statistics::units::Count::get(),
               "RES commands created (dirty write responses)"),
      ADD_STAT(wrResponses, statistics::units::Count::get(),
               "write responses sent"),
      ADD_STAT(urgentWriteSwitches, statistics::units::Count::get(),
               "bus turns to write for a WR something waits for"),
      ADD_STAT(avgCreditWait, statistics::units::Rate<
                   statistics::units::Tick, statistics::units::Count>::get(),
               "average credit wait of the WRs that waited")
{
    avgCreditWait = creditWaitTicks / creditWaitedWrs;
}

} // namespace memory
} // namespace gem5
