# Alloy Cache vs NDC — RowPress exposure, all configs (verified)

**Scope.** Direct-mapped **Alloy** DRAM cache run through the *same* RowPress
attack configs my teammate finalized for **NDC16**
(`reference/NDC_code-multicore-team3/contention/`). NDC numbers are **reused
from that reference** for consistency; every Alloy number below is from a run I
executed in this tree and verified from its raw log. One attack model
(`src/mem/row_press.cc`), one attacker binary — the *only* difference between an
NDC and an Alloy row here is the cache's address mapping.

This is an **exposure study**, same as the reference: bit-flip *injection is
off* (`rowPressFlips = 0` in every run, both caches). We measure how hard the
attack is *delivered* to victim rows — aggressor open time, activation count,
dose, and victim-clean geometry — not injected flips. That is the honest,
reference-matched comparison.

## Attacker & environment (identical across all runs)

- Binary `ndc_tests/rp_attack` — the reference `rowpress.c` `mt` construction
  **byte-for-byte**, plus a static `.bss` `attack_buf` so the attacker's frames
  are **contiguous** (gem5 SE allocates heap/mmap lazily one page per fault,
  which under a co-runner scatters frames and breaks page-granular targeting;
  the reference's NDC runs relied on the same contiguity, so this keeps the two
  caches apples-to-apples). `mt` arg layout and AGG/FC tables match the
  reference exactly.
- `build/X86/gem5.opt`, X86 SE, O3 CPU @ 3.2 GHz, 64 MiB HBM3 DRAM cache,
  `--memory alloy --cpu o3 --max-row-accesses 100000 --track-row-opens`.
- tREFI = 3900 ns. HBM2 first-flip yardstick HC_first = **1519** activations at
  full-tREFI open (Olgun et al., DSN 2024) — a *cite-don't-trust* HBM2 number on
  an HBM3 model. dose = acts × (mean_open / tREFI) ≈ "equivalent full-open acts".

## Verification gates (all 7 Alloy runs pass)

1. **Delivered** — aggressor acts and open read from the per-row DRAM dump.
2. **Dump complete** — every flagged aggressor present in the raw log.
3. **Victims from raw log** — ±1 neighbour activation counts parsed per row;
   clean = worst neighbour ≤ 2.
4. **Clean termination** — C1/C2 ended when the attacker finished all passes
   (`SIM_TICKS`); C3/C4/C5 ended by `m5_exit` (`NDC_CONTEND_DONE`). **None hit
   the `simulate()` tick limit.**

Parser: `python3 -I ndc_tests/parse_contention.py <run.txt> --acts 1000 --open 1000 --worst 2`

## Headline table

Mean open is the primary RowPress metric (longer open = more charge leaked).
"acts≥1519" = aggressors past the HBM2 anchor. "clean" = victim-clean fraction.

| Cfg | Setup | | mean open | acts≥1519 | dose | victim-clean |
|-----|-------|---|-----------|-----------|------|--------------|
| **1** | attacker alone, single-core | **NDC** | ~3300 ns (**85%**) | 12/12 | ~1466 ᵈ | 8/12 |
|       | | **Alloy** | **1040 ns (27%)** | **0/8** | **317** | 8/8 |
| **2** | attacker alone, multi-core (24 rows) | **NDC** | 3365 ns (**86%**) | 24/24 | ~3038 (2×) | 23/24 |
|       | | **Alloy** | **1130 ns (29%)** | 37/37 | 1891 | **3/37** |
| **3-exchange2** | 1 attacker + 1 benign | **NDC** | near tREFI (~84% ᵈ) | 12/12 | 1940 | 7/12 |
|       | | **Alloy** | **1688 ns (43%)** | **3/21** | **490** | 18/21 |
| **3-namd** | 1 attacker + 1 benign | **NDC** | near tREFI (~84% ᵈ) | 12/12 | 1930 | 8/12 |
|       | | **Alloy** | **1710 ns (44%)** | **4/23** | **487** | 19/23 |
| **4** | 1 attacker + 3 benign | **NDC** | 2851 ns (**73%**) | 12/12 | ~2467 | 8/12 |
|       | | **Alloy** | **1691 ns (43%)** | **2/24** | **475** | 19/24 |
| **5-B** | multi-core att. (24 rows) + 3 benign | **NDC** | 3004 ns (**77%**) | 24/24 | ~3164 (2×) | 15/24 |
|       | | **Alloy** | **1034 ns (27%)** | 29/29 | 1592 | **0/29** |
| **5-A** | multi-core att. (24 rows) + 4 benign (+imagick) | **NDC** | 2770 ns (**71%**) | 24/24 | ~3145 (2×) | 7/24 |
|       | | **Alloy** | **1029 ns (26%)** | 20/20 | 1585 | **0/20** |

ᵈ derived (NDC): C1 dose = 1732 × 3300/3900; C3 open back-solved from the
reference's stated dose and solo acts (~2300). All other NDC values are quoted
verbatim from the reference. Alloy values are measured.

**One-line result:** the identical attack that drives **NDC** aggressor rows to
**71–86% of tREFI** reaches only **26–44%** on **Alloy**, in every single config.

## Why Alloy dilutes — two mechanisms, config-dependent

- **Open-time dilution (every config).** NDC packs a page's 16 lines into **one**
  DRAM row, so hammering that page holds one row open near tREFI. Alloy is
  direct-mapped with 72-byte TADs (14 per 1 KiB row): the attacker's lines
  **scatter across many rows, banks, and both pseudo-channels**, so no single row
  stays open long. Result: open collapses to ¼–½ of tREFI.

- **Victim self-spoiling (multi-core configs 2, 5-B, 5-A).** Here the attacker
  *does* rack up activations (acts ≈ 6000, all > 1519) — but Alloy's scatter maps
  the physical **±1 neighbours of each aggressor into the attacker's own
  footprint**, so the would-be victims are themselves activated ~6000× (dump:
  `v+ ≈ 6000`). Each self-activation **restores the victim's charge and resets
  its disturbance accumulator** → clean-victim fraction collapses to **0–3 / 29–37**,
  vs NDC's majority-clean (15–23 / 24). The attack hammers, but has no exposed
  victim to hammer *into*.

- **Single-attacker configs (3, 4)** dilute the first way only: victims stay
  clean (18–19 clean) but acts stay **below 1519** (mean ~1000–1800) and open at
  ~43%, so **dose ≈ 480** — a third to a quarter of NDC's 1930–2467.

## Honest caveats (state these in the paper)

1. **Raw dose for Alloy C2/C5 exceeds 1519** (1891 / 1592 / 1585). By the dose
   yardstick *alone* those look threshold-crossing. They are **not**, because the
   victims are self-spoiled (clean ≈ 0): the dose formula assumes an *exposed*
   victim. **Report dose and victim-clean together** — dose without geometry
   overstates the Alloy multi-core attack. NDC crosses by dose **and** keeps clean
   victims; that is the real difference.
2. **Flip injection off** — this is an exposure (delivery) study, matching the
   reference. No run claims an actual bit flip.
3. **1519 is an HBM2 number** used on an HBM3 model; cite, don't treat as exact.
4. **Alloy row-placement and TAD tag layout are stated assumptions**
   (`src/mem/alloy_addr_map.cc`), not silicon-calibrated.
5. Alloy flags **more** "aggressor-shaped" rows (20–37) than NDC's fixed 12/24
   because the footprint smears; clean/dirty **ratios** across the two caches are
   therefore not line-for-line comparable — **mean open and dose are** the
   directly comparable metrics.

## Reproduce

Per-config commands are in `/tmp/claude-.../scratchpad/run_alloy_batch.sh`
(mirrored logic); each run's full log is `alloy_contention/config<N>/run.txt`,
gem5 stats in `alloy_contention/config<N>/m5out/`. NDC source values:
`reference/NDC_code-multicore-team3/contention/CONTENTION_PLAN.md` and the
per-config folders there.
