#!/usr/bin/env python3
"""T2.2: unloaded latency with a pointer chase (SE mode, one O3 core).

Each case runs ndc_runs/bin/pchase (source ndc_tests/src/pchase.c) twice,
with K and 2K chase steps, on configs/ndc/ndc_se.py. The difference cancels
start-up and warm-up:  latency = (ticks(2K) - ticks(K)) / K,  shown in
3.2 GHz core cycles and ns. The stats differences check which level served
the extra K loads (e.g. DRAM cache misses grew by K).

  case      memory      pattern                         served by
  l1_hit    dram_cache  cycle over 16 KiB               L1D (32 KiB)
  l2_hit    dram_cache  cycle over 128 KiB              L2 (LRU L1 misses)
  dc_hit    dram_cache  cycle over 16 MiB               DRAM cache hit
  dc_miss   dram_cache  conflict pairs 1 GiB apart      DRAM cache miss
  mem       none        cycle over 16 MiB               DDR4 (no DRAM cache)

Usage: ndc_tests/t22_latency.py [--outdir DIR]
Builds the pchase binary first if needed (gcc -O2 -static).
"""

import argparse
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEM5 = os.path.join(REPO, "build/X86/gem5.opt")
CONFIG = os.path.join(REPO, "configs/ndc/ndc_se.py")
SRC = os.path.join(REPO, "ndc_tests/src/pchase.c")
BIN = os.path.join(REPO, "ndc_runs/bin/pchase")
CYCLE_PS = 313    # gem5 rounds the 3.2 GHz period to 313 ps (T2.1)

KIB, MIB = 1024, 1024 ** 2
# name, memory, mode, footprint, K
CASES = [
    ("l1_hit", "dram_cache", "cycle", 16 * KIB, 200000),
    ("l2_hit", "dram_cache", "cycle", 128 * KIB, 200000),
    ("dc_hit", "dram_cache", "cycle", 16 * MIB, 100000),
    ("dc_miss", "dram_cache", "conflict", 4 * MIB, 50000),
    ("mem", "none", "cycle", 16 * MIB, 100000),
]

CH = "board.cache_hierarchy."
COUNTERS = {
    "L1D hits": [CH + "l1d-cache-0.overallHits::total"],
    "L1D misses": [CH + "l1d-cache-0.overallMisses::total"],
    "L2 hits": [CH + "l2-cache-0.overallHits::total"],
    "L2 misses": [CH + "l2-cache-0.overallMisses::total"],
    "DC hits": [f"board.memory.managers{i}.numTotHits" for i in range(4)],
    "DC misses": [f"board.memory.managers{i}.numTotMisses"
                  for i in range(4)],
}


def max_lat(stats):
    """Longest DRAM cache read in ns, from the manager sending it to the
    HBM controller until its data returned (manager stat maxLocRdLatency,
    in ticks): shows whether the HBM row-hit cap (max_accesses_per_row)
    starves a read (Q15). NaN when there is no DRAM cache."""
    vals = [v for k, v in stats.items() if k.endswith(".maxLocRdLatency")]
    return max(vals) / 1000 if vals else float("nan")


def read_stats(path):
    stats = {}
    with open(path) as f:
        for line in f:
            if line.startswith("---------- End"):
                break
            parts = line.split()
            if len(parts) >= 2 and not line.startswith("-"):
                try:
                    stats[parts[0]] = float(parts[1])
                except ValueError:
                    pass
    return stats


def run(outdir, name, memory, mode, footprint, steps):
    d = os.path.join(outdir, f"{name}_{steps}")
    cmd = [GEM5, "-d", d, CONFIG, "--memory", memory, BIN, mode,
           str(footprint), str(steps)]
    with open(d + ".log", "w") as log:
        subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, check=True)
    return read_stats(os.path.join(d, "stats.txt"))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--outdir", default=os.path.join(REPO, "ndc_runs/t22"))
    args = ap.parse_args()
    os.makedirs(args.outdir, exist_ok=True)
    os.makedirs(os.path.dirname(BIN), exist_ok=True)
    subprocess.run(["gcc", "-O2", "-static", "-o", BIN, SRC], check=True)

    jobs = []
    for name, memory, mode, fp, k in CASES:
        for steps in (k, 2 * k):
            jobs.append((name, memory, mode, fp, steps))
    with ThreadPoolExecutor(max_workers=len(jobs)) as pool:
        res = list(pool.map(lambda j: run(args.outdir, *j), jobs))
    by = {(j[0], j[4]): r for j, r in zip(jobs, res)}

    print(f"{'case':8} {'cycles':>8} {'ns':>8}   extra-K counters "
          f"(per step)")
    for name, memory, mode, fp, k in CASES:
        a, b = by[(name, k)], by[(name, 2 * k)]
        dt = b["simTicks"] - a["simTicks"]
        cyc = dt / k / CYCLE_PS
        per = []
        for label, keys in COUNTERS.items():
            if not any(key in a for key in keys):
                continue
            diff = sum(b.get(key, 0) - a.get(key, 0) for key in keys)
            per.append(f"{label} {diff / k:.3f}")
        print(f"{name:8} {cyc:8.1f} {dt / k / 1000:8.2f}   "
              + ", ".join(per) + f"; max ctrl latency {max_lat(b):.0f} ns")


if __name__ == "__main__":
    main()
