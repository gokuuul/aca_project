"""Phase 4 summary of a batch of runs made by ndc_runs/p4/queue.sh:

    python3 ndc_tests/p4_summary.py ndc_runs/p4/short

Per workload and memory: IPC = all 8 cores' instructions / cycles of the
measured window (A4.1, from <run>/phases.json, which also has the ticks
of the warm-up and measured windows) and IPC normalized to the baseline
(Fig. 13a); DRAM cache
read hits / misses (Fig. 13b: NDC also split by row-buffer hit); NDC
average read-hit latency (Fig. 13c); simulated time, wall time and peak
RSS of the run. Then an estimate of the full runs (100 M + 100 M
instructions per core): 10 x the detailed part of the short runs."""

import collections
import json
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ndc_runner import job_limit, measured_peak_rss_gib  # noqa: E402

d = sys.argv[1]
MEMS = ["none", "dram_cache", "alloy", "ndc8", "ndc16"]


def first_dump(path):
    s = {}
    for line in open(path):
        if line.startswith("---------- End Simulation Statistics"):
            break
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


def time_info(path):
    wall = rss = None
    if os.path.exists(path):
        for line in open(path):
            if "Elapsed (wall clock)" in line:
                t = [float(x) for x in line.split()[-1].split(":")]
                wall = sum(x * 60 ** i for i, x in enumerate(reversed(t)))
            if "Maximum resident set size" in line:
                rss = int(line.split()[-1]) / 1024 ** 2
    return wall, rss


rows = collections.defaultdict(dict)
for name in sorted(os.listdir(d)):
    m = re.fullmatch(r"[a-z]+_(.+)_(none|dram_cache|alloy|ndc8|ndc16)", name)
    if not m or not os.path.isdir(os.path.join(d, name)):
        continue
    wl, mem = m.groups()
    st = os.path.join(d, name, "stats.txt")
    log = open(os.path.join(d, name + ".log"), errors="replace").read()
    ok = "NDC_MEASURED window done" in log
    r = {"ok": ok, "note": "" if ok else
         ("ROI ended early" if "during" in log else "no measured window")}
    r["wall"], r["rss"] = time_info(os.path.join(d, name + ".time"))
    ph = os.path.join(d, name, "phases.json")
    period = None
    cfg = os.path.join(d, name, "config.ini")
    if os.path.exists(cfg):
        m2 = re.search(r"\[board\.clk_domain\][^\[]*?\nclock=(\d+)",
                       open(cfg).read())
        period = int(m2.group(1)) if m2 else None
    if os.path.exists(ph):
        for p in json.load(open(ph)):
            if p["phase"] == "warm-up":
                r["warm_ticks"] = p["ticks"]
            if p["phase"] == "measure" and p["complete"] and period:
                # A4.1: all cores' instructions / cycles of the window
                r["ipc"] = p["all_core_insts"] / (p["ticks"] / period)
                r["meas_ticks"] = p["ticks"]
    if os.path.exists(st):
        s = first_dump(st)
        r["sim_ms"] = r.get("meas_ticks", 0) / 1e9
        # activations and average row-open time of the DRAM cache
        # (aggressor-on time; every design is counted the same way)
        i = r"board\.memory\.loc_mem_ctrls\d\.dram(_2)?\."
        r["acts"] = tot(s, i + "acts")
        if r["acts"]:
            r["opents"] = tot(s, i + "rowOpenTicks") / r["acts"] / 1000
        if mem.startswith("ndc"):
            p = r"board\.memory\.managers\d\.ndc\."
            r["hit"] = tot(s, p + "readHits") + tot(s, p + "readVBHits")
            r["miss"] = tot(s, p + "readMisses")
            q = r"board\.memory\.loc_mem_ctrls\d\.dram(_2)?\.ndc\."
            r["rowhit"] = tot(s, q + "rdHitsRowHit")
            r["rowmiss"] = tot(s, q + "rdHitsRowMiss")
            lat = tot(s, p + "totReadHitLat")
            r["hitlat"] = lat / r["hit"] / 1000 if r["hit"] else None
        elif mem == "alloy":
            p = r"board\.memory\.managers\d\.alloy\."
            r["hit"] = tot(s, p + "readHits")
            r["miss"] = tot(s, p + "readMisses")
            q = r"board\.memory\.loc_mem_ctrls\d\.dram(_2)?\.alloy\."
            r["rowhit"] = tot(s, q + "rdHitsRowHit")
            r["rowmiss"] = tot(s, q + "rdHitsRowMiss")
            lat = tot(s, p + "totReadHitLat")
            r["hitlat"] = lat / r["hit"] / 1000 if r["hit"] else None
            r["cold"] = tot(s, p + "coldMisses")
        elif mem == "dram_cache":
            p = r"board\.memory\.managers\d\."
            n = tot(s, p + "rdHitLatSamples")
            r["hitlat"] = tot(s, p + "totRdHitLat") / n / 1000 if n else None
            r["hit"] = tot(s, p + "numRdHit")
            r["miss"] = tot(s, p + "numRdMissClean") + \
                tot(s, p + "numRdMissDirty")
            r["cold"] = tot(s, p + "numColdMisses")
    rows[wl][mem] = r

print(f"{'workload':14}{'memory':12}{'IPC':>8}{'norm':>7}{'rd hits':>10}"
      f"{'misses':>9}{'hit%':>7}{'rowhit%':>8}{'hitlat ns':>10}"
      f"{'ACTs':>10}{'open ns':>9}"
      f"{'sim ms':>8}{'wall s':>8}{'RSS GiB':>8}  note")
total_wall = 0.0
for wl in sorted(rows):
    base = rows[wl].get("dram_cache", {}).get("ipc")
    for mem in MEMS:
        r = rows[wl].get(mem)
        if not r:
            continue
        ipc = r.get("ipc")
        norm = ipc / base if ipc and base else None
        h, mi = r.get("hit"), r.get("miss")
        hp = 100 * h / (h + mi) if h is not None and h + mi else None
        rh = None
        if r.get("rowhit") is not None and r["rowhit"] + r["rowmiss"]:
            rh = 100 * r["rowhit"] / (r["rowhit"] + r["rowmiss"])
        f = lambda v, w, p=2: f"{v:{w}.{p}f}" if v is not None else \
            f"{'-':>{w}}"
        print(f"{wl:14}{mem:12}{f(ipc, 8, 3)}{f(norm, 7)}"
              f"{f(h, 10, 0)}{f(mi, 9, 0)}{f(hp, 7, 1)}{f(rh, 8, 1)}"
              f"{f(r.get('hitlat'), 10, 1)}{f(r.get('acts'), 10, 0)}"
              f"{f(r.get('opents'), 9, 1)}{f(r.get('sim_ms'), 8)}"
              f"{f(r.get('wall'), 8, 0)}{f(r.get('rss'), 8)}  {r['note']}")
        total_wall += r.get("wall") or 0

peak = measured_peak_rss_gib()
limit = job_limit(peak) if peak else 1
full = 10 * total_wall
print(f"\nshort runs: {total_wall / 3600:.1f} h of wall time in total")
print(f"full runs (100 M + 100 M per core, 10 x the detailed part): "
      f"about {full / 3600:.0f} h of wall time, {full / 3600 / limit:.1f} h "
      f"with {limit} jobs in parallel (plus nothing for the fast-forward: "
      f"the checkpoints are shared)")
