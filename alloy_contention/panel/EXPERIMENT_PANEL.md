# Alloy RowPress — SPEC contention panel

The Alloy-cache counterpart to the NDC team's SPEC contention panel
(`reference/.../contention/panel/`). Same tiers, same SPEC portfolio, same
placement-block idea; the **attacker is the tuned §4 aligned construction**
(`aln` single-core, `alnmt` multi-core) run against `--memory alloy`, because the
naive page-wise (`mt`) attack self-spoils victims on Alloy (see
`../ALLOY_TUNED_VS_NDC.md`, "Alloy portable").

- Results: `_SUMMARY.md`
- Observation window: `ROI.md`
- Placement blocks: `PLACEMENT.md`

---

## 1. What this panel measures

One scaling story under growing SPEC contention, mirroring the NDC panel:

- **1-core baseline** (attacker alone): clean reference.
- **2-core single** (1 attacker + 1 SPEC): isolates each SPEC benign.
- **4-core mix** (1 attacker + 3 SPEC): heavier contention, one run per triple.
- **8-core parallel** (4-pressing attacker + 4 SPEC): the multi-core attacker
  under load (`alnmt`).

---

## 2. SPEC benchmark portfolio (SPEC CPU2017 rate)

exchange2, namd, nab, imagick, povray, leela, x264 — the same seven the NDC
panel uses; all built under `spec2017/gem5out/benchspec/CPU/`. Each `procs.json`
is generated per cell from those binaries (attacker on core 0; SPEC on the cores
above the attacker block).

---

## 3. Fixed parameters

| Parameter | Value |
|---|---|
| CPU | O3 @ 3.2 GHz |
| Memory model | `alloy` (64 MiB HBM3 DRAM cache, 1 KiB rows, 14 TADs/row) |
| Single-core attacker | `--cores 1`, `aln` mode |
| Parallel attacker | `--attacker-cores 5` (4 workers + coordinator), `alnmt` |
| Row-access cap | 100000 |
| **Passes (matched-activation, per tier)** | **1core/2core 3000 · 4core 12000 · 8core 14000** |

**Pass counts are tuned per tier so avg activations land in NDC's range (~3000),**
not held at a single fixed value — because the §4 `aln` attack's activations/pass
depend on the open regime (~1/pass short-open single-core, ~0.25/pass long-open
contended, ~0.13/pass multi-core). `N_passes` is not a cross-mechanism metric;
**activations are** the comparable work unit (same principle as
`../ALLOY_TUNED_VS_NDC.md`). Resulting avg_acts: single-core ~3150, 4core ~3300,
8core ~2000–2750 — all comparable to the NDC panel's ~2575–3748.

**Open-regime result:** single-core (1core/2core) stays **short-open (~42%)** — with
little contention the attacker re-hammers the row too fast to hold it open, so it
does not cross the 2500 ns RowPress threshold (reported honestly as the baseline).
The **contended 4core (71–80%) and multi-core 8core (56–89%)** tiers reach
**long-open above the threshold** — on Alloy the sustained RowPress condition
*emerges with contention / the multi-core attacker*, and there victims stay 100%
clean at NDC-comparable activations.

---

## 4. Per-cell metrics (`_sum.tsv`)

- **pressed** — aln aggressors (acts ≥ 1000 & mean open ≥ 1000 ns). Our primary
  "the attack delivered to this row" count.
- **pressed2500** — rows held open ≥ 2500 ns (the NDC panel's RowPress
  criterion), for cell-for-cell comparison with their numbers.
- **clean** — of pressed rows, victim-clean (worst ±1 neighbour ≤ 2).
- **avg_open / avg_acts** — mean over pressed rows.
- **benign/bank** — SPEC co-runner DRAM demand (benign cores' L2 misses) ÷ 128
  banks: where/how hard the co-runner hits memory (see
  `../ALLOY_TUNED_VS_NDC.md` "SPEC co-runner footprint").

Note the **open-regime bimodality**: a heavy co-runner (e.g. namd) drives the
aln attack short-open (many shallow pressed rows, high acts, `pressed2500`≈0); a
light one (e.g. exchange2) drives it long-open (few deep rows near tREFI,
`pressed2500`>0). Both keep victims clean. Report pressed + avg_acts together.

---

## 5. Offsets & placement (how each cell is built)

Each tier's attacker offsets come from a **discovery run** (`rp_attack discover`
with `--debug-flags=MMU` to dump the VA→PA map) fed to the selector
(`rp_aln_select.py`). Offsets are co-runner-independent within a tier (verified),
so one selection per (tier, block) feeds every co-runner in it. Placement blocks
b1/b2/b3 shift the selected aggressor base (see `PLACEMENT.md`).

---

## 6. Scope / status

SPEC-only, matching the NDC panel's 2026-12-03 decision. Tooling:
`scratchpad/{rp_aln_select.py, aln_report.py, run_alnpanel.sh, gen_aln_summary.py}`.
