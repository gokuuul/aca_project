# Why NDC is more RowPress-vulnerable than Alloy — and why an "Alloy-breaking" access pattern is hard to find

**Companion to** `alloy_contention/VERIFIED_RESULTS.md` (the measured numbers)
and the per-config logs in `contention/*/run_alloy.txt`. This document is the
*argument*: the mechanism behind the gap, the reason our attack is the right one
to test with, and why crafting an access pattern that would hurt Alloy as much
as NDC is a genuinely hard problem — not just "more effort."

All mapping facts below are read from the model's own code
(`src/mem/alloy_addr_map.cc`) and the geometry it prints at run time:

```
Alloy: 14 TADs x 72 B per 1024 B row, 262144 rows (8192 per bank),
       3670016 sets, tag 2 live / 2 stored bits, 3 x 32 B bursts per TAD
```

> **Scope / honesty.** This is an *exposure* study: bit-flip injection is off,
> so we measure how hard the disturbance is *delivered* (aggressor open time,
> activation count, dose, victim-clean geometry), exactly as the NDC reference
> does. Alloy's row placement and TAD tag layout are a **stated modelling
> assumption**, not silicon-calibrated. The 1519-activation flip threshold is an
> HBM2 number (Olgun et al., DSN 2024) used on an HBM3 model. We do **not** claim
> no Alloy-effective pattern can exist; we show the strongest standard pattern
> fails and argue structurally why constructing one is hard.

---

## 1. What a RowPress attack needs (the ideal)

RowPress (Luo et al., ISCA 2023; HBM calibration Olgun et al., DSN 2024)
disturbs a victim row by keeping a physically **adjacent** aggressor row *open*
for a long time (tAggON), many times, **while the victim itself is not
accessed** (an access to the victim restores its charge and resets the
disturbance). So an effective attacker needs three things at once:

1. **Long open** — hold one physical DRAM row open close to the refresh window
   (tREFI = 3900 ns). Longer open ⇒ more charge leaked per activation.
2. **Many activations** of that same row (past the HC_first threshold).
3. **Clean victims** — the aggressor's ±1 neighbour rows must stay *unaccessed*,
   so their disturbance accumulates instead of resetting.

A cache's **address mapping** decides how easily software can arrange all three.
That is the entire story of the NDC-vs-Alloy gap.

---

## 2. Why NDC hands the attacker all three — it is *more* vulnerable

NDC16 is 16-way and **packs a page's 16 cache lines into one DRAM row**, with
the channel chosen at page granularity (`channel = page % 4`). Consequences:

- **One page → one hot row.** Streaming the 16 lines of a single page keeps
  *that one physical row* open and re-activated near tREFI. Condition 1 and 2
  fall out of the most natural access pattern there is: touch a page.
- **Victims are somebody else's pages.** The row's ±1 physical neighbours belong
  to *other* pages the attacker never touches, so they stay pristine —
  condition 3, for free.
- **Targeting is page-granular and affine.** The attacker picks the channel/bank/
  row by choosing a page, and can place 12–24 aggressors deterministically.

Measured (NDC, from the reference): aggressor rows held open **71–86 % of
tREFI**, acts > 1519, dose up to ~2–2.1×, with a **majority of victims clean**
(e.g. 23/24 at config 2, 15/24 at config 5-B). NDC's mapping is, in effect, a
*colocation primitive*: it gathers a controllable working set into one row and
leaves the neighbours alone — precisely the RowPress ideal.

---

## 3. Why Alloy denies all three — it is *less* vulnerable

Alloy is **direct-mapped** with a 72-byte TAD (8 B tag + 64 B line), **14 TADs
per 1 KiB row**. The map is

```
line = addr / 64 ;  set = line mod nSets ;  tag = line / nSets      (alloy_addr_map.cc:127)
rowId = set / 14 ;  slot = set mod 14                               (setLocation)
pc = rowId mod 2 ;  bg = (rowId/2) mod 4 ;  bank = (rowId/8) mod 4 ;  row = rowId/32
```

with **nSets = 14 × 262144 = 3 670 016** (per channel controller). Two
mechanisms follow, and our data shows each dominating in different configs.

### 3a. Open-time dilution (every config)
A row holds only **14 lines** (one TAD each; the paper fits **28 in a 2 KiB
row**, §4.1 / Fig. 5). So consecutive lines *do* pack into a row and hit the row
buffer — the paper measures a **56 % row-buffer-hit rate** from exactly this
("several consecutive sets map to the same physical DRAM row", §2.7) — but only
**14** of them. A **4 KiB page is 64 lines** and NDC's per-aggressor working set
is **16 lines**: both exceed 14, so neither can be confined to one row. They
spill past the 14-line boundary into the next `rowId`, which `setLocation` places
in a **different bank / pseudo-channel** (and `rowId`s 32 apart share a bank but
differ in DRAM row, so a large footprint also collides *within* a bank). Crucially,
because the set index is `line mod nSets` with **nSets non-power-of-two**, software
**cannot pick which physical row a line lands in by setting address bits** — unlike
NDC's affine page→row map. The attacker's targeted/large footprint therefore
smears across many rows per bank, each opened only briefly before a conflict
closes it: open collapses to **26–44 % of tREFI** vs NDC's 71–86 %, in *every
config* (`VERIFIED_RESULTS.md`). Open time is per-activation, so this holds
regardless of pass count — it is purely the mapping.

> **What is the paper's vs ours.** The 14/28-lines-per-row, the 72 B TAD, and the
> non-power-of-two *modulo* set index are from the Alloy paper (§4.1, Fig. 5,
> §2.7). The placement of consecutive `rowId`s into different banks/pseudo-channels
> (`setLocation`) is **our model's assumption** — the paper does not specify it.
> Note the paper's 56 % row-buffer hit is a *performance* feature; we are the first
> to read its security consequences, and §5 shows it cuts both ways.

### 3b. Victim self-spoiling (the multi-core configs 2, 5-B, 5-A)
Here the attacker *does* reach ~6000 activations (all > 1519). But because the
footprint spans many `rowId`s, the physical **±1 neighbour of each
aggressor is itself inside the attacker's footprint** and gets activated ~6000×
too (dump: `v+ ≈ 6000`). Each self-activation **restores the victim's charge and
resets its disturbance accumulator** (`row_press.cc` `onRowClose` → the victim's
own activation erases it). Victim-clean collapses to **0–3 of 29–37**, versus
NDC's 15–23 of 24. The attack hammers hard but has **no cold victim to hammer
into**.

> This is why dose alone is misleading for Alloy. Raw dose for config 2/5
> (1891/1592/1585) *does* clear 1519 — but the victims are self-spoiled, and the
> dose metric assumes an *exposed* victim. **Always report dose with the
> victim-clean fraction.** NDC is dangerous because it clears dose *and* keeps
> clean victims; Alloy clears dose but spoils its own victims.

---

## 4. Why we used *this* access pattern

Our attacker (`ndc_tests/rp_attack`, `mt` mode) is the **canonical RowPress
page-streaming pattern** — the strongest, literature-standard read-disturbance
pattern, and the one that is *maximally effective against NDC*. We used it
deliberately and unchanged, for both methodological and engineering reasons.

**Methodological — it is the fair, conservative test.**
We give Alloy the *exact* attacker that breaks NDC. The `mt` construction is
**byte-for-byte** the NDC reference's `rowpress.c`; the only variable between an
NDC run and an Alloy run is the cache's address mapping. So any drop in Alloy's
exposure is attributable to the mapping alone, and cannot be waved away as "you
used a weaker attack." Testing Alloy with the hardest punch that lands on NDC is
the most conservative possible claim of resistance.

**Engineering — so the attack is controlled, contiguous, and reproducible.**
- **Static `.bss` attack buffer.** gem5 SE allocates heap/mmap **lazily**, one
  page per fault; under a co-runner that scatters the attacker's frames and
  destroys page-granular (`page % 4`) targeting. A static `.bss` buffer is laid
  out **contiguously at `initState`**, giving deterministic virtual→physical
  placement — the same contiguity the reference's NDC runs relied on, so the two
  caches are compared on equal footing.
- **One pthread worker per channel** → presses multiple rows at once (24 in the
  multi-core configs), matching a realistic multi-core attacker and the
  reference's config 2/5.
- **`m5_reset_stats` after a setup pass** → the per-row census measures only the
  attack phase, not warm-up.
- **Reference-matched passes** (`mt 2000` for config 2/5) → acts land past the
  1519 anchor, so the dose comparison is honest.

In short: we picked the pattern that is *best-case for the attacker* on NDC, and
applied it identically to Alloy. Alloy's resistance is therefore a property of
its mapping, measured against the strongest standard threat.

---

## 5. The hard part: finding an access pattern that is "Alloy-prone"

Could a *different* pattern hurt Alloy as much as NDC? There are a couple of
shapes that *could* in principle isolate an Alloy row the way a page isolates an
NDC row — and every one of them runs into the same mapping wall. The main
candidate is below; a second (an Alloy-tuned 14-line pattern that exploits the
paper's own row-buffer-hit behaviour) is noted after it, along with the honest
limitation that we did not test either.

**Candidate isolating pattern: a single-set conflict stream.**
To keep *one* Alloy row open and re-activated while leaving its neighbours clean,
you must hit **one set** over and over with **different tags** (so each access is
a conflict miss that re-activates the row, not a cache hit). Addresses in the
same set are `nSets` lines apart:

```
same-set stride = nSets × 64 B = 3 670 016 × 64 B = 224 MiB
```

Unlike the natural stream, a pure single-set stream touches only `rowId =
set/14` and never the ±1 neighbours (`rowId ± 32`), so it *would* keep victims
clean. That is the pattern an Alloy attacker would need. Now the obstacles:

1. **The set index is not a bit-field — you cannot reverse-engineer it by
   flipping address bits.** `nSets = 2¹⁹ × 7` is **not a power of two** (the code
   comment at `alloy_addr_map.cc:80` says this is deliberate: "full tags, as the
   set count is not a power of two"). `set = line mod (2¹⁹·7)` mixes a factor of
   7 into the index, so there is **no contiguous span of address bits** that
   selects the set, and the whole physical placement (`rowId = set/14`, then pc/
   bg/bank/row) is **non-affine** in the address. The classic DRAM-mapping
   reverse-engineering attacks — timing side channels that recover XOR-of-bit-
   field row/bank functions — assume an affine, power-of-two mapping. They do not
   apply here. The attacker cannot *derive* the stride from observation; it is an
   internal geometry parameter.

2. **The stride is enormous and must be physically exact.** 224 MiB per step
   means an isolating stream needs a working set spanning the whole cache-mapped
   region, with **precise physical control** over 224-MiB-strided addresses. In
   gem5 SE the lazy allocator fights this (hence our `.bss` trick for the *simple*
   NDC pattern); on real hardware it needs huge pages / pagemap / spray and still
   only yields probabilistic control.

3. **Per-row replication.** A meaningful attack presses 12–24 rows (as the
   reference does). That is 12–24 **independent** single-set streams, each at its
   own set offset and its own 224-MiB-strided working set, all sustained
   simultaneously — multiplying every difficulty above.

4. **Adjacency is inverted and interleaved.** `pc = rowId mod 2` puts
   consecutive `rowId`s in different pseudo-channels, and the physical ±1
   neighbour is `rowId ± 32` (set ± 448), interleaved among the attacker's own
   addresses. Intuitions about "nearby addresses are nearby rows" are simply
   wrong under this map, so hand-tuning the stream to stay off both neighbours
   while sustaining the aggressor is heavily constrained.

5. **Empirically, the natural pattern does not stumble into it.** The strongest
   standard pattern — the one that devastates NDC — produces on Alloy exactly the
   *opposite* of isolation: rows spilling past the 14-line boundary, smeared across
   banks, co-activated victims (0–3 clean of 29–37, open 26–44 %). We swept seven
   configs and found **no pattern in the canonical RowPress family that brings
   Alloy anywhere near NDC-level exposure.**

**A second candidate — and why it does not rescue the attacker either.**
The paper's §2.7 cuts both ways: because 14 consecutive lines *do* pack into one
row with row-buffer hits, an attacker who **aligned a ≤14-line working set to a
TAD-row boundary** could in principle hold that one row open (sustained row-buffer
hits = long tAggON) while its ±1 neighbours stay cold. But aligning to the
boundary *requires knowing the same non-power-of-two geometry* — `nTads = 14` and
the `line mod nSets` index — so that you can place exactly those 14 lines and know
which `rowId` (and thus which neighbours) you landed on. It runs into obstacles
1, 3 and 4 above identically; only the stride in obstacle 2 shrinks. So both
candidate isolating patterns are gated by the **same** barrier: recovering a
deliberately non-affine mapping.

> **Limitation (state it).** We did **not** implement or test an Alloy-tuned
> pattern (single-set conflict stream or 14-line-aligned sustained set). Our claim
> is scoped to: the canonical, NDC-optimal RowPress pattern fails on Alloy across
> every config, and *constructing* an Alloy-effective pattern is gated by the
> non-power-of-two, non-affine mapping. Characterising whether an Alloy-tuned
> pattern succeeds — and whether the controller's open-page policy would even let a
> 14-line set stay open near tREFI — is future work, not a solved question.

**Takeaway.** Alloy's mapping raises the bar for a read-disturbance access
pattern from *"stream a page"* (trivial, affine, page-granular — NDC) to
*"recover a deliberately non-power-of-two, non-affine set function, then drive
12–24 physically-exact 224-MiB-strided conflict streams that each avoid two
interleaved neighbour rows"* (Alloy). The first is a one-liner; the second is a
multi-constraint reverse-engineering problem against undocumented geometry.
Within the standard attack family, and across every config we ran, nothing
cleared that bar — which is **our** claim (the Alloy paper is about performance
and never discusses read disturbance): **the vulnerability gap is a property of
the mapping, and the difficulty of attacking Alloy is structural, not
incidental.**

---

## 6. Evidence at a glance

| Need | NDC (mapping gives it) | Alloy (mapping denies it) |
|------|------------------------|---------------------------|
| long open | 71–86 % tREFI | **26–44 % tREFI** |
| many acts | yes (dose ~2×) | yes (~6000) **but…** |
| clean victims | 15–23 / 24 | **0–3 / 29–37** (self-spoiled) |
| targeting | page-granular, affine | 224-MiB stride, non-affine, per-row |

Full per-config numbers and caveats: `alloy_contention/VERIFIED_RESULTS.md`.
Raw logs + stats: `alloy_contention/config*/`; refreshed summaries alongside the
NDC results: `contention/*/run_alloy.txt`.
