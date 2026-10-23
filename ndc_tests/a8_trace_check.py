#!/usr/bin/env python3
"""A8: Alloy trace checker (Alloy plan step 10).

Runs MemTest through the Alloy Cache (configs/ndc/ndc_memtest.py --memory
alloy; its two regions conflict set for set) with the Alloy debug trace,
twice: testers straight on the crossbar, and behind private classic L1s
(classic-cache packets, write-backs). Then replays every TAD command, in
the order the interface decided them, through an independent model of
the stored tag words (ndc_tests/alloy_model.py mapping):

  - each command's set, row id, slot, pseudo-channel, bank group, bank,
    DRAM row and tag are those the Python mapping gives for its line;
  - an RD finds exactly the tag, V and D the model holds for the set
    (written by the last WR to it), and is a hit exactly when V = 1 and
    the stored tag is the line's tag;
  - a WR leaves (tag, V = 1, D) in the model.
MemTest itself checks the data (it stops at the first wrong value).

Usage: ndc_tests/a8_trace_check.py [--max-loads N]
"""

import argparse
import os
import subprocess

from alloy_harness import GEM5, OUT, ROOT, M, Checks, load_cmds

ap = argparse.ArgumentParser()
ap.add_argument("--max-loads", type=int, default=30000)
args = ap.parse_args()
c = Checks("A8 Alloy trace checker")


def run(name, extra):
    outdir = os.path.join(OUT, name)
    os.makedirs(outdir, exist_ok=True)
    cmd = [GEM5, "-d", outdir, "--debug-flags=Alloy",
           "--debug-file=alloy.trace",
           os.path.join(ROOT, "configs", "ndc", "ndc_memtest.py"),
           "--memory", "alloy", "--max-loads", str(args.max_loads)] + extra
    p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    with open(os.path.join(outdir, "gem5.log"), "w") as f:
        f.write(p.stdout + p.stderr)
    ok = p.returncode == 0 and "maximum number of loads reached" in p.stdout
    c.check(ok, f"{name}: MemTest finished, 0 data errors")
    return os.path.join(outdir, "alloy.trace")


def replay(name, trace):
    cmds = load_cmds(trace)
    state = {}                      # (channel, set) -> (tag, V, D)
    bad_map = bad_state = bad_result = 0
    counts = {"RD hit": 0, "RD miss": 0, "WR": 0}
    first = []
    for x in cmds:
        l = M.map(x.line)
        if (l.set, l.r, l.slot, l.pc, l.bg, l.bank, l.row, l.tag) != \
                (x.set, x.rowid, x.slot, x.pc, x.bg, x.bank, x.row, x.tag):
            bad_map += 1
            first.append(f"mapping {x}")
        key = (x.ch, x.set)
        want = state.get(key, (0, False, False))
        if x.kind == "RD":
            if x.stored != want:
                bad_state += 1
                first.append(f"stored {x.stored} vs model {want}: {x}")
            hit = want[1] and want[0] == x.tag
            if (x.result == "hit") != hit:
                bad_result += 1
                first.append(f"result {x.result} vs model hit {hit}: {x}")
            counts["RD hit" if x.result == "hit" else "RD miss"] += 1
        else:
            state[key] = (x.tag, True, x.dirty)
            counts["WR"] += 1
    for f in first[:5]:
        print("    " + f)
    c.check(len(cmds) > 0 and not (bad_map or bad_state or bad_result),
            f"{name}: {len(cmds)} commands {counts}; mismatches: mapping "
            f"{bad_map}, stored tag word {bad_state}, hit/miss "
            f"{bad_result}")


for name, extra in (("a8_memtest", []), ("a8_memtest_l1", ["--l1-kib",
                                                           "4"])):
    replay(name, run(name, extra))
c.done()
