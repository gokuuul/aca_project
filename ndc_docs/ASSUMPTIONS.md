# Assumptions

Every value or behaviour that is not in the papers: the value chosen and why.

| # | Topic | Choice | Why / source | Status |
|---|---|---|---|---|
| A0.1 | ISPASS'23 reference code | `~/Documents/DRAM-Cache-ispass23-original`, which is code-identical to darchr `dram_cache_disaggregated` | DRAM-Cache-2023 is an earlier v25 attempt, not the original | confirmed (Q2) |
| A0.2 | Port source | darchr `dram_cache_disaggregated` (dc9503e) | Same code as the archive, with the authors' license headers, on the same v22.1 base | confirmed |
| A0.3 | Unified DCacheCtrl | not ported | PolicyManager does not use it | confirmed (Q5) |
| A0.4 | Safety checks the v22 tree disabled | kept on | Disabling them hides bugs | confirmed (Q6) |
| A0.5 | NDC address bits | PA[6] = pseudo-channel, PA[7] = bank group bit 0, PA[13:12] = HBM3 channel; every bit position is a parameter | NDC_TASK §4.4. NDC Fig. 11b is an "exemplar" with only 2 channels via PA[6]. gem5 HBMCtrl splits pseudo-channels on PA[6] (`hbm_ctrl.cc:229`) | confirmed (Q7) |
| A0.6 | Extra tag beats on RD/WR | option, off by default | TDRAM Sec. VI implies 2 beats (1 cycle); the NDC paper (main source) is silent | confirmed (Q8) |
| A0.7 | Fast-forward | KVM boot, then atomic CPU for 1 B instructions, then `memWriteback`, then checkpoint; one checkpoint per workload, shared by all configs | perf counters blocked (`perf_event_paranoid=4`) and no sysctl allowed | confirmed (Q4) |
| A0.8 | SPEC mode | SE mode, one process per core | No SPEC disk image needed | confirmed (Q11) |
| A0.9 | NPB / GAP inputs | NPB class C, GAP `-g 22` | ISPASS'23 values; the NDC paper gives none | confirmed (Q11) |
| A1.1 | Phase 1 fidelity | Faithful port: keep null HBM, full-range HBM interfaces, `addr_size` 64, raw physical address to the HBM, and port dispatch by name | Fig. 4 comparison against the original; each problem is fixed in Phase 2 as its own commit | confirmed |
| A1.2 | Phase 1 HBM2 read/write buffers | 64 entries each (preset default; HBMCtrl gives each pseudo-channel 32) | arXiv Table I says 64 each; the authors' sample script sets 32 | Phase 1 |
| A1.3 | Phase 1 system clock | 4 GHz | authors' sample script (no CPU in these tests) | Phase 1 |
| A1.4 | Fig. 4 traffic | linear 64 B requests at 1 per ns (64 GB/s offered); a 128 MiB warm-up pass sets the cache state; 10 ms measured window; hit / miss-clean / miss-dirty made with address patterns (`configs/ndc/ispass23_traffic.py` header), not the inert `always_hit`/`always_dirty` knobs | the paper does not give the generator settings; the patterns gave the intended type for 100% of requests in every case | Phase 1 |
| A1.5 | Fig. 4 paper values other than 29.94 GB/s | read from the bar chart (±0.5 GB/s) | only 29.94 is printed in the paper | Phase 1 |
| A1.6 | MemTest setup | 8 testers, 1-byte accesses (MemTest only does those), regions 256 KiB each, 128 MiB apart (same sets), MemTest default mix | exercises hits and clean and dirty misses | Phase 1 |
| A2.1 | Partial-line writes (e.g. a DMA `WriteReq` < 64 B) in the baseline | handled like a full-line write: tag read, then a local write that marks the whole line dirty; on a miss the rest of the line is **not** fetched from main memory first | this is the ISPASS'23 `CascadeLakeNoPartWrs` policy (its name says it assumes no partial writes). Data stays correct because the data lives in the manager's backing store; only the timing of such rare writes is optimistic (one far read missing). Classic caches write whole lines, so this affects only uncacheable or DMA partial writes | Phase 2 |
| A2.2 | Baseline (direct-mapped) HBM interfaces | stay `null=True` (timing only): the baseline's data lives in the manager's backing store, as in ISPASS'23 | NDC_TASK §7.1 asks for real data in the HBM for the NDC configs; the baseline only needs correct timing. Its HBM now gets device addresses and correct ranges (P2-6, P2-7) | Phase 2 |
