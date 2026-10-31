/* rowpress.c  (Mahendra)  -- Day 2 Part 2
 *
 * Hammer ONE NDC set: read the 16 same-set offsets inside one page, many
 * times. Between reads the 16 lines must LEAVE L1/L2 so each re-read reaches
 * the NDC and hits its DRAM row. Three eviction modes:
 *
 *   filler : bank-aware eviction set (THE attack, no clflush). For each
 *            attack line, read 8 "filler" lines that share its L1/L2 set but
 *            live in a DIFFERENT DRAM bank. They evict the attack line (by
 *            set conflict) without closing the attack row -> the row stays
 *            open and collects many reads. Filler pages are 8,16,24,40,48,
 *            56,72,80 (same L2 set as page 0, different bank; verified).
 *   evict  : plain capacity eviction (walk a big region). Simple but closes
 *            the attack row -> RowHammer-like.
 *   flush  : clflush the 16 lines each pass (fallback; not used).
 *
 *   rowpress filler <passes>
 *   rowpress evict  <passes> <evict_kib>
 *   rowpress flush  <passes>
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <immintrin.h>          /* _mm_clflush */

#define LINE   64
#define PAGE   4096
#define NLINES 16
#define STRIDE 256
#define NFILL  12

/* Eviction set, ONE-FILLER-BANK version (for multi-bank parallel RowPress).
 * All 12 filler pages are 8 + 32*j (j=0..11). Each is:
 *   - a multiple of 8  -> same plain-index L2 set as page 0 (frames are
 *     contiguous, so PA bits[12:14] match) -> it evicts the aggressor line.
 *   - page%32 == 8     -> the SAME single OTHER DRAM bank (gem5 bank 12;
 *     page 0's bank is 8, pages %32==0 are bank 8, ==8 bank 12, ==16 bank 0,
 *     ==24 bank 4). The +32 steps change the ROW inside that one filler bank,
 *     not the bank, and keep the L2 set.
 * So 12 filler lines land in ONE other bank (different rows) yet still
 * overflow page 0's 8-way L2 set (13 lines). The aggressor's bank sees only
 * the aggressor row -> stays open to refresh (~3.9 us). Using one filler bank
 * frees the other banks to be aggressors in a parallel multi-bank attack. */
static const int FPAGES[NFILL] = {8, 40, 72, 104, 136, 168,
                                  200, 232, 264, 296, 328, 360};

int
main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s filler <passes> | multi <passes> [groups 1-4]"
                " [fillers 6-11] [order 0|1] | evict <passes> <evict_kib> |"
                " flush <passes>\n", argv[0]);
        return 1;
    }
    const char *mode = argv[1];
    long passes = atol(argv[2]);
    volatile uint64_t sink = 0;

    if (!strcmp(mode, "filler")) {
        /* one contiguous buffer, touched in order so SE maps pages in order.
         * 384 pages: the 1-filler-bank set reaches page 360 (= 8 + 32*11). */
        long npages = 384;
        char *buf = aligned_alloc(PAGE, (size_t)npages * PAGE);
        /* Mahendra: read through a volatile pointer so the compiler cannot
         * hoist the loop-invariant loads out of the pass loop. Without this,
         * -O2 does ONE pass of real loads and then just adds a constant, so
         * the row is never actually hammered. */
        volatile unsigned char *vbuf = (volatile unsigned char *)buf;
        /* Mahendra (obligation 7 - victim isolation): only the aggressor and
         * the 12 filler pages are ever WRITTEN (dirty). Every other page is
         * READ-faulted only, so it stays CLEAN and never writes back into the
         * aggressor's bank during the hammer. This matters for the aggressor-
         * bank pages (0, 32, 64, 96 = rows 6, 7, 8, 9): keeping 32/64/96 clean
         * leaves the +1 victim (row 7) and the rest of the bank free of dirty
         * write-backs. Touching every page in order preserves the contiguous
         * SE frame layout the filler math relies on. Residual: one cold-fill
         * ACT per clean page at SETUP (before the hammer), which is harmless;
         * the NEIGHBOR-ACT log confirms ~0 neighbor ACTs during the hammer. */
        int used[384] = {0};
        used[0] = 1;                                 /* aggressor (page 0)   */
        for (int jj = 0; jj < NFILL; jj++)
            used[FPAGES[jj]] = 1;                    /* the 12 filler pages  */
        for (long pg = 0; pg < npages; pg++) {
            if (used[pg])
                memset(&buf[(size_t)pg * PAGE], pg == 0 ? 0xAA : 0xBB, PAGE);
            else
                sink += vbuf[(size_t)pg * PAGE];     /* clean read-fault     */
        }
        /* Mahendra: print vaddrs so --debug-flags=MMU gives us paddr->bank/row */
        printf("VADDR buf=%p aggr(page0)=%p\n", (void *)buf, (void *)&buf[0]);
        for (int jj = 0; jj < NFILL; jj++)
            printf("VADDR filler[%d] page%d = %p\n", jj, FPAGES[jj],
                   (void *)&buf[(size_t)FPAGES[jj] * PAGE]);
        for (long p = 0; p < passes; p++) {
            for (int k = 0; k < NLINES; k++) {
                sink += vbuf[(size_t)0 * PAGE + k * STRIDE];    /* attack row */
                for (int j = 0; j < NFILL; j++)                 /* evict it   */
                    sink += vbuf[(size_t)FPAGES[j] * PAGE + k * STRIDE];
            }
        }
        printf("rowpress mode=filler passes=%ld sink=%llu\n",
               passes, (unsigned long long)sink);
        return 0;
    }

    if (!strcmp(mode, "multi")) {
        /* MULTI-BANK parallel RowPress: up to 12 aggressor rows in 12 DISTINCT
         * banks, 3 in each of the 4 bank-groups, with filler clusters in the 4th
         * bank of each group (banks 12-15). The bank-group = bg0 (physical addr
         * bit 7, set by the access OFFSET: 0 -> bg0=0, 128 -> bg0=1) | bg1
         * (frame bit 2) << 1. Per-group layout (verified by the address model):
         *   group 0: aggr pages {0,16,24}  off 0   | filler pages 8+32j   off 0
         *   group 1: aggr pages {4,20,28}  off 0   | filler pages 12+32j  off 0
         *   group 2: aggr pages {0,16,24}  off 128 | filler pages 8+32j   off 128
         *   group 3: aggr pages {4,20,28}  off 128 | filler pages 12+32j  off 128
         * Within each group the aggr+filler share ONE L2 set (same frame mod 8 +
         * same offset) -> the fillers evict the aggressors to the NDC; each
         * aggressor bank then holds only its own row -> it stays open to refresh
         * (~3.9 us). All pages are multiples of 4 -> all on memory controller 3. */
        long npages = 384;
        char *buf = aligned_alloc(PAGE, (size_t)npages * PAGE);
        volatile unsigned char *vbuf = (volatile unsigned char *)buf;
        static const int G_agg_page[4][3] = {{0,16,24},{4,20,28},{0,16,24},{4,20,28}};
        static const int G_agg_off[4]     = {0,0,128,128};
        static const int G_fill_base[4]   = {8,12,8,12};  /* filler j=0 page (+32 per j) */
        static const int G_fill_off[4]    = {0,0,128,128};
        /* Mahendra: arg3 = bank GROUPS to attack (1-4); arg4 = FILLERS per group
         * (default 10). Both shorten the inner loop (the "round trip" back to one
         * aggressor), which must stay < 3.9 us so each row re-opens right after
         * its refresh (strong press). Method 1 = fewer groups. Method 2 = fewer
         * fillers: a group's L2 set has 3 aggr + fpg fillers; it must exceed the
         * 8-way set to EVICT the aggressors (3 + fpg > 8 -> fpg >= 6). Below 6 the
         * aggressor stays in L2, never reaches the NDC, and activations collapse. */
        int groups = (argc > 3) ? atoi(argv[3]) : 4;
        if (groups < 1) groups = 1;
        if (groups > 4) groups = 4;
        int fpg = (argc > 4) ? atoi(argv[4]) : 10;
        if (fpg < 1) fpg = 1;
        if (fpg > 11) fpg = 11;             /* page 12+32*10=332 < 384 pages */
        /* Mahendra: arg5 = ORDER / filler mode (Method 3). The L2 set index =
         * bits 6-14, so the set REGION = (frame mod 8)*64; and the DRAM
         * bank-group also flips at frame mod 8 >= 4 (MAPB log). They are the SAME
         * address bits, so bg2/bg3 banks ("clean" groups 1,3, pages {4,20,28})
         * sit on the clean high L2 sets and evict at ~6 fillers, while bg0/bg1
         * banks ("congested" groups 0,2, pages {0,16,24}) sit on the busy low
         * sets and need ~10. Modes:
         *   order=0 : original order, uniform `fillers` per group (M1/M2).
         *   order=1 : clean groups (1,3) first, uniform `fillers`.
         *   order=2 : ASYMMETRIC - clean groups get `fillers`, congested groups
         *             get 10. Hammers all 12 banks with a shorter loop than a
         *             uniform 10, so open time rises while keeping every row. */
        int order = (argc > 5) ? atoi(argv[5]) : 0;
        static const int GPERM[2][4] = {{0,1,2,3}, {1,3,0,2}};
        const int *perm = GPERM[(order == 1) ? 1 : 0];
        int AG_page[12], AG_off[12];
        int FL_page[44], FL_off[44];        /* max 11 fillers * 4 groups */
        int NA = 0, NF = 0;
        for (int g = 0; g < groups; g++) {
            int gg = perm[g];
            int cong = (gg == 0 || gg == 2);          /* busy-set group? */
            int fc = (order == 2 && cong) ? 10 : fpg; /* asymmetric fillers */
            for (int i = 0; i < 3; i++) {
                AG_page[NA] = G_agg_page[gg][i];
                AG_off[NA]  = G_agg_off[gg];
                NA++;
            }
            for (int j = 0; j < fc; j++) {
                FL_page[NF] = G_fill_base[gg] + 32*j;
                FL_off[NF]  = G_fill_off[gg];
                NF++;
            }
        }
        int used[384] = {0};
        for (int a = 0; a < NA; a++) used[AG_page[a]] = 1;
        for (int f = 0; f < NF; f++) used[FL_page[f]] = 1;
        for (long pg = 0; pg < npages; pg++) {       /* dirty used, clean-fault rest */
            if (used[pg]) memset(&buf[(size_t)pg * PAGE], 0xAA, PAGE);
            else sink += vbuf[(size_t)pg * PAGE];
        }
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
        printf("rowpress mode=multi passes=%ld groups=%d fillers=%d order=%d "
               "aggressors=%d sink=%llu\n", passes, groups, fpg, order, NA,
               (unsigned long long)sink);
        return 0;
    }

    /* flush / evict modes */
    long evict_bytes = (argc > 3) ? atol(argv[3]) * 1024L : 0;
    char *page = aligned_alloc(PAGE, PAGE);
    memset(page, 1, PAGE);
    char *evict = NULL;
    if (evict_bytes) { evict = malloc(evict_bytes); memset(evict, 1, evict_bytes); }
    /* Mahendra: volatile reads so loads are not hoisted out of the loop */
    volatile unsigned char *vpage = (volatile unsigned char *)page;
    volatile unsigned char *vevict = (volatile unsigned char *)evict;

    for (long p = 0; p < passes; p++) {
        for (int k = 0; k < NLINES; k++)
            sink += vpage[k * STRIDE];
        if (!strcmp(mode, "flush")) {
            for (int k = 0; k < NLINES; k++)
                _mm_clflush(&page[k * STRIDE]);
        } else {
            for (long i = 0; i < evict_bytes; i += LINE)
                sink += vevict[i];
        }
    }
    printf("rowpress mode=%s passes=%ld evict_kib=%ld sink=%llu\n",
           mode, passes, evict_bytes / 1024, (unsigned long long)sink);
    return 0;
}
