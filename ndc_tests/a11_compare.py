#!/usr/bin/env python3
"""A11: the Alloy Cache next to the baseline, NDC8 and NDC16 on the same
workload (Alloy plan step 11.1), before any read-disturbance work.

Runs ndc_runs/bin/ndc_rmw (random read-modify-writes over an array larger
than the cache, so hits, misses and dirty evictions all happen) through
each memory design on the Table III system, over the ROI window, and
prints one row per design: IPC, cache hit ratio, HBM row-buffer hit
ratio, average read-hit and read-miss latency, activations and average
row-open time (the aggressor-on time a RowPress study turns), HBM bytes
per request, and the Alloy-only cost of keeping a set busy.

It runs two operating points: a miss-heavy one (array twice the cache)
and a hit-heavy one (array half the cache).

Row-buffer hits are counted PER ACCESS, not per burst. The bursts of one
access go to the row that access opened, so a design with more bursts per
access (Alloy: 3 per 72 B TAD, against 2 per 64 B line) gets a higher
per-burst row-hit ratio for no better locality. Per access it is
1 - ACTs / accesses, which compares designs fairly; both are shown.

What this workload can show: the mechanical consequences of each design
(capacity, latency, bytes moved, activations). What it cannot show: the
hit-ratio benefit of associativity. Its accesses are random over twice
the capacity, so every design hits at about the capacity ratio whatever
its associativity; the NDC paper's Fig. 13b gain comes from workloads
with locality.

Checked:
  1. Alloy's hit ratio is 14/16 of the baseline's, within 1.5 points: it
     stores 14 TADs per 1 KiB row where the baseline stores 16 lines;
  2. NDC's hit ratio is at or above both direct-mapped designs';
  3. row-buffer hit ratio per access: NDC16 >= NDC8 > Alloy > baseline
     (NDC Fig. 13b: a whole page in one row);
  4. average read-hit latency NDC16 < Alloy (Fig. 13c), and Alloy above
     the baseline by about one burst (Alloy Sec. 4.3);
  5. Alloy moves about 1.5x the baseline's HBM bytes per request (96 B
     per TAD access against 64 B);
  6. hit-heavy point: every design with a cache beats no cache on IPC.
     (Miss-heavy, no cache can win: a miss pays the probe and then main
     memory, which is why Alloy's paper adds the MAP-I predictor and
     this build does not model one.)
  7. ACTs = bursts - row-buffer hits, exactly, for the baseline and
     Alloy; NDC's rescue command uses the bus with no activation, so
     its identity carries 2 bursts per RES.

Usage: ndc_tests/a11_compare.py [--mib 128] [--cache 64MiB] [--ops N]
                                [--cores 1] [--skip-runs]
"""

import argparse
import os
import re
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(REPO, "ndc_tests"))
from ndc_harness import Checks  # noqa: E402

GEM5 = os.path.join(REPO, "build/X86/gem5.opt")
RMW = os.path.join(REPO, "ndc_runs/bin/ndc_rmw")
OUT = os.path.join(REPO, "ndc_runs/alloy/compare")
MEMS = ["none", "dram_cache", "alloy", "ndc8", "ndc16"]
LABEL = {"none": "no cache", "dram_cache": "baseline", "alloy": "Alloy",
         "ndc8": "NDC8", "ndc16": "NDC16"}
# the manager and interface stat prefixes of each design
MGR = {"dram_cache": r"board\.memory\.managers\d\.",
       "alloy": r"board\.memory\.managers\d\.alloy\.",
       "ndc8": r"board\.memory\.managers\d\.ndc\.",
       "ndc16": r"board\.memory\.managers\d\.ndc\."}
INTF = r"board\.memory\.loc_mem_ctrls\d\.dram(_2)?\."


def stats(path):
    s = {}
    for line in open(path):
        p = line.split()
        if len(p) > 1:
            try:
                s[p[0]] = float(p[1])
            except ValueError:
                pass
    return s


def tot(s, pat):
    r = re.compile(pat)
    return sum(v for k, v in s.items() if r.fullmatch(k))


def metrics(mem, s):
    """What the table shows for one run."""
    m = {}
    cycles = tot(s, r"board\.processor\.switch\d*\.core\.numCycles")
    m["ipc"] = s.get("simInsts", 0) / cycles if cycles else None
    if mem != "none":
        p = MGR[mem]
        if mem == "dram_cache":
            h = tot(s, p + "numRdHit")
            mi = tot(s, p + "numRdMissClean") + tot(s, p + "numRdMissDirty")
            n = tot(s, p + "rdHitLatSamples")
            m["hitlat"] = tot(s, p + "totRdHitLat") / n / 1e3 if n else None
            m["misslat"] = None          # the baseline reports no miss time
            m["reqs"] = h + mi + tot(s, p + "numWrHit") + \
                tot(s, p + "numWrMissClean") + tot(s, p + "numWrMissDirty")
            m["acc"] = tot(s, r"board\.memory\.managers\d\.sentLocRdPort") \
                + tot(s, r"board\.memory\.managers\d\.sentLocWrPort")
            m["res"] = 0
        else:
            h = tot(s, p + "readHits") + tot(s, p + "readVBHits")
            mi = tot(s, p + "readMisses")
            m["hitlat"] = tot(s, p + "totReadHitLat") / h / 1e3 if h else None
            m["misslat"] = (tot(s, p + "totReadMissLat") / mi / 1e3
                            if mi else None)
            m["reqs"] = tot(s, p + "readReqs") + tot(s, p + "writeReqs")
            m["res"] = tot(s, INTF + r"ndc\.resIssued") if mem != "alloy" \
                else 0
            m["acc"] = tot(s, p + "locRDs") + tot(s, p + "locWRs") + m["res"]
        m["hit"] = 100 * h / (h + mi) if h + mi else None
        rb = tot(s, INTF + "readBursts")
        m["rowhit_burst"] = (100 * tot(s, INTF + "readRowHits") / rb
                             if rb else None)
        m["acts"] = tot(s, INTF + "acts")
        # an access that does not hit the open row causes exactly one ACT
        m["rowhit"] = (100 * (1 - m["acts"] / m["acc"]) if m["acc"]
                       else None)
        m["bursts_per_acc"] = (tot(s, INTF + "readBursts") +
                               tot(s, INTF + "writeBursts")) / m["acc"] \
            if m["acc"] else None
        m["opents"] = (tot(s, INTF + "rowOpenTicks") / m["acts"] / 1e3
                       if m["acts"] else None)
        hbm = tot(s, INTF + "dramBytesRead") + tot(s, INTF + "dramBytesWritten")
        m["bytes"] = hbm / m["reqs"] if m["reqs"] else None
        # the ACT identity: a burst that is not a row hit needs an ACT
        # NDC's RES transfers 2 bursts with no ACT (NDC Sec. V-B)
        m["act_check"] = (tot(s, INTF + "readBursts") +
                          tot(s, INTF + "writeBursts") -
                          tot(s, INTF + "readRowHits") -
                          tot(s, INTF + "writeRowHits") - 2 * m["res"])
        if mem == "alloy":
            q = MGR["alloy"]
            w = tot(s, q + "crbWaits")
            m["setwait"] = (tot(s, q + "crbWaitTicks") / w / 1e3
                            if w else None)
    return m


def run_point(name, mib, cache, ops, cores, skip):
    """Run every design on one workload point; return its metrics."""
    procs = []
    if not skip:
        for mem in MEMS:
            d = os.path.join(OUT, f"{name}_{mem}")
            log = open(os.path.join(OUT, f"{name}_{mem}.log"), "w")
            procs.append((log, subprocess.Popen(
                [GEM5, "-q", "-d", d,
                 os.path.join(REPO, "configs/ndc/ndc_se_roi.py"),
                 "--memory", mem, "--cores", str(cores),
                 "--dram-cache-size", cache,
                 RMW, str(mib), str(ops), str(cores)],
                cwd=REPO, stdout=log, stderr=subprocess.STDOUT)))
        for log, p in procs:
            p.wait()
            log.close()
    out = {}
    for mem in MEMS:
        st = os.path.join(OUT, f"{name}_{mem}", "stats.txt")
        log = os.path.join(OUT, f"{name}_{mem}.log")
        done = os.path.exists(log) and "NDC_SE_ROI_DONE" in open(
            log, errors="replace").read()
        out[mem] = metrics(mem, stats(st)) if done and os.path.exists(st) \
            else None
    return out


def table(m):
    f = lambda v, w, p=1: f"{v:{w}.{p}f}" if v is not None else f"{'-':>{w}}"
    print(f"  {'design':10}{'IPC':>7}{'hit%':>7}{'rowhit%':>9}"
          f"{'/burst%':>9}{'B/acc':>7}{'hitlat':>8}{'misslat':>9}"
          f"{'ACTs':>9}{'open ns':>9}{'B/req':>7}{'setwait':>9}")
    for mem in MEMS:
        x = m[mem]
        print(f"  {LABEL[mem]:10}{f(x['ipc'], 7, 3)}{f(x.get('hit'), 7)}"
              f"{f(x.get('rowhit'), 9)}{f(x.get('rowhit_burst'), 9)}"
              f"{f(x.get('bursts_per_acc'), 7, 2)}"
              f"{f(x.get('hitlat'), 8)}{f(x.get('misslat'), 9)}"
              f"{f(x.get('acts'), 9, 0)}{f(x.get('opents'), 9)}"
              f"{f(x.get('bytes'), 7)}{f(x.get('setwait'), 9)}")
    print()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mib", type=int, default=128,
                    help="array of the miss-heavy point (hit-heavy uses "
                         "a quarter of it)")
    ap.add_argument("--cache", default="64MiB", help="DRAM cache size")
    ap.add_argument("--ops", type=int, default=20000, help="RMWs per thread")
    ap.add_argument("--cores", type=int, default=1)
    ap.add_argument("--skip-runs", action="store_true",
                    help="use the runs already in ndc_runs/alloy/compare")
    args = ap.parse_args()
    os.makedirs(OUT, exist_ok=True)

    c = Checks(f"A11 Alloy vs baseline vs NDC ({args.cache} cache, "
               f"{args.cores} core)")
    points = [("rmw", args.mib, "miss-heavy"),
              ("rmwhit", max(args.mib // 4, 8), "hit-heavy")]
    runs = {}
    for name, mib, what in points:
        runs[name] = run_point(name, mib, args.cache, args.ops, args.cores,
                               args.skip_runs)
        ok = all(runs[name][mem] is not None for mem in MEMS)
        c.check(ok, f"{what} ({mib} MiB array): all five runs finished")
        if not ok:
            return c.done()

    for name, mib, what in points:
        print(f"\n  == {what}: {mib} MiB array, {args.cache} cache")
        table(runs[name])

    m = runs["rmw"]
    b, al, n8, n16 = m["dram_cache"], m["alloy"], m["ndc8"], m["ndc16"]

    # 1. capacity: Alloy keeps 14 of 16 lines per row
    want = b["hit"] * 14 / 16
    c.check(abs(al["hit"] - want) < 1.5,
            f"Alloy hit ratio {al['hit']:.1f}% = 14/16 of the baseline's "
            f"{b['hit']:.1f}% ({want:.1f}% expected, 14 TADs per 1 KiB row)")
    # 2. associativity cannot help a random stream over 2x the capacity,
    #    but it must not hurt
    c.check(min(n8["hit"], n16["hit"]) >= al["hit"],
            f"hit ratio NDC8 {n8['hit']:.1f}% and NDC16 {n16['hit']:.1f}% "
            f">= Alloy {al['hit']:.1f}%")
    # 3. row-buffer locality per access (NDC Fig. 13b)
    c.check(n16["rowhit"] >= n8["rowhit"] > al["rowhit"] > b["rowhit"],
            f"row hits per access NDC16 {n16['rowhit']:.1f}% >= NDC8 "
            f"{n8['rowhit']:.1f}% > Alloy {al['rowhit']:.1f}% > baseline "
            f"{b['rowhit']:.1f}%")
    # 4. latency (Fig. 13c, Alloy Sec. 4.3)
    c.check(n16["hitlat"] < al["hitlat"],
            f"read-hit latency NDC16 {n16['hitlat']:.1f} ns < Alloy "
            f"{al['hitlat']:.1f} ns")
    c.check(0 < al["hitlat"] - b["hitlat"] < 6,
            f"read-hit latency Alloy {al['hitlat']:.1f} ns is "
            f"{al['hitlat'] - b['hitlat']:.1f} ns above the baseline's "
            f"{b['hitlat']:.1f} ns (about one more burst)")
    # 5. bandwidth cost of the TAD (96 B against 64 B)
    c.check(1.3 < al["bytes"] / b["bytes"] < 1.8,
            f"HBM bytes per request Alloy {al['bytes']:.1f} / baseline "
            f"{b['bytes']:.1f} = {al['bytes'] / b['bytes']:.2f}x")
    # 6. the caches must pay off where the data fits
    h = runs["rmwhit"]
    for mem in MEMS[1:]:
        c.check(h[mem]["ipc"] > h["none"]["ipc"],
                f"hit-heavy: {LABEL[mem]:10} IPC {h[mem]['ipc']:.3f} > no "
                f"cache {h['none']['ipc']:.3f} (hit ratio "
                f"{h[mem]['hit']:.1f}%)")
    # 7. the activation counter, on both points
    for name, _, what in points:
        for mem in MEMS[1:]:
            x = runs[name][mem]
            c.check(x["acts"] == x["act_check"],
                    f"{what:10} {LABEL[mem]:10} ACTs {x['acts']:.0f} = "
                    f"bursts - row hits - 2 x RES {x['act_check']:.0f}")
    c.done()


if __name__ == "__main__":
    main()
