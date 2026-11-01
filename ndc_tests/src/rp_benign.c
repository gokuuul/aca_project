/*
 * rp_benign.c — a BENIGN workload (no attack, no eviction set, no clflush)
 * to measure how each DRAM cache concentrates row activations under
 * ordinary access with locality. Read a hot region (larger than L2, so it
 * keeps reaching the DRAM cache) sequentially, many times.
 *
 *   rp_benign <KiB> <loops>
 *
 * No RowPress machinery -- this is the "natural exposure" baseline: run it
 * with --track-row-opens and compare the per-row activation concentration
 * of ndc16 vs alloy.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

int
main(int argc, char **argv)
{
    long kib = argc > 1 ? atol(argv[1]) : 2048;
    long loops = argc > 2 ? atol(argv[2]) : 200;
    size_t n = (size_t)kib * 1024;
    volatile unsigned char *buf = aligned_alloc(4096, n);
    if (!buf) { fprintf(stderr, "alloc failed\n"); return 1; }
    for (size_t i = 0; i < n; i++)
        buf[i] = (unsigned char)i;

    uint64_t sink = 0;
    for (long l = 0; l < loops; l++)
        for (size_t i = 0; i < n; i += 64)      /* one read per cache line */
            sink += buf[i];
    printf("rp_benign kib=%ld loops=%ld sink=%llu\n", kib, loops,
           (unsigned long long)sink);
    return 0;
}
