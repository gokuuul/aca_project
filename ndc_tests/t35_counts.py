"""T3.5 Commands per request type (NDC_TASK Sec. 8):

    read hit ............................. RD 1 (data returned)
    read hit in victim buffer ............ RD 1 (data from VB)
    read miss, victim invalid or clean ... RD 1 (no data), far RD 1, WR 1
    read miss, victim dirty .............. RD 1, far RD 1, WR 1, RES 1,
                                           far WR 1
    write hit ............................ WR 1
    write miss, victim invalid or clean .. WR 1
    write miss, victim dirty ............. WR 1, RES 1, far WR 1

Each measured request runs alone (the requests before it have finished,
and every command until the next request belongs to it). A victim-buffer
hit cannot be forced with a script (the RES is created 8.125 ns after its
WR and goes first in read mode, a write-to-read turnaround is longer), so
that row is checked on every VB hit of a MemTest run with the NDC trace
(ndc_runs/p3/mt_trace16, made by t310_trace_check.py).

Command counts: runs with ndc_eager_writes (A3.12), since with the default
write-drain policy a WR that nothing waits for may still be queued when
the run ends; the counts do not depend on when such a WR issues. The
default policy is covered by MemTest, T3.10, T3.8/T3.16 and T3.14."""

import collections
import os

from ndc_harness import OUT, Checks, NDCMap, Run, line_in, run_script

m = NDCMap()
c = Checks("T3.5 commands per request type")


def s(bg, bank, row, t):
    return line_in(m, 2, 0, bg, bank, row, t)


GAP = "2000000"                 # 2 us of quiet before a measured request
setup, measured = [], []        # measured: (name, script line, expected)


def measure(name, line, exp):
    measured.append((name, line, exp))


# read hit: line filled first
setup += [f"0 R {s(0, 0, 10, 0):#x} 0"]
measure("read hit", f"R {s(0, 0, 10, 0):#x} 0", {"RD:hit": 1})
# read miss, invalid victim: an empty set
measure("read miss, invalid", f"R {s(0, 1, 11, 0):#x} 0",
        {"RD:miss": 1, "farRD": 1, "WR:invalid": 1})
# read miss, clean victim: a set full of clean lines
setup += [f"0 R {s(0, 2, 12, t):#x} 0" for t in range(16)]
measure("read miss, clean", f"R {s(0, 2, 12, 16):#x} 0",
        {"RD:miss": 1, "farRD": 1, "WR:clean": 1})
# read miss, dirty victim: a set full of dirty lines
setup += [f"0 W {s(0, 3, 13, t):#x} 7" for t in range(16)]
measure("read miss, dirty", f"R {s(0, 3, 13, 16):#x} 0",
        {"RD:miss": 1, "farRD": 1, "WR:dirty": 1, "RES": 1, "farWR": 1})
# write hit
measure("write hit", f"W {s(0, 0, 10, 0):#x} 9", {"WR:wrhit": 1})
# write miss, invalid victim
measure("write miss, invalid", f"W {s(1, 0, 14, 0):#x} 9",
        {"WR:invalid": 1})
# write miss, clean victim
setup += [f"0 R {s(1, 1, 15, t):#x} 0" for t in range(16)]
measure("write miss, clean", f"W {s(1, 1, 15, 16):#x} 9",
        {"WR:clean": 1})
# write miss, dirty victim
setup += [f"0 W {s(1, 2, 16, t):#x} 7" for t in range(16)]
measure("write miss, dirty", f"W {s(1, 2, 16, 16):#x} 9",
        {"WR:dirty": 1, "RES": 1, "farWR": 1})

script = setup + ["0 S"] + [f"{GAP} {line}" for _, line, _ in measured] + \
         ["0 S", f"{GAP} S"]
r = run_script("t35_counts", script, eager=True)
c.check(r.errors == 0, "data")

starts = [q[3] for q in r.requests][len(setup):]
ends = starts[1:] + [float("inf")]
for (name, _, exp), t0, t1 in zip(measured, starts, ends):
    got = collections.Counter()
    for x in r.cmds:
        if t0 <= x.tick < t1:
            got[x.kind if x.kind == "RES" else f"{x.kind}:{x.result}"] += 1
    got["farRD"] = sum(1 for t, _ in r.far("RD") if t0 <= t < t1)
    got["farWR"] = sum(1 for t, _ in r.far("WR") if t0 <= t < t1)
    got = {k: v for k, v in got.items() if v}
    c.check(got == exp, f"{name:22s} {dict(sorted(got.items()))}")

# read hit in the victim buffer, from a MemTest trace
trace = os.path.join(os.path.dirname(OUT), "mt_trace16_v2", "ndc.trace")
if not os.path.exists(trace):
    c.check(False, f"VB hits: {trace} missing (run t310_trace_check.py)")
else:
    from ndc_check_trace import load
    vbhits = [x for x in load(trace) if x.result == "vbhit"]
    # per manager line: events in order; after a VB-hit response the
    # request must finish without a far read
    events = collections.defaultdict(list)
    import re
    rx = re.compile(r"^\s*(\d+): system\.memory\.managers(\d+): (.*)$")
    for line in open(trace):
        mm = rx.match(line)
        if not mm:
            continue
        text = mm.group(3)
        p = text.split()
        if text.startswith("mgr req"):
            events[int(p[4], 16) & ~63].append("req")
        elif text.startswith("mgr resp RD"):
            events[int(p[4], 16)].append("vb" if "VB hit" in text else "rd")
        elif text.startswith("far RD"):
            events[int(p[3], 16)].append("far")
    bad = 0
    total = 0
    for ev in events.values():
        for i, e in enumerate(ev):
            if e == "vb":
                total += 1
                nxt = ev[i + 1] if i + 1 < len(ev) else "req"
                bad += nxt == "far"
    c.check(total == len(vbhits) and total > 0 and bad == 0,
            f"read hit in VB: {total} VB hits in the MemTest trace, each "
            f"RD 1 and no far read ({bad} with a far read)")
c.done()
