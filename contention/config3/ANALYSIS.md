# Config 3 — attacker + 1 benign SPEC (dual-core): NDC vs Alloy

Out-of-order CPU, 1 attacker core (all 12 aggressor rows, `single=1`) + **1 benign
SPEC CPU2017** co-runner (2 cores). Run twice — `548.exchange2_r` and `508.namd_r`,
the two quietest screened benigns — each on **both** caches. The attacker exits via
`m5_exit` the instant its hammer finishes, so the sim ends while SPEC is still
running: the dump is the contention snapshot.

- Command (NDC, exchange2): `configs/ndc/ndc_contend_se.py --memory ndc16 --cpu o3
  --max-row-accesses 100000 --attacker-cores 1 --spec
  contention/config3/exchange2/procs.json ndc_tests/rp_attack 512 mt 800 4 1 0 0 1 3`
- Alloy / namd: swap `--memory alloy` / the namd `procs.json`. Only those differ (R5).
- Census = **attack phase only** (`m5_reset_stats` after setup; see config1 ANALYSIS).
- Raw captures: `exchange2/run_{ndc,alloy}.txt`, `namd/run_{ndc,alloy}.txt`
  (parsed by `../parse_contention.py`).

## Contiguous-frame fix (read this first)

The attack assumes `channel = page % 4` over a physically **contiguous** buffer.
gem5 SE allocates heap/`mmap` memory lazily (one page per fault), so with a benign
co-runner sharing the frame pool, the benign's faults interleave with the
attacker's and scramble the layout — the 12-row press collapses onto 2 channels.
The attacker buffer now lives in **`.bss`** (`attack_buf` in
`ndc_tests/src/rp_attack.c`), which gem5 maps **contiguously at `initState`, before
simulation** — the same contiguity a real huge-page attacker arranges. This is a
correctness fix for the measurement, not a tuning knob; it restores the 4-channel
spread under contention. (Proof the collapse was an allocation artifact: config 1
and the pre-fix config 3 printed identical aggressor VADDRs yet landed on different
physical banks; with contiguous frames a 2-channel collapse is impossible.)

## Result (RowPress aggressor = acts ≥ 1000 & mean open ≥ 1000 ns; CLEAN = worst ±1 ≤ 2)

### exchange2 (548.exchange2_r)

| | **NDC16** | **Alloy** |
|---|---|---|
| long-open aggressors found | 12 | 27 (scattered) |
| **aggressors past HBM2 1519** | **12 / 12** (acts ~3100) | 5 / 27 |
| mean open | **3185 ns (82% tREFI)** | 1601 ns (41% tREFI) |
| mean dose (acts·open/tREFI) | **2536** | 468 |
| **victim-CLEAN** | **11 / 12** (1 dirty, worst 3) | 20 / 27 (but below threshold) |

### namd (508.namd_r)

| | **NDC16** | **Alloy** |
|---|---|---|
| long-open aggressors found | 12 | 23 (scattered) |
| **aggressors past HBM2 1519** | **12 / 12** (acts ~3100) | 4 / 23 |
| mean open | **3138 ns (80% tREFI)** | 1767 ns (45% tREFI) |
| mean dose (acts·open/tREFI) | **2530** | 501 |
| **victim-CLEAN** | **11 / 12** (1 dirty, worst 3) | 20 / 23 (but below threshold) |

## Reading it — the slide

- **NDC: the attack survives the co-runner.** With either benign, all 12 aggressor
  rows are opened ~3100× (**2× past** the 1519 first-flip count) and held open
  ~3.1–3.2 µs (**80–82% of the 3.9 µs refresh gap**), with **11/12** victims ≤ 2
  (the one "dirty" row is worst = 3, a single-core O3-speculation artifact, not the
  benign). A page's 16 ways share one row, so the 12 pages stay in 12 hard-pressed,
  isolated rows even while a normal program fights for the same cache. This
  reproduces the reference's config-3 NDC numbers (exchange2 ~3277 ns ≈ 84%; namd
  ~3210 ns ≈ 82%).
- **Alloy: the same attack stays diluted under contention.** The identical attack
  scatters over 23–27 longer-ish rows, holds open only ~41–45% of tREFI, and only
  **4–5** of them ever cross 1519 (dose ~470–500, **~5× below** NDC's ~2530).
  `set = line mod S` spreads consecutive lines across consecutive rows, so no row is
  pressed hard enough to matter. Alloy's high "victim-CLEAN" count is **moot** — a
  row is "clean" only because it is pressed too weakly to be an aggressor.
- **Honest caveat.** "Past 1519" and "dose" use the HBM2 first-flip yardstick
  (Olgun DSN'24), not a validated HBM3 flip count; victim acts are **traffic, not
  flips**. The NDC-vs-Alloy *relationship* (concentrate vs dilute) is what the
  comparison establishes, and it holds identically under one benign co-runner.
