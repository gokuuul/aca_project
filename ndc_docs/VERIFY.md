# Verification log

Each test: command, expected result and how it was derived, actual result, PASS/FAIL.

## Phase 0: environment and source checks (no simulation)

| # | Check | Command | Expected | Actual | Result |
|---|---|---|---|---|---|
| P0.1 | gem5 version of work tree | `grep gem5Version src/base/version.cc` | a v25 release | `"25.1.0.1"` | PASS |
| P0.2 | work-tree src equals upstream tag | `diff -rq --exclude=.git ~/Documents/gem5-stable ~/Documents/gem5-v25` (gem5-v25 = tag v25.1.0.1) | no `src/` differences | only docs/.github/README/CONTRIBUTING/AGENTS.md differ | PASS |
| P0.3 | ISPASS'23 base version | `grep gem5Version ~/Documents/DRAM-Cache-ispass23-original/src/base/version.cc` | | `"22.1.0.0"` | info |
| P0.4 | ISPASS'23 delta | `diff -rq --exclude=.git DRAM-Cache-ispass23-original gem5-upstream` (gem5-upstream = tag v22.1.0.0) | | 7 new + 24 changed files (PHASE0_REPORT §2) | info |
| P0.5 | GitHub branch == archive | `git archive origin/dram_cache_disaggregated` then diff against archive, ignoring comment lines | | identical model code; branch adds headers/README/script, drops 2 couts | info |
| P0.6 | darchr branches | `git ls-remote --heads https://github.com/darchr/dram-cache-model` | | stable, dram_cache_disaggregated, dram_cache_CascadeLake | info |
| P0.7 | KVM device | `getfacl /dev/kvm` | user rw | `user:abhishek:rw-` | PASS |
| P0.8 | perf counters for KVM | small C test calling `perf_event_open` (instructions, user-only, and `exclude_host`) | fd >= 0 | EACCES both; `perf_event_paranoid=4` | FAIL (Q4) |
| P0.9 | toolchain | `gcc --version; python3 --version; scons --version` | GCC 10–14, Python ≥3.6 | GCC 13.3.0, Python 3.12.3, SCons 4.5.2 | PASS |
| P0.10 | resources | `nproc; free -g; df -h /` | | 32 threads, 62 GiB RAM, 751 GB free | info |
| P0.11 | ROI markers in benchmarks | `nm` on NPB/GAPBS binaries, grep of sources for `m5_` | | none | FAIL (Q11) |
