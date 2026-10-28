# SE run with a region of interest on the Table III system: the program
# starts on atomic cores (fast warm-up through the memory under test), at
# gem5 hypercall 4 the cores switch to O3 and the stats are reset, at
# hypercall 5 the stats are dumped and the simulation ends.
#
#   gem5.opt configs/ndc/ndc_se_roi.py --memory ndc16 [--vb-entries N] \
#       --cores 8 [--copies] <binary> [args]
#
# --copies: one process per core (a copy of the binary each), instead of
# one process. The cores switch to O3 when every copy has reached
# hypercall 4; the stats are dumped and the run ends when the first copy
# reaches hypercall 5 (all cores busy in between).
#
# T3.11 checkpoint test: --back-to-atomic-after T switches O3 -> atomic T
# ticks after the ROI begin (optionally saving --checkpoint DIR there) and
# runs every copy to its end (each prints a checksum of the data it read);
# --restore DIR starts on the atomic cores from that checkpoint.
#
# Used by T3.9 (victim buffer size) and T3.11 with ndc_tests/src/ndc_rmw.c.

import argparse
import os
import sys
from pathlib import Path

import m5

from gem5.components.boards.simple_board import SimpleBoard
from gem5.components.processors.cpu_types import CPUTypes
from gem5.components.processors.simple_switchable_processor import (
    SimpleSwitchableProcessor,
)
from gem5.isas import ISA
from gem5.resources.resource import BinaryResource
from gem5.simulate.exit_handler import (
    ScheduledExitEventHandler,
    WorkBeginExitHandler,
    WorkEndExitHandler,
)
from gem5.simulate.simulator import Simulator
from gem5.utils.override import overrides

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from ndc_system import (
    CPU_CLOCK,
    MEMORY_KINDS,
    NDCCacheHierarchy,
    configure_o3,
    make_memory,
)

parser = argparse.ArgumentParser()
parser.add_argument("--memory", choices=MEMORY_KINDS, default="ndc16")
parser.add_argument("--ndc-eager-writes", action="store_true",
                    help="NDC: write every queued WR when idle (A3.12)")
parser.add_argument("--vb-entries", type=int, default=16)
parser.add_argument("--cores", type=int, default=8)
parser.add_argument("--max-row-accesses", type=int, default=0,
                    help="RowPress: close a DRAM-cache row after N column "
                         "accesses (0 = preset default); raise it so "
                         "refresh is the only limit")
parser.add_argument("--track-row-opens", action="store_true",
                    help="RowPress: dump per-row open times and the "
                         "aggressor's neighbour activations")
parser.add_argument("--dram-cache-size", default="1GiB",
                    help="1GiB = Table III (the paper configuration); a "
                         "smaller cache makes a workload miss without a "
                         "huge footprint")
parser.add_argument("--copies", action="store_true",
                    help="one process (copy of the binary) per core")
parser.add_argument("--back-to-atomic-after", type=int, default=0,
                    help="ticks after the ROI begin: switch to atomic and "
                         "run every copy to its end")
parser.add_argument("--checkpoint", default="",
                    help="save a checkpoint at that switch")
parser.add_argument("--restore", default="",
                    help="restore this checkpoint (atomic cores) and run "
                         "to the end")
parser.add_argument("binary")
parser.add_argument("args", nargs=argparse.REMAINDER)
args = parser.parse_args()

processor = SimpleSwitchableProcessor(starting_core_type=CPUTypes.ATOMIC,
                                      switch_core_type=CPUTypes.O3,
                                      num_cores=args.cores, isa=ISA.X86)
configure_o3(processor._switchable_cores["switch"])

board = SimpleBoard(clk_freq=CPU_CLOCK, processor=processor,
                    memory=make_memory(args.memory, args.vb_entries,
                                       args.ndc_eager_writes,
                                       cache_size=args.dram_cache_size,
                                       max_row_accesses=args.max_row_accesses,
                                       track_row_opens=args.track_row_opens),
                    cache_hierarchy=NDCCacheHierarchy())
binary = os.path.abspath(args.binary)
board.set_se_binary_workload(BinaryResource(local_path=binary),
                             arguments=args.args,
                             checkpoint=Path(args.restore)
                             if args.restore else None)
if args.copies:
    # process i on core i of both core sets (the stdlib's multi-process
    # call indexes all 16 cores of a switchable processor with 8 processes)
    from m5.objects import Process
    for i in range(args.cores):
        proc = Process(pid=100 + i, cmd=[binary] + args.args,
                       executable=binary, cwd=os.getcwd())
        for key in ("start", "switch"):
            processor._switchable_cores[key][i].set_workload(proc)
roi = {"begins": 0, "needed": args.cores if args.copies else 1}


class RoiBegin(WorkBeginExitHandler):
    @overrides(WorkBeginExitHandler)
    def _process(self, simulator) -> None:
        roi["begins"] += 1
        if roi["begins"] != roi["needed"]:
            return
        print(f"ROI begin at tick {m5.curTick()}: switching to O3",
              flush=True)
        processor.switch()
        m5.stats.reset()
        if args.back_to_atomic_after:
            simulator.set_hypercall_relative_max_ticks(
                args.back_to_atomic_after, "back to atomic")


class BackToAtomic(ScheduledExitEventHandler):
    @overrides(ScheduledExitEventHandler)
    def _process(self, simulator) -> None:
        m5.stats.dump()
        processor.switch()
        print(f"switched to atomic at tick {m5.curTick()}", flush=True)
        if args.checkpoint:
            # drain, memWriteback() (the NDC writes its dirty lines to
            # main memory), then the checkpoint
            simulator.save_checkpoint(args.checkpoint)
            print(f"checkpoint saved in {args.checkpoint} at tick "
                  f"{m5.curTick()}", flush=True)

    @overrides(ScheduledExitEventHandler)
    def _exit_simulation(self) -> bool:
        return False


# run every copy to its end in the T3.11 flows; else end at the first
# ROI end (all cores busy in the measured window)
to_end = bool(args.back_to_atomic_after or args.restore)


class RoiEnd(WorkEndExitHandler):
    @overrides(WorkEndExitHandler)
    def _process(self, simulator) -> None:
        print(f"ROI end at tick {m5.curTick()}", flush=True)
        if not to_end:
            m5.stats.dump()

    @overrides(WorkEndExitHandler)
    def _exit_simulation(self) -> bool:
        return not to_end


simulator = Simulator(board=board)
simulator.run()
print(f"NDC_SE_ROI_DONE tick {m5.curTick()}", flush=True)
