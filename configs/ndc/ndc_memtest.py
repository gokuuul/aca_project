# gem5 MemTest (random reads/writes with data checking) through the Table
# III DRAM cache memories: NDC16 / NDC8 (Phase 3) or the direct-mapped
# baseline (Phase 2), with 4 HBM3 channels and 2 GiB of DDR4 behind them.
#
# Region 2 is region 1 + 1 GiB: same NDC sets, the high tag bit PA[30]
# flipped, so every set used sees up to 32 lines for 16 ways (clean and
# dirty evictions, RES, far write-backs).

import argparse
import os
import sys

import m5
from m5.objects import *

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from ndc_memory import AlloyMemory, DRAMCacheMemory, NDCMemory

parser = argparse.ArgumentParser()
parser.add_argument("--memory", choices=["ndc16", "ndc8", "baseline", "alloy"],
                    default="ndc16")
parser.add_argument("--ndc-eager-writes", action="store_true",
                    help="NDC: write every queued WR when idle (A3.12)")
parser.add_argument("--vb-entries", type=int, default=16,
                    help="NDC victim buffer entries per bank group")
parser.add_argument("--testers", type=int, default=8)
parser.add_argument("--max-loads", type=int, default=200000,
                    help="simulation ends when one tester has done this "
                         "many loads")
parser.add_argument("--region-kib", type=int, default=256)
parser.add_argument("--l1-kib", type=int, default=0,
                    help="if > 0, a private classic L1 per tester behind a "
                         "coherent crossbar (classic-cache packets)")
parser.add_argument("--functional-pct", type=int, default=50)
parser.add_argument("--seed", type=int, default=1,
                    help="seed of the NDC victim choice")
args = parser.parse_args()

MEM_SIZE = 2 * 1024 ** 3
BASE_1 = 0x100000                       # MemTest default
BASE_2 = BASE_1 + 1024 ** 3             # PA[30] flipped: same sets
if args.memory == "alloy":
    # Alloy indexes sets by line % S: one whole cache (S lines per channel,
    # 0xE000000 local bytes = 0x38000000 physical) further: same sets
    BASE_2 = BASE_1 + 0x38000000
UNCACHEABLE_BASE = BASE_1 + 512 * 1024 ** 2

system = System()
system.clk_domain = SrcClockDomain(clock="4GHz",
                                   voltage_domain=VoltageDomain())
system.mem_mode = "timing"
system.cache_line_size = 64
system.mem_ranges = [AddrRange(0, size=MEM_SIZE)]

if args.memory == "baseline":
    system.memory = DRAMCacheMemory()
elif args.memory == "alloy":
    system.memory = AlloyMemory(eager_writes=args.ndc_eager_writes)
else:
    system.memory = NDCMemory(ways=16 if args.memory == "ndc16" else 8,
                              vb_entries=args.vb_entries, seed=args.seed,
                              eager_writes=args.ndc_eager_writes)
system.memory.set_memory_range(system.mem_ranges)

if args.l1_kib > 0:
    system.membus = SystemXBar()
else:
    system.membus = IOXBar()
for _, port in system.memory.get_mem_ports():
    system.membus.mem_side_ports = port
system.system_port = system.membus.cpu_side_ports

system.testers = [
    MemTest(max_loads=args.max_loads,
            size=args.region_kib * 1024,
            base_addr_1=BASE_1,
            base_addr_2=BASE_2,
            uncacheable_base_addr=UNCACHEABLE_BASE,
            percent_functional=args.functional_pct,
            progress_interval=50000)
    for _ in range(args.testers)
]
if args.l1_kib > 0:
    system.l1caches = [
        Cache(size=f"{args.l1_kib}KiB", assoc=2, tag_latency=1,
              data_latency=1, response_latency=1, mshrs=8,
              tgts_per_mshr=8)
        for _ in system.testers
    ]
    for t, c in zip(system.testers, system.l1caches):
        t.port = c.cpu_side
        c.mem_side = system.membus.cpu_side_ports
else:
    for t in system.testers:
        t.port = system.membus.cpu_side_ports

root = Root(full_system=False, system=system)
m5.instantiate()
ev = m5.simulate()
print(f"MEMTEST_EXIT {m5.curTick()} {ev.getCause()}")
