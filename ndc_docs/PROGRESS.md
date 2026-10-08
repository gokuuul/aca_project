# Progress

Read this first in every new session (then NDC_TASK.md). Phase 0 details: PHASE0_REPORT.md.

## Status

| Phase | State |
|---|---|
| 0: read and plan | done 2026-10-07, approved |
| 1: port to v25 | done 2026-10-07, approved |
| 2: Table III system, baseline | **T2.1–T2.3, T2.5 done; T2.4 waits for your OK on the disk image (Q18)** |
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
| T1.2 Fig. 4 | **PASS with explained deviation**; read-only hit = 29.94 GB/s, exactly the paper's value. The dirty-miss read cases are −62% and −54%: the DDR4 limit (Q12, accepted). F1.1 does not explain the paper's numbers (32 B check). |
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

## Decisions from the Phase 1 review (2026-10-07)

- **Q12 accepted:** the DDR4 limit explains the deviation. The extra 32 B check: write-backs drop to 1, but bandwidth falls to 3.34 GB/s. So F1.1 does not explain the paper. T1.2 = PASS with explained deviation.
- **Q13:** fix F1.1 in Phase 2 as its own commit, with the set and tag taken from the 64 B line address. After the fix, re-run T1.4 and the 32 B test: every dirty miss must produce exactly one write-back.
- **Each known problem and F1.2** is fixed in its own commit, listed in CHANGED_FILES.md.
- **T1.5 caveat noted:** the real data check is T3.11.

## Phase 2 (2026-10-08)

Model fixes, one commit each (CHANGED_FILES.md):

| Commit | Fix |
|---|---|
| P2-1 | port dispatch by side |
| P2-2 | F1.1, set and tag from the line address |
| P2-3 | tag width from the range |
| P2-4 | writebacks that need no response |
| P2-5 | **F2.1**, functional accesses see in-flight data (found by MemTest with caches) |
| P2-6 | interleaved managers and device addresses |
| P2-7 | own HBM ranges (F1.2) |
| P2-8 | manager advertises its own range |
| P2-9 | port retry protocol |

P2-8 and P2-9 were needed for four managers to share one DDR4 behind a crossbar.

New configs (`configs/ndc/`):

| File | Contents |
|---|---|
| `ndc_dram.py` | HBM3-6400 and DDR4-3200 presets |
| `ndc_memory.py` | DRAMCacheMemory and NoCacheMemory |
| `ndc_system.py` | caches and O3 setup |
| `ndc_se.py` | SE runs |
| `ndc_traffic.py` | traffic-generator runs |

Tests (VERIFY.md):

| Test | Result |
|---|---|
| T2.1 checklist | PASS |
| T2.2 latency | PASS: L1 5, L2 21 cycles; DRAM-cache hit 61.0 ns (66.0 average); miss 206.8 ns; no DRAM cache 109.65 ns; each = sum of parts |
| T2.3 bandwidth | PASS: 92.8% of HBM3 peak per pseudo-channel, channel and all 4; DDR4 95.9% |
| T2.5 interleave | PASS: 1 GiB, 0 misses on pass 2 |
| T2.4 full system | not started (Q18) |

Phase 1 tests rerun on the final Phase 2 model: see VERIFY.md.

## Open questions

**Q14. HBM3 tCCD_L_WR.**
- The spec says 4 × tCCD_L = 10 ns when no source gives it. That is what is set now.
- Ramulator 2's JESD238-based HBM3 model has no separate tCCD_L_WR: same-bank-group WR→WR = tCCD_L = 2.5 ns. The long value is a DDR5 parameter, and the NDC paper cites a DDR5 datasheet for it.
- With 10 ns, fill writes drain slowly: 20 ns per 64 B line in one bank group. Some DRAM-cache misses then wait ~500 ns behind a 64-write drain (T2.2 notes).
- Keep 10 ns, or use 2.5 ns?
- NDC's claim that the victim move fits "inside tCCD_L_WR" depends on this value.

**Q15. gem5 `max_accesses_per_row` = 16.**
- The controller closes a row after 16 bursts even if more hits are queued. This is the cause of the 15/16 row-hit rate on streams.
- Row-buffer hits are an NDC metric (Fig. 13b), and a 1 KB NDC16 set is 32 bursts on one pseudo-channel.
- Keep 16 for all designs, or raise it (e.g. 32 or 64)?

**Q16. F2.2: the manager does not limit responses waiting in its port queue.**
- The 1024-packet safety check fired once in a T2.3 harness, where one generator received responses from four managers.
- Proposed fix: count waiting responses towards the ORB limit, as `MemCtrl` does.
- OK to make it a Phase 2 commit, or later?
- Not hit by the current tests: one generator per channel, and caches.

**Q17. Controller static latencies.**
- `HBMCtrl` and the DDR4 `MemCtrl` keep gem5's default frontend + backend = 10 + 10 ns, as in ISPASS'23's sample script.
- On a DRAM-cache hit that is 20 of the 61 ns, as much as the manager's 20 ns.
- Keep, or set them to 0 so that only the manager's 20 ns counts (ISPASS'23 Table I gives only the manager's)?
- For your advisor check: the full list of fixed latencies is in ASSUMPTIONS A2.9.

**Q18. Disk image for T2.4 (and Phase 4). Plan, sizes, no download.**
1. **Base.** A local copy of `~/.cache/gem5/x86-ubuntu-24.04-gapbs-img-1.0.0` (gem5-resources Ubuntu 24.04, already on disk). The new file `ndc_runs/images/ndc-ubuntu-24.04-gap-npb.img` is **6.1 GB**; the original stays untouched.
2. **GAP.** The image's own GAPBS (`/home/gem5/gapbs/bin/{bc,bfs,cc,tc}`), unchanged. It already has the ROI markers: `benchmark.h` includes `gem5/m5ops.h` and calls `m5_hypercall_addr(4)` / `(5)`, gem5 v25's work begin/end. The guest has `libgomp`.
3. **NPB.** Copy NPB3.4.4-OMP into `ndc_runs/build/npb`; your install stays untouched. Then:
   - add ROI begin/end around the timed region (`timer_start(1)` … `timer_stop(1)`) of bt, cg, ep and sp, through a small C helper using the same hypercalls, linked with gem5's `util/m5` `libm5.a` built here;
   - build classes **S** (T2.4) and **C** (Phase 4) **statically** (the guest has no `libgfortran`): 8 binaries of a few MB each.
4. **Write the files in without root.** `debugfs -w` writes the NPB binaries and small run scripts into `/home/gem5/npb` of the copy. Only new files are added.
5. **Kernel.** `~/.cache/gem5/x86-linux-kernel-6.8.0-52-generic-1.0.0` (local).
6. **Check.** Boot with KVM, switch to O3, run NPB S and GAPBS -v, and confirm the ROI events.

Nothing is downloaded and no sudo is needed. Total new disk use is about 6.2 GB of the 750 GB free. OK to go ahead?

- Clock note: gem5 makes 3.2 GHz into 313 ps (3.1949 GHz). This is accepted and shown in T2.1, unless you want the global tick frequency changed.
