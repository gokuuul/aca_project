"""SPEC CPU2017 ref command lines for gem5 SE mode (Phase 4).

Reads every benchmark's runcpu run directory
(ndc_runs/spec/benchspec/CPU/<bench>/run/run_base_refrate_ndc.0000/
speccmds.cmd) and returns, per benchmark, its ref commands as process
specs for configs/ndc/ndc_spec_se.py: binary (absolute), args, cwd (the
run directory), stdin (or None).

  python3 ndc_tests/spec_cmds.py      # prints the first command of each
"""

import glob
import os
import shlex

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SPEC_OUT = os.path.join(ROOT, "ndc_runs", "spec", "benchspec", "CPU")


def commands(bench):
    """All ref commands of one benchmark, in runcpu's order."""
    run = os.path.join(SPEC_OUT, bench, "run", "run_base_refrate_ndc.0000")
    out = []
    for line in open(os.path.join(run, "speccmds.cmd")):
        words = shlex.split(line)
        if not words or words[0] in ("-E", "-r", "-N", "-C", "-b", "-u"):
            continue
        stdin = None
        while words and words[0].startswith("-"):
            flag = words.pop(0)
            value = words.pop(0)
            if flag == "-i":
                stdin = os.path.join(run, value)
        binary = os.path.normpath(os.path.join(run, words[0]))
        out.append({"name": bench.split(".")[1], "binary": binary,
                    "args": words[1:], "cwd": run, "stdin": stdin})
    return out


def benchmarks():
    return sorted(os.path.basename(os.path.dirname(os.path.dirname(d)))
                  for d in glob.glob(os.path.join(
                      SPEC_OUT, "*", "run", "run_base_refrate_ndc.0000")))


if __name__ == "__main__":
    for b in benchmarks():
        c = commands(b)[0]
        print(f"{b:18} {os.path.basename(c['binary'])} "
              f"{' '.join(c['args'])[:80]}  stdin={c['stdin']}")
