# Contention study — multi-core, out-of-order RowPress: NDC vs Alloy

This folder is the **multi-core / out-of-order** companion to the single-core
RowPress work in `Progress/ROWPRESS/EVIDENCE.md`. It follows the structure of
mk_ref's multi-core contention study (`NDC_code-multicore-team3/contention/`),
but runs the **same attack on BOTH DRAM caches** so we can compare NDC against
Alloy, which is this sub-project's contribution.

All runs use the out-of-order CPU (`--cpu o3`) on the Table III HBM3-6400
system, with `--max-row-accesses 100000` (so **refresh** is the only row-closer,
not a fairness cap) and `--track-row-opens` (so the per-row open/victim dump
fires). The attacker is `ndc_tests/rp_attack ... mt ...` (the `mt` multi-core
mode ported from mk_ref's `rowpress.c`; one pthread worker per DRAM channel,
channel = page % 4). The **only** difference between an NDC run and the matching
Alloy run is `--memory ndc16` vs `--memory alloy` — same binary, same passes,
same reads. That is what makes the contrast an apples-to-apples R5 comparison.

## Why one attacker-core count fixes the row count

The attacker's core count fixes how many DRAM channels it covers, which fixes
how many aggressor rows it hammers (straight from `mt` mode):

| attacker cores | mode | channels | aggressor rows |
|---:|---|---:|---:|
| 1 | single-core (`single=1`) | all 4 (one core serial) | 12 |
| 5 | multi-core (4 workers + 1 coordinator) | 4 | 24 (6/channel) |

The 1-core attacker already touches all 4 channels; the multi-core attacker
presses more rows **in parallel**, so each row is revisited sooner (tighter
round trip → higher open fraction → more activations before refresh).

## Config map

| # | config | attacker cores | benign | status |
|:--:|---|:--:|:--:|:--|
| **1** | attacker alone, single-core (12 rows) | 1 | none | ✅ DONE — NDC + Alloy |
| **2** | attacker alone, multi-core (24 rows) | 5 | none | ✅ DONE — NDC + Alloy |
| 3 | 1 attacker + 1 benign SPEC | 1 | 1 | ✅ DONE — NDC + Alloy (exchange2, namd) |
| 4 | 1 attacker + 3 benign SPEC | 1 | 3 | ✅ DONE — NDC + Alloy |
| 5 | multi-core attacker + benign SPEC | 5 | 1 | ✅ DONE — NDC + Alloy (our extension) |

**Configs 1 & 2 are attacker-ALONE and need no SPEC.** Configs 3, 4 & 5 add benign
SPEC CPU2017 co-runners that contend for the shared DRAM cache; all are now run,
for both caches (see `config3/ANALYSIS.md`, `config4/ANALYSIS.md`,
`config5/ANALYSIS.md`). Config 5 (multi-core attacker + benign) is our own
extension; it ≈ config 2, i.e. a benign co-runner barely dents the parallel attack.

## SPEC is built (the blocker is resolved)

SPEC CPU2017 `gem5static` binaries are present at
`/home/gokul/Downloads/ACA/Project/spec2017/gem5out/benchspec/CPU/...`. Each
config's `procs.json` points at those absolute paths; the binary + args are taken
from each benchmark's `speccmds.cmd` (its `-C` cwd points at a teammate's disk, so
we use our own paths). Supporting pieces:

- `configs/ndc/ndc_contend_se.py` — the combined attacker + SPEC o3 config
  (`--memory ndc16|alloy`, attacker on core 0, each benign on a core above it).
- `ndc_tests/rp_attack ... mt ... <exit_when_done=1>` — the attacker exits via
  `m5_exit` the instant its hammer finishes (the contention snapshot). Arg 8.

### Contiguous-frame fix (needed for a valid contention run)

The attacker targets channels by `channel = page % 4` over a **contiguous** buffer.
gem5 SE allocates heap/`mmap` memory lazily (one page per fault); a benign
co-runner's faults interleave and scramble the attacker's physical layout,
collapsing the 12-row press onto a subset of channels. The attacker buffer now
lives in `.bss` (`attack_buf` in `ndc_tests/src/rp_attack.c`), which gem5 maps
**contiguously at `initState`, before simulation** — the contiguity a real
huge-page attacker arranges. Rebuild the attacker (`gcc -O2 -static -pthread -o
ndc_tests/rp_attack ndc_tests/src/rp_attack.c`) after any change.

To run config 3 (quietest benign = `548.exchange2_r`):

```sh
build/X86/gem5.opt --outdir=m5out/c3_ex_ndc configs/ndc/ndc_contend_se.py \
    --memory ndc16 --cpu o3 --max-row-accesses 100000 \
    --attacker-cores 1 --spec contention/config3/exchange2/procs.json \
    ndc_tests/rp_attack 512 mt 800 4 1 0 0 1 3 > m5out/c3_ex_ndc.log 2>&1
# then the same with --memory alloy for the Alloy comparison.
```

## Reproduce configs 1 & 2 (attacker alone — runnable now)

```sh
# Config 1: single-core baseline, 12 rows (run with --cores 1)
build/X86/gem5.opt --outdir=m5out/c1_ndc configs/ndc/ndc_se.py \
    --memory ndc16 --cpu o3 --cores 1 --max-row-accesses 100000 \
    --track-row-opens ndc_tests/rp_attack 512 mt 600 4 1 0 0 0 3 > m5out/c1_ndc.log 2>&1

# Config 2: multi-core, 24 rows (run with --cores 5 = threads+1)
build/X86/gem5.opt --outdir=m5out/c2_ndc configs/ndc/ndc_se.py \
    --memory ndc16 --cpu o3 --cores 5 --max-row-accesses 100000 \
    --track-row-opens ndc_tests/rp_attack 512 mt 400 4 0 0 0 0 6 > m5out/c2_ndc.log 2>&1

# Alloy: identical commands with --memory alloy.
# Summarise any run into a run.txt:
python3 ndc_tests/rp_runtxt.py --log m5out/c2_ndc.log \
    --stats m5out/c2_ndc/stats.txt --out contention/config2/run_ndc.txt
```

Per-config detail and the NDC-vs-Alloy numbers: `config1/ANALYSIS.md`,
`config2/ANALYSIS.md`. The raw team3-style captures are `config<N>/run_ndc.txt`
and `config<N>/run_alloy.txt`.
