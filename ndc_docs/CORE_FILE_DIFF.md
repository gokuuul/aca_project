# The 24 core files the ISPASS'23 work changed: archive vs gem5 v25

Trees:
- archive = `~/Documents/DRAM-Cache-ispass23-original` (gem5 v22.1.0.0 + ISPASS'23)
- v22 = `~/Documents/gem5-upstream` (tag v22.1.0.0)
- v25 = this repo (src identical to tag v25.1.0.1)

How each file was classified:
1. I took the ISPASS'23 change, which is the diff v22 → archive.
2. I looked for the same change in v25.
3. I read every archive → v25 hunk in that region.

No file is byte-identical. "Same behaviour" means v25 does what the ISPASS'23 change intended. The other hunks in those files are unrelated upstream edits, which I name where they touch the same code.

Command to repeat: `diff -u <archive>/<f> <v25>/<f>`, and `diff -u <v22>/<f> <archive>/<f>` for the ISPASS change alone.

| # | File | Verdict | Difference |
|---|---|---|---|
| 1 | `src/mem/mem_ctrl.cc` | **different** | **Bug in archive.** `doBurstAccess` increments the old controller-level `readsThisTime`/`writesThisTime` (archive `mem_ctrl.cc:829,835`), but the switching logic reads the per-interface `mem_intr->readsThisTime`/`writesThisTime` (`:1040,1127`), which nothing increments. Effects in the archive: `min_reads_per_switch`/`min_writes_per_switch` never trigger; `rdPerTurnAround`/`wrPerTurnAround` always sample 0; reads keep the bus until the read queue empties, and writes keep it until the write queue drops below the low threshold. v25 increments the per-interface counters (`mem_ctrl.cc:822,828`), so turnaround behaviour differs under mixed read/write traffic. Other v25 changes: drain completion is checked in `processNextReqEvent`; the `nextReqEvent` kick in `drain()` is fixed (archive and v22 schedule it only when the write queue is *empty*, which is inverted); `neitherReadNorWriteReqs` stat is back; backdoor requests; functional reads served from the response queue now become a response. |
| 2 | `src/mem/mem_ctrl.hh` | same behaviour | v25 has `inRead/WriteBusState(bool, const MemInterface*)`. The archive-only helpers `bytesPerBurst()`, `burstAlign(addr)` and `accessAndRespond(pkt, lat)` (one-argument forms for `dram_cache_ctrl`) are gone; PolicyManager does not use them. `MemPacket::entryTime` is const again (only `dram_cache_ctrl` wrote it). `getAddrRanges` is protected in v25 and public in the archive. |
| 3 | `src/mem/mem_interface.hh` | same behaviour | v25 has the same per-interface `readsThisTime`, `writesThisTime`, `readQueueSize`, `writeQueueSize`, `busState` and `busStateNext`. Differences: `bytesPerBurst()` is not virtual in v25 (the archive made it virtual for `DRAMAlloyInterface`; matters only for BEAR in Phase 5), and `deviceSize` is `uint64_t` (larger devices possible, same results). |
| 4 | `src/mem/hbm_ctrl.cc` | same behaviour | Queues are always split per pseudo-channel: thresholds use `writeBufferSize/2`, and fullness checks use per-interface counts. Writes kick `nextReqEvent`. The read-retry flag for pseudo-channel 0 is the controller's. v25 only drops the `MemCtrl::` qualifiers (no subclass overrides them, so same call) and adds `recvMemBackdoorReq`. Both pick the pseudo-channel by PA bit 6 (v25 `:229`). |
| 5 | `src/mem/hbm_ctrl.hh` | same behaviour | `readQueueFull()` is removed in both. v25 adds a backdoor declaration and still declares an unused `bool partitionedQ` (`:201`). |
| 6 | `src/mem/HBMCtrl.py` | same behaviour | `partitioned_q` is removed in both; only the import order differs. |
| 7 | `src/python/gem5/components/memory/hbm.py` | same behaviour | `ctrl.partitioned_q = False` is removed in both. The other hunks are upstream stdlib changes. |
| 8 | `src/mem/nvm_interface.cc` | same behaviour | Same `inReadBusState(..., this)` calls (v25 without the cast). Stats renamed to `nvmBytesRead/Written` (v23.1). NVM is not used. |
| 9 | `src/mem/dram_interface.cc` | **different** | **Bug in archive.** In `Rank::isQueueEmpty` and the self-refresh check, the archive passes `(MemInterface*)(this)` where `this` is a `Rank`. That is undefined behaviour: it reads the bus state from the wrong object. v25 passes `&(this->dram)`, which is correct (`:1184,1186,1835`). So refresh/power-down decisions may differ from the archive. The archive also comments out the "burst size must be a power of two" check (`fatal_if`) and one DPRINTF, and adds the `DRAMAlloyInterface` class; v25 keeps the check. The rest of the timing model is the same as v22 apart from the stat renames `bytesRead/Written → dramBytesRead/Written`. |
| 10 | `src/mem/dram_interface.hh` | different (only matters for BEAR) | The `DRAMAlloyInterface` class is not in v25 (Phase 5). v25 rank names are `<dram>.rankN`. |
| 11 | `src/mem/physical.cc` | **different, re-apply** | v25 has no null guard for memories outside the address map (`:111-130`): it builds a host backing store for every such memory and `fatal`s if the memory is interleaved. **Re-applied in Phase 1.** The other hunks are upstream (`Addr` instead of `long` sizes; checkpoint restore no longer skips zero words). |
| 12 | `src/mem/packet.hh` | different (archive disabled a check) | The archive comments out `assert(STATIC_DATA\|DYNAMIC_DATA)` in `getConstPtr`. v25 has it (`:1227,1236`). Kept on (Q6). |
| 13 | `src/mem/packet_queue.cc` | different (archive disabled a check) | The archive comments out the queue-size panic (it had been raised from 128 to 256 first). **v25 has the panic with the limit raised to 1024.** Kept on (Q6). |
| 14 | `src/mem/xbar.cc` | different (archive disabled a check) | The archive comments out the `headerDelay > 1 us` panic. v25 has it (`:126`). Kept on. |
| 15 | `src/mem/coherent_xbar.cc` | different (archive disabled a check) | The archive comments out the routing-table-size panic (one place) and adds commented-out couts. v25 has the check at `:346` and also at `:414`. Kept on. |
| 16 | `src/mem/abstract_mem.hh` | different (debug only) | The archive prints `here` in `system()`. Not ported. |
| 17 | `src/cpu/testers/traffic_gen/base.cc` | different (debug only) | The archive prints every packet to stdout. Not ported; the GitHub branch already dropped it. |
| 18 | `src/python/m5/SimObject.py` | different (debug only) | Commented-out prints and `from builtins import print`. Not ported. |
| 19 | `src/cpu/kvm/vm.cc` | same behaviour | The panic format-string fix is upstream (`vm.cc:510-512`, slightly different wording). |
| 20 | `src/mem/SConscript` | different, re-apply | The archive registers `PolicyManager`, `DCacheCtrl` and `DRAMAlloyInterface`, plus debug flags `PolicyManager`, `DCacheCtrl` and `DecodePkt`. Phase 1 re-adds only `PolicyManager` (SimObject, enum, source, debug flag). |
| 21 | `src/mem/ruby/system/RubySystem.cc` | **different, not in v25** | The archive's `access_backing_store` fatal check and early return in `memWriteback` are absent in v25. Not needed: we use classic caches. |
| 22 | `src/mem/ruby/structures/CacheMemory.cc` | **different, not in v25** | The archive's cache-trace recording from the backing store is absent in v25. Not needed (Ruby). |
| 23 | `src/mem/ruby/structures/CacheMemory.hh` | different, not in v25 | The archive uses `PARAMS(RubyCache)`; v25 still uses `typedef RubyCacheParams Params` (`:70`). Not needed. |
| 24 | `configs/example/gem5_library/x86-gapbs-benchmarks.py` | different | The archive adds `-n 1` to the GAPBS command. v25 does not. Our own configs will pass `-n 1`. |

## Effect on Phase 1 test T1.3 (old vs new)

Rows 1 and 9 mean the new build will **not** match the old one exactly, even with an identical PolicyManager:
- Row 1 (turnaround counters) changes HBM and DDR4 scheduling whenever reads and writes mix. This affects the 67%-read case, and every miss case, since misses mix reads and writes.
- Row 9 (undefined behaviour in refresh) can change refresh timing.

The DRAM-cache event counts (hits, misses, clean/dirty) for a given address stream should still match exactly, because they do not depend on DRAM timing in this model. They are decided when a request arrives, and arrival order does not change for an open-loop traffic generator at a fixed rate. Bandwidth may differ.

## Python parameter defaults, v22 vs v25 (the compiler would not catch these)

Method: an AST script (`paramdiff.py`, in the session scratchpad) compares every `Param` default of every class in both trees.

Files checked: `MemCtrl.py`, `HBMCtrl.py`, `MemInterface.py`, `DRAMInterface.py`, `AbstractMemory.py`, `qos/QoSMemCtrl.py`, `XBar.py`, `Bridge.py`, `memtest/MemTest.py`, `traffic_gen/BaseTrafficGen.py`, `traffic_gen/PyTrafficGen.py`.

| File | Change |
|---|---|
| MemCtrl.py, MemInterface.py, QoSMemCtrl.py, XBar.py, traffic gen | **no default changed** (only deprecated `master/slave` aliases removed) |
| DRAMInterface.py | **no existing preset changed.** `HBM_2000_4H_1x64` and `DDR4_2400_16x4` are identical. New: DDR5 4400/6400/8400 and LPDDR5 presets. |
| HBMCtrl.py | `partitioned_q` removed (same as the archive) |
| AbstractMemory.py | new `writeable` (True) and `collect_stats` (True); the old behaviour equals these defaults |
| Bridge.py | split into abstract `BridgeBase` + `Bridge`; same params and defaults (delay 0 ns, req/resp size 16) |
| MemTest.py | new `percent_atomic` (default 0, the old behaviour) |

## Release-note items for MemCtrl / HBMCtrl / DRAMInterface / statistics / params (v23.0 – v25.1.0.1)

From `grep -n -i -E "MemCtrl|HBM|DRAMInterface|MemInterface|statistic|stats|Param|default" RELEASE-NOTES.md`, up to the v22.1 section:

| Release | Item | Impact |
|---|---|---|
| v23.0 | Deprecated namespaces removed | `Stats::` → `statistics::` in policy_manager.hh |
| v23.0 | CPU stats renamed and unified | Our stat parsers use v25 names |
| v23.1 | DRAMInterface `bytesRead/bytesWritten` → `dramBytesRead/dramBytesWritten`; NVM → `nvmBytes*` | T1.3 compares the old names to the new ones |
| v24.0 | New Python statistics API (`get_simstat`) | optional |
| v24.1 | `simInsts`/`simOps` reset on `m5.stats.reset()` | Warm-up/measure windows: counts are per window now |
| v24.1 | kB/MB/GB → KiB/MiB/GiB (warning) | Use KiB/MiB in configs |
| v24.1 | Random generator no longer shared between objects; "may modify simulation results" | Results from seeded random traffic differ from v22 |
| v25.0 | `OptionalParam`, `DictParam` | available |
| v25.0 | Exit-event framework: hypercall 4 = ROI begin (default: **reset stats**), 5 = ROI end (default: **dump stats**) | Phase 2/4 ROI handling must override these defaults for warm-up/measure windows |
| v25.1 | Stats keep group hierarchy; multiple `--stats-file` outputs | Stat names may gain group prefixes; check parsers |
| v25.1 | Page-walk cache no longer instantiated by default (e.g. `PrivateL1PrivateL2`) | Phase 2: the NDC Table III system has no walk cache, so this is fine; record it in the T2.1 checklist |

None of the release notes mention a change to MemCtrl, HBMCtrl or DRAMInterface defaults. This agrees with the parameter diff above.
