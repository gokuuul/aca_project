#!/usr/bin/env python3
"""F1.1 regression: sub-line requests must write back every dirty victim.

Finding F1.1 (ndc_docs/VERIFY.md): the ISPASS'23 code computed set index and
tag from the request size, so a request smaller than 64 B was classified as
a dirty miss but its victim was never written back.

This runs configs/ndc/ispass23_traffic.py in --count mode with 32 B
requests into a cache whose lines are all dirty (pattern miss_dirty), for
reads and for writes, and checks EXACTLY:
  - write-backs (numWrBacks) == dirty misses (numRdMissDirty +
    numWrMissDirty) and > 0
  - DDR4 write requests == write-backs
  - DDR4 bytes written == 64 x write-backs (a write-back is a whole line)

Usage: ndc_tests/f11_subline_writeback.py [--count N] [--req-size B]
"""

import argparse
import os
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEM5 = os.path.join(REPO, "build/X86/gem5.opt")
CONFIG = os.path.join(REPO, "configs/ndc/ispass23_traffic.py")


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
    ap.add_argument("--count", type=int, default=20000)
    ap.add_argument("--req-size", type=int, default=32)
    ap.add_argument("--outdir",
                    default=os.path.join(REPO, "ndc_runs/f11_subline"))
    args = ap.parse_args()
    os.makedirs(args.outdir, exist_ok=True)

    all_ok = True
    for name, rd in [("read", 100), ("write", 0)]:
        d = os.path.join(args.outdir, name)
        cmd = [GEM5, "-d", d, CONFIG, "--pattern", "miss_dirty",
               "--rd-pct", str(rd), "--count", str(args.count),
               "--req-size", str(args.req_size)]
        with open(d + ".log", "w") as log:
            subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT,
                           check=True)
        s = read_stats(os.path.join(d, "stats.txt"))
        m = "system.mem_ctrl."
        dirty = s[m + "numRdMissDirty"] + s[m + "numWrMissDirty"]
        wb = s[m + "numWrBacks"]
        far_wr = s["system.far_mem_ctrl.writeReqs"]
        far_bytes = s["system.far_mem_ctrl.bytesWrittenSys"]
        ok = dirty > 0 and wb == dirty and far_wr == wb and \
            far_bytes == 64 * wb
        all_ok &= ok
        print(f"{name:5} {args.req_size} B x {args.count}: dirty misses "
              f"{int(dirty)}, write-backs {int(wb)}, DDR4 writes "
              f"{int(far_wr)}, DDR4 bytes written {int(far_bytes)} "
              f"(= 64 x {far_bytes / 64:.0f})  {'PASS' if ok else 'FAIL'}")
    print("F1.1 regression", "PASS" if all_ok else "FAIL")
    sys.exit(0 if all_ok else 1)


if __name__ == "__main__":
    main()
