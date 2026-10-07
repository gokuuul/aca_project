#!/usr/bin/env python3
"""T1.4: memory accesses per request type must equal ISPASS'23 Table II.

For each of the six request types this runs configs/ndc/ispass23_traffic.py
with --count N (exactly N measured requests of that type, cache state set
by a warm-up pass), then reads stats.txt of the measured window and checks,
EXACTLY:
  - the manager classified all N requests as that type
  - local (HBM) reads / writes and far (DDR4) reads / writes = N x Table II

arXiv Table II (local rd, far rd, local wr, far wr) for the baseline:
  read hit            1 0 0 0   (total 1)
  read miss, clean    1 1 1 0   (total 3)
  read miss, dirty    1 1 1 1   (total 4)
  write hit           1 0 1 0   (total 2)
  write miss, clean   1 0 1 0   (total 2)
  write miss, dirty   1 0 1 1   (total 3)

Usage: ndc_tests/t14_access_counts.py [--count N] [--outdir DIR]
Prints one line per case and PASS/FAIL; exit status 0 only if all pass.
"""

import argparse
import os
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEM5 = os.path.join(REPO, "build/X86/gem5.opt")
CONFIG = os.path.join(REPO, "configs/ndc/ispass23_traffic.py")

# name, --pattern, --rd-pct, classification stat, (locRd, farRd, locWr, farWr)
CASES = [
    ("read hit",          "hit",        100, "numRdHit",       (1, 0, 0, 0)),
    ("read miss clean",   "miss_clean", 100, "numRdMissClean", (1, 1, 1, 0)),
    ("read miss dirty",   "miss_dirty", 100, "numRdMissDirty", (1, 1, 1, 1)),
    ("write hit",         "hit",          0, "numWrHit",       (1, 0, 1, 0)),
    ("write miss clean",  "miss_clean",   0, "numWrMissClean", (1, 0, 1, 0)),
    ("write miss dirty",  "miss_dirty",   0, "numWrMissDirty", (1, 0, 1, 1)),
]


def read_stats(path):
    """First stats block of stats.txt as {name: float}."""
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


def run_case(case, count, outdir):
    name, pattern, rd_pct, _, _ = case
    d = os.path.join(outdir, name.replace(" ", "_"))
    cmd = [GEM5, "-d", d, CONFIG, "--pattern", pattern,
           "--rd-pct", str(rd_pct), "--count", str(count)]
    with open(os.path.join(outdir, name.replace(" ", "_") + ".log"),
              "w") as log:
        subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT,
                       check=True)
    return read_stats(os.path.join(d, "stats.txt"))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--count", type=int, default=10000)
    ap.add_argument("--outdir", default=os.path.join(REPO, "ndc_runs/t14"))
    args = ap.parse_args()
    os.makedirs(args.outdir, exist_ok=True)

    with ThreadPoolExecutor(max_workers=len(CASES)) as pool:
        results = list(pool.map(
            lambda c: run_case(c, args.count, args.outdir), CASES))

    n = args.count
    all_ok = True
    print(f"N = {n} requests per case; columns are per request (count / N)")
    print(f"{'case':18} {'class':>7} {'locRd':>6} {'farRd':>6} "
          f"{'locWr':>6} {'farWr':>6} {'total':>6}  expected      result")
    for (name, _, _, cls_stat, exp), s in zip(CASES, results):
        got = (s["system.loc_mem_ctrl.readReqs"],
               s["system.far_mem_ctrl.readReqs"],
               s["system.loc_mem_ctrl.writeReqs"],
               s["system.far_mem_ctrl.writeReqs"])
        classified = s["system.mem_ctrl." + cls_stat]
        ok = (classified == n and
              all(g == e * n for g, e in zip(got, exp)) and
              s["system.mem_ctrl.numWrBacks"] == exp[3] * n)
        all_ok &= ok
        per = [g / n for g in got]
        print(f"{name:18} {classified / n:7.4f} " +
              " ".join(f"{p:6.4f}" for p in per) +
              f" {sum(per):6.4f}  {exp} total {sum(exp)}  "
              f"{'PASS' if ok else 'FAIL'}")
    print("T1.4", "PASS" if all_ok else "FAIL")
    sys.exit(0 if all_ok else 1)


if __name__ == "__main__":
    main()
