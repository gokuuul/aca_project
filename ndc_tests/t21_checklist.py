#!/usr/bin/env python3
"""T2.1: Table III checklist from a gem5 config.ini.

Prints every NDC_TASK Section 5 value next to the value gem5 actually used
(read from config.ini), and OK / DIFF. Without --config it first runs a
short 8-core SE simulation of the Table III system (configs/ndc/ndc_se.py,
DRAM cache memory) to produce one.

Usage: ndc_tests/t21_checklist.py [--config path/to/config.ini]
"""

import argparse
import configparser
import os
import subprocess
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
GEM5 = os.path.join(REPO, "build/X86/gem5.opt")

KIB, MIB, GIB = 1024, 1024 ** 2, 1024 ** 3


def load(path):
    cp = configparser.ConfigParser(interpolation=None, strict=False)
    cp.optionxform = str
    cp.read(path)
    return cp


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config")
    args = ap.parse_args()
    path = args.config
    if not path:
        out = os.path.join(os.environ.get("NDC_TEST_OUT",
                                          os.path.join(REPO, "ndc_runs/t21")),
                           "se8")
        subprocess.run(
            [GEM5, "-d", out, os.path.join(REPO, "configs/ndc/ndc_se.py"),
             "--memory", "dram_cache", "--cores", "8",
             os.path.join(REPO, "ndc_runs/bin/pchase"), "cycle", "16384",
             "1000"],
            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
        path = os.path.join(out, "config.ini")
    c = load(path)

    rows = []           # (item, required, actual, ok)

    def check(item, required, actual, ok):
        rows.append((item, str(required), str(actual), ok))

    def all_same(sections, key):
        vals = {c[s].get(key) for s in sections}
        return vals.pop() if len(vals) == 1 else f"MIXED {sorted(vals)}"

    secs = c.sections()
    # O3 cores: board.processor.coresN.core (SE) or, with a switchable
    # KVM -> O3 processor (FS), board.processor.switchN.core
    cores = [s for s in secs if s.startswith("board.processor.")
             and s.endswith(".core") and c[s].get("type") == "BaseO3CPU"]
    caches = [s for s in secs if c[s].get("type") == "Cache"]
    l1i = [s for s in caches if ".l1i-cache-" in s]
    l1d = [s for s in caches if ".l1d-cache-" in s]
    l2 = [s for s in caches if ".l2-cache-" in s]
    managers = sorted(s for s in secs if c[s].get("type") == "PolicyManager")
    hbm_ifs = sorted(s for s in secs if s.startswith("board.memory.loc_mem_ctrls")
                     and c[s].get("type") == "DRAMInterface")
    ddr = "board.memory.far_mem_ctrl.dram"

    # --- cores ---
    period = int(c["board.clk_domain"]["clock"])
    check("cores", 8, len(cores), len(cores) == 8)
    check("core type", "X86 O3", all_same(cores, "type"),
          all_same(cores, "type") == "BaseO3CPU")
    check("core clock", "3.2 GHz", f"{period} ps = {1e3 / period:.4f} GHz "
          "(1 ps tick resolution)", period in (312, 313))
    for key in ("fetchWidth", "decodeWidth", "renameWidth", "dispatchWidth",
                "issueWidth", "wbWidth", "commitWidth"):
        v = all_same(cores, key)
        check(f"O3 {key}", 8, v, v == "8")
    v = all_same(cores, "numROBEntries")
    check("O3 ROB entries", 192, v, v == "192")
    for key in ("LQEntries", "SQEntries", "numPhysIntRegs",
                "numPhysFloatRegs"):
        check(f"O3 {key} (gem5 default)", "-", all_same(cores, key), True)
    bp = c[cores[0]]["branchPred"]
    check("O3 branch predictor (gem5 default)", "-",
          c[bp].get("type") + " / " + c[c[bp]["conditionalBranchPred"]]
          .get("type"), True)

    # --- caches ---
    def cache_rows(name, group, size, assoc, lat, ltu):
        check(f"{name} count", 8, len(group), len(group) == 8)
        v = all_same(group, "size")
        check(f"{name} size", f"{size // KIB} KiB", v, v == str(size))
        v = all_same(group, "assoc")
        check(f"{name} assoc", assoc, v, v == str(assoc))
        t, d = all_same(group, "tag_latency"), all_same(group, "data_latency")
        check(f"{name} lookup (tag = data, parallel; load-to-use {ltu} "
              "cycles measured by T2.2, ASSUMPTIONS A2.12)", f"{lat} cycles",
              f"tag {t}, data {d}", t == d == str(lat))
        v = all_same(group, "prefetcher")
        check(f"{name} prefetcher", "none", v, v == "Null")

    cache_rows("L1I", l1i, 32 * KIB, 8, 3, 4)
    cache_rows("L1D", l1d, 32 * KIB, 8, 3, 4)
    cache_rows("L2 (private)", l2, 256 * KIB, 8, 5, 12)
    # the FS X86Board adds the stdlib 1 KiB I/O cache for disk DMA; it is
    # not a level of the CPU cache hierarchy
    other = [s for s in caches if s not in l1i + l1d + l2
             and not s.endswith(".iocache")]
    check("other SRAM caches (no L3, no walk cache)", "none",
          other or "none", not other)
    mb = "board.cache_hierarchy.membus"
    check("system crossbar = point of coherence", "true",
          c[mb].get("point_of_coherency"),
          c[mb].get("point_of_coherency") == "true")
    check("snoop filter", "present", c[mb].get("snoop_filter"),
          c[mb].get("snoop_filter", "Null") != "Null")

    # --- DRAM cache ---
    check("DRAM cache managers (one per HBM3 channel)", 4, len(managers),
          len(managers) == 4)
    size = sum(int(c[m]["dram_cache_size"]) for m in managers)
    check("DRAM cache size", "1 GiB", f"{size // MIB} MiB", size == GIB)
    for i, m in enumerate(managers):
        r = c[m]["range"]
        check(f"manager {i} range (PA[13:12] = {i})",
              f"0:2GiB, masks 4096/8192, match {i}", r,
              r == f"0:{2 * GIB}:{i}:4096:8192")
    for key, want in (("loc_mem_policy", "CascadeLakeNoPartWrs"),
                      ("orb_max_size", "128"), ("crb_max_size", "32"),
                      ("static_frontend_latency", "10000"),
                      ("static_backend_latency", "10000"),
                      ("always_hit", "false"), ("always_dirty", "false")):
        v = all_same(managers, key)
        check(f"manager {key}", want, v, v == want)

    check("HBM3 pseudo-channels", 8, len(hbm_ifs), len(hbm_ifs) == 8)
    pc_bytes = sum(int(c[s]["device_size"]) for s in hbm_ifs)
    check("HBM3 capacity (8 x device_size)", "1 GiB",
          f"{pc_bytes // MIB} MiB", pc_bytes == GIB)
    hbm_want = {
        "tCK": "625", "tBURST": "1250", "tCCD_L": "2500", "tCL": "7500",
        "tRCD": "7500", "tRP": "7500", "device_rowbuffer_size": "1024",
        "device_bus_width": "32", "burst_length": "8",
        "banks_per_rank": "16", "bank_groups_per_rank": "4",
        "page_policy": "open_adaptive",
    }
    for key, want in hbm_want.items():
        v = all_same(hbm_ifs, key)
        check(f"HBM3 {key}", want, v, v == want)
    for key in ("tRAS", "tRCD_WR", "tCWL", "tRRD", "tXAW", "tWR", "tRTP",
                "tWTR", "tWTR_L", "tRTW", "tRFC", "tREFI", "tCCD_L_WR",
                "max_accesses_per_row"):
        check(f"HBM3 {key} (ASSUMPTIONS A2.3/A2.4/A2.6)", "-",
              all_same(hbm_ifs, key), True)
    v = all_same(hbm_ifs, "null")
    check("HBM3 interfaces timing-only (baseline, A2.2)", "true", v,
          v == "true")
    rngs = sorted(c[s]["range"] for s in hbm_ifs)
    check("HBM3 PC ranges: own 128 MiB half of [0,256MiB), bit 6",
          "0:256MiB:0:64 / 0:256MiB:1:64",
          f"{rngs[0]} ... {rngs[-1]}",
          set(rngs) == {f"0:{256 * MIB}:0:64", f"0:{256 * MIB}:1:64"})

    # --- main memory ---
    d = c[ddr]
    ddr_bytes = int(d["device_size"]) * int(d["devices_per_rank"]) * \
        int(d["ranks_per_channel"])
    check("DDR4 capacity", "2 GiB", f"{ddr_bytes // MIB} MiB",
          ddr_bytes == 2 * GIB)
    for key, want in (("tCK", "625"), ("tBURST", "2500"), ("tCL", "15000"),
                      ("tRCD", "15000"), ("tRP", "15000"),
                      ("ranks_per_channel", "1"),
                      ("addr_mapping", "RoRaBaCoCh")):
        check(f"DDR4 {key}", want, d.get(key), d.get(key) == want)
    sched = c["board.memory.far_mem_ctrl"].get("mem_sched_policy")
    check("DDR4 scheduling", "frfcfs", sched, sched == "frfcfs")
    delay = c["board.memory.far_bridge"].get("delay")
    check("link to main memory (bridge, each way)", "30 ns", f"{delay} ps",
          delay == "30000")

    # --- what the guest sees: only the managers are in the address map,
    # together 2 GiB (the HBM is a cache, not extra memory) ---
    mapped = sorted(s for s in secs if c[s].get("in_addr_map") == "true")
    check("memories in the address map", "the 4 managers",
          " ".join(m.split(".")[-1] for m in mapped), mapped == managers)
    # first range = main memory (an FS X86Board adds a 1 MiB range at 3 GiB
    # for its devices)
    rng = c["board"].get("mem_ranges").split()[0]
    check("memory size seen by the system", f"0:{2 * GIB} (2 GiB)", rng,
          rng == f"0:{2 * GIB}")

    w = max(len(r[0]) for r in rows)
    bad = 0
    for item, req, act, ok in rows:
        bad += not ok
        print(f"{item:{w}}  {req:>32}  {act:>40}  {'OK' if ok else 'DIFF'}")
    print("T2.1", "PASS" if bad == 0 else f"FAIL ({bad} DIFF)")
    sys.exit(0 if bad == 0 else 1)


if __name__ == "__main__":
    main()
