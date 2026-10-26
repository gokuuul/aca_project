"""Phase 4-mini checks (your list of 2026-10-09), PASS/FAIL per line.

    python3 ndc_tests/p4_checks.py <batch dir>

Runs are directories <batch>/<prefix>_<workload>_<memory>, memory one of
none, dram_cache, alloy, ndc8, ndc16. stats.txt holds two dumps: the measured
window, then the same window extended to the drained end (configs/ndc/
ndc_phases.py). Checks 2-4 use the window, check 1 the drained dump
(nothing in flight at either end, so the identities are exact).

1. Accounting identities (every run with a DRAM cache):
   baseline (Table II, CascadeLakeNoPartWrs): local reads = all requests,
   far reads = read misses, local writes = read misses + writes, far
   writes = dirty misses;
   NDC: RD = read requests + partial writes = RDs sent; WR = write
   requests + fills = WRs sent; RES = dirty evictions = far write-backs;
   HBM data-bus bytes = 64 x (read hits + VB hits + WRs + RES);
   Alloy: TAD RD = all requests = RDs sent; TAD WR = write requests +
   fills = WRs sent; dirty victims found = victims written back + lost;
   far write-backs = dirty victims - WB merges; HBM data-bus bytes =
   96 x (RD + WR) (3 x 32 B bursts per TAD).
2. NDC paper trends (Fig. 13): hit ratio NDC16 >= NDC8 > baseline; HBM
   row-buffer hit ratio clearly higher (>= 1.1x) for NDC16 than the
   baseline; average hit latency lower for NDC16 than the baseline; IPC
   gain NDC16/baseline larger for cg/bfs/cc than for Mix7.
3. Warm-up: share of cold misses in each window; flag > 25 %.
4. TDRAM cross-check (no PASS/FAIL): NDC16/baseline IPC next to ~1.10.
"""

import collections
import json
import os
import re
import sys

MEMS = ("none", "dram_cache", "alloy", "ndc8", "ndc16")


def dumps(path):
    """The stats dumps of a run, each a dict name -> value."""
    out, cur = [], None
    for line in open(path):
        if line.startswith("---------- Begin"):
            cur = {}
        elif line.startswith("---------- End"):
            out.append(cur)
            cur = None
        elif cur is not None:
            p = line.split()
            if len(p) > 1:
                try:
                    cur[p[0]] = float(p[1])
                except ValueError:
                    pass
    return out


def tot(s, pat):
    r = re.compile(pat)
    return sum(v for k, v in s.items() if r.fullmatch(k))


MGR = r"board\.memory\.managers\d\."
NDCM = MGR + r"ndc\."
INTF = r"board\.memory\.loc_mem_ctrls\d\.dram(_2)?\."
NDCI = INTF + r"ndc\."
ALM = MGR + r"alloy\."
ALI = INTF + r"alloy\."


def ipc(run):
    """All cores' instructions / cycles of the window (A4.1)."""
    ph = os.path.join(run, "phases.json")
    cfg = open(os.path.join(run, "config.ini")).read()
    m = re.search(r"\[board\.clk_domain\][^\[]*?\nclock=(\d+)", cfg)
    for p in json.load(open(ph)):
        if p["phase"] == "measure" and p["complete"]:
            return p["all_core_insts"] / (p["ticks"] / int(m.group(1)))
    return None


def metrics(mem, s):
    """Window metrics: read hit ratio, HBM row-hit ratio, hit latency (ns),
    cold-miss share."""
    m = {}
    rb = tot(s, INTF + "readBursts")
    m["rowhit"] = tot(s, INTF + "readRowHits") / rb if rb else None
    # aggressor-on time: activations and how long rows stayed open
    m["acts"] = tot(s, INTF + "acts")
    m["opents"] = (tot(s, INTF + "rowOpenTicks") / m["acts"] / 1e3
                   if m["acts"] else None)
    if mem.startswith("ndc"):
        h = tot(s, NDCM + "readHits") + tot(s, NDCM + "readVBHits")
        mi = tot(s, NDCM + "readMisses")
        m["hit"] = h / (h + mi) if h + mi else None
        m["hitlat"] = tot(s, NDCM + "totReadHitLat") / h / 1e3 if h else None
        misses = mi + tot(s, NDCM + "writeMisses")
        m["cold"] = tot(s, NDCM + "coldMisses") / misses if misses else None
    elif mem == "alloy":
        h, mi = tot(s, ALM + "readHits"), tot(s, ALM + "readMisses")
        m["hit"] = h / (h + mi) if h + mi else None
        m["hitlat"] = tot(s, ALM + "totReadHitLat") / h / 1e3 if h else None
        misses = mi + tot(s, ALM + "writeMisses")
        m["cold"] = tot(s, ALM + "coldMisses") / misses if misses else None
    else:
        h = tot(s, MGR + "numRdHit")
        mi = tot(s, MGR + "numRdMissClean") + tot(s, MGR + "numRdMissDirty")
        m["hit"] = h / (h + mi) if h + mi else None
        n = tot(s, MGR + "rdHitLatSamples")
        m["hitlat"] = tot(s, MGR + "totRdHitLat") / n / 1e3 if n else None
        misses = tot(s, MGR + "numTotMisses")
        m["cold"] = tot(s, MGR + "numCompulsoryMisses") / misses \
            if misses else None
    return m


def identities(mem, s):
    """(description, left, right) of every identity on the drained dump."""
    # every design: a burst that is not a row-buffer hit needs an ACT
    common = [("ACTs = bursts - row-buffer hits", tot(s, INTF + "acts"),
               tot(s, INTF + "readBursts") + tot(s, INTF + "writeBursts") -
               tot(s, INTF + "readRowHits") - tot(s, INTF + "writeRowHits"))]
    if mem == "dram_cache":
        rh, wh = tot(s, MGR + "numRdHit"), tot(s, MGR + "numWrHit")
        rmc = tot(s, MGR + "numRdMissClean")
        rmd = tot(s, MGR + "numRdMissDirty")
        wmc = tot(s, MGR + "numWrMissClean")
        wmd = tot(s, MGR + "numWrMissDirty")
        reads, writes = rh + rmc + rmd, wh + wmc + wmd
        return common + [
            ("local reads = all requests", tot(s, MGR + "sentLocRdPort"),
             reads + writes),
            ("far reads = read misses", tot(s, MGR + "sentFarRdPort"),
             rmc + rmd),
            ("local writes = read misses + writes",
             tot(s, MGR + "sentLocWrPort"), rmc + rmd + writes),
            ("far writes = dirty misses", tot(s, MGR + "sentFarWrPort"),
             rmd + wmd)]
    if mem == "alloy":
        rd = tot(s, ALI + "rdHits") + tot(s, ALI + "rdMisses")
        wr = tot(s, ALI + "wrs")
        bus = tot(s, INTF + "dramBytesRead") + \
            tot(s, INTF + "dramBytesWritten")
        dv = tot(s, ALM + "dirtyVictims")
        return common + [
            ("TAD RD = all requests", rd,
             tot(s, ALM + "readReqs") + tot(s, ALM + "writeReqs")),
            ("TAD RD = RDs sent", rd, tot(s, ALM + "locRDs")),
            ("TAD WR = write requests + fills", wr,
             tot(s, ALM + "writeReqs") + tot(s, ALM + "fills")),
            ("TAD WR = WRs sent", wr, tot(s, ALM + "locWRs")),
            ("dirty victims found = written back + lost",
             tot(s, ALI + "rdMissDirtyVictim"),
             dv + tot(s, ALM + "lostVictims")),
            ("far write-backs = dirty victims - WB merges",
             tot(s, ALM + "farWrites"), dv - tot(s, ALM + "wbMerges")),
            ("HBM bus bytes = 96 x (RD + WR)", bus, 96 * (rd + wr))]
    rd = tot(s, NDCI + "rdHits") + tot(s, NDCI + "rdVBHits") + \
        tot(s, NDCI + "rdMisses")
    wr = sum(tot(s, NDCI + k) for k in
             ("wrHits", "wrMissInvalid", "wrMissClean", "wrMissDirty"))
    res = tot(s, NDCI + "resIssued")
    bus = tot(s, INTF + "dramBytesRead") + tot(s, INTF + "dramBytesWritten")
    hits = tot(s, NDCI + "rdHits") + tot(s, NDCI + "rdVBHits")
    return common + [
        ("RD = read requests + partial writes", rd,
         tot(s, NDCM + "readReqs") + tot(s, NDCM + "partialWrites")),
        ("RD = RDs sent", rd, tot(s, NDCM + "locRDs")),
        ("WR = write requests + fills", wr,
         tot(s, NDCM + "writeReqs") + tot(s, NDCM + "fills")),
        ("WR = WRs sent", wr, tot(s, NDCM + "locWRs")),
        ("RES = dirty evictions", res, tot(s, NDCI + "wrMissDirty")),
        ("RES = far write-backs", res, tot(s, NDCM + "farWrites")),
        ("HBM bus bytes = 64 x (hits + VB hits + WR + RES)", bus,
         64 * (hits + wr + res))]


def main():
    d = sys.argv[1]
    runs = collections.defaultdict(dict)
    for name in sorted(os.listdir(d)):
        m = re.fullmatch(r".+?_(.+)_(none|dram_cache|alloy|ndc8|ndc16)",
                         name)
        if m and os.path.isfile(os.path.join(d, name, "stats.txt")):
            runs[m.group(1)][m.group(2)] = os.path.join(d, name)
    failed = 0

    def check(ok, what):
        nonlocal failed
        print(f"  {'PASS' if ok else 'FAIL'}  {what}")
        failed += not ok

    print("== 1. accounting identities (drained dump)")
    window = {}
    for wl in sorted(runs):
        for mem in MEMS:
            run = runs[wl].get(mem)
            if not run:
                continue
            ds = dumps(os.path.join(run, "stats.txt"))
            if len(ds) < 2:
                check(False, f"{wl} {mem}: no drained dump")
                continue
            window[(wl, mem)] = (ds[0], ipc(run))
            if mem == "none":
                continue
            for what, left, right in identities(mem, ds[1]):
                check(left == right, f"{wl:10} {mem:10} {what}: "
                      f"{left:.0f} vs {right:.0f}")

    print("== 2. NDC paper trends (window)")
    gains = {}
    for wl in sorted(runs):
        m = {mem: metrics(mem, window[(wl, mem)][0])
             for mem in ("dram_cache", "ndc8", "ndc16")
             if (wl, mem) in window}
        if len(m) < 3:
            continue
        b, n8, n16 = m["dram_cache"], m["ndc8"], m["ndc16"]
        check(n16["hit"] >= n8["hit"] > b["hit"],
              f"{wl:10} hit ratio NDC16 {n16['hit']:.3f} >= NDC8 "
              f"{n8['hit']:.3f} > baseline {b['hit']:.3f}")
        check(n16["rowhit"] >= 1.1 * b["rowhit"],
              f"{wl:10} HBM row-hit ratio NDC16 {n16['rowhit']:.3f} vs "
              f"baseline {b['rowhit']:.3f} (>= 1.1x)")
        check(n16["hitlat"] < b["hitlat"],
              f"{wl:10} hit latency NDC16 {n16['hitlat']:.1f} ns < "
              f"baseline {b['hitlat']:.1f} ns")
        bi, ni = window[(wl, "dram_cache")][1], window[(wl, "ndc16")][1]
        if bi and ni:
            gains[wl] = ni / bi
    if "mix7" in gains:
        for wl in ("npb_cg_C", "gapbs_bfs", "gapbs_cc"):
            if wl in gains:
                check(gains[wl] > gains["mix7"],
                      f"IPC gain NDC16/baseline {wl} {gains[wl]:.3f} > "
                      f"Mix7 {gains['mix7']:.3f}")

    print("== 2b. activations and row-open time (no PASS/FAIL; the DRAM "
          "cache's aggressor-on time)")
    for (wl, mem), (s, _) in sorted(window.items()):
        if mem == "none":
            continue
        m = metrics(mem, s)
        print(f"        {wl:10} {mem:10} {m['acts']:12.0f} ACTs, rows open "
              f"{m['opents']:8.1f} ns on average"
              if m["opents"] is not None else
              f"        {wl:10} {mem:10} no activations")

    print("== 3. warm-up: cold-miss share of the window (flag > 25 %)")
    for (wl, mem), (s, _) in sorted(window.items()):
        if mem == "none":
            continue
        c = metrics(mem, s)["cold"]
        flag = c is not None and c > 0.25
        print(f"  {'FLAG' if flag else 'ok  '}  {wl:10} {mem:10} cold "
              f"misses {100 * c:.1f} % of all misses" if c is not None
              else f"  ok    {wl:10} {mem:10} no misses")

    print("== 4. TDRAM cross-check (no PASS/FAIL; TDRAM: NDC ~1.10x a "
          "Cascade-Lake-like cache)")
    for wl, g in sorted(gains.items()):
        print(f"        {wl:10} NDC16 / baseline IPC = {g:.3f}")
    print(f"checks: {'PASS' if not failed else f'{failed} FAIL'}")


if __name__ == "__main__":
    main()
