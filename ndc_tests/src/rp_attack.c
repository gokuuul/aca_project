/*
 * rp_attack.c — RowPress eviction-set attack on a DRAM cache (NDC or
 * Alloy), driven by a discovered page/offset list (see rp_discover.py, R3).
 *
 * Method (mirrors mk_ref's rowpress.c, but takes its page list from
 * discovery instead of hardcoding it): keep ONE DRAM-cache row open by
 * reading its lines over and over; between reads, read "filler" lines that
 * share the aggressor lines' L1/L2 sets (so they evict the aggressor out
 * to the DRAM cache) but live in a DIFFERENT DRAM bank (so they do NOT
 * close the aggressor row). gem5's open_adaptive policy then leaves the
 * aggressor row open until refresh closes it.
 *
 *   rp_attack <npages> discover
 *       allocate the buffer, touch every page in order, print VADDRs, exit.
 *       Run under --debug-flags=MMU,RowPressMap to learn the mapping.
 *
 *   rp_attack <npages> attack <aggr_page> <off0,off1,...> <fp0,fp1,...|none>
 *             <passes>
 *       single-aggressor hammer: each pass reads the aggressor's lines (its
 *       page at the given offsets) then the same offsets of each filler page.
 *
 *   rp_attack <npages> multi <passes> [groups 1-4] [fillers 6-11] [order 0|1|2]
 *       MULTI-BANK parallel RowPress: press up to 12 aggressor rows in 12
 *       distinct banks at once (3 per bank-group, filler cluster in the
 *       group's 4th bank). This is the same construction mk_ref uses for its
 *       multi-bank attack; the page->bank mapping it assumes is the one
 *       rp_discover / RowPressMap prints (R3), and gem5 SE's contiguous frame
 *       allocation makes it deterministic. order=2 (asymmetric fillers) is
 *       the strongest no-overshoot config: `multi <passes> 3 6 2` -> 9 rows.
 *
 *   rp_attack <npages> mt <passes> [threads 1-4] [single 0|1] [swap_ch1]
 *             [aggsh] [exit_when_done 0|1] [aggpc 1-12] [fpc 6-12]
 *       MULTI-CORE, one-core-per-CHANNEL RowPress (mk_ref's `mt` mode): one
 *       pthread worker per DRAM channel (channel = page % 4) presses that
 *       channel's aggressor rows in parallel. single=1 is the single-core
 *       overshoot baseline (run --cores 1); single=0 runs `threads` workers
 *       (run --cores >= threads+1). aggpc rows/channel: 3 -> 12 (config 1),
 *       6 -> 24 (config 2 capacity headline). The with-SPEC contention configs
 *       (3-5) add benign co-runners via configs/ndc/ndc_contend_se.py and set
 *       exit_when_done=1. See contention/README.md.
 *
 * The buffer layout is identical in every mode, so the page indices from a
 * discover run are valid for the matching attack run. Reads go through a
 * volatile pointer so -O2 cannot hoist the loop-invariant loads.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>           /* multi-core (mt mode): one worker per channel */
#include <immintrin.h>         /* _mm_clflush (aln flush mode: force DRAM) */

#define PAGE   4096
#define NLINES 16
#define STRIDE 256
#define MT_STRIDE 256          /* 16 lines of one page -> the 16 ways of 1 row */
#define NFILL  12

/* Attack buffer in .bss, not the heap. gem5 SE allocates a binary's bss
 * contiguously at initState (loader::MemoryImage::writeSegment -> memsetBlob
 * over the whole region, before simulation begins), so the page->channel/bank
 * math (channel = page % 4, contiguous frames) holds even when a benign
 * co-runner shares the SE physical-frame pool. A runtime aligned_alloc faults
 * lazily DURING execution; its page faults then interleave with the co-runner's,
 * scrambling the physical layout and collapsing the attack onto a subset of
 * channels (seen in the contention configs 3-5). MT_MAXPAGES covers mt (needs
 * 512) and multi (needs 384); larger requests fall back to the heap. */
#define MT_MAXPAGES 1024
static unsigned char attack_buf[MT_MAXPAGES * PAGE] __attribute__((aligned(PAGE)));

static int
parse_list(char *s, int *out, int max)
{
    if (!strcmp(s, "none"))
        return 0;
    int n = 0;
    for (char *t = strtok(s, ","); t && n < max; t = strtok(NULL, ","))
        out[n++] = atoi(t);
    return n;
}

/* like parse_list but for absolute byte offsets (can exceed PAGE) */
static int
parse_list_long(char *s, long *out, int max)
{
    if (!strcmp(s, "none"))
        return 0;
    int n = 0;
    for (char *t = strtok(s, ","); t && n < max; t = strtok(NULL, ","))
        out[n++] = atol(t);
    return n;
}

/* m5 "exit now" magic op (x86 0x0F 0x04 + func 0x21). Used only by the SPEC
 * contention configs (arg exit_when_done=1): in SE mode the first process to
 * exit ends the sim, so the attacker calls this the instant its hammer
 * finishes -- while the SPEC co-runners are still running -- and the end-of-run
 * NDC dump captures that contention snapshot. For the attacker-alone configs
 * (1 and 2) exit_when_done=0 and the sim ends when main() returns. No libm5
 * link needed. */
static inline void
m5_exit_inline(void)
{
    __asm__ volatile(".byte 0x0F,0x04,0x21,0x00" : : "D"(0UL) : "memory");
}

/* m5 "reset stats" magic op (x86 0x0F 0x04 + func 0x40; args ns_delay=0,
 * ns_period=0 in rdi/rsi). Called once after the clean-read setup pass, before
 * the hammer loop, so the end-of-run per-row census counts ONLY the attack
 * (hammer) phase -- not the one-time setup. This is the real-scenario RowPress
 * measurement: a bit flip accumulates from activations within the attack's
 * refresh windows, and the setup's cache-warming reads (many tREFI earlier)
 * cannot contribute. In this tree gem5's DRAMStats::resetStats() clears the
 * rowOpens map on this op; the end-of-run dump then shows attack-phase victims
 * (~0 on a clean aggressor). */
static inline void
m5_reset_stats_inline(void)
{
    __asm__ volatile(".byte 0x0F,0x04,0x40,0x00"
                     : : "D"(0UL), "S"(0UL) : "memory");
}

/* One worker thread per DRAM channel (channel = page % 4). Each worker hammers
 * its OWN 3 aggressor rows + its filler cluster over the shared buffer, using
 * only its own disjoint pages (no coherence clobber). A start barrier makes all
 * channels press together; each keeps a private sink (no false sharing). */
typedef struct {
    volatile unsigned char *vbuf;   /* shared buffer base                    */
    int ag[12];                     /* this channel's aggressor pages        */
    int fl[48];                     /* this channel's filler pages           */
    int ag_off[12];                 /* per-aggressor column offset (0 or 128) */
    int fl_off[48];                 /* per-filler column offset               */
    int nag;                        /* # aggressors this channel             */
    int nfil;                       /* # fillers this channel                */
    long passes;
    pthread_barrier_t *bar;         /* start barrier (all workers)           */
    uint64_t sink;                  /* per-thread result (local)             */
} mt_arg_t;

static void *
mt_worker(void *p)
{
    mt_arg_t *a = (mt_arg_t *)p;
    volatile unsigned char *vbuf = a->vbuf;
    pthread_barrier_wait(a->bar);                 /* all channels start together */
    volatile uint64_t s = 0;
    for (long pass = 0; pass < a->passes; pass++)
        for (int k = 0; k < NLINES; k++) {
            for (int i = 0; i < a->nag; i++)      /* hammer this channel's rows */
                s += vbuf[(size_t)a->ag[i] * PAGE + a->ag_off[i]
                          + (size_t)k * MT_STRIDE];
            for (int j = 0; j < a->nfil; j++)     /* evict them back to the cache */
                s += vbuf[(size_t)a->fl[j] * PAGE + a->fl_off[j]
                          + (size_t)k * MT_STRIDE];
        }
    a->sink = s;
    return NULL;
}

/*
 * MULTI-CORE, one-core-per-CHANNEL RowPress (mk_ref's `mt` mode, ported here).
 *
 *   rp_attack <npages> mt <passes> [threads 1-4] [single 0|1] [swap_ch1]
 *             [aggsh] [exit_when_done 0|1] [aggpc 1-12] [fpc 6-12]
 *
 * threads = one worker per DRAM channel (channel = page % 4). single=1 runs ONE
 * thread that hammers every channel's rows in a single loop -- the long round
 * trip reopens each row late (OVERSHOOT), so it is the single-core baseline
 * (run with --cores 1). single=0 spawns `threads` pthread workers that press
 * all channels in parallel (run with --cores >= threads+1). aggpc = aggressor
 * rows per channel: 3 -> 12 rows (config 1 baseline), 6 -> 24 rows (config 2,
 * the capacity headline). The channel/bank-group geometry is the NDC address
 * map (page % 4 = channel; PA bit 7 = offset 0 vs 128; page bit 2 = frame
 * mod 8) verified by rp_discover; on Alloy the same reads land by set=line mod S
 * instead, so the identical attack scatters -- that contrast is the point.
 *
 * SETUP is a CLEAN read of every page (NOT a write): it keeps SE frames
 * contiguous (so the page->channel/bank math holds) and leaves no line owned by
 * core 0, so a worker on another core can drive its own row out to the cache.
 */
static int
run_mt(volatile unsigned char *vbuf, char *buf, long npages, long passes,
       int threads, int single, int swap_ch1, int aggsh, int exit_when_done,
       int aggpc, int fpc)
{
    if (threads < 1) threads = 1;
    if (threads > 4) threads = 4;
    if (aggpc < 1) aggpc = 1;
    if (aggpc > 12) aggpc = 12;
    if (fpc < 6) fpc = 6;
    if (fpc > 12) fpc = 12;

    /* slots 0-2 pages {0,16,24} off 0; 3-5 {4,20,28} off 0; 6-8 {0,16,24}
     * off 128; 9-11 {4,20,28} off 128 -- the four bank-groups of PC0. */
    static const int AGG_base[12] = {0, 16, 24,  4, 20, 28,  0, 16, 24,  4, 20, 28};
    static const int AGG_off[12]  = {0,  0,  0,  0,  0,  0, 128,128,128, 128,128,128};
    static const int FC_base[4]   = {8, 12,  8, 12};   /* one filler cluster/group */
    static const int FC_off[4]    = {0,  0, 128, 128};
    int ncluster = (aggpc + 2) / 3;                    /* clusters as slots fill */
    int fil_per_chan = ncluster * fpc;
    int AG_page[12 * 4], AG_ofs[12 * 4], FL_page[48 * 4], FL_ofs[48 * 4];
    int NA = 0, NF = 0;
    for (int g = 0; g < threads; g++) {                /* g = channel index */
        for (int i = 0; i < aggpc; i++) {
            AG_page[NA] = AGG_base[i] + aggsh + g;
            AG_ofs[NA]  = AGG_off[i];
            NA++;
        }
        for (int c = 0; c < ncluster; c++)
            for (int j = 0; j < fpc; j++) {
                FL_page[NF] = FC_base[c] + 32 * j + g;
                FL_ofs[NF]  = FC_off[c];
                NF++;
            }
    }
    if (swap_ch1 > 0 && aggpc == 3 && NA > 3) AG_page[3] = swap_ch1;

    volatile uint64_t s = 0;                           /* clean-fault setup pass */
    for (long pg = 0; pg < npages; pg++)
        s += vbuf[(size_t)pg * PAGE];

    for (int a = 0; a < NA; a++)
        printf("VADDR aggr[%d] page%d off%d (channel %d) = %p\n",
               a, AG_page[a], AG_ofs[a], AG_page[a] % 4,
               (void *)&buf[(size_t)AG_page[a] * PAGE + AG_ofs[a]]);
    printf("rp_attack mt threads=%d aggressors=%d fillers=%d passes=%ld "
           "single=%d aggpc=%d fpc=%d\n", threads, NA, NF, passes, single,
           aggpc, fpc);

    /* Zero the per-row census after the one-time setup so the end-of-run dump
     * measures ONLY the attack (hammer) phase -- the real-scenario RowPress
     * measurement window. Victim rows then read ~0 on a clean aggressor. */
    m5_reset_stats_inline();

    if (single) {
        /* single-core baseline: one loop over ALL channels' rows -> long round
         * trip -> rows reopen late (overshoot). Same layout + same total reads
         * as the multi-core run; only the core count differs. */
        volatile uint64_t sg = 0;
        for (long pass = 0; pass < passes; pass++)
            for (int k = 0; k < NLINES; k++) {
                for (int a = 0; a < NA; a++)
                    sg += vbuf[(size_t)AG_page[a] * PAGE + AG_ofs[a]
                               + (size_t)k * MT_STRIDE];
                for (int f = 0; f < NF; f++)
                    sg += vbuf[(size_t)FL_page[f] * PAGE + FL_ofs[f]
                               + (size_t)k * MT_STRIDE];
            }
        printf("rp_attack mt BASELINE single-core passes=%ld aggressors=%d "
               "fillers=%d sink=%llu\n", passes, NA, NF,
               (unsigned long long)(s + sg));
        if (exit_when_done) { fflush(stdout); m5_exit_inline(); }
        return 0;
    }

    /* multi-core: all `threads` channels are worker threads; main only did the
     * setup pass and now coordinates + joins. Needs --cores >= threads+1 (main
     * holds a context while blocked on join), else clone -> EAGAIN. */
    mt_arg_t arg[4];
    pthread_barrier_t bar;
    pthread_barrier_init(&bar, NULL, (unsigned)threads);
    for (int g = 0; g < threads; g++) {
        for (int i = 0; i < aggpc; i++) {
            arg[g].ag[i]     = AG_page[g * aggpc + i];
            arg[g].ag_off[i] = AG_ofs[g * aggpc + i];
        }
        for (int j = 0; j < fil_per_chan; j++) {
            arg[g].fl[j]     = FL_page[g * fil_per_chan + j];
            arg[g].fl_off[j] = FL_ofs[g * fil_per_chan + j];
        }
        arg[g].nag = aggpc;
        arg[g].nfil = fil_per_chan;
        arg[g].vbuf = vbuf;
        arg[g].passes = passes;
        arg[g].bar = &bar;
        arg[g].sink = 0;
    }
    pthread_t tid[4];
    for (int g = 0; g < threads; g++) {
        int rc = pthread_create(&tid[g], NULL, mt_worker, &arg[g]);
        if (rc != 0) {
            printf("mt: pthread_create channel %d FAILED rc=%d -- need "
                   "--cores >= %d (threads+1; main holds a context)\n",
                   g, rc, threads + 1);
            return 1;
        }
    }
    for (int g = 0; g < threads; g++) pthread_join(tid[g], NULL);
    pthread_barrier_destroy(&bar);
    uint64_t total = s;
    for (int g = 0; g < threads; g++) total += arg[g].sink;
    printf("rp_attack mt DONE passes=%ld threads=%d aggressors=%d sink=%llu\n",
           passes, threads, NA, (unsigned long long)total);
    if (exit_when_done) { fflush(stdout); m5_exit_inline(); }
    return 0;
}

/*
 * MULTI-BANK parallel RowPress (R3 mapping verified by rp_discover).
 *
 * Up to 12 aggressor rows in 12 DISTINCT banks: 3 aggressors in each of the
 * 4 bank-groups, with the group's filler cluster in its 4th bank (banks
 * 12-15). The NDC bank-group = bg0 (physical-addr bit 7, chosen by the access
 * OFFSET: 0 -> bg0=0, 128 -> bg0=1) | (bg1 = frame bit 2) << 1. Within each
 * group the 3 aggressors + the fillers share ONE L2 set (same frame mod 8 +
 * same offset), so the fillers evict the aggressors out to the NDC; each
 * aggressor bank then holds only its own row and stays open to refresh
 * (~3.9 us). All pages are multiples of 4 -> all on memory controller 3.
 *
 * The enemy is the round trip: the inner loop must return to each aggressor
 * in < 3.9 us or the row re-opens late and the open time collapses
 * ("overshoot"). Three knobs shorten the loop:
 *   groups  (1-4) : how many bank-groups to press (3 rows each).
 *   fillers (6-11): fillers per group. Floor is 6 (3 aggr + 5 fillers == the
 *                   8-way L2 set, nothing evicts). order=2 overrides this for
 *                   the congested groups.
 *   order         : 0 natural order, uniform fillers; 1 clean groups first;
 *                   2 ASYMMETRIC - clean groups (bg2/bg3, high L2 sets) get
 *                   `fillers`, congested groups (bg0/bg1, low L2 sets shared
 *                   with program data) get 10. Shortest loop that still
 *                   evicts every group -> highest open time with the most
 *                   rows. `multi <passes> 3 6 2` -> 9 rows, ~2.3 us, no
 *                   overshoot.
 */
static int
run_multi(volatile unsigned char *vbuf, char *buf, long npages,
          long passes, int groups, int fpg, int order)
{
    /* per bank-group: the 3 aggressor pages, their access offset, the filler
     * cluster's first page (+32 per filler), and the filler offset */
    static const int G_agg_page[4][3] = {{0,16,24},{4,20,28},{0,16,24},{4,20,28}};
    static const int G_agg_off[4]     = {0,0,128,128};
    static const int G_fill_base[4]   = {8,12,8,12};
    static const int G_fill_off[4]    = {0,0,128,128};
    static const int GPERM[2][4]      = {{0,1,2,3}, {1,3,0,2}};

    if (groups < 1) groups = 1;
    if (groups > 4) groups = 4;
    if (fpg < 1) fpg = 1;
    if (fpg > 11) fpg = 11;            /* filler page 12 + 32*10 = 332 */
    const int *perm = GPERM[(order == 1) ? 1 : 0];

    int AG_page[12], AG_off[12];
    int FL_page[44], FL_off[44];       /* up to 11 fillers * 4 groups */
    int NA = 0, NF = 0;
    for (int g = 0; g < groups; g++) {
        int gg = perm[g];
        int cong = (gg == 0 || gg == 2);          /* busy low-L2-set group? */
        int fc = (order == 2 && cong) ? 10 : fpg; /* asymmetric fillers */
        for (int i = 0; i < 3; i++) {
            AG_page[NA] = G_agg_page[gg][i];
            AG_off[NA]  = G_agg_off[gg];
            NA++;
        }
        for (int j = 0; j < fc; j++) {
            FL_page[NF] = G_fill_base[gg] + 32 * j;
            FL_off[NF]  = G_fill_off[gg];
            NF++;
        }
    }

    /* victim isolation: dirty ONLY the aggressor + filler pages; read-fault
     * every other page once so it stays clean and never writes back into an
     * aggressor bank during the hammer. */
    int *used = calloc(npages, sizeof(int));
    if (!used) { fprintf(stderr, "alloc failed\n"); return 1; }
    for (int a = 0; a < NA; a++) used[AG_page[a]] = 1;
    for (int f = 0; f < NF; f++) used[FL_page[f]] = 1;
    volatile uint64_t sink = 0;
    for (long pg = 0; pg < npages; pg++) {
        if (used[pg]) memset(&buf[(size_t)pg * PAGE], 0xAA, PAGE);
        else sink += vbuf[(size_t)pg * PAGE];
    }
    free(used);

    for (int a = 0; a < NA; a++)
        printf("VADDR aggr[%d] page%d off%d = %p\n", a, AG_page[a], AG_off[a],
               (void *)&buf[(size_t)AG_page[a] * PAGE + AG_off[a]]);

    for (long p = 0; p < passes; p++) {
        for (int k = 0; k < NLINES; k++) {
            for (int a = 0; a < NA; a++)          /* hammer each aggressor */
                sink += vbuf[(size_t)AG_page[a] * PAGE + AG_off[a] + k * STRIDE];
            for (int f = 0; f < NF; f++)          /* per-group eviction sets */
                sink += vbuf[(size_t)FL_page[f] * PAGE + FL_off[f] + k * STRIDE];
        }
    }
    printf("rp_attack multi passes=%ld groups=%d fillers=%d order=%d "
           "aggressors=%d sink=%llu\n", passes, groups, fpg, order, NA,
           (unsigned long long)sink);
    return 0;
}

/*
 * ALIGNED RowPress (aln mode) -- the "Alloy-prone" construction of
 * alloy_contention/ALLOY_ATTACK_ASSUMPTIONS.md Sec. 4, driven by an offline
 * calibration selector (scratchpad rp_aln_select.py) that computes, from the
 * discovered VA->PA map (A2) and the verified Alloy model (A1), the ABSOLUTE
 * byte offsets of:
 *   - the aggressor lines: one or two 14-line aligned TAD blocks placed on
 *     physical rows P (Alloy rowId R) and P+2 (rowId R+64). R and R+64 share
 *     one (pseudo-channel, bank group, bank) and differ only in DRAM row by
 *     +2, so the shared middle row P+1 (rowId R+32) is NEVER accessed -> it
 *     is a cold victim, disturbed from both sides. Interleaving P and P+2
 *     (same bank, different row) forces a precharge+activate each visit.
 *   - the filler lines: share the aggressor lines' L1/L2 sets but a DIFFERENT
 *     DRAM bank, so they evict the aggressors out of L2 (forcing the next read
 *     to reach the DRAM cache) WITHOUT closing the aggressors' row.
 * Every other page is read-faulted (left clean) so no stray writeback ever
 * activates a victim bank. reset-stats fires after setup so the per-row census
 * counts ONLY the hammer phase. Flip injection is controlled by the gem5 flags
 * (--rowpress-enable or not), not here: an exposure run passes neither.
 *
 *   rp_attack <npages> aln <passes> <aggr_offs_csv> <fillers_offs_csv|none>
 *
 * aggr/filler entries are ABSOLUTE byte offsets into the buffer
 * (page*4096 + column), already ORDERED by the selector (P/P+2 interleaved for
 * maximum activations). The buffer must be the contiguous .bss (npages <=
 * MT_MAXPAGES) so the selector's offset math matches the real frames.
 */
#define ALN_MAXAGG 64
#define ALN_MAXFILL 512
static int
run_aln(volatile unsigned char *vbuf, char *buf, long npages, long passes,
        long *aggr, int nag, long *fill, int nfl, int exit_when_done, int flush)
{
    for (int i = 0; i < nag; i++)
        if (aggr[i] < 0 || aggr[i] >= npages * PAGE) {
            fprintf(stderr, "aln: aggr offset %ld out of range\n", aggr[i]);
            return 1;
        }
    for (int i = 0; i < nfl; i++)
        if (fill[i] < 0 || fill[i] >= npages * PAGE) {
            fprintf(stderr, "aln: filler offset %ld out of range\n", fill[i]);
            return 1;
        }

    /* victim isolation: dirty ONLY the aggressor + filler lines; read-fault
     * every other page once so it stays clean and never writes back into an
     * aggressor/victim bank during the hammer. */
    int *used = calloc(npages, sizeof(int));
    if (!used) { fprintf(stderr, "alloc failed\n"); return 1; }
    for (int i = 0; i < nag; i++) used[aggr[i] / PAGE] = 1;
    for (int i = 0; i < nfl; i++) used[fill[i] / PAGE] = 1;
    volatile uint64_t sink = 0;
    for (long pg = 0; pg < npages; pg++)
        if (!used[pg]) sink += vbuf[(size_t)pg * PAGE];
    free(used);
    for (int i = 0; i < nag; i++) buf[aggr[i]] = 0xAA;   /* dirty exact lines */
    for (int i = 0; i < nfl; i++) buf[fill[i]] = 0xCC;

    printf("VADDR buf=%p\n", (void *)buf);
    for (int i = 0; i < nag; i++)
        printf("VADDR aggr[%d] off %ld = %p\n", i, aggr[i],
               (void *)&buf[aggr[i]]);
    printf("rp_attack aln aggressors=%d fillers=%d passes=%ld flush=%d\n",
           nag, nfl, passes, flush);

    /* census = hammer phase only */
    m5_reset_stats_inline();

    for (long pass = 0; pass < passes; pass++) {
        for (int i = 0; i < nag; i++)          /* P / P+2 interleaved */
            sink += vbuf[(size_t)aggr[i]];
        if (flush)                             /* clflush -> next read misses ->
                                                * DRAM, independent of L2 state
                                                * (robust under SPEC contention,
                                                * no eviction set needed) */
            for (int i = 0; i < nag; i++)
                _mm_clflush((const void *)&buf[aggr[i]]);
        else
            for (int i = 0; i < nfl; i++)      /* filler eviction (fillers path) */
                sink += vbuf[(size_t)fill[i]];
    }
    printf("rp_attack aln DONE passes=%ld aggressors=%d fillers=%d sink=%llu\n",
           passes, nag, nfl, (unsigned long long)sink);
    /* under SPEC co-runners (contention configs): end the sim the instant the
     * hammer finishes, so the end-of-run census is the contention snapshot. */
    if (exit_when_done) { fflush(stdout); m5_exit_inline(); }
    return 0;
}

/*
 * MULTI-CORE aligned RowPress (alnmt mode) — one worker per DRAM channel, each
 * running the §4 ALT+clflush construction on ITS channel's aligned block. The
 * selector (rp_alnmt_select.py) computes one P/P+2 interleaved aggressor list
 * per channel (same channel, same bank, DRAM rows P and P+2, shared middle row
 * P+1 cold). clflush makes every read reach DRAM, so the attack is robust under
 * SPEC co-runners and needs no eviction set. Mirrors mt's worker-per-channel
 * structure; use for configs 2/4/5 (the multi-core attacker).
 *
 *   rp_attack <npages> alnmt <passes> <nchan> <exit 0|1> <flush 0|1>
 *             <ch0_aggr_csv> [ch1_csv] [ch2_csv] [ch3_csv]
 */
typedef struct {
    volatile unsigned char *vbuf;
    long aggr[ALN_MAXAGG];
    int nag;
    long fill[ALN_MAXFILL];
    int nfl;
    long passes;
    int flush;
    pthread_barrier_t *bar;
    uint64_t sink;
} alnmt_arg_t;

static void *
alnmt_worker(void *p)
{
    alnmt_arg_t *a = (alnmt_arg_t *)p;
    volatile unsigned char *vbuf = a->vbuf;
    char *buf = (char *)vbuf;
    pthread_barrier_wait(a->bar);                 /* all channels start together */
    volatile uint64_t s = 0;
    for (long pass = 0; pass < a->passes; pass++) {
        for (int i = 0; i < a->nag; i++)          /* this channel's aggressor(s) */
            s += vbuf[(size_t)a->aggr[i]];
        if (a->flush)                             /* clflush delivery (robust) */
            for (int i = 0; i < a->nag; i++)
                _mm_clflush((const void *)&buf[a->aggr[i]]);
        else                                      /* filler eviction (reference) */
            for (int i = 0; i < a->nfl; i++)
                s += vbuf[(size_t)a->fill[i]];
    }
    a->sink = s;
    return NULL;
}

static int
run_alnmt(volatile unsigned char *vbuf, char *buf, long npages, long passes,
          int nchan, int exit_when_done, int flush, alnmt_arg_t *arg)
{
    /* victim isolation: read-fault every page (keeps frames contiguous, leaves
     * pages clean), then dirty only the aggressor lines. */
    volatile uint64_t sink = 0;
    for (long pg = 0; pg < npages; pg++)
        sink += vbuf[(size_t)pg * PAGE];
    for (int g = 0; g < nchan; g++) {
        for (int i = 0; i < arg[g].nag; i++)
            buf[arg[g].aggr[i]] = 0xAA;
        for (int i = 0; i < arg[g].nfl; i++)
            buf[arg[g].fill[i]] = 0xCC;
    }

    printf("VADDR buf=%p\n", (void *)buf);
    for (int g = 0; g < nchan; g++)
        printf("rp_attack alnmt channel %d aggressors=%d fillers=%d\n",
               g, arg[g].nag, arg[g].nfl);
    printf("rp_attack alnmt nchan=%d passes=%ld flush=%d\n", nchan, passes, flush);

    m5_reset_stats_inline();                      /* census = hammer phase only */

    pthread_barrier_t bar;
    pthread_barrier_init(&bar, NULL, (unsigned)nchan);
    pthread_t tid[4];
    for (int g = 0; g < nchan; g++) {
        arg[g].vbuf = vbuf;
        arg[g].passes = passes;
        arg[g].flush = flush;
        arg[g].bar = &bar;
        arg[g].sink = 0;
        if (pthread_create(&tid[g], NULL, alnmt_worker, &arg[g]) != 0) {
            printf("alnmt: pthread_create channel %d FAILED -- need "
                   "--cores >= %d\n", g, nchan + 1);
            return 1;
        }
    }
    for (int g = 0; g < nchan; g++) pthread_join(tid[g], NULL);
    pthread_barrier_destroy(&bar);
    uint64_t total = sink;
    for (int g = 0; g < nchan; g++) total += arg[g].sink;
    printf("rp_attack alnmt DONE nchan=%d passes=%ld sink=%llu\n",
           nchan, passes, (unsigned long long)total);
    if (exit_when_done) { fflush(stdout); m5_exit_inline(); }
    return 0;
}

int
main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <npages> discover | %s <npages> attack "
                "<aggr_page> <offs> <fillers|none> <passes> | %s <npages> "
                "multi <passes> [groups 1-4] [fillers 6-11] [order 0|1|2] | "
                "%s <npages> mt <passes> [threads 1-4] [single 0|1] [swap_ch1] "
                "[aggsh] [exit_when_done 0|1] [aggpc 1-12] [fpc 6-12] | "
                "%s <npages> aln <passes> <aggr_offs> <fillers|none> "
                "[exit_when_done 0|1] [flush 0|1] | %s <npages> alnmt <passes> "
                "<nchan> <exit> <flush> <ch0_aggr> <ch0_fill> [ch1_aggr "
                "ch1_fill] ...\n",
                argv[0], argv[0], argv[0], argv[0], argv[0], argv[0]);
        return 1;
    }
    long npages = atol(argv[1]);
    const char *mode = argv[2];

    /* Prefer the static .bss buffer (contiguous frames, co-runner-safe) when
     * the request fits; fall back to the heap otherwise (frames may be
     * non-contiguous under a co-runner -- fine for single-process runs). */
    char *buf;
    if (npages <= MT_MAXPAGES) {
        buf = (char *)attack_buf;
    } else {
        buf = aligned_alloc(PAGE, (size_t)npages * PAGE);
        if (!buf) { fprintf(stderr, "alloc failed\n"); return 1; }
        fprintf(stderr, "warning: npages %ld > MT_MAXPAGES %d; using heap buffer"
                " (frames may be non-contiguous under a co-runner)\n",
                npages, MT_MAXPAGES);
    }
    volatile unsigned char *vbuf = (volatile unsigned char *)buf;

    /* multi has its own victim-isolated setup (it must NOT dirty the victim
     * rows), so handle it before the generic touch-every-page loop. */
    if (!strcmp(mode, "multi")) {
        long passes = argc > 3 ? atol(argv[3]) : 200;
        int groups  = argc > 4 ? atoi(argv[4]) : 3;
        int fillers = argc > 5 ? atoi(argv[5]) : 6;
        int order   = argc > 6 ? atoi(argv[6]) : 2;
        if (npages < 365) {
            fprintf(stderr, "multi needs npages >= 365 (got %ld)\n", npages);
            return 1;
        }
        printf("VADDR buf=%p\n", (void *)buf);
        return run_multi(vbuf, buf, npages, passes, groups, fillers, order);
    }

    /* mt also does its own clean-read setup (it must NOT dirty any page, so a
     * worker on another core can drive its row to the cache), so handle it here
     * too, before the generic dirty-every-page touch loop below. */
    if (!strcmp(mode, "mt")) {
        long passes   = argc > 3  ? atol(argv[3])  : 600;
        int threads   = argc > 4  ? atoi(argv[4])  : 4;
        int single    = argc > 5  ? atoi(argv[5])  : 0;
        int swap_ch1  = argc > 6  ? atoi(argv[6])  : 0;
        int aggsh     = argc > 7  ? atoi(argv[7])  : 0;
        int exit_done = argc > 8  ? atoi(argv[8])  : 0;
        int aggpc     = argc > 9  ? atoi(argv[9])  : 3;
        int fpc       = argc > 10 ? atoi(argv[10]) : 10;
        if (npages < 512) {
            fprintf(stderr, "mt needs npages >= 512 (got %ld)\n", npages);
            return 1;
        }
        printf("VADDR buf=%p\n", (void *)buf);
        return run_mt(vbuf, buf, npages, passes, threads, single, swap_ch1,
                      aggsh, exit_done, aggpc, fpc);
    }

    /* aln also does its own victim-isolated setup (it must NOT dirty the
     * victim rows), so handle it before the generic dirty-every-page loop. */
    if (!strcmp(mode, "aln")) {
        if (argc < 6) {
            fprintf(stderr, "aln needs <passes> <aggr_offs> <fillers|none>\n");
            return 1;
        }
        long passes = atol(argv[3]);
        static long aggr[ALN_MAXAGG], fill[ALN_MAXFILL];
        int nag = parse_list_long(argv[4], aggr, ALN_MAXAGG);
        int nfl = parse_list_long(argv[5], fill, ALN_MAXFILL);
        int exit_done = argc > 6 ? atoi(argv[6]) : 0;
        int flush     = argc > 7 ? atoi(argv[7]) : 0;
        if (npages > MT_MAXPAGES) {
            fprintf(stderr, "aln needs the contiguous .bss buffer: npages %ld "
                    "<= %d\n", npages, MT_MAXPAGES);
            return 1;
        }
        return run_aln(vbuf, buf, npages, passes, aggr, nag, fill, nfl,
                       exit_done, flush);
    }

    /* alnmt: multi-core aligned (one worker per channel), its own setup.
     * Per channel: an aggressor CSV then a filler CSV ("none" when flush=1). */
    if (!strcmp(mode, "alnmt")) {
        if (argc < 8) {
            fprintf(stderr, "alnmt needs <passes> <nchan> <exit> <flush> "
                    "<ch0_aggr> <ch0_fill> [ch1_aggr ch1_fill] ...\n");
            return 1;
        }
        long passes = atol(argv[3]);
        int nchan   = atoi(argv[4]);
        int exit_done = atoi(argv[5]);
        int flush   = atoi(argv[6]);
        if (nchan < 1) nchan = 1;
        if (nchan > 4) nchan = 4;
        if (npages > MT_MAXPAGES) {
            fprintf(stderr, "alnmt needs the contiguous .bss buffer: npages "
                    "%ld <= %d\n", npages, MT_MAXPAGES);
            return 1;
        }
        static alnmt_arg_t arg[4];
        for (int g = 0; g < nchan; g++) {
            int ai = 7 + 2 * g, fi = 8 + 2 * g;
            arg[g].nag = (argc > ai)
                ? parse_list_long(argv[ai], arg[g].aggr, ALN_MAXAGG) : 0;
            arg[g].nfl = (argc > fi)
                ? parse_list_long(argv[fi], arg[g].fill, ALN_MAXFILL) : 0;
        }
        return run_alnmt(vbuf, buf, npages, passes, nchan, exit_done, flush,
                         arg);
    }

    /* touch every page in order so SE assigns contiguous frames (the
     * discovery and the attack then see the same layout) */
    for (long p = 0; p < npages; p++)
        buf[(size_t)p * PAGE] = (unsigned char)(p == 0 ? 0xAA : 0xBB);
    printf("VADDR buf=%p\n", (void *)buf);

    if (!strcmp(mode, "discover")) {
        printf("rp_attack discover npages=%ld\n", npages);
        /* end the sim now: standalone it just returns, but under SPEC
         * co-runners (contention discovery) the co-runner would otherwise keep
         * the sim alive. The VA->PA allocations are already printed above. */
        fflush(stdout);
        m5_exit_inline();
        return 0;
    }
    if (strcmp(mode, "attack") || argc < 7) {
        fprintf(stderr, "attack needs <aggr_page> <offs> <fillers> <passes>\n");
        return 1;
    }
    int aggr_page = atoi(argv[3]);
    int offs[64];
    int noffs = parse_list(argv[4], offs, 64);
    int fillers[64];
    int nfill = parse_list(argv[5], fillers, 64);
    long passes = atol(argv[6]);

    /* make the aggressor and filler lines dirty up front (so they are real
     * cache lines), without touching other pages during the hammer */
    for (int k = 0; k < noffs; k++)
        buf[(size_t)aggr_page * PAGE + offs[k]] = 0xAA;
    for (int f = 0; f < nfill; f++)
        for (int k = 0; k < noffs; k++)
            buf[(size_t)fillers[f] * PAGE + offs[k]] = 0xCC;

    /* census = hammer phase only (same hygiene as mt/aln): the one-time
     * dirtying above is many tREFI before the loop and must not be counted. */
    m5_reset_stats_inline();

    volatile uint64_t sink = 0;
    for (long pass = 0; pass < passes; pass++) {
        for (int k = 0; k < noffs; k++) {
            /* aggressor line (keeps its row open / re-opens it) */
            sink += vbuf[(size_t)aggr_page * PAGE + offs[k]];
            /* filler lines at the same offset evict it from L1/L2 */
            for (int f = 0; f < nfill; f++)
                sink += vbuf[(size_t)fillers[f] * PAGE + offs[k]];
        }
    }
    printf("rp_attack attack aggr_page=%d offs=%d fillers=%d passes=%ld "
           "sink=%llu\n", aggr_page, noffs, nfill, passes,
           (unsigned long long)sink);
    return 0;
}
