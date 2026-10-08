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
 * A test requestor for the Phase 3 NDC tests: it issues the reads and
 * writes of a text script, checks read data, and logs when each request
 * was sent and answered.
 *
 * Script, one command per line ('#' starts a comment):
 *   <delay> R <addr>               read the 64 B line
 *   <delay> R <addr> <byte>        read it and check every byte == byte
 *   <delay> W <addr> <byte>        write the 64 B line, every byte = byte
 *   <delay> w <addr> <size> <byte> write size bytes (a partial write)
 *   <delay> S                      wait until every request is answered
 * <delay> is in ticks after the previous command. Numbers may be decimal
 * or 0x hex. At most max_outstanding requests are in flight.
 *
 * Log (one line per request): index op addr sent answered ok
 * The last line is "errors <n>". The simulation exits when the script is
 * done and every request is answered.
 */

#ifndef __MEM_NDC_SCRIPT_TESTER_HH__
#define __MEM_NDC_SCRIPT_TESTER_HH__

#include <string>
#include <unordered_map>
#include <vector>

#include "mem/port.hh"
#include "params/NDCScriptTester.hh"
#include "sim/clocked_object.hh"
#include "sim/eventq.hh"

namespace gem5
{

namespace memory
{

class NDCScriptTester : public ClockedObject
{
  public:
    NDCScriptTester(const NDCScriptTesterParams &p);

    void startup() override;
    Port &getPort(const std::string &if_name,
                  PortID idx = InvalidPortID) override;

  private:
    struct Cmd
    {
        Tick delay = 0;
        char op = 'R';
        Addr addr = 0;
        unsigned size = 64;
        int byte = -1;          ///< write value, or expected read value
        Tick sent = 0;
        Tick answered = 0;
        bool ok = true;
    };

    class TesterPort : public RequestPort
    {
      public:
        TesterPort(const std::string &name, NDCScriptTester &t)
            : RequestPort(name), tester(t)
        {}

      protected:
        bool recvTimingResp(PacketPtr pkt) override
        { return tester.recvTimingResp(pkt); }
        void recvReqRetry() override { tester.recvReqRetry(); }

      private:
        NDCScriptTester &tester;
    };

    void parse(const std::string &file);
    void issue();
    void advance();
    void finish();
    bool recvTimingResp(PacketPtr pkt);
    void recvReqRetry();

    TesterPort port;
    const RequestorID requestorId;
    const unsigned maxOutstanding;
    const std::string logName;

    std::vector<Cmd> cmds;
    size_t next = 0;                ///< next command to issue
    unsigned outstanding = 0;
    PacketPtr retryPkt = nullptr;
    bool waiting = false;           ///< waiting for a response to go on
    unsigned errors = 0;
    std::unordered_map<PacketPtr, size_t> inFlight;

    EventFunctionWrapper issueEvent;
};

} // namespace memory
} // namespace gem5

#endif // __MEM_NDC_SCRIPT_TESTER_HH__
