# Progress

Read this first in every new session (then NDC_TASK.md). Phase 0 details: PHASE0_REPORT.md.

## Status

| Phase | State |
|---|---|
| 0: read and plan | done 2026-10-07, approved |
| 1: port to v25 | **done 2026-10-07; waiting for your OK** |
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

## Phase 1 (done 2026-10-07)

- Decision (2026-10-07): T1.3 is dropped (your call). v22 does not build with this toolchain, and old and new would differ anyway because of the two memory-controller bugs v25 fixed. The v22 leftovers were deleted. T1.4 must match Table II exactly.
- Commits on `ndc`:
  - `4060a94`: the ISPASS'23 manager files, unchanged.
  - `f38a651`: the v25 port (mechanical changes only), plus SConscript and the `physical.cc` guard.
  - A later commit adds the configs, the tests and these docs.
- Tests (details in VERIFY.md):

| Test | Result |
|---|---|
| T1.1 build | PASS, 0 warnings |
| T1.2 Fig. 4 | PASS; read-only hit = 29.94 GB/s, exactly the paper's value. The dirty-miss read cases are −54% and −62% (see Q12). |
| T1.3 old vs new | skipped |
| T1.4 Table II | PASS, exact for all 6 types |
| T1.5 MemTest | PASS, 0 errors in 4 M loads |

- Phase 1 finding F1.1: the set index and tag use the request size instead of 64 B. For sub-line requests the write-backs of dirty victims are lost. It is kept for now (faithful port); the proposed Phase 2 fix is its own commit.
- Comparison of the 24 core files and the parameter-default check: CORE_FILE_DIFF.md.

## Next (Phase 2, after your OK)

Fix the known problems, one commit each:
1. port dispatch by side;
2. own HBM range per interface;
3. device addresses to the HBM;
4. tag width from the configured sizes;
5. classic-cache packets;
6. F1.1, the request-size index.

Then:
- HBM3-6400 and DDR4-3200 presets.
- The Table III system.
- Tests T2.1–T2.4.

## Open questions

**Q12. Fig. 4 dirty-miss read bandwidth.**
- In the paper, the read-only and 67%-read "miss-dirty" bars equal the miss-clean bars: ~13.4 and ~14.2 GB/s.
- That is more than one DDR4-2400 channel can carry if every dirty victim is written back: at most 9.6 and 11.5 GB/s, and about 6.4 for a linear stream limited by tCCD_L.
- We write back every dirty victim (Table II, T1.4) and get 5.13 and 6.49 GB/s.
- The paper's runs cannot have written back every dirty victim. We cannot tell why without the original Fig. 4 scripts.
- OK to accept this as explained, or do you want a further check?

**Q13. F1.1 fix timing.**
- The fix uses `blockSize` for the index and tag, so every request in a 64 B line maps to the same set.
- I propose it as a separate Phase 2 commit. OK?
