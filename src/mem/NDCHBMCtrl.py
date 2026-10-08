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


# One NDC HBM3 channel: HBMCtrl with the NDC command scheduling (credits,
# RES, deferred write responses, no write merging; NDC_TASK Sec. 7.3).
# Both dram and dram_2 must be NDCDRAMInterfaces.
class NDCHBMCtrl(HBMCtrl):
    type = "NDCHBMCtrl"
    cxx_header = "mem/ndc_hbm_ctrl.hh"
    cxx_class = "gem5::memory::NDCHBMCtrl"

    ndc_manager = Param.NDCManager("the NDC manager this channel serves")

    # A WR is answered only after it issues (NDC_TASK Sec. 7.3) and its
    # line stays busy until then. gem5's write-drain policy is kept, but a
    # WR that something waits for (the manager marks it urgent) is written
    # as soon as no read is waiting (A3.12). ndc_eager_writes = True writes
    # every queued WR as soon as no read is waiting (write_low_thresh 0).
    ndc_eager_writes = Param.Bool(False, "write all WRs when idle (A3.12)")
