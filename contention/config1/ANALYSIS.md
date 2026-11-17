# Config 1 — attacker alone, SINGLE-CORE (12 rows): NDC vs Alloy

Out-of-order CPU, attacker alone (no benign), 1 core. One core hammers all 12
aggressor rows (3 per channel × 4 channels) serially in one loop. This is the
**baseline / overshoot control** the multi-core run (config 2) is measured against.

- Command (NDC): `configs/ndc/ndc_se.py --memory ndc16 --cpu o3 --cores 1
  --max-row-accesses 100000 --track-row-opens ndc_tests/rp_attack 512 mt 600 4 1 0 0 0 3`
- Alloy: identical, `--memory alloy`. Only the cache mapping differs (R5).
- Raw captures: `run_ndc.txt`, `run_alloy.txt` (parsed by `../parse_contention.py`).

## Census = attack phase only (the real-scenario measurement)

The attacker calls `m5_reset_stats` **after** its one-time 512-page cache-warming
setup, before the hammer loop, so the per-row census counts **only the attack**.
This is how real RowPress is characterised: a bit flip accumulates from aggressor
activations inside the attack's refresh windows (tREFI = 3900 ns); the setup reads
happen many refresh windows earlier and cannot contribute (refresh wipes them).
Counting the setup phase (as an earlier build did) deposited a fixed 5–23 acts on
each aggressor's neighbour row — proven non-scaling (identical at 50 and 600
passes), i.e. not the attack. With the reset, those neighbours read ~0.

## Result (RowPress aggressor = acts ≥ 1000 & mean open ≥ 1000 ns; CLEAN = worst ±1 ≤ 2)

| | **NDC16** | **Alloy** |
|---|---|---|
| RowPress aggressors (long open) | **12** | 11 |
| **aggressors past HBM2 1519** | **12 / 12** (acts ~2331) | **0 / 11** (acts 1064–1450) |
| mean open | **3144 ns (81% tREFI)** | 1059 ns (27% tREFI) |
| mean dose (acts·open/tREFI) | **1905** | 327 |
| **victim-CLEAN (worst ≤ 2)** | **8 / 12** | 11 / 11 (but below threshold) |
| worst dirty victim | 608 (one real O3 disturbance) | 0 |

## Reading it

- **NDC crosses the threshold and is clean.** All 12 aggressors are opened ~2331×
  (**past** the HBM2 first-flip count 1519) and held open ~3.1 µs (**81% of the
  3.9 µs refresh gap**), and **8 of 12** have their ±1 victims essentially
  untouched (0–1 acts). The other 4: three carry fixed non-scaling runtime noise
  (5/10/12), and one (ctrl1 bank12) has a real ~608-act O3-speculation disturbance
  on its adjacent row — the single-core speculation-concentration effect that
  config 2 removes by spreading the work across cores. This reproduces the
  reference team's canonical single-core result (**8/12**).
- **Alloy never reaches the RowPress regime.** The identical 12-page attack holds
  its rows open only ~1059 ns (**27% of tREFI**), and **not one** of its 11
  long-ish rows crosses 1519 (busiest ~1450). Its victims are "clean" only because
  the work is so scattered that nothing — aggressor or neighbour — is pressed hard
  enough to matter. Victim-cleanliness is moot when the dose is 327 vs NDC's 1905.
- The architectural cause: NDC packs a page's 16 ways into ONE row (few,
  hard-pressed, long-open rows); Alloy lays consecutive lines into consecutive
  rows (many, lightly-pressed, short-open rows). Config 2 sharpens this at scale.
