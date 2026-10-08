"""T3.8 Victim buffer stress and T3.16 RES and credits (NDC_TASK Sec. 8,
7.6).

Write-heavy traffic with constant dirty evictions: 8 sets of channel 0
(both pseudo-channels, all 4 bank groups), 32 tags each, 75 % full-line
writes and 25 % reads that check the data, 32 requests in flight. Run with
16 and with 2 victim-buffer entries per bank group.

T3.8: runs to the end (no deadlock); credits never negative (the model
panics); victim buffer occupancy <= its size; credit waits are reported;
reads of lines just evicted dirty are served from the victim buffer (VB
hits) or, once rescued, from the WB buffer; all data correct; the trace
checker finds no mismatch.
T3.16: RES turnaround shows up: every RES that follows a WR on its
pseudo-channel waits at least the write-to-read turnaround after that WR's
last burst; credits never negative; no WR waits forever (the longest
credit wait is printed and every request is answered)."""

import random
import re

from ndc_check_trace import check
from ndc_harness import Checks, NDCMap, line_in, run_script

m = NDCMap()
c = Checks("T3.8 victim buffer stress / T3.16 RES and credits")
NS = 1000
WR_TO_RD = 1250 + 4375 + 7000           # tBURST + tWTR + tCWL
WR_TO_RD_SAME_BG = 7000 + 1250 + 6250   # tCWL + tBURST + tWTR_L

sets = [(pc, bg, 0, 500) for pc in range(2) for bg in range(4)]
lines = [line_in(m, 0, pc, bg, bank, row, t)
         for pc, bg, bank, row in sets for t in range(32)]

rng = random.Random(7)
value = {}
script = []
for _ in range(4000):
    a = rng.choice(lines)
    if rng.random() < 0.75:
        v = rng.randrange(1, 256)
        value[a] = v
        script.append(f"0 W {a:#x} {v:#x}")
    else:
        script.append(f"0 R {a:#x} {value.get(a, 0):#x}")
script.append("20000000 S")

_BURST = re.compile(r"^\s*(\d+): system\.memory\.loc_mem_ctrls(\d+)\.dram"
                    r"(_2)?: burst (\w+) at (\d+) line (0x[0-9a-f]+|0) "
                    r"first (\d)")

for vb in (16, 2):
    tag = f"vb {vb:2d}:"
    r = run_script(f"t38_vb{vb}", script, max_outstanding=32,
                   vb_entries=vb, flags="NDC,NDCBurst")
    c.check(r.errors == 0 and len(r.requests) == 4000,
            f"{tag} ran to the end, {len(r.requests)} requests answered, "
            f"{r.errors} data errors")
    dirty = r.dev_stat("wrMissDirty")
    res = r.dev_stat("resIssued")
    c.check(dirty > 500 and res == dirty,
            f"{tag} {int(dirty)} dirty evictions, {int(res)} RES")
    occ = max(v for k, v in r.stats.items()
              if k.endswith(".ndc.vbOccupancyMax"))
    c.check(occ <= vb, f"{tag} victim buffer occupancy at most {int(occ)}"
            f" (size {vb})")
    waited = r.ctrl_stat("creditWaitedWrs")
    wmax = max(v for k, v in r.stats.items()
               if k.endswith(".ndc.creditWaitMax"))
    c.check(vb == 16 or waited > 0,
            f"{tag} {int(waited)} WRs waited for a credit, longest "
            f"{wmax / NS:.1f} ns, bus turned to read for RES "
            f"{int(r.ctrl_stat('creditTurnarounds'))} times")
    c.check(True, f"{tag} random reads of evicted lines: "
            f"{int(r.dev_stat('rdVBHits'))} VB hits, "
            f"{int(r.mgr_stat('readMissWB'))} from the WB buffer (the "
            "targeted VB-hit check follows below)")
    n, bad = check(r.cmds)
    c.check(not bad, f"{tag} trace checker: {n} commands, {len(bad)} "
            "mismatches")

    # RES after a WR on the same pseudo-channel: turnaround
    last = {}           # (ch, pc) -> (at of the last burst, kind, line)
    after_wr = 0
    short = 0
    gaps = []
    trace = r.outdir + "/ndc.trace"
    seen_res = set()
    for line in open(trace):
        mm = _BURST.match(line)
        if not mm:
            continue
        ch, pc = int(mm.group(2)), 1 if mm.group(3) else 0
        kind, at = mm.group(4), int(mm.group(5))
        first = mm.group(7) == "1"
        prev = last.get((ch, pc))
        if kind == "RES" and first and prev and prev[1] == "WR":
            after_wr += 1
            gap = at - prev[0]
            gaps.append(gap)
            short += gap < WR_TO_RD
        last[(ch, pc)] = (at, kind)
    c.check(after_wr > 0 and short == 0,
            f"{tag} {after_wr} RES right after a WR, each at least "
            f"{WR_TO_RD / NS} ns after it (shortest "
            f"{min(gaps) / NS if gaps else 0:.3f} ns): turnaround paid")
# --- a read of a line just evicted dirty is served from the VB ----------
# A set of 16 dirty lines; a write of a 17th line evicts one of them at
# random. Run 1 finds which one; run 2 is identical but reads that line
# 1 ns after the write (the read comes after the eviction, so it does not
# change the random pick). The RD is decided before the RES is created
# (8.125 ns after the WR), so the device answers from its victim buffer.
D = [line_in(m, 1, 0, 2, 3, 600, t) for t in range(17)]
setup = [f"0 W {a:#x} {t + 1:#x}" for t, a in enumerate(D[:16])] + \
        ["0 S", "2000000 S", f"0 W {D[16]:#x} 0x99"]
r1 = run_script("t38_vbhit_find", setup + ["2000000 S"])
ev = [x for x in r1.cmds if x.kind == "WR" and x.paddr == D[16]]
victim = ev[0].victim[0] if ev and ev[0].victim else None
c.check(victim is not None and ev[0].result == "dirty",
        f"VB hit: the write of the 17th line evicts tag {victim} (dirty)")
if victim is not None:
    r2 = run_script("t38_vbhit", setup + [f"1000 R {D[victim]:#x} "
                                          f"{victim + 1:#x}", "2000000 S"],
                    max_outstanding=2)
    rd = [x for x in r2.cmds if x.kind == "RD" and x.paddr == D[victim]]
    c.check(len(rd) == 1 and rd[0].result == "vbhit" and r2.errors == 0,
            f"VB hit: the read of the evicted line 1 ns later is a "
            f"{rd[0].result if rd else '-'} with the right data")
    n, bad = check(r2.cmds)
    c.check(not bad, f"VB hit: trace checker, {len(bad)} mismatches")
c.done()
