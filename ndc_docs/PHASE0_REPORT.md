# Phase 0 report: read and plan

Date: 2026-10-07. No code was changed and nothing was built. The only files written are in `ndc_docs/`.

## 1. What is on this machine (versions)

| Tree | gem5 version (src/base/version.cc) | Git | What it really is |
|---|---|---|---|
| `~/Desktop/gem5-stable` (has CLAUDE.md + ndc_docs) | **25.1.0.1** | no | upstream gem5 `stable` branch just after tag v25.1.0.1 |
| `~/Documents/gem5-stable` (the path in NDC_TASK.md §1) | 25.1.0.1 | no | the same tree without CLAUDE.md/ndc_docs (`diff -rq` shows only those two) |
| `~/Documents/gem5-v25` | 25.1.0.1 | yes, tag v25.1.0.1 = c8222cc67 | clean upstream |
| `~/Documents/DRAM-Cache-2023` | **25.1.0.1 (not old gem5)** | yes, 21 commits, 2026-09-25/26 | a **previous attempt** at this same job: the port to v25, part of NDC, and full-system setup. |
| `~/Documents/DRAM-Cache-ispass23-original` | **22.1.0.0** | no | the real ISPASS'23 artifact (code from Zenodo 10.5281/zenodo.7761938) |
| `~/Documents/gem5-upstream` | 22.1.0.0 | yes, tag v22.1.0.0 = 5fa484e2e | clean upstream, used for the diff below |
| `~/Documents/DRAM-Cache-gem5-v25` | 25.1.0.1 | yes | another v25 port that also contains private security work. I only read its file list; I copied nothing from it. |

- The `src/` of gem5-stable is identical to tag v25.1.0.1. The other differences are only in docs, CI files, README, CONTRIBUTING and AGENTS.md, which come from later commits on `origin/stable` (up to a9b193c59).
- **Mismatch with the task:** NDC_TASK.md §1 says DRAM-Cache-2023 is "older gem5". It is v25.1.0.1. The earlier attempt's own `docs/PROVENANCE.md` says it moved the v22 artifact to `DRAM-Cache-ispass23-original`. I therefore used **DRAM-Cache-ispass23-original as the ISPASS'23 reference**.
  - Its base is exactly v22.1.0.0. Diffing it against `gem5-upstream` at v22.1.0.0 shows no other changes.
- **Earlier attempt (DRAM-Cache-2023), for information only.** It decides hit/miss and the victim inside the manager, so its NDC design does not follow NDC_TASK §7.2. I treat it as read-only background and will not copy its NDC code.

### darchr/dram-cache-model on GitHub

`git ls-remote --heads` returns three branches:

| Branch | Commit | Base |
|---|---|---|
| `stable` | 5fa484e2e | exactly gem5 v22.1.0.0 |
| `dram_cache_disaggregated` | dc9503e, 2023-03-22 | v22.1.0.0 + model (6 commits by Akram/Babaie) |
| `dram_cache_CascadeLake` | 3224b16, 2023-03-22 | gem5 "DEVELOP-FOR-V20.2", i.e. older |

- **No branch looks like TDRAM work.** None of them has HBM3, TDRAM or NDC.
- I compared `dram_cache_disaggregated` with the local archive, ignoring comment lines. The model code is **identical**. The branch only adds:
  - BSD-3 license headers (Regents of the University of California, 2023) on `policy_manager.*` and `PolicyManager.py`;
  - `README.md` and `disaggregated_dram_cache_script.py`.
  
  It also drops two debug `std::cout` lines, in `traffic_gen/base.cc` and `abstract_mem.hh`.
- **Decision: port from `dram_cache_disaggregated`.**
  - It has the same code and the same v22.1 base as the archive, so the two are equally close to v25. The CascadeLake branch is further away (v20.2).
  - It has the authors' own license headers and sample script.
  - It has no debug output.
  - It is saved (a shallow fetch, 20 MB) in the session scratchpad. I will fetch it again in Phase 1.

## 2. Files the ISPASS'23 work added or changed (archive vs v22.1.0.0)

There are 7 new files and 24 changed files. Only one config file was touched, and there are no run scripts.

### 2.1 New files

| File | Lines | What | Plan |
|---|---|---|---|
| `src/mem/policy_manager.cc`, `.hh`, `PolicyManager.py` | 2118 / 489 / 70 | The DRAM cache manager. It is an `AbstractMemory` with three ports: `port`, `loc_req_port`, `far_req_port`. It has an ORB, a CRB and a far-write queue, plus a direct-mapped tag store in C++. | **Port** |
| `src/mem/dram_cache_ctrl.cc`, `.hh`, `DCacheCtrl.py` | 1905 / 448 / 46 | A unified controller from the companion 3DXPoint work. PolicyManager does not use it. | **Do not port** (Q5) |
| `src/mem/DRAMAlloyInterface.py`, plus the `DRAMAlloyInterface` C++ class added inside `dram_interface.{cc,hh}` | 155 | Alloy-style tag-and-data layout (`bytesPerBurst() = burstSize-16`). It is only needed for BEAR. | Postpone to Phase 5 |
| `disaggregated_dram_cache_script.py` (GitHub branch only) | 139 | Traffic generator → PolicyManager → HBMCtrl + MemCtrl | Becomes the basis of the T1.2 config |

### 2.2 Changed gem5 core files

| File | What the ISPASS'23 change does | In v25 already? | Plan |
|---|---|---|---|
| `mem_ctrl.hh/.cc`, `mem_interface.hh`, `nvm_interface.cc` | Keeps bus state, `readsThisTime` and read/write queue sizes **per interface**; adds a pseudo-channel filter in `chooseNext`; `inReadBusState(next, intr)`; `burstAlign`/`accessAndRespond` overloads | **Yes.** The authors upstreamed this: v25 `mem_interface.hh:196-217`, `mem_ctrl.cc:568,581`, `mem_ctrl.hh:765` | Nothing to re-apply |
| `mem_ctrl.hh` | `MemPacket::entryTime` is no longer const | Only `dram_cache_ctrl.cc` uses it | Not needed |
| `hbm_ctrl.cc/.hh`, `HBMCtrl.py`, `python/gem5/components/memory/hbm.py` | Read/write queues always split per pseudo-channel (`partitioned_q` removed); kick `nextReqEvent` on writes; retry-flag fix | **Yes:** v25 `hbm_ctrl.cc:71-72,160-201`. v25 `hbm_ctrl.hh:201` still declares an unused `partitionedQ`. | Nothing to re-apply |
| `dram_interface.cc/.hh` | The `DRAMAlloyInterface` class | No | Phase 5 (BEAR) |
| `physical.cc` | Skips creating a backing store for **null** memories that are not in the address map | **No:** v25 `physical.cc:111-130` | **Re-apply** (about 5 lines). Without it, every timing-only HBM/DDR device gets a host buffer, and an interleaved one hits a `fatal`. |
| `packet.hh` | Comments out `assert(STATIC_DATA\|DYNAMIC_DATA)` in `getConstPtr` | n/a | **Do not port**; if it fires, it is a real bug to report |
| `packet_queue.cc`, `xbar.cc`, `coherent_xbar.cc` | Comment out the queue >128 panic, the header delay >1 µs panic and the routing-table panic; add commented-out couts | n/a | **Do not port**; report if one fires (Q6) |
| `cpu/kvm/vm.cc` | Fixes a broken `panic()` format string | **Yes:** v25 `vm.cc:510-512` | Nothing |
| `ruby/structures/CacheMemory.*`, `ruby/system/RubySystem.cc` | Ruby `access_backing_store` fixes | n/a | Not needed (we use classic caches) |
| `traffic_gen/base.cc`, `abstract_mem.hh`, `python/m5/SimObject.py` | Debug prints | n/a | Drop |
| `src/mem/SConscript` | Registers the new SimObjects, sources and the flags `PolicyManager`, `DCacheCtrl`, `DecodePkt` | No | Re-add only the PolicyManager lines |

### 2.3 Configs and scripts

- The only config change is to `configs/example/gem5_library/x86-gapbs-benchmarks.py`: it adds `-n 1` to the GAPBS command line. That script still builds **Ruby MESI_Two_Level** (L1 32 KB, L2 256 KB, 2 banks), 2 cores, KVM→TIMING, and `DualChannelDDR4_2400(3GB)`. **It does not use the DRAM cache at all.**
- There is no full-system or 8-core DRAM-cache script anywhere in the artifact or on the GitHub branches. The one runnable DRAM-cache config is the traffic-generator sample script:
  - 4 GHz system clock;
  - `PolicyManager(range=1GiB, dram_cache_size=128MiB, orb=128, crb=32)`;
  - `HBMCtrl` with two `HBM_2000_4H_1x64(range=1GiB, in_addr_map=False, null=True)`, each with 32-entry read/write buffers;
  - `MemCtrl` with `DDR4_2400_16x4(range=1GiB, null)` and 64-entry buffers;
  - `createRandom` traffic in both its "linear" and "random" modes. That is a bug in the sample: linear mode also generates random addresses.
- **So I cannot say exactly what system ISPASS'23 built, because its scripts are not here.** What the evidence shows:
  - arXiv Table I (p.4) says private L1I 32 KB, private L1D **512 KB**, shared L2 8 MB, 8 cores, 5 GHz. TDRAM Table III repeats the same values, so 512 KB is not a typo.
  - Private L1 plus shared L2 is exactly the shape of gem5's Ruby `MESITwoLevelCacheHierarchy`, which the artifact's only full-system example uses. It is very likely they used Ruby MESI_Two_Level with a 512 KB L1D, which is two levels, not three.
  - The papers never say Ruby or classic.
  - If you have the original run scripts, please share them.
- Nothing in PolicyManager needs Ruby. It is a plain memory-side `AbstractMemory`, so the classic-cache plan in §5 works.
- The ISPASS far-memory link study (arXiv Sec. VI) used 100, 500 and 1000 ns round trip. The paper does not say how the link was built, and the artifact has no link code. In Phase 2 I will build a small crossbar plus a `Bridge` with 30 ns each way, as NDC_TASK §5 suggests.

## 3. gem5 API changes after v22.1 that touch these files

Sources: `RELEASE-NOTES.md` (v23.0 to v25.1.0.1) plus targeted greps of the v25 source. The Phase 1 compile will catch anything left.

| Release | Change | Effect on us |
|---|---|---|
| v23.0 | "Removes deprecated namespaces" | `policy_manager.hh` uses `Stats::` 36 times → `statistics::` |
| v23.0 | `DEBUG` guard renamed `GEM5_DEBUG`; `fs.py`/`se.py` deprecated | Write our own configs (stdlib or plain m5) |
| v23.0 | CPU stats renamed across models | Stat-parsing scripts use v25 names |
| v23.1 | Build configured with Kconfig; `scons PROTOCOL=` no longer works | Use `scons build/X86/gem5.opt` (build_opts/X86) |
| v23.1 | DRAMInterface stats `bytesRead/bytesWritten` → `dramBytesRead/dramBytesWritten` | Affects old-vs-new comparison in T1.3 |
| v23.1 | "Perf is now optional when using the KVM CPU model" (`usePerf`, `BaseKvmCPU.py:66`) | KVM can run with `perf_event_paranoid=4`, but exact instruction counts need perf (§4) |
| v24.0 | GCC 10–13 / Clang 6–16 supported; `Workload` → `obtain_resource` | We have GCC 13.3 |
| v24.1 | `simInsts`/`simOps` reset on `m5.stats.reset()` | Easier warm-up/measure windows |
| v24.1 | kB/MB/GB → KiB/MiB/GiB warnings | Use KiB/MiB in configs |
| v24.1 | Random number generator no longer shared between objects | Matches the "seeded RNG" rule (§7.3) |
| v24.1 | GCC 10–14, Clang 14–18 | |
| v25.0 | New exit-event and hypercall framework (m5 exit/workbegin handled by numbered hypercalls) | Affects ROI handling in Phase 2 and Phase 4 configs |
| v25.1 | Stats keep their group hierarchy and can be written to several files; O3 has a new `IQUnit` | O3 width/IQ settings are configured differently from v22 |

Things that still work as before or are new and useful:

- Port constructors that take an owner still exist (`port.hh:148,363`).
- `Packet` supports extensions (`base/extensible.hh`). I will use this to carry the NDC command and result (§7.3).
- `DRAMInterface` has `tCCD_L_WR` (`DRAMInterface.py:129`).
- v25 has **no HBM3 preset and no DDR4-3200 preset**. The presets are DDR4_2400 ×3, HBM_1000_4H_1x128/1x64, HBM_2000_4H_1x64, DDR5 4400/6400/8400 and LPDDR5. Both missing presets will be new classes in a new file.
- `HBMCtrl` picks the pseudo-channel by **PA bit 6**, hard-coded (`hbm_ctrl.cc:229`).

## 4. Machine check

| Item | Result |
|---|---|
| CPU | i9-14900K, 32 hardware threads (`nproc` = 32) |
| RAM | 62 GiB total, about 50 GiB available, 30 GiB swap. Note: the earlier attempt's audit said 31 GB; that is outdated. |
| Disk | 751 GB free on `/` |
| OS / kernel | Ubuntu 24.04.4, Linux 6.8.0-142 |
| Compiler | GCC 13.3.0. No clang. |
| Python / SCons | Python 3.12.3 (only version present), SCons 4.5.2 |
| Optional gem5 libraries | protobuf, hdf5, png, tcmalloc and capstone dev packages are **absent**. gem5 builds without them, with warnings. tcmalloc only affects speed. |
| /dev/kvm | readable and writable by this user (ACL `user:abhishek:rw-`) |
| `kernel.perf_event_paranoid` | **4**. A test `perf_event_open` (user-only, and with `exclude_host` as gem5 KVM uses) fails with **EACCES**. KVM can run with `usePerf=False`, but cannot then stop after exactly N instructions. Lowering it needs sudo (Q4). |
| gem5 resources in `~/.cache/gem5` | `x86-linux-kernel-6.8.0-52-generic-1.0.0` (62 MB) and `x86-ubuntu-24.04-gapbs-img-1.0.0` (5.7 GB). No NPB image and no SPEC image. |
| Built binaries | `DRAM-Cache-2023/build/X86/gem5.opt` (v25, earlier attempt), `DRAM-Cache-gem5-v25/build/X86/gem5.opt`, `Desktop/dcsec-gem5/build/X86/gem5.opt` (v25.0). **There is no built v22 (old) gem5.** |
| Can the v22 original be built here? | The earlier attempt tried in a scratch copy and recorded that it fails at configure. v22.1 bundles pybind11 2.8.1, which does not support Python 3.11+ (`PyFrameObject` is opaque). Python 3.12 is the only interpreter here. This is from their log; I have not re-run it. (Q3) |
| GAPBS (`benchmarks/gapbs-omp`) | bc, bfs, cc, tc built: dynamic PIE, OpenMP. **No m5ops/ROI markers** in the sources or symbols. A static non-OpenMP copy is in `benchmarks/gapbs`. |
| NPB 3.4.4 OMP | bt, cg, ep, ft, lu, mg, sp, **class C only**: dynamic PIE, no m5 symbols. **Class S is not built** (T2.4 needs it). There are no ROI markers in the sources either. |
| SPEC CPU2017 | Built `_r` binaries in `spec2017/gem5out/benchspec/CPU/*/exe/*.gem5static`, for example `mcf_r_base.gem5static`. They are statically linked. |
| GAPBS disk image | It may contain ROI-annotated GAPBS; gem5-resources images usually do. Not checked yet; mounting needs root. Phase 2 will check by booting. |

## 5. Porting plan

### Phase 1 (port, no behaviour change)

1. **Git (waiting on Q1).** Make the chosen gem5-stable a git repo: commit 1 is the pristine tree, then create branch `ndc`.
2. **Model files.** Copy `policy_manager.{cc,hh}` and `PolicyManager.py` from `dram_cache_disaggregated`. Change only:
   - (a) `Stats::` → `statistics::`;
   - (b) port routing. Today responses and retries are dispatched by comparing the port name with the literal `"system.mem_ctrl.loc_req_port"` (`policy_manager.cc:1814-1830`). Instead, each port stores at construction whether it is the local or the far port. Behaviour is the same in the sample config, and multi-manager systems will then work.
   - (c) anything else the v25 compiler rejects, each listed in CHANGED_FILES.md.
   
   Defaults stay as they were, including `orb_max_size=256`; configs set 128.
3. **Small core edits.** `SConscript` (PolicyManager registration) and `physical.cc` (the null-memory guard).
4. **Configs and tests** (new directory `configs/ndc/`):
   - The T1.2 Fig. 4 config: traffic generator → manager → one HBM2 channel + one DDR4 channel, 10 ms per test, using the paper's sizes (128 MiB cache, DDR4 3 GiB).
   - The hit / miss-clean / miss-dirty patterns will come from **crafted traffic**, because `always_hit`/`always_dirty` are inert in this code. Their only uses are commented out (`policy_manager.cc:1473,1537`). See Q10.
   - T1.4 (access counts against Table II) and T1.5 (MemTest).
5. **Build** `build/X86/gem5.opt` in the background with a log file. Expect about 20–30 minutes on 32 threads.
6. **T1.3 (old vs new).** Only possible if v22 can be built (Q3).

### Phase 2 (Table III system, baseline policy)

- **Memory side:** a new memory component.
  - 4 managers, each owning `AddrRange(0, 2GiB, intlvHighBit=13, intlvBits=2, intlvMatch=i)`.
  - Behind each manager, an HBMCtrl with two new `HBM3_6400` pseudo-channel interfaces. Each interface gets **its own correct 128 MiB device range**, and the manager sends device addresses rather than raw physical addresses.
  - Then a crossbar, a `Bridge` (30 ns each way) and a `DDR4_3200` `MemCtrl`.
- **Caches:** classic. `PrivateL1PrivateL2CacheHierarchy` (32 KB/32 KB/256 KB, 8-way), with the system crossbar as the point of coherence plus its snoop filter. No L3.
- **Board:** an X86 board that sees 2 GiB.
- **Classic packets.** The manager must accept the packets classic caches send. Today it:
  - `assert(needsResponse)` (`policy_manager.cc:1553`), which breaks on `WritebackDirty`;
  - panics on anything that is neither a read nor a write (`:170`), which breaks on `CleanEvict` if it reaches memory.
  
  I will handle them the way `MemCtrl::recvTimingReq` does. This is a behaviour change for classic-cache packets only; traffic-generator packets are unaffected.
- **Address mapping.** The baseline maps sets from low address bits after removing the interleave bits (`AddrRange::removeIntlvBits`).

### Phase 3 (NDC, outline)

- **New classes:**
  - `NDCHBMCtrl : HBMCtrl` handles credits, RES, deferred write responses, and no write merging or write-queue read hits for NDC packets.
  - `NDCDRAMInterface : DRAMInterface` holds a real backing store (`null=False`, not in the address map) plus a per-row metadata area. It runs the tag compare, victim choice and victim-buffer logic inside its burst-issue path.
  - The manager gets an NDC mode that knows only the device responses.
  - A packet extension carries the NDC command and result.
- **Who owns the data.**
  - The manager stays an `AbstractMemory` in the address map. Its backing store *is* the main-memory (DDR4) contents, and the DDR4 interface is timing-only. That backing store is what KVM maps.
  - Real cached data and tags live in the NDC HBM stores.
  - Before KVM or a checkpoint, `memWriteback()` and `memInvalidate()` flush the HBM into it.
  
  I'll put this decision in ASSUMPTIONS.md when Phase 3 starts.

## 6. Risks

1. **The PolicyManager design is far from NDC §7.**
   - Hits, misses and tag updates are decided **when a request arrives at the manager** (`handleRequestorPkt`, `policy_manager.cc:1345-1440`).
   - Writes are acknowledged on arrival (`:1385`).
   - Tags exist **only in C++** (`tagMetadataStore`).
   - The HBM gets the **raw physical address**, so where a line sits in the HBM has nothing to do with its set.
   - Far writes carry zero-filled dummy data (`getPacket`, `:1599`). Real data lives only in the manager's own backing store.
   - Atomic and functional accesses go straight to the manager's backing store, with no cache behaviour.
   
   This is fine for the baseline, but NDC is mostly new code and not a policy flag. Phase 3 is the largest phase.
2. **The three known problems are present in this copy:**
   - (a) the sample config sets the HBM to `null=True, in_addr_map=False`;
   - (b) both pseudo-channel interfaces get the full 1 GiB main-memory range, while the cache is 128 MiB. Since HBMCtrl splits on PA bit 6, each pseudo-channel decodes a 1 GiB space it only half uses, so the geometry is wrong;
   - (c) `addr_size=64`, and the tag is `bits(addr, 63, index+6)` (`:1773`).
   
   These are kept in Phase 1 (no behaviour change) and fixed in Phase 2/3 configs.
3. **The old binary may not be buildable** (Python 3.12 and pybind11 2.8.1), so T1.3 may need a user-space Python 3.10.
4. **KVM fast-forward to exactly 1 B instructions needs perf**, which needs sudo. The fallback is the atomic CPU. That is about 8 × 1.1 B instructions per workload, roughly 1 hour per checkpoint at a few MIPS; the checkpoint is taken once and reused by all configs.
5. **ROI markers are missing** from the GAPBS-omp and NPB binaries. FS needs annotated builds on a disk image:
   - building or downloading an NPB image (several GB) and adding a SPEC data disk;
   - none of this is done yet, and it is asked before Phase 4.
6. **Simulation cost.** 8 O3 cores, 200 M detailed instructions per core, and more than 15 workloads × 4 configs. I will measure KIPS in Phase 2 before estimating.
7. **2 GB guest memory.** Eight SPEC `_r` copies may not fit (for example Mix7 with gcc ×4). To be measured in Phase 4.

## 7. Where the papers and NDC_TASK.md disagree

These are the cases that change code; the full list is in PROGRESS.md.

- **Mapping.** NDC Fig. 11b is an "exemplar". It puts BG/Bank in the lowest page-frame index bits, then Rank, then Row. It has PA[6] as "channel", which spreads a page over only 2 channels, and no field for further channel bits. NDC_TASK uses PA[13:12] for 4 HBM3 channels, then BG1, bank and row. I will follow NDC_TASK and record it (Q7).
- **Extra tag beats.** TDRAM Sec. VI implies NDC needs 2 extra bus beats (1 cycle) to send the tag with RD/WR. NDC_TASK does not include this (Q8).
- **Where the +1.25 ns applies.** NDC states it as read latency (ΔCL). Applying it also to the CR and write responses is NDC_TASK's inference. It is fine, and I will record it.
- **NDC IDD4W.** "+9.4%" for NDC IDD4W is not stated in the NDC paper; only IDD4R +5.6% is. This is Phase 5.
- **TDRAM timings.** TDRAM's tRRD is a single value with no S/L split. Its tRCD_WR = 6 ns goes with its own tRCD = 12 ns; NDC uses 7.5 ns. Using 6 ns with tRCD = 7.5 ns is an assumption to record.
- **ISPASS'23 method.** ISPASS'23 is time-based: 100 ms warm-up from the ROI, a checkpoint, then 1 s or until the ROI ends. NDC uses 1 B / 100 M / 100 M instructions. The 3.5% cold-miss figure is from ISPASS.
