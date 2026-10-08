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
 * The NDC command and its result, carried on a packet as a gem5 packet
 * extension (NDC_TASK Sec. 7.3).
 *
 * The NDC manager attaches it to every packet it sends to the NDC HBM3
 * controller (RD with tag, WR with tag and data). The device fills in the
 * result when the command issues to the DRAM (NDC_TASK Sec. 7.2). The
 * controller creates RES packets itself and returns the rescued victim on
 * them.
 */

#ifndef __MEM_NDC_CMD_HH__
#define __MEM_NDC_CMD_HH__

#include <memory>

#include "base/extensible.hh"
#include "base/types.hh"
#include "mem/ndc_addr_map.hh"
#include "mem/packet.hh"

namespace gem5
{

namespace memory
{

struct NDCCmd : public Extension<Packet, NDCCmd>
{
    enum class Kind { RD, WR, RES };

    enum class Result
    {
        None,               ///< not issued yet
        Hit,                ///< RD hit in the set, data returned
        VBHit,              ///< RD hit in the victim buffer, data returned
        Miss,               ///< RD miss, no data (NDC Sec. IV-A)
        WrHit,              ///< WR hit
        WrMissInvalid,      ///< WR miss into an invalid way
        WrMissClean,        ///< WR miss, clean eviction
        WrMissDirty,        ///< WR miss, dirty eviction -> victim buffer
        Rescued,            ///< RES: a victim is returned
    };

    Kind kind = Kind::RD;
    /** WR: the D bit to write (fill: false, CPU write: true; NDC_TASK
     *  Sec. 4.3). */
    bool dirty = false;
    /** The set (DRAM coordinates) and tag of the line; for RES: the
     *  rescued victim's set and tag. */
    NDCLocation loc;

    // --- filled in when the command issues ---------------------------
    Result result = Result::None;
    int way = -1;
    /** The device decides once, at the first 32 B burst (NDC_TASK
     *  Sec. 7.2); the second burst is timing only. */
    bool decided = false;
    /** Tick of the first burst's column command. */
    Tick issueTick = 0;
    /** Bursts of this command that have issued so far. */
    unsigned burstsIssued = 0;
    /** Bursts this command was split into (set when it is queued). */
    unsigned bursts = 0;
    /** WR: tick the scheduler first found no credit for it (MaxTick: it
     *  never waited); for the credit-wait statistic. */
    Tick creditWaitStart = MaxTick;
    /** WR: something waits for this WR's response (a request for its line
     *  in the manager's CRB, or a full ORB): the controller must not leave
     *  it in its write queue below the write threshold. */
    bool urgent = false;

    std::unique_ptr<ExtensionBase>
    clone() const override
    {
        return std::make_unique<NDCCmd>(*this);
    }

    static const char *
    kindName(Kind k)
    {
        switch (k) {
          case Kind::RD: return "RD";
          case Kind::WR: return "WR";
          default: return "RES";
        }
    }

    static const char *
    resultName(Result r)
    {
        switch (r) {
          case Result::Hit: return "hit";
          case Result::VBHit: return "VB hit";
          case Result::Miss: return "miss";
          case Result::WrHit: return "hit";
          case Result::WrMissInvalid: return "miss, invalid way";
          case Result::WrMissClean: return "miss, clean eviction";
          case Result::WrMissDirty: return "miss, dirty eviction";
          case Result::Rescued: return "victim";
          default: return "-";
        }
    }
};

} // namespace memory
} // namespace gem5

#endif // __MEM_NDC_CMD_HH__
