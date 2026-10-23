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

from m5.objects.HBMCtrl import HBMCtrl
from m5.params import *


class AlloyHBMCtrl(HBMCtrl):
    """One Alloy Cache HBM3 channel: dram and dram_2 are its two
    AlloyDRAMInterface pseudo-channels, each on its own slice of the
    channel's address space."""

    type = "AlloyHBMCtrl"
    cxx_header = "mem/alloy_hbm_ctrl.hh"
    cxx_class = "gem5::memory::AlloyHBMCtrl"

    alloy_manager = Param.AlloyManager("the Alloy manager this channel serves")

    # A TAD write is answered only after it issues and its set stays busy
    # until then. gem5's write-drain policy is kept, but a WR that
    # something waits for (the manager marks it urgent) is written as soon
    # as no read is waiting (A3.12, as for NDC). alloy_eager_writes = True
    # writes every queued WR as soon as no read is waiting.
    alloy_eager_writes = Param.Bool(False, "write all WRs when idle (A3.12)")
