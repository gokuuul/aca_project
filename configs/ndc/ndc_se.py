# Run a static X86 binary in SE mode on the Table III system (Phase 2).
#
#   gem5.opt configs/ndc/ndc_se.py --memory dram_cache|ndc16|ndc8|alloy|none
#       [--cores N] [--cpu o3|timing] <binary> [args...]
#
# Used by T2.2 (pointer-chase latency) with one O3 core. The core clock,
# caches and memory are those of ndc_system.py.

import argparse
import os
import sys

from gem5.components.boards.simple_board import SimpleBoard
from gem5.components.processors.cpu_types import CPUTypes
from gem5.components.processors.simple_processor import SimpleProcessor
from gem5.isas import ISA
from gem5.resources.resource import BinaryResource
from gem5.simulate.simulator import Simulator

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from ndc_system import (
    CPU_CLOCK,
    NDCCacheHierarchy,
    configure_o3,
    MEMORY_KINDS,
    make_memory,
)

parser = argparse.ArgumentParser()
parser.add_argument("--memory", choices=MEMORY_KINDS,
                    default="dram_cache")
parser.add_argument("--ndc-eager-writes", action="store_true",
                    help="NDC: write every queued WR when idle (A3.12)")
parser.add_argument("--vb-entries", type=int, default=16,
                    help="NDC victim buffer entries per bank group")
parser.add_argument("--cores", type=int, default=1)
parser.add_argument("--cpu", choices=["o3", "timing"], default="o3")
parser.add_argument("binary")
parser.add_argument("args", nargs=argparse.REMAINDER)
args = parser.parse_args()

cpu_type = CPUTypes.O3 if args.cpu == "o3" else CPUTypes.TIMING
processor = SimpleProcessor(cpu_type=cpu_type, num_cores=args.cores,
                            isa=ISA.X86)
configure_o3(processor)

board = SimpleBoard(clk_freq=CPU_CLOCK, processor=processor,
                    memory=make_memory(args.memory, args.vb_entries,
                     args.ndc_eager_writes),
                    cache_hierarchy=NDCCacheHierarchy())
board.set_se_binary_workload(
    BinaryResource(local_path=os.path.abspath(args.binary)),
    arguments=args.args)

simulator = Simulator(board=board)
simulator.run()
print(f"SIM_TICKS {simulator.get_current_tick()}")
