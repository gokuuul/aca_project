#!/usr/bin/env python3
"""A3: Alloy Cache commands per request type (Alloy plan step 10).

Each measured request runs alone (2 us of quiet before it, the requests
before it finished, every command until the next request belongs to it).
Expected, from the Alloy flow (Qureshi and Loh Sec. 4.1, serial access;
TAD = tag word + line, read on every access):

    read hit ............................ RD hit
    read miss, victim invalid or clean .. RD miss, far RD, WR (fill)
    read miss, victim dirty ............. RD miss, far RD, WR, far WR
    write hit ........................... RD hit, WR
    write miss, victim invalid or clean . RD miss, WR
    write miss, victim dirty ............ RD miss, WR, far WR
    partial write miss .................. RD miss, far RD, WR
    partial write hit ................... RD hit, WR

which is the ISPASS'23 Table II count of DRAM accesses per request:
read hit 1, read miss 3 (+1 dirty), write hit 2, write miss 2 (+1 dirty).
Then reads check the data: written lines, dirty victims read back from
main memory, clean lines.

Usage: ndc_tests/a3_counts.py
"""

import collections

from alloy_harness import Checks, aline, alloy_run

c = Checks("A3 commands per request type (Alloy)")
CH = 2
GAP = "2000000"                 # 2 us of quiet before a measured request


def s(n):
    """Line of set 14 * (100 + 10 n) (slot 0 of row id 100 + 10 n),
    tag t: a different row, bank and set for each case."""
    return lambda t: aline(CH, 14 * (100 + 10 * n), t)


A, B, C, D, E, F, G, H, P, Q = (s(n) for n in range(10))
setup, measured = [], []        # measured: (name, script line, expected)


def measure(name, line, exp):
    measured.append((name, line, exp))


setup += [f"0 R {A(0):#x} 0"]
measure("read hit", f"R {A(0):#x} 0", {"RD:hit": 1})
measure("read miss, invalid", f"R {B(0):#x} 0",
        {"RD:miss": 1, "farRD": 1, "WR": 1})
setup += [f"0 R {C(0):#x} 0"]
measure("read miss, clean", f"R {C(1):#x} 0",
        {"RD:miss": 1, "farRD": 1, "WR": 1})
setup += [f"0 W {D(0):#x} 7"]
measure("read miss, dirty", f"R {D(1):#x} 0",
        {"RD:miss": 1, "farRD": 1, "WR": 1, "farWR": 1})
measure("write hit", f"W {A(0):#x} 9", {"RD:hit": 1, "WR": 1})
measure("write miss, invalid", f"W {E(0):#x} 9", {"RD:miss": 1, "WR": 1})
setup += [f"0 R {F(0):#x} 0"]
measure("write miss, clean", f"W {F(1):#x} 9", {"RD:miss": 1, "WR": 1})
setup += [f"0 W {G(0):#x} 7"]
measure("write miss, dirty", f"W {G(1):#x} 9",
        {"RD:miss": 1, "WR": 1, "farWR": 1})
measure("partial write miss", f"w {H(0) + 8:#x} 8 5",
        {"RD:miss": 1, "farRD": 1, "WR": 1})
setup += [f"0 R {P(0):#x} 0"]
measure("partial write hit", f"w {P(0) + 8:#x} 8 5", {"RD:hit": 1, "WR": 1})

# data: the last write of each line wins, dirty victims came back from
# main memory, a fill is clean
checks = [f"0 R {A(0):#x} 9", f"0 R {D(0):#x} 7", f"0 R {G(0):#x} 7",
          f"0 R {G(1):#x} 9", f"0 R {F(1):#x} 9", f"0 R {E(0):#x} 9",
          f"0 R {C(1):#x} 0"]
script = setup + ["0 S"] + [f"{GAP} {line}" for _, line, _ in measured] + \
    ["0 S", f"{GAP} S"] + checks + ["0 S"]
r = alloy_run("a3_counts", script, eager=True)
c.check(r.errors == 0 and all(q[5] for q in r.requests),
        f"data: {r.errors} errors in {len(r.requests)} requests")

starts = [q[3] for q in r.requests][len(setup):len(setup) + len(measured)]
ends = starts[1:] + [r.requests[len(setup) + len(measured)][3]]
total = collections.Counter()
for (name, _, exp), t0, t1 in zip(measured, starts, ends):
    got = collections.Counter()
    for x in r.cmds:
        if t0 <= x.tick < t1:
            got["WR" if x.kind == "WR" else f"RD:{x.result}"] += 1
    got["farRD"] = sum(1 for t, _ in r.far("RD") if t0 <= t < t1)
    got["farWR"] = sum(1 for t, _ in r.far("WR") if t0 <= t < t1)
    got = {k: v for k, v in got.items() if v}
    c.check(got == exp, f"{name:20s} {dict(sorted(got.items()))}")

# every TAD command is one 96 B window: 3 bursts of 32 B
n = len(r.cmds)
c.check(r.dstat("tadBursts") == 3 * n and
        r.intf_stat("dramBytesRead") + r.intf_stat("dramBytesWritten")
        == 96 * n,
        f"{n} TAD commands = {r.dstat('tadBursts'):.0f} bursts, "
        f"{r.intf_stat('dramBytesRead') + r.intf_stat('dramBytesWritten'):.0f}"
        " HBM bytes (3 x 32 B each)")
c.done()
