"""T3.10 trace checker: a Python reference model of the NDC device (same
mapping, same rules, written from NDC_TASK Sec. 4.2 / 7.2) replays the NDC
trace in issue order and checks every decision.

Per pseudo-channel it keeps every set's ways (tag, dirty) and one victim
buffer (FIFO) per bank group:
  RD   hit if the tag is in the set (that way), else VB hit if the line is
       in the bank group's victim buffer, else miss.
  WR   hit: the tag's way, D = old D or new D. Miss: the victim comes from
       the first non-empty class (invalid, clean, dirty); the chosen way
       must be in it (the pick inside the class is random). A dirty victim
       goes to the victim buffer.
  RES  takes the oldest entry of the bank group's victim buffer.
The victim tag and the victim buffer occupancy printed in the trace are
checked as well.

Usage: python3 ndc_check_trace.py <trace> [--ways 16]
"""

import argparse
import collections
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ndc_harness import _CMD, Cmd  # noqa: E402


class Device:
    def __init__(self, ways):
        self.ways = ways
        self.sets = {}                              # set -> [None|(tag,d)]
        self.vb = collections.defaultdict(collections.deque)  # bg -> FIFO

    def ways_of(self, s):
        return self.sets.setdefault(s, [None] * self.ways)


def check(cmds, ways=16, max_report=20):
    """Replay the commands; return (number checked, list of mismatches)."""
    devs = {}
    bad = []

    def fail(c, why):
        bad.append(f"{c}: {why}")

    for c in cmds:
        d = devs.setdefault((c.ch, c.pc), Device(ways))
        w = d.ways_of(c.set)
        vb = d.vb[c.bg]
        if c.kind == "RD":
            hit = [i for i, x in enumerate(w) if x and x[0] == c.tag]
            if hit:
                exp, exp_way = "hit", hit[0]
            elif any(s == c.set and t == c.tag for s, t, _ in vb):
                exp, exp_way = "vbhit", -1
            else:
                exp, exp_way = "miss", -1
            if c.result != exp or (exp == "hit" and c.way != exp_way):
                fail(c, f"expected {exp} way {exp_way}")
        elif c.kind == "WR":
            hit = [i for i, x in enumerate(w) if x and x[0] == c.tag]
            if hit:
                if c.result != "wrhit" or c.way != hit[0]:
                    fail(c, f"expected wrhit way {hit[0]}")
                w[hit[0]] = (c.tag, w[hit[0]][1] or c.dirty)
            else:
                inv = [i for i, x in enumerate(w) if x is None]
                cln = [i for i, x in enumerate(w) if x and not x[1]]
                drt = [i for i, x in enumerate(w) if x and x[1]]
                exp, cls = (("invalid", inv) if inv else
                            ("clean", cln) if cln else ("dirty", drt))
                if c.result != exp:
                    fail(c, f"expected {exp} eviction")
                elif c.way not in cls:
                    fail(c, f"way {c.way} not in the {exp} class {cls}")
                else:
                    old = w[c.way]
                    if exp != "invalid":
                        if not c.victim or c.victim[0] != old[0]:
                            fail(c, f"victim tag {c.victim} != {old[0]:#x}")
                    if exp == "dirty":
                        vb.append((c.set, old[0], c.tick))
                w[c.way] = (c.tag, bool(c.dirty))
            if c.vb != len(vb):
                fail(c, f"victim buffer occupancy {c.vb} != {len(vb)}")
        elif c.kind == "RES":
            if not vb:
                fail(c, "RES with an empty victim buffer")
            else:
                s, t, _ = vb.popleft()
                if (s, t) != (c.set, c.tag):
                    fail(c, f"rescued set {c.set} tag {c.tag:#x}, expected "
                            f"set {s} tag {t:#x}")
            if c.vb != len(vb):
                fail(c, f"victim buffer occupancy {c.vb} != {len(vb)}")
        if len(bad) > max_report:
            break
    return len(cmds), bad


def load(path):
    cmds = []
    for line in open(path):
        m = _CMD.match(line)
        if m:
            cmds.append(Cmd(m))
    return cmds


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("trace")
    ap.add_argument("--ways", type=int, default=16)
    a = ap.parse_args()
    n, bad = check(load(a.trace), a.ways)
    for b in bad:
        print("MISMATCH", b)
    print(f"checked {n} commands, {len(bad)} mismatches: "
          f"{'PASS' if not bad else 'FAIL'}")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
