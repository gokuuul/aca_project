#!/usr/bin/env python3
"""A6: bit flips in the stored TADs change what the Alloy Cache does
(Alloy plan steps 9-10; the fault-injection path of the RowPress study).

Each case uses its own set. A line is put in the cache (setup), a bit of
its TAD is flipped at 10 us through AlloyDRAMInterface::flipBit (the
alloy_flips parameter), and from 20 us requests show the consequence:

  V 1 -> 0 on a dirty line ....... the line is gone: a read misses and
                                   returns main memory's old data (lost
                                   write)
  tag bit, 0 -> 1 ................ a false hit: a read of another line of
                                   the set returns this line's data
  both tag bits (tag 0 -> 3) ..... the dirty victim names no line: not
                                   written back (lostVictims), its write is
                                   lost
  D 1 -> 0 ....................... the dirty line is evicted as clean: no
                                   write-back, its write is lost
  D 0 -> 1 plus a data bit ....... a clean line is evicted as dirty: its
                                   corrupted data is written back, main
                                   memory now holds it
  data bit of a clean line ....... a read hit returns the flipped data

Usage: ndc_tests/a6_flips.py
"""

from alloy_harness import M, Checks, aline, alloy_run, flip_spec

c = Checks("A6 bit flips in stored TADs (Alloy)")
CH = 1
T_FLIP = 10_000_000                     # 10 us
WAIT = "20000000"                       # then 20 us after the setup
V, D = M.tag_bits, M.tag_bits + 1       # bit numbers in the tag word
DATA0 = 64                              # bit 0 of the line's byte 0


def set_of(n):
    return 14 * (2000 + 10 * n) + 3     # slot 3 of row id 2000 + 10 n


cases = {}                              # name -> set
for n, name in enumerate(["V", "tag", "tag3", "D10", "D01", "data"]):
    cases[name] = set_of(n)


def L(name, tag):
    return f"{aline(CH, cases[name], tag):#x}"


setup = [f"0 W {L('V', 0)} 7",         # dirty lines
         f"0 W {L('tag', 0)} 5",
         f"0 W {L('tag3', 0)} 6",
         f"0 W {L('D10', 0)} 7",
         f"0 R {L('D01', 0)} 0",        # clean lines (main memory: 0)
         f"0 R {L('data', 0)} 0",
         "0 S"]
flips = [flip_spec(CH, cases["V"], V, T_FLIP),
         flip_spec(CH, cases["tag"], 0, T_FLIP),
         flip_spec(CH, cases["tag3"], 0, T_FLIP),
         flip_spec(CH, cases["tag3"], 1, T_FLIP),
         flip_spec(CH, cases["D10"], D, T_FLIP),
         flip_spec(CH, cases["D01"], D, T_FLIP),
         flip_spec(CH, cases["D01"], DATA0, T_FLIP),
         flip_spec(CH, cases["data"], DATA0, T_FLIP)]
# (script line, expected byte, the check should pass?)
after = [
    (f"R {L('V', 0)} 0", True),         # V: write lost, memory's 0
    (f"R {L('tag', 1)} 5", True),       # tag: false hit, line 0's data
    (f"R {L('tag3', 1)} 0", True),      # tag 3: evicts, victim lost
    (f"R {L('tag3', 0)} 0", True),      # ... and its write with it
    (f"R {L('D10', 1)} 0", True),       # D 1->0: evicted clean
    (f"R {L('D10', 0)} 0", True),       # ... its write is lost
    (f"R {L('D01', 1)} 0", True),       # D 0->1: evicted dirty
    (f"R {L('D01', 0)} 0", False),      # ... memory now corrupted
    (f"R {L('data', 0)} 0", False),     # data flip: corrupted hit
]
script = setup + [f"{WAIT} {after[0][0]}"] + \
    [f"0 {line}" for line, _ in after[1:]] + ["0 S"]
r = alloy_run("a6_flips", script, flips=flips, eager=True)

c.check(len(r.flips) == len(flips) and r.dstat("flips") == len(flips),
        f"{len(r.flips)} flips in the trace, all at "
        f"{sorted({int(f[3]) for f in r.flips})} ps")
fields = sorted(f[7] for f in r.flips)
c.check(fields == sorted(["V", "TagLive", "TagLive", "TagLive", "D", "D",
                          "Data", "Data"]),
        f"fields of the flipped bits: {fields}")
c.check(all(q[5] for q in r.requests[:6]), "setup reads and writes")

res = r.requests[6:]
names = ["V 1->0: dirty line gone, write lost",
         "tag bit: false hit returns another line's data",
         "tag -> 3: evicting the dirty victim",
         "tag -> 3: victim's write lost",
         "D 1->0: dirty line evicted as clean",
         "D 1->0: its write lost",
         "D 0->1: clean line evicted as dirty",
         "D 0->1: corrupted line written to main memory",
         "data bit: read hit returns the flipped data"]
for (line, want), got, name in zip(after, res, names):
    c.check(got[5] == want, f"{name} (read check "
            f"{'passed' if got[5] else 'failed'})")

# the false hit: no far read for line tag 1 of the 'tag' set
far_rd = {a for _, a in r.far("RD")}
c.check(aline(CH, cases["tag"], 1) not in far_rd,
        "false hit: the read was answered from the cache (no far read)")
c.check(r.mstat("lostVictims") == 1,
        f"lostVictims = {r.mstat('lostVictims'):.0f} (the tag-3 victim)")
far_wr = {a for _, a in r.far("WR")}
c.check(aline(CH, cases["D10"], 0) not in far_wr and
        aline(CH, cases["D01"], 0) in far_wr,
        "write-backs: none for the D 1->0 line, one for the D 0->1 line")
c.done()
