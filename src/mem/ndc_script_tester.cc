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

#include "mem/ndc_script_tester.hh"

#include <cstring>
#include <fstream>
#include <sstream>

#include "base/logging.hh"
#include "base/output.hh"
#include "sim/sim_exit.hh"
#include "sim/system.hh"

namespace gem5
{

namespace memory
{

NDCScriptTester::NDCScriptTester(const NDCScriptTesterParams &p)
    : ClockedObject(p),
      port(name() + ".port", *this),
      requestorId(p.system->getRequestorId(this)),
      maxOutstanding(p.max_outstanding),
      logName(p.log),
      issueEvent([this] { issue(); }, name() + ".issue")
{
    fatal_if(maxOutstanding == 0, "%s: max_outstanding must be > 0",
             name());
    parse(p.script);
}

void
NDCScriptTester::parse(const std::string &file)
{
    std::ifstream in(file);
    fatal_if(!in, "%s: cannot open script %s", name(), file);
    std::string line;
    unsigned n = 0;
    while (std::getline(in, line)) {
        ++n;
        auto hash = line.find('#');
        if (hash != std::string::npos)
            line.erase(hash);
        std::istringstream ls(line);
        std::string delay, op, addr, x;
        if (!(ls >> delay))
            continue;
        fatal_if(!(ls >> op) || op.size() != 1 ||
                 std::string("RWwS").find(op[0]) == std::string::npos,
                 "%s: %s:%d: bad command", name(), file, n);
        Cmd c;
        c.delay = std::stoull(delay, nullptr, 0);
        c.op = op[0];
        if (c.op != 'S') {
            fatal_if(!(ls >> addr), "%s: %s:%d: address missing", name(),
                     file, n);
            c.addr = std::stoull(addr, nullptr, 0);
            if (c.op == 'w') {
                fatal_if(!(ls >> x), "%s: %s:%d: size missing", name(),
                         file, n);
                c.size = std::stoul(x, nullptr, 0);
            } else {
                fatal_if(c.addr % 64, "%s: %s:%d: R/W need a line address",
                         name(), file, n);
            }
            if (ls >> x)
                c.byte = std::stoi(x, nullptr, 0);
            fatal_if(c.op != 'R' && c.byte < 0, "%s: %s:%d: data missing",
                     name(), file, n);
        }
        cmds.push_back(c);
    }
}

Port &
NDCScriptTester::getPort(const std::string &if_name, PortID idx)
{
    if (if_name == "port")
        return port;
    return ClockedObject::getPort(if_name, idx);
}

void
NDCScriptTester::startup()
{
    if (cmds.empty())
        finish();
    else
        schedule(issueEvent, curTick() + cmds[0].delay);
}

void
NDCScriptTester::issue()
{
    assert(next < cmds.size());
    Cmd &c = cmds[next];
    if (c.op == 'S' ? outstanding > 0 : outstanding >= maxOutstanding) {
        waiting = true;
        return;
    }
    if (c.op == 'S') {
        advance();
        return;
    }

    const bool rd = c.op == 'R';
    RequestPtr req = std::make_shared<Request>(c.addr, c.size, 0,
                                               requestorId);
    PacketPtr pkt = new Packet(req, rd ? MemCmd::ReadReq : MemCmd::WriteReq);
    pkt->allocate();
    if (!rd)
        std::memset(pkt->getPtr<uint8_t>(), c.byte, c.size);
    inFlight[pkt] = next;
    ++outstanding;
    c.sent = curTick();
    if (!port.sendTimingReq(pkt)) {
        retryPkt = pkt;
        return;
    }
    advance();
}

void
NDCScriptTester::advance()
{
    ++next;
    if (next < cmds.size())
        schedule(issueEvent, curTick() + cmds[next].delay);
    else if (outstanding == 0)
        finish();
}

void
NDCScriptTester::recvReqRetry()
{
    assert(retryPkt);
    PacketPtr pkt = retryPkt;
    retryPkt = nullptr;
    cmds[inFlight.at(pkt)].sent = curTick();
    if (!port.sendTimingReq(pkt)) {
        retryPkt = pkt;
        return;
    }
    advance();
}

bool
NDCScriptTester::recvTimingResp(PacketPtr pkt)
{
    auto it = inFlight.find(pkt);
    panic_if(it == inFlight.end(), "%s: unexpected response %s", name(),
             pkt->print());
    Cmd &c = cmds[it->second];
    inFlight.erase(it);
    c.answered = curTick();
    if (c.op == 'R' && c.byte >= 0) {
        const uint8_t *d = pkt->getConstPtr<uint8_t>();
        for (unsigned i = 0; i < c.size; ++i)
            c.ok = c.ok && d[i] == uint8_t(c.byte);
        if (!c.ok) {
            ++errors;
            warn("%s: read of %#x returned %#x, expected %#x", name(),
                 c.addr, d[0], c.byte);
        }
    }
    delete pkt;
    --outstanding;

    if (waiting) {
        waiting = false;
        if (!issueEvent.scheduled())
            schedule(issueEvent, curTick());
    } else if (next >= cmds.size() && outstanding == 0) {
        finish();
    }
    return true;
}

void
NDCScriptTester::finish()
{
    OutputStream *os = simout.create(logName);
    std::ostream &out = *os->stream();
    for (size_t i = 0; i < cmds.size(); ++i) {
        const Cmd &c = cmds[i];
        if (c.op == 'S')
            continue;
        out << i << ' ' << c.op << " 0x" << std::hex << c.addr << std::dec
            << ' ' << c.sent << ' ' << c.answered << ' ' << c.ok << '\n';
    }
    out << "errors " << errors << '\n';
    simout.close(os);
    exitSimLoop("NDC script done");
}

} // namespace memory
} // namespace gem5
