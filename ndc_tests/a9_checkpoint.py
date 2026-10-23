#!/usr/bin/env python3
"""A9: checkpoint and restore through the Alloy Cache (Alloy plan step 10,
as T3.11 for NDC).

ndc_rmw (ndc_tests/src/ndc_rmw.c) writes one word of every line of a
16 MiB array on the atomic cores (the Alloy Cache fills with dirty
lines), switches to O3 at its ROI begin, does random read-modify-writes,
and prints a checksum of everything it read. configs/ndc/ndc_se_roi.py
--back-to-atomic-after T switches back to atomic T ticks into the ROI and
runs the program to its end. Four runs must print the same checksum:

  1. no DRAM cache (reference);
  2. Alloy, straight through;
  3. Alloy, saving a checkpoint at the switch: gem5 drains the managers
     and calls memWriteback, which must write every dirty TAD to main
     memory (the checkpoint holds main memory, not the HBM);
  4. Alloy, restored from that checkpoint, with an empty cache.

Builds ndc_runs/bin/ndc_rmw first if needed (needs util/m5's libm5.a).

Usage: ndc_tests/a9_checkpoint.py
"""

import os
import re
import shutil
import subprocess
from concurrent.futures import ThreadPoolExecutor

from alloy_harness import GEM5, OUT, ROOT, Checks

c = Checks("A9 checkpoint and restore (Alloy)")
BIN = os.path.join(ROOT, "ndc_runs", "bin", "ndc_rmw")
LIBM5 = os.path.join(ROOT, "util", "m5", "build", "x86", "out")
PROG = [BIN, "16", "20000", "1"]
SWITCH = str(200 * 1000 * 1000)         # 200 us into the ROI
CKPT = os.path.join(OUT, "a9_ckpt")

if not os.path.exists(BIN):
    os.makedirs(os.path.dirname(BIN), exist_ok=True)
    subprocess.run(["gcc", "-O2", "-static", "-pthread", "-I",
                    os.path.join(ROOT, "include"), "-o", BIN,
                    os.path.join(ROOT, "ndc_tests", "src", "ndc_rmw.c"),
                    "-L", LIBM5, "-lm5"], check=True)


def run(name, memory, extra):
    outdir = os.path.join(OUT, name)
    os.makedirs(outdir, exist_ok=True)
    cmd = [GEM5, "-d", outdir,
           os.path.join(ROOT, "configs", "ndc", "ndc_se_roi.py"),
           "--memory", memory, "--cores", "1"] + extra + PROG
    p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    with open(os.path.join(outdir, "gem5.log"), "w") as f:
        f.write(p.stdout + p.stderr)
    m = re.search(r"NDC_RMW done, checksum ([0-9a-f]+)", p.stdout)
    return m.group(1) if m else None, p.returncode


shutil.rmtree(CKPT, ignore_errors=True)
back = ["--back-to-atomic-after", SWITCH]
with ThreadPoolExecutor(3) as ex:
    f_ref = ex.submit(run, "a9_none", "none", back)
    f_alloy = ex.submit(run, "a9_alloy", "alloy", back)
    f_save = ex.submit(run, "a9_save", "alloy", back + ["--checkpoint",
                                                        CKPT])
    ref, alloy, save = f_ref.result(), f_alloy.result(), f_save.result()
restore = run("a9_restore", "alloy", ["--restore", CKPT])

for name, (sum_, rc) in (("no DRAM cache", ref), ("Alloy", alloy),
                         ("Alloy, checkpoint saved", save),
                         ("Alloy, restored", restore)):
    c.check(sum_ is not None and rc == 0,
            f"{name}: finished, checksum {sum_}")
c.check(ref[0] is not None and
        ref[0] == alloy[0] == save[0] == restore[0],
        "the four checksums are equal")
c.check(os.path.isdir(CKPT) and any(
    f.startswith("m5.cpt") for f in os.listdir(CKPT)),
        f"checkpoint written in {CKPT}")
c.done()
