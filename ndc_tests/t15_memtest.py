#!/usr/bin/env python3
"""T1.5: gem5 MemTest through the ISPASS'23 DRAM cache, zero errors.

Runs configs/ndc/ispass23_memtest.py twice:
  nocache: 8 MemTest testers -> IOXBar -> PolicyManager -> HBM2 + DDR4
  cached:  8 MemTest testers -> private 4 KiB classic L1 each ->
           SystemXBar (coherent) -> PolicyManager -> HBM2 + DDR4
           (the manager sees ReadSharedReq/ReadExReq/WritebackDirty and,
           with MemTest's 50% functional accesses, functional reads and
           writes racing with in-flight data: finding F2.1)
MemTest panics on the first read that returns a value different from what
it wrote, so a run that reaches "maximum number of loads reached" with exit
status 0 has zero data errors.

Also checks the runs were not trivial: the DRAM cache must have seen read
and write hits, clean misses and dirty misses (and, cached, writebacks
from the L1s).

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


def run_one(name, extra, args):
    run = os.path.join(args.outdir, name)
    cmd = [GEM5, "-d", run, CONFIG, "--max-loads", str(args.max_loads)] + \
        extra
    with open(run + ".log", "w") as log:
        rc = subprocess.run(cmd, stdout=log,
                            stderr=subprocess.STDOUT).returncode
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
    wbs = int(s.get("system.membus.transDist::WritebackDirty", 0))

    print(f"[{name}] exit status {rc}; finished: {finished}; "
          f"panic/fatal: {data_error}")
    print(f"[{name}] DRAM cache events:",
          ", ".join(f"{k}={v}" for k, v in counts.items()))
    if loads:
        print(f"[{name}] loads per tester: min {min(loads)} "
              f"max {max(loads)}")
    ok = (rc == 0 and finished and not data_error and
          all(v > 0 for v in counts.values()))
    if extra:
        print(f"[{name}] L1 WritebackDirty packets: {wbs}")
        ok = ok and wbs > 0
    print(f"[{name}]", "PASS" if ok else "FAIL")
    return ok


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--max-loads", type=int, default=500000)
    ap.add_argument("--outdir", default=os.path.join(REPO, "ndc_runs/t15"))
    args = ap.parse_args()
    os.makedirs(args.outdir, exist_ok=True)

    all_ok = True
    for name, extra in [("memtest", []),
                        ("memtest_cached", ["--l1-kib", "4"])]:
        all_ok &= run_one(name, extra, args)
    print("T1.5", "PASS" if all_ok else "FAIL")
    sys.exit(0 if all_ok else 1)


if __name__ == "__main__":
    main()
