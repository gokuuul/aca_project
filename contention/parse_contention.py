#!/usr/bin/env python3
"""Parse an NDC/Alloy contention run log with the reference team's STRICT parse.

Mirrors the reference ``parse_contention.py`` + ``dumpTopRows`` logic, adapted to
this tree's per-row census dump format:

  board.memory.loc_mem_ctrlsN.dram[_K]: <hdr> rows activated, busiest got ...
    bank B bg G row R: acts A, mean open M ns, max open X ns, max reads/open .. \
        | victim acts row-1 Vm row+1 Vp

RowPress aggressor selection (reference): rows are ranked by LONGEST mean open
time (RowPress holds a row open ~tREFI, so it has a long mean open), NOT by raw
activation count -- raw-acts ranking is dominated by the short-open RowHammer
filler rows, which are not the attack target.  A row counts as a RowPress
aggressor when mean open >= --open ns (default 1000, the long-open regime) AND
acts >= --acts (default 1000).  An aggressor is victim-CLEAN when its worst
neighbour (max(row-1, row+1)) activation count is <= --worst (default 2, the
reference's strict bar).

  dose = acts * meanOpen / tREFI  (tREFI = 3900 ns); valid as a yardstick when
  > 1519 (Olgun DSN'24 HBM2 HC_first) -- NOT an HBM3 flip threshold.

Usage: parse_contention.py <log> [--acts 1000] [--open 1000] [--worst 2]
"""
import re
import sys

TREFI = 3900.0
log = sys.argv[1]
acts_min, open_min, worst_max = 1000, 1000, 2
for i, a in enumerate(sys.argv):
    if a == "--acts":
        acts_min = int(sys.argv[i + 1])
    if a == "--open":
        open_min = int(sys.argv[i + 1])
    if a == "--worst":
        worst_max = int(sys.argv[i + 1])

HDR = re.compile(r"(board\.memory\.loc_mem_ctrls\d+\.dram(?:_\d+)?):")
ROW = re.compile(
    r"bank (\d+) bg (\d+) row (\d+): acts (\d+), mean open (\d+) ns, "
    r"max open (\d+) ns, max reads/open (\d+) \| "
    r"victim acts row-1 (\d+) row\+1 (\d+)"
)

cur = None
rows = []  # (ctrl, bg, bank, row, acts, mean, mx, vm, vp)
for line in open(log, errors="replace"):
    h = HDR.search(line)
    if h:
        cur = h.group(1).replace("board.memory.", "")
        continue
    m = ROW.search(line)
    if m and cur:
        bank, bg, row, a, mean, mx, _mr, vm, vp = map(int, m.groups())
        rows.append((cur, bg, bank, row, a, mean, mx, vm, vp))

# RowPress aggressors: long mean open AND high acts.  Rank by mean open desc.
aggr = [r for r in rows if r[4] >= acts_min and r[5] >= open_min]
aggr.sort(key=lambda r: (-r[5], -r[4]))

hdr = (f"{'controller':<24} {'bg':>2} {'bk':>3} {'row':>4} {'acts':>6} "
       f"{'open':>6} {'maxO':>6} {'v-':>5} {'v+':>5} {'worst':>5} {'dose':>6}  st")
print(hdr)
print("-" * len(hdr))
clean = past = 0
opens = doses = 0.0
for cur, bg, bank, row, a, mean, mx, vm, vp in aggr:
    worst = max(vm, vp)
    dose = a * mean / TREFI
    ok = worst <= worst_max
    clean += ok
    past += a >= 1519
    opens += mean
    doses += dose
    print(f"{cur:<24} {bg:>2} {bank:>3} {row:>4} {a:>6} {mean:>6} {mx:>6} "
          f"{vm:>5} {vp:>5} {worst:>5} {dose:>6.0f}  {'CLEAN' if ok else 'dirty'}")

n = len(aggr)
print(f"\nRowPress aggressors (acts>={acts_min} & open>={open_min}ns): {n}")
print(f"  acts >= 1519 (past HBM2 anchor): {past}")
print(f"  victim-CLEAN (worst <= {worst_max}): {clean}   dirty: {n - clean}")
if n:
    print(f"  mean open (all aggressors): {opens/n:.0f} ns "
          f"({100*opens/n/TREFI:.0f}% tREFI)   mean dose: {doses/n:.0f}")
print(f"  total distinct rows activated (census detail): {len(rows)}")
