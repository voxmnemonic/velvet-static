/* Bare-metal benchmark entry (RV32 and Thumb-2): tools/bench_rv32.py writes the scenario and reads
 * the result through these globals. */
#include <stddef.h>
#include <stdint.h>
#include "../bench_core.h"

volatile uint32_t bench_scenario, bench_scale = 1, bench_sum, bench_blocks;

void bench_main(void)
{
    bench_sum = vs_bench(bench_scenario, bench_scale);
    bench_blocks = vs_bench_blocks();
}

/* What the compiler may call (no libc here). Control code only, in practice;
 * the profile shows it if the audio path ever does. */
void *memset(void *d, int c, size_t n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d; }
uint64_t __udivmoddi4(uint64_t n, uint64_t d, uint64_t *rem)
{
    uint64_t q = 0, r = 0;
    for (int i = 63; i >= 0; --i) {
        r = (r << 1) | ((n >> i) & 1u);
        if (r >= d) { r -= d; q |= (uint64_t)1 << i; }
    }
    if (rem) *rem = r;
    return q;
}
uint64_t __udivdi3(uint64_t n, uint64_t d) { return __udivmoddi4(n, d, 0); }
uint64_t __umoddi3(uint64_t n, uint64_t d) { uint64_t r; __udivmoddi4(n, d, &r); return r; }
int64_t __divdi3(int64_t n, int64_t d)
{
    int neg = (n < 0) != (d < 0);
    uint64_t q = __udivdi3(n < 0 ? -(uint64_t)n : (uint64_t)n, d < 0 ? -(uint64_t)d : (uint64_t)d);
    return neg ? -(int64_t)q : (int64_t)q;
}
int64_t __divmoddi4(int64_t n, int64_t d, int64_t *rem)
{
    uint64_t r;
    uint64_t q = __udivmoddi4(n < 0 ? -(uint64_t)n : (uint64_t)n, d < 0 ? -(uint64_t)d : (uint64_t)d, &r);
    if (rem) *rem = n < 0 ? -(int64_t)r : (int64_t)r;
    return ((n < 0) != (d < 0)) ? -(int64_t)q : (int64_t)q;
}
void *__aeabi_memset(void *d, size_t n, int c) { return memset(d, c, n); }
void *__aeabi_memcpy(void *d, const void *s, size_t n) { return memcpy(d, s, n); }
void __aeabi_memclr(void *d, size_t n) { memset(d, 0, n); }
void __aeabi_memclr4(void *d, size_t n) { memset(d, 0, n); }
void __aeabi_memclr8(void *d, size_t n) { memset(d, 0, n); }
void *__aeabi_memcpy4(void *d, const void *s, size_t n) { return memcpy(d, s, n); }
int64_t __moddi3(int64_t n, int64_t d)
{
    uint64_t r = __umoddi3(n < 0 ? -(uint64_t)n : (uint64_t)n, d < 0 ? -(uint64_t)d : (uint64_t)d);
    return n < 0 ? -(int64_t)r : (int64_t)r;
}
