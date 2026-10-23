# Runs an NDCScriptTester script (Phase 3 tests) against the Table III
# memory: NDC16 / NDC8 (Phase 3), the direct-mapped baseline (Phase 2) or
# the Alloy Cache.
#
#   gem5.opt [--debug-flags=NDC] configs/ndc/ndc_script.py --script s.txt
#
# The tester log (send/answer ticks, data checks) is written to
# <outdir>/ndc_script.log.

import argparse
import os
import sys

import m5
from m5.objects import *

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from ndc_memory import AlloyMemory, DRAMCacheMemory, NDCMemory

parser = argparse.ArgumentParser()
parser.add_argument("--script", required=True)
parser.add_argument("--memory", choices=["ndc16", "ndc8", "baseline", "alloy"],
                    default="ndc16")
parser.add_argument("--vb-entries", type=int, default=16)
parser.add_argument("--ndc-eager-writes", action="store_true",
                    help="NDC: write every queued WR when idle (A3.12)")
parser.add_argument("--max-outstanding", type=int, default=1)
parser.add_argument("--alloy-flip", action="append", default=[],
                    help="Alloy: 'channel pc tick bank row bit', a bit to "
                         "flip (repeatable)")
parser.add_argument("--seed", type=int, default=1)
parser.add_argument("--dirty-evict-extra-delay", default="0ns")
parser.add_argument("--mem-ctrl-static-latency", default="10ns")
parser.add_argument("--clock", default="3.2GHz",
                    help="clock of the tester, crossbar and managers; "
                         "1THz (1 tick) for exact latency measurements")
args = parser.parse_args()

system = System()
system.clk_domain = SrcClockDomain(clock=args.clock,
                                   voltage_domain=VoltageDomain())
system.mem_mode = "timing"
system.cache_line_size = 64
system.mem_ranges = [AddrRange(0, size="2GiB")]

if args.memory == "baseline":
    system.memory = DRAMCacheMemory(
        mem_ctrl_static_latency=args.mem_ctrl_static_latency)
elif args.memory == "alloy":
    system.memory = AlloyMemory(
        eager_writes=args.ndc_eager_writes,
        mem_ctrl_static_latency=args.mem_ctrl_static_latency)
    flips = {}
    for f in args.alloy_flip:
        ch, pc, rest = f.split(maxsplit=2)
        flips.setdefault((int(ch), int(pc)), []).append(rest)
    for (ch, pc), fl in flips.items():
        ctrl = system.memory.loc_mem_ctrls[ch]
        (ctrl.dram_2 if pc else ctrl.dram).alloy_flips = fl
else:
    system.memory = NDCMemory(
        ways=16 if args.memory == "ndc16" else 8,
        vb_entries=args.vb_entries, seed=args.seed,
        eager_writes=args.ndc_eager_writes,
        mem_ctrl_static_latency=args.mem_ctrl_static_latency)
    for ctrl in system.memory.loc_mem_ctrls:
        for intf in (ctrl.dram, ctrl.dram_2):
            intf.ndc_dirty_evict_extra_delay = args.dirty_evict_extra_delay
system.memory.set_memory_range(system.mem_ranges)

# no latency of its own, so request/response ticks are those of the memory
system.membus = IOXBar(frontend_latency=0, forward_latency=0,
                       response_latency=0, width=64)
for _, port in system.memory.get_mem_ports():
    system.membus.mem_side_ports = port
system.system_port = system.membus.cpu_side_ports

system.tester = NDCScriptTester(script=os.path.abspath(args.script),
                                max_outstanding=args.max_outstanding)
system.tester.port = system.membus.cpu_side_ports

root = Root(full_system=False, system=system)
m5.instantiate()
ev = m5.simulate()
print(f"SCRIPT_EXIT {m5.curTick()} {ev.getCause()}")
