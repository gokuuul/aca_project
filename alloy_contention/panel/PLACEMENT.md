# Placement blocks b1 / b2 / b3

The NDC panel varies initial conditions with the `mt` knob `aggsh` (shift every
aggressor page by 0 / 256 / 448 pages = 0 / +8 / +14 DRAM rows, same bank/channel
/column/L2-set, different row). The Alloy `aln` attacker takes an **explicit**
offset list from the selector, so the analogue is to shift the **selected
aggressor base rowId** by the same 0 / +8 / +14 rows:

| Block | row shift | how |
|-------|-----------|-----|
| **b1** | 0 (base) | selector picks the densest rowId R in page 0's channel |
| **b2** | +8 rows | selector picks the aggressor block mapping to R+8 rows |
| **b3** | +14 rows | selector picks the aggressor block mapping to R+14 rows |

Each block is a genuinely different physical target row (and its ±1 victims), not
a repeated identical run — "varied initial conditions." Offsets are
co-runner-independent within a tier, so the three blocks are selected once per
tier (from that tier's discovery run) and reused across all its SPEC cells.

**Status:** b1 (base) is run across the full matrix first; b2/b3 are the
placement replicas (the NDC panel's b2/b3 are near-identical confirmations of
b1), added after.
