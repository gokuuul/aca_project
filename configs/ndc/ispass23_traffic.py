# Phase 1 traffic-generator test of the ISPASS'23 DRAM cache model:
#   PyTrafficGen -> the memory system of ispass23_memory.py (one HBM2
#   channel as DRAM cache, one DDR4-2400 channel as main memory).
#
# The script runs two phases:
#   1. warm-up: one linear pass that puts the cache in a known state
#   2. measurement: stats are reset, then the measured traffic runs
#
# Patterns (C = DRAM cache size, M = main memory size):
#   hit        warm: read [0,C)   measure: [0,C)    (every access hits)
#   miss_clean warm: read [0,C)   measure: [C,M)    (victims start clean)
#   miss_dirty warm: write [0,C)  measure: [C,M)    (victims start dirty)
# Each measured address in [C,M) is new, so every measured access misses.
# The victim's clean/dirty state is exact during the first C bytes of the
# measured window; after that the victims are lines the measured traffic
# itself installed. The stats show the real split.
#
# --count N measures exactly N requests (for the per-request access counts
# of T1.4) instead of a fixed time window, and the warm-up then covers only
# the N lines that will be accessed.

import argparse
import os
import sys

import m5
from m5.objects import *

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from ispass23_memory import CACHE_SIZE, MEM_SIZE, add_ispass23_memory

parser = argparse.ArgumentParser()
parser.add_argument("--pattern", choices=["hit", "miss_clean", "miss_dirty"],
                    required=True)
parser.add_argument("--rd-pct", type=int, required=True,
                    help="percentage of reads in the measured traffic")
parser.add_argument("--duration-ms", type=float, default=10.0,
                    help="length of the measured window (ISPASS'23: 10 ms)")
parser.add_argument("--count", type=int, default=0,
                    help="if > 0, measure exactly this many requests")
parser.add_argument("--period-ns", type=float, default=1.0,
                    help="request injection period (1 ns = 64 GB/s offered, "
                         "above the 32 GB/s HBM2 peak)")
parser.add_argument("--req-size", type=int, default=64,
                    help="request size in bytes (64 = one cache line)")
parser.add_argument("--v22-turnaround", action="store_true",
                    help="experiment only: approximate the read/write "
                         "switching of the ISPASS'23 (v22) tree, whose "
                         "per-interface reads/writesThisTime counters were "
                         "never incremented (ndc_docs/CORE_FILE_DIFF.md "
                         "row 1)")
args = parser.parse_args()

BLOCK = args.req_size

system = System()
# 4 GHz as in the authors' sample script
system.clk_domain = SrcClockDomain(clock="4GHz",
                                   voltage_domain=VoltageDomain())
system.mem_mode = "timing"

system.generator = PyTrafficGen()
# each phase idles after its data limit until the phase ends; the default
# 1 ms no-progress watchdog would abort that idle tail
system.generator.progress_check = "1s"

add_ispass23_memory(system)
if args.v22_turnaround:
    # A counter stuck at 0 never reaches min_*_per_switch. A huge value has
    # the same effect on the switching tests (mem_ctrl.cc:1040,1128). It
    # also disables the write-drain hysteresis (mem_ctrl.cc:1124), so the
    # write side is approximate: writes drain to 0 instead of below 16.
    for ctrl in (system.loc_mem_ctrl, system.far_mem_ctrl):
        ctrl.min_reads_per_switch = 1000000000
        ctrl.min_writes_per_switch = 1000000000
system.generator.port = system.mem_ctrl.port

period = int(args.period_ns * 1000)     # ticks (1 tick = 1 ps)

if args.count > 0:
    warm_bytes = args.count * BLOCK
    measure_bytes = args.count * BLOCK
    measure_ticks = 50 * 1000 * 1000 * 1000     # long enough to drain
else:
    warm_bytes = CACHE_SIZE
    measure_bytes = 0                           # no limit: time window
    measure_ticks = int(args.duration_ms * 1e9)

warm_rd_pct = 0 if args.pattern == "miss_dirty" else 100
if args.pattern == "hit":
    measure_start, measure_end = 0, warm_bytes
else:
    measure_start = CACHE_SIZE
    measure_end = (CACHE_SIZE + measure_bytes) if args.count > 0 else MEM_SIZE


def traffic(tgen):
    # warm-up: one pass over [0, warm_bytes), then idle until the duration
    # ends so every request has completed before stats are reset
    # (50 ms: a 128 MiB pass takes about 10 ms at the miss bandwidth)
    yield tgen.createLinear(50 * 1000 * 1000 * 1000, 0, warm_bytes, BLOCK,
                            period, period, warm_rd_pct, warm_bytes)
    yield tgen.createExit(0)
    yield tgen.createLinear(measure_ticks, measure_start, measure_end, BLOCK,
                            period, period, args.rd_pct, measure_bytes)
    yield tgen.createExit(0)


root = Root(full_system=False, system=system)
m5.instantiate()
system.generator.start(traffic(system.generator))

ev = m5.simulate()
print(f"warm-up done at {m5.curTick()} ticks: {ev.getCause()}")
m5.stats.reset()
start = m5.curTick()
ev = m5.simulate()
print(f"measurement done after {m5.curTick() - start} ticks: {ev.getCause()}")
print(f"MEASURED_TICKS {m5.curTick() - start}")
# gem5 dumps the stats (covering the measured window only) at exit
