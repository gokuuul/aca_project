# Config 4 — 1 attacker + 3 benign SPEC (quad-core)   ✅ DONE — NDC + Alloy

1-core attacker (all 12 rows, `single=1`) + **3 benign SPEC CPU2017** co-runners
together on a 4-core machine. Direct scale-up of config 3 (1 benign → 3) to raise
aggregate pressure on the shared DRAM cache. Run on **both** caches (`--memory
ndc16` vs `alloy`); only the mapping differs (R5).

Benign trio (the three quietest screened): `548.exchange2_r`, `508.namd_r`,
`544.nab_r` — see `procs.json` (absolute paths into the built SPEC tree).

Results + per-row story: [`ANALYSIS.md`](ANALYSIS.md). Raw captures:
`run_ndc.txt`, `run_alloy.txt`.

## SPEC is built; contiguous-frame fix applies

SPEC CPU2017 `gem5static` binaries are present (the earlier "SPEC blocker" is
resolved). The attacker buffer is in `.bss` so gem5 gives it contiguous frames at
`initState` even with three co-runners sharing the SE frame pool — see
`../config3/README.md` ("Contiguous-frame fix"). Without it the 12-row press
collapses onto a subset of channels under benign contention.

## Reproduce

```sh
build/X86/gem5.opt --outdir=m5out/c4_ndc configs/ndc/ndc_contend_se.py \
    --memory ndc16 --cpu o3 --max-row-accesses 100000 \
    --attacker-cores 1 --spec contention/config4/procs.json \
    ndc_tests/rp_attack 512 mt 800 4 1 0 0 1 3 > m5out/c4_ndc.log 2>&1
# then --memory alloy. Summarise:
python3 -I ndc_tests/parse_contention.py m5out/c4_ndc.log --acts 1000 --open 1000 --worst 2
# All 12 NDC aggressors appear in the dump (the per-interface top-20 is not
# crowded out; verified across all 4 controllers).
```
