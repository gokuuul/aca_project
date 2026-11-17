# Config 2 — attacker alone, MULTI-CORE (24 rows): NDC vs Alloy  [HEADLINE]

Out-of-order CPU, attacker alone (no benign), **5 cores** (4 worker threads, one
per DRAM channel, + 1 coordinator). Each worker presses **6 aggressor rows** on
its own channel in parallel → **24 aggressor rows pressed at once**. Parallel
workers revisit each row sooner after refresh (tighter round trip → higher open
fraction → more activations), so this is the strong attack the single-core
baseline (config 1) cannot match, and it removes the single-core speculation
disturbance.

- Command (NDC): `configs/ndc/ndc_se.py --memory ndc16 --cpu o3 --cores 5
  --max-row-accesses 100000 --track-row-opens ndc_tests/rp_attack 512 mt 400 4 0 0 0 0 6`
- Alloy: identical, `--memory alloy`. Only the cache mapping differs (R5).
- Raw captures: `run_ndc.txt`, `run_alloy.txt` (parsed by `../parse_contention.py`).
- Census = **attack phase only** (`m5_reset_stats` after setup); see config1 ANALYSIS.

## Result (RowPress aggressor = acts ≥ 1000 & mean open ≥ 1000 ns; CLEAN = worst ±1 ≤ 2)

| | **NDC16** | **Alloy** |
|---|---|---|
| long-open aggressors found | 28 ¹ | 36 (scattered) |
| **aggressors past HBM2 1519** | **24 / 24** (acts ~3318) | 12 / 36 |
| mean open | **2479 ns (64% tREFI)** | 1130 ns (29% tREFI) |
| mean dose (acts·open/tREFI) | **2226** | 384 |
| **victim-CLEAN among the 24 aggressors** | **21 / 24** | **0** |
| worst victim on a pressed row | 6414 (bank-6 filler ¹) | 1603 (≈ its own aggressor) |

¹ Besides the 24 aggressors, each channel's filler cluster hammers a bank-6 row
(~6410 acts, 28–1031 ns opens = RowHammer, not the RowPress target); those 4 rows
are dirty by construction and are not aggressors. The 24 aggressors are the
long-open (2676–2764 ns) rows; **21 of 24** have victims ≤ 2 (most exactly 0).

## Reading it — the slide

- **NDC: 24-for-24 parallel RowPress, 21 of them clean.** Every one of the 24
  aggressor rows is opened ~3318× (**2.2× past** the 1519 first-flip count) and
  held open ~2.5 µs (**64% of tREFI**), and **21/24** keep their ±1 victims ≤ 2
  (most are exactly 0). A page's 16 ways share one row, so 24 pages land in exactly
  24 hard-pressed, isolated rows — the disturbance concentrates where an attacker
  wants it. (Multi-core beats the single-core 8/12: spreading the hammer across 4
  cores removes the single-core O3 speculation that dirtied config 1. Reproduces
  the reference's ~22–23/24.)
- **Alloy: the same attack collapses into contaminated noise.** The identical
  binary/passes/reads scatter over 36+ long-ish rows, hold open only ~1130 ns
  (**29% of tREFI**), and **not one is clean** — every pressed row has its ±1
  neighbour hammered almost as hard (worst victim 1603 vs its own aggressor ~1602).
  `set = line mod S` lays consecutive lines into consecutive rows, so the attack
  contaminates its own victims instead of isolating them, and dilutes the per-row
  dose (384) far below NDC's (2226).
- **Consequence for a flip model (HBM2 anchor ~1519 @ full 3.9 µs open):** NDC
  drives 24 rows past the count with long opens and isolated victims; Alloy's rows
  stay softer and every one has a hammered neighbour. NDC concentrates the
  disturbance; Alloy dilutes **and** smears it.
