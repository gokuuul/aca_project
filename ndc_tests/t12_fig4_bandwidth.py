#!/usr/bin/env python3
"""T1.2: reproduce ISPASS'23 Fig. 4 (traffic generator, one HBM2 channel as
DRAM cache + one DDR4 channel, 10 ms per test).

Runs configs/ndc/ispass23_traffic.py for {read-only, 67% read, write-only}
x {100% hit, miss with clean victim, miss with dirty victim} and prints,
per case:
  - bandwidth = bytes completed by the generator in the measured window /
    window length
  - the paper's Fig. 4 value next to it
  - the measured mix of hit / miss-clean / miss-dirty (the crafted address
    patterns are exact for some cases and approximate for others, see the
    config header)

Paper values (arXiv 2303.13029, Fig. 4, p.4-5): only read-only 100% hit is
printed as a number (29.94 GB/s). The others were read from the bar chart
and are approximate (+-0.5 GB/s).

PASS criteria: read-only 100% hit within 10% of 29.94 GB/s; every case must
show the intended access type for >= 90% of its requests (100% where the
pattern is exact: all hit cases, read-only miss-clean, write-only
miss-dirty). The other bandwidths are compared, not gated, because the
paper gives no exact numbers for them.

Usage: ndc_tests/t12_fig4_bandwidth.py [--outdir DIR] [--jobs N]
"""

import argparse
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEM5 = os.path.join(REPO, "build/X86/gem5.opt")
CONFIG = os.path.join(REPO, "configs/ndc/ispass23_traffic.py")

# (rd_pct, pattern, paper GB/s, paper value is exact?, pattern exact?)
CASES = [
    (100, "hit",        29.94, True,  True),
    (100, "miss_clean", 13.4,  False, True),
    (100, "miss_dirty", 13.4,  False, False),
    (67,  "hit",        21.6,  False, True),
    (67,  "miss_clean", 14.2,  False, False),
    (67,  "miss_dirty", 14.2,  False, False),
    (0,   "hit",        14.6,  False, True),
    (0,   "miss_clean", 14.6,  False, False),
    (0,   "miss_dirty", 14.6,  False, True),
]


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


def case_dir(outdir, rd, pattern):
    return os.path.join(outdir, f"rd{rd}_{pattern}")


def run_case(case, outdir, extra):
    rd, pattern = case[0], case[1]
    d = case_dir(outdir, rd, pattern)
    cmd = [GEM5, "-d", d, CONFIG, "--pattern", pattern, "--rd-pct", str(rd),
           "--duration-ms", "10"] + extra
    with open(d + ".log", "w") as log:
        subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, check=True)
    ticks = None
    with open(d + ".log") as log:
        for line in log:
            if line.startswith("MEASURED_TICKS"):
                ticks = int(line.split()[1])
    return read_stats(os.path.join(d, "stats.txt")), ticks


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--outdir", default=os.path.join(REPO, "ndc_runs/t12"))
    ap.add_argument("--jobs", type=int, default=9)
    ap.add_argument("--v22-turnaround", action="store_true",
                    help="experiment: pass --v22-turnaround to the config")
    args = ap.parse_args()
    os.makedirs(args.outdir, exist_ok=True)

    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        extra = ["--v22-turnaround"] if args.v22_turnaround else []
        results = list(pool.map(lambda c: run_case(c, args.outdir, extra),
                                CASES))

    all_ok = True
    print(f"{'traffic':9} {'pattern':10} {'BW GB/s':>8} {'paper':>7} "
          f"{'diff':>6}  {'hit':>6} {'missCl':>6} {'missDi':>6}  "
          f"{'locRd/req':>9} {'farRd/req':>9} {'locWr/req':>9} "
          f"{'farWr/req':>9}  result")
    for (rd, pattern, paper, paper_exact, exact), (s, ticks) in zip(
            CASES, results):
        g = "system.generator."
        m = "system.mem_ctrl."
        nbytes = s[g + "bytesRead"] + s[g + "bytesWritten"]
        bw = nbytes / (ticks * 1e-12) / 1e9
        reqs = s[m + "readReqs"] + s[m + "writeReqs"]
        hit = s[m + "numRdHit"] + s[m + "numWrHit"]
        mcl = s[m + "numRdMissClean"] + s[m + "numWrMissClean"]
        mdi = s[m + "numRdMissDirty"] + s[m + "numWrMissDirty"]
        frac = {"hit": hit, "miss_clean": mcl, "miss_dirty": mdi}
        share = frac[pattern] / reqs
        ok = share == 1.0 if exact else share >= 0.9
        if paper_exact:
            ok = ok and abs(bw - paper) / paper <= 0.10
        all_ok &= ok
        traffic = {100: "rd-only", 67: "67% rd", 0: "wr-only"}[rd]
        per = [s["system.loc_mem_ctrl.readReqs"] / reqs,
               s["system.far_mem_ctrl.readReqs"] / reqs,
               s["system.loc_mem_ctrl.writeReqs"] / reqs,
               s["system.far_mem_ctrl.writeReqs"] / reqs]
        print(f"{traffic:9} {pattern:10} {bw:8.2f} "
              f"{paper:6.2f}{'' if paper_exact else '~'} "
              f"{(bw - paper) / paper * 100:+5.0f}%  "
              f"{hit / reqs:6.3f} {mcl / reqs:6.3f} {mdi / reqs:6.3f}  " +
              " ".join(f"{p:9.3f}" for p in per) +
              f"  {'PASS' if ok else 'FAIL'}")
    print("(~ = read from the paper's bar chart; requests counted on arrival "
          "at the manager in the 10 ms window)")
    print("T1.2", "PASS" if all_ok else "FAIL")
    sys.exit(0 if all_ok else 1)


if __name__ == "__main__":
    main()
