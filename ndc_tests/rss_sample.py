"""Sample a process's resident memory (VmRSS) until it ends.

    python3 ndc_tests/rss_sample.py <pid> <out.csv> [--every 30]

One CSV line per sample: seconds since start, RSS in MiB. Used to show
that a run's memory stays flat (memory-leak fix, Phase 4-mini item 1).
"""

import argparse
import time

ap = argparse.ArgumentParser()
ap.add_argument("pid", type=int)
ap.add_argument("out")
ap.add_argument("--every", type=float, default=30)
a = ap.parse_args()

t0 = time.time()
with open(a.out, "w") as f:
    f.write("seconds,rss_mib\n")
    while True:
        try:
            status = open(f"/proc/{a.pid}/status").read()
        except OSError:
            break                           # the process ended
        kib = next(int(l.split()[1]) for l in status.splitlines()
                   if l.startswith("VmRSS:"))
        f.write(f"{time.time() - t0:.0f},{kib / 1024:.1f}\n")
        f.flush()
        time.sleep(a.every)
