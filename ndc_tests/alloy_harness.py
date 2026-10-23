"""Shared helpers for the Alloy Cache tests (Alloy plan step 10): run an
NDCScriptTester script through the Alloy memory (configs/ndc/
ndc_script.py --memory alloy) and parse its log, stats.txt and the Alloy
debug trace. Built on ndc_harness (the same tester, log and manager trace
lines)."""

import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
# Alloy test output goes to ndc_runs/alloy unless NDC_TEST_OUT says
# otherwise (set before ndc_harness reads it)
os.environ.setdefault("NDC_TEST_OUT", os.path.join(
    os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
    "ndc_runs", "alloy"))
from alloy_model import LINE, TAD, AlloyMap  # noqa: E402
from ndc_harness import (  # noqa: E402,F401
    GEM5,
    NS,
    OUT,
    ROOT,
    Checks,
    Run,
    local,
    phys,
    run_script,
)

M = AlloyMap()

# Alloy trace, TAD commands at their DRAM issue (alloy_dram_interface.cc)
_CMD = re.compile(
    r"^\s*(\d+): system\.memory\.loc_mem_ctrls(\d+)\.dram(_2)?: cmd (RD|WR) "
    r"at (\d+) pc (\d+) bg (\d+) bank (\d+) row (\d+) rowid (\d+) slot "
    r"(\d+) set (\d+) tag (0x[0-9a-f]+|0) line (0x[0-9a-f]+|0) result "
    r"(\w+) stored (0x[0-9a-f]+|0)/(\d)/(\d) dirty (\d) rowhit (\d)")
_FLIP = re.compile(
    r"^\s*(\d+): system\.memory\.loc_mem_ctrls(\d+)\.dram(_2)?: flip at "
    r"(\d+) bank (\d+) row (\d+) bit (\d+) field (\w+) slot (-?\d+)")


class ACmd:
    """One Alloy TAD command from the trace."""

    def __init__(self, m):
        g = m.groups()
        self.tick = int(g[0])
        self.ch = int(g[1])
        self.pcintf = 1 if g[2] else 0
        self.kind = g[3]
        self.at = int(g[4])
        self.pc, self.bg, self.bank, self.row = (int(x) for x in g[5:9])
        self.rowid, self.slot, self.set = (int(x) for x in g[9:12])
        self.tag = int(g[12], 16)
        self.line = int(g[13], 16)          # manager-local line address
        self.result = g[14]
        self.stored = (int(g[15], 16), g[16] == "1", g[17] == "1")
        self.dirty = g[18] == "1"
        self.rowhit = g[19] == "1"

    @property
    def paddr(self):
        return phys(self.line, self.ch)

    def __repr__(self):
        return (f"{self.tick}: ch{self.ch} {self.kind} set {self.set} tag "
                f"{self.tag} {self.result} stored {self.stored}")


def load_cmds(path):
    """The TAD commands of an Alloy trace file, in trace order."""
    out = []
    for line in open(path):
        m = _CMD.match(line)
        if m:
            out.append(ACmd(m))
    return out


class AlloyRun(Run):
    """A scripted run: tester log, stats and the Alloy trace."""

    def __init__(self, outdir):
        super().__init__(outdir)        # tester log, stats, manager lines
        tf = os.path.join(outdir, "ndc.trace")
        self.cmds = load_cmds(tf) if os.path.exists(tf) else []
        self.flips = []
        if os.path.exists(tf):
            for line in open(tf):
                m = _FLIP.match(line)
                if m:
                    self.flips.append(m.groups())

    def mstat(self, name):
        """A manager stat summed over the channels."""
        return self.stat(rf"system\.memory\.managers\d\.alloy\.{name}")

    def dstat(self, name):
        """An Alloy interface stat summed over the pseudo-channels."""
        return self.stat(
            rf"system\.memory\.loc_mem_ctrls\d\.dram(_2)?\.alloy\.{name}")


def alloy_run(name, lines, flags="Alloy", flips=(), **kw):
    """run_script on the Alloy memory; flips: ('ch pc tick bank row
    bit', ...) bits to flip."""
    extra = list(kw.pop("extra", ()))
    for f in flips:
        extra += ["--alloy-flip", f]
    r = run_script(name, lines, memory="alloy", flags=flags, extra=extra,
                   **kw)
    return AlloyRun(r.outdir)


def aline(ch, s, tag):
    """Physical address of the line with set s and tag in channel ch."""
    return phys(M.line_addr(s, tag), ch)


def tad_bit(s, field_bit):
    """Bit offset in its row of bit field_bit of set s's TAD (0 = tag bit
    0; M.tag_bits = V; M.tag_bits + 1 = D; 64 + n = data bit n)."""
    return M.map(M.line_addr(s, 0)).slot * TAD * 8 + field_bit


def flip_spec(ch, s, field_bit, tick):
    """--alloy-flip value flipping bit field_bit of set s's TAD."""
    l = M.map(M.line_addr(s, 0))
    bank = l.bank * M.bank_groups + l.bg       # gem5's bank number
    return f"{ch} {l.pc} {tick} {bank} {l.row} {tad_bit(s, field_bit)}"
