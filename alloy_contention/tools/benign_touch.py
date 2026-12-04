#!/usr/bin/env python3
"""Where does the SPEC co-runner touch memory? Reads a gem5 stats.txt and
reports benign (SPEC) DRAM demand accesses (= benign cores' L2 misses), per
bank, and the per-controller DRAM burst layout (to see attacker vs benign).
Run: python3 -I benign_touch.py <stats.txt> <benign_l2_indices csv> [attacker_ctrls csv]
e.g. single-core attacker + 1 benign: ... stats.txt 1 3
     multi-core attacker(5c) + 3 benign(8c): ... stats.txt 5,6,7
"""
import re, sys
TOT_BANKS = 16 * 4 * 2
s = open(sys.argv[1], errors="replace").read()
benl2 = [int(x) for x in sys.argv[2].split(",")]
attc = set(f"loc_mem_ctrls{c}" for c in sys.argv[3].split(",")) if len(sys.argv) > 3 and sys.argv[3] else set()

def g(pat):
    m = re.search(pat, s); return int(m.group(1)) if m else 0

bmiss = sum(g(rf'l2-cache-{i}\.overallMisses::total\s+(\d+)') for i in benl2)
amiss = sum(g(rf'l2-cache-{i}\.overallMisses::total\s+(\d+)') for i in range(min(benl2)))
ctot = {}
for m in re.finditer(r'(loc_mem_ctrls\d)(_2)?\.dram\.(readBursts|writeBursts)\s+(\d+)', s):
    ctot[m.group(1)] = ctot.get(m.group(1), 0) + int(m.group(4))

print(f"benign SPEC DRAM demand accesses (L2 misses): {bmiss}")
print(f"  per bank (/{TOT_BANKS}): {bmiss/TOT_BANKS:.0f}")
print(f"attacker L2 misses: {amiss}   (benign share of DRAM demand: {100*bmiss/(bmiss+amiss):.1f}%)")
print("per-controller DRAM bursts: " + ", ".join(f'{k[-1]}={v}' for k, v in sorted(ctot.items())))
if attc:
    nonatt = sum(v for k, v in ctot.items() if k not in attc)
    print(f"benign-dominated (non-attacker ctrls) bursts/bank: {nonatt/(len(ctot.keys()-attc)*16):.0f}")
