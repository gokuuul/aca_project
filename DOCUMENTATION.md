# Alloy Cache in gem5 — what was built, and how to run it

Written for: the Alloy teammate and collaborators on the NDC / RowPress
project. This file documents the Alloy Cache work added on top of the
existing NDC tree, so the Alloy design can be compared against NDC (and
later attacked with RowPress) on the same gem5 system.

It is a plain notes file in the repo root, kept on the personal
`alloy_timing_cpu_singlecore` branch (it does not modify team3's work).

---

## 1. What this is

The project studies DRAM caches and read disturbance (RowPress). The tree
already had:

- a **baseline** DRAM cache (`dram_cache`, Intel Cascade-Lake-like:
  direct-mapped, tag in ECC bits), and
- the **Native DRAM Cache** (`ndc16` / `ndc8`): tag match and way
  selection inside the DRAM subarray, one cache set per DRAM row.

This work adds the **Alloy Cache** (Qureshi & Loh, MICRO 2012) as a third
design, so the three can be compared head to head on the NDC paper's
Table III system, and so a RowPress attack can be run against Alloy vs
NDC.

**Alloy Cache in one line:** a direct-mapped DRAM cache that stores each
line together with its tag in one unit, a **TAD** (Tag And Data), and
reads the TAD in a single access — no separate tag lookup.

---

## 2. Alloy design, as built here

Target system is the NDC paper's Table III: 8 cores, private L1/L2, no
SRAM L3, a 1 GiB HBM3-6400 DRAM cache over 4 channels (8 pseudo-channels),
then a 60 ns link to 2 GiB of DDR4-3200.

| Property | Value | Source |
|---|---|---|
| Organisation | Direct-mapped, 1 TAD = 1 set = 1 line | Alloy paper Sec. 4.1 |
| TAD | 8 B tag word (tag + valid + dirty) + 64 B data = 72 B | paper Sec. 4.1 |
| TADs per 1 KiB row | **14** (1008 B used, 16 B unused) | HBM3 has 1 KiB rows |
| Set index | `set = line mod S`, `tag = line / S` | non-power-of-two sets, paper Sec. 4.1 |
| Sets per channel | 3,670,016 (262,144 rows × 14) | 256 MiB / channel |
| Transfer per access | **3 × 32 B bursts = 96 B** | HBM3 bursts are 32 B |
| Read miss | read TAD, read far memory, reply, fill | Table II: 3 accesses |
| Write | read TAD (tag check + victim), then write | Table II: 2 accesses |
| Predictor | **none** (serial access, paper's SAM) | MAP-I not modelled |

Two consequences of HBM3 that differ from the original paper (worth
stating in the report):

1. **Capacity is 14/16 of the others.** A 1 KiB row holds 14 TADs where
   NDC/baseline hold 16 lines, so Alloy's hit ratio is 14/16 of the
   baseline's. Measured: 44.1% vs 50.4% — exactly 14/16.
2. **Bandwidth cost is larger than in the paper.** A 72 B TAD needs 3
   bursts where a 64 B line needs 2 (1.5×). In the paper's 16 B-bus HBM
   it was 5 vs 4 transfers (1.25×). So HBM3's wider burst makes Alloy's
   8 B tag overhead relatively worse. Measured: 1.53× the baseline's HBM
   bytes per request.

---

## 3. Code added

All Alloy C++ lives in `src/mem/`, flat, prefixed `alloy_*` — the same
convention NDC uses (`ndc_*`). Each file mirrors an NDC file:

| File | What it is |
|---|---|
| `alloy_addr_map.{hh,cc}` + `.test.cc` | mapping: set/tag, row layout, device address, victim rebuild, the bit→field map, physical neighbours |
| `alloy_cmd.hh` | packet extension carrying one TAD command and its result |
| `alloy_store.{hh,cc}` + `.test.cc` | one pseudo-channel's real bytes (14 TADs/row); TAD read/write that leaves neighbours intact; `rowStorage()` for RowPress |
| `alloy_dram_interface.{hh,cc}` | the HBM3 pseudo-channel: 3-burst timing, tag check at the first burst, `flipBit()` fault injection, `Alloy`/`AlloyBurst` debug flags |
| `alloy_hbm_ctrl.{hh,cc}` | the channel controller: routes by pseudo-channel range, no write-queue shortcuts, write response after the WR issues |
| `alloy_manager.{hh,cc}` | the cache flow: ORB/CRB, WB buffer, far path, functional/atomic access, drain, memWriteback; set-busy (not line-busy) rule |

**Edits to existing gem5 files** (small, each keeps old behaviour as the
default — list these in any upstream change log):

- `hbm_ctrl.{cc,hh}` — the pseudo-channel choice for a timing request
  moved into a virtual `isPC0()`; default is still "split on address bit
  6", so baseline and NDC are unchanged. Alloy overrides it to route by
  each pseudo-channel's own address range (a 72 B TAD must not be cut in
  half).
- `dram_interface.{cc,hh}` + `mem_interface.hh` — **activation counting
  and row-open time** added to the *base* `DRAMInterface` (see §5), so
  every design is measured identically.

**Python / config:**

- `src/mem/Alloy*.py` — the three SimObject declarations.
- `configs/ndc/ndc_dram.py` — `ALLOY_HBM3_6400_1x32` preset (same HBM3
  values as NDC and the baseline).
- `configs/ndc/ndc_memory.py` — `AlloyMemory`, the Table III memory with
  one Alloy manager + controller per channel.
- `configs/ndc/ndc_system.py`, `ndc_se.py`, `ndc_se_roi.py`,
  `ndc_spec_se.py`, `ndc_fs.py`, `ndc_traffic.py`, `ndc_memtest.py`,
  `ndc_script.py` — all accept `--memory alloy` (traffic uses
  `--dram-cache alloy`).

**Tests / tools** (`ndc_tests/`):

- `alloy_model.py` — a pure-Python reference model of the mapping and the
  policy; everything checks gem5 against it.
- `alloy_harness.py` — shared helpers to run a scripted test and parse the
  trace/stats.
- `a1_mapping.py`, `a3_counts.py`, `a6_flips.py`, `a7_latency.py`,
  `a8_trace_check.py`, `a9_checkpoint.py` — the verification tests (§6).
- `a11_compare.py` — the Alloy-vs-NDC comparison table (§7).

---

## 4. Build

```bash
cd ~/Downloads/ACA/Project/NDC_code
scons build/X86/gem5.opt -j28          # ~5 min; only after editing src/
```

Helper benchmarks (built once; rebuild only if missing):

```bash
gcc -O2 -static -o ndc_runs/bin/pchase ndc_tests/src/pchase.c
cd util/m5 && scons build/x86/out/m5 -j8 && cd ../..
gcc -O2 -static -pthread -Iinclude -o ndc_runs/bin/ndc_rmw \
    ndc_tests/src/ndc_rmw.c -Lutil/m5/build/x86/out -lm5
```

The GCC-15 "not officially supported" warning is harmless.

---

## 5. Measurement added for the RowPress comparison

Added to the **base** `DRAMInterface`, so it reports for Alloy, NDC, the
baseline and main memory the same way:

| Stat | Meaning |
|---|---|
| `...dram.acts` | number of row activations |
| `...dram.rowOpenTicks` | total time rows were open |
| `...dram.rowOpenTime` | histogram of how long each row stayed open (the **tAggON** distribution RowPress turns) |
| `...dram.avgRowOpenTime` | average open time (ticks; ÷1000 = ns) |

Validated: **ACTs = bursts − row-buffer hits** exactly (for NDC, minus 2
bursts per RES, which uses the bus with no activation).

On the Alloy manager:

| Stat | Meaning |
|---|---|
| `...alloy.crbWaitTicks` / `crbWaitMax` / `avgCrbWait` | time a request waits for a busy set — the cost of the direct-mapped set-busy rule |
| `...alloy.flipsByField` | bits flipped, by field (live/unused tag, V, D, data, unused) |

Fault injection (the RowPress hook):

- `AlloyDRAMInterface::flipBit(bank, row, bit)` flips one stored bit; the
  next command that reads the row sees it.
- Config: `ndc_script.py --memory alloy --alloy-flip "ch pc tick bank row bit"`.
- NDC exposes the matching `rowStorage()` hook; NDC flip injection is not
  wired to a CLI knob yet (a to-do).

---

## 6. Verification — all passing

Run them all:

```bash
for t in a1_mapping a3_counts a6_flips a7_latency a8_trace_check a9_checkpoint; do
    python3 ndc_tests/$t.py
done
```

| Test | Checks | Result |
|---|---|---|
| A1 mapping | C++ map vs Python model, 20k lines | PASS, 0 mismatches |
| A3 counts | each request type → exact Table II counts; data; 3 bursts/TAD | PASS |
| A6 flips | tag→false hit, V→lost line, D 1→0→lost write, D 0→1→corrupt writeback, data→corrupt read, impossible tag→lost victim | PASS |
| A7 latency | unloaded hit latency = exact sum of parts; +1 burst vs baseline | PASS |
| A8 trace | ~560k TAD commands replayed through the Python model | PASS, 0 mismatches |
| A9 checkpoint | same checksum with no cache / Alloy / checkpoint+restore | PASS |

Also verified: MemTest through Alloy (no L1 and with private L1s) returns
**0 data errors**; the baseline and NDC regression tests (T1.5, T3.1,
T3.5, T3.7) are unchanged by the shared-file edits.

---

## 7. How to run and compare

### One benchmark, one design

```bash
build/X86/gem5.opt -q -d ndc_runs/mytest \
    configs/ndc/ndc_se.py --memory alloy --cpu timing --cores 1 \
    ndc_runs/bin/pchase cycle 67108864 200000
```

- `-q -d <dir>` — quiet; **output (stats.txt) goes in `<dir>`**. Always
  pass `-d`, or it writes to `m5out/` and can be overwritten.
- `--memory` — `alloy` | `ndc16` | `ndc8` | `dram_cache` | `none`
- `--cpu` — `timing` | `o3`; `--cores N`; `--dram-cache-size 64MiB` to
  force misses without a huge footprint.

### All five designs, automatic table

```bash
python3 ndc_tests/a11_compare.py                 # runs + prints the table (~2 min)
python3 ndc_tests/a11_compare.py --skip-runs      # reprint without re-running
python3 ndc_tests/a11_compare.py --cores 8        # multicore
```

Output directories: `ndc_runs/alloy/compare/rmw_<design>/` (miss-heavy)
and `rmwhit_<design>/` (hit-heavy).

### Reading a stats.txt by hand

```bash
D=ndc_runs/mytest
grep -E "managers0\.alloy\.(readHits|readMisses|avgReadHitLat) " $D/stats.txt
grep -E "loc_mem_ctrls0\.dram\.(acts|avgRowOpenTime) " $D/stats.txt
grep "rowOpenTime::" $D/stats.txt      # the tAggON distribution
```

For NDC runs the manager prefix is `.ndc.`; for the baseline there is no
prefix (`numRdHit`, `totRdHitLat`).

---

## 8. Current results (1 core, ndc_rmw, 64 MiB cache)

Miss-heavy point (128 MiB array):

| design | IPC | hit% | rowhit%/acc | hitlat ns | ACTs | open ns | B/req |
|---|---|---|---|---|---|---|---|
| no cache | 0.113 | – | – | – | – | – | – |
| baseline | 0.092 | 50.4 | 13.2 | 71.2 | 60563 | 1104 | 111.7 |
| **Alloy** | 0.087 | 44.1 | 18.6 | 74.4 | 57846 | 1229 | 170.7 |
| NDC8 | 0.091 | 50.5 | 27.6 | 73.0 | 45751 | 1191 | 85.4 |
| NDC16 | 0.090 | 49.8 | 28.4 | 72.5 | 45655 | 1172 | 86.0 |

Reading the table:

- **Capacity:** Alloy 44.1% = 14/16 × baseline 50.4% — the TAD packing,
  exactly.
- **Latency:** Alloy +3.3 ns over the baseline (one extra burst) and
  above NDC16 — the cost of no predictor plus the 3rd burst.
- **Row hits per access** (the fair metric): NDC16 28.4% > NDC8 27.6% >
  Alloy 18.6% > baseline 13.2% — matches NDC paper Fig. 13b. (The
  "per burst" column is inflated for Alloy because its 2nd/3rd bursts hit
  the row the 1st burst opened; use per-access.)
- **Open time (tAggON):** ~1.1–1.2 µs average in every design, well above
  HBM2's 29 ns minimum and within range of the 3.9 µs refresh ceiling.

Caveat: `ndc_rmw` does **random** accesses, so it cannot show the
page-grouping effect your RowPress hypothesis is about. A page-walking
benchmark is needed to test whether NDC holds rows open longer than Alloy.

---

## 9. What is done vs what is left

**Done:** Alloy design (steps 1–8, 10 of the build plan), verified; the
comparison harness; activation / open-time measurement; Alloy fault
injection.

**Left:**

- **Step 9 (RowPress interface):** agree one flip interface across Alloy
  and NDC (Alloy has tags inside the row; NDC has a separate metadata
  area); add consequence counters (false hits, lost writes) against a
  counting-only shadow copy; wire NDC flip injection to a CLI knob.
- **The attack (per the team3 reference branch):**
  - per-row open-time dump (aggressor + neighbour-row activations) in the
    base `dram_interface.cc` — base class, so it serves Alloy and NDC;
  - `--max-row-accesses` CLI knob (currently hard-coded 32);
  - the RowPress eviction-set benchmark, with the same-row line set
    computed from `alloy_model.py` for Alloy (direct-mapped: one row = 14
    different sets) and from `ndc_model.py` for NDC (16-way: one row = 16
    same-set lines) — this difference is the actual research result;
  - run 1-core timing, 1-core OoO, multicore OoO on Alloy vs NDC;
  - flip injection triggered by the achieved open time, showing
    consequences in metadata, not just data.
- **Optional:** Alloy's MAP-I predictor (only affects latency, not which
  rows open).

---

## 10. Reference points for the RowPress calibration

HBM2 activations for the first bit flip vs open time (Olgun et al., DSN
2024) — used to turn a measured open time into an activation threshold:

| tAggON | activations (avg) | vs minimum |
|---|---|---|
| 29 ns (tRAS, minimum) | 83,689 | 1× |
| 3.9 µs (1 × tREFI) | 1,519 | ~55× fewer |
| 35.1 µs (9 × tREFI, legal max) | 376 | ~222× fewer |

The legal maximum open time is 9 × tREFI = 35.1 µs (JEDEC allows
postponing up to 8 refreshes). The HBM3 model here uses tREFI = 3.9 µs,
same as HBM2, and does not postpone refresh yet, so the refresh interval
(3.9 µs) is the current open-time ceiling.
