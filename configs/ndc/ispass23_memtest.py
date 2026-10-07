# T1.5: gem5 MemTest through the ISPASS'23 DRAM cache.
#
#   N x MemTest -> IOXBar (non-coherent) -> the memory system of
#   ispass23_memory.py
#
# Each MemTest issues random 1-byte reads and writes (plus functional and
# uncacheable ones) and checks every read against its own copy of what it
# wrote; any mismatch is a panic. Tester i only uses byte i of each 64 B
# line, so the testers never disturb each other's data.
#
# The two test regions start exactly one DRAM-cache size (128 MiB) apart,
# so a line in region 1 and the line at the same offset in region 2 map to
# the same DRAM cache set with different tags. Random accesses to both
# regions therefore produce hits, clean misses and dirty misses (checked in
# stats.txt by the test script).

import argparse
import os
import sys

import m5
from m5.objects import *

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from ispass23_memory import CACHE_SIZE, add_ispass23_memory

parser = argparse.ArgumentParser()
parser.add_argument("--testers", type=int, default=8)
parser.add_argument("--max-loads", type=int, default=200000,
                    help="simulation ends when one tester has done this "
                         "many loads")
parser.add_argument("--region-kib", type=int, default=256,
                    help="size of each test region")
args = parser.parse_args()

BASE_1 = 0x100000                       # MemTest default
BASE_2 = BASE_1 + CACHE_SIZE            # same sets as region 1, other tag
UNCACHEABLE_BASE = BASE_1 + 2 * CACHE_SIZE

system = System()
system.clk_domain = SrcClockDomain(clock="4GHz",
                                   voltage_domain=VoltageDomain())
system.mem_mode = "timing"
system.cache_line_size = 64

add_ispass23_memory(system)

system.membus = IOXBar()
system.membus.mem_side_ports = system.mem_ctrl.port

system.testers = [
    MemTest(max_loads=args.max_loads,
            size=args.region_kib * 1024,
            base_addr_1=BASE_1,
            base_addr_2=BASE_2,
            uncacheable_base_addr=UNCACHEABLE_BASE,
            # defaults: 65% reads, 50% functional, 10% uncacheable
            progress_interval=50000)
    for _ in range(args.testers)
]
for t in system.testers:
    t.port = system.membus.cpu_side_ports

root = Root(full_system=False, system=system)
m5.instantiate()
ev = m5.simulate()
print(f"MEMTEST_EXIT {m5.curTick()} {ev.getCause()}")
