#!/usr/bin/env python3
"""Compute, per config, the Alloy attacker effort needed to MATCH NDC's mean
RowPress dose. dose = acts * open/tREFI scales ~linearly with passes (open is
per-activation, ~constant), so passes_to_match = passes_run * NDC_dose/Alloy_dose.
Reports N_passes (vs NDC passes) and N_acts (activation multiplier)."""
import re, sys
TREFI = 3900.0
REPO = "/home/gokul/Downloads/ACA/Project/NDC_code"

# Alloy aggressor row census (dram_interface format)
ALLOY = re.compile(r"row \d+: acts (\d+), mean open (\d+) ns")

def alloy_stats(logpath, passes, acts_min=1000, open_min=1000):
    rows = []
    for ln in open(logpath, errors="replace"):
        m = ALLOY.search(ln)
        if m:
            a, o = int(m.group(1)), int(m.group(2))
            if a >= acts_min and o >= open_min:
                rows.append((a, o))
    if not rows:
        return None
    n = len(rows)
    ma = sum(a for a, o in rows) / n
    mo = sum(o for a, o in rows) / n
    md = sum(a * o / TREFI for a, o in rows) / n
    return dict(n=n, acts=ma, open=mo, dose=md, passes=passes)

# NDC mean values read from the in-tree run_ndc.txt summary lines
NDC = {  # config: (passes, mean_open_ns, mean_dose, n_aggr)
    "1 alone 1c":      (600, 3144, 1905, 12),
    "2 alone multi":   (400, 2479, 2226, 28),
    "3-exchange2":     (800, 3185, 2536, 12),
    "3-namd":          (800, 3138, 2530, 12),
    "4 multi +3":      (800, 2874, 2499, 12),
    "5 multi +benign": (400, 2711, 2310, 24),
}
ALLOY_LOG = {
    "1 alone 1c":      "ndc_runs/aln_alloy_c1h.log",
    "2 alone multi":   "ndc_runs/alnmt_alloy_c2h.log",
    "3-exchange2":     "ndc_runs/aln_alloy_c3exh.log",
    "3-namd":          "ndc_runs/aln_alloy_c3nmh.log",
    "4 multi +3":      "ndc_runs/alnmt_alloy_c4h.log",
    "5 multi +benign": "ndc_runs/alnmt_alloy_c5h.log",
}

print(f"{'config':17} | {'NDC pass/dose/acts':22} | {'Alloy@6000: dose/acts/open':27} | "
      f"{'pass→match':10} | {'N_pass':7} | {'acts→match':10} | {'N_acts':6}")
print("-" * 130)
for cfg, (npass, nopen, ndose, nn) in NDC.items():
    nacts = ndose * TREFI / nopen
    a = alloy_stats(f"{REPO}/{ALLOY_LOG[cfg]}", 6000)
    if not a:
        print(f"{cfg:17} | no alloy aggressors"); continue
    pass_match = a["passes"] * ndose / a["dose"]
    n_pass = pass_match / npass
    acts_match = a["acts"] * ndose / a["dose"]
    n_acts = acts_match / nacts
    print(f"{cfg:17} | {npass:4}p d={ndose:5.0f} a={nacts:5.0f}   | "
          f"d={a['dose']:5.0f} a={a['acts']:5.0f} o={a['open']:4.0f}({100*a['open']/TREFI:2.0f}%) | "
          f"{pass_match:8.0f}  | {n_pass:5.1f}x | {acts_match:8.0f}  | {n_acts:4.2f}x")
