# Copyright (c) 2026 The Regents of the University of California
# All rights reserved.
#
# Redistribution and use in source and binary forms, with or without
# modification, are permitted provided that the following conditions are
# met: redistributions of source code must retain the above copyright
# notice, this list of conditions and the following disclaimer;
# redistributions in binary form must reproduce the above copyright
# notice, this list of conditions and the following disclaimer in the
# documentation and/or other materials provided with the distribution;
# neither the name of the copyright holders nor the names of its
# contributors may be used to endorse or promote products derived from
# this software without specific prior written permission.
#
# THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
# "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
# LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR
# A PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
# OWNER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
# SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
# LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
# DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
# THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
# (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
# OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.

from m5.objects.AbstractMemory import AbstractMemory
from m5.params import *


# The Alloy Cache manager of one HBM3 channel (Qureshi and Loh, MICRO 2012,
# without a predictor): TAD read for every request, set-busy tracking, far
# reads and fills, dirty victims to the WB buffer and far write-backs. It
# holds its slice of main memory (the DDR4 behind far_req_port gives timing
# only). Its AlloyHBMCtrl names it (alloy_manager): a reference from the
# manager would make a cycle through System.memories.
class AlloyManager(AbstractMemory):
    type = "AlloyManager"
    cxx_header = "mem/alloy_manager.hh"
    cxx_class = "gem5::memory::AlloyManager"

    port = ResponsePort("requests from the system crossbar")
    loc_req_port = RequestPort("to the Alloy HBM3 controller")
    far_req_port = RequestPort("to main memory")

    orb_max_size = Param.Unsigned(128, "outstanding request buffer entries")
    crb_max_size = Param.Unsigned(32, "conflicting request buffer entries")
    wb_buffer_size = Param.Unsigned(64, "write-back buffer entries")
    static_frontend_latency = Param.Latency("10ns", "manager frontend")
    static_backend_latency = Param.Latency("10ns", "manager backend")
    atomic_latency = Param.Latency(
        "0ns", "latency of an atomic access; 0: frontend + backend"
    )
    diag_shadow_lines = Param.UInt64(
        0,
        "diagnostic: lines of a fully associative LRU shadow cache for "
        "the cold/capacity/conflict split of misses; 0 = off",
    )
