/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Velvet Static: FM industrial drum engine.
 * Copyright (c) 2026 Velvet Static contributors.
 *
 * Fixed-point throughout: the FM-1's audio interrupt must not touch the FPU
 * (the stock DSP is integer-only, and float there hangs the device), so no
 * float or double appears anywhere in this file. Conventions:
 *   signals Q24 (1.0 = 1 << 24), envelopes/decays Q30, gains Q24 or Q16,
 *   phases uint32 (one turn = 2^32). Mapping tables: tools/gen_tables.py. */
#include "vs_engine.h"
#if __has_include("vs_config.h")
#include "vs_config.h"   /* build variants (written by assemble_firmware.sh) */
#endif
#include "vs_tables.h"

#define VS_INLINE static inline __attribute__((always_inline))
/* One shared copy in RAM instead of an inlined copy at every call site:
 * keeps the image inside the FM-1's flash layout. */
#if defined(VS_NO_AUDIO) && VS_NO_AUDIO
#define VS_SHARED static __attribute__((noinline, unused))   /* diagnostic build: let the linker drop it */
#else
#define VS_SHARED static VS_AUDIO_CODE __attribute__((noinline))
#endif
/* Control-only code (never runs in the audio interrupt): built for size.
 * clang's minsize is -Oz for one function; the audio path stays at -O2. */
#if defined(__clang__)
#define VS_CTRL __attribute__((minsize))
#else
#define VS_CTRL
#endif
/* Audio-context code that runs rarely (once per step or per hit, or on STOP):
 * kept in RAM like the rest of the audio path, but built for size. */
#define VS_RARE VS_SHARED VS_CTRL
#if defined(__clang__)
#define VS_NO_UNROLL _Pragma("clang loop unroll(disable)")
#else
#define VS_NO_UNROLL
#endif

#define Q24 (1 << 24)
#define Q30 (1 << 30)
/* a * b >> s, both operands 32-bit (every caller's operands fit int32).
 * The empty asm makes each operand a fresh 32-bit value where the multiply
 * happens. Without it JieLi's compiler (LLVM 4) hoists a loop-invariant
 * operand out of the loop already widened to 64 bits, and then multiplies
 * 64 x 64 (four multiplies and three adds) instead of 32 x 32 (one). */
#define VS_REG(x) __asm__("" : "+r"(x))
static inline __attribute__((always_inline)) int32_t mulq(int32_t a, int32_t b, unsigned s)
{
    VS_REG(a); VS_REG(b);
    return (int32_t)(((int64_t)a * b) >> s);
}
#define MULQ(a, b, s) mulq((int32_t)(a), (int32_t)(b), (s))
#define K_Q24(x) ((int32_t)((x) * 16777216.0 + 0.5))     /* constant folding only */
#define K_Q30(x) ((int32_t)((x) * 1073741824.0 + 0.5))

/* ------------------------------------------------------------------ */
/* Integer waveshapes                                                  */
/* ------------------------------------------------------------------ */
/* The sine turn (1024 steps and the first again), unfolded at boot from the
 * quarter in flash: RAM is cheaper than flash here, and the audio code
 * needs no quadrant logic. */
static int16_t tab_sin_q15[1025];
VS_CTRL static void sin_unfold(void)
{
    for (unsigned i = 0; i <= 256u; ++i) {
        int16_t v = tab_sin_quarter_q15[i];
        tab_sin_q15[i] = v; tab_sin_q15[512u - i] = v;
        tab_sin_q15[512u + i] = (int16_t)-v; tab_sin_q15[(1024u - i)] = (int16_t)-v;
    }
}
/* sin, Q24: 1024 steps per turn, linear interpolation between them */
VS_INLINE int32_t lut_sin(uint32_t phase)             /* Q24 */
{
    uint32_t i = phase >> 22, f = (phase >> 6) & 0xffffu;
    int32_t a = tab_sin_q15[i], b = tab_sin_q15[i + 1u];
    return (a + (((b - a) * (int32_t)f) >> 16)) * 512;
}
VS_INLINE int32_t iabs(int32_t x) { return x < 0 ? -x : x; }
VS_INLINE int32_t clampi32(int32_t x, int32_t lo, int32_t hi) { return x < lo ? lo : (x > hi ? hi : x); }
VS_INLINE int32_t soft_i(int32_t x)                   /* tanh-like, Q24 in/out */
{
    int32_t a = iabs(x);
    int32_t y;
    if (a >= (4 << 24)) y = tab_soft_q24[256];
    else {
        uint32_t i = (uint32_t)a >> 18; int32_t f = (int32_t)((uint32_t)a & 0x3ffffu);
        int32_t p = tab_soft_q24[i], q = tab_soft_q24[i + 1];
        y = p + MULQ(q - p, f, 18);
    }
    return x < 0 ? -y : y;
}
VS_SHARED int32_t soft(int32_t x) { return soft_i(x); }
VS_INLINE int32_t root(int32_t a)                     /* sqrt on 0..1, Q24 */
{
    if (a <= 0) return 0;
    if (a >= Q24) return Q24;
    uint32_t i = (uint32_t)a >> 16; int32_t f = (int32_t)((uint32_t)a & 0xffffu);
    int32_t p = tab_sqrt_q24[i], q = tab_sqrt_q24[i + 1];
    return p + MULQ(q - p, f, 16);
}

/* ------------------------------------------------------------------ */
/* Names                                                               */
/* ------------------------------------------------------------------ */
static const char *const ratio_text[16] = {
    "0.25", "0.5", "1.0", "1.41", "1.5", "2.0", "2.37", "2.76",
    "3.0", "3.5", "4.2", "5.19", "6.13", "7.0", "9.6", "11.3"
};
static const char *const dist_text[VS_NDIST] = { "SOFT", "HARD", "FOLD", "RECT", "FUZZ", "RASP" };
static const char *const noise_text[VS_NNOISE] = { "WHITE", "METAL", "RING" };
/* Six square oscillators at classic metal-percussion ratios (Q16, re 400 Hz). */
static const uint32_t metal_q16[6] = { 33620, 49873, 60555, 85656, 88474, 131072 };
/* Delay divisions in 16th notes x12 (so triplets stay integral). */
static const uint16_t div_x12[12] = { 6, 8, 12, 16, 18, 24, 32, 36, 48, 64, 72, 96 };
static const char *const div_text[12] = {
    "1/32", "1/16T", "1/16", "1/8T", "1/16D", "1/8", "1/4T", "1/8D", "1/4", "1/2T", "1/4D", "1/2"
};
static const char *const track_names[VS_TRACKS] = {
    "KICK", "SNAR", "BASS", "HATC", "HATO", "TOM", "PLCK", "STMP"
};
static const char *const param_names[VS_NPARAM] = {
    "TUNE", "DECAY", "P.AMT", "P.DEC",
    "HOLD", "SUB", "SNAP", "RES",
    "RATIO", "INDEX", "FM.DEC", "FDBK",
    "NOISE", "NZ.TYPE", "NZ.DEC", "NZ.TONE",
    "CLICK", "PUNCH", "ACCENT", "VARY",
    "DRIVE", "TYPE", "SHAPE", "BIAS",
    "BITS", "RATE", "TONE", "MIX",
    "CHORUS", "DELAY", "REVERB", "DUCK",
    "LEVEL", "PAN", "CHOKE", "GATE"
};
static const char *const mparam_names[VS_NMPARAM] = {
    "RATE", "DEPTH", "WIDTH", "RETURN",
    "TIME", "FDBK", "TONE", "DIRT",
    "SIZE", "DAMP", "GATE", "RETURN",
    "DRIVE", "TYPE", "SHAPE", "BIAS",
    "BITS", "TONE", "MIX", "OUT",
    "TEMPO", "SWING", "LENGTH", "PATTERN"
};


/* ------------------------------------------------------------------ */
/* State                                                               */
/* ------------------------------------------------------------------ */
/* One dirt stage: drive -> shaper(type, shape) with bias -> wet/dry -> bits/rate. */
struct vs_dirt {
    int32_t drive_q16, bias, bias_off, shape, mix;   /* Q24 except drive */
    int32_t dz_t, dz_inv, fold_mul;                   /* shape-derived, Q24 */
    int type, shift, hold;                            /* shift: bit-crush step, 0 = off */
};

/* Derived per-track coefficients (integer, computed in the panel task). */
struct vs_coef {
    uint32_t freq_inc, pamt_q16, pmul, amul, fmmul, nzmul, nz_a;   /* decays/filters Q30 */
    uint32_t pmulN, amulN, fmmulN, nzmulN;                     /* the decays over a run (SEG samples) */
    uint32_t ratio_q16, metal_inc[6];
    int32_t click, punch, vary, accent, sub, snap;                 /* Q24 */
    int32_t index, fdbk;                                           /* Q24 turns */
    int32_t noise;                                                 /* Q24 */
    int nz_hp, nz_type, hold, gate, choke;
    int32_t svf_a1, svf_a2, svf_a3;                                /* Q28 */
    struct vs_dirt d;
    int32_t cho, dly, vrb, duck, level, pan_l, pan_r;              /* Q24 */
    int32_t bass;                                                  /* Q24 low-shelf gain, 0..3 */
};

struct vs_voice {
    uint32_t car, mod, sub_ph, metal[6];
    int32_t amp, penv, mod_env, nz_env, fade;                      /* Q30 */
    int32_t click;                                                 /* Q24 level, decays */
    int32_t fb1, fb2, nz_lp, dc_x, dc_y, ic1, ic2, crush_v, bass_lp;  /* Q24 */
    int32_t gain;                                                  /* Q24 */
    uint32_t drive_boost, pitch_mul;                               /* Q16 */
    int crush_n, gate_left, hold_left;
    int ratchet_left, ratchet_every, ratchet_count, ratchet_vel, note;
    const struct vs_coef *vc;                                      /* the sound this hit plays with */
    uint32_t rng;                                                  /* its own white-noise generator */
};

static struct vs_state st;
static struct vs_coef coef[VS_TRACKS];
/* Parameter locks: the control loop computes the sound of the next locked
 * steps into a few shared buffers ahead of time; the step that matches plays
 * with it. Nothing is computed in the audio interrupt. */
#define LOCK_BUFS 4
static struct vs_coef lock_coef[LOCK_BUFS];
static volatile uint32_t lock_tick[VS_TRACKS];
static volatile int8_t lock_buf[VS_TRACKS] = { -1, -1, -1, -1, -1, -1, -1, -1 };
static volatile uint8_t lock_pat[VS_TRACKS];
static const struct vs_coef *next_coef;               /* audio side: set just before voice_trigger */
static struct vs_voice voice[VS_TRACKS];

/* Master derived values */
static struct {
    uint32_t ch_rate, ch_width; int32_t ch_depth_q16, ch_ret;
    uint32_t dl_target_q16, dl_tone; int32_t dl_fdbk, dl_dirt_q16, dl_dirt_inv;
    int32_t rv_fb, rv_damp, rv_ret; int rv_gate_hold;
    struct vs_dirt d; uint32_t tone; int32_t out;
    uint32_t step_q8; int32_t swing_q16;
} m;

/* Event rings: one per producer (panel task, MIDI task). */
struct vs_ring { volatile uint8_t head, tail; uint8_t track[64], vel[64]; };
static struct vs_ring ring_ui, ring_midi;
static volatile int run_request = -1;
static volatile unsigned perf_mask;
static volatile uint8_t pattern_pending = 0xff;
static volatile uint8_t song_pos, song_bar, song_from;   /* song: entry playing, bars into it, PLAY start */
static volatile uint8_t flash_busy;
static volatile int8_t curve_target = -2;

/* Sequencer state (audio context) */
static int running;
static uint32_t tick;                 /* 16th-note counter since start */
static int countdown;                 /* samples to next tick */
static int current_step_len = 5000;
static uint32_t stutter_tick; static int stutter_on;
static volatile uint8_t pos_view[VS_TRACKS];
static volatile uint32_t skip_tick[VS_TRACKS];
static volatile uint8_t skip_valid[VS_TRACKS];

/* FX buffers */
#define CHO_SIZE 512u           /* longest tap is 220 + 265 samples */
/* The delay runs at 1/8 rate (5.5 kHz): 0.74 s in 8 KB. Its repeats are
 * darker and grittier, and the SDK keeps the free RAM it needs. */
#define DLY_DECIM 8u
#define DLY_SIZE 4096u
#define DLY_SPAN (DLY_SIZE * DLY_DECIM)       /* in full-rate samples */
static int16_t cho_buf[CHO_SIZE];       /* Q14 */ static unsigned cho_w; static uint32_t cho_lfo;
/* Delay lines hold companded 8-bit samples (square law): 0.74 s in 64 KB. */
static int8_t dly_l[DLY_SIZE], dly_r[DLY_SIZE]; static unsigned dly_w, dly_phase;
static int32_t dly_acc_l, dly_acc_r;
static uint32_t dly_cur = 11025u << 16; static int32_t dly_lp_l, dly_lp_r;

/* The reverb runs at half the sample rate (22.05 kHz): its tail is dark
 * anyway, and it costs half the time and half the memory. */
static const uint16_t comb_len[4] VS_AUDIO_DATA = { 558, 594, 639, 678 };
static const uint16_t ap_len[2] VS_AUDIO_DATA = { 278, 221 };
#define SPREAD 12
static int16_t comb_buf[2][4][678 + SPREAD];    /* Q13 */
static int16_t ap_buf[2][2][278 + SPREAD];
static unsigned comb_i[2][4], ap_i[2][2];
static int32_t comb_lp[2][4];
static int rv_phase;                             /* 1: half of an input pair is held */
static int32_t rv_held, rv_yl, rv_yr, rv_pl, rv_pr;   /* held input; last two outputs */
static int32_t gate_env, gate_gain; static int gate_timer;

static int32_t duck_env;                         /* Q30 */
/* Idle tracking: effects and the master bus are skipped once their input is
 * silent and their tails have died away, so a quiet machine costs ~nothing. */
#define QUIET (Q24 >> 14)                         /* about -84 dB */
static int fx_cho_left, fx_dly_left, fx_rv_left, master_left;
static int32_t stop_gain = Q30; static int stop_fading;
static int32_t master_lp_l, master_lp_r, mdc_xl, mdc_yl, mdc_xr, mdc_yr;
static uint32_t noise_state = 0x13572468u;

static int8_t scope[256]; static volatile uint8_t scope_w; static uint8_t scope_div;
static volatile uint8_t activity[VS_TRACKS];
static volatile uint8_t peak_view; static int32_t peak_hold;

/* ------------------------------------------------------------------ */
/* Dirt                                                                */
/* ------------------------------------------------------------------ */
VS_INLINE int32_t deadzone(int32_t x, int32_t t, int32_t inv)
{
    int32_t a = iabs(x);
    if (a <= t) return 0;
    a = MULQ(a - t, inv, 24);
    return x < 0 ? -a : a;
}
/* x already driven and biased (Q24, |x| <= 30); SHAPE per type:
 *   SOFT knee (round -> brick)   HARD crossover dead zone
 *   FOLD number of folds         RECT half-wave -> full-wave
 *   FUZZ sputter gate            RASP square root -> fourth root
 * if-chain rather than switch: no jump table in Flash-resident rodata. */
VS_CTRL static __attribute__((noinline)) int32_t shaper(int32_t x, const struct vs_dirt *d)   /* control side: curves, bias offset */
{
    int type = d->type; int32_t s = d->shape;
    if (type == VS_D_SOFT) {
        int32_t a = soft(x);
        return s ? a + MULQ(clampi32(x, -Q24, Q24) - a, s, 24) : a;   /* SHAPE 0: plain soft clip */
    }
    if (type == VS_D_HARD) return clampi32(deadzone(x, d->dz_t, d->dz_inv), -Q24, Q24);
    if (type == VS_D_FOLD) {
        int32_t u = MULQ(x, d->fold_mul, 24) + Q24;     /* (x * folds + 1) */
        int32_t y = (u >> 2) & (Q24 - 1);                /* fractional part of u / 4 */
        return y < (Q24 >> 1) ? 4 * y - Q24 : 3 * Q24 - 4 * y;
    }
    if (type == VS_D_RECT) {
        int32_t h = x > 0 ? x : 0;
        return soft(2 * (s ? h + MULQ(iabs(x) - h, s, 24) : h));
    }
    if (type == VS_D_FUZZ) {
        int32_t y = deadzone(x, d->dz_t, d->dz_inv);
        y = y > 0 ? MULQ(y, K_Q24(2.5), 24) : MULQ(y, K_Q24(0.6), 24);
        return clampi32(MULQ(soft(y), K_Q24(1.3), 24), -K_Q24(0.7), Q24);
    }
    int32_t a = iabs(x); if (a > Q24) a = Q24;
    int32_t r = root(a);
    if (s) r = r + MULQ(root(r) - r, s, 24);
    return x < 0 ? -r : r;
}
VS_INLINE int32_t dirt_static(const struct vs_dirt *d, int32_t x, uint32_t boost_q16)
{
    int64_t g = ((int64_t)d->drive_q16 * boost_q16) >> 16;
    int64_t driven = ((int64_t)x * g) >> 16;
    if (driven > (30 << 24)) driven = 30 << 24;
    if (driven < -(30 << 24)) driven = -(30 << 24);
    int32_t wet = shaper((int32_t)driven + d->bias, d) - d->bias_off;
    return x + MULQ(wet - x, d->mix, 24);
}
/* A dirt stage over a run of samples, in place: the same math as dirt_static
 * per sample, with the TYPE chosen once for the run instead of per sample,
 * and no function call per sample. */
#define DIRT_LOOP(SHAPE) \
    for (unsigned k = 0; k < n; ++k) { \
        int32_t x = buf[k]; \
        int32_t u = MULQ(clampi32(x, -xmax, xmax), dgain, 16) + bias, wet; \
        SHAPE; \
        wet -= bias_off; \
        buf[k] = mix == Q24 ? wet : x + MULQ(wet - x, mix, 24); \
    }
VS_SHARED void dirt_run(const struct vs_dirt *d, int32_t *buf, unsigned n, int32_t dgain)
{
    const int32_t bias = d->bias, bias_off = d->bias_off, mix = d->mix, s = d->shape;
    const int32_t dz_t = d->dz_t, dz_inv = d->dz_inv, fold_mul = d->fold_mul;
    /* the drive stops at 30.0: clamping the input instead keeps it in 32 bits */
    /* (30 << 40) / dgain, rounded down a little, in 32-bit math */
    const uint32_t lim = (30u << 24) / (((uint32_t)dgain >> 8) + 1u);
    const int32_t xmax = lim > (0x7fffffffu >> 8) ? 0x7fffffff : (int32_t)(lim << 8);
    switch (d->type) {
    case VS_D_SOFT:
        if (!s) { DIRT_LOOP(wet = soft_i(u)) }
        else { DIRT_LOOP(wet = soft_i(u); wet += MULQ(clampi32(u, -Q24, Q24) - wet, s, 24)) }
        break;
    case VS_D_HARD:
        DIRT_LOOP(wet = clampi32(deadzone(u, dz_t, dz_inv), -Q24, Q24))
        break;
    case VS_D_FOLD:
        DIRT_LOOP(int32_t f = ((MULQ(u, fold_mul, 24) + Q24) >> 2) & (Q24 - 1);
                  wet = f < (Q24 >> 1) ? 4 * f - Q24 : 3 * Q24 - 4 * f)
        break;
    case VS_D_RECT:
        DIRT_LOOP(int32_t h = u > 0 ? u : 0;
                  wet = soft_i(2 * (s ? h + MULQ(iabs(u) - h, s, 24) : h)))
        break;
    case VS_D_FUZZ:
        DIRT_LOOP(int32_t y = deadzone(u, dz_t, dz_inv);
                  y = y > 0 ? MULQ(y, K_Q24(2.5), 24) : MULQ(y, K_Q24(0.6), 24);
                  wet = clampi32(MULQ(soft_i(y), K_Q24(1.3), 24), -K_Q24(0.7), Q24))
        break;
    default:   /* RASP */
        DIRT_LOOP(int32_t a = iabs(u); if (a > Q24) a = Q24;
                  int32_t r = root(a);
                  if (s) r = r + MULQ(root(r) - r, s, 24);
                  wet = u < 0 ? -r : r)
        break;
    }
}
#undef DIRT_LOOP
VS_INLINE int32_t quantize(int32_t x, int shift)
{
    if (!shift) return x;
    int32_t step = 1 << shift;
    return (x + (step >> 1)) & ~(step - 1);
}

VS_CTRL static __attribute__((noinline)) void dirt_setup(struct vs_dirt *d, int drive, int type, int shape, int bias, int mix,
                       int bits, int rate, int max_gain)
{
    d->drive_q16 = 65536 + (int32_t)((int64_t)drive * drive * max_gain * 65536 / 16129);
    d->type = (type * VS_NDIST) >> 7;
    d->shape = shape * 132104;
    d->bias = (bias - 64) * 209715;                      /* +-0.8 */
    d->mix = mix >= 127 ? Q24 : mix * 132104;
    int32_t t = 0;
    if (d->type == VS_D_HARD) t = MULQ(d->shape, K_Q24(0.4), 24);
    if (d->type == VS_D_FUZZ) t = MULQ(d->shape, K_Q24(0.3), 24);
    d->dz_t = t;
    d->dz_inv = (int32_t)(((int64_t)1 << 48) / (Q24 - t + 17));
    d->fold_mul = Q24 + 3 * d->shape;
    d->bias_off = shaper(d->bias, d);
    d->shift = bits ? 25 - (16 - (bits * 14 + 63) / 127) : 0;  /* 16 -> 2 bits */
    d->hold = rate ? 1 + rate * rate * 31 / 16129 : 1;
}

/* ------------------------------------------------------------------ */
/* Parameter mapping (panel task, integers only)                       */
/* ------------------------------------------------------------------ */
/* TUNE: semitones from E0 (20.6 Hz), 0..84; step notes: a minor scale above it */
static const uint16_t semi_q15[12] = { 32768, 34716, 36781, 38968, 41285, 43740, 46341, 49097, 52016, 55109, 58386, 61858 };
static const uint8_t scale_semis[16] = { 0, 2, 3, 5, 7, 8, 10, 12, 14, 15, 17, 19, 20, 22, 24, 26 };
static const uint32_t note_q16[16] VS_AUDIO_DATA = {
    65536, 73562, 77936, 87480, 98193, 104032, 116772, 131072,
    147123, 155872, 174960, 196386, 208064, 233544, 262144, 294247 };
static int tune_semi(int v) { return (v * 84 + 63) / 127; }

VS_CTRL static uint32_t powseg_q30(uint32_t x)
{
    for (int k = 0; k < 5; ++k) x = (uint32_t)(((uint64_t)x * x + (1u << 29)) >> 30);   /* ^32 */
    return x;
}

VS_CTRL static __attribute__((noinline)) void compute_coef(struct vs_coef *c, const uint8_t *p, unsigned t)
{
    {   int sm = tune_semi(p[VS_TUNE]);
        c->freq_inc = (uint32_t)(((uint64_t)(2006434u << (sm / 12)) * semi_q15[sm % 12]) >> 15);   }
    c->amul = tab_dec_d_q30[p[VS_DECAY]];
    c->pamt_q16 = tab_pamt_q16[p[VS_PAMT]];
    c->pmul = tab_dec_p_q30[p[VS_PDEC]];
    int h = p[VS_HOLD];
    c->hold = h ? 220 + h * h * 88200 / 16129 : 0;
    c->sub = p[VS_SUB] * p[VS_SUB] * 1248;
    c->snap = p[VS_SNAP] * 132104;
    c->ratio_q16 = tab_ratio_q16[p[VS_RATIO] >> 3];
    c->index = p[VS_INDEX] * p[VS_INDEX] * 1987;          /* 12 rad max, in turns */
    c->fmmul = tab_dec_d_q30[p[VS_FMDEC]];
    c->fdbk = p[VS_FDBK] * 33641;                          /* 1.6 rad max, in turns */
    c->noise = p[VS_NOISE] * p[VS_NOISE] * 1040;
    c->nz_type = (p[VS_NZTYPE] * VS_NNOISE) >> 7;
    c->nzmul = tab_dec_d_q30[p[VS_NZDEC]];
    c->nz_a = tab_nz_a_q30[p[VS_NZTONE]];
    c->nz_hp = p[VS_NZTONE] >= 64;
    for (unsigned k = 0; k < 6; ++k) {
        uint64_t inc = ((uint64_t)c->freq_inc * metal_q16[k] * 2u) >> 16;
        c->metal_inc[k] = inc > 1932735283u ? 1932735283u : (uint32_t)inc;   /* 0.45 * sr */
    }
    c->click = p[VS_CLICK] * p[VS_CLICK] * 1664;
    c->punch = p[VS_PUNCH] * 184938;
    c->accent = p[VS_ACCENT] * 132104;
    c->vary = p[VS_VARY] * 132104;
    dirt_setup(&c->d, p[VS_DRIVE], p[VS_DTYPE], p[VS_SHAPE], p[VS_BIAS], p[VS_MIX],
               p[VS_BITS], p[VS_RATE], 60);
    {   /* resonant low-pass (trapezoidal SVF): cutoff = TONE, resonance = RES */
        int64_t g = tab_svf_g_q16[p[VS_TONE]];
        int64_t k = 131072 - (int64_t)p[VS_RES] * 127140 / 127;    /* 2 - 1.94 r, Q16 */
        int64_t den = 65536 + ((g * (g + k)) >> 16);                /* Q16 */
        int64_t a1 = ((int64_t)1 << 44) / den;                      /* Q28 */
        c->svf_a1 = (int32_t)a1;
        c->svf_a2 = (int32_t)((g * a1) >> 16);
        c->svf_a3 = (int32_t)((g * c->svf_a2) >> 16);
    }
    /* sends, linear: half way = half the signal into the effect (-6 dB) */
    int fx = (int)(st.fx_on >> t & 1u) * 132104;           /* routed to the FX or not */
    c->cho = p[VS_CHO] * fx;
    c->dly = p[VS_DLY] * fx;
    c->vrb = p[VS_VRB] * fx;
    c->duck = p[VS_DUCK] * 132104;
    c->level = p[VS_LEVEL] * p[VS_LEVEL] * 1040;
    uint32_t ph = (uint32_t)p[VS_PAN] * 8454660u;           /* 0..quarter turn */
    c->pan_r = lut_sin(ph);
    c->pan_l = lut_sin(ph + 1073741824u);
    c->choke = (p[VS_CHOKE] * 4) >> 7;
    int g = p[VS_GATE];
    c->gate = g ? 441 + g * g * 26460 / 16129 : 0;
    c->bass = st.bass[t] * st.bass[t] * 3120;             /* up to 3.0: about +12 dB */
    c->pmulN = powseg_q30(c->pmul); c->amulN = powseg_q30(c->amul);
    c->fmmulN = powseg_q30(c->fmmul); c->nzmulN = powseg_q30(c->nzmul);
}

static __attribute__((noinline)) void recompute_track(unsigned t) { compute_coef(&coef[t], st.param[t], t); lock_buf[t] = -1; }

/* ---- parameter locks (control context) ---- */
VS_CTRL int vs_lock_get(unsigned pat, unsigned s, unsigned t, unsigned p)
{
    const struct vs_lock *l = st.lock[pat % VS_PATTERNS];
    for (unsigned i = 0; i < VS_LOCKS; ++i)
        if (l[i].step == s && l[i].track == t && l[i].param == p) return l[i].value;
    return -1;
}

VS_CTRL int vs_lock_set(unsigned pat, unsigned s, unsigned t, unsigned p, int v)
{
    struct vs_lock *l = st.lock[pat % VS_PATTERNS], *free_slot = 0;
    v = v < 0 ? 0 : (v > 127 ? 127 : v);
    for (unsigned i = 0; i < VS_LOCKS; ++i) {
        if (l[i].step == s && l[i].track == t && l[i].param == p) { l[i].value = (uint8_t)v; lock_buf[t] = -1; return 0; }
        if (l[i].step == 0xff && !free_slot) free_slot = &l[i];
    }
    if (!free_slot) return -1;
    free_slot->track = (uint8_t)t; free_slot->param = (uint8_t)p; free_slot->value = (uint8_t)v;
    free_slot->step = (uint8_t)s;
    lock_buf[t] = -1;
    return 0;
}

VS_CTRL unsigned vs_lock_clear(unsigned pat, unsigned s, unsigned t)
{
    struct vs_lock *l = st.lock[pat % VS_PATTERNS];
    unsigned n = 0;
    for (unsigned i = 0; i < VS_LOCKS; ++i)
        if (l[i].step != 0xff && l[i].track == t && (s == 0xff || l[i].step == s)) { l[i].step = 0xff; ++n; }
    if (t < VS_TRACKS) lock_buf[t] = -1;
    return n;
}

VS_CTRL unsigned vs_lock_count(unsigned pat)
{
    unsigned n = 0;
    for (unsigned i = 0; i < VS_LOCKS; ++i) n += st.lock[pat % VS_PATTERNS][i].step != 0xff;
    return n;
}

VS_CTRL void vs_locks_prepare(void)
{
    static unsigned rr;
    uint32_t T = running ? tick : 0;                        /* the next step to play */
    unsigned pi = st.current;
    if (st.song_on && st.song_len) {                        /* the song may be about to move on */
        unsigned sp = song_pos < st.song_len ? song_pos : 0;
        if (!running) pi = st.song[song_from < st.song_len ? song_from : 0].pattern;
        else if (T && (T & 15u) == 0 && song_bar + 1u >= st.song[sp].bars) pi = st.song[(sp + 1u) % st.song_len].pattern;
    }
    if (pattern_pending != 0xff && (T & 15u) == 0) pi = pattern_pending;
    pi %= VS_PATTERNS;
    const struct vs_pattern *p = &st.pattern[pi];
    const struct vs_lock *l = st.lock[pi];
    for (unsigned t = 0; t < VS_TRACKS; ++t) {
        if (lock_buf[t] >= 0 && lock_tick[t] == T && lock_pat[t] == pi) continue;   /* ready */
        unsigned len = p->length[t]; if (!len || len > VS_MAX_STEPS) len = 16;
        unsigned pos = (unsigned)(T % len);
        uint8_t pv[VS_NPARAM]; int any = 0;
        for (unsigned k = 0; k < VS_NPARAM; ++k) pv[k] = st.param[t][k];
        for (unsigned i = 0; i < VS_LOCKS; ++i)
            if (l[i].step == pos && l[i].track == t && l[i].param < VS_NPARAM) { pv[l[i].param] = l[i].value; any = 1; }
        lock_buf[t] = -1;
        if (!any || !(p->steps[t][pos] & VS_STEP_ON)) continue;
        unsigned busy = 0;                                  /* buffers other tracks are waiting on */
        for (unsigned u = 0; u < VS_TRACKS; ++u)
            if (u != t && lock_buf[u] >= 0 && lock_tick[u] == T) busy |= 1u << lock_buf[u];
        int b = -1;
        for (unsigned k = 0; k < LOCK_BUFS && b < 0; ++k) { unsigned c = (rr + k) % LOCK_BUFS; if (!(busy >> c & 1u)) b = (int)c; }
        if (b < 0) continue;                                /* more locked tracks than buffers */
        rr = (unsigned)b + 1u;
        compute_coef(&lock_coef[b], pv, t);
        lock_tick[t] = T; lock_pat[t] = (uint8_t)pi;
        lock_buf[t] = (int8_t)b;
    }
}

VS_CTRL static void recompute_master(void)
{
    const uint8_t *p = st.mparam;
    m.ch_rate = tab_chorus_inc[p[VS_M_CHRATE]];
    m.ch_depth_q16 = p[VS_M_CHDEPTH] * 136545;              /* 6 ms max, samples Q16 */
    m.ch_width = (uint32_t)p[VS_M_CHWIDTH] * 16909320u;     /* up to half a turn */
    m.ch_ret = p[VS_M_CHRET] * p[VS_M_CHRET] * 1560;
    m.dl_fdbk = p[VS_M_DLFDBK] * 129453;                    /* up to 0.98: always decays */
    m.dl_tone = tab_dltone_q30[p[VS_M_DLTONE]];
    m.dl_dirt_q16 = 65536 + p[VS_M_DLDIRT] * 3096;
    /* DIRT drives the saturator but is divided back out, so small repeats
     * keep unity gain and only FDBK sets how long the echoes last. */
    m.dl_dirt_inv = (int32_t)(((int64_t)Q24 << 16) / m.dl_dirt_q16);
    m.rv_fb = K_Q24(0.70) + p[VS_M_RVSIZE] * 36990;
    {   int32_t d = p[VS_M_RVDAMP] * 79262;             /* per full-rate sample... */
        m.rv_damp = (int32_t)(((int64_t)d * d) >> 24); }   /* ...squared: per half-rate sample */
    m.rv_gate_hold = p[VS_M_RVGATE] ? 882 + p[VS_M_RVGATE] * 17640 / 127 : 0;
    m.rv_ret = p[VS_M_RVRET] * p[VS_M_RVRET] * 1560;
    dirt_setup(&m.d, p[VS_M_DRIVE], p[VS_M_DTYPE], p[VS_M_SHAPE], p[VS_M_BIAS], p[VS_M_MIX],
               p[VS_M_BITS], 0, 20);
    m.tone = tab_tone_q30[p[VS_M_TONE]];
    m.out = p[VS_M_OUT] * p[VS_M_OUT] * 1248;
    unsigned bpm = p[VS_M_TEMPO] ? p[VS_M_TEMPO] : 120;
    m.step_q8 = 169344000u / bpm;                           /* samples per 16th, Q8 */
    m.swing_q16 = p[VS_M_SWING] * 170;                      /* up to 0.33 */
    unsigned d = (p[VS_M_DLTIME] * 12) >> 7;
    uint32_t len = (uint32_t)(((uint64_t)m.step_q8 * div_x12[d]) / (12u * 256u));
    if (len > DLY_SPAN - 32) len = DLY_SPAN - 32;
    if (len < 16) len = 16;
    m.dl_target_q16 = len << 16;
}

/* ------------------------------------------------------------------ */
/* Defaults                                                            */
/* ------------------------------------------------------------------ */
static const uint8_t default_kit[VS_TRACKS][VS_NPARAM] = {
    /* TUN DEC PAM PDE  HLD SUB SNP RES  RAT IDX FMD FDB  NZ  NZT NZD NZC  CLK PUN ACC VAR  DRV TYP SHP BIA  BIT RTE TON MIX  CHO DLY VRB DUK  LVL PAN CHK GAT */
    {  20,  90,  72,  72,   14,  75,  60,  25,   20,  22,  50,  10,    5,   0,  20,  64,   70,  80,  64,   0,   62,  10,  40,  64,    0,   0,  95, 127,    0,   0,   6,   0,  118,  64,   0,   0 }, /* KICK */
    {  60,  59,  30,  40,   0,   0,  40,  10,  28,  60,  45,  30, 100,   0,  71,  85,  50,  50,  64,   0,  70,  90,  40,  80,   0,   0, 110, 127,   0,  15,  45,  40,  95,  64,   0,   0 }, /* SNAR */
    {  20,  88,   4,  30,    6,  70,   0,  70,   20,  60,  70,  40,    0,   0,  20,  64,   20,  40,  70,   0,   55,  10,  30,  70,    0,   0,  60, 127,    0,   0,   5,  70,   96,  64,   0,   0 }, /* BASS: FM bass */
    { 100,  35,   0,  10,    0,   0,   0,   0,  124, 100,  59,  60,   90,  64,  35, 115,   20,  20,  80,  15,   40, 115,   0,  64,    0,   0, 127, 127,   20,   0,  10,  30,   64,  80,  40,   0 }, /* HATC */
    { 100,  67,   0,  10,    0,   0,   0,   0,  124, 100,  59,  60,   90,  64,  69, 115,   20,  20,  80,  15,   40, 115,   0,  64,    0,   0, 127, 127,   20,  10,  20,  30,   62,  84,  40,   0 }, /* HATO */
    {  36,  86,  50,  62,   0,  35,  55,  25,  20,  40,  59,  20,  15,   0,  40,  50,  40,  40,  64,   0,  70,  30,  30,  64,   0,   0,  85, 127,  30,  20,  30,  30,  92,  50,   0,   0 }, /* TOM */
    {  56,  72,   0,  10,   0,   0,   0,  30,  68,  55,  55,  10,   0,   0,  20,  64,  10,  10,  60,   0,  20,  10,   0,  64,   0,   0, 100, 127,  70,  60,  45,  30,  78,  84,   0,   0 }, /* PLCK: glass pluck */
    {  35,  55,  50,  50,   0,  20,  70,  30,   4,  50,  30, 100, 110,   0,  59,  30, 100, 100,  64,   0,  90,  70,  90,  64,  60,  30,  80, 127,   0,  10,  50,  20,  85,  64,   0,  40 }, /* STMP */
};
static const uint8_t default_master[VS_NMPARAM] = {
    30, 100, 110, 110,   /* chorus */
    80, 76, 80, 40,      /* delay: 1/8D */
    96, 50, 0, 100,      /* reverb: ungated (GATE for the gated sound) */
    0, 10, 0, 64,        /* master dirt */
    0, 120, 127, 104,    /* output: bits, tone, mix, out */
    124, 0, 16, 0        /* tempo, swing, (length), (pattern) */
};

#define ON  VS_STEP_ON
#define ACC (VS_STEP_ON | VS_STEP_ACCENT)
#define R2  (VS_STEP_ON | (1u << 2))
#define R3  (VS_STEP_ON | (2u << 2))
#define N(d)  (VS_STEP_ON | (d) << 4)                    /* note: minor-scale degree */
#define NA(d) (VS_STEP_ON | VS_STEP_ACCENT | (d) << 4)

VS_CTRL static void set_steps(struct vs_pattern *p, unsigned t, unsigned len, const uint8_t *s, unsigned n)
{
    p->length[t] = (uint8_t)len;
    for (unsigned i = 0; i < n && i < VS_MAX_STEPS; ++i) p->steps[t][i] = s[i];
}

VS_CTRL static void load_demo(void)
{
    for (unsigned i = 0; i < VS_PATTERNS; ++i) {
        for (unsigned t = 0; t < VS_TRACKS; ++t) {
            st.pattern[i].length[t] = 16;
            for (unsigned s = 0; s < VS_MAX_STEPS; ++s) st.pattern[i].steps[t][s] = 0;
        }
    }
    /* Pattern 1, EBM drive: four-on-the-floor kick with a pickup, snare
     * layered with a noise blast, driving offbeat hats, tom stabs, a rolling
     * F-minor bass between the kicks, and a 12-step pluck arp drifting
     * against the bar. */
    struct vs_pattern *p = &st.pattern[0];
    static const uint8_t kick[16] = { ACC,0,0,0, ON,0,0,0, ACC,0,0,0, ON,0,0,ON };
    static const uint8_t snar[16] = { 0,0,0,0, ACC,0,0,0, 0,0,0,0, ACC,0,0,0 };
    static const uint8_t stmp[16] = { 0,0,0,0, ACC,0,0,0, 0,0,0,0, ACC,0,0,0 };
    static const uint8_t hatc[16] = { 0,ON,0,ON, 0,ON,0,ON, 0,ON,0,ON, 0,ON,0,R2 };
    static const uint8_t hato[16] = { 0,0,ON,0, 0,0,ACC,0, 0,0,ON,0, 0,0,ACC,0 };
    static const uint8_t tom[16]  = { 0,0,0,0, 0,0,0,ON, 0,0,ON,ACC, 0,0,0,0 };
    static const uint8_t bass[16] = { 0,N(0),N(0),N(0), 0,N(0),N(0),NA(7), 0,N(0),N(0),N(0), 0,N(5),N(4),N(2) };
    static const uint8_t plck[12] = { NA(7),0,N(9),0, N(11),0,N(9),0, N(14),0,N(11),N(9) };
    set_steps(p, 0, 16, kick, 16);
    set_steps(p, 1, 16, snar, 16);
    set_steps(p, 2, 16, bass, 16);
    set_steps(p, 3, 16, hatc, 16);
    set_steps(p, 4, 16, hato, 16);
    set_steps(p, 5, 16, tom, 16);
    set_steps(p, 6, 12, plck, 12);
    set_steps(p, 7, 16, stmp, 16);

    /* Pattern 2, tribal blowout: syncopated kick against pounding tom rolls. */
    struct vs_pattern *q = &st.pattern[1];
    static const uint8_t kick2[16] = { ACC,0,0,ON, 0,0,ACC,0, 0,ON,0,0, ACC,0,R2,0 };
    static const uint8_t tom2[16]  = { ON,0,ON,0, ON,ON,0,ON, 0,ON,0,ON, ACC,R2,ON,R3 };
    static const uint8_t snar2[16] = { 0,0,0,0, ACC,0,0,0, 0,0,0,0, ACC,0,0,R3 };
    static const uint8_t stmp2[16] = { 0,0,0,0, ON,0,0,0, 0,0,0,0, ACC,0,R2,0 };
    static const uint8_t hatc2[16] = { ON,ACC,ON,ACC, ON,ACC,ON,R2, ON,ACC,ON,ACC, ON,ACC,ON,R3 };
    static const uint8_t hato2[16] = { 0,0,ON,0, 0,0,0,0, 0,0,ON,0, 0,0,0,0 };
    static const uint8_t bass2[16] = { NA(0),0,0,N(0), 0,0,N(5),0, 0,N(0),0,0, NA(3),0,N(4),0 };
    static const uint8_t plck2[16] = { 0,0,N(7),0, 0,0,0,N(10), 0,0,N(9),0, 0,0,0,NA(6) };
    set_steps(q, 0, 16, kick2, 16);
    set_steps(q, 1, 16, snar2, 16);
    set_steps(q, 2, 16, bass2, 16);
    set_steps(q, 3, 16, hatc2, 16);
    set_steps(q, 4, 16, hato2, 16);
    set_steps(q, 5, 16, tom2, 16);
    set_steps(q, 6, 16, plck2, 16);
    set_steps(q, 7, 16, stmp2, 16);

    /* Pattern 3, boom: half time, room for the kick to ring. */
    struct vs_pattern *r = &st.pattern[2];
    static const uint8_t kick3[16] = { ACC,0,0,0, 0,0,0,0, 0,0,ON,0, 0,0,0,0 };
    static const uint8_t snar3[16] = { 0,0,0,0, 0,0,0,0, ACC,0,0,0, 0,0,0,0 };
    static const uint8_t stmp3[16] = { 0,0,0,0, 0,0,0,0, ACC,0,0,0, 0,0,0,0 };
    static const uint8_t hatc3[16] = { 0,0,0,0, ON,0,0,0, 0,0,0,0, ON,0,0,0 };
    static const uint8_t tom3[16]  = { 0,0,0,0, 0,0,0,0, 0,0,0,0, 0,0,R3,0 };
    static const uint8_t bass3[16] = { NA(0),0,0,0, 0,0,0,0, 0,0,N(0),0, 0,0,N(6),N(5) };
    uint8_t plck3[32] = {0};
    plck3[0] = NA(14); plck3[6] = N(13); plck3[12] = N(11); plck3[20] = N(9); plck3[26] = N(11);
    set_steps(r, 0, 16, kick3, 16);
    set_steps(r, 1, 16, snar3, 16);
    set_steps(r, 3, 16, hatc3, 16);
    set_steps(r, 5, 16, tom3, 16);
    set_steps(r, 2, 16, bass3, 16);
    set_steps(r, 6, 32, plck3, 32);
    set_steps(r, 7, 16, stmp3, 16);
}

VS_CTRL void vs_engine_load_defaults(void)
{
    for (unsigned t = 0; t < VS_TRACKS; ++t)
        for (unsigned p = 0; p < VS_NPARAM; ++p) st.param[t][p] = default_kit[t][p];
    for (unsigned p = 0; p < VS_NMPARAM; ++p) st.mparam[p] = default_master[p];
    st.mute = 0; st.current = 0;
    static const char untitled[VS_NAME_LEN] = { 'U','N','T','I','T','L','E','D',' ',' ',' ',' ' };
    for (unsigned i = 0; i < VS_NAME_LEN; ++i) st.name[i] = untitled[i];
    st.slot = 0xff;
    for (unsigned t = 0; t < VS_TRACKS; ++t) st.bass[t] = 0;
    st.bass[0] = 40; st.bass[5] = 30;          /* a little extra weight on kick and tom */
    st.fx_on = (1u << 1) | (1u << 5) | (1u << 6) | (1u << 7);   /* SNAR TOM PLCK STMP to the FX */
    for (unsigned q = 0; q < VS_PATTERNS; ++q)
        for (unsigned i = 0; i < VS_LOCKS; ++i) st.lock[q][i].step = 0xff;
    /* a starter song, off until switched on: EBM drive, blowout, half-time, drive */
    static const uint8_t demo_song[4][2] = { { 0, 4 }, { 1, 4 }, { 2, 2 }, { 0, 4 } };
    for (unsigned i = 0; i < 4; ++i) { st.song[i].pattern = demo_song[i][0]; st.song[i].bars = demo_song[i][1]; }
    st.song_len = 4; st.song_on = 0; st.song_stop = 0;
    load_demo();
}

void vs_engine_apply_all(void)
{
    for (unsigned t = 0; t < VS_TRACKS; ++t) recompute_track(t);
    recompute_master();
}

void vs_engine_init(void)
{
    sin_unfold();
    for (unsigned t = 0; t < VS_TRACKS; ++t) {
        voice[t].fade = Q30; voice[t].amp = 0;
        voice[t].rng = 0x13572468u + 0x9e3779b9u * (t + 1u);   /* each voice its own noise */
    }
    vs_engine_load_defaults();
    vs_engine_apply_all();
    dly_cur = m.dl_target_q16;
}

void vs_flash_busy(int busy) { flash_busy = (uint8_t)(busy != 0); }
void vs_curve_request(int target) { curve_target = (int8_t)(target < 0 ? -1 : (target < VS_TRACKS ? target : 0)); }
VS_CTRL unsigned vs_curve_read(int8_t out[64])
{
    int ct = curve_target;
    const struct vs_dirt *d = ct < 0 ? &m.d : &coef[ct].d;
    for (unsigned i = 0; i < 64; ++i) {
        int32_t x = (int32_t)(((int64_t)i * 2 * Q24) / 63) - Q24;
        int32_t y = quantize(dirt_static(d, x, 65536u), d->shift);
        y = clampi32(y, -(Q24 + Q24 / 5), Q24 + Q24 / 5);
        out[i] = (int8_t)(((int64_t)y * 100) >> 24);
    }
    return (unsigned)d->type;
}

struct vs_state *vs_state(void) { return &st; }

/* ------------------------------------------------------------------ */
/* Control-context API                                                 */
/* ------------------------------------------------------------------ */
static int clampi(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

void vs_param_set(unsigned t, unsigned p, int v)
{
    if (t >= VS_TRACKS || p >= VS_NPARAM) return;
    st.param[t][p] = (uint8_t)clampi(v, 0, 127);
    recompute_track(t);
}

void vs_fx_route(unsigned t, int on)
{
    if (t >= VS_TRACKS) return;
    if (on) st.fx_on |= (uint8_t)(1u << t); else st.fx_on &= (uint8_t)~(1u << t);
    recompute_track(t);
}

void vs_bass_set(unsigned t, int v)
{
    if (t >= VS_TRACKS) return;
    st.bass[t] = (uint8_t)clampi(v, 0, 127);
    recompute_track(t);
}

void vs_mparam_set(unsigned p, int v)
{
    if (p >= VS_NMPARAM) return;
    if (p == VS_M_TEMPO) v = clampi(v, 40, 250);
    else if (p == VS_M_LENGTH || p == VS_M_PATTERN) return;   /* UI pseudo-params */
    else v = clampi(v, 0, 127);
    st.mparam[p] = (uint8_t)v;
    recompute_master();
}

static void ring_push(struct vs_ring *r, unsigned t, unsigned v)   /* t: track | note << 3 */
{
    uint8_t h = r->head, next = (uint8_t)((h + 1) & 63);
    if (next == r->tail) return;              /* full: drop */
    r->track[h] = (uint8_t)t; r->vel[h] = (uint8_t)v;
    __asm__ volatile("" ::: "memory");
    r->head = next;
}

void vs_trigger(unsigned t, unsigned v) { if (t < VS_TRACKS) ring_push(&ring_ui, t, v ? v : 1); }
void vs_trigger_note(unsigned t, unsigned v, unsigned note) { if (t < VS_TRACKS) ring_push(&ring_ui, t | (note & 15u) << 3, v ? v : 1); }
VS_CTRL void vs_note_name(unsigned t, unsigned note, char out[5])
{
    static const char nm[] = "C C#D D#E F F#G G#A A#B ";
    int c = tune_semi(t < VS_TRACKS ? st.param[t][VS_TUNE] : 0) + scale_semis[note & 15u] + 4;
    int k = 0;
    out[k++] = nm[(c % 12) * 2];
    if (nm[(c % 12) * 2 + 1] != ' ') out[k++] = '#';
    out[k++] = (char)('0' + c / 12); out[k] = 0;
}
void vs_trigger_midi(unsigned t, unsigned v) { if (t < VS_TRACKS) ring_push(&ring_midi, t, v ? v : 1); }
void vs_transport(int run) { run_request = run ? 1 : 0; }
void vs_song_from(unsigned e) { song_from = (uint8_t)(e < VS_SONG_LEN ? e : 0); }
void vs_song_status(unsigned *e, unsigned *b)
{
    int on = running && st.song_on && st.song_len;
    *e = on ? song_pos : 0xffu; *b = on ? song_bar : 0u;
}
int vs_running(void) { return running; }
void vs_perf(unsigned mask) { perf_mask = mask; }
void vs_pattern_select(unsigned i)
{
    if (i >= VS_PATTERNS) return;
    if (!running) { st.current = (uint8_t)i; pattern_pending = 0xff; }
    else pattern_pending = (uint8_t)i;
}
unsigned vs_pattern_pending(void) { return pattern_pending; }
unsigned vs_track_position(unsigned t) { return t < VS_TRACKS ? pos_view[t] : 0; }
unsigned vs_track_activity(unsigned t) { return t < VS_TRACKS ? activity[t] : 0; }
unsigned vs_output_peak(void) { return peak_view; }

VS_CTRL void vs_scope_read(int8_t out[120])
{
    uint8_t w = scope_w;
    for (unsigned i = 0; i < 120; ++i) out[i] = scope[(uint8_t)(w - 120 + i)];
}

VS_CTRL void vs_record_hit(unsigned t, unsigned accent)
{
    if (t >= VS_TRACKS || !running) return;
    struct vs_pattern *p = &st.pattern[st.current];
    unsigned len = p->length[t] ? p->length[t] : 16;
    uint32_t now = tick, target = now;
    /* Past the half-way point of the current step: belongs to the next one. */
    if (countdown < current_step_len / 2) {
        target = now + 1;
        skip_tick[t] = target; skip_valid[t] = 1;   /* already heard it live */
    }
    unsigned pos = (unsigned)(target % len);
    p->steps[t][pos] = (uint8_t)(VS_STEP_ON | (accent ? VS_STEP_ACCENT : 0));
}

/* ------------------------------------------------------------------ */
/* Audio                                                               */
/* ------------------------------------------------------------------ */
VS_INLINE int32_t white_s(uint32_t *s)              /* Q24, -1..1 */
{
    uint32_t x = *s;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    *s = x;
    return (int32_t)x >> 7;
}
#define white() white_s(&noise_state)

#define FADE_Q30 K_Q30(0.995)

VS_RARE void voice_trigger(unsigned t, unsigned vel, int accent_step, unsigned note)
{
    struct vs_voice *v = &voice[t];
    const struct vs_coef *c = next_coef ? next_coef : &coef[t];
    next_coef = 0;
    v->vc = c;
    int32_t vn = (int32_t)vel * 132104;
    v->gain = Q24 - MULQ(c->accent, Q24 - vn, 24);
    v->drive_boost = accent_step ? 65536u + (uint32_t)(MULQ(c->accent, K_Q24(0.6), 24) >> 8) : 65536u;
    v->car = 0; v->mod = 0;
    v->amp = Q30; v->penv = Q30; v->mod_env = Q30; v->nz_env = Q30;
    v->click = c->click; v->fade = Q30;
    v->fb1 = v->fb2 = 0;
    v->gate_left = c->gate;
    v->hold_left = c->hold;
    v->sub_ph = 0;
    v->note = (int)(note & 15u);
    v->pitch_mul = note_q16[note & 15u];
    if (c->vary > 0) {
        int32_t r1 = white_s(&v->rng), r2 = white_s(&v->rng);
        v->pitch_mul = (uint32_t)(((uint64_t)v->pitch_mul * (uint32_t)(65536 + (MULQ(c->vary, MULQ(r1, K_Q24(0.12), 24), 24) >> 8))) >> 16);
        v->gain = MULQ(v->gain, Q24 - MULQ(c->vary, MULQ(iabs(r2), K_Q24(0.35), 24), 24), 24);
    }
    if (c->choke) {
        for (unsigned o = 0; o < VS_TRACKS; ++o)
            if (o != t && coef[o].choke == c->choke) voice[o].fade = FADE_Q30;
    }
}

VS_RARE void step_tick(void)
{
    struct vs_pattern *p;
    if (st.song_on && st.song_len && tick && (tick & 15u) == 0) {   /* song: a bar has ended */
        if (song_pos >= st.song_len) song_pos = 0;
        if (++song_bar >= st.song[song_pos].bars) {
            song_bar = 0;
            if (++song_pos >= st.song_len) {
                song_pos = 0;
                if (st.song_stop) { running = 0; stop_fading = 1; return; }   /* the end */
            }
            pattern_pending = st.song[song_pos].pattern;
        }
    }
    if (pattern_pending != 0xff && (tick & 15u) == 0) {
        st.current = pattern_pending; pattern_pending = 0xff;
    }
    p = &st.pattern[st.current];
    unsigned perf = perf_mask;
    if ((perf & VS_PERF_STUTTER) && !stutter_on) {
        stutter_on = 1; stutter_tick = tick;
        for (unsigned back = 0; back < 4 && tick >= back; ++back) {   /* a step with hits in it */
            unsigned hits = 0;
            for (unsigned t = 0; t < VS_TRACKS; ++t) {
                unsigned len = p->length[t]; if (!len || len > VS_MAX_STEPS) len = 16;
                hits |= p->steps[t][(tick - back) % len] & VS_STEP_ON;
            }
            if (hits) { stutter_tick = tick - back; break; }
        }
    }
    if (!(perf & VS_PERF_STUTTER)) stutter_on = 0;
    uint32_t at = stutter_on ? stutter_tick : tick;
    /* GLITCH on a repeat: now and then a dropout, a 1/32 roll, or a semitone slip */
    uint32_t gl = (stutter_on && (perf & VS_PERF_GLITCH)) ? (uint32_t)white() >> 8 : 0;
    if ((gl & 0x8007u) == 0x8000u) return;
    uint32_t slip = (gl >> 5 & 15u) == 1u ? 61858u : ((gl >> 5 & 15u) == 2u ? 69433u : 65536u);
    for (unsigned t = 0; t < VS_TRACKS; ++t) {
        unsigned len = p->length[t]; if (!len || len > VS_MAX_STEPS) len = 16;
        unsigned pos = (unsigned)(at % len);
        pos_view[t] = (uint8_t)pos;
        uint8_t s = p->steps[t][pos];
        if (skip_valid[t] && skip_tick[t] == tick) { skip_valid[t] = 0; continue; }
        if (!(s & VS_STEP_ON) || (st.mute >> t & 1u)) continue;
        int acc = (s & VS_STEP_ACCENT) != 0;
        unsigned vel = acc ? 127 : 96;
        int n = (int)((s >> 2) & 3u) + 1;
        if (((perf & VS_PERF_FILL) || (gl >> 9 & 7u) == 1u) && n < 4) n = n * 2 > 4 ? 4 : n * 2;
        if (!stutter_on && lock_buf[t] >= 0 && lock_tick[t] == tick && lock_pat[t] == st.current)
            next_coef = &lock_coef[lock_buf[t]];
        voice_trigger(t, vel, acc, s >> 4);
        struct vs_voice *v = &voice[t];
        v->pitch_mul = (uint32_t)(((uint64_t)v->pitch_mul * slip) >> 16);
        if (n > 1) {
            v->ratchet_left = n - 1;
            v->ratchet_every = current_step_len / n;
            v->ratchet_count = v->ratchet_every;
            v->ratchet_vel = (int)vel;
        } else v->ratchet_left = 0;
    }
}

/* After STOP: everything fades in ~0.1 s, then voices and FX tails are cleared
 * so nothing (delay feedback included) keeps ringing. */
VS_RARE void silence_all(void)
{
    for (unsigned t = 0; t < VS_TRACKS; ++t) {
        struct vs_voice *v = &voice[t];
        v->amp = v->nz_env = v->click = 0; v->ratchet_left = 0; v->hold_left = 0;
        v->ic1 = v->ic2 = 0; v->dc_x = v->dc_y = 0; v->bass_lp = 0;
    }
    for (unsigned i = 0; i < DLY_SIZE; ++i) { dly_l[i] = 0; dly_r[i] = 0; }
    for (unsigned i = 0; i < CHO_SIZE; ++i) cho_buf[i] = 0;
    for (unsigned ch = 0; ch < 2; ++ch) {
        for (unsigned k = 0; k < 4; ++k) { comb_lp[ch][k] = 0; for (unsigned i = 0; i < 678 + SPREAD; ++i) comb_buf[ch][k][i] = 0; }
        for (unsigned k = 0; k < 2; ++k) for (unsigned i = 0; i < 278 + SPREAD; ++i) ap_buf[ch][k][i] = 0;
    }
    dly_lp_l = dly_lp_r = 0; dly_acc_l = dly_acc_r = 0; dly_phase = 0; gate_env = 0; duck_env = 0;
    rv_held = rv_yl = rv_yr = rv_pl = rv_pr = 0; rv_phase = 0;
    master_lp_l = master_lp_r = mdc_xl = mdc_yl = mdc_xr = mdc_yr = 0;
    stop_fading = 0; stop_gain = Q30;
    fx_cho_left = fx_dly_left = fx_rv_left = master_left = 0;
}

VS_RARE void drain_ring(struct vs_ring *r)
{
    if (r->tail != r->head && stop_fading) silence_all();   /* a pad hit ends the fade */
    while (r->tail != r->head) {
        uint8_t i = r->tail;
        unsigned t = r->track[i] & 7u, vel = r->vel[i];
        voice_trigger(t, vel, vel >= 120, r->track[i] >> 3);
        voice[t].ratchet_left = 0;
        r->tail = (uint8_t)((i + 1) & 63);
    }
}

/* square-law 8-bit -> Q24: round((q / 127)^2 * Q24), signed. Exact for every
 * code dly_enc writes (tools/gen_tables.py checks it); a table cost 1 KB of RAM. */
VS_INLINE int32_t dly_dec(int8_t q)
{
    uint32_t a = (uint32_t)(q < 0 ? -q : q), n = a * a;
    int32_t v = (int32_t)(n * 1040u + ((n * 49669u + 131072u) >> 18));
    return q < 0 ? -v : v;
}
VS_INLINE int8_t dly_enc(int32_t x)                 /* Q24 -> square-law 8-bit */
{
    int32_t a = iabs(x); if (a > Q24) a = Q24;
    int32_t q = (int32_t)(((int64_t)root(a) * 127 + (Q24 >> 1)) >> 24);
    return (int8_t)(x < 0 ? -q : q);
}

#define ENV_FLOOR 107374        /* 0.0001 in Q30 */
#define CLICK_FLOOR 1678        /* 0.0001 in Q24 */

/* The voices render a run of up to SEG samples at a time, one voice after the
 * other, into these mix buses; the effects and the master bus then go through
 * the run sample by sample. A run never crosses an event (a sequencer step, a
 * ratchet repeat, the end of the stop fade), so every voice sees exactly the
 * state it would see rendering one sample at a time. */
#define SEG 32u
#define FADEN_Q30 914615286     /* FADE_Q30 ^ SEG; the coefficients hold their decays ^ SEG too */
_Static_assert(SEG == 32u, "the decays over a run are precomputed for 32 samples");
/* Per-sample step of a straight line from s to e over len samples */
VS_INLINE int32_t ramp(int32_t s, int32_t e, unsigned len)
{
    return len == SEG ? (e - s) / (int32_t)SEG : (e - s) / (int32_t)len;
}
/* the same for phase increments (0..2^32) */
VS_INLINE int32_t uramp(uint32_t s, uint32_t e, unsigned len)
{
    int64_t d = (int64_t)e - (int64_t)s;
    return (int32_t)(len == SEG ? d / (int64_t)SEG : d / (int64_t)len);
}
/* Phase increment at pitch envelope pe (Q30) */
VS_INLINE uint32_t pitch_inc(int32_t pe, int32_t snap, uint32_t pamt, uint32_t freq_inc, uint32_t pitch_mul)
{
    if (snap) {                                         /* SNAP: faster initial drop */
        int32_t pe3 = MULQ(MULQ(pe, pe, 30), pe, 30);
        pe += MULQ(snap, pe3 - pe, 24);
    }
    /* pe >= 0 and pamt < 2^23, so mul fits 32 bits */
    uint32_t mul = 65536u + (uint32_t)(((uint64_t)pamt * (uint32_t)pe) >> 30);
    uint64_t inc64 = ((((uint64_t)freq_inc * mul) >> 16) * pitch_mul) >> 16;
    return inc64 > 0x7fffffffu ? 0x7fffffffu : (uint32_t)inc64;
}
static int32_t bus_l[SEG], bus_r[SEG], bus_cho[SEG], bus_dly[SEG], bus_vrb[SEG];
static int32_t bus_duck[SEG];                     /* KICK's duck envelope as the other tracks see it */
static int32_t act_peak[VS_TRACKS];

/* One voice over `len` samples, added into the buses. Everything that stays
 * constant over the run is worked out once, and math that cannot change the
 * result (a multiply by zero or by exactly 1.0) is skipped: the output is the
 * same, bit for bit, as rendering the samples one at a time. */
VS_SHARED void voice_run(unsigned t, unsigned len, int blast)
{
    /* Scratch for one voice's run. Each pass below keeps only its own few
     * variables live, so they stay in registers instead of the stack. */
    static int32_t xb[SEG];                         /* the voice so far */
    static int32_t b_ring[SEG], b_clk[SEG];         /* the carrier (RING noise), CLICK */
    struct vs_voice *v = &voice[t];
    const struct vs_coef *c = v->vc ? v->vc : &coef[t];
    int32_t amp = v->amp, nz_env = v->nz_env, click = v->click;
    unsigned i = 0, n;
    if (amp < ENV_FLOOR && nz_env < ENV_FLOOR && iabs(click) < CLICK_FLOOR) {
        v->amp = v->nz_env = v->click = 0;                  /* silent */
        goto done;
    }
    const uint32_t pitch_mul = v->pitch_mul, freq_inc = c->freq_inc;
    const uint64_t inc0_64 = ((uint64_t)freq_inc * pitch_mul) >> 16;    /* the pitch once P.DEC has ended */
    const uint32_t inc0 = inc0_64 > 0x7fffffffu ? 0x7fffffffu : (uint32_t)inc0_64;
    const int fm = v->mod_env != 0 && c->index != 0;
    const int32_t index = c->index, sub = c->sub, noise = c->noise;
    /* Control rate: envelopes, pitch and gain are computed exactly at the
     * start and end of the run (32 samples, 0.73 ms) and go in straight
     * lines in between. Only CLICK, the fastest decay, stays per sample. */
    int32_t a_s = amp, i_s = 0, s_s = 0, q_s = 0, g_s, a_e, i_e = 0, s_e = 0, q_e = 0, g_e;
    uint32_t inc_s = inc0, inc_e = inc0;
    const int noisy = (nz_env != 0 && noise != 0) || click != 0;
    {   /* 1a */
        const int32_t snap = c->snap, punch = c->punch, duck = t != 0 ? c->duck : 0;
        const uint32_t pamt = c->pamt_q16;
        const int32_t gbase = MULQ(MULQ(c->level, v->gain, 24), K_Q24(0.42), 24);
        int32_t penv = v->penv, mod_env = v->mod_env, fade = v->fade;
        int gate_left = v->gate_left, hold_left = v->hold_left;
        const int32_t pe_s = penv;
        int32_t peak = act_peak[t], a = amp > nz_env ? amp : nz_env;
        if (a > peak) peak = a;                         /* the envelopes only fall */
        act_peak[t] = peak;
        if (fm) i_s = MULQ(index, mod_env >> 6, 24);
        if (sub) s_s = MULQ(amp, sub, 24);
        if (nz_env && noise) q_s = MULQ(nz_env, noise, 24);
        if (len == SEG && hold_left == 0 && (gate_left == 0 || gate_left > (int)SEG)) {
            if (gate_left) gate_left -= SEG;
            amp = MULQ(amp, c->amulN, 30);
            if (nz_env) nz_env = MULQ(nz_env, c->nzmulN, 30);
            if (fade != Q30) { amp = MULQ(amp, FADEN_Q30, 30); nz_env = MULQ(nz_env, FADEN_Q30, 30); }
            if (mod_env) mod_env = MULQ(mod_env, c->fmmulN, 30);
            if (penv) penv = MULQ(penv, c->pmulN, 30);
        } else {
            const uint32_t pmul = c->pmul, amul = c->amul, fmmul = c->fmmul, nzmul = c->nzmul;
            VS_NO_UNROLL
            for (unsigned k = 0; k < len; ++k) {
                if (penv) penv = MULQ(penv, pmul, 30);
                if (gate_left > 0 && --gate_left == 0) fade = FADE_Q30;
                if (mod_env) mod_env = MULQ(mod_env, fmmul, 30);
                if (hold_left > 0) --hold_left;         /* HOLD */
                else amp = MULQ(amp, amul, 30);
                if (nz_env) nz_env = MULQ(nz_env, nzmul, 30);
                if (fade != Q30) { amp = MULQ(amp, fade, 30); nz_env = MULQ(nz_env, fade, 30); }
            }
        }
        a_e = amp;
        if (fm) i_e = MULQ(index, mod_env >> 6, 24);
        if (sub) s_e = MULQ(amp, sub, 24);
        if (q_s) q_e = MULQ(nz_env, noise, 24);
        if (pe_s) {
            inc_s = pitch_inc(pe_s, snap, pamt, freq_inc, pitch_mul);
            inc_e = pitch_inc(penv, snap, pamt, freq_inc, pitch_mul);
        }
        /* level, PUNCH and DUCK (a multiply by 1.0 is skipped) */
        g_s = g_e = gbase;
        if (punch) {
            if (pe_s >> 6) g_s = MULQ(g_s, Q24 + MULQ(punch, pe_s >> 6, 24), 24);
            if (penv >> 6) g_e = MULQ(g_e, Q24 + MULQ(punch, penv >> 6, 24), 24);
        }
        if (duck) {
            if (bus_duck[0] >> 6) g_s = MULQ(g_s, Q24 - MULQ(duck, bus_duck[0] >> 6, 24), 24);
            if (bus_duck[len - 1] >> 6) g_e = MULQ(g_e, Q24 - MULQ(duck, bus_duck[len - 1] >> 6, 24), 24);
        }
        if (t == 0) {                                   /* KICK's duck envelope, from its line */
            const int32_t da = ramp(a_s, a_e, len);
            int32_t ak = a_s;
            for (unsigned k = 0; k < len; ++k, ak += da) {
                if (ak > duck_env) duck_env = ak; else duck_env = MULQ(duck_env, VS_DUCK_REL_Q30, 30);
                bus_duck[k] = duck_env;
                if (ak <= 0) duck_env = MULQ(duck_env, VS_DUCK_REL_Q30, 30);
            }
        }
        v->amp = amp; v->nz_env = nz_env;
        v->penv = penv; v->mod_env = mod_env; v->fade = fade;
        v->gate_left = gate_left; v->hold_left = hold_left;
    }
    n = i = len;
    {   /* 1b: the FM operator pair and SUB */
        const int32_t fdbk = c->fdbk;
        const int ring = c->nz_type == VS_N_RING && noisy;
        const uint32_t ratio = c->ratio_q16;
        uint32_t inc = inc_s, mod_step = (uint32_t)(((uint64_t)inc_s * ratio) >> 16);
        const uint32_t mod_e = (uint32_t)(((uint64_t)inc_e * ratio) >> 16);
        const int32_t dinc = uramp(inc_s, inc_e, len), dms = uramp(mod_step, mod_e, len);
        const int32_t da = ramp(a_s, a_e, len), di = ramp(i_s, i_e, len), ds = ramp(s_s, s_e, len);
        uint32_t car_ph = v->car, mod_ph = v->mod, sub_ph = v->sub_ph;
        int32_t fb1 = v->fb1, fb2 = v->fb2;
        if (fm) {                                       /* the modulator: phase offsets into xb */
            int32_t ik = i_s;
            for (unsigned k = 0; k < n; ++k) {
                int32_t fb = fdbk ? MULQ((fb1 >> 1) + (fb2 >> 1), fdbk, 24) : 0;   /* turns, Q24 */
                int32_t mo = lut_sin(mod_ph + ((uint32_t)fb << 8));
                fb2 = fb1; fb1 = mo;
                mod_ph += mod_step; mod_step += (uint32_t)dms;
                xb[k] = (int32_t)((uint32_t)MULQ(mo, ik, 24) << 8);   /* turns, Q24 -> phase */
                ik += di;
            }
        } else mod_ph += mod_step * n;                  /* no FM: only its phase moves on */
        {
            int32_t ak = a_s, sk = s_s;
            for (unsigned k = 0; k < n; ++k) {
                int32_t car = lut_sin(car_ph + (fm ? (uint32_t)xb[k] : 0u));
                car_ph += inc;
                if (ring) b_ring[k] = car;
                int32_t x = MULQ(car, ak, 30);
                if (sub) {
                    sub_ph += inc >> 1;
                    x += MULQ(lut_sin(sub_ph), sk, 30);
                    sk += ds;
                }
                xb[k] = x;
                inc += (uint32_t)dinc; ak += da;
            }
        }
        v->car = car_ph; v->mod = mod_ph; v->sub_ph = sub_ph; v->fb1 = fb1; v->fb2 = fb2;
    }
    if (noisy) {   /* 1c: noise and CLICK (skipped while both are silent) */
        const int nz_type = c->nz_type, nz_hp = c->nz_hp;
        const uint32_t nz_a = c->nz_a;
        const int32_t dq = ramp(q_s, q_e, len);
        int32_t qk = q_s;
        uint32_t rng = v->rng;
        int32_t nz_lp = v->nz_lp;
        const int clk = click != 0;                     /* this run has CLICK */
        if (clk) {
            for (unsigned k = 0; k < n; ++k) { b_clk[k] = click; click = MULQ(click, VS_CLICK_MUL_Q30, 30); }
            v->click = click;
        }
        if (nz_type == VS_N_METAL) {
            uint32_t ph[6], step[6];
            for (unsigned k = 0; k < 6; ++k) {
                ph[k] = v->metal[k];
                step[k] = (uint32_t)(((uint64_t)c->metal_inc[k] * pitch_mul) >> 16);
            }
            for (unsigned k = 0; k < n; ++k) {
                int sum = 0;
                for (unsigned j = 0; j < 6; ++j) { ph[j] += step[j]; sum += (ph[j] >> 31) ? 1 : -1; }
                int32_t src = sum * 2796203;                 /* sum / 6 */
                nz_lp += MULQ(src - nz_lp, nz_a, 30);
                if (qk) xb[k] += MULQ(nz_hp ? src - nz_lp : nz_lp, qk, 30);
                qk += dq;
                if (clk) xb[k] += MULQ(white_s(&rng), b_clk[k], 24);
            }
            for (unsigned k = 0; k < 6; ++k) v->metal[k] = ph[k];
        } else {
            const int ring = nz_type == VS_N_RING;
            for (unsigned k = 0; k < n; ++k) {
                int32_t w = white_s(&rng), src = w;
                if (ring) src = MULQ(MULQ(w, b_ring[k], 24), K_Q24(1.5), 24);
                nz_lp += MULQ(src - nz_lp, nz_a, 30);
                if (qk) xb[k] += MULQ(nz_hp ? src - nz_lp : nz_lp, qk, 30);
                qk += dq;
                if (clk) xb[k] += MULQ(w, b_clk[k], 24);
            }
        }
        v->rng = rng; v->nz_lp = nz_lp;
    }
    if (c->d.mix)   /* 2: dirt (DRIVE, TYPE, SHAPE, BIAS, MIX) */
        dirt_run(&c->d, xb, n, (int32_t)(((int64_t)c->d.drive_q16 * (blast ? v->drive_boost * 3u : v->drive_boost)) >> 16));
    if (c->d.hold > 1 || c->d.shift) {   /* GRIT: BITS and RATE */
        int crush_n = v->crush_n; int32_t crush_v = v->crush_v;
        const int hold = c->d.hold, shift = c->d.shift;
        for (unsigned k = 0; k < n; ++k) {
            if (--crush_n <= 0) { crush_n = hold; crush_v = quantize(xb[k], shift); }
            xb[k] = crush_v;
        }
        v->crush_n = crush_n; v->crush_v = crush_v;
    }
    {   /* 3: TONE + RES, BASS, DC blocker, level and pan, into the buses */
        const int32_t a1 = c->svf_a1, a2 = c->svf_a2, a3 = c->svf_a3, bass = c->bass;
        const int32_t pan_l = c->pan_l, pan_r = c->pan_r, cho = c->cho, dly = c->dly, vrb = c->vrb;
        const int centre = pan_l == pan_r;                  /* PAN in the middle: one multiply for both sides */
        int32_t ic1 = v->ic1, ic2 = v->ic2, bass_lp = v->bass_lp, dc_x = v->dc_x, dc_y = v->dc_y;
        const int32_t dg = ramp(g_s, g_e, len);
        int32_t gk = g_s;
        for (unsigned k = 0; k < n; ++k) {
            int32_t x = xb[k];
            int32_t v3 = x - ic2;
            int32_t v1 = MULQ(a1, ic1, 28) + MULQ(a2, v3, 28);
            int32_t v2 = ic2 + MULQ(a2, ic1, 28) + MULQ(a3, v3, 28);
            ic1 = 2 * v1 - ic1;
            ic2 = 2 * v2 - ic2;
            x = v2;
            if (bass) {                                 /* low shelf: the band under ~120 Hz added back in */
                bass_lp += MULQ(x - bass_lp, K_Q30(0.016953), 30);
                x += MULQ(bass_lp, bass, 24);
            }
            int32_t y = x - dc_x + MULQ(dc_y, K_Q30(0.999), 30);   /* rectifiers and fuzz leave offset */
            dc_x = x; dc_y = y;
            xb[k] = MULQ(y, gk, 24); gk += dg;
        }
        v->ic1 = ic1; v->ic2 = ic2; v->bass_lp = bass_lp; v->dc_x = dc_x; v->dc_y = dc_y;
        /* into the buses, one loop each so few pointers are live at once */
        if (centre) for (unsigned k = 0; k < n; ++k) { int32_t xl = MULQ(xb[k], pan_l, 24); bus_l[k] += xl; bus_r[k] += xl; }
        else for (unsigned k = 0; k < n; ++k) { bus_l[k] += MULQ(xb[k], pan_l, 24); bus_r[k] += MULQ(xb[k], pan_r, 24); }
        if (cho) for (unsigned k = 0; k < n; ++k) bus_cho[k] += MULQ(xb[k], cho, 24);
        if (dly) for (unsigned k = 0; k < n; ++k) bus_dly[k] += MULQ(xb[k], dly, 24);
        if (vrb) for (unsigned k = 0; k < n; ++k) bus_vrb[k] += MULQ(xb[k], vrb, 24);
    }
done:
    if (t == 0)                                         /* KICK silent: its duck envelope releases */
        for (; i < len; ++i) { bus_duck[i] = duck_env; duck_env = MULQ(duck_env, VS_DUCK_REL_Q30, 30); }
}

/* Samples (1..max) the voices can render before the next event: a sequencer
 * step, a ratchet repeat, or the end of the stop fade. 0: an event is due now. */
VS_INLINE unsigned run_length(unsigned max)
{
    unsigned len = max;
    if (running) {
        if (countdown <= 1) return 0;
        if ((unsigned)countdown - 1u < len) len = (unsigned)countdown - 1u;
    }
    for (unsigned t = 0; t < VS_TRACKS; ++t) {
        const struct vs_voice *v = &voice[t];
        if (v->ratchet_left > 0) {
            if (v->ratchet_count <= 1) return 0;
            if ((unsigned)v->ratchet_count - 1u < len) len = (unsigned)v->ratchet_count - 1u;
        }
    }
    if (stop_fading) {                                  /* end on the sample the fade ends */
        int32_t g = stop_gain;
        for (unsigned k = 1; k < len; ++k) {
            g = MULQ(g, VS_STOP_MUL_Q30, 30);
            if (g < (Q30 >> 11)) { len = k; break; }
        }
    }
    return len;
}

/* The effects and the master bus over one run of the buses: each effect goes
 * through the whole run before the next (its state stays in registers), in
 * the same order of operations per sample as before. */
#define fx_l bus_cho                              /* reverb, before its gate: the chorus and */
#define fx_r bus_dly                              /* delay are done with their buses by then */
static uint8_t live[SEG];                         /* the sample has signal: keeps the master bus awake */
VS_SHARED void fx_run(int32_t *out, unsigned len, int blast)
{
    for (unsigned i = 0; i < len; ++i) live[i] = (bus_l[i] | bus_r[i]) != 0;

    /* chorus: two modulated taps */
    for (unsigned i = 0; i < len; ++i) {
        if (bus_cho[i]) fx_cho_left = 2 * CHO_SIZE;
        if (fx_cho_left <= 0) continue;
        --fx_cho_left;
        cho_buf[cho_w] = (int16_t)clampi32(bus_cho[i] >> 10, -32767, 32767);
        cho_lfo += m.ch_rate;
        int32_t s1 = lut_sin(cho_lfo), s2 = lut_sin(cho_lfo + m.ch_width);
        uint32_t d1 = (220u << 16) + (uint32_t)MULQ(m.ch_depth_q16, (Q24 + s1) >> 1, 24);
        uint32_t d2 = (220u << 16) + (uint32_t)MULQ(m.ch_depth_q16, (Q24 + s2) >> 1, 24);
        uint32_t r1 = ((cho_w + CHO_SIZE) << 16) - d1, r2 = ((cho_w + CHO_SIZE) << 16) - d2;
        uint32_t i1 = r1 >> 16, i2 = r2 >> 16;
        int32_t f1 = (int32_t)(r1 & 0xffffu), f2 = (int32_t)(r2 & 0xffffu);
        int32_t a1 = cho_buf[i1 & (CHO_SIZE - 1)], b1 = cho_buf[(i1 + 1) & (CHO_SIZE - 1)];
        int32_t a2 = cho_buf[i2 & (CHO_SIZE - 1)], b2 = cho_buf[(i2 + 1) & (CHO_SIZE - 1)];
        int32_t cl = MULQ((a1 + (((b1 - a1) * f1) >> 16)) * 1024, m.ch_ret, 24);
        int32_t cr = MULQ((a2 + (((b2 - a2) * f2) >> 16)) * 1024, m.ch_ret, 24);
        cho_w = (cho_w + 1) & (CHO_SIZE - 1);
        bus_l[i] += cl; bus_r[i] += cr;
        live[i] |= (cl | cr) != 0;
    }

    /* ping-pong delay with dirty feedback */
    for (unsigned i = 0; i < len; ++i) {
        int32_t dly_in = bus_dly[i];
        if (dly_in) fx_dly_left = 2 * DLY_SPAN;
        if (fx_dly_left <= 0) continue;
        --fx_dly_left;
        int32_t diff = (int32_t)(m.dl_target_q16 - dly_cur);
        dly_cur += (uint32_t)(diff >> 11);
        /* read position in full-rate samples (Q16), mapped onto the 1/8-rate line */
        uint32_t wpos = ((dly_w * DLY_DECIM + dly_phase) << 16);
        uint32_t rp = (wpos - dly_cur) & ((DLY_SPAN << 16) - 1u);
        uint32_t pd = rp / DLY_DECIM;
        uint32_t k = pd >> 16; int32_t f = (int32_t)(pd & 0xffffu);
        int32_t l0 = dly_dec(dly_l[k & (DLY_SIZE - 1)]);
        int32_t l1 = dly_dec(dly_l[(k + 1) & (DLY_SIZE - 1)]);
        int32_t r0 = dly_dec(dly_r[k & (DLY_SIZE - 1)]);
        int32_t r1 = dly_dec(dly_r[(k + 1) & (DLY_SIZE - 1)]);
        int32_t dl = l0 + MULQ(l1 - l0, f, 16);
        int32_t dr = r0 + MULQ(r1 - r0, f, 16);
        dly_lp_l += MULQ(dr - dly_lp_l, m.dl_tone, 30);
        dly_lp_r += MULQ(dl - dly_lp_r, m.dl_tone, 30);
        int32_t wl = MULQ(soft(MULQ(dly_in + MULQ(dly_lp_l, m.dl_fdbk, 24), m.dl_dirt_q16, 16)), m.dl_dirt_inv, 24);
        int32_t wr = MULQ(soft(MULQ(MULQ(dly_lp_r, m.dl_fdbk, 24), m.dl_dirt_q16, 16)), m.dl_dirt_inv, 24);
        dly_acc_l += wl >> 3; dly_acc_r += wr >> 3;   /* average 8 samples */
        if (++dly_phase == DLY_DECIM) {
            dly_l[dly_w] = dly_enc(dly_acc_l);
            dly_r[dly_w] = dly_enc(dly_acc_r);
            dly_w = (dly_w + 1) & (DLY_SIZE - 1);
            dly_acc_l = dly_acc_r = 0; dly_phase = 0;
        }
        /* echoes arrive in bursts one delay-time apart: stay awake a full span */
        if (iabs(dl) > QUIET || iabs(dr) > QUIET) fx_dly_left = 2 * DLY_SPAN;
        bus_l[i] += dl; bus_r[i] += dr;
        live[i] |= (dl | dr) != 0;
    }

    /* reverb (comb + allpass network) with optional gate. While it is awake
     * it stays awake for at least fx_rv_left more samples, so each stretch
     * of that length runs one filter at a time. */
    for (unsigned i = 0; i < len; ) {
        if (bus_vrb[i]) fx_rv_left = 8 * 1400;
        if (fx_rv_left <= 0) { ++i; continue; }
        unsigned e = len - i < (unsigned)fx_rv_left ? len : i + (unsigned)fx_rv_left;
        /* the input, averaged in pairs: one reverb sample per two */
        const int ph0 = rv_phase;
        unsigned nh = 0;
        {   int ph = ph0; int32_t held = rv_held;
            for (unsigned j = i; j < e; ++j) {
                int32_t x = MULQ(bus_vrb[j], K_Q24(0.28), 24);
                if (ph) bus_duck[nh++] = (held >> 1) + (x >> 1); else held = x;
                ph ^= 1;
            }
            rv_phase = ph; rv_held = held;
        }
        VS_NO_UNROLL
        for (unsigned ch = 0; ch < 2; ++ch) {
            int32_t *acc = ch ? fx_r : fx_l;
            for (unsigned j = 0; j < nh; ++j) acc[j] = 0;
            VS_NO_UNROLL
            for (unsigned k = 0; k < 4; ++k) {
                const unsigned clen = comb_len[k] + (ch ? SPREAD : 0);
                int16_t *b = comb_buf[ch][k];
                unsigned ci = comb_i[ch][k];
                int32_t lp = comb_lp[ch][k];
                const int32_t damp = m.rv_damp, fb = m.rv_fb;
                for (unsigned j = 0; j < nh; ) {
                    unsigned stop = j + (clen - ci) < nh ? j + (clen - ci) : nh;   /* up to the wrap */
                    for (; j < stop; ++j, ++ci) {
                        int32_t o = (int32_t)b[ci] * 2048;
                        lp = o + MULQ(lp - o, damp, 24);
                        b[ci] = (int16_t)clampi32((bus_duck[j] + MULQ(lp, fb, 24)) >> 11, -32767, 32767);
                        acc[j] += o;
                    }
                    if (ci >= clen) ci = 0;
                }
                comb_i[ch][k] = ci; comb_lp[ch][k] = lp;
            }
            VS_NO_UNROLL
            for (unsigned k = 0; k < 2; ++k) {
                const unsigned alen = ap_len[k] + (ch ? SPREAD : 0);
                int16_t *b = ap_buf[ch][k];
                unsigned ai = ap_i[ch][k];
                for (unsigned j = 0; j < nh; ) {
                    unsigned stop = j + (alen - ai) < nh ? j + (alen - ai) : nh;   /* up to the wrap */
                    for (; j < stop; ++j, ++ai) {
                        int32_t o = (int32_t)b[ai] * 2048;
                        b[ai] = (int16_t)clampi32((acc[j] + (o >> 1)) >> 11, -32767, 32767);
                        acc[j] = o - acc[j];
                    }
                    if (ai >= alen) ai = 0;
                }
                ap_i[ch][k] = ai;
            }
        }
        int ph = ph0; unsigned q = 0;
        for (unsigned j = i; j < e; ++j) {
            int32_t vrb_in = bus_vrb[j];
            if (j > i && vrb_in) fx_rv_left = 8 * 1400;
            --fx_rv_left;
            /* back to the full rate: halfway between the last two outputs,
             * then the newest */
            int32_t rl, rr;
            if (ph) { rv_pl = rv_yl; rv_pr = rv_yr; rv_yl = fx_l[q]; rv_yr = fx_r[q]; ++q;
                      rl = (rv_pl >> 1) + (rv_yl >> 1); rr = (rv_pr >> 1) + (rv_yr >> 1); }
            else { rl = rv_yl; rr = rv_yr; }
            ph ^= 1;
            if (m.rv_gate_hold) {
                int32_t a = iabs(vrb_in);
                gate_env = a > gate_env ? a : MULQ(gate_env, K_Q30(0.999), 30);
                if (gate_env > K_Q24(0.004)) gate_timer = m.rv_gate_hold;
                else if (gate_timer > 0) --gate_timer;
                int32_t target = gate_timer > 0 ? Q24 : 0;
                gate_gain += MULQ(target - gate_gain, target > gate_gain ? K_Q24(0.05) : K_Q24(0.004), 24);
            } else gate_gain = Q24;
            rl = MULQ(MULQ(rl, m.rv_ret, 24), gate_gain, 24);
            rr = MULQ(MULQ(rr, m.rv_ret, 24), gate_gain, 24);
            if (iabs(rl) > QUIET || iabs(rr) > QUIET) fx_rv_left = fx_rv_left > 2048 ? fx_rv_left : 2048;
            bus_l[j] += rl; bus_r[j] += rr;
            live[j] |= (rl | rr) != 0;
        }
        i = e;
    }

    /* master bus. Its dirt keeps no state, so it can go over the whole run
     * first (a sample the bus then skips costs only time, and only if the
     * run has some signal). */
    if (m.d.mix) {
        unsigned any = 0;
        for (unsigned i = 0; i < len; ++i) any |= live[i];
        if (any || master_left > 0 || stop_fading) {
            int32_t g = (int32_t)(((int64_t)m.d.drive_q16 * (blast ? 4u * 65536u : 65536u)) >> 16);
            dirt_run(&m.d, bus_l, len, g);
            dirt_run(&m.d, bus_r, len, g);
        }
    }
    for (unsigned i = 0; i < len; ++i) {
        if (live[i]) master_left = 8192;
        if (master_left <= 0 && !stop_fading) {          /* silent machine: skip the master bus */
            out[2 * i] = out[2 * i + 1] = 0;
            continue;
        }
        --master_left;
        int32_t L = quantize(bus_l[i], m.d.shift), R = quantize(bus_r[i], m.d.shift);
        master_lp_l += MULQ(L - master_lp_l, m.tone, 30);
        master_lp_r += MULQ(R - master_lp_r, m.tone, 30);
        L = master_lp_l; R = master_lp_r;
        int32_t yl = L - mdc_xl + MULQ(mdc_yl, K_Q30(0.9995), 30); mdc_xl = L; mdc_yl = yl;
        int32_t yr = R - mdc_xr + MULQ(mdc_yr, K_Q30(0.9995), 30); mdc_xr = R; mdc_yr = yr;
        L = soft_i(MULQ(yl, m.out, 24)); R = soft_i(MULQ(yr, m.out, 24));
        if (stop_fading) {
            stop_gain = MULQ(stop_gain, VS_STOP_MUL_Q30, 30);
            L = MULQ(L, stop_gain, 30); R = MULQ(R, stop_gain, 30);
            if (stop_gain < (Q30 >> 11)) silence_all();     /* about -66 dB; only ever a run's last sample */
        }
        out[2 * i]     = MULQ(L, 8200000, 24);
        out[2 * i + 1] = MULQ(R, 8200000, 24);

        int32_t pk = iabs(L) > iabs(R) ? iabs(L) : iabs(R);
        peak_hold = pk > peak_hold ? pk : MULQ(peak_hold, K_Q30(0.9999), 30);
        if (++scope_div >= 6) {
            scope_div = 0;
            scope[scope_w] = (int8_t)clampi32(MULQ(L, 120, 24), -127, 127);
            scope_w = (uint8_t)(scope_w + 1);
        }
    }
}

VS_AUDIO_CODE void vs_render(int32_t *out, unsigned frames)
{
#if defined(VS_NO_AUDIO) && VS_NO_AUDIO
    for (unsigned i = 0; i < 2 * frames; ++i) out[i] = 0;
#if defined(VS_KEEP_RAM) && VS_KEEP_RAM
    /* diagnostic: silent, but keep every audio buffer allocated */
    {   /* read and write through volatile so the linker cannot drop them */
        static volatile int32_t keep_sink;
        volatile int8_t *dl = dly_l, *dr = dly_r;
        volatile int16_t *cb = cho_buf, *cm = &comb_buf[0][0][0], *ap = &ap_buf[0][0][0];
        keep_sink += dl[dly_w] + dr[dly_w] + cb[cho_w & (CHO_SIZE - 1)]
                   + cm[dly_w % (2u * 4u * (678u + SPREAD))] + ap[dly_w % (2u * 2u * (278u + SPREAD))];
        dl[dly_w] = 0; dr[dly_w] = 0;
        dly_w = (dly_w + 1) & (DLY_SIZE - 1);
    }
#endif
    return;
#endif
    /* transport */
    int rq = run_request;
    if (rq >= 0) {
        run_request = -1;
        if (rq && !running) {
            running = 1; tick = 0; countdown = 0;
            if (st.song_on && st.song_len) {                /* song: from its start point */
                song_pos = song_from < st.song_len ? song_from : 0; song_bar = 0;
                st.current = (uint8_t)(st.song[song_pos].pattern % VS_PATTERNS); pattern_pending = 0xff;
            }
        }
        else if (!rq && running) { running = 0; stop_fading = 1; }
        else if (!rq) silence_all();   /* STOP while stopped: panic */
    }
    drain_ring(&ring_ui);
    drain_ring(&ring_midi);
    int blast = (perf_mask & VS_PERF_BLAST) != 0;
    for (unsigned t = 0; t < VS_TRACKS; ++t) act_peak[t] = 0;

    for (unsigned n = 0; n < frames; ) {
        unsigned len = run_length(frames - n < SEG ? frames - n : SEG);
        for (unsigned i = 0; i < (len ? len : 1u); ++i) {
            bus_l[i] = bus_r[i] = bus_cho[i] = bus_dly[i] = bus_vrb[i] = 0;
        }
        if (len) {
            /* no event in the next len samples: each voice renders them in one go */
            if (running) countdown -= (int)len;
            for (unsigned t = 0; t < VS_TRACKS; ++t) {
                struct vs_voice *v = &voice[t];
                if (v->ratchet_left > 0) v->ratchet_count -= (int)len;
                if (t == 0 || v->amp || v->nz_env || v->click) voice_run(t, len, blast);
            }
        } else {
            /* an event is due: this one sample goes exactly as the events fall */
            len = 1;
            if (running) {
                if (--countdown <= 0) {
                    int odd = (int)(tick & 1u);
                    int64_t sw = 65536 + (odd ? -m.swing_q16 : m.swing_q16);
                    current_step_len = (int)(((int64_t)m.step_q8 * sw) >> 24);
                    if (current_step_len < 32) current_step_len = 32;
                    countdown = current_step_len;
                    step_tick();
                    ++tick;
                }
            }
            for (unsigned t = 0; t < VS_TRACKS; ++t) {
                struct vs_voice *v = &voice[t];
                if (v->ratchet_left > 0 && --v->ratchet_count <= 0) {
                    next_coef = v->vc;                      /* rolls keep the step's locks */
                    voice_trigger(t, (unsigned)v->ratchet_vel, 0, (unsigned)v->note);
                    --v->ratchet_left; v->ratchet_count = v->ratchet_every;
                }
                if (t == 0 || v->amp || v->nz_env || v->click) voice_run(t, 1, blast);
            }
        }

        fx_run(out + 2 * n, len, blast);
        n += len;
    }
    for (unsigned t = 0; t < VS_TRACKS; ++t) {
        int32_t a = act_peak[t] >> 22;                      /* Q30 -> 0..256 */
        activity[t] = (uint8_t)(a > 255 ? 255 : a);
    }
    int32_t pv = peak_hold >> 16;
    peak_view = (uint8_t)(pv > 255 ? 255 : pv);
}

/* ------------------------------------------------------------------ */
/* Text                                                                */
/* ------------------------------------------------------------------ */
static const uint16_t disp_pdec_ms[128] = {
    1, 1, 1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2,
    2, 2, 2, 3, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 5,
    5, 5, 5, 6, 6, 6, 6, 7, 7, 7, 8, 8, 9, 9, 10, 10,
    11, 11, 12, 12, 13, 14, 14, 15, 16, 16, 17, 18, 19, 20, 21, 22,
    23, 24, 26, 27, 28, 30, 31, 33, 34, 36, 38, 40, 42, 44, 46, 48,
    51, 53, 56, 59, 62, 65, 68, 72, 75, 79, 83, 87, 92, 96, 101, 106,
    112, 117, 123, 129, 136, 143, 150, 158, 165, 174, 183, 192, 201, 211, 222, 233,
    245, 257, 270, 284, 298, 313, 329, 346, 363, 381, 401, 421, 442, 464, 487, 512
};
static const uint16_t disp_decay_ms[128] = {
    2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5,
    5, 6, 6, 6, 7, 7, 7, 8, 8, 9, 10, 10, 11, 11, 12, 13,
    14, 15, 15, 16, 17, 18, 20, 21, 22, 23, 25, 26, 28, 30, 32, 34,
    36, 38, 40, 43, 45, 48, 51, 54, 58, 61, 65, 69, 73, 78, 83, 88,
    93, 99, 105, 112, 119, 126, 134, 142, 151, 160, 170, 181, 192, 204, 216, 230,
    244, 259, 275, 292, 310, 329, 349, 371, 394, 418, 444, 472, 501, 532, 565, 600,
    637, 676, 718, 763, 810, 860, 913, 970, 1030, 1093, 1161, 1233, 1309, 1390, 1476, 1567,
    1664, 1767, 1877, 1993, 2116, 2247, 2386, 2534, 2691, 2857, 3034, 3222, 3421, 3633, 3857, 4096
};
static const uint16_t disp_chrate_c[128] = {
    5, 5, 5, 6, 6, 6, 6, 6, 7, 7, 7, 7, 8, 8, 8, 9,
    9, 9, 10, 10, 10, 11, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15,
    16, 16, 17, 18, 18, 19, 20, 20, 21, 22, 23, 24, 24, 25, 26, 27,
    28, 29, 30, 31, 33, 34, 35, 36, 38, 39, 40, 42, 43, 45, 47, 48,
    50, 52, 54, 56, 58, 60, 62, 65, 67, 69, 72, 75, 77, 80, 83, 86,
    89, 92, 96, 99, 103, 107, 111, 115, 119, 123, 128, 133, 137, 143, 148, 153,
    159, 165, 171, 177, 183, 190, 197, 204, 212, 220, 228, 236, 245, 254, 263, 273,
    283, 293, 304, 315, 326, 338, 351, 364, 377, 391, 405, 420, 435, 451, 468, 485
};

VS_CTRL static void put_int(char *o, int v)
{
    char tmp[8]; int n = 0, neg = v < 0; unsigned u = (unsigned)(neg ? -v : v);
    do { tmp[n++] = (char)('0' + u % 10); u /= 10; } while (u && n < 6);
    int k = 0; if (neg) o[k++] = '-';
    while (n) o[k++] = tmp[--n];
    o[k] = 0;
}
static void put_str(char *o, const char *s) { int i = 0; while (s[i] && i < 7) { o[i] = s[i]; ++i; } o[i] = 0; }
VS_CTRL static void put_suffix(char *o, int v, const char *suf)
{
    put_int(o, v); int i = 0; while (o[i]) ++i;
    for (int k = 0; suf[k] && i < 7; ++k) o[i++] = suf[k];
    o[i] = 0;
}
VS_CTRL static void put_ms(char *o, int ms)
{
    if (ms < 1000) { put_suffix(o, ms, "MS"); return; }
    int ds = (ms + 50) / 100;
    put_int(o, ds / 10); int i = 0; while (o[i]) ++i;
    o[i++] = '.'; o[i++] = (char)('0' + ds % 10); o[i++] = 'S'; o[i] = 0;
}

const char *vs_param_name(unsigned p) { return p < VS_NPARAM ? param_names[p] : ""; }
const char *vs_mparam_name(unsigned p) { return p < VS_NMPARAM ? mparam_names[p] : ""; }
const char *vs_track_name(unsigned t) { return t < VS_TRACKS ? track_names[t] : ""; }
const char *vs_dist_name(unsigned type) { return type < VS_NDIST ? dist_text[type] : ""; }
unsigned vs_dist_type(int t) { return t < 0 ? (unsigned)m.d.type : (unsigned)coef[t < VS_TRACKS ? t : 0].d.type; }

void vs_param_format(unsigned t, unsigned p, char out[8]) { vs_value_format(t, p, st.param[t][p], out); }

VS_CTRL void vs_value_format(unsigned t, unsigned p, int v, char out[8])
{
    if (v < 0) v = 0;
    if (v > 127) v = 127;
    switch (p) {
    case VS_TUNE: vs_note_name(t, 0, out); break;
    case VS_PDEC: put_ms(out, disp_pdec_ms[v]); break;
    case VS_HOLD: if (!v) put_str(out, "OFF"); else put_ms(out, 5 + v * v * 2000 / 16129); break;
    case VS_FMDEC: case VS_NZDEC: case VS_DECAY: put_ms(out, disp_decay_ms[v]); break;
    case VS_RATIO: put_str(out, ratio_text[v >> 3]); break;
    case VS_DTYPE: put_str(out, dist_text[(v * VS_NDIST) >> 7]); break;
    case VS_NZTYPE: put_str(out, noise_text[(v * VS_NNOISE) >> 7]); break;
    case VS_BIAS: if (v == 64) put_str(out, "0"); else put_int(out, v - 64); break;
    case VS_BITS: if (!v) put_str(out, "OFF"); else put_suffix(out, 16 - (v * 14 + 63) / 127, " BIT"); break;
    case VS_RATE: if (!v) put_str(out, "OFF"); else { out[0] = '/'; put_int(out + 1, 1 + v * v * 31 / 16129); } break;
    case VS_MIX: put_suffix(out, (v * 100 + 63) / 127, "%"); break;
    case VS_GATE: if (!v) put_str(out, "OFF"); else put_ms(out, 10 + v * v * 600 / 16129); break;
    case VS_NZTONE: if (v < 64) put_suffix(out, 64 - v, " DK"); else put_suffix(out, v - 63, " BR"); break;
    case VS_PAN:
        if (v == 64) put_str(out, "C");
        else if (v < 64) put_suffix(out, 64 - v, "L"); else put_suffix(out, v - 64, "R");
        break;
    case VS_CHOKE: { int g = (v * 4) >> 7; if (!g) put_str(out, "NONE"); else { out[0] = 'G'; out[1] = (char)('0' + g); out[2] = 0; } break; }
    case VS_PAMT: { int c = (v * 60 + 63) / 127; put_int(out, c / 10); int i = 0; while (out[i]) ++i;
                    out[i++] = '.'; out[i++] = (char)('0' + c % 10); out[i++] = 'O'; out[i++] = 'C'; out[i] = 0; break; }
    default: put_int(out, v); break;
    }
}

VS_CTRL void vs_mparam_format(unsigned p, char out[8])
{
    int v = st.mparam[p];
    switch (p) {
    case VS_M_DLTIME: put_str(out, div_text[(v * 12) >> 7]); break;
    case VS_M_DTYPE: put_str(out, dist_text[(v * VS_NDIST) >> 7]); break;
    case VS_M_BIAS: if (v == 64) put_str(out, "0"); else put_int(out, v - 64); break;
    case VS_M_BITS: if (!v) put_str(out, "OFF"); else put_suffix(out, 16 - (v * 14 + 63) / 127, " BIT"); break;
    case VS_M_MIX: put_suffix(out, (v * 100 + 63) / 127, "%"); break;
    case VS_M_TEMPO: put_int(out, v); break;
    case VS_M_SWING: put_suffix(out, 50 + (v * 2475 + 6350) / 12700, "%"); break;
    case VS_M_RVGATE: if (!v) put_str(out, "OFF"); else put_ms(out, 20 + v * 400 / 127); break;
    case VS_M_CHRATE: { int c = disp_chrate_c[v];
                        put_int(out, c / 100); int i = 0; while (out[i]) ++i; out[i++] = '.';
                        out[i++] = (char)('0' + (c / 10) % 10); out[i++] = (char)('0' + c % 10); out[i] = 0; break; }
    default: put_int(out, v); break;
    }
}

/* ------------------------------------------------------------------ */
/* Persistence helpers                                                 */
/* ------------------------------------------------------------------ */
VS_CTRL uint32_t vs_crc32(const void *data, size_t bytes)
{
    const uint8_t *p = (const uint8_t *)data; uint32_t c = 0xffffffffu;
    while (bytes--) {
        c ^= *p++;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
    }
    return ~c;
}

VS_CTRL int vs_state_valid(const struct vs_state *s)
{
    for (unsigned t = 0; t < VS_TRACKS; ++t)
        for (unsigned p = 0; p < VS_NPARAM; ++p) if (s->param[t][p] > 127) return 0;
    for (unsigned p = 0; p < VS_NMPARAM; ++p) {
        if (p == VS_M_TEMPO) { if (s->mparam[p] < 40 || s->mparam[p] > 250) return 0; }
        else if (s->mparam[p] > 127) return 0;
    }
    if (s->current >= VS_PATTERNS) return 0;
    if (s->slot >= VS_SLOTS && s->slot != 0xff) return 0;
    for (unsigned t = 0; t < VS_TRACKS; ++t) if (s->bass[t] > 127) return 0;
    if (s->song_len > VS_SONG_LEN || s->song_on > 1 || s->song_stop > 1) return 0;
    for (unsigned i = 0; i < s->song_len; ++i)
        if (s->song[i].pattern >= VS_PATTERNS || !s->song[i].bars || s->song[i].bars > 64) return 0;
    for (unsigned q = 0; q < VS_PATTERNS; ++q)
        for (unsigned i = 0; i < VS_LOCKS; ++i) {
            const struct vs_lock *l = &s->lock[q][i];
            if (l->step != 0xff && (l->step >= VS_MAX_STEPS || l->track >= VS_TRACKS ||
                                    l->param >= VS_NPARAM || l->value > 127)) return 0;
        }
    for (unsigned i = 0; i < VS_NAME_LEN; ++i)
        if (s->name[i] < 0x20 || s->name[i] > 0x5f) return 0;
    for (unsigned i = 0; i < VS_PATTERNS; ++i)
        for (unsigned t = 0; t < VS_TRACKS; ++t)
            if (s->pattern[i].length[t] < 1 || s->pattern[i].length[t] > VS_MAX_STEPS) return 0;
    return 1;
}
