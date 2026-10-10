# SPEC CPU2017 rate benchmarks in SE mode on the Table III system, one
# process per core, each in its own run directory (Phase 4).
#
#   gem5.opt configs/ndc/ndc_spec_se.py --procs procs.json \
#       [--memory none] --checkpoints 50000000,1200000000
#
# procs.json: a list, one entry per core:
#   {"name": ..., "binary": ..., "args": [...], "cwd": run directory,
#    "stdin": file or null}
#
# Phase 4 mode (configs/ndc/ndc_phases.py): --ff-insts N --ff-checkpoint
# DIR (atomic fast-forward, checkpoint), or --restore DIR --warmup-insts W
# --measure-insts M (switch to O3, warm-up, drained measured window).
#
# Smoke test mode (default): atomic cores; at each instruction count in
# --checkpoints (per core, the first core to reach it) the simulated memory
# touched so far is recorded, and the run ends at the last one or when
# every process has exited. Touched memory = the resident size of gem5's
# host mapping of simulated memory (/proc/self/smaps): a page becomes
# resident when the simulation first writes or reads it with data.
# Results: <outdir>/footprint.json.

import argparse
import json
import os
import sys
from pathlib import Path

import m5
from m5.objects import Process

from gem5.components.boards.simple_board import SimpleBoard
from gem5.components.processors.cpu_types import CPUTypes
from gem5.components.processors.simple_processor import SimpleProcessor
from gem5.components.processors.simple_switchable_processor import (
    SimpleSwitchableProcessor,
)
from gem5.isas import ISA
from gem5.resources.resource import BinaryResource
from gem5.simulate.exit_event import ExitEvent
from gem5.simulate.simulator import Simulator

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from ndc_phases import Phases
from ndc_system import (
    CPU_CLOCK,
    MEMORY_KINDS,
    NDCCacheHierarchy,
    configure_o3,
    make_memory,
)

parser = argparse.ArgumentParser()
parser.add_argument("--procs", required=True)
parser.add_argument("--memory", choices=MEMORY_KINDS, default="none")
parser.add_argument("--checkpoints", default="50000000,1200000000",
                    help="instruction counts (per core) at which the "
                         "touched memory is recorded; the last one ends "
                         "the run")
parser.add_argument("--ff-insts", type=int, default=0)
parser.add_argument("--ff-checkpoint", default="")
parser.add_argument("--restore", default="")
parser.add_argument("--warmup-insts", type=int, default=0)
parser.add_argument("--measure-insts", type=int, default=0)
parser.add_argument("--dram-cache-size", default="1GiB",
                    help="DRAM cache size: 1GiB = Table III (the paper "
                         "configuration); 256MiB = item 4 diagnostic")
parser.add_argument("--atomic-latency", default="",
                    help="fixed atomic-access latency of the DRAM-cache "
                         "managers (ndc_system.ATOMIC_LATENCY_NONE)")
args = parser.parse_args()
phase_mode = bool(args.ff_insts or args.restore)

procs = json.load(open(args.procs))
points = [int(x) for x in args.checkpoints.split(",")]
MEM_BYTES = 2 * 1024 ** 3

if phase_mode:
    processor = SimpleSwitchableProcessor(
        starting_core_type=CPUTypes.ATOMIC, switch_core_type=CPUTypes.O3,
        num_cores=len(procs), isa=ISA.X86)
    configure_o3(processor._switchable_cores["switch"])
    core_sets = [processor._switchable_cores["start"],
                 processor._switchable_cores["switch"]]
else:
    processor = SimpleProcessor(cpu_type=CPUTypes.ATOMIC,
                                num_cores=len(procs), isa=ISA.X86)
    core_sets = [processor.get_cores()]
board = SimpleBoard(clk_freq=CPU_CLOCK, processor=processor,
                    memory=make_memory(args.memory,
                                       atomic_latency=args.atomic_latency,
                                       cache_size=args.dram_cache_size),
                    cache_hierarchy=NDCCacheHierarchy())
# the stdlib sets up the SE workload for the first binary; each core then
# gets its own process (own pid, run directory, stdin)
board.set_se_binary_workload(
    BinaryResource(local_path=procs[0]["binary"]),
    arguments=procs[0]["args"],
    checkpoint=Path(args.restore) if args.restore else None)
for i, p in enumerate(procs):
    proc = Process(pid=100 + i, cmd=[p["binary"]] + p["args"],
                   executable=p["binary"], cwd=p["cwd"],
                   # (relative to gem5's output directory)
                   output=f"{p['name']}.{i}.out",
                   errout=f"{p['name']}.{i}.err")
    if p.get("stdin"):
        proc.input = p["stdin"]
    for cores in core_sets:             # the same process on both core sets
        cores[i].set_workload(proc)


def touched_bytes():
    """Resident size of the host mapping that backs simulated memory (the
    largest mapping of at least the simulated memory size)."""
    best = (0, None)
    size = 0
    for line in open("/proc/self/smaps"):
        f = line.split()
        if f[0] == "Size:":
            size = int(f[1]) * 1024
        elif f[0] == "Rss:" and size >= MEM_BYTES and size > best[0]:
            best = (size, int(f[1]) * 1024)
    if best[1] is None:
        sys.exit("no host mapping of the simulated memory found")
    return best[1]


records = []
state = {"next": 0, "base": None}


def schedule_next():
    cores = [c.core for c in processor.get_cores()]
    target = points[state["next"]]
    for c in cores:
        c.scheduleInstStop(0, target - c.totalInsts(),
                           "a thread reached the max instruction count")


def record(label):
    cores = [c.core for c in processor.get_cores()]
    rec = {"at": label, "tick": m5.curTick(),
           "per_core_insts": [c.totalInsts() for c in cores],
           "touched_bytes": touched_bytes()}
    records.append(rec)
    with open(os.path.join(m5.options.outdir, "footprint.json"), "w") as f:
        json.dump(records, f, indent=1)
    print(f"FOOTPRINT {label}: {rec['touched_bytes'] / 2 ** 20:.1f} MiB "
          f"touched, instructions {rec['per_core_insts']}", flush=True)


def on_max_insts():
    while True:
        cores = [c.core for c in processor.get_cores()]
        if max(c.totalInsts() for c in cores) < points[state["next"]]:
            yield False             # an exit of a core that was not first
            continue
        record(points[state["next"]])
        state["next"] += 1
        if state["next"] == len(points):
            yield True
        else:
            schedule_next()
            yield False


if phase_mode:
    current = {"cores": "atomic"}

    def to_o3():
        processor.switch()
        current["cores"] = "o3"

    phases = Phases(get_cores=lambda: [c.core for c in
                                       processor.get_cores()],
                    cores_name=lambda: current["cores"],
                    switch_to_o3=to_o3, ff_checkpoint=args.ff_checkpoint,
                    warmup=args.warmup_insts, measure=args.measure_insts)
    simulator = Simulator(board=board,
                          on_exit_event={ExitEvent.MAX_INSTS:
                                         phases.events()})
    phases.simulator = simulator
    simulator._instantiate()
    if args.restore:
        phases.start("restore", 1)          # then switch to O3
    else:
        phases.start("fast-forward", args.ff_insts)
    simulator.run()
    complete = phases.finish()
else:
    complete = True
    simulator = Simulator(board=board,
                          on_exit_event={ExitEvent.MAX_INSTS:
                                         on_max_insts()})
    simulator._instantiate()
    schedule_next()
    simulator.run()
    if state["next"] < len(points):
        record("exit")              # every process ended earlier
print(f"NDC_SPEC_SE_DONE tick {m5.curTick()}: "
      f"{simulator.get_last_exit_event_cause()}", flush=True)
if not complete:
    sys.exit(1)                 # the runner counts the run as failed
