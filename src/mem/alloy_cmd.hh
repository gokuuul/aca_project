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
 * The Alloy Cache command and its result, carried on a packet as a gem5
 * packet extension (as NDCCmd does for NDC).
 *
 * The Alloy manager attaches it to every packet it sends to the Alloy
 * HBM3 controller: a TAD read (RD) for every request, and a TAD write
 * (WR, the tag word and the 64 B line) for fills and CPU writes (Alloy
 * Sec. 4.1). The packet's address is the TAD's burst window in its
 * pseudo-channel (AlloyAddrMap::pcLocalAddr) and its size the window
 * (3 x 32 B); the pseudo-channel comes from loc.pc, not from an address
 * bit.
 *
 * The interface reads or writes the stored TAD when the command issues to
 * the DRAM, at its first burst, and fills in the result (as NDC_TASK Sec.
 * 7.2 requires for NDC): so a bit flipped in the row before that moment
 * changes the decision. The other bursts are timing only.
 */

#ifndef __MEM_ALLOY_CMD_HH__
#define __MEM_ALLOY_CMD_HH__

#include <array>
#include <cstdint>
#include <memory>

#include "base/extensible.hh"
#include "base/types.hh"
#include "mem/alloy_addr_map.hh"
#include "mem/packet.hh"

namespace gem5
{

namespace memory
{

struct AlloyCmd : public Extension<Packet, AlloyCmd>
{
    static constexpr unsigned lineBytes = 64;
    using Line = std::array<uint8_t, lineBytes>;

    enum class Kind { RD, WR };

    enum class Result
    {
        None,       ///< not issued yet
        Hit,        ///< RD: stored tag and V match, the TAD's line returned
        Miss,       ///< RD: no match; the victim's tag, V, D and line
                    ///< returned (Alloy Sec. 4.1: the TAD streams out
                    ///< either way)
        Written     ///< WR: the TAD was written
    };

    Kind kind = Kind::RD;
    /** Set, slot, DRAM coordinates and tag of the requested line. */
    AlloyLocation loc;

    // --- WR: what to write ---------------------------------------------
    /** The D bit to write (fill: false; CPU write: true). V is always
     *  written as 1. */
    bool dirty = false;
    /** The line to write into the TAD. */
    Line data{};

    // --- filled in when the command issues -----------------------------
    Result result = Result::None;
    /** RD: the stored tag word's fields, as read at issue (on a miss,
     *  the victim's; with a flipped bit, the flipped value). */
    uint64_t storedTag = 0;
    bool storedValid = false;
    bool storedDirty = false;
    /** RD: the TAD's line as read at issue (on a hit, the requested
     *  line; on a miss, the victim's, for its write-back). */
    Line snapshot{};
    /** Decided at the first burst; the other bursts are timing only. */
    bool decided = false;
    /** Tick of the first burst's column command. */
    Tick issueTick = 0;
    /** Whether the first burst found its row open. */
    bool rowHit = false;
    /** Bursts of this command that have issued so far. */
    unsigned burstsIssued = 0;
    /** Bursts this command was split into (set when it is queued). */
    unsigned bursts = 0;
    /** WR: something waits for this WR's response (a request to its set
     *  in the manager's CRB, or a full ORB): the controller must not leave
     *  it in its write queue below the write threshold. */
    bool urgent = false;

    std::unique_ptr<ExtensionBase>
    clone() const override
    {
        return std::make_unique<AlloyCmd>(*this);
    }

    static const char *
    kindName(Kind k)
    {
        return k == Kind::RD ? "RD" : "WR";
    }

    static const char *
    resultName(Result r)
    {
        switch (r) {
          case Result::Hit: return "hit";
          case Result::Miss: return "miss";
          case Result::Written: return "written";
          default: return "-";
        }
    }
};

} // namespace memory
} // namespace gem5

#endif // __MEM_ALLOY_CMD_HH__
