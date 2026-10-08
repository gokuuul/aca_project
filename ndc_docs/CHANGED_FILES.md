# Edits to existing gem5 files

Every edit to a file that exists in upstream gem5 v25.1.0.1, with the reason. New files (`policy_manager.*`, `PolicyManager.py`, `configs/ndc/*`, `ndc_*` / `NDC*`) are not listed.

| File | Change | Why | Phase / commit |
|---|---|---|---|
| `.gitignore` | rules for m5out*/, `__pycache__`/, ndc_runs/, ndc_logs/, checkpoints, disk images | keep outputs out of git | 0 / commit 1 |
| `src/mem/SConscript` | register `PolicyManager.py` (SimObject + `Policy` enum), `policy_manager.cc`, debug flag `PolicyManager` | build the ported manager (same as ISPASS'23 SConscript, without DCacheCtrl/DRAMAlloyInterface/DecodePkt) | 1 |
| `src/mem/physical.cc` | memories outside the address map that are null get no backing store (`continue` before the interleave check) | re-applies the ISPASS'23 change; v25 would allocate a host buffer for each timing-only HBM/DDR device and `fatal` on interleaved ones | 1 |

Changes to the imported model files (not upstream files, listed for review):

| File | Change | Why |
|---|---|---|
| `src/mem/policy_manager.hh`, `.cc` | `Stats::` → `statistics::` (36×) | namespace removed in v23.0 |
| `src/mem/policy_manager.hh` | `QueuedResponsePort(name, &_polMan, queue)` → `QueuedResponsePort(name, queue)`; `RequestPort(name, &_polMan)` → `RequestPort(name)` | owner argument removed (QueuedResponsePort) / deprecated (RequestPort) in v25 |

Phase 2 fixes of known problems in the ISPASS'23 manager (one commit each):

| # | Commit | Files | Change | Check |
|---|---|---|---|---|
| P2-1 | port dispatch by side | `policy_manager.{hh,cc}` | `ReqPortPolManager` gets `Side {LOC, FAR}` at construction; `recvTimingResp`/`recvReqRetry` dispatch on it instead of comparing the port name with `"system.mem_ctrl.loc_req_port"` (which silently dropped responses for any other name) | T1.4 stats identical to Phase 1 (0 diff lines, all 6 cases) |
| P2-2 | F1.1: set/tag from the line address | `policy_manager.{hh,cc}` | `returnIndexDC`/`returnTagDC` take the offset width from `blockSize` (64 B), not from the request size (the `size` argument is removed); the victim address kept in the tag store is line-aligned; a write-back is always one 64 B line (was: the size of the evicting request) | T1.4 stats identical to Phase 1 (0 diff lines). `ndc_tests/f11_subline_writeback.py` (32 B × 20,000, reads and writes): 10,000 dirty misses → exactly 10,000 write-backs, 10,000 DDR4 writes, 640,000 B. 10 ms 32 B run: 724,213 dirty misses / 724,198 write-backs (15 in flight at the end). MemTest: 0 errors, 408,207 dirty misses / 408,185 write-backs (22 in flight) |
| P2-3 | tag width from the configured size | `policy_manager.{hh,cc}`, `PolicyManager.py` | `addr_size` parameter (default 64) removed; the tag's top bit comes from `ceilLog2(range.size())` of the managed range (3 GiB → 32 address bits → 5-bit tag for 128 MiB); `fatal` if the range does not start at 0 | T1.4 stats identical; config.ini differs only by the removed `addr_size=64` |
| P2-4 | classic-cache packets: writebacks without a response | `policy_manager.{hh,cc}` | `accessAndRespond` no longer `assert(needsResponse)`; a packet that needs no response (`WritebackDirty`/`WritebackClean`) is freed later through `pendingDelete`, as in `MemCtrl` (this was the authors' own commented-out code). Other packet types: `ReadSharedReq`/`ReadExReq`/`ReadCleanReq`/`ReadReq` are reads and `WriteReq`/`WriteLineReq` writes, already handled; `CleanEvict`/`UpgradeReq` are absorbed by the coherent crossbar and never reach memory (same as `MemCtrl`, which also panics on them). Partial writes: see A2.1 | Before: cached MemTest aborts with `Assertion 'needsResponse' failed` (`ndc_runs/p2c4_before.log`). After: cached MemTest with 0% functional accesses passes (200 k loads); T1.4 PASS |
| P2-5 | F2.1: functional accesses see in-flight data | `policy_manager.{hh,cc}` | `RespPortPolManager::recvFunctional` now checks, newest first: writes waiting in the CRB (`trySatisfyFunctionalFromCRB`, new), then responses waiting in the port's own queue (`queue.trySatisfyFunctional`, as `MemCtrl::MemoryPort` does), then the backing store. A functional write updates every copy | Before: cached MemTest (50% functional) panics: tester 0 reads `d2`, expected `59` (`ndc_runs/p2c4_dbg.log`, traced below). After: T1.5 both variants PASS (0 errors, 4 M loads each); a second cached variant (2 KiB L1, 64 KiB regions) PASS; T1.4 stats identical |
| P2-6 | interleaved managers; device addresses to the HBM | `policy_manager.{hh,cc}` | index and tag come from `getAddrRange().removeIntlvBits(PA)` (unchanged for a non-interleaved range); local (HBM) packets carry the line's device address `index × 64` in [0, dram_cache_size) instead of the raw physical address, with the ORB key in a `LocMemSenderState`; far (DDR4) packets keep the physical address | T1.4 PASS, same latency (its addresses map to the same banks/columns); F1.1 regression PASS; T1.5 both variants PASS. Interleaving itself is tested on the Phase 2 system (T2.5) |
| P2-7 | own range per HBM interface (problem b, F1.2) | `configs/ndc/ispass23_memory.py` | each HBM pseudo-channel gets half of [0, 128 MiB), split on address bit 6 (`AddrRange(0, size=CACHE_SIZE, masks=[1<<6], intlvMatch=pc)`), instead of the full 3 GiB main-memory range; gem5 now models 64 MiB per pseudo-channel (was 4 GiB). DDR4 keeps the paper's 3 GiB, which gem5 rounds to a 4 GiB geometry (cannot be avoided for a non-power-of-two size; the Phase 2 system uses 2 GiB) | T1.4 PASS; T1.2 PASS (numbers in VERIFY.md) |


| P2-8 | manager advertises its own range | `policy_manager.cc` | `getAddrRanges()` returns the manager's own (possibly interleaved) range instead of `farReqPort.getAddrRanges()`; with four managers sharing one DDR4 each one claimed all of main memory (crossbar `fatal: two ports responding within range`) | Phase 2 memory builds; `dc_ch`/`dc_all` route each line to its channel's manager only (T2.3) |
