# Phase A — single-core RowPress: NDC vs Alloy

- cache size 64MiB, 600 passes, HC_first scale 1.0, max_accesses_per_row 100000 (max-press demo)
- flip model identical for both caches (R5); only the address mapping differs

| cache | cpu | aggressor bank/row | acts on it | busiest row | mean open ns | max open ns | reads/open | victim acts (-1,+1) | read hits | flips (data/tag/valid/dirty) |
|---|---|---|---|---|---|---|---|---|---|---|
| ndc16 | timing | 14/5 | 2344 | 9606 | 3202 | 3625 | 32 | 0,3 | 86419 | 2 (2/0/0/0) |
| ndc16 | o3 | 14/5 | 173 | 970 | 3379 | 3675 | 66 | 0,3 | 12910 | 0 (0/0/0/0) |
| alloy | timing | 7/8 | 1942 | 7206 | 3181 | 3625 | 51 | 0,0 | 75602 | 3 (3/0/0/0) |
| alloy | o3 | 7/10 | 136 | 678 | 3233 | 3649 | 72 | 0,0 | 11536 | 0 (0/0/0/0) |

## Reading it
- Both designs can be pressed to the refresh ceiling (max open ~ 1 tREFI = 3.9 us) with a per-cache tuned eviction set, so Alloy is NOT immune to a crafted attack.
- The headline NDC-vs-Alloy contrast is NATURAL exposure (benign workloads concentrate activations on NDC's page-rows), measured in Phase B on SPEC.
- Flips are mostly in data because a uniformly random disturbed bit is far more likely to land in the 1 KiB of data than the few metadata bits; tag/valid/dirty flips are the dangerous minority (metadata corruption).
