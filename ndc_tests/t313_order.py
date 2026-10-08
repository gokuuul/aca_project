"""T3.13 Reordering, T3.14 Read-after-write, T3.15 One decision per 64 B
access (NDC_TASK Sec. 7.6).

T3.13: the HBM controller issues a WR (fill of line B) before an
earlier-sent RD of line A in the same set, where B's fill evicts A (A is
the set's only clean line). A's result follows the DRAM issue order (a
miss, with the right data), and the trace checker, replaying in issue
order, finds zero mismatches. Run 1 finds when B's fill reaches the
controller; run 2 sends 12 writes to other sets just before it, so the
pseudo-channel is in write mode when the fill arrives, and the RD of A
right after them.

T3.14: write new data to X and read X at once, while the WR is still
queued (20 reads keep the controller in read mode): the read waits (line
busy) and returns the new data.

T3.15: every RD/WR shows exactly one decision in the trace and two bursts;
accesses with another command's burst between their two halves are
counted, and the data stays right (stress run of t38_vb_stress.py)."""

import collections
import os
import re

from ndc_check_trace import check
from ndc_harness import OUT, Checks, NDCMap, line_in, run_script

m = NDCMap()
c = Checks("T3.13 reordering / T3.14 read-after-write / T3.15 one decision")
NS = 1000

# --- T3.13 ------------------------------------------------------------------
S = [line_in(m, 0, 0, 0, 1, 700, t) for t in range(17)]
A, B = S[0], S[16]
setup = [f"0 W {S[t]:#x} {t:#x}" for t in range(1, 16)] + \
        [f"0 R {A:#x} 0", "0 S", "2000000 S"]
# eager writes (A3.12): the fill must issue as it reaches the controller
r1 = run_script("t313_find", setup + [f"0 R {B:#x} 0", "2000000 S"],
                eager=True)
send_b = r1.requests[-1][3]
fill = [x for x in r1.cmds if x.kind == "WR" and x.paddr == B][0]
gap = fill.tick - send_b                # B's fill reaches the controller
others = [line_in(m, 0, 0, bg, bank, 800 + bank, 0)
          for bg in range(4) for bank in range(3)]
script = setup + [f"0 R {B:#x} 0", f"{gap - 5 * NS} W {others[0]:#x} 1"] + \
         [f"0 W {a:#x} 1" for a in others[1:]] + \
         [f"0 R {A:#x} 0", "2000000 S"]
r = run_script("t313_reorder", script, max_outstanding=32, eager=True)
wr_b = [x for x in r.cmds if x.kind == "WR" and x.paddr == B]
rd_a = [x for x in r.cmds if x.kind == "RD" and x.paddr == A]
sent_a = r.requests[-1][3]
c.check(len(wr_b) == 1 and len(rd_a) == 2,
        "T3.13: one fill of B, two RDs of A (setup and measured)")
if len(wr_b) == 1 and len(rd_a) == 2:
    wb, ra = wr_b[0], rd_a[1]
    c.check(sent_a < wb.tick,
            f"T3.13: RD of A sent at {sent_a / NS:.3f} ns, before B's fill "
            f"reached the controller ({wb.tick / NS:.3f} ns)")
    c.check(wb.at < ra.at and r.cmds.index(wb) < r.cmds.index(ra),
            f"T3.13: the controller issued B's fill (at {wb.at / NS:.3f} ns)"
            f" before A's RD (at {ra.at / NS:.3f} ns)")
    c.check(wb.result == "clean" and wb.victim and
            wb.victim[0] == m.map(ra.line).tag,
            "T3.13: B's fill evicted A (the only clean line)")
    c.check(ra.result == "miss" and r.errors == 0,
            f"T3.13: A's RD follows the issue order: {ra.result}, data "
            f"{'right' if r.errors == 0 else 'WRONG'}")
n, bad = check(r.cmds)
c.check(not bad, f"T3.13: trace checker, {n} commands, {len(bad)} "
        "mismatches")

# --- T3.14 ------------------------------------------------------------------
# 20 reads of other lines of the same pseudo-channel first: the
# controller stays in read mode, so the WR of X waits in its write queue
X = line_in(m, 2, 1, 3, 2, 900, 3)
busy = [line_in(m, 2, 1, bg, bank, 950 + k, 0)
        for k in range(5) for bg in range(4) for bank in range(1)]
r = run_script("t314_raw", [f"0 W {X:#x} 0x11", "0 S", "2000000 S"] +
               [f"0 R {a:#x} 0" for a in busy] +
               [f"0 W {X:#x} 0x22", f"0 R {X:#x} 0x22", "2000000 S"],
               max_outstanding=32)
wr = [x for x in r.cmds if x.kind == "WR" and x.paddr == X][-1]
rd = [x for x in r.cmds if x.kind == "RD" and x.paddr == X][-1]
req = [(t, text) for t, _, text in r.mgr
       if text.startswith("mgr req ReadReq") and f"{X:#x}" in text][-1]
c.check("(line busy)" in req[1] and req[0] < wr.at,
        f"T3.14: the read arrived at {req[0] / NS:.3f} ns, before the WR "
        f"issued ({wr.at / NS:.3f} ns), and waited (line busy)")
c.check(rd.at > wr.at and rd.result == "hit",
        "T3.14: its RD issued after the WR and hit")
c.check(r.errors == 0, "T3.14: the read returned the NEW data (0x22)")
c.check(r.ctrl_stat("urgentWriteSwitches") > 0,
        "T3.14: the waiting read made the queued WR urgent (default "
        "write-drain policy, A3.12)")

# --- T3.15 ------------------------------------------------------------------
_B = re.compile(r"^\s*(\d+): system\.memory\.loc_mem_ctrls(\d+)\.dram(_2)?"
                r": burst (\w+) at (\d+) line (0x[0-9a-f]+|0) first (\d)")
# random write-heavy stress (as t38_vb_stress.py), eager writes so that
# every RD/WR sent has issued when the run ends
import random
rng = random.Random(11)
lines15 = [line_in(m, 0, pc, bg, 0, 500, t) for pc in range(2)
           for bg in range(4) for t in range(32)]
value = {}
script = []
for _ in range(3000):
    a = rng.choice(lines15)
    if rng.random() < 0.75:
        value[a] = rng.randrange(1, 256)
        script.append(f"0 W {a:#x} {value[a]:#x}")
    else:
        script.append(f"0 R {a:#x} {value.get(a, 0):#x}")
script.append("20000000 S")
r = run_script("t315_stress", script, max_outstanding=32,
               flags="NDC,NDCBurst", eager=True)
run = r.outdir
if True:
    decisions = sum(1 for x in r.cmds if x.kind in ("RD", "WR"))
    sent = r.mgr_stat("locRDs") + r.mgr_stat("locWRs")
    c.check(decisions == sent,
            f"T3.15: {decisions} RD/WR decisions in the trace = {int(sent)}"
            " RD/WR commands sent (one tag compare each)")
    bursts = collections.defaultdict(list)      # (ch, pc) -> bursts
    for line in open(run + "/ndc.trace"):
        mm = _B.match(line)
        if mm:
            bursts[(int(mm.group(2)), 1 if mm.group(3) else 0)].append(
                (mm.group(4), int(mm.group(6), 16), mm.group(7) == "1"))
    per_cmd = collections.Counter()
    split = 0
    for seq in bursts.values():
        open_ = {}                  # (kind, line) -> position of 1st burst
        for i, (kind, line, first) in enumerate(seq):
            key = (kind, line)
            if first:
                open_[key] = i
                per_cmd[key] += 1
            else:
                j = open_.pop(key)
                split += (i - j) > 1
    two = sum(1 for seq in bursts.values() for b in seq if b[2]) * 2 == \
        sum(len(seq) for seq in bursts.values())
    c.check(two, "T3.15: every command has exactly two bursts, the first "
            "one decides")
    c.check(split > 0 and r.errors == 0,
            f"T3.15: {split} accesses had another command's burst between "
            "their two halves; all data right")
c.done()
