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


class AlloyDRAMInterface(DRAMInterface):
    """One Alloy Cache HBM3 pseudo-channel (Qureshi and Loh, MICRO 2012):
    14 TADs per 1 KiB row, real bytes in its own store, the tag check at
    the first burst of each TAD access. Its range must be the pseudo-
    channel's own, non-interleaved slice of the channel: [pc x P,
    (pc + 1) x P), P = the pseudo-channel's cache bytes."""

    type = "AlloyDRAMInterface"
    cxx_header = "mem/alloy_dram_interface.hh"
    cxx_class = "gem5::memory::AlloyDRAMInterface"

    alloy_local_bytes = Param.MemorySize(
        "512MiB", "main memory behind the manager (sets the tag width)"
    )
    alloy_tag_bits = Param.Unsigned(
        0,
        "stored tag width in the 8 B tag word; 0 = the live width "
        "(Alloy Sec. 4.1 stores 42 bits)",
    )
    alloy_flips = VectorParam.String(
        [],
        "test / fault injection: 'tick bank row bit' entries; at tick, flip "
        "bit of the row (gem5 bank number = bank * bank_groups + bank "
        "group, row) of this pseudo-channel",
    )
