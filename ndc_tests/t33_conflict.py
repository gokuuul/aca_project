"""T3.3 Set conflict and T3.4 replacement priority, through the whole
system (NDC_TASK Sec. 8). The device-level versions are GTests
(src/mem/ndc_device.test.cc).

T3.3: 17 lines with the same set and different tags. 16 fit; the 17th
evicts exactly one. All clean: no RES. All dirty: exactly one RES and one
far write (of the evicted line), and every line reads back its data.

T3.4: a set with a known mix: the victim always comes from the best
non-empty class (invalid, then clean, then dirty); the trace checker
verifies the chosen way is in that class.

Command counts: runs with ndc_eager_writes (A3.12), since with the default
write-drain policy a WR that nothing waits for may still be queued when
the run ends; the counts do not depend on when such a WR issues. The
default policy is covered by MemTest, T3.10, T3.8/T3.16 and T3.14."""

from ndc_check_trace import check
from ndc_harness import Checks, NDCMap, line_in, run_script

m = NDCMap()
c = Checks("T3.3 set conflict / T3.4 replacement priority")

# --- T3.3 clean: read 17 lines of one set -------------------------------
A = [line_in(m, 0, 0, 1, 2, 100, t) for t in range(17)]
r = run_script("t33_clean", [f"0 R {a:#x} 0" for a in A], eager=True)
fills = [x.result for x in r.cmds if x.kind == "WR"]
c.check(r.errors == 0, "clean: data")
c.check(fills == ["invalid"] * 16 + ["clean"],
        f"clean: 16 fills into invalid ways, the 17th evicts one clean "
        f"line ({fills.count('clean')} evictions)")
c.check(r.dev_stat("resIssued") == 0 and not r.far("WR"),
        "clean: no RES, no far write")

# --- T3.3 dirty: write 17 lines, then read them back -------------------
B = [line_in(m, 0, 0, 2, 1, 200, t) for t in range(17)]
script = [f"0 W {a:#x} {0x10 + t:#x}" for t, a in enumerate(B)] + \
         ["0 S", "1000000 S"] + \
         [f"0 R {a:#x} {0x10 + t:#x}" for t, a in enumerate(B)]
r = run_script("t33_dirty", script, eager=True)
read_start = min(q[3] for q in r.requests if q[1] == "R")
wr = [x for x in r.cmds if x.kind == "WR" and x.tick < read_start]
res = [x for x in r.cmds if x.kind == "RES" and x.tick < read_start]
farw = [a for t, a in r.far("WR") if t < read_start]
c.check([x.result for x in wr] == ["invalid"] * 16 + ["dirty"],
        "dirty: 16 writes into invalid ways, the 17th evicts one dirty "
        "line")
victim = wr[-1].victim
c.check(len(res) == 1 and len(farw) == 1,
        f"dirty: exactly one RES ({len(res)}) and one far write "
        f"({len(farw)})")
c.check(bool(victim) and res and farw and
        res[0].tag == victim[0] and farw[0] == B[victim[0]],
        "dirty: the RES and the far write carry the evicted line")
c.check(r.errors == 0, "dirty: all 17 lines read back their data")

# --- T3.4 replacement priority ------------------------------------------
C = [line_in(m, 1, 1, 3, 0, 300, t) for t in range(21)]
script = []
script += [f"0 W {C[t]:#x} {t + 1}" for t in range(0, 4)]      # dirty
script += [f"0 R {C[t]:#x} 0" for t in range(4, 8)]            # clean
script += [f"0 W {C[t]:#x} {t + 1}" for t in range(8, 16)]     # dirty
script += [f"0 W {C[t]:#x} {t + 1}" for t in range(16, 21)]    # evict
r = run_script("t34_priority", script, eager=True)
seq = [x.result for x in r.cmds if x.kind == "WR"]
exp = ["invalid"] * 16 + ["clean"] * 4 + ["dirty"]
c.check(seq == exp, "priority: 16 x invalid, then the 4 clean lines, "
        "then a dirty one")
n, bad = check(r.cmds)
c.check(not bad, f"priority: trace checker, {n} commands, {len(bad)} "
        "mismatches (chosen way inside its class)")
c.done()
