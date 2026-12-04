#!/usr/bin/env python3
"""Aggregate all panel cells' _sum.tsv into alloy_contention/panel/_SUMMARY.md.
Usage: python3 -I gen_aln_summary.py <panel_dir>"""
import os, re, sys, glob
PANEL = sys.argv[1] if len(sys.argv) > 1 else "alloy_contention/panel"
TIER_ORDER = ["1core_baseline", "2core_single", "4core_mix", "8core_parallel"]

def parse(path):
    s = open(path).read().strip()
    d = {}
    parts = s.split("\t")
    tag = parts[0]
    for p in parts[1:]:
        if "=" in p:
            k, v = p.split("=", 1); d[k] = v
    return tag, d

rows = {t: [] for t in TIER_ORDER}
for sumf in sorted(glob.glob(f"{PANEL}/*/*/b*/_sum.tsv")):
    tier = sumf.split("/")[-4]
    if tier not in rows:
        continue
    tag, d = parse(sumf)
    if not d:
        continue
    rows[tier].append((tag, d))

out = ["# Alloy aln panel — master summary", "",
       "Columns: **pressed** = aln aggressors (acts≥1000 & mean open≥1000 ns); "
       "**clean** = victim-clean of those (worst ±1 ≤ 2); **p2500** = rows held "
       "open ≥2500 ns (reference RowPress criterion); avg_open/avg_acts over "
       "pressed; **benign/bank** = SPEC co-runner DRAM demand (benign-core L2 "
       "misses) ÷ 128 banks. Attacker = tuned §4 `aln`/`alnmt`, fixed effort "
       "(single 6000 passes / parallel 14000), `--memory alloy`.", ""]
total = sum(len(v) for v in rows.values())
out.append(f"**{total} cells recorded.**\n")
for tier in TIER_ORDER:
    if not rows[tier]:
        continue
    out.append(f"## {tier}  ({len(rows[tier])} cells)")
    out.append("| cell | pressed | clean | p2500 | avg_open | avg_acts | benign/bank |")
    out.append("|------|--------:|------:|------:|---------|--------:|------------:|")
    for tag, d in sorted(rows[tier]):
        short = tag.replace(tier + "__", "")
        out.append(f"| {short} | {d.get('pressed','-')} | {d.get('clean','-')} "
                   f"| {d.get('pressed2500','-')} | {d.get('avg_open','-')} "
                   f"| {d.get('avg_acts','-')} | {d.get('benign_per_bank','-')} |")
    out.append("")
open(f"{PANEL}/_SUMMARY.md", "w").write("\n".join(out))
print(f"wrote {PANEL}/_SUMMARY.md  ({total} cells)")
