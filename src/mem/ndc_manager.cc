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

#include "mem/ndc_manager.hh"

#include <algorithm>
#include <cstring>

#include "base/trace.hh"
#include "debug/Drain.hh"
#include "debug/NDC.hh"
#include "debug/RowPressMap.hh"
#include "sim/system.hh"

namespace gem5
{

namespace memory
{

namespace
{

/** Copy the bytes of [from_addr, +from_size) that fall inside
 *  [to_addr, +to_size). */
void
copyOverlap(Addr from_addr, const uint8_t *from, unsigned from_size,
            Addr to_addr, uint8_t *to, unsigned to_size)
{
    const Addr lo = std::max(from_addr, to_addr);
    const Addr hi = std::min(from_addr + from_size, to_addr + to_size);
    if (lo < hi)
        std::memcpy(to + (lo - to_addr), from + (lo - from_addr), hi - lo);
}

} // anonymous namespace

NDCManager::NDCManager(const NDCManagerParams &p)
    : AbstractMemory(p),
      port(name() + ".port", *this),
      locPort(name() + ".loc_req_port", *this, MgrRequestPort::LOC),
      farPort(name() + ".far_req_port", *this, MgrRequestPort::FAR),
      orbMaxSize(p.orb_max_size),
      crbMaxSize(p.crb_max_size),
      wbMaxSize(p.wb_buffer_size),
      frontendLatency(p.static_frontend_latency),
      backendLatency(p.static_backend_latency),
      atomicLatency(p.atomic_latency),
      locSendEvent([this] { processLocSend(); }, name() + ".locSend"),
      farSendEvent([this] { processFarSend(); }, name() + ".farSend"),
      retryCheckEvent([this] { processRetryCheck(); },
                      name() + ".retryCheck"),
      ndcStats(*this)
{
    if (p.diag_shadow_lines)
        shadow = std::make_unique<NDCShadowLRU>(p.diag_shadow_lines);
}

void
NDCManager::init()
{
    AbstractMemory::init();
    fatal_if(!ctrl, "NDC manager %s: no NDCHBMCtrl names it", name());
    locRequestor = ctrl->system()->getRequestorId(this, "loc");
    farRequestor = ctrl->system()->getRequestorId(this, "far");
    fatal_if(!port.isConnected() || !locPort.isConnected() ||
             !farPort.isConnected(),
             "NDC manager %s: all three ports must be connected", name());
    fatal_if(isNull(), "NDC manager %s holds main memory, it cannot be "
             "null", name());
    fatal_if(getAddrRange().start() != 0,
             "NDC manager %s: its range must start at 0", name());
    map = &ctrl->ndcInterface(0)->addrMap();
    fatal_if(getAddrRange().size() != map->localBytes(),
             "NDC manager %s: range of %d bytes, the NDC map expects %d "
             "(ndc_local_bytes)", name(), getAddrRange().size(),
             map->localBytes());
    seenLines.assign(map->localBytes() / LINE, false);
    port.sendRangeChange();
}

bool
NDCManager::firstMiss(Addr line)
{
    const Addr i = getAddrRange().removeIntlvBits(line) / LINE;
    if (seenLines[i])
        return false;
    seenLines[i] = true;
    return true;
}

void
NDCManager::classifyMiss(const Entry *e)
{
    if (firstMiss(e->line))
        ++ndcStats.coldMisses;
    else if (shadow && !e->shadowHit)
        ++ndcStats.capacityMisses;
    else if (shadow)
        ++ndcStats.conflictMisses;
}

Port &
NDCManager::getPort(const std::string &if_name, PortID idx)
{
    if (if_name == "port")
        return port;
    if (if_name == "loc_req_port")
        return locPort;
    if (if_name == "far_req_port")
        return farPort;
    return AbstractMemory::getPort(if_name, idx);
}

// --- helpers ---------------------------------------------------------------

NDCLocation
NDCManager::locate(Addr line) const
{
    // NDC Sec. V-A: set and tag from the local address (channel bits
    // PA[13:12] removed, NDC_TASK Sec. 5)
    NDCLocation loc = map->map(getAddrRange().removeIntlvBits(line));
    assert(victimLine(loc) == line);
    return loc;
}

Addr
NDCManager::victimLine(const NDCLocation &loc) const
{
    // NDC Fig. 12: address rebuilt from set index + tag, plus the channel
    // bits (NDC_TASK Sec. 5)
    return getAddrRange().addIntlvBits(map->lineAddr(loc));
}

NDCDevice &
NDCManager::device(unsigned pc) const
{
    return ctrl->ndcInterface(pc)->device();
}

void
NDCManager::readMain(Addr line, uint8_t *out)
{
    std::memcpy(out, toHostAddr(line), LINE);
}

void
NDCManager::writeMain(Addr line, const uint8_t *in)
{
    std::memcpy(toHostAddr(line), in, LINE);
}

bool
NDCManager::lineBusy(Addr line) const
{
    if (orb.count(line))
        return true;
    for (PacketPtr p : crb) {
        if (lineOf(p->getAddr()) == line)
            return true;
    }
    return false;
}

void
NDCManager::markUrgent(Entry *e)
{
    if (e->urgent)
        return;
    e->urgent = true;
    if (e->locWr) {
        e->locWr->getExtension<NDCCmd>()->urgent = true;
        ctrl->urgentWrite(e->loc.pc);
    }
}

void
NDCManager::markAllUrgent()
{
    for (auto &kv : orb)
        markUrgent(kv.second);
}

bool
NDCManager::canAccept() const
{
    return orb.size() + port.respQueueSize() < orbMaxSize &&
           crb.size() < crbMaxSize;
}

void
NDCManager::respond(PacketPtr pkt, Tick latency)
{
    assert(pkt->needsResponse());
    pkt->makeResponse();
    Tick when = curTick() + latency + pkt->headerDelay + pkt->payloadDelay;
    pkt->headerDelay = pkt->payloadDelay = 0;
    port.schedTimingResp(pkt, when);
}

// --- requests ------------------------------------------------------------

bool
NDCManager::recvTimingReq(PacketPtr pkt)
{
    panic_if(pkt->cacheResponding(), "NDC manager %s: cache responding",
             name());
    panic_if(!(pkt->isRead() || pkt->isWrite()),
             "NDC manager %s: unexpected %s", name(), pkt->print());
    // classic caches perform atomic ops themselves; an uncacheable one
    // reaching memory is not supported yet (assumption A3.15)
    panic_if(pkt->isAtomicOp(), "NDC manager %s: atomic op %s not "
             "supported", name(), pkt->print());
    const Addr line = lineOf(pkt->getAddr());
    panic_if(lineOf(pkt->getAddr() + pkt->getSize() - 1) != line,
             "NDC manager %s: %s crosses a line", name(), pkt->print());

    // RowPress discovery (R3): log each physical frame's mapping once, so
    // the eviction set can be derived from the real device, not a guess
    if (debug::RowPressMap) {
        const Addr frame = line >> 12;
        if (rpSeenFrames.insert(frame).second) {
            const NDCLocation l = locate(line);
            DPRINTF(RowPressMap, "paddr %#x frame %#x -> pc %d bg %d bank "
                    "%d row %llu set %llu gem5bank %u\n", line, frame, l.pc,
                    l.bg, l.bank, l.row, map->setInPC(l),
                    l.bank * map->bankGroups() + l.bg);
        }
    }

    // a busy line waits in the CRB (NDC_TASK Sec. 7.2); a free one needs
    // an ORB entry (ORB entries + queued responses, as for F2.2)
    const bool busy = lineBusy(line);
    const bool room = busy ? crb.size() < crbMaxSize
                           : orb.size() + port.respQueueSize() < orbMaxSize;
    if (!room) {
        // only WR responses free ORB entries: do not let them wait
        if (!busy)
            markAllUrgent();
        retryReq = true;
        ++ndcStats.refusedReqs;
        if (!retryCheckEvent.scheduled())
            schedule(retryCheckEvent, clockEdge(Cycles(1)));
        return false;
    }

    DPRINTF(NDC, "mgr req %s addr %#x size %d%s\n", pkt->cmdString(),
            pkt->getAddr(), pkt->getSize(), busy ? " (line busy)" : "");
    PacketPtr own = pkt;
    if (pkt->isRead()) {
        ++ndcStats.readReqs;
    } else {
        ++ndcStats.writeReqs;
        if (pkt->needsResponse()) {
            // NDC_TASK Sec. 4.3 / ISPASS'23: a write is acknowledged when
            // the manager accepts it; keep our own copy of the data
            // (this constructor allocates the data but does not copy it)
            own = new Packet(pkt, false, true);
            own->setData(pkt->getConstPtr<uint8_t>());
            respond(pkt, frontendLatency + backendLatency);
        }
    }

    if (busy) {
        crb.push_back(own);
        ++ndcStats.crbWaits;
        auto it = orb.find(line);
        if (it != orb.end())
            markUrgent(it->second);
        else
            markAllUrgent();        // waits for a free ORB entry
    } else {
        startRequest(own);
    }
    return true;
}

void
NDCManager::processRetryCheck()
{
    if (!retryReq)
        return;
    if (canAccept()) {
        retryReq = false;
        port.sendRetryReq();
    } else {
        schedule(retryCheckEvent, clockEdge(Cycles(1)));
    }
}

void
NDCManager::startRequest(PacketPtr pkt)
{
    Entry *e = new Entry;
    e->line = lineOf(pkt->getAddr());
    e->loc = locate(e->line);
    e->arrival = curTick();
    if (shadow)
        e->shadowHit = shadow->access(e->line);
    assert(!orb.count(e->line));
    orb[e->line] = e;

    if (pkt->isRead()) {
        // NDC Fig. 12 READ: send RD
        e->read = pkt;
        e->state = Entry::State::WaitRd;
        sendLoc(makeLocPacket(e, NDCCmd::Kind::RD));
        return;
    }

    e->isWrite = true;
    // NDC_TASK Sec. 4.3: a CPU-side write sets D; a clean write-back
    // carries memory's own data, so it is written clean (a hit keeps D)
    e->dirty = pkt->cmd != MemCmd::WritebackClean;
    e->wrOffset = pkt->getAddr() - e->line;
    e->wrSize = pkt->getSize();
    pkt->writeData(e->wrBytes);
    pendingDelete.reset(pkt);

    if (e->wrSize == LINE) {
        // NDC Fig. 12 WRITE: send WR with the data
        std::memcpy(e->data, e->wrBytes, LINE);
        e->state = Entry::State::WaitWr;
        sendLoc(makeLocPacket(e, NDCCmd::Kind::WR));
    } else {
        // a partial write first reads the whole line (assumption A3.11)
        ++ndcStats.partialWrites;
        e->state = Entry::State::WaitRd;
        sendLoc(makeLocPacket(e, NDCCmd::Kind::RD));
    }
}

void
NDCManager::haveLine(Entry *e, const uint8_t *line_data, Tick latency)
{
    // functional writes made while the data was on its way are newer than
    // it: lay them on top, for the reply and for the fill or merge
    std::memcpy(e->data, line_data, LINE);
    for (unsigned i = 0; i < LINE; ++i) {
        if (e->fnMask[i])
            e->data[i] = e->fnBytes[i];
    }

    if (!e->isWrite) {
        // reply to the requestor
        PacketPtr r = e->read;
        e->read = nullptr;
        r->setData(e->data + (r->getAddr() - e->line));
        const Tick lat = curTick() + latency - e->arrival;
        if (e->missed)
            ndcStats.totReadMissLat += lat;
        else
            ndcStats.totReadHitLat += lat;
        respond(r, latency);
        if (!e->missed) {
            finish(e);
            return;
        }
        // NDC Fig. 12: after a miss, FILL the line (WR with D = 0)
        e->dirty = false;
        ++ndcStats.fills;
    } else {
        // partial write: merge the new bytes into the line, WR with D = 1
        std::memcpy(e->data + e->wrOffset, e->wrBytes, e->wrSize);
        e->dirty = true;
    }
    e->state = Entry::State::WaitWr;
    sendLoc(makeLocPacket(e, NDCCmd::Kind::WR));
}

void
NDCManager::finish(Entry *e)
{
    orb.erase(e->line);
    delete e;

    // start waiting requests whose line is free now, oldest first; a line
    // started here is busy again for the later ones
    for (auto it = crb.begin(); it != crb.end() &&
         orb.size() + port.respQueueSize() < orbMaxSize;) {
        if (orb.count(lineOf((*it)->getAddr()))) {
            ++it;
            continue;
        }
        PacketPtr p = *it;
        it = crb.erase(it);
        startRequest(p);
    }
    // what is still in the CRB waits for a line (its WR) or for an ORB
    // entry (any WR)
    for (PacketPtr p : crb) {
        auto it = orb.find(lineOf(p->getAddr()));
        if (it != orb.end())
            markUrgent(it->second);
        else
            markAllUrgent();
    }
    checkDrain();
}

// --- local side (NDC HBM3 controller) ------------------------------------

PacketPtr
NDCManager::makeLocPacket(Entry *e, NDCCmd::Kind kind)
{
    RequestPtr req = std::make_shared<Request>(
        map->deviceAddr(e->loc, 0), LINE, 0, locRequestor);
    PacketPtr pkt = new Packet(req, kind == NDCCmd::Kind::RD ?
                               MemCmd::ReadReq : MemCmd::WriteReq);
    pkt->allocate();
    auto cmd = std::make_shared<NDCCmd>();
    cmd->kind = kind;
    cmd->loc = e->loc;
    if (kind == NDCCmd::Kind::WR) {
        cmd->dirty = e->dirty;
        // A3.12: urgent if something waits for it, or while draining
        cmd->urgent = e->urgent || drainState() == DrainState::Draining;
        pkt->setData(e->data);
        e->locWr = pkt;
        ++ndcStats.locWRs;
        ndcStats.locBytesWritten += LINE;
    } else {
        ++ndcStats.locRDs;
    }
    pkt->setExtension(cmd);
    return pkt;
}

void
NDCManager::sendLoc(PacketPtr pkt)
{
    locQueue.push_back(pkt);
    if (!locWaitRetry && !locSendEvent.scheduled())
        schedule(locSendEvent, curTick());
}

void
NDCManager::processLocSend()
{
    while (!locQueue.empty() && !locWaitRetry) {
        if (!locPort.sendTimingReq(locQueue.front())) {
            locWaitRetry = true;
            return;
        }
        locQueue.pop_front();
    }
}

void
NDCManager::recvReqRetry(MgrRequestPort::Side side)
{
    if (side == MgrRequestPort::LOC) {
        locWaitRetry = false;
        processLocSend();
    } else {
        farWaitRetry = false;
        processFarSend();
    }
}

bool
NDCManager::locRecvTimingResp(PacketPtr pkt)
{
    auto cmd = pkt->getExtension<NDCCmd>();
    panic_if(!cmd, "NDC manager %s: response %s without an NDC command",
             name(), pkt->print());

    if (cmd->kind == NDCCmd::Kind::RES) {
        // a WB buffer that is full refuses it; the controller retries
        if (!acceptVictim(pkt)) {
            locRespRefused = true;
            ++ndcStats.resRefused;
            return false;
        }
        return true;
    }

    const Addr line = victimLine(cmd->loc);
    DPRINTF(NDC, "mgr resp %s line %#x issued %llu result %s\n",
            NDCCmd::kindName(cmd->kind), line, cmd->issueTick,
            NDCCmd::resultName(cmd->result));
    auto it = orb.find(line);
    panic_if(it == orb.end(), "NDC manager %s: response for line %#x "
             "that is not busy", name(), line);
    Entry *e = it->second;

    if (cmd->kind == NDCCmd::Kind::RD) {
        assert(e->state == Entry::State::WaitRd);
        switch (cmd->result) {
          case NDCCmd::Result::Hit:
          case NDCCmd::Result::VBHit:
            if (!e->isWrite) {
                if (cmd->result == NDCCmd::Result::Hit)
                    ++ndcStats.readHits;
                else
                    ++ndcStats.readVBHits;
            }
            ndcStats.locBytesRead += LINE;
            haveLine(e, pkt->getConstPtr<uint8_t>(),
                     frontendLatency + backendLatency);
            break;
          case NDCCmd::Result::Miss: {
            e->missed = true;
            if (!e->isWrite) {
                ++ndcStats.readMisses;
                e->missKnown = curTick();
                ndcStats.totReadMissDetectLat += curTick() - e->arrival;
            }
            else
                ++ndcStats.writeMisses;     // a partial write's RD
            classifyMiss(e);
            // NDC_TASK Sec. 7.2: a rescued victim may wait in the WB
            // buffer; check it before main memory
            auto wb = wbBuffer.find(line);
            if (wb != wbBuffer.end()) {
                ++ndcStats.readMissWB;
                haveLine(e, wb->second.data(),
                         frontendLatency + backendLatency);
            } else {
                // NDC Fig. 12: read the line from main memory
                e->state = Entry::State::WaitFarRd;
                RequestPtr req = std::make_shared<Request>(
                    line, LINE, 0, farRequestor);
                PacketPtr far = new Packet(req, MemCmd::ReadReq);
                far->allocate();
                farQueue.push_back(far);
                ++ndcStats.farReads;
                DPRINTF(NDC, "far RD line %#x\n", line);
                kickFar();
            }
            break;
          }
          default:
            panic("NDC manager %s: RD result %s", name(),
                  NDCCmd::resultName(cmd->result));
        }
    } else {
        assert(cmd->kind == NDCCmd::Kind::WR);
        assert(e->state == Entry::State::WaitWr && e->locWr == pkt);
        e->locWr = nullptr;
        // a full-line write's own WR (a partial write's miss was counted
        // at its RD, a fill's at the read's RD)
        if (e->isWrite && e->wrSize == LINE &&
            cmd->result != NDCCmd::Result::WrHit) {
            ++ndcStats.writeMisses;
            classifyMiss(e);
        }
        finish(e);
    }
    delete pkt;
    return true;
}

bool
NDCManager::acceptVictim(PacketPtr pkt)
{
    auto cmd = pkt->getExtension<NDCCmd>();
    const Addr line = victimLine(cmd->loc);
    auto it = wbBuffer.find(line);
    if (it == wbBuffer.end() && wbBuffer.size() >= wbMaxSize)
        return false;

    if (it == wbBuffer.end()) {
        wbOrder.push_back(line);
        it = wbBuffer.emplace(line, std::array<uint8_t, LINE>{}).first;
    }
    // the device's in-flight copy equals the packet's data, plus any
    // functional write made during the trip
    device(cmd->loc.pc).delivered(cmd->loc, it->second.data());
    ++ndcStats.resReceived;
    DPRINTF(NDC, "RES victim line %#x to the WB buffer (%d entries)\n",
            line, wbBuffer.size());
    delete pkt;
    kickFar();
    return true;
}

// --- far side (main memory) ----------------------------------------------

void
NDCManager::kickFar()
{
    if (!farWaitRetry && !farSendEvent.scheduled())
        schedule(farSendEvent, curTick());
}

void
NDCManager::processFarSend()
{
    while (!farWaitRetry) {
        if (!farQueue.empty()) {
            if (!farPort.sendTimingReq(farQueue.front())) {
                farWaitRetry = true;
                return;
            }
            farQueue.pop_front();
            continue;
        }
        if (wbOrder.empty())
            return;

        // NDC Fig. 12: write the victim to main memory
        const Addr line = wbOrder.front();
        auto it = wbBuffer.find(line);
        RequestPtr req = std::make_shared<Request>(line, LINE, 0,
                                                   farRequestor);
        PacketPtr w = new Packet(req, MemCmd::WriteReq);
        w->allocate();
        w->setData(it->second.data());
        if (!farPort.sendTimingReq(w)) {
            delete w;
            farWaitRetry = true;
            return;
        }
        // the data reaches main memory (this manager's backing store) when
        // the far write is sent (NDC_DESIGN Sec. 6)
        writeMain(line, it->second.data());
        wbBuffer.erase(it);
        wbOrder.pop_front();
        ++farWritesInFlight;
        ++ndcStats.farWrites;
        ndcStats.farBytesWritten += LINE;
        DPRINTF(NDC, "far WR line %#x\n", line);
        if (locRespRefused) {
            locRespRefused = false;
            locPort.sendRetryResp();
        }
    }
}

bool
NDCManager::farRecvTimingResp(PacketPtr pkt)
{
    if (pkt->isWrite()) {
        assert(farWritesInFlight > 0);
        --farWritesInFlight;
        delete pkt;
        checkDrain();
        return true;
    }

    const Addr line = pkt->getAddr();
    auto it = orb.find(line);
    panic_if(it == orb.end(), "NDC manager %s: far read of line %#x that "
             "is not busy", name(), line);
    Entry *e = it->second;
    assert(e->state == Entry::State::WaitFarRd);
    if (!e->isWrite) {
        ndcStats.totReadMissFarLat += curTick() - e->missKnown;
        ++ndcStats.readMissFarReads;
    }
    uint8_t buf[LINE];
    auto wb = wbBuffer.find(line);
    if (wb != wbBuffer.end())
        std::memcpy(buf, wb->second.data(), LINE);
    else
        readMain(line, buf);
    ndcStats.farBytesRead += LINE;
    delete pkt;
    // ISPASS'23: a miss reply pays the backend latency twice
    haveLine(e, buf, frontendLatency + 2 * backendLatency);
    return true;
}

// --- atomic, functional ----------------------------------------------------

Tick
NDCManager::recvAtomic(PacketPtr pkt)
{
    panic_if(!orb.empty() || !crb.empty() || !wbBuffer.empty(),
             "NDC manager %s: atomic access while timing requests are in "
             "flight", name());
    panic_if(!(pkt->isRead() || pkt->isWrite()),
             "NDC manager %s: unexpected %s", name(), pkt->print());
    // classic caches perform atomic ops themselves; an uncacheable one
    // reaching memory is not supported yet (assumption A3.15)
    panic_if(pkt->isAtomicOp(), "NDC manager %s: atomic op %s not "
             "supported", name(), pkt->print());
    const Addr line = lineOf(pkt->getAddr());
    panic_if(lineOf(pkt->getAddr() + pkt->getSize() - 1) != line,
             "NDC manager %s: %s crosses a line", name(), pkt->print());
    // atomic_noncaching (KVM): caches are bypassed, as gem5's classic
    // caches do. gem5 wrote back and invalidated them before (so the NDC
    // is empty); filling it now would leave copies that KVM, writing main
    // memory directly, makes stale.
    if (ctrl->system()->bypassCaches()) {
        access(pkt);
        return frontendLatency + backendLatency;
    }

    const NDCLocation loc = locate(line);
    NDCDevice &dev = device(loc.pc);
    const unsigned off = pkt->getAddr() - line;

    // NDC_TASK Sec. 7.1: atomic accesses use the same device decisions,
    // timing ignored
    uint8_t buf[LINE];
    int way;
    const bool hit = dev.read(loc, buf, way) != NDCDevice::ReadResult::Miss;
    if (!hit) {
        readMain(line, buf);
        // cold-miss tracking and the shadow model see an atomic
        // fast-forward too (Phase 4-mini item 3)
        firstMiss(line);
    }
    if (shadow)
        shadow->access(line);
    bool wrote = false;
    if (pkt->isRead()) {
        pkt->setData(buf + off);
        if (!hit) {
            dev.write(loc, buf, false, way);    // fill, D = 0
            wrote = true;
        }
    } else {
        pkt->writeData(buf + off);
        dev.write(loc, buf, pkt->cmd != MemCmd::WritebackClean, way);
        wrote = true;
    }
    // no RES in atomic mode: a dirty victim goes straight to main memory
    if (wrote) {
        NDCDevice::Victim v;
        while (dev.rescue(loc.bg, v)) {
            dev.delivered(v.loc, v.data);
            writeMain(victimLine(v.loc), v.data);
        }
    }
    if (pkt->needsResponse())
        pkt->makeResponse();
    return atomicLatency ? atomicLatency : frontendLatency + backendLatency;
}

void
NDCManager::recvFunctional(PacketPtr pkt)
{
    pkt->pushLabel(name());
    const Addr addr = pkt->getAddr();
    const unsigned size = pkt->getSize();
    const Addr line = lineOf(addr);
    panic_if(lineOf(addr + size - 1) != line,
             "NDC manager %s: functional %s crosses a line", name(),
             pkt->print());
    const NDCLocation loc = locate(line);
    NDCDevice &dev = device(loc.pc);
    auto orb_it = orb.find(line);
    Entry *e = orb_it == orb.end() ? nullptr : orb_it->second;
    auto wb = wbBuffer.find(line);

    if (pkt->isRead()) {
        // NDC_TASK Sec. 7.1: newest copy wins. Start from main memory and
        // lay each newer copy on top: WB buffer, the cache (set, victim
        // buffer, in flight), the ORB, writes waiting in the CRB.
        uint8_t out[LINE], tmp[LINE];
        readMain(line, out);
        if (wb != wbBuffer.end())
            std::memcpy(out, wb->second.data(), LINE);
        if (dev.functionalRead(loc, tmp))
            std::memcpy(out, tmp, LINE);
        if (e && e->state == Entry::State::WaitWr)
            std::memcpy(out, e->data, LINE);
        else if (e && e->isWrite)
            std::memcpy(out + e->wrOffset, e->wrBytes, e->wrSize);
        for (PacketPtr p : crb) {
            if (p->isWrite()) {
                copyOverlap(p->getAddr(), p->getConstPtr<uint8_t>(),
                            p->getSize(), line, out, LINE);
            }
        }
        pkt->setData(out + (addr - line));
        pkt->makeResponse();
    } else if (pkt->isWrite()) {
        // a functional write updates every copy
        const uint8_t *in = pkt->getConstPtr<uint8_t>();
        const unsigned off = addr - line;
        if (wb != wbBuffer.end())
            std::memcpy(wb->second.data() + off, in, size);
        dev.functionalWrite(loc, in, off, size);
        if (e) {
            std::memcpy(e->data + off, in, size);
            if (e->state != Entry::State::WaitWr) {
                std::memcpy(e->fnBytes + off, in, size);
                for (unsigned i = off; i < off + size; ++i)
                    e->fnMask[i] = true;
            }
            if (e->locWr)
                std::memcpy(e->locWr->getPtr<uint8_t>() + off, in, size);
            if (e->isWrite) {
                copyOverlap(addr, in, size, line + e->wrOffset,
                            e->wrBytes, e->wrSize);
            }
        }
        for (PacketPtr p : crb) {
            if (p->isWrite()) {
                copyOverlap(addr, in, size, p->getAddr(),
                            p->getPtr<uint8_t>(), p->getSize());
            }
        }
        port.trySatisfyFunctional(pkt);     // queued responses
        functionalAccess(pkt);              // main memory; makes response
    } else {
        panic("NDC manager %s: functional %s", name(), pkt->print());
    }
    pkt->popLabel();
}

// --- drain, write-back -------------------------------------------------------

void
NDCManager::checkDrain()
{
    if (drainState() == DrainState::Draining && orb.empty() &&
        crb.empty() && wbBuffer.empty() && locQueue.empty() &&
        farQueue.empty() && farWritesInFlight == 0) {
        DPRINTF(Drain, "NDC manager drained\n");
        signalDrainDone();
    }
}

DrainState
NDCManager::drain()
{
    if (orb.empty() && crb.empty() && wbBuffer.empty() && locQueue.empty() &&
        farQueue.empty() && farWritesInFlight == 0) {
        return DrainState::Drained;
    }
    DPRINTF(Drain, "NDC manager not drained: ORB %d, CRB %d, WB %d, far "
            "writes %d\n", orb.size(), crb.size(), wbBuffer.size(),
            farWritesInFlight);
    // the drain waits for every line's last WR: none may stay queued below
    // the controller's write threshold, which ignores a drain once the
    // controller itself has reported drained (A3.12)
    markAllUrgent();
    kickFar();
    return DrainState::Draining;
}

void
NDCManager::memWriteback()
{
    // called after a drain: nothing is in flight, the victim buffers are
    // empty (the controller drains only with all credits back)
    for (unsigned pc = 0; pc < 2; ++pc) {
        NDCDevice &dev = device(pc);
        panic_if(dev.inFlight() != 0 || !wbBuffer.empty(),
                 "NDC manager %s: memWriteback before the drain finished",
                 name());
        for (unsigned bg = 0; bg < map->bankGroups(); ++bg) {
            panic_if(dev.vbOccupancy(bg) != 0,
                     "NDC manager %s: memWriteback with a victim buffer "
                     "in use", name());
        }
        // NDC_TASK Sec. 7.1: every dirty line goes to main memory
        unsigned n = 0;
        dev.forEachDirty([&](const NDCLocation &loc, const uint8_t *data) {
            writeMain(victimLine(loc), data);
            ++n;
        });
        dev.markAllClean();
        DPRINTF(NDC, "memWriteback: pseudo-channel %d wrote %d dirty "
                "lines\n", pc, n);
    }
}

void
NDCManager::memInvalidate()
{
    for (unsigned pc = 0; pc < 2; ++pc)
        device(pc).invalidateAll();
}

NDCManager::NDCManagerStats::NDCManagerStats(NDCManager &m)
    : statistics::Group(&m, "ndc"),
      ADD_STAT(readReqs, statistics::units::Count::get(), "read requests"),
      ADD_STAT(writeReqs, statistics::units::Count::get(),
               "write requests"),
      ADD_STAT(partialWrites, statistics::units::Count::get(),
               "writes smaller than a line (read first)"),
      ADD_STAT(readHits, statistics::units::Count::get(),
               "read requests that hit in the set"),
      ADD_STAT(readVBHits, statistics::units::Count::get(),
               "read requests that hit in the victim buffer"),
      ADD_STAT(readMisses, statistics::units::Count::get(),
               "read requests that missed"),
      ADD_STAT(readMissWB, statistics::units::Count::get(),
               "read misses served from the WB buffer"),
      ADD_STAT(writeMisses, statistics::units::Count::get(),
               "write requests that missed"),
      ADD_STAT(coldMisses, statistics::units::Count::get(),
               "misses (read or write) to a line never in the cache "
               "since the run started"),
      ADD_STAT(capacityMisses, statistics::units::Count::get(),
               "non-cold misses that a fully associative LRU cache of the "
               "same size also has (only with diag_shadow_lines)"),
      ADD_STAT(conflictMisses, statistics::units::Count::get(),
               "non-cold misses that a fully associative LRU cache of the "
               "same size does not have (only with diag_shadow_lines)"),
      ADD_STAT(fills, statistics::units::Count::get(),
               "fills (WR with D = 0) after read misses"),
      ADD_STAT(locRDs, statistics::units::Count::get(), "RD commands sent"),
      ADD_STAT(locWRs, statistics::units::Count::get(), "WR commands sent"),
      ADD_STAT(resReceived, statistics::units::Count::get(),
               "rescued victims received (RES)"),
      ADD_STAT(farReads, statistics::units::Count::get(),
               "reads from main memory"),
      ADD_STAT(farWrites, statistics::units::Count::get(),
               "write-backs to main memory"),
      ADD_STAT(crbWaits, statistics::units::Count::get(),
               "requests that waited in the CRB for a busy line"),
      ADD_STAT(refusedReqs, statistics::units::Count::get(),
               "requests refused (ORB or CRB full)"),
      ADD_STAT(resRefused, statistics::units::Count::get(),
               "RES refused because the WB buffer was full"),
      ADD_STAT(totReadHitLat, statistics::units::Tick::get(),
               "total read-hit latency, arrival to reply"),
      ADD_STAT(totReadMissLat, statistics::units::Tick::get(),
               "total read-miss latency, arrival to reply"),
      ADD_STAT(totReadMissDetectLat, statistics::units::Tick::get(),
               "read misses: arrival to the miss response at the manager"),
      ADD_STAT(totReadMissFarLat, statistics::units::Tick::get(),
               "read misses that read main memory: miss response to the "
               "far data at the manager"),
      ADD_STAT(readMissFarReads, statistics::units::Count::get(),
               "read misses that read main memory"),
      ADD_STAT(avgReadHitLat, statistics::units::Rate<
                   statistics::units::Tick, statistics::units::Count>::get(),
               "average read-hit latency (set and VB hits)"),
      ADD_STAT(avgReadMissLat, statistics::units::Rate<
                   statistics::units::Tick, statistics::units::Count>::get(),
               "average read-miss latency"),
      ADD_STAT(locBytesRead, statistics::units::Byte::get(),
               "bytes read from the NDC (hits)"),
      ADD_STAT(locBytesWritten, statistics::units::Byte::get(),
               "bytes written to the NDC (WR)"),
      ADD_STAT(farBytesRead, statistics::units::Byte::get(),
               "bytes read from main memory"),
      ADD_STAT(farBytesWritten, statistics::units::Byte::get(),
               "bytes written to main memory")
{
    avgReadHitLat = totReadHitLat / (readHits + readVBHits);
    avgReadMissLat = totReadMissLat / readMisses;
}

} // namespace memory
} // namespace gem5
