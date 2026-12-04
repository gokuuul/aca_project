#!/usr/bin/env python3
"""Per-run panel report for an Alloy aln/alnmt run. Emits a _sum.tsv line in the
reference panel's style, plus aln-appropriate columns.
Usage: aln_report.py <run.txt> <tag> [attacker_cores=1]
Columns: tag  pressed=<aggr>  clean=<c>/<aggr>  avg_open=<ns>ns(<pct>%)  avg_acts=<a>
         pressed2500=<n>  benign_per_bank=<b>
  pressed      = aln aggressors (acts>=1000 & mean open>=1000 ns)
  pressed2500  = rows held open >=2500 ns (the reference's RowPress criterion)
  clean        = of pressed, victims (worst +/-1 neighbour) <= 2
  benign_per_bank = benign SPEC DRAM demand (benign cores' L2 misses) / 128 banks
"""
import re, sys, os
TREFI = 3900.0
run, tag = sys.argv[1], sys.argv[2]
att_cores = int(sys.argv[3]) if len(sys.argv) > 3 else 1
txt = open(run, errors="replace").read()

rows = []  # (acts, open, worst_victim)
for ln in txt.splitlines():
    m = re.search(r'acts (\d+), mean open (\d+) ns.*row-1 (\d+) row\+1 (\d+)', ln)
    if m:
        a, o, vm, vp = map(int, m.groups())
        rows.append((a, o, max(vm, vp)))

press = [(a, o, w) for a, o, w in rows if a >= 1000 and o >= 1000]
p2500 = [(a, o, w) for a, o, w in rows if o >= 2500]
n = len(press)
clean = sum(1 for a, o, w in press if w <= 2)
if n:
    avg_o = sum(o for a, o, w in press) / n
    avg_a = sum(a for a, o, w in press) / n
    pct = 100 * avg_o / TREFI
else:
    avg_o = avg_a = pct = 0

# benign per bank from sibling stats.txt (benign cores' L2 misses / 128 banks)
benign = 0
stats = os.path.join(os.path.dirname(run), "m5out", "stats.txt")
if not os.path.exists(stats):
    # driver writes run.txt in the cell dir; m5out sits beside it
    cand = os.path.join(os.path.dirname(run), "m5out", "stats.txt")
    stats = cand
if os.path.exists(stats):
    s = open(stats, errors="replace").read()
    idx = [int(i) for i in re.findall(r'l2-cache-(\d+)\.overallMisses::total', s)]
    nmax = max(idx) if idx else -1
    bmiss = 0
    for i in range(att_cores, nmax + 1):
        m = re.search(rf'l2-cache-{i}\.overallMisses::total\s+(\d+)', s)
        if m:
            bmiss += int(m.group(1))
    benign = round(bmiss / 128)

print(f"{tag}\tpressed={n}\tclean={clean}/{n}\tavg_open={avg_o:.0f}ns({pct:.0f}%)"
      f"\tavg_acts={avg_a:.0f}\tpressed2500={len(p2500)}\tbenign_per_bank={benign}")
