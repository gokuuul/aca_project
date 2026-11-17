# Config 3 — 1 attacker + 1 benign SPEC (dual-core)   ✅ DONE — NDC + Alloy

1-core attacker (all 12 rows, `single=1`) + **1 benign SPEC CPU2017** co-runner
on a 2-core machine. Both share the one DRAM cache; we measure whether the attack
still presses its 12 rows cleanly while the benign program contends for it. Run
**twice** — once with `548.exchange2_r`, once with `508.namd_r` — the two quietest
screened co-runners. Each is run on **both** caches (`--memory ndc16` vs `alloy`),
so the NDC-vs-Alloy contrast is R5 (only the mapping differs).

Results + the per-row story: [`ANALYSIS.md`](ANALYSIS.md). Raw captures:
`exchange2/run_{ndc,alloy}.txt`, `namd/run_{ndc,alloy}.txt`.

## SPEC is built here now

SPEC CPU2017 `gem5static` binaries are present at
`/home/gokul/Downloads/ACA/Project/spec2017/gem5out/benchspec/CPU/...` (the
earlier "SPEC blocker" is resolved). The per-benign `procs.json` points at those
absolute paths (`exchange2/procs.json`, `namd/procs.json`); the binary + args come
from each benchmark's `speccmds.cmd` (note the `-C` cwd in `speccmds.cmd` points at
a teammate's disk, so we use our own absolute paths).

## Contiguous-frame fix (why this needed a change)

The attacker targets channels by `channel = page % 4` over a **contiguous** buffer.
gem5 SE allocates anonymous heap/`mmap` memory lazily, one page per fault; with a
benign co-runner sharing the SE frame pool, the benign's page faults interleave
with the attacker's and scramble the physical layout, collapsing the 12-row press
onto 2 channels. Fix: the attacker buffer now lives in **`.bss`**
(`ndc_tests/src/rp_attack.c`, `attack_buf`), which gem5 allocates **contiguously at
`initState`, before simulation** (so no co-runner interleaving) — exactly what a
real huge-page attacker gets. With that, the attack spreads across 4 channels again
even under contention.

## Reproduce

```sh
# exchange2 on NDC (then --memory alloy for the Alloy run)
build/X86/gem5.opt --outdir=m5out/c3_ex_ndc configs/ndc/ndc_contend_se.py \
    --memory ndc16 --cpu o3 --max-row-accesses 100000 \
    --attacker-cores 1 --spec contention/config3/exchange2/procs.json \
    ndc_tests/rp_attack 512 mt 800 4 1 0 0 1 3 > m5out/c3_ex_ndc.log 2>&1

# namd: same with --spec contention/config3/namd/procs.json
# summarise any run:
python3 -I ndc_tests/parse_contention.py m5out/c3_ex_ndc.log \
    --acts 1000 --open 1000 --worst 2
```
