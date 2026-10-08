/*
 * Pointer chase for T2.2 (unloaded latency). Every load depends on the
 * previous one, so the time per step is the load-to-use latency of the
 * level that serves it.
 *
 *   pchase <mode> <footprint_bytes> <steps>
 *
 * mode "cycle":    one 64 B line after the other through <footprint>
 *                  bytes, then wrap. With LRU caches this hits a level
 *                  whose capacity is larger than <footprint> and misses
 *                  every level smaller than it.
 * mode "conflict": pairs of lines exactly 1 GiB apart (same set of the
 *                  1 GiB direct-mapped DRAM cache, different tag):
 *                  A0 B0 A1 B1 ... over <footprint> bytes on each side, so
 *                  every access evicts the other line of its pair: a DRAM
 *                  cache miss every time. Needs physical addresses that
 *                  follow virtual addresses; gem5 SE mode gives physical
 *                  pages in first-touch order, and the array is touched
 *                  in order right after allocation.
 *
 * The chase runs <steps> steps after one warm-up pass over the whole
 * pattern. T2.2 runs it with K and 2K steps; the difference cancels the
 * start-up cost: latency = (time(2K) - time(K)) / K.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LINE 64
#define GIB (1024UL * 1024 * 1024)

int
main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: %s cycle|conflict footprint steps\n",
                argv[0]);
        return 1;
    }
    const char *mode = argv[1];
    size_t footprint = strtoull(argv[2], NULL, 0);
    unsigned long steps = strtoul(argv[3], NULL, 0);
    int conflict = strcmp(mode, "conflict") == 0;

    size_t span = conflict ? GIB + footprint : footprint;
    char *buf = aligned_alloc(4096, span);
    if (!buf) {
        perror("alloc");
        return 1;
    }
    /* touch every page in order so physical pages follow virtual order */
    for (size_t off = 0; off < span; off += 4096)
        buf[off] = 0;

    size_t lines = footprint / LINE;
    void **first;
    if (!conflict) {
        for (size_t i = 0; i < lines; i++) {
            void **p = (void **)(buf + i * LINE);
            *p = buf + ((i + 1) % lines) * LINE;
        }
        first = (void **)buf;
    } else {
        /* A_i at i*64, B_i at 1 GiB + i*64; A_i -> B_i -> A_{i+1} */
        for (size_t i = 0; i < lines; i++) {
            void **a = (void **)(buf + i * LINE);
            void **b = (void **)(buf + GIB + i * LINE);
            *a = b;
            *b = buf + ((i + 1) % lines) * LINE;
        }
        first = (void **)buf;
    }

    /* warm-up: one pass over the whole pattern */
    void **p = first;
    unsigned long pass = conflict ? 2 * lines : lines;
    for (unsigned long i = 0; i < pass; i++)
        p = (void **)*p;

    /* measured chase */
    for (unsigned long i = 0; i < steps; i++)
        p = (void **)*p;

    printf("pchase %s footprint=%zu steps=%lu end=%p\n", mode, footprint,
           steps, (void *)p);
    return 0;
}
