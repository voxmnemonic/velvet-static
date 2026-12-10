/* Host benchmark: bench <scenario 0..3> [scale]
 * Prints the output checksum and host time per 128-frame block. */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "bench_core.h"

int main(int argc, char **argv)
{
    static const char *const names[VS_BENCH_N] = { "demo", "dense", "idle", "sweep" };
    unsigned sc = argc > 1 ? (unsigned)atoi(argv[1]) : 0, scale = argc > 2 ? (unsigned)atoi(argv[2]) : 1;
    if (sc >= VS_BENCH_N) return 1;
    struct timespec a, b;
    clock_gettime(CLOCK_MONOTONIC, &a);
    uint32_t sum = vs_bench(sc, scale);
    clock_gettime(CLOCK_MONOTONIC, &b);
    double us = ((b.tv_sec - a.tv_sec) * 1e9 + (b.tv_nsec - a.tv_nsec)) / 1e3;
    printf("%-5s checksum %08x  %u blocks  %.2f us/block\n", names[sc], sum, vs_bench_blocks(),
           us / vs_bench_blocks());
    return 0;
}
