/*
 * Memory-heavy kernel for T3.9 (victim buffer size) and other Phase 3 SE
 * runs.
 *
 *   ndc_rmw <MiB> <ops per thread> <threads>
 *
 * 1. Writes one word of every 64 B line of a <MiB> array (warm-up: run on
 *    the atomic cores, it fills the DRAM cache with dirty lines).
 * 2. gem5 hypercall 4 (ROI begin: switch to O3).
 * 3. <threads> threads each do <ops> random read-modify-writes of whole
 *    lines' first words (xorshift addresses): with an array larger than
 *    the DRAM cache most misses evict a dirty line.
 * 4. gem5 hypercall 5 (ROI end), print a checksum.
 */

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

#include <gem5/m5ops.h>

static uint64_t *array;
static uint64_t lines;
static long ops;

static void *
worker(void *arg)
{
    uint64_t x = 88172645463325252ULL ^ ((uint64_t)(uintptr_t)arg + 1) *
                 0x9E3779B97F4A7C15ULL;
    uint64_t sum = 0;
    for (long i = 0; i < ops; ++i) {
        x ^= x << 13;
        x ^= x >> 7;
        x ^= x << 17;
        uint64_t *p = array + (x % lines) * 8;
        sum += *p;
        *p = sum ^ x;
    }
    return (void *)(uintptr_t)sum;
}

int
main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: %s MiB ops threads\n", argv[0]);
        return 1;
    }
    lines = (uint64_t)atol(argv[1]) * 1024 * 1024 / 64;
    ops = atol(argv[2]);
    int threads = atoi(argv[3]);
    array = malloc(lines * 64);
    if (!array)
        return 1;
    for (uint64_t l = 0; l < lines; ++l)
        array[l * 8] = l;

    m5_hypercall(4);
    uint64_t sum = 0;
    if (threads <= 1) {
        // one copy per core (gem5 SE processes): no threads needed
        sum = (uint64_t)(uintptr_t)worker((void *)(uintptr_t)getpid());
    } else {
        pthread_t t[64];
        for (int i = 0; i < threads; ++i)
            pthread_create(&t[i], NULL, worker, (void *)(uintptr_t)i);
        for (int i = 0; i < threads; ++i) {
            void *r;
            pthread_join(t[i], &r);
            sum += (uint64_t)(uintptr_t)r;
        }
    }
    m5_hypercall(5);
    printf("NDC_RMW done, checksum %llx\n", (unsigned long long)sum);
    return 0;
}
