#!/usr/bin/env python3
"""T2.5: the four managers together hold exactly 1 GiB (interleave check).

configs/ndc/ndc_traffic.py --target dc_all with a 1 GiB region: four
generators, generator i reads every line of [0, 1 GiB) with PA[13:12] = i,
i.e. exactly the 256 MiB that manager i caches.

Pass 1 (warm-up) fills the cache. Pass 2 (measured, exactly one more pass)
must hit on every line: misses == 0, hits == 1 GiB / 64 B = 16,777,216.

Why it is a test: each manager must drop its interleave bits PA[13:12]
before computing the set (commit P2-6). If it did not, PA[13:12] would be
constant inside a manager, only 1/4 of its sets would be used, and pass 2
would miss on 3/4 of the lines.

Usage: ndc_tests/t25_interleave.py [--outdir DIR]
"""

import argparse
import os
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEM5 = os.path.join(REPO, "build/X86/gem5.opt")
CONFIG = os.path.join(REPO, "configs/ndc/ndc_traffic.py")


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
    ap.add_argument("--outdir", default=os.path.join(REPO, "ndc_runs/t25"))
    args = ap.parse_args()
    os.makedirs(args.outdir, exist_ok=True)
    per_channel = 256 * 1024 ** 2
    d = os.path.join(args.outdir, "pass2")
    cmd = [GEM5, "-d", d, CONFIG, "--target", "dc_all",
           "--region-mib", "1024", "--bytes", str(per_channel)]
    with open(d + ".log", "w") as log:
        subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, check=True)
    s = read_stats(os.path.join(d, "stats.txt"))
    expected = 1024 ** 3 // 64
    ok = True
    total_hits = total_miss = 0
    for i in range(4):
        m = f"system.memory.managers{i}."
        hits, misses = int(s[m + "numRdHit"]), int(s[m + "numTotMisses"])
        total_hits += hits
        total_miss += misses
        print(f"manager {i}: hits {hits}, misses {misses} "
              f"(expected {expected // 4}, 0)")
        ok &= hits == expected // 4 and misses == 0
    print(f"total: hits {total_hits} (expected {expected}), "
          f"misses {total_miss}")
    print("T2.5", "PASS" if ok else "FAIL")
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
