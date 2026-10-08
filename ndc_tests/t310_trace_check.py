"""T3.10 Trace checker (NDC_TASK Sec. 8): a Python reference model
(ndc_check_trace.py: same mapping, same priority rules, written from the
task text) replays the NDC trace in issue order and checks every hit /
miss / victim decision; for random picks it checks the chosen way is in the
allowed class. Zero mismatches on traffic-generator runs.

Runs MemTest (8 testers, 20,000 loads, 50 % functional) through NDC16,
NDC8 and NDC16 with a 1-entry victim buffer with the NDC trace on, and
checks each trace. (The short full-system window is part of step 6.)
The NDC16 trace is also used by t35_counts.py (victim-buffer hits)."""

import os
import subprocess

from ndc_check_trace import check, load
from ndc_harness import GEM5, ROOT, Checks

c = Checks("T3.10 trace checker")
P3 = os.path.join(ROOT, "ndc_runs", "p3")
runs = [("mt_trace16_v2", ["--memory", "ndc16"], 16),
        ("mt_trace_ndc8_v2", ["--memory", "ndc8"], 8),
        ("mt_trace_vb1_v2", ["--memory", "ndc16", "--vb-entries", "1"], 16)]
procs = []
for name, args, _ in runs:
    out = os.path.join(P3, name)
    if os.path.exists(os.path.join(out, "ndc.trace")):
        continue
    cmd = [GEM5, "--debug-flags=NDC", "--debug-file=ndc.trace", "-d", out,
           os.path.join(ROOT, "configs", "ndc", "ndc_memtest.py"),
           "--max-loads", "20000"] + args
    procs.append(subprocess.Popen(cmd, cwd=ROOT, stdout=subprocess.DEVNULL,
                                  stderr=subprocess.DEVNULL))
for p in procs:
    p.wait()
for name, _, ways in runs:
    cmds = load(os.path.join(P3, name, "ndc.trace"))
    kinds = {k: sum(1 for x in cmds if x.kind == k)
             for k in ("RD", "WR", "RES")}
    n, bad = check(cmds, ways)
    for b in bad[:5]:
        print("    ", b)
    c.check(not bad and n > 100000,
            f"{name}: {n} commands ({kinds}), {len(bad)} mismatches")
c.done()
