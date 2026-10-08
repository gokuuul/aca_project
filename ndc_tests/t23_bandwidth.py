#!/usr/bin/env python3
"""T2.3: bandwidth of the Table III memory with traffic generators.

Runs configs/ndc/ndc_traffic.py (100 us measured, reads only) for:

  target      what                                       peak     gate
  hbm_pc      one HBM3-6400 pseudo-channel, direct       25.6     >= 90%
  hbm_ch      one HBM3-6400 channel (2 PCs), direct      51.2     >= 90%
  dc_ch       read hits through one manager (channel 0)  51.2     within 2%
                                                                  of hbm_ch
  dc_all      read hits through all 4 managers           204.8    >= 90%
  ddr4_banks  DDR4-3200 behind the 60 ns link, traffic   25.6     >= 90%
              spread over its 16 banks
  ddr4        same, one linear stream                    25.6     reported

Peaks: 32 bit x 6.4 Gb/s = 25.6 GB/s per pseudo-channel, 51.2 per channel,
204.8 for 4 channels; 64 bit x 3.2 Gb/s = 25.6 GB/s for DDR4 (NDC
Table III). The 90% gate leaves room for refresh (HBM3: tRFC/tREFI =
260 ns / 3.9 us = 6.7%) and row switches.

A linear DDR4 stream stays in one bank of one bank group for a whole 8 KiB
row, so back-to-back reads are tCCD_L = 5 ns apart (12.8 GB/s); bank-group
overlap at row ends lifts it a bit. It is reported, not gated.

Usage: ndc_tests/t23_bandwidth.py [--outdir DIR]
"""

import argparse
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEM5 = os.path.join(REPO, "build/X86/gem5.opt")
CONFIG = os.path.join(REPO, "configs/ndc/ndc_traffic.py")

# target, extra args, peak GB/s
CASES = [
    ("hbm_pc", ["--no-warmup"], 25.6),
    ("hbm_ch", ["--no-warmup"], 51.2),
    ("dc_ch", [], 51.2),
    ("dc_all", [], 204.8),
    ("ddr4_banks", ["--no-warmup"], 25.6),
    ("ddr4", ["--no-warmup"], 25.6),
]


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


def run(case, outdir):
    target, extra, _ = case
    d = os.path.join(outdir, target)
    cmd = [GEM5, "-d", d, CONFIG, "--target", target,
           "--duration-us", "100"] + extra
    with open(d + ".log", "w") as log:
        subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, check=True)
    ticks = None
    for line in open(d + ".log"):
        if line.startswith("MEASURED_TICKS"):
            ticks = int(line.split()[1])
    s = read_stats(os.path.join(d, "stats.txt"))
    nbytes = sum(v for k, v in s.items()
                 if k.startswith("system.generator") and
                 k.endswith(".bytesRead"))
    hits = sum(v for k, v in s.items() if k.endswith(".numRdHit"))
    misses = sum(v for k, v in s.items() if k.endswith(".numTotMisses"))
    return nbytes / (ticks * 1e-12) / 1e9, hits, misses, max_lat(s)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--outdir", default=os.path.join(REPO, "ndc_runs/t23"))
    args = ap.parse_args()
    os.makedirs(args.outdir, exist_ok=True)
    with ThreadPoolExecutor(max_workers=len(CASES)) as pool:
        res = dict(zip([c[0] for c in CASES],
                       pool.map(lambda c: run(c, args.outdir), CASES)))

    all_ok = True
    print(f"{'target':11} {'GB/s':>7} {'peak':>6} {'% peak':>7}  "
          f"{'DC hits':>8} {'misses':>7} {'max lat ns':>10}  result")
    for target, _, peak in CASES:
        bw, hits, misses, mlat = res[target]
        if target in ("hbm_pc", "hbm_ch", "ddr4_banks"):
            ok = 0.9 * peak <= bw <= peak
        elif target == "dc_all":
            ok = 0.9 * peak <= bw <= peak and misses == 0
        elif target == "dc_ch":
            ok = abs(bw - res["hbm_ch"][0]) <= 0.02 * res["hbm_ch"][0] \
                and misses == 0
        else:
            ok = None                       # reported only
        if ok is not None:
            all_ok &= ok
        print(f"{target:11} {bw:7.2f} {peak:6.1f} {bw / peak * 100:6.1f}%  "
              f"{int(hits):8} {int(misses):7} {mlat:10.0f}  "
              f"{'-' if ok is None else ('PASS' if ok else 'FAIL')}")
    print("T2.3", "PASS" if all_ok else "FAIL")
    sys.exit(0 if all_ok else 1)


if __name__ == "__main__":
    main()
