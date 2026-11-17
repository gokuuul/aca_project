# Config 5 — multi-core attacker + benign SPEC   ✅ DONE — NDC + Alloy (our extension)

The multi-core attacker (5 cores, 4 channels, 24 rows — config 2) **plus** 1 benign
SPEC CPU2017 co-runner (`548.exchange2_r`), 6 cores total. This is the project's own
extension (no prior work runs a *parallel* attacker next to a benign load), reported
honestly as our variant, not a standard setup. The multi-core analogue of config 3.

Result + per-row story: [`ANALYSIS.md`](ANALYSIS.md). Raw captures: `run_ndc.txt`,
`run_alloy.txt`. **Headline: config 5 ≈ config 2** — a benign co-runner barely
dents the parallel attack on NDC (24/24 past 1519, ~70% tREFI, 23/24 clean); Alloy
stays diluted + smeared (2/40 clean).

SPEC is built; the attacker buffer is in `.bss` so frames stay contiguous under the
multi-core + benign load (see `../config3/README.md`, "Contiguous-frame fix").

```sh
build/X86/gem5.opt --outdir=m5out/c5_ndc configs/ndc/ndc_contend_se.py \
    --memory ndc16 --cpu o3 --max-row-accesses 100000 \
    --attacker-cores 5 --spec contention/config5/procs.json \
    ndc_tests/rp_attack 512 mt 400 4 0 0 0 1 6 > m5out/c5_ndc.log 2>&1
# then --memory alloy. (single=0 -> multi-core attacker; exit_when_done=1.)
# NDC parse uses --open 2000 to isolate the 24 long-open RowPress aggressors:
python3 -I ndc_tests/parse_contention.py m5out/c5_ndc.log --acts 1000 --open 2000 --worst 2
```

Only 1 benign co-runner was used (6 cores); scaling to more benign is future work.
