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
 * The Alloy Cache manager: the controller-side flow of a direct-mapped
 * Alloy Cache (Qureshi and Loh, MICRO 2012, Sec. 4) for one HBM3 channel,
 * without a predictor (serial access, the paper's SAM).
 *
 *  read:  RD(TAD) -> hit: reply.
 *              miss: WB buffer, else far read; reply; FILL (WR, D = 0).
 *  write: reply at once (if needed); RD(TAD) for the tag check, then
 *         WR(TAD) with D = 1 (Alloy needs the tag before a write; a
 *         partial write that misses reads the line from main memory).
 *  On a miss, a valid dirty TAD is the victim: its line comes with the RD
 *  (the TAD streams out either way, Alloy Sec. 4.1), its address is
 *  rebuilt from set + stored tag + channel bits, and it goes to the WB
 *  buffer and on to main memory. These are the ISPASS'23 Table II counts:
 *  read hit 1, read miss 3 (+1 far write if dirty), write hit 2, write
 *  miss 2 (+1).
 *
 * Direct-mapped: the victim seen by the RD is only right if nothing else
 * writes the set before this request's WR. So a SET is busy from the
 * request until the response of its last command; later requests to the
 * set (any line) wait in the CRB.
 *
 * The manager learns hit/miss only from the stored bytes, as read at RD
 * issue: a flipped tag, V or D bit changes the outcome (false hit, lost
 * line, lost or extra write-back). A victim whose stored tag names no line
 * of this channel (only a flipped bit can do that) cannot be written back;
 * it is counted as lost.
 *
 * It is the AbstractMemory of its slice of main memory: the backing store
 * holds main memory, written when a far write is sent. The DDR4 behind
 * the far port gives timing only.
 */

#ifndef __MEM_ALLOY_MANAGER_HH__
#define __MEM_ALLOY_MANAGER_HH__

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
#include "mem/alloy_addr_map.hh"
#include "mem/alloy_cmd.hh"
#include "mem/alloy_hbm_ctrl.hh"
#include "mem/alloy_store.hh"
#include "mem/ndc_shadow_lru.hh"
#include "mem/port.hh"
#include "mem/qport.hh"
#include "params/AlloyManager.hh"
#include "sim/eventq.hh"

namespace gem5
{

namespace memory
{

class AlloyManager : public AbstractMemory
{
  public:
    AlloyManager(const AlloyManagerParams &p);

    void init() override;

    /** Called by the channel's AlloyHBMCtrl when it is built. */
    void setController(AlloyHBMCtrl *c) { ctrl = c; }
    Port &getPort(const std::string &if_name,
                  PortID idx = InvalidPortID) override;

    DrainState drain() override;
    /** Write every dirty line (TADs, WB buffer) to main memory; gem5
     *  calls it before checkpoints and before KVM. */
    void memWriteback() override;
    /** Clear V of every TAD. */
    void memInvalidate() override;

  private:
    static constexpr unsigned LINE = AlloyCmd::lineBytes;

    class ResponsePort : public QueuedResponsePort
    {
      public:
        ResponsePort(const std::string &name, AlloyManager &m)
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
        AlloyManager &mgr;
    };

    class MgrRequestPort : public RequestPort
    {
      public:
        enum Side { LOC, FAR };
        MgrRequestPort(const std::string &name, AlloyManager &m, Side s)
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
        AlloyManager &mgr;
        const Side side;
    };

    /** One busy set: an ORB entry. */
    struct Entry
    {
        enum class State { WaitRd, WaitFarRd, WaitWr };

        Addr line = 0;              ///< physical line address
        AlloyLocation loc;
        State state = State::WaitRd;
        /** The requestor's read, answered when the data arrives. */
        PacketPtr read = nullptr;
        /** Write data of a requestor write (offset, size inside the
         *  line), merged into the line. */
        bool isWrite = false;
        bool dirtyWrite = true;     ///< D of the write (WritebackClean: 0)
        bool hitDirty = false;      ///< the write hit a dirty line
        unsigned wrOffset = 0;
        unsigned wrSize = 0;
        uint8_t wrBytes[LINE];
        /** The line being written by the WR (state WaitWr) and its D. */
        uint8_t data[LINE];
        bool dirty = false;
        /** The RD and WR packets while the controller holds them (a
         *  functional write must update their data too). */
        PacketPtr locRd = nullptr;
        PacketPtr locWr = nullptr;
        /** Something waits for this set's WR (A3.12). */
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
        /** A read miss: when the manager learnt it. */
        Tick missKnown = 0;
    };

    // --- request side -----------------------------------------------------
    bool recvTimingReq(PacketPtr pkt);
    Tick recvAtomic(PacketPtr pkt);
    void recvFunctional(PacketPtr pkt);

    /** Something waits for this set's last command: its WR must not stay
     *  queued below the controller's write threshold (A3.12). */
    void markUrgent(Entry *e);
    /** No ORB entry is free: every WR in flight is urgent. */
    void markAllUrgent();
    /** The set is in the ORB or a request to it waits in the CRB. */
    bool setBusy(uint64_t set) const;
    /** Make the set busy and send its first command (always an RD). */
    void startRequest(PacketPtr pkt);
    /** The set's last command has finished: free it, start waiting
     *  requests. */
    void finish(Entry *e);
    /** The line's data is known (hit, WB buffer or far memory). */
    void haveLine(Entry *e, const uint8_t *line_data, Tick latency);
    void respond(PacketPtr pkt, Tick latency);
    bool canAccept() const;

    // --- local (Alloy HBM) and far side --------------------------------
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
    /** A dirty victim's line -> WB buffer; false if the buffer is full. */
    bool acceptVictim(Addr line, const uint8_t *data);
    PacketPtr makeLocPacket(Entry *e, AlloyCmd::Kind kind);

    // --- helpers ------------------------------------------------------------
    Addr lineOf(Addr a) const { return a & ~Addr(LINE - 1); }
    AlloyLocation locate(Addr line) const;
    /** Physical line of (set, tag); false if the tag names no line of this
     *  channel (a flipped tag bit). */
    bool victimLine(uint64_t set, uint64_t tag, Addr &line) const;
    AlloyStore &store(unsigned pc) const;
    void readMain(Addr line, uint8_t *out);
    void writeMain(Addr line, const uint8_t *in);
    void checkDrain();
    /** First time this line misses since the run started: a cold
     *  (compulsory) miss. */
    bool firstMiss(Addr line);
    std::vector<bool> seenLines;
    /** Count a miss of entry e: cold, or (with the shadow model) capacity
     *  or conflict. */
    void classifyMiss(const Entry *e);
    /** Diagnostic fully associative LRU shadow (diag_shadow_lines > 0). */
    std::unique_ptr<NDCShadowLRU> shadow;

    ResponsePort port;
    MgrRequestPort locPort;
    MgrRequestPort farPort;

    AlloyHBMCtrl *ctrl = nullptr;
    const AlloyAddrMap *map = nullptr;
    const unsigned orbMaxSize;
    const unsigned crbMaxSize;
    const unsigned wbMaxSize;
    const Tick frontendLatency;
    const Tick backendLatency;
    /** Latency of an atomic access; 0: frontend + backend. */
    const Tick atomicLatency;
    RequestorID locRequestor = Request::invldRequestorId;
    RequestorID farRequestor = Request::invldRequestorId;

    /** Busy sets, by set number in the channel. */
    std::unordered_map<uint64_t, Entry *> orb;
    /** Frames already logged for RowPress mapping discovery (R3). */
    std::unordered_set<Addr> rpSeenFrames;

    /** A request waiting for a busy set, and when it started to wait. */
    struct Waiting
    {
        PacketPtr pkt;
        Tick since;
    };
    /** Requests to busy sets, oldest first; the manager owns them. */
    std::deque<Waiting> crb;
    /** WB buffer: dirty victims waiting for their far write. */
    std::map<Addr, std::array<uint8_t, LINE>> wbBuffer;
    std::deque<Addr> wbOrder;

    std::deque<PacketPtr> locQueue;
    std::deque<PacketPtr> farQueue;
    bool locWaitRetry = false;
    bool farWaitRetry = false;
    bool retryReq = false;          ///< a requestor was refused
    bool locRespRefused = false;    ///< an RD response was refused
    unsigned farWritesInFlight = 0;
    std::unique_ptr<Packet> pendingDelete;

    EventFunctionWrapper locSendEvent;
    EventFunctionWrapper farSendEvent;
    EventFunctionWrapper retryCheckEvent;

    struct AlloyManagerStats : public statistics::Group
    {
        AlloyManagerStats(AlloyManager &m);

        statistics::Scalar readReqs;
        statistics::Scalar writeReqs;
        statistics::Scalar partialWrites;
        statistics::Scalar readHits;
        statistics::Scalar readMisses;
        statistics::Scalar readMissWB;
        statistics::Scalar writeHits;
        statistics::Scalar writeMisses;
        statistics::Scalar coldMisses;
        statistics::Scalar capacityMisses;
        statistics::Scalar conflictMisses;
        statistics::Scalar fills;
        statistics::Scalar dirtyVictims;
        statistics::Scalar lostVictims;
        statistics::Scalar wbMerges;
        statistics::Scalar locRDs;
        statistics::Scalar locWRs;
        statistics::Scalar farReads;
        statistics::Scalar farWrites;
        statistics::Scalar crbWaits;
        statistics::Scalar crbWaitTicks;
        statistics::Scalar crbWaitMax;
        statistics::Formula avgCrbWait;
        statistics::Scalar refusedReqs;
        statistics::Scalar wbRefused;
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
    } alloyStats;
};

} // namespace memory
} // namespace gem5

#endif // __MEM_ALLOY_MANAGER_HH__
