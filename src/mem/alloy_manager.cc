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

#include "mem/alloy_manager.hh"

#include <algorithm>
#include <cstring>

#include "base/trace.hh"
#include "debug/Alloy.hh"
#include "debug/Drain.hh"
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

AlloyManager::AlloyManager(const AlloyManagerParams &p)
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
      alloyStats(*this)
{
    if (p.diag_shadow_lines)
        shadow = std::make_unique<NDCShadowLRU>(p.diag_shadow_lines);
}

void
AlloyManager::init()
{
    AbstractMemory::init();
    fatal_if(!ctrl, "Alloy manager %s: no AlloyHBMCtrl names it", name());
    locRequestor = ctrl->system()->getRequestorId(this, "loc");
    farRequestor = ctrl->system()->getRequestorId(this, "far");
    fatal_if(!port.isConnected() || !locPort.isConnected() ||
             !farPort.isConnected(),
             "Alloy manager %s: all three ports must be connected", name());
    fatal_if(isNull(), "Alloy manager %s holds main memory, it cannot be "
             "null", name());
    fatal_if(getAddrRange().start() != 0,
             "Alloy manager %s: its range must start at 0", name());
    map = &ctrl->alloyInterface(0)->addrMap();
    fatal_if(getAddrRange().size() != map->localBytes(),
             "Alloy manager %s: range of %d bytes, the Alloy map expects "
             "%d (alloy_local_bytes)", name(), getAddrRange().size(),
             map->localBytes());
    seenLines.assign(map->localBytes() / LINE, false);
    port.sendRangeChange();
}

bool
AlloyManager::firstMiss(Addr line)
{
    const Addr i = getAddrRange().removeIntlvBits(line) / LINE;
    if (seenLines[i])
        return false;
    seenLines[i] = true;
    return true;
}

void
AlloyManager::classifyMiss(const Entry *e)
{
    if (firstMiss(e->line))
        ++alloyStats.coldMisses;
    else if (shadow && !e->shadowHit)
        ++alloyStats.capacityMisses;
    else if (shadow)
        ++alloyStats.conflictMisses;
}

Port &
AlloyManager::getPort(const std::string &if_name, PortID idx)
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

AlloyLocation
AlloyManager::locate(Addr line) const
{
    // Alloy Sec. 4.1: set and tag from the local line address (channel
    // bits PA[13:12] removed)
    return map->map(getAddrRange().removeIntlvBits(line));
}

bool
AlloyManager::victimLine(uint64_t set, uint64_t tag, Addr &line) const
{
    // the victim's address is rebuilt from set + stored tag, plus the
    // channel bits; a flipped tag bit can name a line past main memory
    const Addr local = map->lineAddr(set, tag);
    if (local >= map->localBytes())
        return false;
    line = getAddrRange().addIntlvBits(local);
    return true;
}

AlloyStore &
AlloyManager::store(unsigned pc) const
{
    return ctrl->alloyInterface(pc)->store();
}

void
AlloyManager::readMain(Addr line, uint8_t *out)
{
    std::memcpy(out, toHostAddr(line), LINE);
}

void
AlloyManager::writeMain(Addr line, const uint8_t *in)
{
    std::memcpy(toHostAddr(line), in, LINE);
}

bool
AlloyManager::setBusy(uint64_t set) const
{
    if (orb.count(set))
        return true;
    for (const Waiting &w : crb) {
        if (locate(lineOf(w.pkt->getAddr())).set == set)
            return true;
    }
    return false;
}

void
AlloyManager::markUrgent(Entry *e)
{
    if (e->urgent)
        return;
    e->urgent = true;
    if (e->locWr) {
        e->locWr->getExtension<AlloyCmd>()->urgent = true;
        ctrl->urgentWrite(e->loc.pc);
    }
}

void
AlloyManager::markAllUrgent()
{
    for (auto &kv : orb)
        markUrgent(kv.second);
}

bool
AlloyManager::canAccept() const
{
    return orb.size() + port.respQueueSize() < orbMaxSize &&
           crb.size() < crbMaxSize;
}

void
AlloyManager::respond(PacketPtr pkt, Tick latency)
{
    assert(pkt->needsResponse());
    pkt->makeResponse();
    Tick when = curTick() + latency + pkt->headerDelay + pkt->payloadDelay;
    pkt->headerDelay = pkt->payloadDelay = 0;
    port.schedTimingResp(pkt, when);
}

// --- requests ------------------------------------------------------------

bool
AlloyManager::recvTimingReq(PacketPtr pkt)
{
    panic_if(pkt->cacheResponding(), "Alloy manager %s: cache responding",
             name());
    panic_if(!(pkt->isRead() || pkt->isWrite()),
             "Alloy manager %s: unexpected %s", name(), pkt->print());
    // classic caches perform atomic ops themselves (as NDC, A3.15)
    panic_if(pkt->isAtomicOp(), "Alloy manager %s: atomic op %s not "
             "supported", name(), pkt->print());
    const Addr line = lineOf(pkt->getAddr());
    panic_if(lineOf(pkt->getAddr() + pkt->getSize() - 1) != line,
             "Alloy manager %s: %s crosses a line", name(), pkt->print());

    // a busy set waits in the CRB; a free one needs an ORB entry (ORB
    // entries + queued responses, as for F2.2)
    const AlloyLocation mloc = locate(line);
    // RowPress discovery (R3): log each physical frame's mapping once, so
    // the eviction set can be derived from the real device, not a guess
    if (debug::RowPressMap) {
        const Addr frame = line >> 12;
        if (rpSeenFrames.insert(frame).second) {
            const Addr local = getAddrRange().removeIntlvBits(line);
            DPRINTF(RowPressMap, "paddr %#x frame %#x -> pc %d bg %d "
                    "bank %d row %llu set %llu gem5bank %u\n", line, frame,
                    mloc.pc, mloc.bg, mloc.bank, mloc.row, mloc.set,
                    mloc.bank * map->bankGroups() + mloc.bg);
        }
    }
    const uint64_t set = mloc.set;
    const bool busy = setBusy(set);
    const bool room = busy ? crb.size() < crbMaxSize
                           : orb.size() + port.respQueueSize() < orbMaxSize;
    if (!room) {
        // only WR responses and reads' replies free ORB entries
        if (!busy)
            markAllUrgent();
        retryReq = true;
        ++alloyStats.refusedReqs;
        if (!retryCheckEvent.scheduled())
            schedule(retryCheckEvent, clockEdge(Cycles(1)));
        return false;
    }

    DPRINTF(Alloy, "mgr req %s addr %#x size %d set %d%s\n",
            pkt->cmdString(), pkt->getAddr(), pkt->getSize(), set,
            busy ? " (set busy)" : "");
    PacketPtr own = pkt;
    if (pkt->isRead()) {
        ++alloyStats.readReqs;
    } else {
        ++alloyStats.writeReqs;
        if (pkt->needsResponse()) {
            // ISPASS'23 (as NDC): a write is acknowledged when the manager
            // accepts it; keep our own copy of the data
            own = new Packet(pkt, false, true);
            own->setData(pkt->getConstPtr<uint8_t>());
            respond(pkt, frontendLatency + backendLatency);
        }
    }

    if (busy) {
        crb.push_back({own, curTick()});
        ++alloyStats.crbWaits;
        auto it = orb.find(set);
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
AlloyManager::processRetryCheck()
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
AlloyManager::startRequest(PacketPtr pkt)
{
    Entry *e = new Entry;
    e->line = lineOf(pkt->getAddr());
    e->loc = locate(e->line);
    e->arrival = curTick();
    if (shadow)
        e->shadowHit = shadow->access(e->line);
    assert(!orb.count(e->loc.set));
    orb[e->loc.set] = e;
    e->state = Entry::State::WaitRd;

    if (pkt->isRead()) {
        e->read = pkt;
    } else {
        e->isWrite = true;
        // a CPU-side write sets D; a clean write-back carries memory's
        // own data, so it is written clean (a hit keeps D)
        e->dirtyWrite = pkt->cmd != MemCmd::WritebackClean;
        e->wrOffset = pkt->getAddr() - e->line;
        e->wrSize = pkt->getSize();
        pkt->writeData(e->wrBytes);
        if (e->wrSize != LINE)
            ++alloyStats.partialWrites;
        pendingDelete.reset(pkt);
    }
    // Alloy Sec. 4.1: every access starts with the TAD read (a write
    // needs the tag check and the victim before it writes)
    sendLoc(makeLocPacket(e, AlloyCmd::Kind::RD));
}

void
AlloyManager::haveLine(Entry *e, const uint8_t *line_data, Tick latency)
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
            alloyStats.totReadMissLat += lat;
        else
            alloyStats.totReadHitLat += lat;
        respond(r, latency);
        if (!e->missed) {
            finish(e);
            return;
        }
        // after a miss, FILL the TAD (D = 0)
        e->dirty = false;
        ++alloyStats.fills;
    } else {
        // a write: merge its bytes into the line, WR with D = 1 (a clean
        // write-back keeps a hit line's D)
        std::memcpy(e->data + e->wrOffset, e->wrBytes, e->wrSize);
        e->dirty = e->dirtyWrite || e->hitDirty;
    }
    e->state = Entry::State::WaitWr;
    sendLoc(makeLocPacket(e, AlloyCmd::Kind::WR));
}

void
AlloyManager::finish(Entry *e)
{
    orb.erase(e->loc.set);
    delete e;

    // start waiting requests whose set is free now, oldest first; a set
    // started here is busy again for the later ones
    for (auto it = crb.begin(); it != crb.end() &&
         orb.size() + port.respQueueSize() < orbMaxSize;) {
        if (orb.count(locate(lineOf(it->pkt->getAddr())).set)) {
            ++it;
            continue;
        }
        const Waiting w = *it;
        it = crb.erase(it);
        const Tick waited = curTick() - w.since;
        alloyStats.crbWaitTicks += waited;
        if (waited > alloyStats.crbWaitMax.value())
            alloyStats.crbWaitMax = waited;
        startRequest(w.pkt);
    }
    // what is still in the CRB waits for a set (its WR) or for an ORB
    // entry (any WR)
    for (const Waiting &w : crb) {
        auto it = orb.find(locate(lineOf(w.pkt->getAddr())).set);
        if (it != orb.end())
            markUrgent(it->second);
        else
            markAllUrgent();
    }
    checkDrain();
}

// --- local side (Alloy HBM3 controller) ----------------------------------

PacketPtr
AlloyManager::makeLocPacket(Entry *e, AlloyCmd::Kind kind)
{
    // one TAD access: its burst window in its pseudo-channel's range
    RequestPtr req = std::make_shared<Request>(
        map->deviceAddr(e->loc), map->windowBytes(), 0, locRequestor);
    PacketPtr pkt = new Packet(req, kind == AlloyCmd::Kind::RD ?
                               MemCmd::ReadReq : MemCmd::WriteReq);
    pkt->allocate();
    auto cmd = std::make_shared<AlloyCmd>();
    cmd->kind = kind;
    cmd->loc = e->loc;
    if (kind == AlloyCmd::Kind::WR) {
        cmd->dirty = e->dirty;
        std::memcpy(cmd->data.data(), e->data, LINE);
        // A3.12: urgent if something waits for it, or while draining
        cmd->urgent = e->urgent || drainState() == DrainState::Draining;
        e->locWr = pkt;
        ++alloyStats.locWRs;
        alloyStats.locBytesWritten += map->windowBytes();
    } else {
        e->locRd = pkt;
        ++alloyStats.locRDs;
    }
    pkt->setExtension(cmd);
    return pkt;
}

void
AlloyManager::sendLoc(PacketPtr pkt)
{
    locQueue.push_back(pkt);
    if (!locWaitRetry && !locSendEvent.scheduled())
        schedule(locSendEvent, curTick());
}

void
AlloyManager::processLocSend()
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
AlloyManager::recvReqRetry(MgrRequestPort::Side side)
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
AlloyManager::acceptVictim(Addr line, const uint8_t *data)
{
    auto it = wbBuffer.find(line);
    if (it == wbBuffer.end() && wbBuffer.size() >= wbMaxSize)
        return false;
    if (it == wbBuffer.end()) {
        wbOrder.push_back(line);
        it = wbBuffer.emplace(line, std::array<uint8_t, LINE>{}).first;
    } else {
        // an older copy of the line still waits: the newer replaces it
        ++alloyStats.wbMerges;
    }
    std::memcpy(it->second.data(), data, LINE);
    ++alloyStats.dirtyVictims;
    DPRINTF(Alloy, "dirty victim line %#x to the WB buffer (%d entries)\n",
            line, wbBuffer.size());
    kickFar();
    return true;
}

bool
AlloyManager::locRecvTimingResp(PacketPtr pkt)
{
    auto cmd = pkt->getExtension<AlloyCmd>();
    panic_if(!cmd, "Alloy manager %s: response %s without an Alloy "
             "command", name(), pkt->print());
    auto it = orb.find(cmd->loc.set);
    panic_if(it == orb.end(), "Alloy manager %s: response for set %d that "
             "is not busy", name(), cmd->loc.set);
    Entry *e = it->second;
    DPRINTF(Alloy, "mgr resp %s line %#x issued %llu result %s\n",
            AlloyCmd::kindName(cmd->kind), e->line, cmd->issueTick,
            AlloyCmd::resultName(cmd->result));

    if (cmd->kind == AlloyCmd::Kind::WR) {
        assert(e->state == Entry::State::WaitWr && e->locWr == pkt);
        e->locWr = nullptr;
        finish(e);
        delete pkt;
        return true;
    }

    assert(e->state == Entry::State::WaitRd && e->locRd == pkt);
    const bool hit = cmd->result == AlloyCmd::Result::Hit;

    // Alloy Sec. 4.1: on a miss, a valid dirty TAD is the victim; its line
    // came with the RD. A full WB buffer refuses the response (the
    // controller retries it), as NDC refuses a RES.
    if (!hit && cmd->storedValid && cmd->storedDirty) {
        Addr vline;
        if (!victimLine(cmd->loc.set, cmd->storedTag, vline)) {
            ++alloyStats.lostVictims;
            DPRINTF(Alloy, "dirty victim of set %d has tag %#x: no such "
                    "line, lost\n", cmd->loc.set, cmd->storedTag);
        } else if (!acceptVictim(vline, cmd->snapshot.data())) {
            locRespRefused = true;
            ++alloyStats.wbRefused;
            return false;
        }
    }
    e->locRd = nullptr;
    alloyStats.locBytesRead += map->windowBytes();

    if (hit) {
        if (e->isWrite) {
            ++alloyStats.writeHits;
            e->hitDirty = cmd->storedDirty;
        } else {
            ++alloyStats.readHits;
        }
        haveLine(e, cmd->snapshot.data(), frontendLatency + backendLatency);
        delete pkt;
        return true;
    }

    e->missed = true;
    classifyMiss(e);
    if (e->isWrite) {
        ++alloyStats.writeMisses;
        if (e->wrSize == LINE) {
            // a full-line write needs nothing from memory
            haveLine(e, e->wrBytes, frontendLatency + backendLatency);
            delete pkt;
            return true;
        }
    } else {
        ++alloyStats.readMisses;
        e->missKnown = curTick();
        alloyStats.totReadMissDetectLat += curTick() - e->arrival;
    }

    // the line itself may be a dirty victim waiting in the WB buffer;
    // check it before main memory
    auto wb = wbBuffer.find(e->line);
    if (wb != wbBuffer.end()) {
        ++alloyStats.readMissWB;
        haveLine(e, wb->second.data(), frontendLatency + backendLatency);
    } else {
        e->state = Entry::State::WaitFarRd;
        RequestPtr req = std::make_shared<Request>(e->line, LINE, 0,
                                                   farRequestor);
        PacketPtr far = new Packet(req, MemCmd::ReadReq);
        far->allocate();
        farQueue.push_back(far);
        ++alloyStats.farReads;
        DPRINTF(Alloy, "far RD line %#x\n", e->line);
        kickFar();
    }
    delete pkt;
    return true;
}

// --- far side (main memory) ----------------------------------------------

void
AlloyManager::kickFar()
{
    if (!farWaitRetry && !farSendEvent.scheduled())
        schedule(farSendEvent, curTick());
}

void
AlloyManager::processFarSend()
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

        // write the victim to main memory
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
        // the far write is sent (as NDC)
        writeMain(line, it->second.data());
        wbBuffer.erase(it);
        wbOrder.pop_front();
        ++farWritesInFlight;
        ++alloyStats.farWrites;
        alloyStats.farBytesWritten += LINE;
        DPRINTF(Alloy, "far WR line %#x\n", line);
        if (locRespRefused) {
            locRespRefused = false;
            locPort.sendRetryResp();
        }
    }
}

bool
AlloyManager::farRecvTimingResp(PacketPtr pkt)
{
    if (pkt->isWrite()) {
        assert(farWritesInFlight > 0);
        --farWritesInFlight;
        delete pkt;
        checkDrain();
        return true;
    }

    const Addr line = pkt->getAddr();
    auto it = orb.find(locate(line).set);
    panic_if(it == orb.end() || it->second->line != line,
             "Alloy manager %s: far read of line %#x that is not busy",
             name(), line);
    Entry *e = it->second;
    assert(e->state == Entry::State::WaitFarRd);
    if (!e->isWrite) {
        alloyStats.totReadMissFarLat += curTick() - e->missKnown;
        ++alloyStats.readMissFarReads;
    }
    uint8_t buf[LINE];
    auto wb = wbBuffer.find(line);
    if (wb != wbBuffer.end())
        std::memcpy(buf, wb->second.data(), LINE);
    else
        readMain(line, buf);
    alloyStats.farBytesRead += LINE;
    delete pkt;
    // ISPASS'23: a miss reply pays the backend latency twice
    haveLine(e, buf, frontendLatency + 2 * backendLatency);
    return true;
}

// --- atomic, functional ----------------------------------------------------

Tick
AlloyManager::recvAtomic(PacketPtr pkt)
{
    panic_if(!orb.empty() || !crb.empty() || !wbBuffer.empty(),
             "Alloy manager %s: atomic access while timing requests are "
             "in flight", name());
    panic_if(!(pkt->isRead() || pkt->isWrite()),
             "Alloy manager %s: unexpected %s", name(), pkt->print());
    panic_if(pkt->isAtomicOp(), "Alloy manager %s: atomic op %s not "
             "supported", name(), pkt->print());
    const Addr line = lineOf(pkt->getAddr());
    panic_if(lineOf(pkt->getAddr() + pkt->getSize() - 1) != line,
             "Alloy manager %s: %s crosses a line", name(), pkt->print());
    // atomic_noncaching (KVM): caches are bypassed (as NDC)
    if (ctrl->system()->bypassCaches()) {
        access(pkt);
        return frontendLatency + backendLatency;
    }

    // the same TAD decisions as timing mode, timing ignored
    const AlloyLocation loc = locate(line);
    AlloyStore &st = store(loc.pc);
    const unsigned off = pkt->getAddr() - line;
    const AlloyStore::Tad t = st.readTad(loc);
    const bool hit = t.valid && t.tag == loc.tag;
    uint8_t buf[LINE];
    if (hit) {
        std::memcpy(buf, t.line, LINE);
    } else {
        // the dirty victim goes straight to main memory
        Addr vline;
        if (t.valid && t.dirty) {
            if (victimLine(loc.set, t.tag, vline))
                writeMain(vline, t.line);
            else
                ++alloyStats.lostVictims;
        }
        readMain(line, buf);
        firstMiss(line);
    }
    if (shadow)
        shadow->access(line);
    if (pkt->isRead()) {
        pkt->setData(buf + off);
        if (!hit)
            st.writeTad(loc, true, false, buf);     // fill, D = 0
    } else {
        pkt->writeData(buf + off);
        st.writeTad(loc, true, pkt->cmd != MemCmd::WritebackClean ||
                    (hit && t.dirty), buf);
    }
    if (pkt->needsResponse())
        pkt->makeResponse();
    return atomicLatency ? atomicLatency : frontendLatency + backendLatency;
}

void
AlloyManager::recvFunctional(PacketPtr pkt)
{
    pkt->pushLabel(name());
    const Addr addr = pkt->getAddr();
    const unsigned size = pkt->getSize();
    const Addr line = lineOf(addr);
    panic_if(lineOf(addr + size - 1) != line,
             "Alloy manager %s: functional %s crosses a line", name(),
             pkt->print());
    const AlloyLocation loc = locate(line);
    AlloyStore &st = store(loc.pc);
    auto orb_it = orb.find(loc.set);
    Entry *set_e = orb_it == orb.end() ? nullptr : orb_it->second;
    Entry *e = set_e && set_e->line == line ? set_e : nullptr;
    auto wb = wbBuffer.find(line);

    if (pkt->isRead()) {
        // newest copy wins. Start from main memory and lay each newer
        // copy on top: WB buffer, the TAD, the ORB, writes in the CRB.
        uint8_t out[LINE];
        readMain(line, out);
        if (wb != wbBuffer.end())
            std::memcpy(out, wb->second.data(), LINE);
        const AlloyStore::Tad t = st.readTad(loc);
        if (t.valid && t.tag == loc.tag)
            std::memcpy(out, t.line, LINE);
        if (e && e->state == Entry::State::WaitWr)
            std::memcpy(out, e->data, LINE);
        else if (e && e->isWrite)
            std::memcpy(out + e->wrOffset, e->wrBytes, e->wrSize);
        for (const Waiting &w : crb) {
            if (w.pkt->isWrite()) {
                copyOverlap(w.pkt->getAddr(),
                            w.pkt->getConstPtr<uint8_t>(),
                            w.pkt->getSize(), line, out, LINE);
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
        st.functionalWrite(loc, off, size, in);
        if (set_e && set_e->locRd) {
            // the set's RD has read the TAD, its response is on its way:
            // the snapshot it carries may be this line (hit or victim)
            auto cmd = set_e->locRd->getExtension<AlloyCmd>();
            Addr snap_line;
            if (cmd->decided && cmd->storedValid &&
                victimLine(loc.set, cmd->storedTag, snap_line) &&
                snap_line == line) {
                std::memcpy(cmd->snapshot.data() + off, in, size);
            }
        }
        if (e) {
            std::memcpy(e->data + off, in, size);
            if (e->state != Entry::State::WaitWr) {
                std::memcpy(e->fnBytes + off, in, size);
                for (unsigned i = off; i < off + size; ++i)
                    e->fnMask[i] = true;
            }
            if (e->locWr) {
                std::memcpy(e->locWr->getExtension<AlloyCmd>()->data.data() +
                            off, in, size);
            }
            if (e->isWrite) {
                copyOverlap(addr, in, size, line + e->wrOffset,
                            e->wrBytes, e->wrSize);
            }
        }
        for (const Waiting &w : crb) {
            if (w.pkt->isWrite()) {
                copyOverlap(addr, in, size, w.pkt->getAddr(),
                            w.pkt->getPtr<uint8_t>(), w.pkt->getSize());
            }
        }
        port.trySatisfyFunctional(pkt);     // queued responses
        functionalAccess(pkt);              // main memory; makes response
    } else {
        panic("Alloy manager %s: functional %s", name(), pkt->print());
    }
    pkt->popLabel();
}

// --- drain, write-back -------------------------------------------------------

void
AlloyManager::checkDrain()
{
    if (drainState() == DrainState::Draining && orb.empty() &&
        crb.empty() && wbBuffer.empty() && locQueue.empty() &&
        farQueue.empty() && farWritesInFlight == 0) {
        DPRINTF(Drain, "Alloy manager drained\n");
        signalDrainDone();
    }
}

DrainState
AlloyManager::drain()
{
    if (orb.empty() && crb.empty() && wbBuffer.empty() && locQueue.empty() &&
        farQueue.empty() && farWritesInFlight == 0) {
        return DrainState::Drained;
    }
    DPRINTF(Drain, "Alloy manager not drained: ORB %d, CRB %d, WB %d, far "
            "writes %d\n", orb.size(), crb.size(), wbBuffer.size(),
            farWritesInFlight);
    // the drain waits for every set's last WR: none may stay queued below
    // the controller's write threshold (A3.12)
    markAllUrgent();
    kickFar();
    return DrainState::Draining;
}

void
AlloyManager::memWriteback()
{
    // called after a drain: nothing is in flight
    panic_if(!orb.empty() || !wbBuffer.empty(),
             "Alloy manager %s: memWriteback before the drain finished",
             name());
    for (unsigned pc = 0; pc < map->pseudoChannels(); ++pc) {
        AlloyStore &st = store(pc);
        unsigned n = 0;
        st.forEachValid([&](const AlloyLocation &loc,
                            const AlloyStore::Tad &t) {
            if (!t.dirty)
                return;
            Addr vline;
            if (victimLine(loc.set, t.tag, vline))
                writeMain(vline, t.line);
            else
                ++alloyStats.lostVictims;
            st.writeTagWord(loc, t.tag, true, false);
            ++n;
        });
        DPRINTF(Alloy, "memWriteback: pseudo-channel %d wrote %d dirty "
                "lines\n", pc, n);
    }
}

void
AlloyManager::memInvalidate()
{
    for (unsigned pc = 0; pc < map->pseudoChannels(); ++pc) {
        AlloyStore &st = store(pc);
        st.forEachValid([&](const AlloyLocation &loc,
                            const AlloyStore::Tad &t) {
            st.writeTagWord(loc, t.tag, false, false);
        });
    }
}

AlloyManager::AlloyManagerStats::AlloyManagerStats(AlloyManager &m)
    : statistics::Group(&m, "alloy"),
      ADD_STAT(readReqs, statistics::units::Count::get(), "read requests"),
      ADD_STAT(writeReqs, statistics::units::Count::get(),
               "write requests"),
      ADD_STAT(partialWrites, statistics::units::Count::get(),
               "writes smaller than a line"),
      ADD_STAT(readHits, statistics::units::Count::get(),
               "read requests that hit"),
      ADD_STAT(readMisses, statistics::units::Count::get(),
               "read requests that missed"),
      ADD_STAT(readMissWB, statistics::units::Count::get(),
               "misses served from the WB buffer"),
      ADD_STAT(writeHits, statistics::units::Count::get(),
               "write requests that hit"),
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
      ADD_STAT(dirtyVictims, statistics::units::Count::get(),
               "dirty victims sent to the WB buffer"),
      ADD_STAT(lostVictims, statistics::units::Count::get(),
               "dirty victims whose stored tag names no line (a flipped "
               "tag bit): not written back"),
      ADD_STAT(wbMerges, statistics::units::Count::get(),
               "dirty victims that replaced an older copy of their line "
               "still in the WB buffer"),
      ADD_STAT(locRDs, statistics::units::Count::get(),
               "TAD RD commands sent"),
      ADD_STAT(locWRs, statistics::units::Count::get(),
               "TAD WR commands sent"),
      ADD_STAT(farReads, statistics::units::Count::get(),
               "reads from main memory"),
      ADD_STAT(farWrites, statistics::units::Count::get(),
               "write-backs to main memory"),
      ADD_STAT(crbWaits, statistics::units::Count::get(),
               "requests that waited in the CRB for a busy set"),
      ADD_STAT(crbWaitTicks, statistics::units::Tick::get(),
               "total time requests waited in the CRB"),
      ADD_STAT(crbWaitMax, statistics::units::Tick::get(),
               "longest time a request waited in the CRB"),
      ADD_STAT(avgCrbWait, statistics::units::Rate<
                   statistics::units::Tick, statistics::units::Count>::get(),
               "average time a waiting request spent in the CRB"),
      ADD_STAT(refusedReqs, statistics::units::Count::get(),
               "requests refused (ORB or CRB full)"),
      ADD_STAT(wbRefused, statistics::units::Count::get(),
               "RD responses refused because the WB buffer was full"),
      ADD_STAT(totReadHitLat, statistics::units::Tick::get(),
               "total read-hit latency, arrival to reply"),
      ADD_STAT(totReadMissLat, statistics::units::Tick::get(),
               "total read-miss latency, arrival to reply"),
      ADD_STAT(totReadMissDetectLat, statistics::units::Tick::get(),
               "read misses: arrival to the RD response at the manager"),
      ADD_STAT(totReadMissFarLat, statistics::units::Tick::get(),
               "read misses that read main memory: RD response to the far "
               "data at the manager"),
      ADD_STAT(readMissFarReads, statistics::units::Count::get(),
               "read misses that read main memory"),
      ADD_STAT(avgReadHitLat, statistics::units::Rate<
                   statistics::units::Tick, statistics::units::Count>::get(),
               "average read-hit latency"),
      ADD_STAT(avgReadMissLat, statistics::units::Rate<
                   statistics::units::Tick, statistics::units::Count>::get(),
               "average read-miss latency"),
      ADD_STAT(locBytesRead, statistics::units::Byte::get(),
               "bytes read from the Alloy HBM (TAD windows)"),
      ADD_STAT(locBytesWritten, statistics::units::Byte::get(),
               "bytes written to the Alloy HBM (TAD windows)"),
      ADD_STAT(farBytesRead, statistics::units::Byte::get(),
               "bytes read from main memory"),
      ADD_STAT(farBytesWritten, statistics::units::Byte::get(),
               "bytes written to main memory")
{
    avgReadHitLat = totReadHitLat / readHits;
    avgReadMissLat = totReadMissLat / readMisses;
    avgCrbWait = crbWaitTicks / crbWaits;
}

} // namespace memory
} // namespace gem5
