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

#include "mem/alloy_hbm_ctrl.hh"

#include "base/intmath.hh"
#include "base/trace.hh"
#include "debug/Alloy.hh"
#include "mem/alloy_manager.hh"

namespace gem5
{

namespace memory
{

AlloyHBMCtrl::AlloyHBMCtrl(const AlloyHBMCtrlParams &p)
    : HBMCtrl(p),
      alloyPC0(dynamic_cast<AlloyDRAMInterface *>(pc0Int)),
      alloyPC1(dynamic_cast<AlloyDRAMInterface *>(pc1Int)),
      eagerWrites(p.alloy_eager_writes),
      alloyStats(*this)
{
    fatal_if(!alloyPC0 || !alloyPC1,
             "Alloy controller %s needs two AlloyDRAMInterfaces", name());
    fatal_if(!p.alloy_manager, "Alloy controller %s needs its manager",
             name());
    p.alloy_manager->setController(this);
    if (eagerWrites)
        writeLowThreshold = 0;          // A3.12: write whenever idle
}

bool
AlloyHBMCtrl::isPC0(PacketPtr pkt) const
{
    // each pseudo-channel owns its own slice of the channel (AlloyAddrMap)
    if (pc0Int->getAddrRange().contains(pkt->getAddr()))
        return true;
    panic_if(!pc1Int->getAddrRange().contains(pkt->getAddr()),
             "Alloy controller %s: %#x is in neither pseudo-channel", name(),
             pkt->getAddr());
    return false;
}

Tick
AlloyHBMCtrl::recvAtomic(PacketPtr pkt)
{
    panic("Alloy controller %s: atomic accesses go through the Alloy "
          "manager, which reads the stores directly (%s)", name(),
          pkt->print());
}

void
AlloyHBMCtrl::enqueue(PacketPtr pkt, unsigned pkt_count,
                      MemInterface *mem_intr, bool is_read)
{
    auto cmd = pkt->getExtension<AlloyCmd>();
    panic_if(!cmd, "Alloy controller %s: %s has no Alloy command", name(),
             pkt->print());
    const AlloyAddrMap &map = alloyInterface(0)->addrMap();
    const uint32_t burst_size = mem_intr->bytesPerBurst();
    panic_if(pkt->getSize() != map.windowBytes() ||
             pkt->getAddr() % burst_size != 0 ||
             pkt_count != map.windowBurstCount(),
             "Alloy controller %s: %s is not one aligned TAD window", name(),
             pkt->print());
    panic_if(cmd->loc.pc != mem_intr->pseudoChannel,
             "Alloy controller %s: set %d of pseudo-channel %d sent to "
             "pseudo-channel %d", name(), cmd->loc.set, cmd->loc.pc,
             mem_intr->pseudoChannel);
    cmd->bursts = pkt_count;

    BurstHelper *helper = is_read ? new BurstHelper(pkt_count) : nullptr;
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
AlloyHBMCtrl::addToReadQueue(PacketPtr pkt, unsigned int pkt_count,
                             MemInterface *mem_intr)
{
    // never served from the write queue: the TAD is read at issue
    enqueue(pkt, pkt_count, mem_intr, true);
    return false;
}

void
AlloyHBMCtrl::addToWriteQueue(PacketPtr pkt, unsigned int pkt_count,
                              MemInterface *mem_intr)
{
    // no write merging (neighbouring TAD windows share bursts), and no
    // response on enqueue: it is sent after the WR issues (doBurstAccess)
    enqueue(pkt, pkt_count, mem_intr, false);
}

void
AlloyHBMCtrl::kick(unsigned pc)
{
    if (!requestEventScheduled(pc))
        restartScheduler(curTick(), pc);
}

Tick
AlloyHBMCtrl::doBurstAccess(MemPacket *mem_pkt, MemInterface *mem_intr)
{
    // the interface reads or writes the TAD at the first burst and counts
    // the bursts
    const Tick cmd_at = HBMCtrl::doBurstAccess(mem_pkt, mem_intr);
    auto cmd = mem_pkt->pkt->getExtension<AlloyCmd>();

    if (!mem_pkt->isRead() && cmd->burstsIssued == cmd->bursts) {
        // the write response leaves once the last burst has issued, so the
        // packet is no longer referenced by the write queue
        PacketPtr pkt = mem_pkt->pkt;
        panic_if(!pkt->needsResponse(),
                 "Alloy controller %s: a WR must need a response", name());
        const Tick when = std::max(curTick(), cmd_at) + frontendLatency +
                          backendLatency + pkt->headerDelay +
                          pkt->payloadDelay;
        pkt->headerDelay = pkt->payloadDelay = 0;
        pkt->makeResponse();
        port.schedTimingResp(pkt, when);
        ++alloyStats.wrResponses;
    }
    return cmd_at;
}

void
AlloyHBMCtrl::processNextReqEvent(MemInterface *mem_intr,
                                  MemPacketQueue &resp_queue,
                                  EventFunctionWrapper &resp_event,
                                  EventFunctionWrapper &next_req_event,
                                  bool &retry_wr_req)
{
    // A3.12, as for NDC: gem5 writes only once the write queue passes its
    // threshold (or while draining). An Alloy WR is answered only after
    // it issues, so a WR that something waits for is written as soon as
    // no read waits.
    if (!eagerWrites && mem_intr->busStateNext == MemCtrl::READ &&
        mem_intr->readQueueSize == 0 && mem_intr->writeQueueSize > 0) {
        for (const auto &queue : writeQueue) {
            bool urgent = false;
            for (const MemPacket *p : queue) {
                if (p->pseudoChannel == mem_intr->pseudoChannel &&
                    p->pkt->getExtension<AlloyCmd>()->urgent) {
                    urgent = true;
                    break;
                }
            }
            if (urgent) {
                mem_intr->busStateNext = MemCtrl::WRITE;
                ++alloyStats.urgentWriteSwitches;
                break;
            }
        }
    }
    HBMCtrl::processNextReqEvent(mem_intr, resp_queue, resp_event,
                                 next_req_event, retry_wr_req);
}

AlloyHBMCtrl::AlloyCtrlStats::AlloyCtrlStats(AlloyHBMCtrl &ctrl)
    : statistics::Group(&ctrl, "alloy"),
      ADD_STAT(wrResponses, statistics::units::Count::get(),
               "write responses sent"),
      ADD_STAT(urgentWriteSwitches, statistics::units::Count::get(),
               "bus turns to write for a WR something waits for")
{
}

} // namespace memory
} // namespace gem5
