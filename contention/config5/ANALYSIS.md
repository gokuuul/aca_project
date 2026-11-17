# Config 5 — multi-core attacker + benign SPEC: NDC vs Alloy  (our extension)

Out-of-order CPU, the **multi-core attacker** (config 2: 4 pthread workers, one per
DRAM channel, `single=0`, 24 aggressor rows) running **together with 1 benign SPEC
CPU2017** co-runner (`548.exchange2_r`) — 6 cores (5 attacker + 1 benign). This is
the project's own extension: no prior work runs a *parallel* attacker next to a
benign load, so it is reported honestly as our variant, not a standard setup. It is
the multi-core (config 2) analogue of config 3.

- Command (NDC): `configs/ndc/ndc_contend_se.py --memory ndc16 --cpu o3
  --max-row-accesses 100000 --attacker-cores 5 --spec contention/config5/procs.json
  ndc_tests/rp_attack 512 mt 400 4 0 0 0 1 6`
- Alloy: identical, `--memory alloy`. Only the cache mapping differs (R5).
- `single=0` → multi-core attacker; `exit_when_done=1`; `aggpc=6` → 24 rows.
- Census = attack phase only; attacker buffer in `.bss` (contiguous frames) — see
  `../config3/ANALYSIS.md`. Raw captures: `run_ndc.txt`, `run_alloy.txt`.

## Result (RowPress aggressor = acts ≥ 1000; CLEAN = worst ±1 ≤ 2)

The multi-core run presses 24 long-open aggressors plus short-open filler rows; the
NDC table uses the long-open cut (mean open ≥ 2000 ns) to isolate the 24 true
RowPress aggressors from the ~4 short-open RowHammer fillers (the looser ≥1000 ns
cut flags 28). Alloy has no such clean set, so it uses ≥1000 ns.

| | **NDC16** | **Alloy** |
|---|---|---|
| RowPress aggressors (long open) | 24 | 40 (scattered) |
| **aggressors past HBM2 1519** | **24 / 24** (acts ~3323) | 11 / 40 |
| mean open | **2711 ns (70% tREFI)** | 1096 ns (28% tREFI) |
| mean dose (acts·open/tREFI) | **2310** | 368 |
| **victim-CLEAN** | **23 / 24** | **2 / 40** |

## Reading it — the slide

- **NDC: a parallel 24-row attack survives benign contention essentially
  unchanged.** All 24 aggressors stay past the 1519 flip count, held open ~70% of
  tREFI, with 23/24 victims isolated — compare config 2 (attacker alone): 24/24,
  ~64% tREFI, 21/24 clean. Adding a benign co-runner barely dents the multi-core
  attack (if anything it is marginally cleaner — spreading the hammer across 4
  cores removes single-core speculation noise, and the lone benign cannot evict 24
  rows being revisited every few hundred ns). The 24 aggressor pages land in 24
  hard-pressed, isolated rows across all 4 channels even with a 6th core fighting
  for the cache.
- **Alloy: diluted and smeared, same as config 2.** The identical attack scatters
  over 40 rows, holds open only ~28% of tREFI (dose 368, ~6× below NDC), only 11
  cross 1519, and **2/40** are clean — every pressed row hammers its own ±1
  neighbour. The benign co-runner changes nothing about Alloy's behaviour.
- **Takeaway:** at the heaviest attack intensity we run (parallel multi-core) and
  with a real co-runner, NDC still concentrates the disturbance into 24 clean
  aggressors and Alloy still dilutes + smears it. Contention does not rescue NDC.
- **Honest caveat:** same as configs 3/4 — 1519/dose use the HBM2 yardstick,
  victim acts are traffic not flips; the robust claim is the concentrate-vs-dilute
  relationship, which holds under a parallel attacker + benign load. Only 1 benign
  co-runner was used (6 cores); scaling to more benign cores is future work.
