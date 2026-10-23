# Phase 2 traffic-generator tests of the Table III memory (T2.3, T2.5).
#
# --target selects what the generator drives:
#   hbm_pc    one HBM3-6400 pseudo-channel, directly (HBMCtrl, device
#             addresses with bit 6 = 0: 64 B every 128 B)
#   hbm_ch    one HBM3-6400 channel (both pseudo-channels), directly
#   dc_ch     the DRAM cache system, only lines of channel 0
#             (PA[13:12] = 0: 4 KiB every 16 KiB), through its manager
#   dc_all    the DRAM cache system, all channels: four generators, one
#             per channel (generator i only touches PA[13:12] = i), so no
#             single crossbar port has to carry all the responses (one port
#             of the 3.2 GHz crossbar delivers ~100 GB/s; finding F2.2)
#   ddr4      the reference system without DRAM cache: 60 ns link + DDR4,
#             linear stream (stays in one bank group: tCCD_L-bound)
#   ddr4_banks  same system, gem5's DRAM generator: runs of 16 sequential
#             lines, each run in another of the 16 banks (as
#             configs/dram/sweep.py does to measure peak bandwidth)
#
# Like ispass23_traffic.py, a warm-up pass over the measured lines comes
# first (reads, so DRAM cache lines are filled clean), stats are reset,
# then the measured traffic runs for --duration-us (or exactly --bytes).
#
# The generator, the crossbar and the system clock run at 3.2 GHz (the
# cores' clock, NDC Table III). The crossbar in front of the memory is
# 256 B wide (819 GB/s) with no latency of its own, so it never limits.

import argparse
import os
import sys

import _m5
import m5
from m5.objects import *

sys.path.append(os.path.dirname(os.path.abspath(__file__)))
from ndc_dram import HBM3_6400_1x32
from ndc_memory import AlloyMemory, DRAMCacheMemory, NoCacheMemory

parser = argparse.ArgumentParser()
parser.add_argument("--target", required=True,
                    choices=["hbm_pc", "hbm_ch", "dc_ch", "dc_all", "ddr4",
                             "ddr4_banks"])
parser.add_argument("--dram-cache", choices=["baseline", "alloy"],
                    default="baseline",
                    help="the DRAM cache of the dc_ch / dc_all targets")
parser.add_argument("--rd-pct", type=int, default=100)
parser.add_argument("--region-mib", type=int, default=64,
                    help="size of the address region the pattern spans "
                         "(before the stride filter)")
parser.add_argument("--duration-us", type=float, default=200.0)
parser.add_argument("--bytes", type=int, default=0,
                    help="if > 0, measure exactly this many bytes and "
                         "wait for all of them (instead of a time window)")
parser.add_argument("--no-warmup", action="store_true")
parser.add_argument("--one-generator", action="store_true",
                    help="dc_all with a single generator for all channels "
                         "(its one crossbar port limits the responses: "
                         "the F2.2 backpressure test)")
parser.add_argument("--period-ps", type=int, default=250,
                    help="request injection period (250 ps = 256 GB/s "
                         "offered)")
args = parser.parse_args()

BLOCK = 64
MEM = 2 * 1024 ** 3

system = System()
system.clk_domain = SrcClockDomain(clock="3.2GHz",
                                   voltage_domain=VoltageDomain())
system.mem_mode = "timing"
system.cache_line_size = BLOCK
n_gens = 4 if args.target == "dc_all" and not args.one_generator else 1
system.generators = [PyTrafficGen(progress_check="1s") for _ in range(n_gens)]

if args.target in ("hbm_pc", "hbm_ch"):
    size = 256 * 1024 ** 2
    system.hbm = HBMCtrl(
        dram=HBM3_6400_1x32(range=AddrRange(0, size=size, masks=[1 << 6],
                                            intlvMatch=0)),
        dram_2=HBM3_6400_1x32(range=AddrRange(0, size=size, masks=[1 << 6],
                                              intlvMatch=1)))
    system.mem_ranges = [AddrRange(size)]
    system.generators[0].port = system.hbm.port
else:
    if args.target in ("ddr4", "ddr4_banks"):
        system.memory = NoCacheMemory()
    elif args.dram_cache == "alloy":
        system.memory = AlloyMemory()
    else:
        system.memory = DRAMCacheMemory()
    system.memory.set_memory_range([AddrRange(MEM)])
    system.mem_ranges = [AddrRange(MEM)]
    system.membus = NoncoherentXBar(width=256, frontend_latency=0,
                                    forward_latency=0, response_latency=0)
    for g in system.generators:
        g.port = system.membus.cpu_side_ports
    for _, port in system.memory.get_mem_ports():
        system.membus.mem_side_ports = port

region = args.region_mib * 1024 ** 2
if args.target == "hbm_pc":
    superblock, stride = 64, 128          # device address bit 6 = 0
elif args.target == "dc_ch" or (args.target == "dc_all" and n_gens > 1):
    superblock, stride = 4096, 16384      # PA[13:12] = generator index
else:
    superblock, stride = BLOCK, BLOCK     # every line
lines_touched = region // stride * (superblock // BLOCK)
warm_bytes = lines_touched * BLOCK
period = args.period_ps


def pattern(tgen, gen_index, duration, rd_pct, data_limit):
    if args.target == "ddr4_banks":
        # DDR4_3200_8x8: 8 KiB row per bank, 16 banks, 1 rank
        return tgen.createDram(
            duration, 0, region, BLOCK, period, period, rd_pct, data_limit,
            16, 8192, 16, 16, _m5.enum_AddrMap.enum_AddrMap.RoRaBaCoCh, 1)
    # generator i starts at PA[13:12] = i (offset i x 4 KiB)
    offset = gen_index * superblock if n_gens > 1 else 0
    return tgen.createStrided(
        duration, 0, region, offset, BLOCK, superblock, stride,
        period, period, rd_pct, data_limit)


def traffic(tgen, i):
    # every generator ends each phase with an exit state; the script waits
    # for all of them (see below)
    if not args.no_warmup:
        yield pattern(tgen, i, int(1e12), 100, warm_bytes)  # one pass
        yield tgen.createExit(0)
    if args.bytes > 0:
        yield pattern(tgen, i, int(1e12), args.rd_pct, args.bytes)
    else:
        yield pattern(tgen, i, int(args.duration_us * 1e6), args.rd_pct, 0)
    yield tgen.createExit(0)


root = Root(full_system=False, system=system)
m5.instantiate()
for i, g in enumerate(system.generators):
    g.start(traffic(g, i))


def run_phase():
    # all generators reach their exit state at the same tick (same
    # durations), each one ending the simulation loop once
    for _ in range(n_gens):
        m5.simulate()


if not args.no_warmup:
    run_phase()
    print(f"warm-up done at {m5.curTick()}")
    m5.stats.reset()
start = m5.curTick()
run_phase()
print(f"MEASURED_TICKS {m5.curTick() - start}")
