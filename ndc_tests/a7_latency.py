#!/usr/bin/env python3
"""A7: Alloy Cache unloaded latency (Alloy plan step 10).

1. The same script on Alloy and on the baseline (direct-mapped, a plain
   64 B HBM read per hit): read X (miss and fill); read 20 other lines;
   after the first refresh (3.9 us, all banks closed) read X again: a hit.
   Alloy writes every queued WR when idle (eager writes, A3.12): with
   gem5's write-drain policy X's own fill would still sit in the write
   queue and keep X's set busy. Each hit latency must equal the sum of its
   parts exactly: manager and controller static latencies (2 x (10 +
   10) ns), the row (tRCD for a closed bank, tRP + tRCD if another row is
   open), the bursts before the last one (Alloy: 3 per TAD, 2 tCCD_L;
   baseline: 2 per line, 1 tCCD_L; Alloy Sec. 4.3: one more burst), CL and
   tBURST, plus one 1 ps cycle of the 1 THz tester/crossbar clock (the
   same in both). (The baseline drains its fills lazily, so another row of X's
   bank is open again when X is read: it pays tRP as well. The two runs'
   difference is therefore not the burst alone; each sum is checked.)
2. In the Alloy trace of serialized requests:
   - every TAD burst comes tCCD_L after the previous one of its command;
   - every RD response (hit or miss: the TAD streams out either way)
     reaches the manager 2 tCCD_L + CL + tBURST after the RD's first
     burst, plus the controller's static latency (10 + 10 ns);
   - every WR response reaches it when the WR's last burst issues
     (2 tCCD_L after its first) plus the static latency.

Usage: ndc_tests/a7_latency.py
"""

import re

from alloy_harness import NS, Checks, alloy_run, run_script

c = Checks("A7 latency (Alloy)")
TCCD_L, CL, TBURST = 2500, 7500, 1250  # ps, HBM3_6400_1x32
TRCD = TRP = 7500
STATIC = 20 * NS                        # HBM controller frontend + backend
RD_RESP = 2 * TCCD_L + CL + TBURST + STATIC
WR_RESP = 2 * TCCD_L + STATIC

X = 0x0c000000
others = [0x0d000000 + i * 0x10000 for i in range(20)]
script = [f"0 R {X:#x} 0", "0 S"] + [f"0 R {a:#x} 0" for a in others] + \
    ["0 S", f"{3000 * NS} R {X:#x} 0", "0 S"]
lat = {}
for mem in ("alloy", "baseline"):
    # 1 THz tester/crossbar clock: no clock-edge rounding in the ticks
    if mem == "alloy":
        # eager writes (A3.12): otherwise X's own fill would still wait in
        # the write queue (nothing needs it) and keep X's set busy
        r = alloy_run("a7_alloy", script, flags="Alloy,AlloyBurst",
                      extra=["--clock", "1THz"], eager=True)
        al = r
    else:
        r = run_script("a7_baseline", script, memory="baseline",
                       trace=False, extra=["--clock", "1THz"])
    c.check(r.errors == 0, f"{mem}: data")
    last = r.requests[-1]
    c.check(3900 * NS + 260 * NS < last[3] < 7800 * NS,
            f"{mem}: measured read at {last[3] / NS} ns, between the first "
            "and second refresh")
    lat[mem] = last[4] - last[3]
c.check(al.cmds[-1].kind == "RD" and al.cmds[-1].result == "hit" and
        not al.cmds[-1].rowhit,
        "Alloy: the measured read is a TAD hit to a closed bank")
MGR = 2 * 10 * NS                       # manager frontend + backend
CLK = 1                                 # one 1 THz tester/crossbar cycle
exp_alloy = CLK + MGR + STATIC + TRCD + 2 * TCCD_L + CL + TBURST
exp_base_closed = CLK + MGR + STATIC + TRCD + 1 * TCCD_L + CL + TBURST
c.check(lat["alloy"] == exp_alloy,
        f"Alloy closed-bank read hit {lat['alloy'] / NS} ns = "
        f"{exp_alloy / NS} ns (1 ps clock + static {(MGR + STATIC) / NS} + "
        f"tRCD + 2 tCCD_L + CL + tBURST)")
c.check(lat["baseline"] == exp_base_closed + TRP,
        f"baseline read hit {lat['baseline'] / NS} ns = "
        f"{(exp_base_closed + TRP) / NS} ns (static + tRP + tRCD + tCCD_L + "
        f"CL + tBURST: another row of the bank was open)")
gap = (exp_alloy - exp_base_closed) / NS
c.check(exp_alloy - exp_base_closed == TCCD_L,
        f"same row state: Alloy - baseline = {gap} ns, one more burst in "
        f"the bank group")

# bursts: "<tick>: ...: burst RD at <t> set <s> burst <n> first <f>"
bursts = {}
rx = re.compile(r"burst (RD|WR) at (\d+) set (\d+) burst (\d+) first")
for line in open(f"{al.outdir}/ndc.trace"):
    m = rx.search(line)
    if m:
        bursts.setdefault((m.group(1), int(m.group(3))), []).append(
            int(m.group(2)))
spaced = [b for b in bursts.values()
          if len(b) % 3 == 0 and all(
              b[i + 1] - b[i] == TCCD_L for i in range(0, len(b), 3)
              for i in (i, i + 1))]
c.check(len(spaced) == len(bursts),
        f"TAD bursts tCCD_L apart: {len(spaced)}/{len(bursts)} commands")

resp = [text for _, _, text in al.mgr if text.startswith("mgr resp")]
issue_at = {}
for x in al.cmds:
    issue_at.setdefault((x.kind, x.at), x)
n_rd = ok_rd = n_wr = ok_wr = 0
for t, _, text in al.mgr:
    if not text.startswith("mgr resp"):
        continue
    p = text.split()
    issued = int(p[6])
    if p[2] == "RD":
        n_rd += 1
        ok_rd += t - issued == RD_RESP
    else:
        n_wr += 1
        ok_wr += t - issued == WR_RESP
c.check(n_rd > 0 and ok_rd == n_rd,
        f"RD (hit and miss): {ok_rd}/{n_rd} responses at the first burst + "
        f"{RD_RESP / NS} ns (2 tCCD_L + CL + tBURST + {STATIC / NS} ns)")
c.check(n_wr > 0 and ok_wr == n_wr,
        f"WR: {ok_wr}/{n_wr} responses at the first burst + "
        f"{WR_RESP / NS} ns (2 tCCD_L + {STATIC / NS} ns)")
c.done()
