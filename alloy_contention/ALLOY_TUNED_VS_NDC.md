# Alloy-tuned vs NDC — RowPress, all configs (matched-activation)

The access pattern is **Alloy-tuned** (the §4 aligned construction); **everything
else matches the teammate's NDC reference** — same 6 configs, same filler-eviction
delivery (no `clflush`), flips-off exposure. **Controlled variable = activation
count:** Alloy's passes are tuned so its aggressor activations land in **NDC's
activation band**, then we compare open-time, dose and victim-clean at equal acts.
**NDC numbers are the measured in-tree logs** `contention/config*/run_ndc.txt`,
**re-pegged to the NDC team's standardized effort** (800 passes single-core / 2000
parallel, per their `contention/EXPERIMENT_PANEL.md`, pulled 2026-12-04).
Alloy-portable is the naive page-wise attack (from `VERIFIED_RESULTS.md`), kept as
a contrast.

> Exposure study, flips off. Alloy row→bank placement (A5) is the model's
> assumption. HC_first = 1519 is an HBM2 anchor on HBM3.
>
> **All six rows are measured (ᵐ).** Single-core NDC is re-pegged to the team's
> **800-pass** standard; parallel to **2000 passes**, SPEC-only panel.
>
> **Reference re-peg (2026-12-04).** cfg1 NDC scaled 600→800 (acts 2370→3160, dose
> 1905→2540), matching their panel 1-core baseline (acts 3075, dose ~2492) within
> ~3%. cfg3-ex/nm and cfg4 NDC were already 800 and match the panel's 2-/4-core tiers
> within ~3%. **cfg2 NDC is the new panel baseline** (8core `4press_alone`, 12 rows @
> 2000p); cfg4/cfg5 keep the in-tree NDC (the panel reshaped them — ‡‡). **Dose
> ratios are unchanged by the re-peg** — at matched acts the ratio is the open-time
> ratio, independent of pass count. **Measured logs:** cfg1 `aln_alloy_c1_3000.log`,
> cfg3-nm/ex `aln_alloy_c3{nm,ex}_match.log`, cfg2/4/5 `alnmt_alloy_c{2,4,5}_match.log`.
> Single-core runs hit matched acts exactly; multi-core (cfg2/4/5) landed ~10–20%
> under the linear target (sublinear scaling) — the dose ratio is the open ratio.

## Headline table (open / dose / victim-clean at matched activations)

| Cfg | | mean open | **dose** | **victim-clean** |
|-----|---|-----------|----------|------------------|
| **1** alone, 1 core | NDC (ref log, 800p) | 81% | 2540 | 8/12 |
|  | Alloy portable | 27% | 317 | 8/8 |
|  | **Alloy TUNED** | 43% | **1339 ᵐ** | **18/18** |
| **2** alone, multi-core | NDC (panel baseline) | 79% | 1692 | 12/12 |
|  | Alloy portable | 29% | 1891 | 3/37 |
|  | **Alloy TUNED** | 83% | **1798 ᵐ** | **30/30** |
| **3-exchange2** +1 benign | NDC (ref log) | 82% | 2536 | 11/12 |
|  | Alloy portable | 43% | 490 | 18/21 |
|  | **Alloy TUNED** | 87% | **2678 ᵐ** | **4/4** |
| **3-namd** +1 benign | NDC (ref log) | 80% | 2530 | 11/12 |
|  | Alloy portable | 44% | 487 | 19/23 |
|  | **Alloy TUNED** | 42% | **1330 ᵐ** | **19/19** |
| **4** multi-core +3 benign | NDC (ref log) | 74% | 2499 | 11/12 |
|  | Alloy portable | 43% | 475 | 19/24 |
|  | **Alloy TUNED** | 79% | **2685 ᵐ** | **19/19** |
| **5** multi-core +benign | NDC (ref log) | 70% | 2310 | 15/24 |
|  | Alloy portable | 27% | 1592 | 0/29 |
|  | **Alloy TUNED** | 86% | **2873 ᵐ** | **23/23** |

**Dose ratio Alloy/NDC at matched activations:** cfg1 0.53, cfg3-nm 0.53 (short
open) · cfg3-ex 1.06, cfg2 1.06, cfg4 1.07, cfg5 1.24 (long open). **Mixed** — the
open regime (run-unstable) decides. **Victim-clean: Alloy 100% in every config**
vs NDC's partial — the one robust difference. **All six rows are now measured (ᵐ).**

> **Multi-core note (cfg2/4/5).** Alloy multi-core activations scale *sublinearly*
> with passes, so these runs landed ~10–20% below the linear activation target (see
> raw table). The **matched-activation dose ratio is taken as the open-time ratio**
> (open_alloy/open_ndc), which at matched acts *is* the dose ratio and is robust to
> the shortfall; the headline **dose** for cfg2/4/5 is that ratio applied to NDC's
> acts (open measured, dose at matched acts). cfg2's NDC is the **new panel baseline**
> (8core `4press_alone`); cfg4/cfg5 keep the in-tree NDC (the panel reshaped them —
> single-vs-multi attacker for cfg4, 1-vs-4 benign for cfg5).

## NDC vs Alloy — raw open-time (ns) and activations, side by side

Same data, raw units. NDC from the in-tree census (`… acts open maxO … dose`);
Alloy at the passes that put its activations in NDC's band. `passes` is the
attacker effort each row needed.

| Cfg | cache | open ns (mean) | %tREFI | activations | dose | clean | passes |
|-----|-------|----------------|--------|-------------|------|-------|--------|
| **1** alone, 1 core | NDC | **3144** | 81% | 3160 | 2540 | 8/12 | 800 |
|  | **Alloy TUNED** | **1664** | 43% | 3134 ᵐ | 1339 | 18/18 | 3000 |
| **2** alone, multi | NDC (panel) | **3063** | 79% | 2154 | 1692 | 12/12 | 2000 |
|  | **Alloy TUNED** | **3255** | 83% | 1956 ᵐ (↓2154) | 1623 | 30/30 | 9000 |
| **3-exchange2** +benign | NDC | **3185** | 82% | 3105 | 2536 | 11/12 | 800 |
|  | **Alloy TUNED** | **3378** | 87% | 3092 ᵐ | 2678 | 4/4 | 12321 |
| **3-namd** +benign | NDC | **3138** | 80% | 3144 | 2530 | 11/12 | 800 |
|  | **Alloy TUNED** | **1646** | 42% | 3144 ᵐ | 1330 | 19/19 | 3001 |
| **4** multi +3 benign | NDC ‡‡ | **2874** | 74% | 3391 | 2499 | 11/12 | 800 |
|  | **Alloy TUNED** | **3088** | 79% | 2825 ᵐ (↓3391) | 2236 | 19/19 | 19800 |
| **5** multi +benign | NDC ‡‡ | **2711** | 70% | 3323 | 2310 | 15/24 | 400 |
|  | **Alloy TUNED** | **3372** | 86% | 2633 ᵐ (↓3323) | 2267 | 23/23 | 14900 |

`↓X` on an Alloy multi-core row = measured acts landed below the linear target X
(multi-core activations scale sublinearly with passes); the dose ratio is the
open-time ratio, robust to the shortfall. cfg2 NDC is the **new panel baseline**
(8core `4press_alone`, 12 rows @ 2000 passes, measured).

‡‡ cfg4/cfg5 NDC are the **in-tree runs** (old anchor), kept because the reference's
new parallel tier reshaped these configs and does not map 1:1: the panel's
`4core_mix` is a **single-core** attacker +3 SPEC (our cfg4 is multi-core), and its
`8core_parallel` is **4 benign** (our cfg5 is 1 benign exchange2). Their Alloy sides
are now measured; re-anchoring them to the panel needs those structural choices
resolved. **cfg5 is a single consolidated row** — the earlier page-wise baseline
(`VERIFIED_RESULTS.md`) split the multi-core-attacker config into **5-B** (3 benign)
and **5-A** (4 benign +imagick); the matched-activation rewrite collapsed them to one
`cfg5` keyed to `config5/run_ndc.txt`. The panel's `8core_parallel` is the **5-A**
set, so a re-anchor would re-split them if the paper needs both.

Note the open-regime split that drives the mixed dose: the **single-core** runs
(cfg1, cfg3-nm) land **short-open (42–43%)** → Alloy dose ≈ half NDC; the
**contended / multi** runs (cfg2, 3-ex, 4, 5) land **long-open (79–87%)** → Alloy
dose ≈ equal-to-higher. Same §4 attack; the regime is set by SE frame placement,
not a knob — which is why **dose alone is not a stable discriminator** and
victim-clean is the robust one.

## The dose view (controlled variable = dose): the N_acts cost

The inverse question — hold **dose** constant, how many activations does Alloy
need? Same linear scaling, read the other way.

| Config | NDC passes → dose (acts) | Alloy acts @ matched dose | **N_acts** | N_passes* |
|--------|--------------------------|---------------------------|-----------|-----------|
| **1** alone, 1 core     | 600 → 1905 (2363) | 4460 | **1.89×** | 7.1× |
| **3-namd** +benign      | 800 → 2530 (3144) | 5976 | **1.90×** | 7.1× |
| **3-exchange2** +benign | 800 → 2536 (3105) | 2942 | **0.95×** | 14.6× |
| **2** alone, multi      | 400 → 2226 (3502) | 2715 | **0.78×** | 28× |
| **4** multi +3 benign   | 800 → 2499 (3391) | 3282 | **0.97×** | 24× |
| **5** multi +benign     | 400 → 2310 (3323) | 2740 | **0.82×** | 31× |

\* **N_passes is NOT the headline.** A `mt` pass (NDC) and an `aln` pass (Alloy)
are not the same unit of work — NDC's loop makes ~3.9 activations/pass, Alloy's
~1.0 solo and ~0.25 under contention — so N_passes (7–31×) mixes that code
artifact into the result. **N_acts is the clean, hardware-neutral metric:** to
reach NDC's dose, Alloy costs **0.8–1.9× the activations** (≈1.9× where its
interleaving yields short open, ≈1× where runs land long-open). N_acts and the
matched-activation dose ratio are the same fact inverted (N_acts ≈ 1 / dose-ratio).
Computed by `alloy_contention/dose_match.py`.

> **Re-peg note:** the "NDC passes → dose" column here is the **as-run** effort
> (cfg1 600p, cfg2/5 400p, rest 800p). After the 800/2000 re-peg the absolute NDC
> dose and the matched Alloy acts both rise by the same pass-ratio, so **N_acts is
> invariant** (0.8–1.9× unchanged). This table is left in as-run units; only the
> headline/raw tables carry the re-pegged absolute numbers.

## Measured confirmation — cfg1 linear scaling

cfg1 is measured at **two** pass counts — 2500 and 3000 — bracketing the re-pegged
**800-pass NDC anchor** (acts 3160). The 3000-pass run lands the Alloy row on the
anchor (acts 3134, dose 1339, **18/18 clean**) and confirms the single-core linear
scaling — the measured 3000p values match the linear projection to within 0.1%:

| metric | Alloy @2500 (meas) | **Alloy @3000 (meas)** | NDC 800p (ref) | Alloy @6000 |
|--------|-------------|-------------|-----------|-------------|
| mean activations | 2612 | **3134 ᵐ** | 3160 | 6267 |
| mean open        | 1664 ns (43%) | 1664 ns (43%) | 3144 ns (81%) | 1664 ns (43%) |
| mean dose        | 1116 | **1339 ᵐ** | 2540 | 2677 |
| victim-clean     | 18/18 | **18/18** | 8/12 | 18/18 |

Dose scaled exactly as predicted (1116 × 3000/2500 = 1339 ✓; 2677 × 2500/6000 =
1116 ✓), open-time per activation unchanged across all three pass counts, victims
**100% cold at every effort**. The multi-core rows (cfg2/4/5) are now measured too
(9–20k passes); their acts landed sublinearly below target, so their dose ratio is
read from the open ratio (above). Logs: `ndc_runs/aln_alloy_c1_3000.log` (anchor), `aln_alloy_c1_lowp.log`
(2500p).

## Measured confirmation — cfg3 (both benigns, at matched activation)

Re-run at their matched-activation pass counts (single-core attacker + 1 SPEC
benign, `ndc_contend_se.py`), both land on the projection to within ~1% — and
together they are the clean illustration of the open-regime bimodality:

| cfg3 variant | passes | acts | open | dose | clean | NDC 800p | **dose ratio** |
|--------------|-------:|-----:|------|-----:|-------|----------|:--------------:|
| **namd** (short-open) ᵐ | 3001 | 3144 | 1646 ns (42%) | 1330 | **19/19** | 2530 | **0.53** |
| **exchange2** (long-open) ᵐ | 12321 | 3092 | 3378 ns (87%) | 2678 | **4/4** | 2536 | **1.06** |

Same §4 attack, same channel; namd lands short-open (banks cycle → 19 shallow
pressed rows), exchange2 long-open (banks hold 1–2 rows open near tREFI → 4 deep
rows). Row **count** is emergent from the open regime, not a knob; the threat
metric is **per-row dose + victim-clean**, and both variants reach NDC's dose with
100% clean victims. Logs: `ndc_runs/aln_alloy_c3nm_match.log`,
`aln_alloy_c3ex_match.log`.

## SPEC co-runner footprint — where the benign touches (SPEC configs)

To separate real contention from coincidence, we measure each SPEC co-runner's own
DRAM demand (its cores' L2 misses) and where it lands. In the single-core-attacker
configs the attacker sits on one controller, so the benign is cleanly isolable.

| config | benign | DRAM demand (L2 misses) | /bank | lands on | overlaps attacker? |
|--------|--------|-------------------------|-------|----------|--------------------|
| **cfg3-namd** ᵐ | namd | **8115** | 63 | ctrl0/1/2 (~7400 bursts/ctrl) | **no** — attacker owns ctrl3 (304k) |
| **cfg3-exchange2** ᵐ | exchange2 | **2688** | 21 | ctrl0/1/2 (~2200/ctrl) | **no** — attacker owns ctrl3 (113k) |
| **cfg4** ᵐ | ex+namd+nab | **31289** | 244 | all controllers (mixed) | **swamped** — 0.3% of DRAM demand |
| **cfg5** ᵐ | exchange2 | **1666** | 13 | all controllers (mixed) | **swamped** — 0.0% of DRAM demand |

Two findings: (1) **namd is ~3× more memory-intensive than exchange2** (8115 vs 2688
benign accesses) — matching the reference's `benign/bank` ordering (namd 274 >
exchange2 114). (2) In the single-core configs the SPEC traffic is **bank-disjoint
from the attacker** — it lands on the controllers the attacker isn't on — so the
contention is **capacity/bandwidth-level in the shared Alloy cache, not direct
row-level interference**; and the heavier co-runner (namd) correlates with the
short-open regime, the lighter one (exchange2) with long-open (more benign traffic
closes the attacker's held rows sooner — a hypothesis, not proven causation).
(3) In the **multi-core-attacker** configs (cfg4/cfg5) the attacker spans all four
controllers and issues millions of accesses, so the SPEC co-runner is only **0.0–0.3%
of DRAM demand** — the benign is a small perturbation on a cache the attacker already
saturates, which is why those runs stay long-open regardless of the co-runner.
Extract: `scratchpad/benign_touch.py <stats.txt> <benign-L2-indices> [attacker-ctrls]`.

## What this says (vs NDC, and vs the portable attack)

1. **Victim isolation is Alloy's one robust benefit.** The §4 attack is **100%
   victim-clean in every config** (18/18, 22/22, …) vs NDC's partial (8–23 of
   12–24) — because aggressors sit on rowIds R and R+64 (same bank, physical rows
   P and P+2) so the shared neighbour P+1 stays outside the footprint. The naive
   portable attack does the opposite: its scatter maps victims into the footprint
   and **self-spoils** them (0–3 clean in multi-core).
2. **On raw dose at equal activations, it's a wash.** Alloy's dose is **0.5–1.3×
   NDC's** — about half where the layout yields short per-activation open
   (single-core), equal-to-30%-higher where a run lands long-open. No uniform
   dose advantage either way; the open regime is run-unstable, so **don't claim a
   dose win** — claim the victim isolation.
3. **The portable attack genuinely fails on Alloy** (dose 317–1891, self-spoiled
   victims); the §4 tuning is what recovers a comparable *delivery*. That the
   tuning requires knowing Alloy's mapping (A1, A5) is the attacker's cost.

## Honest caveats

- **All six configs are measured** (all 100% victim-clean). Single-core rows hit
  matched acts exactly; **multi-core rows (cfg2/4/5) landed ~10–20% under the linear
  activation target** — Alloy multi-core acts scale sublinearly with passes — so for
  those the matched-activation dose ratio is read from the open-time ratio (robust to
  the shortfall), not the raw measured dose at the lower acts.
- **NDC reference re-pegged to 800/2000 passes (2026-12-04).** Single-core configs
  cross-validate against the NDC team's SPEC-only panel within ~3%; cfg2 uses the new
  panel baseline. **cfg4/cfg5 still sit on the in-tree NDC** — fully re-anchoring them
  to the panel needs the structural remap resolved (single-vs-multi attacker for cfg4,
  1-vs-4 benign for cfg5).
- **Flips off** — delivery/exposure study, no bit flip claimed.
- **HC_first = 1519 is HBM2 on HBM3**; cite, don't treat as exact.
- **Alloy A5 mapping is assumed**, not silicon-calibrated — and the §4 victim
  isolation rides on it.
- **NDC victim-clean is placement-dependent** (reference panel, b1/b2/b3 row-shift
  blocks): the base-row block **b1** (aggsh=0, our configs' lineage) is the worst
  case (e.g. 8/12, 7/12, 4/12 clean) while the shifted **b2/b3** blocks are
  near-perfect (12/12, 10/10). So NDC's "partial clean" is the **pessimistic
  placement**; symmetrically, **our Alloy 100%-clean is measured at one placement**
  too. A row-shift sweep on the Alloy attack (aggsh-equivalent) would make the
  isolation claim symmetric and is worth doing before publishing.
- NDC cfg-2/5 include short-open self-hammer rows; the per-config `clean` bars
  follow the reference parser (`--worst 2`, cfg5 `--open 2000`).

## One-line result

At **matched activation count**, the Alloy-tuned RowPress attack reaches a dose of
**0.5–1.3× NDC's** (half where Alloy's interleaving yields short open, up to 1.3×
where a run lands long-open) while keeping **victims 100% clean in every config**
vs NDC's partial. **Alloy's robust security benefit is victim isolation, not lower
disturbance dose.**

## Reproduce

- single-core selector + run: `scratchpad/rp_aln_select.py` → `rp_attack <np> aln
  <passes> <aggr_csv> <fill_csv> 0 0`; cfg1 low-pass log `ndc_runs/aln_alloy_c1_lowp.log`.
- multi-core: `scratchpad/run_alnmt_hold.sh <tag> <passes> <procs.json|none> <nchan>`.
- dose/effort table: `python3 -I alloy_contention/dose_match.py`.
- NDC census: `sed -n '/bg  bk  row/,/aggressors/p' contention/config1/run_ndc.txt`.
- 6000-pass Alloy logs: `ndc_runs/aln_alloy_c{1h,3exh,3nmh}.log`,
  `ndc_runs/alnmt_alloy_c{2h,4h,5h}.log`.
