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
 * The NDC manager: the controller-side flow of the Native DRAM Cache for
 * one HBM3 channel (NDC Fig. 12, NDC_TASK Sec. 4.3, 7.2, 7.3).
 *
 *  read:  RD -> hit / VB hit: reply.
 *              miss: WB buffer, else far read; reply; FILL (WR, D = 0).
 *  write: reply at once (if needed); WR with D = 1 (a partial write first
 *         reads the line: RD, and far read on a miss).
 *  RES:   the controller returns a rescued dirty victim; its address is
 *         rebuilt from set + tag + channel bits; WB buffer -> far write.
 *
 * A line is busy from the request until the device response of its last
 * command (for a read miss: the fill's WR response); later requests to it
 * wait in the CRB (NDC_TASK Sec. 7.2). Requests to other lines of the same
 * set are not held; the device orders them in DRAM issue order.
 *
 * The manager learns hit/miss only from device responses. It is the
 * AbstractMemory of its slice of main memory: the backing store holds main
 * memory, written when a far write is sent. The DDR4 behind the far port
 * gives timing only.
 */

#ifndef __MEM_NDC_MANAGER_HH__
#define __MEM_NDC_MANAGER_HH__

#include <array>
#include <bitset>
#include <deque>
#include <map>
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "base/statistics.hh"
#include "mem/abstract_mem.hh"
#include "mem/ndc_addr_map.hh"
#include "mem/ndc_cmd.hh"
#include "mem/ndc_hbm_ctrl.hh"
#include "mem/ndc_shadow_lru.hh"
#include "mem/port.hh"
#include "mem/qport.hh"
#include "params/NDCManager.hh"
#include "sim/eventq.hh"

namespace gem5
{

namespace memory
{

class NDCManager : public AbstractMemory
{
  public:
    NDCManager(const NDCManagerParams &p);

    void init() override;

    /** Called by the channel's NDCHBMCtrl when it is built. */
    void setController(NDCHBMCtrl *c) { ctrl = c; }
    Port &getPort(const std::string &if_name,
                  PortID idx = InvalidPortID) override;

    DrainState drain() override;
    /** Write every dirty line (sets, victim buffers, WB buffer) to main
     *  memory; gem5 calls it before checkpoints and before KVM. */
    void memWriteback() override;
    /** Clear V of every way. */
    void memInvalidate() override;

  private:
    static constexpr unsigned LINE = NDCDevice::LINE;

    class ResponsePort : public QueuedResponsePort
    {
      public:
        ResponsePort(const std::string &name, NDCManager &m)
            : QueuedResponsePort(name, queue), queue(m, *this, true),
              mgr(m)
        {}
        size_t respQueueSize() const { return queue.size(); }
        bool
        trySatisfyFunctional(PacketPtr pkt)
        {
            return queue.trySatisfyFunctional(pkt);
        }

      protected:
        Tick recvAtomic(PacketPtr pkt) override
        { return mgr.recvAtomic(pkt); }
        Tick
        recvAtomicBackdoor(PacketPtr pkt, MemBackdoorPtr &backdoor) override
        {
            // no backdoor: the newest data may be in the cache
            return mgr.recvAtomic(pkt);
        }
        void recvFunctional(PacketPtr pkt) override
        { mgr.recvFunctional(pkt); }
        bool recvTimingReq(PacketPtr pkt) override
        { return mgr.recvTimingReq(pkt); }
        AddrRangeList getAddrRanges() const override
        { return {mgr.getAddrRange()}; }

      private:
        RespPacketQueue queue;
        NDCManager &mgr;
    };

    class MgrRequestPort : public RequestPort
    {
      public:
        enum Side { LOC, FAR };
        MgrRequestPort(const std::string &name, NDCManager &m, Side s)
            : RequestPort(name), mgr(m), side(s)
        {}

      protected:
        bool
        recvTimingResp(PacketPtr pkt) override
        {
            return side == LOC ? mgr.locRecvTimingResp(pkt)
                               : mgr.farRecvTimingResp(pkt);
        }
        void
        recvReqRetry() override
        {
            mgr.recvReqRetry(side);
        }

      private:
        NDCManager &mgr;
        const Side side;
    };

    /** One busy line: an ORB entry. */
    struct Entry
    {
        enum class State { WaitRd, WaitFarRd, WaitWr };

        Addr line = 0;              ///< physical line address
        NDCLocation loc;
        State state = State::WaitRd;
        /** The requestor's read, answered when the data arrives. */
        PacketPtr read = nullptr;
        /** Write data of a requestor write (offset, size inside the line);
         *  merged into the line for a partial write. */
        bool isWrite = false;
        bool dirty = true;          ///< D bit of the WR (WritebackClean: 0)
        unsigned wrOffset = 0;
        unsigned wrSize = 0;
        uint8_t wrBytes[LINE];
        /** The line being written by the WR in flight (state WaitWr). */
        uint8_t data[LINE];
        /** That WR packet while the controller holds it (a functional
         *  write must update it too). */
        PacketPtr locWr = nullptr;
        /** Something waits for this line's WR (A3.12). */
        bool urgent = false;
        /** Functional writes that arrived while the line's data was on
         *  its way (RD or far read in flight): newer than that data, so
         *  laid on top of it when it arrives. */
        uint8_t fnBytes[LINE];
        std::bitset<LINE> fnMask;
        Tick arrival = 0;
        bool missed = false;
        /** The shadow model held the line when this request started. */
        bool shadowHit = false;
        /** A read miss: when the manager learnt it (item 5 split). */
        Tick missKnown = 0;
    };

    // --- request side -----------------------------------------------------
    bool recvTimingReq(PacketPtr pkt);
    Tick recvAtomic(PacketPtr pkt);
    void recvFunctional(PacketPtr pkt);

    /** Something waits for this line's last command: its WR must not
     *  stay queued below the controller's write threshold (A3.12). */
    void markUrgent(Entry *e);
    /** No ORB entry is free: every WR in flight is urgent. */
    void markAllUrgent();
    /** The line is in the ORB or a request to it waits in the CRB. */
    bool lineBusy(Addr line) const;
    /** Make the line busy and send its first command. */
    void startRequest(PacketPtr pkt);
    /** The line's last command has finished: free it, start waiting
     *  requests. */
    void finish(Entry *e);
    /** The line's data is known (hit, WB buffer or far memory). */
    void haveLine(Entry *e, const uint8_t *line_data, Tick latency);
    void respond(PacketPtr pkt, Tick latency);
    bool canAccept() const;

    // --- local (NDC HBM) and far side ----------------------------------
    bool locRecvTimingResp(PacketPtr pkt);
    bool farRecvTimingResp(PacketPtr pkt);
    void recvReqRetry(MgrRequestPort::Side side);
    void sendLoc(PacketPtr pkt);
    void processLocSend();
    /** Far reads first, then WB-buffer write-backs, while the far port
     *  takes them. */
    void processFarSend();
    void kickFar();
    void processRetryCheck();
    /** RES: rescued victim -> WB buffer; false if the buffer is full. */
    bool acceptVictim(PacketPtr pkt);
    PacketPtr makeLocPacket(Entry *e, NDCCmd::Kind kind);

    // --- helpers ------------------------------------------------------------
    Addr lineOf(Addr a) const { return a & ~Addr(LINE - 1); }
    NDCLocation locate(Addr line) const;
    Addr victimLine(const NDCLocation &loc) const;
    NDCDevice &device(unsigned pc) const;
    void readMain(Addr line, uint8_t *out);
    void writeMain(Addr line, const uint8_t *in);
    void checkDrain();
    /** First time this line misses since the run started (it is then
     *  brought into the cache): a cold (compulsory) miss. */
    bool firstMiss(Addr line);
    std::vector<bool> seenLines;
    /** Count a miss of entry e: cold, or (with the shadow model) capacity
     *  or conflict (Phase 4-mini item 2). */
    void classifyMiss(const Entry *e);
    /** Diagnostic fully associative LRU shadow (diag_shadow_lines > 0). */
    std::unique_ptr<NDCShadowLRU> shadow;

    ResponsePort port;
    MgrRequestPort locPort;
    MgrRequestPort farPort;

    NDCHBMCtrl *ctrl = nullptr;
    const NDCAddrMap *map = nullptr;
    const unsigned orbMaxSize;
    const unsigned crbMaxSize;
    const unsigned wbMaxSize;
    const Tick frontendLatency;
    const Tick backendLatency;
    /** Latency of an atomic access; 0: frontend + backend. */
    const Tick atomicLatency;
    RequestorID locRequestor = Request::invldRequestorId;
    RequestorID farRequestor = Request::invldRequestorId;

    std::unordered_map<Addr, Entry *> orb;
    /** Frames already logged for RowPress mapping discovery (R3). */
    std::unordered_set<Addr> rpSeenFrames;
    /** Requests to busy lines, oldest first; the manager owns them. */
    std::deque<PacketPtr> crb;
    /** WB buffer: rescued dirty victims waiting for their far write. */
    std::map<Addr, std::array<uint8_t, LINE>> wbBuffer;
    std::deque<Addr> wbOrder;

    std::deque<PacketPtr> locQueue;
    std::deque<PacketPtr> farQueue;
    bool locWaitRetry = false;
    bool farWaitRetry = false;
    bool retryReq = false;          ///< a requestor was refused
    bool locRespRefused = false;    ///< a RES was refused (WB buffer full)
    unsigned farWritesInFlight = 0;
    std::unique_ptr<Packet> pendingDelete;

    EventFunctionWrapper locSendEvent;
    EventFunctionWrapper farSendEvent;
    EventFunctionWrapper retryCheckEvent;

    struct NDCManagerStats : public statistics::Group
    {
        NDCManagerStats(NDCManager &m);

        statistics::Scalar readReqs;
        statistics::Scalar writeReqs;
        statistics::Scalar partialWrites;
        statistics::Scalar readHits;
        statistics::Scalar readVBHits;
        statistics::Scalar readMisses;
        statistics::Scalar readMissWB;
        statistics::Scalar writeMisses;
        statistics::Scalar coldMisses;
        statistics::Scalar capacityMisses;
        statistics::Scalar conflictMisses;
        statistics::Scalar fills;
        statistics::Scalar locRDs;
        statistics::Scalar locWRs;
        statistics::Scalar resReceived;
        statistics::Scalar farReads;
        statistics::Scalar farWrites;
        statistics::Scalar crbWaits;
        statistics::Scalar refusedReqs;
        statistics::Scalar resRefused;
        statistics::Scalar totReadHitLat;
        statistics::Scalar totReadMissLat;
        statistics::Scalar totReadMissDetectLat;
        statistics::Scalar totReadMissFarLat;
        statistics::Scalar readMissFarReads;
        statistics::Formula avgReadHitLat;
        statistics::Formula avgReadMissLat;
        statistics::Scalar locBytesRead;
        statistics::Scalar locBytesWritten;
        statistics::Scalar farBytesRead;
        statistics::Scalar farBytesWritten;
    } ndcStats;
};

} // namespace memory
} // namespace gem5

#endif // __MEM_NDC_MANAGER_HH__
