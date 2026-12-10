/* Engine benchmark scenarios, freestanding (no libc) so the same code runs on
 * the host and inside a 32-bit CPU emulator (tools/bench_rv32.py).
 *
 * Each scenario drives the engine the way the panel task would and returns a
 * checksum of every output sample plus the meters. The checksum is how the
 * optimizations are held to "sounds exactly the same": it must not change.
 * Run one scenario per process: the engine's state is static. */
#include "bench_core.h"
#include "../engine/vs_engine.h"

static uint32_t rng = 0x2545f491u;
static unsigned rnd(unsigned n) { rng = rng * 1664525u + 1013904223u; return (rng >> 8) % n; }

static uint32_t sum;
static void mix(uint32_t x) { sum = (sum ^ x) * 16777619u; }

static unsigned scenario_blocks;           /* blocks rendered in the timed part */

static void render(unsigned blocks)
{
    static int32_t buf[256];
    for (unsigned b = 0; b < blocks; ++b) {
        vs_locks_prepare();
        vs_render(buf, 128);
        for (unsigned i = 0; i < 256; ++i) mix((uint32_t)buf[i]);
        for (unsigned t = 0; t < VS_TRACKS; ++t) mix(vs_track_activity(t));
        mix(vs_output_peak());
        ++scenario_blocks;
    }
}

/* Every step of every track on, every track into every effect, master dirt on. */
static void dense_kit(void)
{
    struct vs_state *s = vs_state();
    for (unsigned t = 0; t < VS_TRACKS; ++t) {
        s->pattern[0].length[t] = 16;
        for (unsigned i = 0; i < 16; ++i) s->pattern[0].steps[t][i] = VS_STEP_ON | (i % 4 == 0 ? VS_STEP_ACCENT : 0);
        vs_fx_route(t, 1);
        vs_param_set(t, VS_CHO, 60); vs_param_set(t, VS_DLY, 60); vs_param_set(t, VS_VRB, 60);
        vs_param_set(t, VS_DECAY, 110);
    }
    vs_mparam_set(VS_M_DRIVE, 50);
}

static void random_kit(void)
{
    struct vs_state *s = vs_state();
    for (unsigned t = 0; t < VS_TRACKS; ++t) {
        for (unsigned p = 0; p < VS_NPARAM; ++p)
            if (rnd(3) == 0) vs_param_set(t, p, (int)rnd(128));
        vs_bass_set(t, (int)rnd(128));
        vs_fx_route(t, (int)rnd(2));
        for (unsigned q = 0; q < 3; ++q) {
            s->pattern[q].length[t] = (uint8_t)(1 + rnd(64));
            for (unsigned i = 0; i < VS_MAX_STEPS; ++i)
                s->pattern[q].steps[t][i] = rnd(3) ? 0 : (uint8_t)rnd(256) | VS_STEP_ON;
        }
    }
    for (unsigned p = 0; p < VS_M_TEMPO; ++p)
        if (rnd(2) == 0) vs_mparam_set(p, (int)rnd(128));
    vs_mparam_set(VS_M_TEMPO, 60 + (int)rnd(180));
    vs_mparam_set(VS_M_SWING, (int)rnd(128));
    for (unsigned i = 0; i < 12; ++i) {   /* one call per line: argument order is unspecified */
        unsigned pat = rnd(3), step = rnd(16), t = rnd(VS_TRACKS), p = rnd(VS_NPARAM);
        vs_lock_set(pat, step, t, p, (int)rnd(128));
    }
}

uint32_t vs_bench(unsigned scenario, unsigned scale)
{
    sum = 2166136261u; scenario_blocks = 0;
    vs_engine_init();
    switch (scenario) {
    case VS_BENCH_DEMO:       /* pattern 1, then pattern 2 with FILL: the demo song */
        vs_transport(1);
        render(scale * 172);
        vs_pattern_select(1);
        render(scale * 129);
        vs_perf(VS_PERF_FILL);
        render(scale * 43);
        break;
    case VS_BENCH_DENSE:      /* the worst case a user can program */
        dense_kit();
        vs_transport(1);
        render(scale * 172);
        vs_perf(VS_PERF_BLAST);
        render(scale * 86);
        break;
    case VS_BENCH_IDLE:       /* stopped, nothing ringing */
        render(scale * 172);
        break;
    case VS_BENCH_SWEEP:      /* coverage: random kits, locks, perf modes, song, pads */
        for (unsigned k = 0; k < 8 * scale; ++k) {
            random_kit();
            struct vs_state *s = vs_state();
            s->song_on = (uint8_t)(k & 1); s->song_len = 3;
            for (unsigned i = 0; i < 3; ++i) { s->song[i].pattern = (uint8_t)i; s->song[i].bars = 1; }
            vs_transport(1);
            render(40);
            vs_perf(1u << (k & 3));
            render(40);
            vs_perf(VS_PERF_STUTTER | VS_PERF_GLITCH);
            for (unsigned t = 0; t < VS_TRACKS; ++t) { unsigned v = 1 + rnd(127); vs_trigger_note(t, v, rnd(16)); }
            vs_trigger_midi(rnd(VS_TRACKS), 127);
            render(30);
            vs_perf(0);
            {   unsigned t = rnd(VS_TRACKS), p = rnd(VS_NPARAM);
                vs_param_set(t, p, (int)rnd(128));                 /* a knob turned mid-note */
            }
            render(30);
            vs_transport(0);
            render(40);
        }
        break;
    }
    mix(scenario_blocks);
    return sum;
}

unsigned vs_bench_blocks(void) { return scenario_blocks; }
