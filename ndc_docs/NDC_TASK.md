# Task: port the ISPASS'23 DRAM cache to gem5 v25, then build the Native DRAM Cache (NDC) on top of it

You are helping a PhD student. This is a long job, so work in phases (Section 8). At the end of every phase, stop, give the report in Section 9, and wait for my OK before starting the next phase.

## 1. Paths
- gem5 v25.1.0.1 (all new work goes here; git repo, branch ndc): /home/abhishek/Desktop/gem5-stable
- Do not touch: /home/abhishek/Documents/gem5-stable (an identical unpacked copy, not used)
- ISPASS'23 DRAM cache code on gem5 v22.1.0.0 (reference only, never edit): /home/abhishek/Documents/DRAM-Cache-ispass23-original
  - Same model code, with license headers and a sample script: github.com/darchr/dram-cache-model, branch dram_cache_disaggregated (commit dc9503e). This branch is the port source.
- Earlier v25 attempt at this task (read only; may be consulted for mechanical port fixes, never for design): /home/abhishek/Documents/DRAM-Cache-2023
- Never use: /home/abhishek/Documents/DRAM-Cache-gem5-v25 (contains private security work)
- GAPBS (OpenMP): /home/abhishek/Documents/benchmarks/gapbs-omp
- NPB 3.4.4 OpenMP binaries: /home/abhishek/Documents/NPB3.4.4/NPB3.4-OMP/bin
- SPEC CPU2017: /home/abhishek/Documents/spec2017
- Papers (PDF) in gem5-stable/ndc_docs/papers/ - read them whenever this prompt is not enough:
  - DSE-ISPASS.pdf, DSE-Arxiv.pdf: Babaie, Akram, Lowe-Power, "Enabling Design Space Exploration of DRAM Caches..." (ISPASS'23 short paper + long arXiv version)
  - Native_DRAM_Cache.pdf: Ryu et al., "Native DRAM Cache: Re-architecting DRAM as a Large-Scale Cache for Data Centers", ISCA 2024
  - Modeling_HBM2_in_Gem5.pdf: Akram et al., the gem5 HBM2 controller (HBMCtrl)

## 2. Ground rules
- Check the exact gem5 version in gem5-stable (src/base/version.cc) and state it in your first report.
- Create a git branch "ndc" in gem5-stable. Commit at the end of every phase.
- Never copy old gem5 core files over v25 files. Re-apply only the specific changes the DRAM cache work made.
- Put new code in new files where possible (ndc_* / NDC*). Keep edits to existing gem5 files small and list every one in ndc_docs/CHANGED_FILES.md.
- Every NDC rule in the code gets a one-line comment naming the paper section or figure, e.g. // NDC Sec. IV-C: victim priority invalid > clean > dirty
- Keep these files current in ndc_docs/:
  - PROGRESS.md: done, next, open questions. Read it first in every new session.
  - ASSUMPTIONS.md: every value or behaviour that is not in the papers, the value you chose, and why.
  - VERIFY.md: for every test: exact command, expected result and how you computed it, actual result, PASS/FAIL.
- Run long builds and simulations in the background with a log file (nohup ... > log 2>&1 &) and check the log; a single command can time out.
- Ask me before: sudo, installing packages, downloads over ~1 GB, building disk images, deleting anything.
- If the papers, this prompt and the code disagree, or something is unclear, do not guess silently. Put it under "Open questions" in PROGRESS.md and ask me at the end of the phase (right away if it blocks you).
- Simple, readable code over clever code. I will read it line by line.

## 3. What we start from (code and related papers)
- The ISPASS'23 model: a DRAM cache manager replaces the memory controller and sits outside the on-chip coherence domain. It sends requests to a local (near) memory controller for the DRAM cache (one HBM2 channel = 2 pseudo-channels, gem5 HBMCtrl) and to a far memory controller (DDR4). Policies live in the manager's state machine.
- Buffers: ORB (outstanding requests) 128, CRB (conflicting requests) 32, WB buffer (dirty lines going to main memory) 64. Manager frontend+backend latency 20 ns round trip. Local and far controllers: 64-entry read and write queues.
- Baseline policy (Intel Cascade Lake-like): direct-mapped, 64 B lines, insert on miss, write-back. Tag and metadata sit in the ECC bits next to the data, so every tag check reads the whole line. Memory accesses per request (arXiv Table II):
  read hit 1 | read miss, clean victim 3 | read miss, dirty victim 4 | write hit 2 | write miss, clean victim 2 | write miss, dirty victim 3
- The manager is probably a SimObject called PolicyManager (src/mem/policy_manager.*, PolicyManager.py), maybe with a set-associative variant (sa_policy_manager) and a unified controller (dram_cache_ctrl). Find the real names.
- Problems seen in another copy of this code; check whether this copy has them: (a) the HBM interfaces use null=True and in_addr_map=False, so the HBM stores no data and tags exist only in C++ state; (b) both HBM pseudo-channel interfaces get the full main-memory range, giving a wrong geometry; (c) addr_size defaults to 64, so the stored tag is far wider than real hardware.
- On-chip caches in the ISPASS'23 papers (arXiv Table I): private L1I 32 KB, private L1D 512 KB, one SHARED 8 MB L2 (the last-level cache), then the DRAM cache. The NDC system changes this: L1D becomes 32 KB, each core gets a PRIVATE 256 KB L2, and there is NO shared SRAM cache. Remove the shared 8 MB L2 and connect the DRAM cache directly below the eight private L2s (Section 5). Do not reason in level numbers. A 512 KB L1D is unusual, so the old scripts may build an extra level (e.g. a three-level Ruby protocol); in Phase 0 report exactly what they build.
- (Phase 0 result: the branch below is code-identical to the local v22 archive and is the port source; no TDRAM/NDC branch exists.) A possibly newer copy of the same model: github.com/darchr/dram-cache-model, branch dram_cache_disaggregated (its README says it holds the model for this paper; it has gem5's KCONFIG.md). In Phase 0: compare it with DRAM-Cache-2023 and port from whichever is closer to v25 (say which and why). Also list every branch (git ls-remote --heads https://github.com/darchr/dram-cache-model) and tell me if any branch looks like the TDRAM work (HBM3 interface, TDRAM or NDC models). If so, use it as a reference only.
- TDRAM paper (ndc_docs/papers/TDRAM.pdf; Babaie et al., HPCA 2025): same group, built on this same gem5 DRAM cache model, HBM3-based, and it also modelled NDC for comparison. Use it for: (a) HBM3 structure: each 64-bit channel is two 32-bit pseudo-channels with 32 B access granularity that share the row and column command buses; (b) HBM3 timing values the NDC paper does not give (Section 7.4); (c) its point that NDC's RES needs a data-bus direction change (Section 7.3). Do NOT copy its system or its TDRAM-only changes: 8 Gb/s, close page, RoCoRaBaCh, 8 GiB cache, DDR5, its Xeon-Max-like system and caches, LoopPoint sampling, tag-mat timings, paired banks, pseudo-channels turned into independent channels.
- Loose sanity check only (different system): in TDRAM's runs, NDC was about 3% faster than no DRAM cache and roughly 10% faster than the Cascade-Lake-like design.

## 4. Native DRAM Cache (NDC) - what to build
NDC changes the DRAM so that tag compare, way selection and replacement happen inside the DRAM subarray. The NDC authors ran their gem5 experiments on the ISPASS'23 model (their ref. [8]), so building on it matches what they did.

4.1 Organisation
- One cache set = one DRAM row. The row's metadata (tag, valid V, dirty D of every way) is in a metadata MAT (MD-MAT); the data blocks are in the data MATs of the same row.
- NDC16: 16 ways x 64 B = the whole 1 KB row (main target). NDC8: 8 ways, half a row (variant).
- No predictors (no MissMap, no MAP-I), no on-chip SRAM tags.

4.2 Commands (controller -> HBM3 device). "CL-1" = one DRAM clock (0.625 ns) before CL.
- ACT: the row address is the set index. PRE closes the row. When the next access is to the open row, ACT/PRE are skipped, as in normal DRAM.
- RD (tag check + read): carries the tag. The device compares it with every way of the set and with its victim buffer. Hit: hit response on a separate cache-response pin (CR) at CL-1, data on DQ at CL. Miss: only the miss response at CL-1; the data bus is NOT used.
- WR (write or fill): carries tag + data. While matching the tag, the device picks the target way: the matching way on a hit; on a miss, from the first non-empty class among invalid ways (V=0), clean ways (D=0), dirty ways, random inside that class. If the victim is dirty, the device first moves the old line (data + metadata) into the victim buffer of that bank group (this fits inside the existing tCCD_L_WR time, so no extra delay), then writes the new data. Write response at CL-1: hit / miss with clean eviction / miss with dirty eviction. The compare runs while the write data arrives, so it adds no delay to the write itself.
- RES (rescue): reads one victim (metadata + data) out of a victim buffer. Sent when the data bus is free; needs no ACT/PRE and does not close open rows.
- Extra delay of the in-subarray compare: 2 DRAM cycles = 1.25 ns, added to read latency and to the cache responses (SPICE gives about 1.09 ns for 16 ways; the paper rounds to 2 cycles and uses it for both NDC8 and NDC16).
- Victim buffer: one per bank group, 16 entries (the paper finds 16 entries cost almost no performance). Every RD/WR is also compared with the victim buffer, so a read of a line waiting in the victim buffer gets the up-to-date data from it.

4.3 Controller flow (NDC paper Fig. 12)
- INIT: one credit counter per victim buffer, starting at the buffer size.
- READ: send RD. Hit -> done. Miss -> read the line from main memory, reply to the requester, then FILL it.
- FILL or WRITE: wait until that bank group's credit > 0, take one credit, send WR.
  - response hit or clean -> give the credit back, done;
  - response dirty -> remember it; when the data bus is free send RES, give the credit back, rebuild the victim's full address from the set index + returned tag, and write the victim to main memory.
- A fill writes D=0. A write from the CPU side (L2 write-back) writes D=1.

4.4 Address mapping (NDC paper Sec. V-A and Fig. 11b), 1 GB, 16 ways, 64 B lines
- PA[5:0]: line offset.
- PA[6]: pseudo-channel. (The paper says "channel"; gem5's HBMCtrl splits its two pseudo-channels on one address bit, bit 6 by default. Record as an assumption.)
- PA[7]: bank group bit 0.
- PA[11:8]: part of the TAG, not the index. So the 16 lines of a 4 KB page that share PA[7:6] all go to ONE set (one row). A 4 KB page uses exactly 4 sets (2 pseudo-channels x 2 bank groups), 16 lines each, and never has a conflict miss in a 16-way set.
- The rest of the set index comes from the page frame number: 1 GB / 1 KB per set = 2^20 sets = 2 bits (PA[7:6]) + 18 bits from PA[29:12]. The paper does not say which page-frame bit goes where. Use: PA[13:12] choose one of the 4 HBM3 channels; the next bits give bank group bit 1, then the bank, then the row. Record it.
- Tag = PA[11:8] plus every address bit above the index (only PA[30] with 2 GB of main memory). Compute widths from the configured sizes; do not assume 64-bit addresses.
- NDC8 (assumption, record it): 8 ways, two half-row sets per 1 KB row, PA[11] is an extra index bit choosing the half, low tag = PA[10:8].

## 5. Target system - must match NDC paper Table III ("Simulation" column)

  8 x [O3 core, 3.2 GHz] -> [L1I 32 KB, L1D 32 KB] -> [private L2 256 KB]
      -> crossbar (point of coherence; NO SRAM L3)
      -> 4 x [NDC manager + HBM3 channel (2 pseudo-channels)]  = 1 GB DRAM cache = the L3
      -> one shared link, 60 ns round trip
      -> [DDR4-3200 controller, 1 channel, 2 GB main memory]

- Cores: 8 cores, 8 threads (no SMT), X86 O3, 3.2 GHz, 8-wide (fetch/decode/rename/dispatch/issue/writeback/commit width = 8), 192-entry ROB. O3 sizes the paper does not give (IQ, LQ, SQ, registers, branch predictor): keep gem5 defaults and list them.
- L1I and L1D: 32 KB each, private, 8-way, 64 B lines, 4-cycle hit latency.
- L2: 256 KB, private per core, 8-way, 64 B lines, 12-cycle hit latency.
- No prefetchers (none are mentioned). No SRAM cache between the L2s and the DRAM cache.
- Use classic caches: private L1s and L2 per core, the system crossbar as point of coherence (with snoop filter), then the DRAM cache managers as the memory. If the ISPASS'23 code really needs Ruby, tell me before changing course.
- DRAM cache (L3): 1 GB, shared, HBM3-6400, 4 channels = 8 pseudo-channels. One manager per HBM3 channel, chosen by PA[13:12] with gem5 address interleaving. Each manager removes its interleave bits before computing set/tag (AddrRange::removeIntlvBits) and adds them back when rebuilding a victim address.
  - Bandwidth: 25.6 GB/s per pseudo-channel (32 bits x 6.4 Gb/s), 51.2 GB/s per channel, 204.8 GB/s total. 1 KB rows. A 64 B line = two 32 B bursts on the same pseudo-channel, as in gem5's HBM2 model; apply NDC's +1.25 ns once per 64 B access.
  - Per pseudo-channel: 4 bank groups x 4 banks, 128 MB, BL8 (32 B per burst), tCK = 0.625 ns, tBURST = 1.25 ns, tCCD_S = 1.25 ns, tCCD_L = 2.5 ns.
  - tRCD = tRP = CL = 7.5 ns (the paper halves these three because it assumes the DRAM is stacked on the CPU, like AMD V-Cache).
  - All other HBM3 timings (tRAS, tWR, tRTP, tRRD_S/L, tFAW, tWTR, tRTW, write latency, tRFC, tREFI, tCCD_L_WR, ...): standard HBM3-6400 values from a source you can name (JEDEC JESD238 material, or the HBM3 configs in DRAMSys or Ramulator 2). If you find no tCCD_L_WR, use 4 x tCCD_L (the paper's DDR5 example) and flag it.
  - Page policy: open_adaptive for every DRAM cache design. Baseline and NDC use the same HBM3 settings, except the NDC-only changes in 4.2.
  - Give each HBM3 interface its own correct address range (not the full main-memory range) so gem5's geometry is right. Check the printed rows per bank.
- Main memory: DDR4-3200 (25.6 GB/s), 1 channel, 1 rank, 2 GB, tRCD = tRP = CL = 15 ns, FR-FCFS, row:bank:column decoding (RoRaBaCoCh). If gem5 v25 has no DDR4-3200 preset, make one (e.g. from DDR4_2400_8x8 with tCK = 0.625 ns, tBURST = 2.5 ns, JEDEC DDR4-3200 values for the rest) so devices x size = 2 GB exactly.
- Link between the DRAM cache managers and the main-memory controller: 60 ns round trip (30 ns each way), e.g. a small crossbar then a gem5 Bridge with delay = 30 ns, with buffers big enough not to limit 25.6 GB/s. First check what the ISPASS'23 code used for its far-memory link study.
- Not given in the NDC paper - keep ISPASS'23 values: ORB 128, CRB 32, WB buffer 64 (per manager), manager latency 20 ns round trip, 64-entry read/write queues. List every fixed latency on the DRAM-cache hit path (crossbar, manager, HBM controller frontend/backend) and the total unloaded hit latency in ASSUMPTIONS.md; I will check these with my advisor.
- The guest OS must see 2 GB of memory (the 1 GB HBM is a cache, not extra memory).

## 6. Workloads and method (NDC paper Sec. VI-B)
- SPEC CPU2017 rate (single-thread) mixes, one program per core (Table IV; (n) = n copies):
  Mix1: mcf(2), cactuBSSN, deepsjeng, imagick, perlbench, xalancbmk, xz
  Mix2: cam4, fotonik3d, gcc, imagick, lbm, mcf, namd, xz
  Mix3: cactuBSSN, gcc, imagick, lbm, mcf, xalancbmk(2), xz
  Mix4: deepsjeng, gcc, imagick(2), lbm, leela, namd, x264
  Mix5: exchange2, fotonik3d, nab, perlbench(2), xalancbmk(3)
  Mix6: deepsjeng, exchange2, lbm, mcf(2), nab, xalancbmk, xz
  Mix7: gcc(4), lbm(4)
  Use the _r versions and the first ref input of each; ask me if binaries are not built.
- NPB (OpenMP): bt, cg, ep, sp. GAP (OpenMP): bc, bfs, cc, tc. 8 threads. Input sizes are not in the NDC paper: use NPB class C and GAP -g 22 (as in ISPASS'23) and confirm with me.
- Method: fast-forward 1 billion instructions, warm up for 100 million, measure the next 100 million. Record these assumptions: counts are per core; for NPB/GAP counting starts at the region of interest (needs ROI markers, so we measure the kernel, not graph generation or setup); fast-forward with KVM if allowed (the DRAM cache then starts cold), else the atomic CPU. Report what fraction of DRAM cache misses in the measured window are cold misses (ISPASS'23 reported 3.5%).
- Metrics: IPC; DRAM cache accesses split into (cache hit + row-buffer hit), (cache hit + row-buffer miss), (cache miss) as in Fig. 13b; average hit latency as in Fig. 13c; DRAM energy only in Phase 5.

## 7. gem5 modelling rules

7.1 Real data and real tags in the HBM (NDC configs) - needed for later RowHammer/RowPress work
- The NDC HBM3 interfaces have a real backing store (null=False) on their own address range, not in the system address map.
- Data of way w of a set lives in that set's row in the HBM backing store. Metadata (tag, V, D per way) must also be real stored bytes belonging to that row, e.g. a per-row metadata area owned by the NDC HBM interface (HBM3 has extra cells for this). One documented function gives the data and metadata location of any (channel, pseudo-channel, bank group, bank, row).
- Hit/miss and victim decisions read these stored bits, so a flipped tag/V/D bit changes behaviour later. A shadow copy for assertions is fine, but it must not drive decisions.
- Later we will add a RowHammer/RowPress model to the HBM DRAM interface (like HammerSim's dram_interface.cc). Do not do it now, but keep every ACT on the normal DRAMInterface path.
- Because data really lives in the cache, implement functional access, atomic access (full cache behaviour, timing ignored), drain, and memWriteback()/memInvalidate() (gem5 calls these before checkpoints and before switching to KVM). A functional read takes the newest copy, searching in this order: requests waiting in the CRB/ORB -> NDC writes still queued in the HBM controller (match by physical line address, not device address) -> the cache -> victim buffers -> WB buffer -> main memory. A functional write updates every copy.

7.2 When the NDC device logic runs (most important rule)
- Tag compare, victim choice, metadata and data changes, moving a dirty victim into the victim buffer, and the snapshot of read-hit data all happen when the RD/WR actually issues to the DRAM: inside the NDC DRAM interface, where gem5 commits the column command (its burst-issue code, e.g. doBurstAccess), in that order. NOT when the manager sends the packet, and NOT when it enters a controller queue.
- Reason: the HBM controller (FR-FCFS) reorders commands. The cache state must change in the same order as the DRAM commands, and a bit flip caused by an ACT (later RowHammer model) must be seen by the next tag compare in the right order.
- So the NDC logic (tags, victim selection, victim buffer, write responses) lives in the NDC HBM3 interface, "inside the DRAM", as in the paper. The manager learns hit/miss only from the device response. Inside the device, a hit in the set wins over a match in the victim buffer.
- One 64 B access = one decision. gem5 splits it into two 32 B bursts, and other bursts can come between them. Decide and snapshot the whole 64 B line at the first burst; the second burst is timing only. (Alternative, record it if you choose it: model each 64 B access as one 2.5 ns burst, as TDRAM's gem5 model uses 64 B bursts.)
- Read-after-write on the same line: gem5 lets a later read issue before an earlier queued write. With decisions at issue time, a read of line X could reach the DRAM before a queued write of X and return old data. Rule: a line stays busy in the manager (ORB entry kept; later requests to that line wait in the CRB) until the device response for its last command arrives - for a write, the deferred write response that comes after the WR really issues. Do not rely on gem5's write-queue forwarding for NDC packets.
- Requests to different lines of the same set are not blocked in the manager; their order is decided by DRAM issue order inside the device model.
- On a read miss, check the WB buffer before reading main memory (a rescued dirty victim may still be waiting there).

7.3 Timing behaviour gem5 does not have by default (NDC packets only; the baseline must not change)
- The paper's "NDC controller" is split in gem5 between the manager (flow: read miss -> far read -> fill; dirty victims -> WB buffer -> main memory; line-busy tracking) and the NDC HBM controller (command scheduling, credits, RES). This is how the credit rule of Section 4.3 maps onto gem5.
- Write response (hit / clean / dirty) at CL-1 + 1.25 ns after the WR actually issues, not when it is queued (gem5's MemCtrl normally acknowledges writes on enqueue).
- RD miss: normal bank timing (ACT if the row is closed), no data-bus use, response at CL-1 + 1.25 ns. RD hit or victim-buffer hit: data at CL + 1.25 ns, normal data-bus use.
- Credits live in the NDC HBM controller: a WR can be chosen for issue only if its bank group's victim buffer has a free credit. Take the credit at issue; give it back on a hit/clean response, or when the RES for that victim issues.
- RES: issued by the NDC HBM controller when the data bus is free; no ACT/PRE; does not close open rows. It is a read-direction transfer of one victim (64 B data + metadata), so it pays the normal write-to-read / read-to-write turnaround when it falls between writes (TDRAM points out this bubble). Latency CL (assumption). If a WR is waiting for a credit, the RES for that bank group gets top priority, even if the bus must switch to read direction, so nothing deadlocks. The rescued victim (rebuilt address + data) goes to the manager, which writes it to main memory through the WB buffer.
- Turn off MemCtrl shortcuts that NDC hardware does not have, for NDC packets: write merging in the write queue and serving reads from the write queue.
- The two pseudo-channels of one HBM3 channel share the row and column command buses, and each has its own 32-bit data bus; gem5's HBMCtrl models this - keep it.
- Carry the NDC command type and result on packets cleanly (packet extensions if v25 has them, otherwise a small new field). Prefer subclasses (NDC HBM controller, NDC DRAM interface); keep any base-class hooks small and list them.
- Use gem5's seeded random generator. Credits never go negative; a victim buffer never overflows (panic if it does); count the time WRs wait for credits.
- The NDC debug trace prints every RD/WR/RES at its DRAM issue tick, in issue order.
- Keep the baseline policy in the same binary for A/B runs.

7.4 HBM3 timing values not given by the NDC paper (refines the HBM3 bullet in Section 5)
- NDC paper values always win: 6.4 Gb/s, tRCD = tRP = CL = 7.5 ns, tCCD_S = 1.25 ns, tCCD_L = 2.5 ns, +1.25 ns NDC compare, 1 KB rows, open page.
- For the rest you may use TDRAM Table III (HBM3 at 8 Gb/s, used there for every design, including NDC): tRAS = 28 ns, tRCD_WR = 6 ns, tCWL = 7 ns, tRRD = 2 ns, tXAW (four-activate window) = 16 ns. Keep them in ns. Do not take its clock, tBURST, tCL, tRCD, tRP, tCCD_L, page policy or address mapping.
- Values neither paper gives (tWR, tRTP, tWTR, tRTW, tRFC, tREFI, tCCD_L_WR): use a named HBM3 source if you find one (JEDEC JESD238 data, DRAMSys, Ramulator 2), otherwise gem5's HBM2 model values in ns. For tCCD_L_WR without a source, use 4 x tCCD_L. Record every value and its source in ASSUMPTIONS.md.

7.5 Classic-cache packets
- The managers will now see classic-cache packet types (ReadSharedReq, ReadExReq, ReadCleanReq, WritebackDirty that needs no response, WriteReq/WriteLineReq from DMA, maybe WritebackClean). Handle every type gem5's own MemCtrl handles (see MemCtrl::recvTimingReq). Say how you handle partial-line writes.

7.6 Extra Phase 3 tests (run them after T3.12)
- T3.13 Reordering: make the HBM controller issue a WR (fill of line B) before an earlier-sent RD of line A in the same set, where B's fill evicts A. A's result (hit / miss / VB hit) must follow the DRAM issue order, and the trace checker (T3.10), replaying in issue order, finds zero mismatches.
- T3.14 Read-after-write: write new data to line X and read X right away while the WR is still queued. The read must wait and return the NEW data. Check the data value, not only the timing.
- T3.15 One decision per 64 B access: every NDC RD/WR shows exactly one tag compare in the trace, and a burst of another command between its two halves does not change the returned data.
- T3.16 RES and credits: with write-heavy dirty-eviction traffic, RES turnaround delays show up in the stats, credits never go negative, and no WR waits forever.

## 8. Phases
Phase 0: read and plan (no code changes)
- Read both trees. Find the exact base gem5 version of DRAM-Cache-2023. Diff it against that upstream version (use tags in gem5-stable's git history if present, else a shallow clone) to list every file the DRAM cache work added or changed: new files / changed core files / configs and scripts.
- Read gem5-stable/RELEASE-NOTES.md for every release after that base; list the API changes that affect those files.
- Find how the old configs build the system (Ruby or classic, cache levels, run scripts, kernel, disk image).
- Check this machine: compiler, Python, SCons, /dev/kvm access, cores, RAM, free disk, existing gem5 kernels/disk images (~/.cache/gem5 and the old tree), whether the old tree has a built gem5 binary, whether the benchmarks have gem5 ROI markers (m5ops).
- Report: file list, porting plan, risks, questions. Stop.

Phase 1: port to gem5 v25 (no behaviour change)
- Re-apply the DRAM cache changes onto v25. Build build/X86/gem5.opt.
- T1.1 Build passes; list compiler warnings in ported files.
- T1.2 Reproduce ISPASS'23 Fig. 4: traffic generator into the manager, one HBM2 channel as cache + one DDR4 channel, 10 ms each; read-only, 67% read, write-only; each with 100% hit, 100% miss-clean, 100% miss-dirty. The paper reports about 29.94 GB/s for read-only 100% hit and lower values for the rest. Use the old repo's scripts if they exist.
- T1.3 If the old gem5 binary exists, or builds within about 30 minutes, run the same tests on old and new; compare bandwidth, hits, misses, local/far reads and writes side by side. Expect the same counts and bandwidth within a few percent; explain any difference.
- T1.4 Accesses per request type equal the Table II line in Section 3 exactly (use always-hit/always-dirty style knobs if the model has them, or crafted traffic).
- T1.5 gem5 MemTest (random reads/writes with data checking) through the DRAM cache: zero errors.
- Report. Stop.

Phase 2: the Table III system with the baseline policy
- Build the Section 5 system with the ported baseline policy (direct-mapped, 1 GB over 4 HBM3 channels), plus a reference system without a DRAM cache (L2s -> crossbar -> 60 ns link -> DDR4). If you use the gem5 standard library, wrap the DRAM cache system as a memory component that the board sees as 2 GB.
- Add the HBM3-6400 and DDR4-3200 interfaces.
- T2.1 From m5out/config.ini, print a checklist: every Section 5 value next to the value actually used.
- T2.2 Unloaded latency (pointer-chase microbenchmark; SE mode is fine): L1 hit about 4 cycles, L2 hit about 12 cycles, DRAM cache hit, DRAM cache miss. For each, write the expected value as a sum of the configured parts and compare.
- T2.3 Bandwidth with the traffic generator: read hits per pseudo-channel and per channel vs 25.6 / 51.2 GB/s; DDR4 vs 25.6 GB/s.
- T2.4 Full system: boot (KVM if allowed), switch to O3, run NPB class S (prints Verification = SUCCESSFUL; build class S if missing) and GAPBS with -v (prints Verification: PASS) through the DRAM cache. The guest sees 2 GB.
- Report. Stop.

Phase 3: NDC
- Add the NDC policy (ways = 8 or 16), the NDC HBM3 controller/interface, stats, and a debug flag NDC that prints one line per command: tick, request address, channel / pseudo-channel / bank group / bank / row, set, tag, command (RD / WR / RES / far RD / far WR), result (hit / miss / VB hit; clean / dirty eviction), way, victim address.
- Stats (per channel and total): read and write hits and misses, VB hits, clean and dirty evictions, RES count, credit wait time, VB occupancy, hits split by row-buffer hit/miss, average read-hit latency (arrival at the manager -> reply), average miss latency, local and far bytes and bus utilisation, ACT count.
- Every test is a script that runs gem5, reads stats.txt and/or the NDC trace, and prints PASS/FAIL.
- T3.1 Mapping: for many random addresses, build the HBM device address and decode it with gem5's own decode; channel / pseudo-channel / bank group / bank / row must match Section 4.4. For one 4 KB page, print all 64 lines: exactly 4 sets, 16 lines each, differing only in pseudo-channel and bank-group bit 0.
- T3.2 Page test: read N different pages twice. Pass 1: all misses. Pass 2: all hits. Zero evictions.
- T3.3 Set conflict: 17 lines with the same set and different tags. 16 fit; the 17th evicts exactly one line. All clean: no RES. Repeat with dirty lines: exactly one RES and one far write.
- T3.4 Replacement priority: fill a set with a known mix of invalid / clean / dirty ways; the victim always comes from the best non-empty class (invalid, then clean, then dirty), random inside the class.
- T3.5 Commands per request type must equal:
    read hit ............................. RD 1 (data returned)
    read hit in victim buffer ............ RD 1 (data from VB)
    read miss, victim invalid or clean ... RD 1 (no data), far RD 1, WR(fill) 1
    read miss, victim dirty .............. RD 1 (no data), far RD 1, WR(fill) 1, RES 1, far WR 1
    write hit ............................ WR 1
    write miss, victim invalid or clean .. WR 1
    write miss, victim dirty ............. WR 1, RES 1, far WR 1
- T3.6 Data bus: with 100% read misses, the HBM data bus carries only fill and RES data, nothing for RD misses.
- T3.7 Latency: unloaded NDC read hit = a plain read with the same HBM3 settings and row state + 1.25 ns; the miss response arrives CL-1 + 1.25 ns after the RD (check ticks in the trace).
- T3.8 Victim buffer stress: dirty-eviction-heavy traffic runs to the end with no deadlock; credits never negative; occupancy <= 16; credit waits reported; a read of a line just evicted dirty is served from the VB.
- T3.9 VB size: one memory-heavy workload with 16 and with 1024 VB entries; the IPC difference should be tiny (paper: negligible).
- T3.10 Trace checker: a small Python reference model (same mapping, same priority rules) replays the NDC trace and checks every hit/miss/victim decision (for random picks, check the chosen way is in the allowed class). Zero mismatches on traffic-generator runs and on a short full-system window.
- T3.11 Data: MemTest through NDC: zero errors. NPB class S and GAPBS -v pass with NDC. Take a checkpoint after a detailed run, restore it, finish the run: still passes.
- T3.12 Re-run all Phase 1 and Phase 2 tests: the baseline is unchanged.
- Report. Stop.

Phase 4: workloads and paper-style results
- Set up SPEC mixes, NPB and GAP for the Section 6 method. Full system for NPB and GAP (add ROI markers if missing). For SPEC mixes, SE mode with one process per core is acceptable if full system is too heavy; tell me which you pick and why. Tell me what disk-image work is needed before doing it.
- First a short run (10 M warm-up + 10 M measured instructions) of every workload x {no DRAM cache, baseline, NDC8, NDC16}. Then give me the estimated total time and wait for my OK before the full runs. Use a runner script with a job limit based on this machine's cores and RAM.
- Produce: IPC normalized to the baseline (like Fig. 13a), hit / row-hit breakdown (Fig. 13b), average hit latency (Fig. 13c), and one summary table.
- Compare trends with the NDC paper: hit ratio NDC16 >= NDC8 > direct-mapped baseline; row-buffer hit ratio much higher for NDC16; lower average hit latency for NDC; biggest IPC gains on NPB and GAP, small on SPEC. Exact numbers will differ because the paper normalizes to LH16/DEC, which we do not build.
- Report. Stop.

Phase 5: only if I ask
- BEAR baseline as in the NDC paper (ISPASS'23 BEAR write optimization + MAP-I predictor).
- DRAM energy with gem5's DRAM power model and HBM3 IDD values: BEAR IDD4R and IDD4W +9.4% (6 B metadata per 64 B); NDC IDD4R +5.6%, IDD4W +9.4% (NDC paper Sec. VI-B5).

## 9. Report at the end of every phase
- Files changed (one line each, and why).
- Test table: test, expected, actual, PASS/FAIL.
- New assumptions and open questions.
- Exact commands so I can repeat each test myself.
