#!/usr/bin/env python3
"""T1.5: gem5 MemTest through the ISPASS'23 DRAM cache, zero errors.

Runs configs/ndc/ispass23_memtest.py (8 MemTest testers -> IOXBar ->
PolicyManager -> HBM2 + DDR4). MemTest panics on the first read that
returns a value different from what it wrote, so a run that reaches
"maximum number of loads reached" with exit status 0 has zero data errors.

Also checks the run was not trivial: the DRAM cache must have seen read
and write hits, clean misses and dirty misses.

Usage: ndc_tests/t15_memtest.py [--max-loads N] [--outdir DIR]
"""

import argparse
import os
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEM5 = os.path.join(REPO, "build/X86/gem5.opt")
CONFIG = os.path.join(REPO, "configs/ndc/ispass23_memtest.py")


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


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--max-loads", type=int, default=500000)
    ap.add_argument("--outdir", default=os.path.join(REPO, "ndc_runs/t15"))
    args = ap.parse_args()
    run = os.path.join(args.outdir, "memtest")
    os.makedirs(args.outdir, exist_ok=True)

    cmd = [GEM5, "-d", run, CONFIG, "--max-loads", str(args.max_loads)]
    with open(run + ".log", "w") as log:
        rc = subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT).returncode
    out = open(run + ".log").read()
    finished = "maximum number of loads reached" in out
    data_error = "panic" in out or "fatal" in out

    s = read_stats(os.path.join(run, "stats.txt")) if finished else {}
    m = "system.mem_ctrl."
    names = ["numRdHit", "numWrHit", "numRdMissClean", "numWrMissClean",
             "numRdMissDirty", "numWrMissDirty"]
    counts = {n: int(s.get(m + n, 0)) for n in names}
    loads = [int(v) for k, v in s.items()
             if k.startswith("system.testers") and k.endswith(".numReads")]

    print(f"exit status {rc}; finished: {finished}; panic/fatal: "
          f"{data_error}")
    print("DRAM cache events:", ", ".join(f"{k}={v}" for k, v in
                                         counts.items()))
    if loads:
        print(f"loads per tester: min {min(loads)} max {max(loads)}")
    ok = (rc == 0 and finished and not data_error and
          all(v > 0 for v in counts.values()))
    print("T1.5", "PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
