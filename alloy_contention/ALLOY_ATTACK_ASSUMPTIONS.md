# Attacker model and assumptions required to RowPress the Alloy Cache

The companion to the negative result in `WHY_PAGEWISE_FAILS_ON_ALLOY.md` and
`VERIFIED_RESULTS.md`: those show the **portable, page-wise (NDC-optimal) attack
fails on Alloy**. This document states the **attacker model under which Alloy
becomes RowPress-vulnerable** — i.e. the full list of assumptions an attacker
must be granted, the construction they enable, and the measured result it
produces. **The assumptions are themselves the result:** each one is exactly what a
portable attacker lacks, so the security claim is *"Alloy resists portable
RowPress; it falls only to an attacker given A1–A7."*

> **Status / honesty.** This is an **exposure** study (bit-flip injection off),
> consistent with `VERIFIED_RESULTS.md`. The Alloy-tuned pattern below has now
> been **implemented (`aln` mode) and run** — it succeeds (see §6 and
> `ALLOY_TUNED_RESULTS.md`): 86 % tREFI open with a cold victim, crossing
> HC_first with the victim still cold. The Alloy row→bank/pseudo-channel
> placement (A5) is **our model's assumption**
> [Alloymap]; the paper fixes only the TAD, 28-per-row packing, and modulo
> index. Sources are tagged as in the companion docs ([Alloy] = Qureshi & Loh,
> MICRO 2012; [Alloymap]/[NDCmap] = this tree; [RowPress] = Luo ISCA 2023 /
> Olgun DSN 2024; [Results] = `VERIFIED_RESULTS.md`).

---

## 1. Threat model

- **Attacker:** unprivileged code that controls its own **virtual** addresses and
  streams a chosen access pattern over a buffer (as `ndc_tests/rp_attack.c` does).
- **Defender:** the Alloy DRAM cache on RowPress-susceptible DRAM, open-page
  policy.
- **Objective (RowPress [RowPress]):** drive **one physical DRAM row** to stay
  open a large fraction of tREFI (3.9 µs) over **many activations**, while its
  **physical ±1 neighbour rows stay unaccessed (cold)**, so their disturbance
  accumulates.

The whole difficulty is that the attacker issues *virtual* addresses but the
cache indexes *physical* ones through a **modulo, non-power-of-two** function
(§2). Bridging that gap is what A1–A7 buy.

---

## 2. The mapping the attacker must defeat (recap, with references)

On the channel-local **physical** address `A` [Alloymap `alloy_addr_map.cc:124`;
channel bits removed first, as [NDCmap `ndc_addr_map.hh:39`]):

```
line  = A / 64
set   = line mod S         (S = nSets, NON-power-of-two)          [Alloy §4.1]
rowId = set / K            (K = TADs per row: 14 our build / 28 paper) [Alloy Fig.5]
slot  = set mod K
rowId -> (pc,bg,bank,row):  pc=rowId%2, bg=(rowId/2)%4,
                            bank=(rowId/8)%4, row=rowId/32         [Alloymap]
physical +/-1 neighbour (victim) = rowId ± step,  step = pc·bg·bank = 2·4·4 = 32
```

With this build's geometry: `K=14`, `S=3,670,016`, `step=32` (printed by
`describe()`). Consecutive **lines** → consecutive **sets** → consecutive
**rowIds**; consecutive **rowIds** land on **different banks**; the physical
neighbour of a row is **rowId ± 32**.

---

## 3. The assumptions (A1–A7)

| # | Assumption | Why it is needed | Realistic in gem5 SE? | On real hardware? | Source |
|---|------------|------------------|-----------------------|-------------------|--------|
| **A1** | Know the geometry: `K`, `S`, and the `rowId → pc,bg,bank,row` decode (hence `step=32`) | to compute which lines share a row and which rows are physical neighbours | **Yes** — from `describe()` / config | No — must reverse-engineer | [Alloy §4.1, Fig.5; Alloymap] |
| **A2** | Know/compute the **physical** (channel-local) address of the buffer, so `line = A/64` → `set`,`rowId` are computable | the index is on physical, non-affine (modulo) → virtual offsets alone don't reveal `rowId` | **Yes** — SE + static buffer makes VA→PA deterministic | No — OS hides PA (pagemap privileged; huge pages partial) | [Alloymap; NDCmap §4.4] |
| **A3** | **Contiguous physical** backing, so consecutive virtual offsets = consecutive sets | otherwise the aligned block fragments across rows/banks unpredictably | **Yes** — static `.bss attack_buf` [rp_attack.c] | Fragile — needs huge pages / spray | [Results] |
| **A4** | Know the **channel-select bits** `(12,13)` | to target one controller and compute the correct channel-local `line` | **Yes** — from `AlloyMemory` config | No — reverse-engineer | [Alloymap `AlloyMemory`] |
| **A5** | The `rowId → bank/pc/row` placement (hence physical neighbour = `rowId±32`) holds | victim isolation and activation placement depend on it | It is what the model implements | **Unverified** — our assumption, not silicon-calibrated | **ours** [Alloymap] |
| **A6** | Open-page keeps a row open under repeated hits, **and** the attacker can force periodic closes (for activations) | RowPress dose = `acts × open/tREFI` needs both long open *and* activations | Verify per controller config | model/DRAM-dependent | [RowPress] |
| **A7** | The attacker can keep its footprint **off** the victim rows (`rowId±32`) | a warmed victim resets its disturbance (the strided attack's failure, 0–3 clean) | **Yes** — by construction (§4) | needs PA control (A2) | [Results] |

**A1 + A2 are the real barrier.** Everything else is engineering once you have
the geometry and physical-address control. In gem5 SE you have both — which is
why the Alloy-tuned attack is a realistic experiment (**now done — §6**); a
portable, real-hardware attacker has neither. These seven assumptions are **not unusual**:
A2–A7 are the standard price of admission in the practical RowHammer/RowPress
literature, and A1 is the Alloy-specific surcharge — grounded in prior work in
**§7**.

---

## 4. Attack construction enabled by A1–A7 (the "Alloy-prone" pattern)

The portable attack uses a **256 B strided** pattern (16 lines → 16 NDC ways)
[rp_attack.c `STRIDE 256`]. The Alloy-tuned attack instead uses a
**consecutive-aligned** block, and exploits that **consecutive rowIds sit in
different banks**:

1. **Extract geometry (A1,A4):** `K`, `S`, decode, `step=32`, channel bits.
2. **Map offsets (A2,A3):** `base_line = PA(attack_buf)/64`; for virtual offset
   `o`, `line = base_line + o/64`, `set = line mod S`, `rowId = set/K`,
   `slot = set mod K`.
3. **Aligned block per target row `R`:** the `K` consecutive lines with
   `set ∈ [K·R, K·R+K−1]` → virtual offsets `o_j = (K·R + j − base_line)·64`,
   `j = 0…K−1`. Hammer those with a **consecutive** stride (`k·64`, not `k·256`).
4. **Aggressors on consecutive rowIds (A7, span < 32):** choose `R … R+m`,
   `m < 32`. They land on **distinct banks**, and every victim (`rowId±32`) is
   **outside** the set → cold, automatically. Up to **32 aggressors, one per
   bank**, victims cold.
5. **Force activations (A6) — two physical rows 2 apart:** different-bank
   aggressors don't close each other, so a tight loop gives one long open and few
   activations. Instead hammer **physical row P (`rowId R…R+31`)** *and*
   **P+2 (`rowId R+64…R+95`)**, alternating. Each **bank** now sees P then P+2
   (same bank, different row) → **conflict → close + reopen → activations**, while
   the shared middle row **P+1 is never accessed** → a cold victim **disturbed
   from both sides**. (`P−1`, `P+3` also cold.)
6. **Verify:** `parse_contention.py` — target rows show **acts > 1519** and
   **open near tREFI**, neighbour **clean (worst ≤ 2)**. Add a decode assertion
   (print each offset's `rowId`) — the modulo is easy to miscompute.

Net: **P and P+2 hammered across all banks; P+1 the shared cold victim** — long
open *and* activations *and* clean victims, the three RowPress requirements.

---

## 5. Equations the attacker uses

```
aligned block for row R :  o_j = (K·R + j − base_line)·64 ,  j = 0 … K−1
victim rows of R        :  rowId = R − 32  and  R + 32      (must stay cold)
activation partner of R :  rowId = R + 64  (same bank, physical row +2, not a victim)
aggressor span (A7)     :  R … R+m  with  m < 32   (keeps all victims outside the set)
dose (target metric)    :  acts × (mean_open / tREFI) ,  tREFI = 3.9 µs
```

---

## 6. Tested results (state this in the paper)

- **Tested (data in `VERIFIED_RESULTS.md`):** the portable, page-wise /
  256 B-strided (NDC-optimal) pattern → **fails on Alloy** (open 26–44 % tREFI,
  0–3 clean) across 7 configs. This is a **measured, verified** result.
- **Tested (data in `ALLOY_TUNED_RESULTS.md`):** the Alloy-tuned
  consecutive-aligned pattern of §4, implemented as the `aln` mode of
  `rp_attack.c` and placed from on-machine calibration (A1+A2). It **succeeds**:
  the aligned block holds one Alloy row at **86 % of tREFI with a cold victim**
  (0 neighbour activations), and a longer run crosses **HC_first by both acts
  (3334, 2.2×) and dose (2882, 1.9×) with the victim still cold** — the open
  dilution and victim self-spoiling that defeat the portable attack are both
  overcome. Alloy is **not immune to the crafted attack**; it resists only the
  portable one.
- **Model assumption:** A5 (row→bank placement) is ours, not from the paper, and
  not silicon-calibrated.

---

## 7. Precedent in the literature — are A1–A7 standard?

**Yes.** A2–A7 are the ordinary price of admission for any *practical* RowHammer /
RowPress attack; A1 is the Alloy-specific surcharge, and A5 is the one spot where
we substitute a model assumption for a step a real attacker reverse-engineers.
Each assumption maps to prior work:

| Ours | Precedent in real attacks | Assumed, or worked-for? |
|---|---|---|
| **A1** geometry / modulo index decode | *none* — this layer is **extra** vs. plain RowHammer (see below) | **our distinctive one** |
| **A2** physical address | `/proc/self/pagemap` [Seaborn15]; **restricted to root since Linux 4.0 specifically to stop RowHammer** [SoK-RH]; else huge pages / Android ION | worked-for (a known barrier) |
| **A3** contiguous backing | 2 MB / 1 GB huge pages, ION contiguous allocator [Drammer], timing-based contiguity detection [SoK-RH] | worked-for |
| **A4** channel/bank bits | **DRAMA** reverse-engineers physical→(channel,rank,bank) [DRAMA]; DRAMDig [DRAMDig], Knock-Knock, ρHammer continue it | worked-for (an entire subfield) |
| **A5** row→bank placement | DRAMA-family recovers the **real, per-DIMM** function — never assumes a vendor one | **our model's assumption** (weakest) |
| **A6** open-page + activations | universal — `clflush` / eviction / DMA activations [Seaborn15, Drammer]; long open-time [RowPress] | assumed, standard |
| **A7** keep footprint off victim | this **is** double-sided RowHammer: hammer the two neighbours, leave the victim cold [Seaborn15] | assumed, standard |

The sources state the combination explicitly: double-sided hammering "requires
that the attacker can pick physically contiguous pages, via pagemap or huge
pages" **and** "knowing the DRAM address mapping" [SoK-RH, DRAMDig] — i.e. our
**A2 + A3 + A4 + A7**, verbatim.

**Two honesty notes for the paper:**

- **A5 is the only genuinely "ours."** Real papers never assume a vendor-supplied
  row→bank map; they reverse-engineer the actual one, which varies per DIMM
  [DRAMA]. State A5 as *"our model's placement, in lieu of the reverse-engineering
  step a real attacker runs."*
- **A1 has no direct precedent — and that favours the thesis.** Standard RowHammer
  needs **one** mapping layer (physical → bank/row). Alloy inserts a **second,
  harder** layer in front of it: `set = line mod S` with **S non-power-of-two**.
  The DRAMA-family tools recover *affine XOR* functions; they do **not** recover a
  modulo-non-power-of-two index. So an Alloy attacker needs everything a RowHammer
  attacker needs (A2–A7) **plus** A1, and A1 is exactly the piece no published
  reverse-engineering tool hands you. Alloy's resistance is therefore **not a new
  assumption burden we invented** — it is the *same* burden as RowHammer plus one
  extra non-affine layer. In gem5 SE, A1–A4 all come for free (deterministic SE
  address map, static buffer), which is why the Alloy-tuned attack is a clean
  *simulator* experiment but a *strictly harder* real-world one.

---

## 8. Suggested wording for the paper

> *Alloy resists the portable, page-granular RowPress pattern that is optimal
> against NDC: because the Alloy set index is a modulo of a non-power-of-two set
> count [Qureshi & Loh, §4.1], the aggressor-row selection is not a page-offset
> bit-field, so controlling virtual addresses does not place accesses on a chosen
> physical row (measured: open falls to 26–44 % of tREFI vs 71–86 % on NDC, and
> the victim-clean fraction collapses). An attacker can still construct an Alloy
> aggressor, but only under a strictly stronger model: knowledge of the cache
> geometry (K, S, and the row-placement decode) and control of physical addresses
> (A1–A2), neither of which a portable attacker has. Given those, a
> consecutive-aligned block placed on consecutive rowIds (distinct banks, span
> < 32) with a two-rows-apart activation partner yields an aggressor with cold
> victims. We validate this Alloy-tuned pattern empirically: it holds one Alloy
> row at 86 % of tREFI with a cold victim and crosses the HBM2 anchor by both
> activation count and dose with the victim still cold. Alloy's resistance is
> therefore a property of its modulo, non-power-of-two
> index (a density decision in [Qureshi & Loh] whose read-disturbance hardening is
> an incidental, and here only partial, benefit), not a claim of unconditional
> safety.*

---

## 9. References

- Qureshi & Loh, *Fundamental Latency Trade-off in Architecting DRAM Caches*,
  MICRO-45, 2012 — §2.7 (p.240), §4.1 & Fig. 5 (p.241). In-repo PDF. **[Alloy]**
- Luo et al., *RowPress: Amplifying Read Disturbance in Modern DRAM Chips*,
  ISCA 2023; Olgun et al., DSN 2024 (HC_first). **[RowPress]**
- Pessl, Gruss, Maurice, Schwarz, Mangard, *DRAMA: Exploiting DRAM Addressing
  for Cross-CPU Attacks*, USENIX Security 2016 — reverse-engineers the
  physical→(channel,rank,bank) mapping. **[DRAMA]**
- Seaborn & Dullien, *Exploiting the DRAM Rowhammer Bug to Gain Kernel
  Privileges*, Black Hat 2015 — pagemap, double-sided hammering, `clflush`.
  **[Seaborn15]**
- van der Veen et al., *Drammer: Deterministic Rowhammer Attacks on Mobile
  Platforms*, CCS 2016 — Android ION contiguous allocator. **[Drammer]**
- Cojocar et al., *SoK: Rowhammer on Commodity Operating Systems*, 2022 —
  pagemap root-restriction since Linux 4.0, huge pages / ION, contiguity
  detection, double-sided vs. many-sided. **[SoK-RH]**
- Wang et al., *DRAMDig: A Knowledge-assisted Tool to Uncover DRAM Address
  Mapping*, DAC 2020. **[DRAMDig]**
- This tree: `src/mem/alloy_addr_map.{hh,cc}`, `src/mem/ndc_addr_map.{hh,cc}`,
  `src/mem/row_press.{hh,cc}`, `ndc_tests/src/rp_attack.c`.
- `alloy_contention/VERIFIED_RESULTS.md`, `WHY_PAGEWISE_FAILS_ON_ALLOY.md`,
  `WHY_NDC_MORE_VULNERABLE.md`.
