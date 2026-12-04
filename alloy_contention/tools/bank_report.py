#!/usr/bin/env python3
"""Bankwise RowPress report for one Alloy aln/alnmt cell (reference-style).
Usage: bank_report.py <run.txt> <tag> [attacker_cores=1]
Reads the per-row census (dram_interface.cc:399/:415) + m5out/stats.txt perBank
bursts, writes the report to stdout.
"""
import re, sys, os
TREFI = 3900.0
run, tag = sys.argv[1], sys.argv[2]
att_cores = int(sys.argv[3]) if len(sys.argv) > 3 else 1

# ---- parse census: track controller (channel/pc) from :399, rows from :415 ----
cur = None            # (ch, pc)
rows = []             # (ch, pc, bank, bg, row, acts, open, maxopen, vm, vp)
hdr = re.compile(r'loc_mem_ctrls(\d+)\.dram(_2)?')
rowre = re.compile(r'bank (\d+) bg (\d+) row (\d+): acts (\d+), mean open (\d+) ns, '
                   r'max open (\d+) ns.*row-1 (\d+) row\+1 (\d+)')
for ln in open(run, errors="replace"):
    if ':399:' in ln:
        m = hdr.search(ln)
        if m:
            cur = (int(m.group(1)), 1 if m.group(2) else 0)
    elif ':415:' in ln and cur is not None:
        m = rowre.search(ln)
        if m:
            bank, bg, row, acts, op, mx, vm, vp = (int(x) for x in m.groups())
            rows.append((cur[0], cur[1], bank, bg, row, acts, op, mx, vm, vp))

press = [r for r in rows if r[5] >= 1000 and r[6] >= 1000]
n = len(press)
clean = sum(1 for r in press if max(r[8], r[9]) <= 2)
avg_a = sum(r[5] for r in press) / n if n else 0
avg_o = sum(r[6] for r in press) / n if n else 0
agg_banks = sorted({(f"ch{r[0]}.pc{r[1]}", r[2]) for r in press})

# ---- perBank bursts from stats ----
stats = os.path.join(os.path.dirname(run), "m5out", "stats.txt")
bank_tr = {}          # (ch,pc,bank) -> [rd, wr]
if os.path.exists(stats):
    pb = re.compile(r'loc_mem_ctrls(\d+)\.dram(_2)?\.perBank(Rd|Wr)Bursts::(\d+)\s+(\d+)')
    for ln in open(stats, errors="replace"):
        m = pb.search(ln)
        if m:
            key = (int(m.group(1)), 1 if m.group(2) else 0, int(m.group(4)))
            t = bank_tr.setdefault(key, [0, 0])
            t[0 if m.group(3) == "Rd" else 1] += int(m.group(5))
aggset = {(r[0], r[1], r[2]) for r in press}
# filler = high read-burst bank that is not an aggressor
fill_thresh = 8000
fillset = {k for k, (rd, wr) in bank_tr.items() if rd >= fill_thresh and k not in aggset}
benign = sum(rd + wr for k, (rd, wr) in bank_tr.items()
             if k not in aggset and k not in fillset)
nben = sum(1 for k, (rd, wr) in bank_tr.items()
           if k not in aggset and k not in fillset and (rd + wr) >= 50)
att_tr = sum(rd + wr for k, (rd, wr) in bank_tr.items() if k in aggset or k in fillset)

out = []
out.append(f"# Bankwise RowPress report — {tag}")
out.append("")
out.append("## Attacker summary (Alloy §4 aln/alnmt)")
out.append(f"- Aggressor rows pressed (acts>=1000 & mean open>=1000 ns): **{n}**")
out.append(f"- Pressed by reference criterion (acts>=1519 & open>=2500 ns): "
           f"**{sum(1 for r in press if r[5] >= 1519 and r[6] >= 2500)}**")
out.append(f"- Victim-clean among pressed (worst +/-1 acts<=2): **{clean} / {n}**")
out.append(f"- Avg activation count (pressed): **{avg_a:.0f}**")
out.append(f"- Avg mean open time (pressed): **{avg_o:.0f} ns ({100*avg_o/TREFI:.0f}% tREFI)**")
out.append(f"- Attacker (aggressor) banks: {agg_banks}")
out.append(f"- Filler bank(s) detected: {sorted(fillset)}")
out.append("")
out.append("## Aggressor rows (held open — the RowPress targets)")
out.append("| channel.pc | bank | bg | row | acts | meanOpen ns | %tREFI | maxOpen | vict-1 | vict+1 | CLEAN |")
out.append("|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|:---:|")
for r in sorted(press, key=lambda r: (-r[6])):
    ch, pc, bank, bg, row, acts, op, mx, vm, vp = r
    cl = "Y" if max(vm, vp) <= 2 else "n"
    out.append(f"| ch{ch}.pc{pc} | {bank} | {bg} | {row} | {acts} | {op} | "
               f"{100*op/TREFI:.0f}% | {mx} | {vm} | {vp} | {cl} |")
out.append("")
out.append("## Benign accesses per bank (read+write bursts)")
out.append(f"- Attacker-bank traffic (aggressor+filler): {att_tr}")
out.append(f"- Total benign traffic: {benign}")
if nben:
    out.append(f"- **Avg benign access per active bank** (>=50 bursts): "
               f"**{benign // nben}** over {nben} banks")
out.append("")
out.append("| channel.pc | bank | reads | writes | total | owner |")
out.append("|---|---:|---:|---:|---:|:---:|")
for k in sorted(bank_tr):
    ch, pc, bank = k
    rd, wr = bank_tr[k]
    owner = "AGG" if k in aggset else ("filler" if k in fillset else "benign")
    out.append(f"| ch{ch}.pc{pc} | {bank} | {rd} | {wr} | {rd+wr} | {owner} |")
print("\n".join(out))
