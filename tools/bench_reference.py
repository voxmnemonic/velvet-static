#!/usr/bin/env python3
"""Write the reference engine the optimized one is checked against.

The reference is the engine as of commit ed7de82 (before the optimization)
with one change: every voice draws its white noise from its own generator
instead of all voices taking turns on one. The optimized engine renders each
voice over a run of samples at a time, so a shared generator would hand out
the same numbers in a different order. Same generator, same statistics, so the
change is inaudible; everything else must match it bit for bit.

    python3 tools/bench_reference.py build/ref_engine.c
"""
import subprocess, sys

BASE = "ed7de82"
src = subprocess.run(["git", "show", f"{BASE}:engine/vs_engine.c"], capture_output=True,
                     text=True, check=True).stdout

def sub(old, new, count=1):
    global src
    assert src.count(old) == count, (old, src.count(old))
    src = src.replace(old, new)

sub('#include "vs_tables.h"', '#include "../engine/vs_tables.h"')
sub("    const struct vs_coef *vc;                                      /* the sound this hit plays with */\n};",
    "    const struct vs_coef *vc;                                      /* the sound this hit plays with */\n"
    "    uint32_t rng;\n};")
sub("VS_INLINE int32_t white(void)                       /* Q24, -1..1 */\n{\n    uint32_t x = noise_state;\n"
    "    x ^= x << 13; x ^= x >> 17; x ^= x << 5;\n    noise_state = x;\n    return (int32_t)x >> 7;\n}",
    "VS_INLINE int32_t white_s(uint32_t *s)\n{\n    uint32_t x = *s;\n"
    "    x ^= x << 13; x ^= x >> 17; x ^= x << 5;\n    *s = x;\n    return (int32_t)x >> 7;\n}\n"
    "#define white() white_s(&noise_state)")
sub("        int32_t r1 = white(), r2 = white();", "        int32_t r1 = white_s(&v->rng), r2 = white_s(&v->rng);")
sub("            int32_t w = white(), src = w;", "            int32_t w = white_s(&v->rng), src = w;")
sub("    for (unsigned t = 0; t < VS_TRACKS; ++t) { voice[t].fade = Q30; voice[t].amp = 0; }",
    "    for (unsigned t = 0; t < VS_TRACKS; ++t) { voice[t].fade = Q30; voice[t].amp = 0; voice[t].rng = 0x13572468u + 0x9e3779b9u * (t + 1u); }")
open(sys.argv[1], "w").write(src)
