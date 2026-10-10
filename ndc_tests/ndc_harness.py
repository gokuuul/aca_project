"""Shared helpers for the Phase 3 NDC tests: run an NDCScriptTester script
through gem5 (configs/ndc/ndc_script.py) and parse its log, stats.txt and
the NDC debug trace."""

import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEM5 = os.path.join(ROOT, "build", "X86", "gem5.opt")
# NDC_TEST_OUT replaces ndc_runs/p3 (regression re-runs keep the old
# results); the scripted tests go to <it>/tests, the MemTest traces of
# t310 to <it>
BASE = os.environ.get("NDC_TEST_OUT", os.path.join(ROOT, "ndc_runs", "p3"))
OUT = os.path.join(BASE, "tests")

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ndc_model import Loc, NDCMap, local, phys  # noqa: E402

PS = 1                  # ticks are picoseconds
NS = 1000

# NDC trace, device commands (ndc_dram_interface.cc)
_CMD = re.compile(
    r"^\s*(\d+): system\.memory\.loc_mem_ctrls(\d+)\.dram(_2)?: cmd (\w+) "
    r"at (\d+) pc (\d+) bg (\d+) bank (\d+) row (\d+) half (\d+) set (\d+) "
    r"tag (0x[0-9a-f]+|0) line (0x[0-9a-f]+|0) result (\w+) way (-?\d+) "
    r"dirty (\d) rowhit (\d) victim (\S+) vb (\d+)")
# manager lines (ndc_manager.cc)
_MGR = re.compile(r"^\s*(\d+): system\.memory\.managers(\d+): (.*)$")


class Cmd:
    """One NDC device command from the trace."""

    def __init__(self, m):
        g = m.groups()
        self.tick = int(g[0])
        self.ch = int(g[1])
        self.kind = g[3]
        self.at = int(g[4])
        self.pc = int(g[5])
        self.bg = int(g[6])
        self.bank = int(g[7])
        self.row = int(g[8])
        self.half = int(g[9])
        self.set = int(g[10])
        self.tag = int(g[11], 16)
        self.line = int(g[12], 16)          # manager-local line address
        self.result = g[13]
        self.way = int(g[14])
        self.dirty = int(g[15])
        self.rowhit = int(g[16])
        self.victim = None
        if g[17] != "-":
            vt, vl = g[17].split("/")
            self.victim = (int(vt, 16), int(vl, 16))
        self.vb = int(g[18])

    @property
    def paddr(self):
        return phys(self.line, self.ch)

    def __repr__(self):
        return (f"{self.tick}: ch{self.ch} {self.kind} pc{self.pc} bg{self.bg}"
                f" set{self.set} tag {self.tag:#x} {self.result} way "
                f"{self.way}")


class Run:
    def __init__(self, outdir):
        self.outdir = outdir
        self.requests = []          # (index, op, addr, sent, answered, ok)
        self.errors = None
        log = os.path.join(outdir, "ndc_script.log")
        for line in open(log):
            p = line.split()
            if p[0] == "errors":
                self.errors = int(p[1])
            else:
                self.requests.append((int(p[0]), p[1], int(p[2], 16),
                                      int(p[3]), int(p[4]), p[5] == "1"))
        self.stats = {}
        for line in open(os.path.join(outdir, "stats.txt")):
            p = line.split()
            if len(p) > 1 and not line.startswith("-"):
                try:
                    self.stats[p[0]] = float(p[1])
                except ValueError:
                    pass
        self.cmds = []
        self.mgr = []               # (tick, manager, text)
        tf = os.path.join(outdir, "ndc.trace")
        if os.path.exists(tf):
            for line in open(tf):
                m = _CMD.match(line)
                if m:
                    self.cmds.append(Cmd(m))
                    continue
                m = _MGR.match(line)
                if m:
                    self.mgr.append((int(m.group(1)), int(m.group(2)),
                                     m.group(3)))

    def stat(self, pattern):
        """Sum of the stats whose full name matches the regex."""
        r = re.compile(pattern)
        return sum(v for k, v in self.stats.items() if r.fullmatch(k))

    def mgr_stat(self, name):
        return self.stat(rf"system\.memory\.managers\d\.ndc\.{name}")

    def dev_stat(self, name):
        return self.stat(
            rf"system\.memory\.loc_mem_ctrls\d\.dram(_2)?\.ndc\.{name}")

    def intf_stat(self, name):
        """A DRAMInterface stat summed over all NDC pseudo-channels."""
        return self.stat(rf"system\.memory\.loc_mem_ctrls\d\.dram(_2)?\.{name}")

    def ctrl_stat(self, name):
        return self.stat(rf"system\.memory\.loc_mem_ctrls\d\.ndc\.{name}")

    def far(self, kind):
        """Far reads or writes in the trace: list of (tick, paddr)."""
        out = []
        for t, _, text in self.mgr:
            if text.startswith(f"far {kind} line "):
                out.append((t, int(text.split()[-1], 16)))
        return out


def run_script(name, lines, memory="ndc16", max_outstanding=1,
               vb_entries=16, trace=True, extra=(), flags="NDC",
               eager=False):
    """Write the script, run gem5, return a Run. extra: arguments of
    ndc_script.py; flags: gem5 debug flags of the trace; eager: NDC writes
    every queued WR when idle (A3.12), for tests that count commands: with
    the default policy a WR nothing waits for may still be queued when
    the run ends."""
    outdir = os.path.join(OUT, name)
    os.makedirs(outdir, exist_ok=True)
    script = os.path.join(outdir, "script.txt")
    with open(script, "w") as f:
        f.write("\n".join(lines) + "\n")
    cmd = [GEM5, "-d", outdir]
    if trace:
        cmd += [f"--debug-flags={flags}", "--debug-file=ndc.trace"]
    cmd += [os.path.join(ROOT, "configs", "ndc", "ndc_script.py"),
            "--script", script, "--memory", memory,
            "--max-outstanding", str(max_outstanding),
            "--vb-entries", str(vb_entries)] + list(extra) + \
           (["--ndc-eager-writes"] if eager and memory != "baseline"
            else [])
    p = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True)
    with open(os.path.join(outdir, "gem5.log"), "w") as f:
        f.write(p.stdout + p.stderr)
    if "SCRIPT_EXIT" not in p.stdout:
        raise RuntimeError(f"{name}: gem5 failed, see {outdir}/gem5.log")
    return Run(outdir)


def line_in(map_, ch, pc, bg, bank, row, tag, half=0):
    """Physical address of the line with this set and tag in channel ch."""
    return phys(map_.line_addr(Loc(pc, bg, bank, row, half, tag)), ch)


class Checks:
    """Collects PASS/FAIL lines; exit status 1 if any failed."""

    def __init__(self, title):
        self.title = title
        self.failed = 0
        print(f"== {title}")

    def check(self, ok, what):
        print(f"  {'PASS' if ok else 'FAIL'}  {what}")
        if not ok:
            self.failed += 1
        return ok

    def done(self):
        print(f"{self.title}: {'PASS' if not self.failed else 'FAIL'}")
        sys.exit(1 if self.failed else 0)
