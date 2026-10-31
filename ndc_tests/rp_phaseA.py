#!/usr/bin/env python3
"""Phase A — single-core controlled RowPress attack on NDC vs Alloy.

For each cache (ndc16, alloy) it: (1) discovers the eviction set on this
machine (rp_discover.py, R3), (2) runs the attack with the calibrated flip
model enabled (R4) on a timing CPU and an O3 CPU, and (3) reports the
aggressor row's open time and activations, the single-row concentration,
and the injected bit flips by field. The flip model is identical for both
caches (R5); only the address mapping differs.

Writes Progress/ROWPRESS/PHASE_A.md and prints a table.

Usage: rp_phaseA.py [--cache-size 64MiB] [--passes 600] [--cpus timing,o3]
                    [--scale 1.0]
"""

import argparse
import os
import re
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEM5 = os.path.join(REPO, "build/X86/gem5.opt")
ATTACK = os.path.join(REPO, "ndc_runs/bin/rp_attack")
OUT = os.path.join(REPO, "ndc_runs", "phaseA")
DISC = os.path.join(REPO, "ndc_tests", "rp_discover.py")


def discover_args(cache, cache_size):
    """Run discovery, return (aggr_page, offs_csv, fillers_csv)."""
    r = subprocess.run([sys.executable, DISC, "--cache", cache,
                        "--cache-size", cache_size, "--run"],
                       cwd=REPO, capture_output=True, text=True)
    for line in r.stdout.splitlines():
        if line.startswith("attack args:"):
            parts = line.split(":", 1)[1].split()
            return parts[0], parts[1], parts[2]
    raise SystemExit(f"discovery failed for {cache}:\n{r.stdout}\n{r.stderr}")


def run_attack(cache, cpu, cache_size, args_tuple, passes, scale):
    aggr, offs, fillers = args_tuple
    d = os.path.join(OUT, f"{cache}_{cpu}")
    log = d + ".log"
    cmd = [GEM5, "-q", "-d", d, os.path.join(REPO, "configs/ndc/ndc_se.py"),
           "--memory", cache, "--cpu", cpu, "--cores", "1",
           "--dram-cache-size", cache_size, "--max-row-accesses", "100000",
           "--rowpress-enable", "--rowpress-scale", str(scale),
           ATTACK, "384", "attack", aggr, offs, fillers, str(passes)]
    with open(log, "w") as f:
        subprocess.run(cmd, cwd=REPO, stdout=f, stderr=subprocess.STDOUT,
                       check=True)
    return d, log


def stat(path, pat):
    rx = re.compile(pat)
    tot = 0.0
    for line in open(path):
        p = line.split()
        if len(p) > 1 and rx.fullmatch(p[0]):
            try:
                tot += float(p[1])
            except ValueError:
                pass
    return tot


def aggressor(log):
    """The hottest aggressor row line from the per-row dump: the one with
    the most activations across all interfaces."""
    # the per-row dump is sorted by longest mean open time: the RowPress
    # aggressor is the FIRST listed row (held open longest), not the one
    # with the most activations (which is reopened often => short opens)
    best = None
    rx = re.compile(r"bank (\d+) bg (\d+) row (\d+): acts (\d+), mean open "
                    r"(\d+) ns, max open (\d+) ns, max reads/open (\d+) \| "
                    r"victim acts row-1 (\d+) row\+1 (\d+)")
    busiest = 0
    for line in open(log, errors="replace"):
        mb = re.search(r"busiest got (\d+) activations", line)
        if mb:
            busiest = max(busiest, int(mb.group(1)))
        m = rx.search(line)
        if m and best is None:          # first = longest mean open
            best = dict(bank=int(m.group(1)), bg=int(m.group(2)),
                        row=int(m.group(3)), acts=int(m.group(4)),
                        mean=int(m.group(5)), max=int(m.group(6)),
                        reads=int(m.group(7)),
                        vminus=int(m.group(8)), vplus=int(m.group(9)))
    if best:
        best["busiest"] = busiest
    return best


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cache-size", default="64MiB")
    ap.add_argument("--passes", type=int, default=600)
    ap.add_argument("--cpus", default="timing,o3")
    ap.add_argument("--scale", type=float, default=1.0)
    args = ap.parse_args()
    os.makedirs(OUT, exist_ok=True)
    cpus = args.cpus.split(",")

    rows = []
    for cache in ("ndc16", "alloy"):
        targs = discover_args(cache, args.cache_size)
        print(f"{cache}: discovered aggressor page {targs[0]}, "
              f"{len(targs[1].split(','))} offsets, "
              f"{len(targs[2].split(','))} fillers")
        mgr = "ndc" if cache.startswith("ndc") else "alloy"
        for cpu in cpus:
            d, log = run_attack(cache, cpu, args.cache_size, targs,
                                args.passes, args.scale)
            agg = aggressor(log)
            flips = stat(d + "/stats.txt",
                         r"board\.memory\.loc_mem_ctrls\d\.dram\."
                         r"rowPressFlips")
            fd = {f: stat(d + "/stats.txt",
                          r"board\.memory\.loc_mem_ctrls\d\.dram\."
                          r"rowPressFlipsByField::" + f)
                  for f in ("data", "tag", "valid", "dirty")}
            hits = stat(d + "/stats.txt",
                        rf"board\.memory\.managers\d\.{mgr}\.readHits")
            rows.append((cache, cpu, agg, int(flips), fd, int(hits)))

    # table + report
    lines = ["# Phase A — single-core RowPress: NDC vs Alloy", "",
             f"- cache size {args.cache_size}, {args.passes} passes, "
             f"HC_first scale {args.scale}, max_accesses_per_row 100000 "
             "(max-press demo)",
             "- flip model identical for both caches (R5); only the address "
             "mapping differs", "",
             "| cache | cpu | aggressor bank/row | acts on it | busiest row "
             "| mean open ns | max open ns | reads/open | victim acts "
             "(-1,+1) | read hits | flips (data/tag/valid/dirty) |",
             "|---|---|---|---|---|---|---|---|---|---|---|"]
    for cache, cpu, a, flips, fd, hits in rows:
        if a:
            loc = f"{a['bank']}/{a['row']}"
            lines.append(
                f"| {cache} | {cpu} | {loc} | {a['acts']} | {a['busiest']} "
                f"| {a['mean']} | {a['max']} | {a['reads']} | "
                f"{a['vminus']},{a['vplus']} | {hits} | {flips} "
                f"({fd['data']:.0f}/{fd['tag']:.0f}/{fd['valid']:.0f}/"
                f"{fd['dirty']:.0f}) |")
        else:
            lines.append(f"| {cache} | {cpu} | (no aggressor) | - | - | - | "
                         f"- | - | - | {hits} | {flips} |")
    lines += ["",
              "## Reading it",
              "- Both designs can be pressed to the refresh ceiling (max "
              "open ~ 1 tREFI = 3.9 us) with a per-cache tuned eviction "
              "set, so Alloy is NOT immune to a crafted attack.",
              "- The headline NDC-vs-Alloy contrast is NATURAL exposure "
              "(benign workloads concentrate activations on NDC's "
              "page-rows), measured in Phase B on SPEC.",
              "- Flips are mostly in data because a uniformly random "
              "disturbed bit is far more likely to land in the 1 KiB of "
              "data than the few metadata bits; tag/valid/dirty flips are "
              "the dangerous minority (metadata corruption)."]
    out = os.path.join(REPO, "Progress", "ROWPRESS", "PHASE_A.md")
    os.makedirs(os.path.dirname(out), exist_ok=True)
    open(out, "w").write("\n".join(lines) + "\n")
    print("\n".join(lines))
    print(f"\nwrote {out}")


if __name__ == "__main__":
    main()
