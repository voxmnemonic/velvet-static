#ifndef VS_BENCH_CORE_H
#define VS_BENCH_CORE_H
#include <stdint.h>
enum { VS_BENCH_DEMO, VS_BENCH_DENSE, VS_BENCH_IDLE, VS_BENCH_SWEEP, VS_BENCH_N };
uint32_t vs_bench(unsigned scenario, unsigned scale);   /* checksum of the output */
unsigned vs_bench_blocks(void);                          /* 128-frame blocks rendered */
#endif
