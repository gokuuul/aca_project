"""T3.2 Page test (NDC_TASK Sec. 8): read N different 4 KiB pages twice.
Pass 1: all misses. Pass 2: all hits. Zero evictions. Each page fills
exactly 4 sets (2 pseudo-channels x 2 bank groups) with 16 lines each."""

import collections

from ndc_harness import Checks, run_script

PAGES = 8
BASE = 0x04000000

c = Checks("T3.2 page test")
addrs = [BASE + p * 4096 + i * 64 for p in range(PAGES) for i in range(64)]
n = len(addrs)
script = [f"0 R {a:#x} 0" for a in addrs] + ["0 S"] + \
         [f"0 R {a:#x} 0" for a in addrs]
r = run_script("t32_page", script, max_outstanding=16)

rds = [x for x in r.cmds if x.kind == "RD"]
wrs = [x for x in r.cmds if x.kind == "WR"]
c.check(r.errors == 0, f"data: {r.errors} read errors")
c.check(len(rds) == 2 * n, f"{len(rds)} RD commands (expected {2 * n})")
c.check(all(x.result == "miss" for x in rds[:n]),
        "pass 1: every RD misses")
c.check(all(x.result == "hit" for x in rds[n:]), "pass 2: every RD hits")
c.check(len(wrs) == n and all(x.result == "invalid" for x in wrs),
        f"{len(wrs)} fills, all into invalid ways")
c.check(r.dev_stat("wrMissClean") + r.dev_stat("wrMissDirty") == 0,
        "zero evictions")
c.check(r.dev_stat("resIssued") == 0 and not r.far("WR"),
        "no RES, no far write")
c.check(len(r.far("RD")) == n, f"{len(r.far('RD'))} far reads")

sets = collections.defaultdict(lambda: collections.defaultdict(set))
for x in rds[:n]:
    sets[x.paddr // 4096][(x.ch, x.pc, x.set)].add(x.paddr)
ok = all(len(s) == 4 and all(len(v) == 16 for v in s.values())
         for s in sets.values())
c.check(ok and len(sets) == PAGES,
        "each page: exactly 4 sets of 16 lines")
c.done()
