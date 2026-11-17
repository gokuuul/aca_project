# Run the RowPress attacker and benign SPEC CPU2017 co-runners together in
# SE mode on the Table III system (contention study), for either the NDC or the
# Alloy DRAM cache. This is the multi-core, out-of-order analogue of
# configs/ndc/ndc_se.py; it mirrors mk_ref's ndc_contend_se.py but adapts to
# this tree's make_memory() (which gates the per-row dump on track_row_opens).
#
#   gem5.opt configs/ndc/ndc_contend_se.py --memory ndc16|alloy --cpu o3 \
#       --max-row-accesses 100000 --track-row-opens \
#       --attacker-cores K --spec contention/config<N>/procs.json \
#       ndc_tests/rp_attack 512 mt <passes> 4 <single> 0 0 1 [aggpc] [fpc]
#
# Core layout: the attacker runs on core 0 and (in multi-core mode) its worker
# threads clone onto the idle cores 1..K-1, exactly as in the stand-alone attack
# (configs/ndc/ndc_se.py). K = --attacker-cores is 1 for the single-core attack
# and 5 for the 4-worker multi-core attack. Each SPEC co-runner in procs.json
# then takes one core above that block, so the attacker and SPEC share the one
# DRAM cache but SPEC never lands on an attacker thread's core.
#
# procs.json is the list produced by ndc_tests/spec_cmds.py; one entry per
# co-runner: {"name":.., "binary":.., "args":[..], "cwd": run dir,
# "stdin": file|null}.  SPEC CPU2017 must be BUILT for this to run; see
# contention/README.md.
#
# The attacker runs a fixed number of passes and must be built with the mt mode
# arg exit_when_done=1 (arg 8): in SE mode the first process to exit ends the
# sim, so the attacker calls m5_exit the instant its hammer finishes -- while
# SPEC is still running -- and the end-of-run per-row dump captures that
# contention snapshot. (Without exit_when_done the sim would wait for the
# billions-of-instruction SPEC ref run to finish.)

import argparse
import json
import os
import sys

import m5
from m5.objects import Process

from gem5.components.boards.simple_board import SimpleBoard
from gem5.components.processors.cpu_types import CPUTypes
from gem5.components.processors.simple_processor import SimpleProcessor
from gem5.isas import ISA
from gem5.resources.resource import BinaryResource
from gem5.simulate.simulator import Simulator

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
parser.add_argument("--cpu", choices=["o3", "timing"], default="o3")
parser.add_argument("--ndc-eager-writes", action="store_true",
                    help="NDC: write every queued WR when idle (A3.12)")
parser.add_argument("--vb-entries", type=int, default=16,
                    help="NDC victim buffer entries per bank group")
parser.add_argument("--max-row-accesses", type=int, default=100000,
                    help="close a DRAM-cache row after N accesses (RowPress "
                         "knob; the large default lets refresh close the row)")
parser.add_argument("--track-row-opens", dest="track_row_opens",
                    action="store_true", default=True,
                    help="dump per-row open times + victim activations "
                         "(ON by default here; the contention study needs it)")
parser.add_argument("--no-track-row-opens", dest="track_row_opens",
                    action="store_false")
parser.add_argument("--dram-cache-size", default="1GiB")
parser.add_argument("--attacker-cores", type=int, default=1,
                    help="cores reserved for the attacker (1 for single-core, "
                         "5 for the 4-worker multi-core attack)")
parser.add_argument("--spec", required=True,
                    help="procs.json listing the SPEC co-runners")
parser.add_argument("binary", help="the attacker binary")
parser.add_argument("args", nargs=argparse.REMAINDER,
                    help="the attacker's arguments")
args = parser.parse_args()

spec_procs = json.load(open(args.spec))
n_cores = args.attacker_cores + len(spec_procs)

cpu_type = CPUTypes.O3 if args.cpu == "o3" else CPUTypes.TIMING
processor = SimpleProcessor(cpu_type=cpu_type, num_cores=n_cores, isa=ISA.X86)
configure_o3(processor)

board = SimpleBoard(clk_freq=CPU_CLOCK, processor=processor,
                    memory=make_memory(
                        args.memory, args.vb_entries, args.ndc_eager_writes,
                        cache_size=args.dram_cache_size,
                        max_row_accesses=args.max_row_accesses,
                        track_row_opens=args.track_row_opens),
                    cache_hierarchy=NDCCacheHierarchy())

# Core 0 runs the attacker; its pthreads clone onto the idle cores
# 1..attacker_cores-1 (same mechanism as configs/ndc/ndc_se.py).
board.set_se_binary_workload(
    BinaryResource(local_path=os.path.abspath(args.binary)),
    arguments=args.args)

# Each SPEC co-runner takes one core above the attacker's block, so it shares
# the DRAM cache with the attack but never collides with an attacker thread.
cores = processor.get_cores()
for i, p in enumerate(spec_procs):
    proc = Process(pid=200 + i, cmd=[p["binary"]] + p["args"],
                   executable=p["binary"], cwd=p["cwd"],
                   output=f"{p['name']}.{i}.out",
                   errout=f"{p['name']}.{i}.err")
    if p.get("stdin"):
        proc.input = p["stdin"]
    cores[args.attacker_cores + i].set_workload(proc)

simulator = Simulator(board=board)
simulator.run()
print(f"NDC_CONTEND_DONE tick {m5.curTick()}: "
      f"{simulator.get_last_exit_event_cause()}", flush=True)
