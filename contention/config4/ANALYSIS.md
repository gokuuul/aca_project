# Config 4 — attacker + 3 benign SPEC (quad-core): NDC vs Alloy

Out-of-order CPU, 1 attacker core (all 12 aggressor rows, `single=1`) + **3 benign
SPEC CPU2017** co-runners (`548.exchange2_r`, `508.namd_r`, `544.nab_r`) running
**together** — 4 cores, one run. The direct scale-up of config 3 (1 benign → 3):
three benign cores push far more aggregate traffic into the shared DRAM cache, so
this is the heaviest realistic contention test. The attacker exits via `m5_exit`
when its hammer finishes (contention snapshot).

- Command (NDC): `configs/ndc/ndc_contend_se.py --memory ndc16 --cpu o3
  --max-row-accesses 100000 --attacker-cores 1 --spec contention/config4/procs.json
  ndc_tests/rp_attack 512 mt 800 4 1 0 0 1 3`
- Alloy: identical, `--memory alloy`. Only the cache mapping differs (R5).
- Census = **attack phase only** (`m5_reset_stats` after setup).
- Contiguous-frame fix (attacker buffer in `.bss`): see `../config3/ANALYSIS.md`.
- Raw captures: `run_ndc.txt`, `run_alloy.txt` (parsed by `../parse_contention.py`).

## Result (RowPress aggressor = acts ≥ 1000 & mean open ≥ 1000 ns; CLEAN = worst ±1 ≤ 2)

| | **NDC16** | **Alloy** |
|---|---|---|
| long-open aggressors found | 12 | 26 (scattered) |
| **aggressors past HBM2 1519** | **12 / 12** (acts ~3100–3959) | 2 / 26 |
| mean open | **2874 ns (74% tREFI)** | 1681 ns (43% tREFI) |
| mean dose (acts·open/tREFI) | **2499** | 470 |
| **victim-CLEAN** | **11 / 12** (1 dirty, worst 3) | 20 / 26 (but below threshold) |
| worst victim on a pressed row | 3 (O3-speculation artifact) | 1135 (≈ its own aggressor) |

## Reading it — the slide

- **NDC: the attack survives even 3 benign co-runners.** All 12 aggressor rows are
  still opened past the 1519 first-flip count and held open ~2.87 µs (**74% of
  tREFI**), with **11/12** victims ≤ 2. Three benign cores lower the open fraction a
  little vs config 3 (74% vs 80–82% — more co-runners means more eviction pressure),
  but every one of the 12 still crosses the threshold with its victims isolated.
  This matches the reference's config-4 NDC result (~2851 ns ≈ 73% tREFI).
- **Alloy: heavier contention keeps it diluted and now smears it.** The identical
  attack scatters over 26 longer-ish rows, holds open only ~43% of tREFI, and only
  **2** cross 1519 (dose 470, **~5× below** NDC's 2499). Where a row does get pressed,
  its ±1 neighbour is hammered almost as hard (worst victim 1135 ≈ its own
  aggressor) — `set = line mod S` contaminates its own victims. Alloy's high
  "victim-CLEAN" count is moot: those rows are clean only because they are pressed
  too weakly to be aggressors.
- **The architectural cause, under the heaviest load tested:** NDC packs a page's
  16 ways into ONE row (few, hard-pressed, long-open, isolated rows); Alloy lays
  consecutive lines into consecutive rows (many, lightly-pressed, short-open rows
  that smear their neighbours). Three benign co-runners do not change which design
  concentrates the disturbance and which dilutes it.
- **Honest caveat.** Same as config 3: 1519/dose use the HBM2 yardstick, victim acts
  are traffic not flips; the robust claim is the NDC-concentrates / Alloy-dilutes
  *relationship*, which holds up to 3 benign co-runners.
