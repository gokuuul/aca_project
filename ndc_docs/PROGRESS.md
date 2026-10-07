# Progress

Read this first in every new session (then NDC_TASK.md). Phase 0 details: PHASE0_REPORT.md.

## Status

| Phase | State |
|---|---|
| 0: read and plan | done 2026-10-07, approved |
| 1: port to v25 | **in progress** |
| 2: Table III system, baseline | not started |
| 3: NDC | not started |
| 4: workloads | not started |

## Decisions from the Phase 0 review (2026-10-07)

- **Q1 (repo).**
  - Work only in `~/Desktop/gem5-stable`. Git repo, branch `ndc`.
  - Commit 1 = the untouched tree plus `.gitignore` rules for outputs. Commit 2 = `ndc_docs` and `CLAUDE.md`.
  - `~/Documents/gem5-stable` stays untouched.
- **Q2 (reference).**
  - The reference is the v22 archive plus the GitHub branch `dram_cache_disaggregated`.
  - `DRAM-Cache-2023` may be consulted for mechanical port fixes only, never for design.
- **Q3 (old build).** Build v22 with a user-space Python 3.10, timeboxed to 1 hour in total. If it fails, skip T1.3 and rely on the Fig. 4 numbers and T1.4.
- **Q4 (fast-forward).** No sysctl.
  - Flow: KVM boot → atomic CPU fast-forward of 1 B instructions → `memWriteback` → checkpoint.
  - This is done ONCE per workload. The same checkpoint is restored for every config: no DRAM cache, baseline, NDC8, NDC16.
- **Q5.** `dram_cache_ctrl` is not ported.
- **Q6.** The four safety checks stay on. If one fires, find out why and report before changing anything.
- **Q7.** Follow NDC_TASK (PA[6] = pseudo-channel, PA[7] = BG0, PA[13:12] = channel), with the bit positions as parameters.
- **Q8.** Extra tag beats are an option, off by default. The NDC paper is the main source.
- **Q9.** No ISPASS'23 system scripts exist.
- **Q10 (hit/miss control).**
  - Crafted address patterns come first.
  - If needed for Fig. 4, re-enable the knobs as parameters that are off by default.
  - They must never be on in NDC or Phase 2+ runs. This goes into the T2.1 checklist.
- **Q11 (workloads).**
  - Inputs: NPB class C, GAP `-g 22`.
  - SPEC runs in SE mode, so no SPEC image is needed.
  - NPB and GAP share ONE disk image, built with m5ops ROI markers (`m5_work_begin`/`m5_work_end`), plus NPB class S for T2.4.
  - Send the plan and sizes before any download or image build.
- **Phase 1 is a faithful port.**
  - The known problems stay: null HBM, full range, 64-bit tags, raw physical address, and the port-name dispatch.
  - They are fixed in Phase 2, one commit each, each listed in CHANGED_FILES.md.

## Phase 1 to do

1. Git set up: commits 1 and 2, then branch `ndc`. (done)
2. Diff each of the 24 changed core files, archive vs v25 (CORE_FILE_DIFF.md).
3. Grep the release notes for MemCtrl/HBMCtrl/DRAMInterface/statistics/param changes, and diff the Python param defaults v22 vs v25 (in CORE_FILE_DIFF.md).
4. Port PolicyManager, SConscript and physical.cc. Build `gem5.opt`.
5. Build v22 in a scratch copy (timeboxed) for T1.3.
6. Tests T1.1–T1.5.

## Open questions

(none yet)
