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

from m5.objects.DRAMInterface import DRAMInterface
from m5.params import *


# One NDC HBM3 pseudo-channel: a DRAM interface with the NDC device logic
# (tag compare, victim choice, victim buffers) run when a column command
# issues (NDC_TASK Sec. 7.2). The cache data and metadata live in the
# interface's NDC device; set null = True (assumption A3.5).
class NDCDRAMInterface(DRAMInterface):
    type = "NDCDRAMInterface"
    cxx_header = "mem/ndc_dram_interface.hh"
    cxx_class = "gem5::memory::NDCDRAMInterface"

    ndc_ways = Param.Unsigned(16, "ways per set: 16 (NDC16) or 8 (NDC8)")
    ndc_vb_entries = Param.Unsigned(
        16, "victim buffer entries per bank group (NDC Sec. IV-C)"
    )
    ndc_compare_delay = Param.Latency(
        "1.25ns", "in-subarray tag compare delay (NDC Sec. IV-A)"
    )
    ndc_tag_beats = Param.Unsigned(
        0, "extra bus beats to send the tag with RD/WR (Q8, off)"
    )
    ndc_dirty_evict_extra_delay = Param.Latency(
        "0ns", "extra same-bank-group gap after a dirty-evicting WR (Q14)"
    )
    ndc_local_bytes = Param.MemorySize(
        "512MiB", "main memory behind the manager (sets the tag width)"
    )
    ndc_page_bits = Param.Unsigned(12, "page offset bits (4 KiB pages)")
    ndc_pc_bit = Param.Unsigned(6, "address bit of the pseudo-channel")
    ndc_bg0_bit = Param.Unsigned(7, "address bit of bank group bit 0")
    ndc_seed = Param.UInt32(1, "seed of the random victim choice")
    ndc_diag_replacement = Param.String(
        "paper",
        "victim choice: paper (NDC Sec. IV-C, the default); random or lru "
        "are diagnostic-only variants (Phase 4-mini item 2)",
    )
