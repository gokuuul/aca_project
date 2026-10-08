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

## Phase 1: port to v25 (no behaviour change)

All commands run from the repo root. Outputs go to `ndc_runs/` (git-ignored).

### T1.1 Build

- Command: `scons build/X86/gem5.opt -j12 > ndc_logs/build_phase1.log 2>&1`. To capture warnings from the ported files, delete `build/X86/mem/policy_manager.o` and `build/X86/mem/physical.o` and rebuild into `ndc_logs/build_t11_rebuild.log`.
- Expected: build succeeds. Compiler warnings in the ported files are listed.
- Actual: build succeeds, and `build/X86/gem5.opt` is produced. `policy_manager.cc` and `physical.cc` recompile with **0 warnings** (gem5 builds with `-Wall`).
- **PASS**

### T1.2 ISPASS'23 Fig. 4 bandwidth

- Command: `python3 ndc_tests/t12_fig4_bandwidth.py`. Output is in `ndc_runs/t12/`, log in `ndc_logs/t12.log`.
- System (`configs/ndc/ispass23_memory.py`):
  - one HBM2 channel (`HBMCtrl`, 2× `HBM_2000_4H_1x64`, 64-entry buffers);
  - one DDR4-2400 channel (`DDR4_2400_16x4`, 64-entry buffers);
  - 128 MiB cache, 3 GiB memory, ORB 128, CRB 32, 10 + 10 ns manager latency;
  - traffic generator at 1 request/ns (64 GB/s offered);
  - a 128 MiB warm-up pass sets the cache state, then stats are reset and the run measures a 10 ms window.
- Bandwidth = bytes the generator completed in the window ÷ window length.
- Paper values: arXiv Fig. 4. Only 29.94 GB/s is printed as a number; the others (marked ~) are read from the bars, ±0.5 GB/s.
- Mix check: every case got the intended access type for 100% of its requests.

| Traffic | Pattern | Measured GB/s | Paper GB/s | Diff | With archive-like turnaround (experiment) | Diff |
|---|---|---|---|---|---|---|
| read-only | 100% hit | **29.94** | 29.94 | 0% | 29.94 | 0% |
| read-only | miss, clean victim | 12.82 | ~13.4 | −4% | 12.45 | −7% |
| read-only | miss, dirty victim | **5.13** | ~13.4 | **−62%** | 5.75 | −57% |
| 67% read | 100% hit | 21.01 | ~21.6 | −3% | 21.08 | −2% |
| 67% read | miss, clean victim | 13.28 | ~14.2 | −7% | 13.89 | −2% |
| 67% read | miss, dirty victim | **6.49** | ~14.2 | **−54%** | 7.17 | −49% |
| write-only | 100% hit | 13.41 | ~14.6 | −8% | 14.11 | −3% |
| write-only | miss, clean victim | 13.41 | ~14.6 | −8% | 14.06 | −4% |
| write-only | miss, dirty victim | 13.11 | ~14.6 | −10% | 13.18 | −10% |

The "archive-like turnaround" column comes from `python3 ndc_tests/t12_fig4_bandwidth.py --v22-turnaround --outdir ndc_runs/t12_v22turn`. That option sets `min_reads_per_switch` and `min_writes_per_switch` to 10^9 on both controllers. A counter stuck at 0 can never reach the threshold, and neither can a real counter facing a threshold of 10^9, so this reproduces the archive's switching behaviour (CORE_FILE_DIFF row 1). The read side is exact. The write side is approximate: writes drain to 0 instead of below 16 (`mem_ctrl.cc:1124`). In this column two cases ran slightly past one cache's worth of addresses: 1.1% of victims were dirty in 67% miss-clean, and 4.5% in write-only miss-clean.

Can the two fixed bugs explain the differences?

- **Bug 1 (turnaround counters, CORE_FILE_DIFF row 1): partly, for the small gaps.**
  - In v25 the DDR4 bus turns around after exactly 16 reads and 16 writes: `rdPerTurnAround` mean 16.0, and 50,145 turnarounds in 10 ms in read-only miss-dirty.
  - Emulating the archive cuts that to 3,080 turnarounds. It brings 67% miss-clean to −2% and write-only hit and miss-clean to −3% and −4%.
  - So most of the 3–8% gaps in the non-dirty cases come from v25 having fixed this bug.
- **Bug 2 (bus state read through the wrong object in refresh/power-down, CORE_FILE_DIFF row 9): only a small effect is possible.**
  - It changes refresh and power-down decisions only.
  - Refresh takes about 4.5% of DDR4 time (tRFC 350 ns per tREFI 7.8 µs) and about 6% of HBM time (tRFC 220 ns per tREFI 3.9 µs). It cannot explain a 2× gap.
- **Neither bug can explain the dirty-miss read cases. The paper's bars exceed what DDR4 can carry.**
  - A read miss with a dirty victim moves 128 B over DDR4: a 64 B far read plus a 64 B write-back. A 67%-read dirty miss moves 0.67 × 64 + 64 B.
  - At DDR4-2400's 19.2 GB/s peak, the request rate is therefore at most 9.6 GB/s (read-only) and 11.5 GB/s (67% read). The paper shows ~13.4 and ~14.2.
  - Also, for this linear stream DDR4 is limited by `tCCD_L` = 5 ns, since consecutive lines stay in one bank group: 64 B / 5 ns = 12.8 GB/s. Measured read-only miss-clean DDR4 read bandwidth is 12,818 MB/s, exactly that limit. With a read and a write-back per request, the ceiling is about 6.4 GB/s of requests. We measure 5.13 GB/s (5.75 with the archive-like turnaround), so DDR4 runs at 53–60% bus utilization with its queues full.
  - The paper's miss-dirty bars equal its miss-clean bars. In the paper's runs, write-backs therefore cannot have reached DDR4 one per dirty miss. Our runs do write back every dirty victim: far writes per request = 1.000, which is Table II.
  - We cannot tell why without the original Fig. 4 scripts, and they are not in the artifact (Q9). One known mechanism in the original code loses write-backs: the request-size index bug (finding F1.1 below). However, it only triggers for requests smaller than 64 B.
**Extra check (Q12): does F1.1 explain the paper's dirty-miss bars?**

Run read-only 100% miss-dirty with 32 B requests, so F1.1 triggers, and compare with the same run at 64 B. Commands:

```
build/X86/gem5.opt -d ndc_runs/q12/req64 configs/ndc/ispass23_traffic.py --pattern miss_dirty --rd-pct 100 --req-size 64
build/X86/gem5.opt -d ndc_runs/q12/req32 configs/ndc/ispass23_traffic.py --pattern miss_dirty --rd-pct 100 --req-size 32
```

| | 64 B requests | 32 B requests |
|---|---|---|
| bandwidth (generator bytes / 10 ms) | 5.13 GB/s | 3.34 GB/s |
| requests completed | 802,457 | 1,045,248 |
| same, in 64 B lines | 5.13 GB/s | 6.69 GB/s |
| dirty misses (`numRdMissDirty`) | 802,457 | 1,045,248 |
| far write-backs (`numWrBacks`; DDR4 `writeReqs`) | 802,440; 802,385 | **1; 1** |
| DDR4 read bytes | 51.4 MB | 66.9 MB (each 32 B miss still reads a 64 B line) |
| DDR4 bus utilization | 53.5% | 52.2% |

- Write-backs drop to ~0 with 32 B requests, which confirms F1.1 at the traffic level.
- But bandwidth does not rise toward ~13 GB/s. It falls to 3.34 GB/s, or 6.69 GB/s counted per 64 B line. Each 32 B miss still costs a full 64 B far read, so the request rate stays limited by DDR4.
- **Conclusion: F1.1 alone does not explain the paper's dirty-miss bars.** The cause in the paper's runs is still unknown; the original Fig. 4 scripts are not available.
- The deviation itself is explained: our values sit at the limit DDR4-2400 can carry when every dirty victim is written back. You accepted that explanation on 2026-10-07 (Q12).

- Result: **PASS with explained deviation.** Read-only hit is within 10% of 29.94 (0%), and every case got its intended access mix. The dirty-miss read cases are below the paper (−62%, −54%) because the paper's values exceed the DDR4 bandwidth limit when every dirty victim is written back.

### T1.3 Old vs new binary

- **SKIPPED (your decision, 2026-10-07).**
- Reason: gem5 v22.1 does not build with this toolchain. Its bundled pybind11 2.8.1 needs Python ≤3.10, and GCC 13 needs `<cstdint>` fixes. Old and new would differ anyway, because of the two memory-controller bugs v25 fixed (CORE_FILE_DIFF rows 1 and 9).
- The scratch v22 build and the user-space Python were deleted.

### T1.4 Accesses per request type (Table II, exact)

- Command: `python3 ndc_tests/t14_access_counts.py --count 10000`. Output is in `ndc_runs/t14/`.
- Method: a warm-up pass puts N = 10,000 lines in the needed state. Stats are reset. Exactly N requests of one type are sent, and the run waits until all of them finish.
- Expected: arXiv Table II × N, exactly, plus all N requests classified as that type.
- Actual (per request):

| Type | local rd | far rd | local wr | far wr | total | Table II | Result |
|---|---|---|---|---|---|---|---|
| read hit | 1 | 0 | 0 | 0 | 1 | 1 | PASS |
| read miss, clean | 1 | 1 | 1 | 0 | 3 | 3 | PASS |
| read miss, dirty | 1 | 1 | 1 | 1 | 4 | 4 | PASS |
| write hit | 1 | 0 | 1 | 0 | 2 | 2 | PASS |
| write miss, clean | 1 | 0 | 1 | 0 | 2 | 2 | PASS |
| write miss, dirty | 1 | 0 | 1 | 1 | 3 | 3 | PASS |

All counts are exact integers equal to N × Table II, and `numWrBacks` equals the far writes. **PASS.**

### T1.5 MemTest

- Command: `python3 ndc_tests/t15_memtest.py --max-loads 500000`. Output is in `ndc_runs/t15/memtest/`.
- System: 8 MemTest testers → IOXBar → the same memory system. MemTest defaults: 65% reads, 50% functional, 10% uncacheable, 1-byte accesses. The two regions are 256 KiB each and exactly 128 MiB apart, so they compete for the same sets.
- Expected: the run reaches `max_loads` with no MemTest panic (MemTest panics on the first wrong value), and hits, clean misses and dirty misses all occur.
- Actual:
  - exit status 0, "maximum number of loads reached", no panic;
  - 499,592–500,000 loads per tester, about 4.0 M checked loads in total;
  - events: RdHit 808,630; WrHit 446,393; RdMissClean 767,045; WrMissClean 424,560; RdMissDirty 643,614; WrMissDirty 354,112.
- **PASS: zero data errors.**
- Caveat: in this model the data lives in the manager's own backing store, read and written when a request arrives or is answered. MemTest therefore checks data integrity through the manager, not through the tag logic. This changes in Phase 3, where the data really lives in the HBM.

### Findings in the original ISPASS'23 code during Phase 1 (kept as-is: faithful port)

**F1.1 Set index and tag use the request size, not the line size.**
- `returnIndexDC` and `returnTagDC` (`policy_manager.cc:1761-1774`) compute the offset width as `ceilLog2(pkt->getSize())`. For a request smaller than 64 B, the index and tag come from the wrong bits: a 1-byte request uses byte-address bits [20:0] as its index. So it maps to a different set than a 64 B request to the same line.
- `checkDirty` (`:1533`) uses `blockSize`, so it looks at a different entry than the classification in `checkHitOrMiss`.
- Result for sub-line requests: dirty misses are counted, but `handleDirtyLine` is never set, so **no write-back is issued**.
- Measured:
  - in the T1.5 smoke run: RdMissDirty 18,412, WrMissDirty 10,199, `numWrBacks` 0, far writes 0;
  - under gdb (`ndc_runs/t15/gdb`, 2,000 loads): the flag-setting line ran 0 times, `handleDirtyCacheLine` was entered 0 times, and 563 dirty misses were counted.
- Effect: requests of 64 B (traffic generator, cache lines) are correct, so T1.2 and T1.4 are not affected. Sub-line requests (MemTest, and in Phase 2 uncacheable or DMA partial accesses) get wrong cache behaviour and timing. Data is still correct, because it lives in the manager's own backing store.
- Proposed fix in Phase 2, as its own commit: use `blockSize` in both functions.

**F1.2 The 3 GiB main-memory range is rounded up to 4 GiB.**
- `DRAMInterface` sets its geometry from the next power of two of the range (`dram_interface.cc:683`). With the faithful full-range HBM interfaces, every HBM pseudo-channel and the DDR4 channel are therefore modelled as 4 GiB devices. gem5 warns "device capacity ... does not match the address range assigned".
- This is part of known problem (b). It is fixed in Phase 2, when each interface gets its own correct range.

## Phase 2

### F1.1 fix (commit P2-2): every dirty miss writes back exactly one line

- Command: `python3 ndc_tests/f11_subline_writeback.py`. It uses 32 B requests in count mode, with N = 20,000 requests into a cache whose lines are all dirty.
- Expected: N/2 = 10,000 dirty misses. The second half of each line hits after the first half fills it. Write-backs = DDR4 writes = dirty misses, and DDR4 bytes written = 64 × write-backs.
- Actual:

| Traffic | Dirty misses | Write-backs | DDR4 writes | DDR4 bytes written |
|---|---|---|---|---|
| reads | 10,000 | 10,000 | 10,000 | 640,000 |
| writes | 10,000 | 10,000 | 10,000 | 640,000 |

  **PASS.** Before the fix, the same pattern gave about 0 write-backs (Q12 run).
- T1.4 after the fix: **PASS**, and stats are byte-identical to Phase 1 in all 6 cases (`ndc_runs/p2c2_t14`).
- The 10 ms 32 B run (Q12 command) after the fix: 724,213 dirty misses and 724,198 write-backs. The other 15 had not finished their tag read when the window ended. Bandwidth is 4.63 GB/s (was 3.34).
- MemTest after the fix: **PASS**, 0 errors. 408,207 dirty misses and 408,185 write-backs, with 22 in flight at the end.

### Classic-cache packets (commit P2-4) and finding F2.1 (commit P2-5)

T1.5 now has two variants (`python3 ndc_tests/t15_memtest.py`):
- **nocache:** as before.
- **cached:** each tester gets a private 4 KiB, 2-way classic L1, behind a coherent `SystemXBar`. The manager then sees `ReadSharedReq`, `ReadExReq`, `WritebackDirty`, and uncacheable `ReadReq`/`WriteReq`. `CleanEvict` and `UpgradeReq` stay inside the crossbar.

| State | Cached MemTest result |
|---|---|
| before P2-4 | aborts: `policy_manager.cc:1558: Assertion 'needsResponse' failed` (first L1 writeback) |
| P2-4 only, 0% functional | PASS (200 k loads/tester) |
| P2-4 only, 50% functional | **FAIL**: `testers0: read of 13dac0 returns d2, expected 59` → finding F2.1 |
| P2-4 + P2-5, 50% functional | **PASS**: 0 errors, ~4 M loads, 360,044 L1 writebacks; also 2 KiB L1 / 64 KiB regions PASS |

**F2.1 (bug in the original ISPASS'23 manager): functional accesses ignore in-flight data.**

How it was found: trace `--debug-flags=PolicyManager,MemTest`, output in `ndc_runs/p2c4/dbg/trace.out`, line `0x13dac0`. Times are ticks.

| Time | Event |
|---|---|
| 551.0 M | tester 0 timing-writes `d2` (into its L1) |
| 603.301 M | tester 5's L1 sends `ReadExReq` for the line, because tester 5 writes byte 5 |
| 603.525 M | the manager answers it. The response, with a data snapshot where byte 0 = `d2`, waits in the response port's queue for the frontend/backend latency |
| 603.552 M | tester 0 functional-writes `59`. The manager's `recvFunctional` went straight to the backing store and never updated the queued response |
| 603.558 M | tester 5's L1 gets the stale line, now dirty |
| 603.854 M | its `WritebackDirty` overwrites `59` with `d2` |
| 824.4 M | functional read returns `d2` |

`MemCtrl::MemoryPort::recvFunctional` checks its response queue first; the manager's port did not. Writes waiting in the CRB are not applied to the backing store until they leave the CRB, so they had the same problem.

This matters beyond MemTest: SE-mode syscalls (T2.2), loading the workload, and m5 file operations are all functional accesses.

Fix: P2-5. A functional access now checks the CRB writes, then the queued responses, then the backing store, and a functional write updates all of them.

### Phase 1 tests after the Phase 2 model fixes (P2-1 … P2-7)

The ISPASS'23 system now uses device addresses and the correct per-pseudo-channel range: 64 MiB each, instead of 4 GiB.

- T1.4: **PASS**, exact (`ndc_runs/p2c7_t14`).
- T1.2 (`ndc_runs/p2c7_t12`), compared with Phase 1:

| Case | Phase 1 GB/s | After P2-7 GB/s | Paper |
|---|---|---|---|
| read-only hit | 29.94 | 29.91 | 29.94 |
| read-only miss clean | 12.82 | 12.23 | ~13.4 |
| read-only miss dirty | 5.13 | 5.14 | ~13.4 |
| 67% hit | 21.01 | 20.61 | ~21.6 |
| 67% miss clean | 13.28 | 12.55 | ~14.2 |
| 67% miss dirty | 6.49 | 6.61 | ~14.2 |
| write-only hit | 13.41 | 13.25 | ~14.6 |
| write-only miss clean | 13.41 | 13.25 | ~14.6 |
| write-only miss dirty | 13.11 | 13.24 | ~14.6 |

The cases move by between −6% and +2%. That is expected: the HBM now sees each line at its cache slot, so bank, row and column patterns differ. The access mix is still 100% of the intended type in every case. **PASS** (with the explained deviation, as before).

### T2.3 bandwidth (Table III memory)

- Command: `python3 ndc_tests/t23_bandwidth.py`. Config `configs/ndc/ndc_traffic.py`; output in `ndc_runs/t23/`. Reads only, 100 µs measured.
- Peaks: 32 bit × 6.4 Gb/s = 25.6 GB/s per pseudo-channel, 51.2 per channel, 204.8 for all four; DDR4 64 bit × 3.2 Gb/s = 25.6.
- Gate: ≥ 90% of peak. The margin allows for HBM3 refresh (tRFC/tREFI = 260 ns / 3.9 µs = 6.7%) and row switches. `dc_ch` must be within 2% of `hbm_ch`, and the DRAM-cache cases must have 0 misses.

| Target | What | GB/s | Peak | % | Result |
|---|---|---|---|---|---|
| hbm_pc | one HBM3 pseudo-channel, direct | 23.77 | 25.6 | 92.8 | PASS |
| hbm_ch | one HBM3 channel, direct | 47.53 | 51.2 | 92.8 | PASS |
| dc_ch | read hits through manager 0 only (74,396 hits, 0 misses) | 47.52 | 51.2 | 92.8 | PASS (= hbm_ch: the manager costs no bandwidth) |
| dc_all | read hits, 4 managers, one generator each (297,584 hits, 0 misses) | 190.08 | 204.8 | 92.8 | PASS |
| ddr4_banks | DDR4 behind the 60 ns link, gem5 DRAM generator over 16 banks | 24.55 | 25.6 | 95.9 | PASS |
| ddr4 | same, one linear stream | 15.67 | 25.6 | 61.2 | reported |

- Why the linear DDR4 stream is low: it stays in one bank of one bank group for each 8 KiB row, so reads are tCCD_L = 5 ns apart (12.8 GB/s, checked in a `DRAM` debug trace). Bank-group overlap at row ends lifts it to 15.7.
- The row-hit rate of 15/16 everywhere comes from gem5's `max_accesses_per_row` = 16 (A2.6, Q15).
- **T2.3: PASS.**

### T2.5 interleaving across the four managers

- Command: `python3 ndc_tests/t25_interleave.py`. Output in `ndc_runs/t25/`, run time 7.5 min.
- Method: generator i reads every line of [0, 1 GiB) with PA[13:12] = i. That is one warm-up pass, then exactly one measured pass.
- Expected: every measured read hits, i.e. 1 GiB / 64 B = 16,777,216 hits (4,194,304 per manager) and 0 misses. Without interleave-bit removal (P2-6), 3/4 would miss.
- Actual: 4 × 4,194,304 hits and 0 misses. **PASS.**

### Finding F2.2 (open): the manager does not limit responses waiting in its queue

The packet-queue safety check fired in an early version of `dc_all`, where one generator drove all four managers: `packet_queue.cc:122: panic: Packet queue system.memory.managers0.port-RespPacketQueue has grown beyond 1024 packets`. That was 2.7 µs into the measured window (`ndc_runs/f22_dc_all_2us.log`; stats from a 2 µs window in `ndc_runs/f22/dc_all_2us`).

Why it fired:
- The crossbar's response layer to that single generator was 100% busy but delivered only 98 GB/s, about 2 cycles per 64 B response at 3.2 GHz.
- In the same 2 µs, the managers accepted ~207 GB/s of requests: 6,475, all hits.
- The ORBs never filled (average occupancy ~111 of 128), because the manager frees an ORB entry as soon as its response is queued (`accessAndRespond`).
- `MemCtrl`, by contrast, counts waiting responses in its queue-full test (`readQueueFull` uses `respQueue.size()`).
- So when the requestor side is slower than the HBM, the manager's response queue grows without bound. This is the check the ISPASS'23 tree had disabled (CORE_FILE_DIFF row 13).

What I changed:
- The check stays on and the model is unchanged (your rule).
- The T2.3 test now uses one generator per channel. That is a test-harness choice, and it removes the artificial single-port bottleneck.

Proposed fix, waiting for your OK (Q16): count the responses waiting in the manager's port queue towards the ORB limit, so the manager stops accepting requests when responses back up, as `MemCtrl` does.

### T2.2 unloaded latency (pointer chase, SE mode, one O3 core at 3.2 GHz)

- Command: `python3 ndc_tests/t22_latency.py`. Binary `ndc_tests/src/pchase.c` (gcc -O2 -static), config `configs/ndc/ndc_se.py`, output in `ndc_runs/t22/`.
- Method: each case runs K and 2K dependent loads after one warm-up pass. latency = (ticks(2K) − ticks(K)) / K. The stats differences confirm that the extra K loads were all served by the intended level (1.000 per load in every case).
- Configured parts:
  - core, L1 and L2: L1 tag = data = 4 cycles; L2 12 cycles; response_latency 1 at each cache; `L2XBar` frontend 1, response 1;
  - system crossbar (`SystemXBar`): frontend 3, forward 4, snoop-filter lookup 1, response 2 cycles;
  - manager: frontend 10 ns + backend 10 ns, added when it responds; a miss is answered after frontend + 2 × backend = 30 ns (`policy_manager.cc`);
  - each `MemCtrl` / `HBMCtrl`: gem5's default static frontend 10 ns + backend 10 ns;
  - link: bridge 30 ns each way;
  - HBM3 row hit: tCL 7.5 + the line's second 32 B burst at tCCD_L 2.5 (same bank) + tBURST 1.25 = 11.25 ns;
  - DDR4 row conflict: tRP + tRCD + tCL + tBURST = 15 + 15 + 15 + 2.5 = 47.5 ns; DDR4 row hit: 15 + 2.5 = 17.5 ns.

| Case | Footprint / pattern | Expected = sum of parts | Measured | Result |
|---|---|---|---|---|
| L1 hit | 16 KiB cycle | 4 (L1) + 1 (core) = **5 cycles** | **5.0 cycles** (1.56 ns) | PASS |
| L2 hit | 128 KiB cycle (LRU: every L1 access misses) | 4 (L1) + 1 (L2XBar) + 12 (L2) + 1 (L2 resp) + 1 (L2XBar resp) + 1 (L1 resp) + 1 (core) = **21 cycles** | **21.0 cycles** (6.57 ns) | PASS |
| DRAM cache hit | 16 MiB cycle | L1 1.25 + L2XBar + L2 4.07 + crossbar 2.50 + HBMCtrl 20 + HBM3 row hit 11.25 + manager 20 + responses ~1.6 + core 0.3 = **~61.0 ns** | **61.0 ns** between consecutive requests in a trace (`ndc_runs/t22/trace3`); **66.0 ns** average (211 cycles) | PASS |
| DRAM cache miss | pairs 1 GiB apart (same set) | 1.25 + 4.07 + 2.50 + tag read (HBMCtrl 20 + HBM 18.75) + bridge 30 + DDR4 ctrl 20 + DDR4 row conflict 47.5 + bridge 30 + manager 30 + responses ~1.9 = **~206 ns** | **206.8 ns** average (662 cycles); 206.3 ns between two traced misses (`ndc_runs/t22/trace4`) | PASS |
| main memory, no DRAM cache | 16 MiB cycle | 1.25 + 4.07 + 2.50 + bridge 30 + DDR4 ctrl 20 + DDR4 row hit 17.5 + bridge 30 + ~1.9 = **~107 ns** + occasional row misses | **109.65 ns** (351 cycles) | PASS |

Notes:
- **DRAM cache hit, 66.0 vs 61.0 ns.** Every 64 lines the chase enters a new 4 KiB page, so there is a TLB miss and a page walk whose page-table reads also miss the L2. On top of that, the HBM closes the row after 16 accesses (`max_accesses_per_row`, Q15). These average to about +5 ns. The traced steady-state path is the pure hit latency.
- **DRAM cache miss.** A and B are 1 GiB apart, so they are in the same DDR4 bank but different rows: every far read is a row conflict. That is the worst case for DDR4.
- **Some misses take ~500 ns** (trace4). Their tag read waits behind a drain of queued fill writes. `HBMCtrl` does at least 64 writes per switch, and writes to the same bank group are spaced by tCCD_L_WR = 10 ns, the 4 × tCCD_L value (Q14). They are rare in this test; the average stays at the clean value.
- **A traced read answered from the HBM controller's write queue** (`servicedByWrQ`, 10 ns) appears in a 1 MiB-footprint trace, because the line's fill was still queued. The 16 MiB measurement is not affected: each fill is 262,144 accesses old.

Clock note (from T2.1): gem5 ticks are 1 ps, so "3.2 GHz" is a 313 ps period, i.e. 3.1949 GHz. The cycle numbers above were converted with 312.5 ps; with 313 ps they become L1 4.99, L2 20.99, DRAM-cache hit 210.8, miss 660.7, no-DRAM-cache 350.3 cycles. The ns values are unaffected. `t22_latency.py` now uses 313 ps.

**T2.2: PASS.**

### T2.1 Table III checklist

- Command: `python3 ndc_tests/t21_checklist.py`. Without `--config` it runs a short 8-core SE simulation of the Table III system, then reads its `config.ini` (`ndc_runs/t21/se8/config.ini`).
- Result: **every checked Section 5 value matches. PASS.**

| Group | What was checked |
|---|---|
| cores | 8 × X86 O3; 8-wide fetch/decode/rename/dispatch/issue/writeback/commit; ROB 192. gem5 defaults listed: LQ 32, SQ 32, 256 integer and 256 float physical registers, TournamentBP |
| L1I, L1D, L2 | 8 private copies each: 32 KiB / 32 KiB / 256 KiB, 8-way, hit 4 / 4 / 12 cycles, **no prefetcher** |
| no SRAM L3, no walk cache | no other caches exist |
| system crossbar | point of coherency, snoop filter present |
| DRAM cache | 4 managers; 1 GiB in total; manager i has range `0:2GiB` masks 4096/8192 match i (PA[13:12] = i); policy CascadeLakeNoPartWrs; ORB 128, CRB 32; 10 + 10 ns; **`always_hit` = `always_dirty` = false** (Q10) |
| HBM3 | 8 pseudo-channels of 128 MiB: tCK 0.625, tBURST 1.25, tCCD_L 2.5, tCL = tRCD = tRP = 7.5 ns; 1 KiB rows; 16 banks / 4 BG; open_adaptive. The other timings are listed (A2.3, A2.4). Timing-only (A2.2). Each pseudo-channel has its own half of [0, 256 MiB), split on bit 6 |
| DDR4 | 2 GiB, tCK 0.625, tBURST 2.5, tCL = tRCD = tRP = 15 ns, 1 rank, RoRaBaCoCh, FR-FCFS; bridge 30 ns each way |
| guest view | only the 4 managers are in the address map; memory range `0:2147483648` (2 GiB) |
| clock | **3.1949 GHz** (313 ps). This is gem5's 1 ps tick resolution, shown and accepted |

The FS board for T2.4 (X86Board) is checked with the same script once it runs (`--config`).

### Phase 1 tests on the final Phase 2 model (after P2-9)

Output in `ndc_runs/p2final_*` and `ndc_logs/p2final_*.log`.

| Test | Result |
|---|---|
| T1.4 | PASS (exact Table II) |
| T1.5 | PASS: no-cache and cached variants, 0 errors |
| F1.1 regression | PASS: 10,000 dirty misses → 10,000 write-backs, reads and writes |
| T1.2 | PASS with explained deviation; numbers below |

| Case | Phase 1 | After P2-7 | Final (P2-9) | Paper |
|---|---|---|---|---|
| read-only hit | 29.94 | 29.91 | 29.91 | 29.94 |
| read-only miss clean | 12.82 | 12.23 | 12.15 | ~13.4 |
| read-only miss dirty | 5.13 | 5.14 | 5.46 | ~13.4 |
| 67% hit | 21.01 | 20.61 | 20.22 | ~21.6 |
| 67% miss clean | 13.28 | 12.55 | 12.51 | ~14.2 |
| 67% miss dirty | 6.49 | 6.61 | 6.44 | ~14.2 |
| write-only hit | 13.41 | 13.25 | 12.59 | ~14.6 |
| write-only miss clean | 13.41 | 13.25 | 12.59 | ~14.6 |
| write-only miss dirty | 13.11 | 13.24 | 12.81 | ~14.6 |

The write cases fell by ~5 percentage points from P2-7 to P2-9. This comes from the port-retry fix (P2-9):
- After a refusal, the manager now waits for the controller's retry, as the port protocol requires.
- `HBMCtrl` refuses when the write queue of one pseudo-channel is full and retries when that queue drains. Until then, a write meant for the other pseudo-channel also waits (head-of-line blocking at the manager's single local port).
- The original re-sent every time new work arrived, which broke the protocol but hid this blocking.
- P2-8 has no effect with one manager.

## Phase 2, after the review of 2026-10-08

Changes since the first Phase 2 report:
- F2.2 fix (P2-10) and the new `maxLocRdLatency` stat (P2-11);
- cache latencies retuned to Table III load-to-use (A2.12);
- HBM3 `tCCD_L_WR` = 2.5 ns (Q14) and `max_accesses_per_row` = 32 (Q15);
- named `mem_ctrl_static_latency`, still 10 ns (Q17).

### T2.2, re-run (`python3 ndc_tests/t22_latency.py`, output in `ndc_runs/t22`)

Target: NDC Table III load-to-use, L1 hit 4 cycles and L2 hit 12 cycles (±1).

Settings, found by measuring:

| Setting | Value |
|---|---|
| L1 lookup | 3 cycles |
| L2 lookup | 5 cycles |
| response latency | 1 |
| L2 bus | 0 / 0 |

A first try with an L2 lookup of 6 gave 13.0 cycles.

| Case | Expected | Measured | Result |
|---|---|---|---|
| L1 hit | 4 cycles | **4.0 cycles** (1.25 ns) | PASS |
| L2 hit | 12 cycles | **12.0 cycles** (3.76 ns) | PASS |
| DRAM cache hit | steady state ~58.1 ns, plus ~4.7 ns of page walks and row closes as before | **62.78 ns** (200.6 cycles) | PASS |
| DRAM cache miss | ~196 ns | **194.61 ns** (621.8 cycles) | PASS |
| main memory, no DRAM cache | ~104.4 ns plus row closes and page walks | **107.04 ns** (342.0 cycles) | PASS |

How the expected values add up:
- Core-side path, now shorter: L1 3 + L2 5 + 1 alignment cycle = 9 cycles = 2.82 ns. The other parts are unchanged: crossbar 2.5, manager 20, HBM controller 20, HBM3 row hit 11.25, responses 4 cycles = 1.25, core 0.31.
- DRAM cache miss: 2.82 + 2.5 + tag read (20 + 11.25) + bridge 30 + DDR4 controller 20 + DDR4 row conflict 47.5 + bridge 30 + manager 30 + 1.25 + 0.31 = ~196 ns.
- The miss is 12 ns lower than before. With tCCD_L_WR = 2.5 ns, fill writes drain 4× faster, so tag reads no longer wait behind them.
- Main memory without DRAM cache: 2.82 + 2.5 + 30 + 20 + 17.5 + 30 + 1.25 + 0.31 = 104.4 ns.

Longest DRAM cache read (`maxLocRdLatency`):
- dc_hit and dc_miss: 463 ns. Both include the warm-up pass, where reads meet queued fill writes.
- l1_hit and l2_hit: 345 and 306 ns (warm-up only).

**PASS.**

### T2.3, re-run (`python3 ndc_tests/t23_bandwidth.py`)

| Target | GB/s | % of peak | Longest DRAM cache read |
|---|---|---|---|
| hbm_pc | 23.78 | 92.9 | n/a (no manager) |
| hbm_ch | 47.57 | 92.9 | n/a |
| dc_ch | 47.57 | 92.9 | 414 ns |
| dc_all | 190.27 | 92.9 | 414 ns |
| ddr4_banks | 24.55 | 95.9 | n/a |
| ddr4 (linear, reported only) | 15.67 | 61.2 | n/a |

- HBM gained 0.1 percentage points from the 32-access row cap.
- Under full load, the longest DRAM cache read is 414 ns, about 7× the unloaded 61 ns. No read is starved.

**PASS.**

### T2.5, T1.4 and the F2.2 check, re-run

- T2.5: 16,777,216 hits, 0 misses. **PASS.**
- T1.4: exact. **PASS.**
- F2.2: the single-generator `dc_all` case (`ndc_runs/f22/onegen`) completes, with about 33,000 backpressure refusals and no panic.

### T2.1, re-run

- Command: `python3 ndc_tests/t21_checklist.py` (SE, fresh config) and `--config ndc_runs/t24/gapbs_cc/config.ini` (the FS T2.4 system). **Both PASS.**
- The checklist now:
  - expects the tuned lookups, 3 and 5 cycles;
  - finds the O3 cores of the switchable FS processor (`switchN.core`);
  - accepts the FS board's 1 KiB I/O cache for disk DMA, which is not a CPU cache level;
  - checks the first memory range (the FS board adds a 1 MiB device range at 3 GiB).
