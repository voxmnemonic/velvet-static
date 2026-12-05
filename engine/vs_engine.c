/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Velvet Static: FM industrial drum engine.
 * Copyright (c) 2026 Velvet Static contributors. */
#include "vs_engine.h"
#if __has_include("vs_config.h")
#include "vs_config.h"   /* build variants (written by assemble_firmware.sh) */
#endif

#define VS_INLINE static inline __attribute__((always_inline))
/* Setup math runs from Flash (never inlined into the RAM-resident render). */
#define VS_SETUP __attribute__((noinline))
#define VS_PI 3.14159265358979f

/* ------------------------------------------------------------------ */
/* Math without libm                                                   */
/* ------------------------------------------------------------------ */
static float vs_exp2(float x)            /* audio context (coefficients) */
{
    if (!(x > -60.0f)) x = -60.0f;        /* also catches NaN */
    if (x > 60.0f) x = 60.0f;
    int i = (int)x; if ((float)i > x) --i;
    float f = x - (float)i;
    /* 2^f on [0,1): 5th-order minimax, error < 2e-7 */
    float p = 1.0f + f * (0.6931472f + f * (0.2402265f + f * (0.0555041f +
              f * (0.0096181f + f * 0.0013334f))));
    while (i > 0) { p *= 2.0f; --i; }
    while (i < 0) { p *= 0.5f; ++i; }
    return p;
}
static VS_SETUP float vs_sin_init(float x)         /* init only, x in radians */
{
    while (x > VS_PI) x -= 2.0f * VS_PI;
    while (x < -VS_PI) x += 2.0f * VS_PI;
    float x2 = x * x, t = x, s = x;
    for (int n = 1; n < 10; ++n) { t *= -x2 / (float)((2 * n) * (2 * n + 1)); s += t; }
    return s;
}

#define SIN_BITS 10
#define SIN_SIZE (1u << SIN_BITS)
static float sin_lut[SIN_SIZE + 1];

VS_INLINE float lut_sin(uint32_t phase)   /* phase: full turn = 2^32 */
{
    uint32_t i = phase >> (32 - SIN_BITS);
    float frac = (float)((phase >> (32 - SIN_BITS - 12)) & 4095u) * (1.0f / 4096.0f);
    float a = sin_lut[i];
    return a + (sin_lut[i + 1] - a) * frac;
}
VS_INLINE float vs_abs(float x) { return x < 0 ? -x : x; }
VS_INLINE float clampf(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }
VS_INLINE float soft(float x)             /* tanh-like, exact limit at |x|>=3 */
{
    if (x > 3.0f) return 1.0f;
    if (x < -3.0f) return -1.0f;
    float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}

/* Time constant helpers (control context). */
static float decay_mul(float seconds)     /* multiplier reaching -60 dB */
{
    if (seconds < 0.0002f) seconds = 0.0002f;
    return vs_exp2(-9.9658f / (seconds * (float)VS_SR));
}
static float onepole(float hz)            /* one-pole LP coefficient */
{
    if (hz >= 0.45f * VS_SR) return 1.0f;
    float w = 2.0f * VS_PI * hz / (float)VS_SR;
    /* 1 - e^-w */
    float e = vs_exp2(-w * 1.442695f);
    return 1.0f - e;
}
static float norm(int v) { return (float)v * (1.0f / 127.0f); }
static float param_seconds(int v, float min_ms, float octaves)
{
    return min_ms * 0.001f * vs_exp2(norm(v) * octaves);
}

/* ------------------------------------------------------------------ */
/* State                                                               */
/* ------------------------------------------------------------------ */
static const float ratio_table[16] = {
    0.25f, 0.5f, 1.0f, 1.41f, 1.5f, 2.0f, 2.37f, 2.76f,
    3.0f, 3.5f, 4.2f, 5.19f, 6.13f, 7.0f, 9.6f, 11.3f
};
static const char *const ratio_text[16] = {
    "0.25", "0.5", "1.0", "1.41", "1.5", "2.0", "2.37", "2.76",
    "3.0", "3.5", "4.2", "5.19", "6.13", "7.0", "9.6", "11.3"
};
static const char *const dist_text[VS_NDIST] = { "SOFT", "HARD", "FOLD", "RECT", "FUZZ", "RASP" };
static const char *const noise_text[VS_NNOISE] = { "WHITE", "METAL", "RING" };
/* Six square oscillators at classic metal-percussion ratios (relative to 400 Hz). */
static const float metal_ratio[6] = { 0.513f, 0.761f, 0.924f, 1.307f, 1.350f, 2.0f };
/* Delay divisions in 16th notes ×12 (so triplets stay integral). */
static const uint16_t div_x12[12] = { 6, 8, 12, 16, 18, 24, 32, 36, 48, 64, 72, 96 };
static const char *const div_text[12] = {
    "1/32", "1/16T", "1/16", "1/8T", "1/16D", "1/8", "1/4T", "1/8D", "1/4", "1/2T", "1/4D", "1/2"
};
static const char *const track_names[VS_TRACKS] = {
    "KICK", "SNAR", "CLNG", "HATC", "HATO", "TOM", "CYMB", "STMP"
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

/* One dirt stage: drive -> shaper(type, shape) with bias -> wet/dry -> bits/rate. */
struct vs_dirt {
    float drive, bias, bias_off, shape, mix, q;
    int type, hold;
};

/* Display values as integers (generated from the float mappings), so that
 * formatting in the panel task never uses the FPU: the audio interrupt
 * owns all floating point. */
static const uint16_t disp_tune_hz[128] = {
    20, 21, 22, 22, 23, 24, 25, 26, 27, 28, 29, 30, 32, 33, 34, 35,
    37, 38, 40, 41, 43, 45, 46, 48, 50, 52, 54, 56, 58, 61, 63, 65,
    68, 71, 73, 76, 79, 82, 85, 89, 92, 96, 100, 103, 107, 112, 116, 120,
    125, 130, 135, 140, 146, 152, 157, 164, 170, 177, 183, 191, 198, 206, 214, 222,
    231, 240, 249, 259, 269, 279, 290, 301, 313, 325, 338, 351, 365, 379, 394, 409,
    425, 442, 459, 477, 495, 514, 535, 555, 577, 599, 623, 647, 672, 698, 726, 754,
    783, 814, 845, 878, 913, 948, 985, 1023, 1063, 1105, 1148, 1192, 1239, 1287, 1337, 1389,
    1443, 1500, 1558, 1619, 1682, 1747, 1815, 1886, 1959, 2036, 2115, 2197, 2283, 2372, 2464, 2560
};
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

/* Derived per-track coefficients (computed in the audio interrupt). */
struct vs_coef {
    float freq_inc;          /* base carrier phase increment */
    float pamt, pmul;        /* pitch env depth (linear) and decay */
    float click, cmul, punch, vary;
    float ratio, index, fmmul, fdbk;
    float noise, nzmul, nz_a; int nz_hp, nz_type;
    float metal_inc[6];
    float amul;
    int hold;                /* samples at full level before the decay */
    float sub, snap;
    float svf_a1, svf_a2, svf_a3, svf_k;
    int gate;                /* samples before the hard cut, 0 = off */
    struct vs_dirt d;
    float tone_a;
    float cho, dly, vrb, duck;
    float level, pan_l, pan_r;
    int choke;
    float accent;
};

struct vs_voice {
    uint32_t car, mod;
    float amp, penv, mod_env, nz_env, click;
    float fb1, fb2;
    float nz_lp, tone_lp;
    float dc_x, dc_y;
    float crush_v; int crush_n;
    float gain, drive_boost, pitch_mul;
    float fade;              /* choke/gate fade multiplier, 1 = none */
    uint32_t metal[6];
    int gate_left, hold_left;
    uint32_t sub_ph;
    float ic1, ic2;
    int ratchet_left, ratchet_every, ratchet_count, ratchet_vel;
};

static struct vs_state st;
static struct vs_coef coef[VS_TRACKS];
static struct vs_voice voice[VS_TRACKS];

/* Master derived values */
static struct {
    float ch_rate, ch_depth, ch_width, ch_ret;
    float dl_target, dl_fdbk, dl_tone_a, dl_dirt;
    float rv_fb, rv_damp, rv_ret; int rv_gate_hold;
    struct vs_dirt d; float tone_a, out;
    float step_samples; float swing;
} m;

/* Event rings: one per producer (panel task, MIDI task). */
struct vs_ring { volatile uint8_t head, tail; uint8_t track[64], vel[64]; };
static struct vs_ring ring_ui, ring_midi;
static volatile int run_request = -1;
static volatile unsigned perf_mask;
static volatile uint8_t pattern_pending = 0xff;
/* The panel task only writes integer parameters and raises these flags; the
 * audio interrupt recomputes coefficients (float) at the next block. */
static volatile uint8_t track_dirty[VS_TRACKS], master_dirty, sin_ready, flash_busy;
static volatile int8_t curve_target = -2;          /* -2 none, -1 master, 0..7 track */
static int8_t curve_buf[64]; static volatile uint8_t curve_type, curve_count;

/* Sequencer state (audio context) */
static int running;
static uint32_t tick;                 /* 16th-note counter since start */
static int countdown;                 /* samples to next tick */
static int current_step_len;
static uint32_t stutter_tick; static int stutter_on;
static volatile uint8_t pos_view[VS_TRACKS];
static volatile uint32_t skip_tick[VS_TRACKS];
static volatile uint8_t skip_valid[VS_TRACKS];

/* FX buffers */
#define CHO_SIZE 2048u
#define DLY_SIZE 32768u
static int16_t cho_buf[CHO_SIZE];   /* 16-bit to spare RAM */ static unsigned cho_w; static uint32_t cho_lfo;
/* Delay lines store companded 8-bit samples (square-root law): half the RAM
 * of 16-bit for the same 0.74 s, with a little extra grit in the repeats. */
static int8_t dly_l[DLY_SIZE], dly_r[DLY_SIZE]; static unsigned dly_w;
VS_INLINE int8_t dly_enc(float x)
{
    float a = x < 0 ? -x : x; if (a > 1.0f) a = 1.0f;
    float g = 0.41f + 0.59f * a;                     /* sqrt via two Newton steps */
    if (a > 0) { g = 0.5f * (g + a / g); g = 0.5f * (g + a / g); } else g = 0;
    int q = (int)(g * 127.0f + 0.5f);
    return (int8_t)(x < 0 ? -q : q);
}
VS_INLINE float dly_dec(int8_t q)
{
    float g = (float)q * (1.0f / 127.0f);
    return g < 0 ? -g * g : g * g;
}
static float dly_cur = 11025.0f, dly_lp_l, dly_lp_r;

static const uint16_t comb_len[4] VS_AUDIO_DATA = { 1116, 1188, 1277, 1356 };
static const uint16_t ap_len[2] VS_AUDIO_DATA = { 556, 441 };
#define SPREAD 23
static int16_t comb_buf[2][4][1356 + SPREAD];   /* 16-bit, scale 1/8192 */
static int16_t ap_buf[2][2][556 + SPREAD];
static unsigned comb_i[2][4], ap_i[2][2];
static float comb_lp[2][4];
static float gate_env, gate_gain; static int gate_timer;

static float duck_env;
static float stop_gain = 1.0f; static int stop_fading;
static float master_lp_l, master_lp_r, mdc_xl, mdc_yl, mdc_xr, mdc_yr;
static uint32_t noise_state = 0x13572468u;

static int8_t scope[256]; static volatile uint8_t scope_w; static uint8_t scope_div;
static volatile uint8_t activity[VS_TRACKS];
static volatile uint8_t peak_view; static float peak_hold;

/* ------------------------------------------------------------------ */
/* Dirt                                                                */
/* ------------------------------------------------------------------ */
VS_INLINE float vs_root(float a)          /* sqrt for 0..1, two Newton steps */
{
    if (a <= 0) return 0;
    float g = 0.41f + 0.59f * a;
    g = 0.5f * (g + a / g); g = 0.5f * (g + a / g);
    return g;
}
VS_INLINE float deadzone(float x, float t)
{
    float a = vs_abs(x);
    if (a <= t) return 0;
    a = (a - t) / (1.0f - t + 1e-6f);
    return x < 0 ? -a : a;
}
/* x already driven and biased; s = SHAPE 0..1. Each type's SHAPE:
 *   SOFT knee (round -> brick)   HARD crossover dead zone
 *   FOLD number of folds         RECT half-wave -> full-wave
 *   FUZZ sputter gate            RASP square root -> fourth root
 * if-chain rather than switch: no jump table in Flash-resident rodata. */
VS_INLINE float shaper(float x, int type, float s)
{
    if (type == VS_D_SOFT) return soft(x) * (1.0f - s) + clampf(x, -1.0f, 1.0f) * s;
    if (type == VS_D_HARD) return clampf(deadzone(x, s * 0.4f), -1.0f, 1.0f);
    if (type == VS_D_FOLD) {
        float y = (x * (1.0f + 3.0f * s) + 1.0f) * 0.25f;
        int i = (int)y; if ((float)i > y) --i;
        y -= (float)i;
        return y < 0.5f ? y * 4.0f - 1.0f : 3.0f - y * 4.0f;
    }
    if (type == VS_D_RECT) {
        float h = x > 0 ? x : 0, f = vs_abs(x);
        return soft(2.0f * (h + (f - h) * s));
    }
    if (type == VS_D_FUZZ) {
        float y = deadzone(x, s * 0.3f);
        y = y > 0 ? y * 2.5f : y * 0.6f;
        return clampf(soft(y) * 1.3f, -0.7f, 1.0f);
    }
    float a = vs_abs(x); if (a > 1.0f) a = 1.0f;
    float r = vs_root(a);
    r = r + (vs_root(r) - r) * s;
    return x < 0 ? -r : r;
}
VS_INLINE float dirt_static(const struct vs_dirt *d, float x, float boost)
{
    float wet = shaper(x * d->drive * boost + d->bias, d->type, d->shape) - d->bias_off;
    return x + (wet - x) * d->mix;
}
VS_INLINE float quantize(float x, float q)
{
    if (q <= 0) return x;
    float k = x / q;
    int ki = (int)(k < 0 ? k - 0.5f : k + 0.5f);
    return (float)ki * q;
}

static void dirt_setup(struct vs_dirt *d, int drive, int type, int shape, int bias, int mix,
                       int bits, int rate, float max_gain)
{
    float dr = norm(drive);
    d->drive = 1.0f + dr * dr * max_gain;
    d->type = (type * VS_NDIST) >> 7;
    d->shape = norm(shape);
    d->bias = (float)(bias - 64) / 64.0f * 0.8f;
    d->mix = norm(mix);
    d->bias_off = shaper(d->bias, d->type, d->shape);
    d->q = bits ? 1.0f / vs_exp2(15.0f - norm(bits) * 14.0f) : 0.0f;  /* 16 -> 2 bits */
    float r = norm(rate);
    d->hold = rate ? 1 + (int)(r * r * 31.0f) : 1;
}

/* ------------------------------------------------------------------ */
/* Parameter mapping                                                   */
/* ------------------------------------------------------------------ */
static void compute_pan(unsigned t, int v)
{
    /* equal power: angle 0..pi/2 */
    uint32_t ph = (uint32_t)((float)v / 127.0f * 1073741824.0f); /* quarter turn */
    coef[t].pan_r = lut_sin(ph);
    coef[t].pan_l = lut_sin(ph + 1073741824u);
}

static VS_SETUP void recompute_track(unsigned t)
{
    const uint8_t *p = st.param[t];
    struct vs_coef *c = &coef[t];
    float hz = 20.0f * vs_exp2(norm(p[VS_TUNE]) * 7.0f);
    c->freq_inc = hz / (float)VS_SR * 4294967296.0f;
    c->amul = decay_mul(param_seconds(p[VS_DECAY], 2.0f, 11.0f));
    c->pamt = vs_exp2(norm(p[VS_PAMT]) * 6.0f) - 1.0f;
    c->pmul = decay_mul(param_seconds(p[VS_PDEC], 1.0f, 9.0f));
    float h = norm(p[VS_HOLD]);
    c->hold = p[VS_HOLD] ? (int)((0.005f + h * h * 2.0f) * VS_SR) : 0;
    float sb = norm(p[VS_SUB]); c->sub = sb * sb * 1.2f;
    c->snap = norm(p[VS_SNAP]);
    c->ratio = ratio_table[p[VS_RATIO] >> 3];
    float ix = norm(p[VS_INDEX]); c->index = ix * ix * 12.0f;
    c->fmmul = decay_mul(param_seconds(p[VS_FMDEC], 2.0f, 11.0f));
    c->fdbk = norm(p[VS_FDBK]) * 1.6f;
    float nz = norm(p[VS_NOISE]); c->noise = nz * nz;
    c->nz_type = (p[VS_NZTYPE] * VS_NNOISE) >> 7;
    c->nzmul = decay_mul(param_seconds(p[VS_NZDEC], 2.0f, 11.0f));
    int tone = p[VS_NZTONE];
    if (tone < 64) { c->nz_hp = 0; c->nz_a = onepole(300.0f * vs_exp2((float)tone / 64.0f * 5.0f)); }
    else { c->nz_hp = 1; c->nz_a = onepole(300.0f * vs_exp2((float)(tone - 64) / 63.0f * 5.0f)); }
    for (unsigned k = 0; k < 6; ++k) {
        float f = hz * metal_ratio[k] * 2.0f;
        if (f > 0.45f * VS_SR) f = 0.45f * VS_SR;
        c->metal_inc[k] = f / (float)VS_SR * 4294967296.0f;
    }
    float ck = norm(p[VS_CLICK]); c->click = ck * ck * 1.6f;
    c->cmul = decay_mul(0.004f);
    c->punch = norm(p[VS_PUNCH]) * 1.4f;
    c->accent = norm(p[VS_ACCENT]);
    c->vary = norm(p[VS_VARY]);
    dirt_setup(&c->d, p[VS_DRIVE], p[VS_DTYPE], p[VS_SHAPE], p[VS_BIAS], p[VS_MIX],
               p[VS_BITS], p[VS_RATE], 60.0f);
    c->tone_a = onepole(150.0f * vs_exp2(norm(p[VS_TONE]) * 7.1f));
    {   /* resonant low-pass (trapezoidal SVF), cutoff = TONE, resonance = RES */
        float fc = 150.0f * vs_exp2(norm(p[VS_TONE]) * 7.1f);
        if (fc > 0.45f * VS_SR) fc = 0.45f * VS_SR;
        uint32_t ph = (uint32_t)(fc / (float)VS_SR * 0.5f * 4294967296.0f);   /* angle pi*fc/sr */
        float sn = lut_sin(ph), cs = lut_sin(ph + 1073741824u);
        float g = sn / (cs > 1e-4f ? cs : 1e-4f);
        float k = 2.0f - 1.94f * norm(p[VS_RES]);
        c->svf_k = k;
        c->svf_a1 = 1.0f / (1.0f + g * (g + k));
        c->svf_a2 = g * c->svf_a1;
        c->svf_a3 = g * c->svf_a2;
    }
    float s;
    s = norm(p[VS_CHO]); c->cho = s * s;
    s = norm(p[VS_DLY]); c->dly = s * s;
    s = norm(p[VS_VRB]); c->vrb = s * s;
    c->duck = norm(p[VS_DUCK]);
    float lv = norm(p[VS_LEVEL]); c->level = lv * lv;
    compute_pan(t, p[VS_PAN]);
    c->choke = (p[VS_CHOKE] * 4) >> 7;
    float g = norm(p[VS_GATE]);
    c->gate = p[VS_GATE] ? (int)((0.01f + g * g * 0.6f) * VS_SR) : 0;
}

static void recompute_tempo(void)
{
    float bpm = (float)st.mparam[VS_M_TEMPO];
    m.step_samples = (float)VS_SR * 60.0f / bpm / 4.0f;
    m.swing = norm(st.mparam[VS_M_SWING]) * 0.33f;
    unsigned d = (st.mparam[VS_M_DLTIME] * 12) >> 7;
    float len = m.step_samples * (float)div_x12[d] / 12.0f;
    if (len > (float)(DLY_SIZE - 4)) len = (float)(DLY_SIZE - 4);
    if (len < 16.0f) len = 16.0f;
    m.dl_target = len;
}

static VS_SETUP void recompute_master(void)
{
    const uint8_t *p = st.mparam;
    m.ch_rate = (0.05f * vs_exp2(norm(p[VS_M_CHRATE]) * 6.6f)) / (float)VS_SR * 4294967296.0f;
    m.ch_depth = norm(p[VS_M_CHDEPTH]) * 0.006f * (float)VS_SR;
    m.ch_width = norm(p[VS_M_CHWIDTH]) * 2147483648.0f;
    float r = norm(p[VS_M_CHRET]); m.ch_ret = r * r * 1.5f;
    m.dl_fdbk = norm(p[VS_M_DLFDBK]) * 1.1f;
    m.dl_tone_a = onepole(300.0f * vs_exp2(norm(p[VS_M_DLTONE]) * 5.9f));
    m.dl_dirt = 1.0f + norm(p[VS_M_DLDIRT]) * 6.0f;
    m.rv_fb = 0.70f + norm(p[VS_M_RVSIZE]) * 0.28f;
    m.rv_damp = norm(p[VS_M_RVDAMP]) * 0.6f;
    m.rv_gate_hold = p[VS_M_RVGATE] ? (int)((0.02f + norm(p[VS_M_RVGATE]) * 0.4f) * VS_SR) : 0;
    r = norm(p[VS_M_RVRET]); m.rv_ret = r * r * 1.5f;
    dirt_setup(&m.d, p[VS_M_DRIVE], p[VS_M_DTYPE], p[VS_M_SHAPE], p[VS_M_BIAS], p[VS_M_MIX],
               p[VS_M_BITS], 0, 20.0f);
    m.tone_a = onepole(150.0f * vs_exp2(norm(p[VS_M_TONE]) * 7.1f));
    float o = norm(p[VS_M_OUT]); m.out = o * o * 1.2f;
    recompute_tempo();
}

/* ------------------------------------------------------------------ */
/* Defaults                                                            */
/* ------------------------------------------------------------------ */
static const uint8_t default_kit[VS_TRACKS][VS_NPARAM] = {
    /* TUN DEC PAM PDE  HLD SUB SNP RES  RAT IDX FMD FDB  NZ  NZT NZD NZC  CLK PUN ACC VAR  DRV TYP SHP BIA  BIT RTE TON MIX  CHO DLY VRB DUK  LVL PAN CHK GAT */
    {  22,  82,  70,  70,    0,  45,  55,  20,   20,  25,  50,  10,    5,   0,  20,  64,   70,  70,  64,   0,   55,  10,  20,  64,    0,   0, 100, 127,    0,   0,  10,   0,  110,  64,   0,   0 }, /* KICK */
    {  60,  60,  30,  40,    0,   0,  40,  10,   28,  60,  45,  30,  100,   0,  72,  85,   50,  50,  64,   0,   60,  90,  40,  80,    0,   0, 110, 127,    0,  20,  70,  40,   95,  64,   0,   0 }, /* SNAR */
    {  75,  75,   5,  45,    0,   0,   0,  40,   74,  85,  70,  50,   10, 110,  30,  90,   45,  45,  64,   0,   35,  50,  30,  64,   20,  10,  95, 127,   40,  50,  40,  50,   80,  40,   0,   0 }, /* CLNG */
    { 100,  35,   0,  10,    0,   0,   0,   0,  124, 100,  60,  60,   90,  64,  35, 115,   20,  20,  80,  15,   40, 115,   0,  64,    0,   0, 127, 127,   20,   0,  10,  30,   64,  80,  40,   0 }, /* HATC */
    { 100,  68,   0,  10,    0,   0,   0,   0,  124, 100,  60,  60,   90,  64,  70, 115,   20,  20,  80,  15,   40, 115,   0,  64,    0,   0, 127, 127,   20,  10,  20,  30,   62,  84,  40,   0 }, /* HATO */
    {  42,  80,  45,  65,    0,  25,  50,  25,   20,  40,  60,  20,   15,   0,  40,  50,   40,  40,  64,   0,   50,  30,   0,  64,    0,   0,  90, 127,   30,  60,  40,  30,   85,  50,   0,   0 }, /* TOM */
    {  95, 112,   0,  10,    0,   0,   0,   0,  116,  90,  95,  70,  100,  64, 110, 122,   25,  10,  70,  20,   25,  10,  30,  64,    0,   0, 122, 127,   30,  15,  45,  30,   72,  96,   0,   0 }, /* CYMB */
    {  35,  55,  50,  50,    0,  20,  70,  30,    4,  50,  30, 100,  110,   0,  60,  30,  100, 100,  64,   0,   90,  70,  90,  64,   60,  30,  80, 127,    0,  10,  80,  20,   85,  64,   0,  40 }, /* STMP */
};
static const uint8_t default_master[VS_NMPARAM] = {
    30, 70, 100, 90,     /* chorus */
    80, 70, 70, 50,      /* delay: 1/8D */
    90, 60, 50, 80,      /* reverb */
    0, 10, 0, 64,        /* master dirt */
    0, 120, 127, 104,    /* output: bits, tone, mix, out */
    132, 0, 16, 0        /* tempo, swing, (length), (pattern) */
};

#define ON  VS_STEP_ON
#define ACC (VS_STEP_ON | VS_STEP_ACCENT)
#define R2  (VS_STEP_ON | (1u << 2))
#define R3  (VS_STEP_ON | (2u << 2))

static void set_steps(struct vs_pattern *p, unsigned t, unsigned len, const uint8_t *s, unsigned n)
{
    p->length[t] = (uint8_t)len;
    for (unsigned i = 0; i < n && i < VS_MAX_STEPS; ++i) p->steps[t][i] = s[i];
}

static void load_demo(void)
{
    for (unsigned i = 0; i < VS_PATTERNS; ++i) {
        for (unsigned t = 0; t < VS_TRACKS; ++t) {
            st.pattern[i].length[t] = 16;
            for (unsigned s = 0; s < VS_MAX_STEPS; ++s) st.pattern[i].steps[t][s] = 0;
        }
    }
    struct vs_pattern *p = &st.pattern[0];
    static const uint8_t kick[16] = { ACC,0,0,0, ON,0,0,ON, ACC,0,0,0, ON,0,0,0 };
    static const uint8_t snar[16] = { 0,0,0,0, ACC,0,0,0, 0,0,0,0, ACC,0,0,ON };
    static const uint8_t clng[12] = { 0,0,ON,0, 0,0,ACC,0, 0,ON,0,ON };
    static const uint8_t hatc[16] = { ON,ON,0,ON, ON,ON,0,ON, ON,ON,0,ON, ON,ON,0,R3 };
    static const uint8_t hato[16] = { 0,0,ON,0, 0,0,ON,0, 0,0,ON,0, 0,0,ACC,0 };
    uint8_t tom[34] = {0}; tom[10] = ON; tom[11] = ACC; tom[14] = ON; tom[27] = ON; tom[30] = R2; tom[33] = ON;
    uint8_t cymb[32] = {0}; cymb[0] = ACC; cymb[22] = ON;
    uint8_t stmp[32] = {0}; stmp[4] = ACC; stmp[20] = ON; stmp[28] = ON; stmp[30] = R2;
    set_steps(p, 0, 16, kick, 16);
    set_steps(p, 1, 16, snar, 16);
    set_steps(p, 2, 12, clng, 12);
    set_steps(p, 3, 16, hatc, 16);
    set_steps(p, 4, 16, hato, 16);
    set_steps(p, 5, 34, tom, 34);
    set_steps(p, 6, 32, cymb, 32);
    set_steps(p, 7, 32, stmp, 32);

    /* Pattern 2: the same machine, pushed harder. */
    st.pattern[1] = st.pattern[0];
    struct vs_pattern *q = &st.pattern[1];
    static const uint8_t kick2[16] = { ACC,0,ON,0, ACC,0,ON,0, ACC,0,ON,0, ACC,0,R2,R3 };
    static const uint8_t snar2[16] = { 0,0,0,0, ACC,0,0,ON, 0,0,0,0, ACC,0,R3,R3 };
    set_steps(q, 0, 16, kick2, 16);
    set_steps(q, 1, 16, snar2, 16);
}

void vs_engine_load_defaults(void)
{
    for (unsigned t = 0; t < VS_TRACKS; ++t)
        for (unsigned p = 0; p < VS_NPARAM; ++p) st.param[t][p] = default_kit[t][p];
    for (unsigned p = 0; p < VS_NMPARAM; ++p) st.mparam[p] = default_master[p];
    st.mute = 0; st.current = 0;
    load_demo();
}

void vs_engine_apply_all(void)
{
    for (unsigned t = 0; t < VS_TRACKS; ++t) track_dirty[t] = 1;
    master_dirty = 1;
}

void vs_engine_init(void)
{
    for (unsigned t = 0; t < VS_TRACKS; ++t) { voice[t].fade = 1.0f; voice[t].amp = 0; }
    vs_engine_load_defaults();
    vs_engine_apply_all();      /* coefficients and the sine table are built by the audio side */
}

void vs_flash_busy(int busy) { flash_busy = (uint8_t)(busy != 0); }
void vs_curve_request(int target) { curve_target = (int8_t)(target < 0 ? -1 : (target < VS_TRACKS ? target : 0)); }
unsigned vs_curve_read(int8_t out[64])
{
    for (unsigned i = 0; i < 64; ++i) out[i] = curve_buf[i];
    return curve_type;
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
    track_dirty[t] = 1;
}

void vs_mparam_set(unsigned p, int v)
{
    if (p >= VS_NMPARAM) return;
    if (p == VS_M_TEMPO) v = clampi(v, 40, 250);
    else if (p == VS_M_LENGTH || p == VS_M_PATTERN) return;   /* UI pseudo-params */
    else v = clampi(v, 0, 127);
    st.mparam[p] = (uint8_t)v;
    master_dirty = 1;
}

static void ring_push(struct vs_ring *r, unsigned t, unsigned v)
{
    uint8_t h = r->head, next = (uint8_t)((h + 1) & 63);
    if (next == r->tail) return;              /* full: drop */
    r->track[h] = (uint8_t)t; r->vel[h] = (uint8_t)v;
    __asm__ volatile("" ::: "memory");
    r->head = next;
}

void vs_trigger(unsigned t, unsigned v) { if (t < VS_TRACKS) ring_push(&ring_ui, t, v ? v : 1); }
void vs_trigger_midi(unsigned t, unsigned v) { if (t < VS_TRACKS) ring_push(&ring_midi, t, v ? v : 1); }
void vs_transport(int run) { run_request = run ? 1 : 0; }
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

void vs_scope_read(int8_t out[120])
{
    uint8_t w = scope_w;
    for (unsigned i = 0; i < 120; ++i) out[i] = scope[(uint8_t)(w - 120 + i)];
}

void vs_record_hit(unsigned t, unsigned accent)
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
VS_INLINE float white(void)
{
    uint32_t x = noise_state;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    noise_state = x;
    return (float)(int32_t)x * (1.0f / 2147483648.0f);
}

VS_INLINE void voice_trigger(unsigned t, unsigned vel, int accent_step)
{
    struct vs_voice *v = &voice[t];
    const struct vs_coef *c = &coef[t];
    float vn = (float)vel * (1.0f / 127.0f);
    v->gain = 1.0f - c->accent * (1.0f - vn);
    v->drive_boost = accent_step ? 1.0f + c->accent * 0.6f : 1.0f;
    v->car = 0; v->mod = 0;
    v->amp = 1.0f; v->penv = 1.0f; v->mod_env = 1.0f; v->nz_env = 1.0f;
    v->click = c->click; v->fade = 1.0f;
    v->fb1 = v->fb2 = 0;
    v->gate_left = c->gate;
    v->hold_left = c->hold;
    v->sub_ph = 0;
    v->pitch_mul = 1.0f;
    if (c->vary > 0) {
        float r1 = white(), r2 = white();
        v->pitch_mul = 1.0f + c->vary * 0.12f * r1;
        v->gain *= 1.0f - c->vary * 0.35f * vs_abs(r2);
    }
    if (c->choke) {
        for (unsigned o = 0; o < VS_TRACKS; ++o)
            if (o != t && coef[o].choke == c->choke) voice[o].fade = 0.995f;
    }
}

VS_INLINE void step_tick(void)
{
    struct vs_pattern *p;
    if (pattern_pending != 0xff && (tick & 15u) == 0) {
        st.current = pattern_pending; pattern_pending = 0xff;
    }
    p = &st.pattern[st.current];
    unsigned perf = perf_mask;
    if ((perf & VS_PERF_STUTTER) && !stutter_on) { stutter_on = 1; stutter_tick = tick; }
    if (!(perf & VS_PERF_STUTTER)) stutter_on = 0;
    uint32_t at = stutter_on ? stutter_tick : tick;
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
        if ((perf & VS_PERF_FILL) && n < 4) n = n * 2 > 4 ? 4 : n * 2;
        voice_trigger(t, vel, acc);
        struct vs_voice *v = &voice[t];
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
VS_INLINE void silence_all(void)
{
    for (unsigned t = 0; t < VS_TRACKS; ++t) {
        struct vs_voice *v = &voice[t];
        v->amp = v->nz_env = v->click = 0; v->ratchet_left = 0; v->hold_left = 0;
        v->ic1 = v->ic2 = 0; v->dc_x = v->dc_y = 0;
    }
    for (unsigned i = 0; i < DLY_SIZE; ++i) { dly_l[i] = 0; dly_r[i] = 0; }
    for (unsigned i = 0; i < CHO_SIZE; ++i) cho_buf[i] = 0;
    for (unsigned ch = 0; ch < 2; ++ch) {
        for (unsigned k = 0; k < 4; ++k) { comb_lp[ch][k] = 0; for (unsigned i = 0; i < 1356 + SPREAD; ++i) comb_buf[ch][k][i] = 0; }
        for (unsigned k = 0; k < 2; ++k) for (unsigned i = 0; i < 556 + SPREAD; ++i) ap_buf[ch][k][i] = 0;
    }
    dly_lp_l = dly_lp_r = 0; gate_env = 0; duck_env = 0;
    master_lp_l = master_lp_r = mdc_xl = mdc_yl = mdc_xr = mdc_yr = 0;
    stop_fading = 0; stop_gain = 1.0f;
}

VS_INLINE void drain_ring(struct vs_ring *r)
{
    if (r->tail != r->head && stop_fading) silence_all();   /* a pad hit ends the fade */
    while (r->tail != r->head) {
        uint8_t i = r->tail;
        unsigned t = r->track[i], vel = r->vel[i];
        voice_trigger(t, vel, vel >= 120);
        voice[t].ratchet_left = 0;
        r->tail = (uint8_t)((i + 1) & 63);
    }
}

/* Float setup for the audio side: sine table, dirty coefficients, display curve.
 * Called from vs_render only while Flash is idle. */
static VS_SETUP void audio_setup(void)
{
    if (!sin_ready) {
        for (unsigned i = 0; i <= SIN_SIZE; ++i)
            sin_lut[i] = vs_sin_init(2.0f * VS_PI * (float)i / (float)SIN_SIZE);
        sin_ready = 1;
    }
    for (unsigned t = 0; t < VS_TRACKS; ++t)
        if (track_dirty[t]) { track_dirty[t] = 0; recompute_track(t); }
    if (master_dirty) { master_dirty = 0; recompute_master(); }
    if (curve_target != -2 && (++curve_count & 7u) == 0) {
        int ct = curve_target;
        const struct vs_dirt *d = ct < 0 ? &m.d : &coef[ct].d;
        for (unsigned i = 0; i < 64; ++i) {
            float x = -1.0f + 2.0f * (float)i / 63.0f;
            float y = quantize(dirt_static(d, x, 1.0f), d->q);
            y = clampf(y, -1.2f, 1.2f);
            curve_buf[i] = (int8_t)(y * 100.0f);
        }
        curve_type = (uint8_t)d->type;
    }
}

VS_AUDIO_CODE void vs_render(int32_t *out, unsigned frames)
{
#if defined(VS_NO_AUDIO) && VS_NO_AUDIO
    /* Diagnostic build: silence, no floating point in the interrupt at all. */
    for (unsigned i = 0; i < 2 * frames; ++i) out[i] = 0;
    return;
#endif
    /* Float setup lives here, in the one context that uses the FPU. Skipped
     * while Flash is programmed: these helpers are not RAM-resident. */
    if (!flash_busy) audio_setup();
    if (!sin_ready) { for (unsigned i = 0; i < 2 * frames; ++i) out[i] = 0; return; }
    /* transport */
    int rq = run_request;
    if (rq >= 0) {
        run_request = -1;
        if (rq && !running) { running = 1; tick = 0; countdown = 0; }
        else if (!rq && running) { running = 0; stop_fading = 1; }
        else if (!rq) silence_all();   /* STOP while stopped: panic */
    }
    drain_ring(&ring_ui);
    drain_ring(&ring_midi);
    int blast = (perf_mask & VS_PERF_BLAST) != 0;
    float act_peak[VS_TRACKS] = {0};

    for (unsigned n = 0; n < frames; ++n) {
        if (running) {
            if (--countdown <= 0) {
                int odd = (int)(tick & 1u);
                float len = m.step_samples * (odd ? 1.0f - m.swing : 1.0f + m.swing);
                current_step_len = (int)len; if (current_step_len < 32) current_step_len = 32;
                countdown = current_step_len;
                step_tick();
                ++tick;
            }
        }
        float dry_l = 0, dry_r = 0, cho_in = 0, dly_in = 0, vrb_in = 0;
        for (unsigned t = 0; t < VS_TRACKS; ++t) {
            struct vs_voice *v = &voice[t];
            const struct vs_coef *c = &coef[t];
            if (v->ratchet_left > 0 && --v->ratchet_count <= 0) {
                voice_trigger(t, (unsigned)v->ratchet_vel, 0);
                --v->ratchet_left; v->ratchet_count = v->ratchet_every;
            }
            if (v->amp < 0.0001f && v->nz_env < 0.0001f && v->click < 0.0001f) {
                v->amp = v->nz_env = v->click = 0; continue;
            }
            /* pitch */
            float pe = v->penv;
            pe += c->snap * (pe * pe * pe - pe);          /* SNAP: faster initial drop */
            float inc = c->freq_inc * v->pitch_mul * (1.0f + c->pamt * pe);
            if (v->gate_left > 0 && --v->gate_left == 0) v->fade = 0.995f;
            v->penv *= c->pmul;
            /* modulator with feedback */
            float fb = (v->fb1 + v->fb2) * 0.5f * c->fdbk;
            uint32_t mph = v->mod + (uint32_t)(int32_t)(fb * 683565275.6f); /* rad -> 2^32/2pi */
            float mo = lut_sin(mph);
            v->fb2 = v->fb1; v->fb1 = mo;
            v->mod += (uint32_t)(inc * c->ratio);
            float pm = mo * c->index * v->mod_env;
            v->mod_env *= c->fmmul;
            float car = lut_sin(v->car + (uint32_t)(int32_t)(pm * 683565275.6f));
            v->car += (uint32_t)inc;
            /* noise */
            float w = white(), src = w;
            if (c->nz_type == VS_N_METAL) {
                int sum = 0;
                for (unsigned k = 0; k < 6; ++k) {
                    v->metal[k] += (uint32_t)(c->metal_inc[k] * v->pitch_mul);
                    sum += (v->metal[k] >> 31) ? 1 : -1;
                }
                src = (float)sum * (1.0f / 6.0f);
            } else if (c->nz_type == VS_N_RING) src = w * car * 1.5f;
            v->nz_lp += (src - v->nz_lp) * c->nz_a;
            float nz = c->nz_hp ? (src - v->nz_lp) : v->nz_lp;
            float x = car * v->amp + nz * c->noise * v->nz_env + w * v->click;
            if (c->sub > 0) {
                v->sub_ph += (uint32_t)(inc * 0.5f);
                x += lut_sin(v->sub_ph) * c->sub * v->amp;
            }
            if (v->hold_left > 0) { --v->hold_left; v->amp *= v->fade; }   /* HOLD: sustain */
            else v->amp *= c->amul * v->fade;
            v->nz_env *= c->nzmul * v->fade;
            v->click *= c->cmul;
            /* dirt: shaper, then bits/rate */
            x = dirt_static(&c->d, x, v->drive_boost * (blast ? 3.0f : 1.0f));
            if (c->d.hold > 1 || c->d.q > 0) {
                if (--v->crush_n <= 0) { v->crush_n = c->d.hold; v->crush_v = quantize(x, c->d.q); }
                x = v->crush_v;
            }
            {   /* TONE + RES */
                float v3 = x - v->ic2;
                float v1 = c->svf_a1 * v->ic1 + c->svf_a2 * v3;
                float v2 = v->ic2 + c->svf_a2 * v->ic1 + c->svf_a3 * v3;
                v->ic1 = 2.0f * v1 - v->ic1;
                v->ic2 = 2.0f * v2 - v->ic2;
                x = v2;
            }
            /* DC blocker (rectifiers and fuzz leave offset) */
            float y = x - v->dc_x + 0.999f * v->dc_y;
            v->dc_x = x; v->dc_y = y; x = y;
            float g = c->level * v->gain * 0.42f * (1.0f + c->punch * v->penv);
            if (t != 0) g *= 1.0f - c->duck * duck_env;
            x *= g;
            dry_l += x * c->pan_l; dry_r += x * c->pan_r;
            cho_in += x * c->cho; dly_in += x * c->dly; vrb_in += x * c->vrb;
            float a = v->amp > v->nz_env ? v->amp : v->nz_env;
            if (a > act_peak[t]) act_peak[t] = a;
            if (t == 0) {
                if (v->amp > duck_env) duck_env = v->amp; else duck_env *= 0.9997f;
            }
        }
        if (voice[0].amp <= 0) duck_env *= 0.9997f;

        /* chorus: two modulated taps */
        cho_buf[cho_w] = (int16_t)(clampf(cho_in, -1.9f, 1.9f) * 16384.0f);
        cho_lfo += (uint32_t)m.ch_rate;
        float cl, cr;
        {
            float d1 = 220.0f + m.ch_depth * (0.5f + 0.5f * lut_sin(cho_lfo));
            float d2 = 220.0f + m.ch_depth * (0.5f + 0.5f * lut_sin(cho_lfo + (uint32_t)m.ch_width));
            float r1 = (float)cho_w - d1 + (float)CHO_SIZE, r2 = (float)cho_w - d2 + (float)CHO_SIZE;
            unsigned i1 = (unsigned)r1, i2 = (unsigned)r2;
            float f1 = r1 - (float)i1, f2 = r2 - (float)i2;
            const float k = 1.0f / 16384.0f;
            float a1 = cho_buf[i1 & (CHO_SIZE - 1)] * k, b1 = cho_buf[(i1 + 1) & (CHO_SIZE - 1)] * k;
            float a2 = cho_buf[i2 & (CHO_SIZE - 1)] * k, b2 = cho_buf[(i2 + 1) & (CHO_SIZE - 1)] * k;
            cl = (a1 + (b1 - a1) * f1) * m.ch_ret;
            cr = (a2 + (b2 - a2) * f2) * m.ch_ret;
        }
        cho_w = (cho_w + 1) & (CHO_SIZE - 1);

        /* ping-pong delay with dirty feedback */
        float dl, dr;
        {
            dly_cur += (m.dl_target - dly_cur) * 0.0004f;
            float rp = (float)dly_w - dly_cur + (float)DLY_SIZE;
            unsigned i = (unsigned)rp; float f = rp - (float)i;
            float l0 = dly_dec(dly_l[i & (DLY_SIZE - 1)]), l1 = dly_dec(dly_l[(i + 1) & (DLY_SIZE - 1)]);
            float r0 = dly_dec(dly_r[i & (DLY_SIZE - 1)]), r1 = dly_dec(dly_r[(i + 1) & (DLY_SIZE - 1)]);
            dl = l0 + (l1 - l0) * f;
            dr = r0 + (r1 - r0) * f;
            dly_lp_l += (dr - dly_lp_l) * m.dl_tone_a;
            dly_lp_r += (dl - dly_lp_r) * m.dl_tone_a;
            float wl = soft((dly_in + dly_lp_l * m.dl_fdbk) * m.dl_dirt) / (m.dl_dirt > 2.0f ? 1.2f : 1.0f);
            float wr = soft((dly_lp_r * m.dl_fdbk) * m.dl_dirt) / (m.dl_dirt > 2.0f ? 1.2f : 1.0f);
            dly_l[dly_w] = dly_enc(wl);
            dly_r[dly_w] = dly_enc(wr);
            dly_w = (dly_w + 1) & (DLY_SIZE - 1);
        }

        /* reverb (comb + allpass network) with optional gate */
        float rl = 0, rr = 0;
        {
            float in = vrb_in * 0.12f;
            for (unsigned ch = 0; ch < 2; ++ch) {
                float acc = 0;
                for (unsigned k = 0; k < 4; ++k) {
                    unsigned len = comb_len[k] + (ch ? SPREAD : 0);
                    int16_t *b = comb_buf[ch][k];
                    unsigned i = comb_i[ch][k];
                    float o = (float)b[i] * (1.0f / 8192.0f);
                    comb_lp[ch][k] = o + (comb_lp[ch][k] - o) * m.rv_damp;
                    b[i] = (int16_t)(clampf(in + comb_lp[ch][k] * m.rv_fb, -3.99f, 3.99f) * 8192.0f);
                    comb_i[ch][k] = (i + 1 >= len) ? 0 : i + 1;
                    acc += o;
                }
                for (unsigned k = 0; k < 2; ++k) {
                    unsigned len = ap_len[k] + (ch ? SPREAD : 0);
                    int16_t *b = ap_buf[ch][k];
                    unsigned i = ap_i[ch][k];
                    float o = (float)b[i] * (1.0f / 8192.0f);
                    b[i] = (int16_t)(clampf(acc + o * 0.5f, -3.99f, 3.99f) * 8192.0f);
                    acc = o - acc;
                    ap_i[ch][k] = (i + 1 >= len) ? 0 : i + 1;
                }
                if (ch) rr = acc; else rl = acc;
            }
            if (m.rv_gate_hold) {
                float a = vs_abs(vrb_in);
                gate_env = a > gate_env ? a : gate_env * 0.999f;
                if (gate_env > 0.02f) gate_timer = m.rv_gate_hold;
                else if (gate_timer > 0) --gate_timer;
                float target = gate_timer > 0 ? 1.0f : 0.0f;
                gate_gain += (target - gate_gain) * (target > gate_gain ? 0.05f : 0.004f);
            } else gate_gain = 1.0f;
            rl *= m.rv_ret * gate_gain; rr *= m.rv_ret * gate_gain;
        }

        /* master bus */
        float L = dry_l + cl + dl * 0.8f + rl;
        float R = dry_r + cr + dr * 0.8f + rr;
        float boost = blast ? 4.0f : 1.0f;
        L = dirt_static(&m.d, L, boost);
        R = dirt_static(&m.d, R, boost);
        if (m.d.q > 0) { L = quantize(L, m.d.q); R = quantize(R, m.d.q); }
        master_lp_l += (L - master_lp_l) * m.tone_a;
        master_lp_r += (R - master_lp_r) * m.tone_a;
        L = master_lp_l; R = master_lp_r;
        float yl = L - mdc_xl + 0.9995f * mdc_yl; mdc_xl = L; mdc_yl = yl;
        float yr = R - mdc_xr + 0.9995f * mdc_yr; mdc_xr = R; mdc_yr = yr;
        L = soft(yl * m.out); R = soft(yr * m.out);
        out[2 * n]     = (int32_t)(L * 8200000.0f);
        out[2 * n + 1] = (int32_t)(R * 8200000.0f);

        if (stop_fading) {
            stop_gain *= 0.9985f;
            L *= stop_gain; R *= stop_gain;
            if (stop_gain < 0.0005f) silence_all();
        }
        float pk = vs_abs(L) > vs_abs(R) ? vs_abs(L) : vs_abs(R);
        peak_hold = pk > peak_hold ? pk : peak_hold * 0.9999f;
        if (++scope_div >= 6) {
            scope_div = 0;
            scope[scope_w] = (int8_t)(L * 120.0f);
            scope_w = (uint8_t)(scope_w + 1);
        }
    }
    for (unsigned t = 0; t < VS_TRACKS; ++t) {
        float a = act_peak[t] * 255.0f; activity[t] = (uint8_t)(a > 255 ? 255 : a);
    }
    peak_view = (uint8_t)(peak_hold * 255.0f > 255 ? 255 : peak_hold * 255.0f);
}

/* ------------------------------------------------------------------ */
/* Text                                                                */
/* ------------------------------------------------------------------ */
static void put_int(char *o, int v)
{
    char tmp[8]; int n = 0, neg = v < 0; unsigned u = (unsigned)(neg ? -v : v);
    do { tmp[n++] = (char)('0' + u % 10); u /= 10; } while (u && n < 6);
    int k = 0; if (neg) o[k++] = '-';
    while (n) o[k++] = tmp[--n];
    o[k] = 0;
}
static void put_str(char *o, const char *s) { int i = 0; while (s[i] && i < 7) { o[i] = s[i]; ++i; } o[i] = 0; }
static void put_suffix(char *o, int v, const char *suf)
{
    put_int(o, v); int i = 0; while (o[i]) ++i;
    for (int k = 0; suf[k] && i < 7; ++k) o[i++] = suf[k];
    o[i] = 0;
}
static void put_ms(char *o, int ms)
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


void vs_param_format(unsigned t, unsigned p, char out[8])
{
    int v = st.param[t][p];
    switch (p) {
    case VS_TUNE: put_suffix(out, disp_tune_hz[v], "HZ"); break;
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

void vs_mparam_format(unsigned p, char out[8])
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
uint32_t vs_crc32(const void *data, size_t bytes)
{
    const uint8_t *p = (const uint8_t *)data; uint32_t c = 0xffffffffu;
    while (bytes--) {
        c ^= *p++;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320u & (0u - (c & 1u)));
    }
    return ~c;
}

int vs_state_valid(const struct vs_state *s)
{
    for (unsigned t = 0; t < VS_TRACKS; ++t)
        for (unsigned p = 0; p < VS_NPARAM; ++p) if (s->param[t][p] > 127) return 0;
    for (unsigned p = 0; p < VS_NMPARAM; ++p) {
        if (p == VS_M_TEMPO) { if (s->mparam[p] < 40 || s->mparam[p] > 250) return 0; }
        else if (s->mparam[p] > 127) return 0;
    }
    if (s->current >= VS_PATTERNS) return 0;
    for (unsigned i = 0; i < VS_PATTERNS; ++i)
        for (unsigned t = 0; t < VS_TRACKS; ++t)
            if (s->pattern[i].length[t] < 1 || s->pattern[i].length[t] > VS_MAX_STEPS) return 0;
    return 1;
}
