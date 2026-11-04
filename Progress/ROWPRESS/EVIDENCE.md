# NDC vs Alloy under RowPress — measured evidence

All numbers from this repo, single O3/timing core, 64 MiB HBM3 cache,
identical flip model for both designs (only the cache's address mapping
differs). Threshold calibrated to HBM2 (Olgun DSN 2024).

## 1. The architectural difference (the cause)

| | NDC16 | Alloy |
|---|---|---|
| Organisation | 16-way set-associative | direct-mapped (1 way) |
| Index | page-frame bits -> whole 4 KiB page into a few sets | `set = line mod S` (consecutive lines -> consecutive sets) |
| One DRAM row holds | 1 set = **16 ways** of a page (16 lines) | **14 consecutive lines** (14 TADs) |
| Design intent | high associativity + row-buffer locality | one tag streamed with data, low latency |

Both cluster a page into a handful of rows, but differently: NDC packs 16
lines of a page into ONE row; Alloy lays consecutive lines into
consecutive rows.

## 2. Effect under a BENIGN workload (the headline, threshold-INDEPENDENT)

Same program for both: read a 2 MiB region (8x L2) sequentially, 150
times. No attack, no eviction set, flip model OFF — pure measurement.

| design | **avg row-open time (tAggON)** | rows activated | busiest row | rows >= 100 acts |
|---|---|---|---|---|
| **NDC16** | **2645 ns** | 2363 | 335 | 2048 |
| **Alloy** | **1401 ns** | 2586 | 510 | 2344 |

**Key result:** under identical benign access, **NDC holds each row open
~1.9x longer** (2645 vs 1401 ns). Open time (tAggON) is exactly the
quantity RowPress exploits — disturbance per activation rises steeply
with it. NDC's map (page -> few rows, 16 lines each) keeps a row open
longer; Alloy spreads work over more, shorter-open rows.

This contrast is **measured from the simulation's timing** and does NOT
depend on the HBM2 threshold at all — it is the cleanest evidence because
no calibration assumption enters it.

## 2b. Multi-bank parallel attack (the headline for the slides)

Identical attack program for both caches: `rp_attack 384 multi 200 3 6 2`
(mk_ref's multi-bank construction, ported into `rp_attack.c`). It presses
3 aggressor rows in each of 3 bank-groups (9 aggressor pages/offsets) with a
per-group filler cluster, `--max-row-accesses 100000`, timing CPU, flip
model OFF. Same binary, same buffer, same reads — **only the cache's address
mapping differs (R5)**. Both runs: simInsts 1 841 204, L2 misses 95 911.

| | **NDC16** | **Alloy** |
|---|---|---|
| aggressor-candidate rows (>=100 acts) | **9** (tight) | **~47-49 per channel** (scattered) |
| busiest row activations | **3226** (clean aggr ~2470) | **~1416-1437** |
| clean aggressors (victims <50 acts) | **9**, ~2470 acts each | ~5, ~1000-1184 acts |
| clean-aggressor mean open | **2201-2328 ns** | ~920-1535 ns |
| max open (all) | ~3650 ns (full refresh gap) | ~3650 ns |
| victim isolation | **clean** (row+/-1: 0-11 acts) | **contaminated** (row+/-1 up to 1416) |

**Key result:** the SAME attack **concentrates on NDC but scatters on
Alloy.** NDC packs 16 ways of a page into ONE row, so the 9 aggressor pages
land in 9 rows, each hammered ~2470x and held open ~2.3 us — a strong,
*clean* single-sided RowPress on each (each aggressor's own neighbours stay
near zero). Alloy lays consecutive lines into consecutive rows, so the same
reads spread over ~48 rows per channel, each pressed less (max ~1437 acts,
~1 us open) and many with their row+/-1 neighbour *also* heavily activated
(up to 1416) — the attack contaminates its own victims instead of isolating
them.

Consequence for a flip model calibrated to HBM2 (first flip ~1519 acts at a
full 3.9 us open): under this attack **NDC drives 9 rows well past the flip
count with long opens**, while **Alloy's strongest clean row (~1184 acts,
~0.9 us) stays below it** — so NDC concentrates the disturbance where an
attacker wants it, and Alloy dilutes it. (My NDC run reproduces mk_ref's
`multi 200 3 6 2`: 9 rows, ~2448 acts, ~2267 ns mean open, no overshoot. The
aggressors land on controller 1 here vs controller 3 there — same structure,
different buffer base PA, a benign machine-dependent detail.)

## 3. Effect under a TUNED attack (neither is immune)

Per-cache eviction set discovered on this machine (R3), 600 passes,
max_accesses_per_row raised so refresh is the only limit.

| design | aggressor mean open | max open | activations | read hits |
|---|---|---|---|---|
| NDC16 | 3202 ns | 3625 ns | 2344 | 86 419 |
| Alloy | 3181 ns | 3625 ns | 1942 | 75 602 |

**Key result:** with a crafted eviction set BOTH designs are driven to
the refresh ceiling (~3.6 us, 1 tREFI). Alloy is **not immune** to a
determined attacker — its modulo mapping still lets 14 consecutive lines
hold one row open. The contrast in Section 2 is about NATURAL exposure,
not attack feasibility.

## 4. Injected flips (the flip model on)

| experiment | NDC16 | Alloy |
|---|---|---|
| tuned attack, scale 1.0 | 2 | 3 |
| tuned attack, scale 0.5 | 9 | 28 |
| tuned attack, scale 2.0 | 0 | 0 |
| benign 2 MiB, scale 0.05 | 768 | crashed the program* |

*At an aggressive threshold the benign workload injected enough flips to
corrupt a cached line that was later executed, faulting the guest
("unmapped address") — a real RowPress consequence (control-flow
corruption), shown here as a side effect.

## 5. Threshold sensitivity (why the comparison is robust)

Flips scale monotonically with the threshold (scale 2.0 -> 1.0 -> 0.5
gives 0 -> 2-3 -> 9-28) and both designs move together. The absolute
count inherits the HBM2 assumption; the NDC-vs-Alloy relationship does
not, because (a) both use the identical model and (b) the open-time
contrast of Section 2 is a timing measurement independent of any
threshold.

## 6. One-line takeaways for the slides

- NDC's performance feature (pack a page into few 16-way rows) is also a
  security cost: **1.9x longer aggressor-on time under benign access**.
- Alloy spreads a page over more rows, so benign access presses each row
  less — but a **tuned attack concentrates on it too** (both hit the
  refresh ceiling). Neither design is RowPress-immune.
- The metadata-corruption angle (tag/valid/dirty flips) is studied with
  `--rowpress-target metadata`; the headline timing contrast needs no
  flip model at all.
