# Why page-wise access cannot attack Alloy the way it attacks NDC

A point-by-point, equation-level explanation, using the **Alloy paper's own
numbers** (2 KB row, 28 TADs). Every claim is tagged with its source. The
companion measurement doc is `alloy_contention/VERIFIED_RESULTS.md`; the
mechanism narrative is `alloy_contention/WHY_NDC_MORE_VULNERABLE.md`.

---

## 0. Sources and how they are cited

| Tag | Source |
|-----|--------|
| **[Alloy]** | Qureshi & Loh, "Fundamental Latency Trade-off in Architecting DRAM Caches: Outperforming Impractical SRAM-Tags with a Simple and Practical Design," **MICRO-45, 2012**. The PDF is in this repo. Printed pages: **Table 2 & §2.7 → p.240; §4.1 & Fig. 5 → p.241**. |
| **[NDCmap]** | `src/mem/ndc_addr_map.hh` / `.cc` (this tree). The header cites the NDC paper **Sec. V-A / Fig. 11b** and `NDC_TASK Sec. 4.4` for the bit assignment. |
| **[Alloymap]** | `src/mem/alloy_addr_map.hh` / `.cc` (this tree). Our HBM3 build uses a **1 KiB row / 14 TADs**; *this document uses the paper's 2 KiB / 28 TADs* as requested. The structure (direct-mapped, modulo non-power-of-two) is identical. |
| **[RowPress]** | Luo et al., "RowPress: Amplifying Read Disturbance in Modern DRAM Chips," **ISCA 2023**; HBM calibration: Olgun et al., **DSN 2024**. |
| **[Results]** | `alloy_contention/VERIFIED_RESULTS.md` (our measured Alloy-vs-NDC runs). |

> **Honesty up front.** The Alloy paper is about *performance*; it never
> discusses read disturbance. The security reading is **ours**. The Alloy
> *row-to-bank/pseudo-channel placement* is our model's assumption [Alloymap];
> the paper fixes only the TAD, the 28-per-row packing, and the modulo index
> (§4.1, Fig. 5). Flip injection is off (exposure study) [Results].

---

## 1. Constants (with references)

Common:
- Line size **L = 64 B**.
- Page size **Pg = 4 KiB**, so a page is **Pg/L = 64 lines**.
- Refresh window **tREFI = 3.9 µs**; RowPress needs a row held open a large
  fraction of it [RowPress].

Alloy, **paper values** [Alloy §4.1, Fig. 5]:
- TAD (Tag-And-Data) = tag + line = **8 B + 64 B = 72 B**.
- DRAM row **R = 2 KB**; TADs per row **K = ⌊R/T⌋ = ⌊2048/72⌋ = 28**
  (28×72 = 2016 B, 32 B unused) — Fig. 5 states this exactly.
- **Direct-mapped: each set is one TAD, i.e. one way.** §4.1.
- **Non-power-of-two number of sets**, so the set index is a **modulo** of the
  line address, not an address bit-field. §4.1.

NDC16, **model values** [NDCmap]:
- **Ways W = 16** (`p.ways = 16`).
- One set fills one row: **nHalves = rowBytes/(ways·L) = 1**, so a set =
  16·64 = **1 KiB = one DRAM row**.
- Set index comes from **address bit-fields** (next section).

---

## 2. What "attacked like NDC" means [RowPress]

A RowPress aggressor must, *from software*, arrange three things at once:

1. **Long open** — keep one physical DRAM row open a large fraction of tREFI.
2. **Many activations** of that same row.
3. **Cold victim** — the row's ±1 physical neighbours stay unaccessed, so their
   disturbance accumulates instead of being reset by their own activation.

The only tool software has is the **access pattern**; the **address mapping**
decides whether a page-wise pattern turns into (1)+(2)+(3) on a *single* row.
NDC's mapping says yes; Alloy's says no. Sections 3–5 show exactly why.

---

## 3. NDC — why page-wise access *delivers* the attack (the baseline)

### 3.1 The map (bit-fields) [NDCmap, `ndc_addr_map.hh:33-44`, `.cc:96-122`]
On the channel-local address A (the two channel bits PA[13:12] are removed
first):

```
pc   = A[6]                      (pseudo-channel)
bg0  = A[7]                      (bank-group bit 0)
lowTag = A[11:8]                 (4 bits = 16 values)  →  the 16 WAYS
bg1, bank, row  = bits ABOVE the page offset (A[12]…)
highTag = the remaining top bits
set = (pc, bg = bg0|bg1<<1, bank, row);   tag = lowTag | highTag<<4
```

Key: within a 4 KiB page, A[11:0] vary and A[12]… are fixed. So **bg1, bank and
row are constant across the whole page**; only `pc = A[6]`, `bg0 = A[7]`, and
`lowTag = A[11:8]` change.

### 3.2 Derivation: one page → **4 rows**, each the page's own 16 lines
A page's 64 lines are indexed by A[11:6] (6 bits). Split them:

```
set-selecting bits in-page : pc=A[6], bg0=A[7]      → 2 bits → 4 sets
way-selecting bits in-page : lowTag=A[11:8]         → 4 bits → 16 ways
                                                      4 × 16 = 64 lines ✓
```

So:

```
rows_per_page(NDC) = lines_per_page / ways = 64 / 16 = 4        (exact, since 16 | 64)
```

Each of the 4 sets is one DRAM row (nHalves = 1), and its **16 ways are exactly
the 16 lines of the page that share (pc, bg0)**. The header says it in words:
*"the 16 lines of a 4 KiB page that share PA[7:6] go to ONE set, so a page never
conflicts"* [NDCmap `ndc_addr_map.hh:37-38`]. The page fills each set's 16 ways
with its *own* lines — no self-eviction.

### 3.3 Why that satisfies all three requirements
- **(1)+(2)** The 16 accesses of one (pc, bg0) group all hit **one row** →
  concentrated pressure, long open, repeated activation. Hammering the page gives
  **4 such aggressor rows** at once.
- **(3)** The aggressor row's physical ±1 neighbours are *other* sets (different
  high address bits = different pages) the attacker never touches → **cold
  victims**.
- **Control** The set is an explicit **bit-field**, so choosing a page (and
  A[7:6]) *chooses the exact physical rows and their neighbours*. Affine,
  invertible, deterministic.

Measured: NDC aggressors hold **71–86 % of tREFI**, dose ~2×, **15–23/24 victims
clean** [Results]. NDC is attackable **because its 16-way associativity
concentrates a page into 4 contained, address-selected rows.**

---

## 4. Alloy — the mapping, paper values [Alloy §4.1, Fig. 5; Alloymap]

For a channel-local address A, with **S = number of sets (non-power-of-two)**:

```
line   = A / L                       (L = 64 B)
set    = line  mod  S                 (§4.1: modulo, NOT a bit-field)
tag    = line  /    S                 (full tag, because S is non-power-of-two)
rowId  = set   /    K                 (K = 28 TADs per 2 KB row)
slot   = set   mod  K                 (0 … 27, which TAD in the row)
```

Two facts the paper states explicitly and that we use below:
- **K = 28 lines per row** [Fig. 5]. Consecutive lines therefore pack **28 to a
  row** and give row-buffer hits — the paper measures **56 %** such hits and
  calls it a feature (§2.7: *"several consecutive sets map to the same physical
  DRAM row"*).
- **S is non-power-of-two**, so `set = line mod S` is genuine modular arithmetic
  (the paper notes `28 = 2^5 − 4`, done with residue adders, §4.1). There is **no
  span of address bits** that equals the set or the rowId.

---

## 5. Why page-wise access **fails** on Alloy — point by point

### 5.1 It is *not* about concentration — the difference is control
A fair objection: Alloy does **not** scatter a page's lines. Consecutive lines
pack into a row (§2.7), so a **2 KB row holds up to 28 of a page's lines — more
than NDC's 16**. Concentration is therefore *not* the difference; if anything
Alloy packs a page tighter per row.

The difference is **what those lines are** and **whether the attacker controls
them**:

```
16 lines in an NDC row  = the 16 WAYS of ONE set   (an associativity unit)
28 lines in an Alloy row= 28 INDEPENDENT direct-mapped slots that merely
                          happen to be address-consecutive          [§4.1]
```

- **NDC:** the attacker *names* that set with address bits (§3.1), **owns** it as
  a unit, and knows its physical neighbours are other pages (cold).
- **Alloy:** the 28 slots were not grouped by the attacker; it **cannot address
  the row as a unit**, and — by §5.4 (the modulo) — **cannot even tell which
  physical row they are**, nor keep that row's ±1 neighbours cold.

So both caches pack a page tightly per row; only NDC lets the attacker **pick,
own, and isolate** that row. The failure on Alloy is one of **control and
isolation (§5.3–§5.5), not of concentration.** [Alloy §4.1; NDCmap]

### 5.2 A page spans more rows, and they are contiguous *slices*, not sets
With K = 28:

```
rows_per_page(Alloy) = rows covered by 64 consecutive sets
                     = ⌊(o+63)/28⌋ − ⌊o/28⌋ + 1 ,  o = page's start offset in a row
                     = 3  (o = 0)   …   4  (o = 27)
```

So a page covers **3–4 rows** (vs NDC's clean 4), and the lines in each row are a
**contiguous 28-line address slice** (1792 B), *not* a logical 16-way set of the
page. A slice carries none of the "these belong together and never conflict"
property that the NDC set has. [Alloy Fig. 5; §2.7]

### 5.3 Page/row misalignment: 28 ∤ 64 → rows straddle two pages
NDC is clean because **16 | 64** (ways divide the page): every set is filled by
one page's lines. Alloy's **28 does not divide 64**, so page boundaries do not
land on row boundaries. The start-offset of page p inside a row is

```
offset(p) = (64·p) mod 28 = (8·p) mod 28 = 0  ⇔  p ≡ 0 (mod 7)
```

i.e. **only 1 page in 7 is row-aligned; the other 6 straddle two rows.** Example
(low addresses, tag = 0, so set = line, row = ⌊line/28⌋):

| Row | Lines | From which page |
|-----|-------|-----------------|
| 0 | 0–27  | page 0 |
| 1 | 28–55 | page 0 |
| 2 | 56–83 | **page 0 (56–63) + page 1 (64–83)** ← one row, two pages |

So even "the rows this page touches" are not cleanly the page's own lines — the
attacker cannot treat a row as "belonging to" its page. [Alloy Fig. 5]

### 5.4 Modulo, non-power-of-two index → the row is not address-selectable
This is the deepest cause. In NDC, `set` is a **bit-field** of A, so the attacker
*computes and chooses* the physical row from the address [NDCmap `.cc:100-121`].
In Alloy,

```
set   = line mod S ,   S non-power-of-two        [Alloy §4.1]
rowId = ⌊set / 28⌋
```

Because S has an odd factor (the paper's `28 = 2^5 − 4`; our build's `S = 2^19·7`
[Alloymap]), **no contiguous group of address bits equals `set` or `rowId`.**
Consequences:

- Page-granular control (picking A[12]…) does **not** translate into row-granular
  control: flipping a page bit moves the address by a modular, non-affine amount
  in set-space.
- The classic DRAM-mapping **reverse-engineering** by timing side channels
  assumes an *affine, XOR-of-bit-fields* row/bank function. Under a modulo
  non-power-of-two map that method does not recover the row function.
- The paper chose this deliberately (non-power-of-two sets → full tags, §4.1); it
  is a performance decision whose **security side effect** is that software cannot
  name the physical row it is hitting.

So the attacker can hammer *a* page, but cannot steer that hammer onto one chosen
physical row — the first thing the NDC attack does for free.

### 5.5 Victim (neighbour) exposure
- **NDC:** the aggressor row's ±1 neighbours are other sets = other pages, never
  in the attacker's working set → **cold** (15–23/24 clean) [Results].
- **Alloy:** a page's lines occupy *consecutive* rowIds, and any larger hammer
  footprint covers many rowIds, so the physical ±1 neighbour of an aggressor is
  routinely *inside the attacker's own footprint* and gets activated too — each
  such activation **resets** the victim's disturbance (`row_press.cc onRowClose`).
  And because of §5.4 the attacker cannot even *predict* which rows are the
  neighbours in order to avoid them. Measured clean fraction collapses to
  **0–3** of 29–37 [Results].

### 5.6 Net measured consequence
Putting 5.1–5.5 together, the identical page-wise RowPress pattern that drives NDC
to 71–86 % tREFI reaches only **26–44 %** on Alloy, with the victim-clean fraction
collapsing [Results]:

| | NDC16 | Alloy |
|---|---|---|
| a page's lines per row | **16** (ways of one set) | **up to 28** (consecutive slots) |
| can the attacker own/isolate that row? | **yes** (names the set) | **no** (modulo hides it) |
| page → rows | **4** (16 \| 64, exact) | **3–4** (28 ∤ 64, straddling) |
| the 28/16 lines in a row | one page's 16-way **set** | a 28-line address **slice**, may cross pages |
| set/row chosen by | **address bit-fields** | **`line mod S`, non-power-of-two** |
| mean aggressor open | **71–86 % tREFI** | **26–44 % tREFI** |
| victim-clean | **15–23 / 24** | **0–3 / 29–37** |

*(Open/clean figures are from our HBM3 build, 1 KiB / 14-TAD; with the paper's
2 KiB / 28-TAD the constants change but the structure — direct-mapped, modulo,
28 ∤ 64 — is identical, so the conclusion is unchanged.)*

---

## 6. The exact cause, in one sentence

**NDC's 16-way associativity + bit-field index concentrate a page into 4
contained, address-selected rows with cold neighbours — all three RowPress
requirements, for free; Alloy packs the same page just as tightly (up to 28
lines per row) but its direct-mapped, modulo-non-power-of-two index lays those
lines down as 3–4 contiguous row-slices that straddle page boundaries, which the
attacker can neither steer onto a chosen physical row nor isolate from their own
neighbours — so page-wise access delivers an owned, isolated single-row hammer on
NDC and an unsteerable, un-isolatable one on Alloy.**

---

## 7. Limitations (state these in the paper)

1. **We tested page-wise access only** (the NDC-optimal pattern). The paper's own
   §2.7 (28 consecutive lines pack into a row, 56 % row-buffer hits) means an
   **Alloy-*tuned*** pattern — a ≤28-line working set aligned to a TAD-row, or a
   single-set conflict stream of stride `S·L` — could in principle keep one Alloy
   row open. But aligning/striding requires first recovering the **non-power-of-two
   modulo geometry** (§5.4), it is **not page-wise access**, and whether the
   open-page policy even keeps such a set open near tREFI is **untested — future
   work**. We do **not** claim Alloy is unconditionally safe; we claim *page-wise*
   access cannot attack it the way it attacks NDC, and explain why.
2. **Alloy row→bank/pseudo-channel placement is our model's assumption**
   [Alloymap]; the paper fixes the TAD, 28-per-row, and modulo index only.
3. **Exposure study** — flip injection off; the HBM2 1519-activation threshold is
   used on an HBM3 model (cite, don't treat as exact) [RowPress, Results].

---

## 8. Reference list

- Qureshi, M. K., & Loh, G. H. (2012). *Fundamental Latency Trade-off in
  Architecting DRAM Caches: Outperforming Impractical SRAM-Tags with a Simple and
  Practical Design.* MICRO-45. — §2.7 (p.240), §4.1 & Fig. 5 (p.241), Table 2
  (p.240). In-repo PDF.
- Luo et al. (2023). *RowPress: Amplifying Read Disturbance in Modern DRAM
  Chips.* ISCA 2023.
- Olgun et al. (2024). *Read-disturbance characterization (HBM2).* DSN 2024
  (HC_first calibration used by `src/mem/row_press.cc`).
- This tree: `src/mem/ndc_addr_map.{hh,cc}`, `src/mem/alloy_addr_map.{hh,cc}`,
  `src/mem/row_press.{hh,cc}`.
- Measurements: `alloy_contention/VERIFIED_RESULTS.md`; refreshed per-config
  summaries: `contention/*/run_alloy.txt`.
