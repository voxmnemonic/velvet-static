/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Velvet Static: FM industrial drum engine for the M-VAVE FM-1.
 * Portable C (no libc math): builds for the FM-1, the host test harness
 * and the WebAssembly preview. */
#ifndef VS_ENGINE_H
#define VS_ENGINE_H
#include <stdint.h>
#include <stddef.h>

/* On the FM-1 the render path and everything it touches must live in RAM:
 * the audio interrupt keeps running while Flash is being programmed. */
#if defined(__GCC_PI32V2__)
#include "fm1.h"
#define VS_AUDIO_CODE FM1_AUDIO_CODE
#define VS_AUDIO_DATA FM1_AUDIO_DATA
#endif
#ifndef VS_AUDIO_CODE
#define VS_AUDIO_CODE
#endif
#ifndef VS_AUDIO_DATA
#define VS_AUDIO_DATA
#endif

#define VS_SR          44100
#define VS_TRACKS      8
#define VS_MAX_STEPS   64
#define VS_PATTERNS    16

/* ---- Per-track sound parameters (all stored as 0..127), 9 pages of 4 ---- */
enum vs_param {
    /* BODY  */ VS_TUNE, VS_DECAY, VS_PAMT, VS_PDEC,
    /* SHAPE */ VS_HOLD, VS_SUB, VS_SNAP, VS_RES,
    /* FM    */ VS_RATIO, VS_INDEX, VS_FMDEC, VS_FDBK,
    /* NOISE */ VS_NOISE, VS_NZTYPE, VS_NZDEC, VS_NZTONE,
    /* HIT   */ VS_CLICK, VS_PUNCH, VS_ACCENT, VS_VARY,
    /* DIRT  */ VS_DRIVE, VS_DTYPE, VS_SHAPE, VS_BIAS,
    /* GRIT  */ VS_BITS, VS_RATE, VS_TONE, VS_MIX,
    /* SEND  */ VS_CHO, VS_DLY, VS_VRB, VS_DUCK,
    /* OUT   */ VS_LEVEL, VS_PAN, VS_CHOKE, VS_GATE,
    VS_NPARAM
};

/* ---- Master / FX parameters (0..127), 6 pages of 4 ---- */
enum vs_mparam {
    /* CHORUS */ VS_M_CHRATE, VS_M_CHDEPTH, VS_M_CHWIDTH, VS_M_CHRET,
    /* DELAY  */ VS_M_DLTIME, VS_M_DLFDBK, VS_M_DLTONE, VS_M_DLDIRT,
    /* REVERB */ VS_M_RVSIZE, VS_M_RVDAMP, VS_M_RVGATE, VS_M_RVRET,
    /* M.DIRT */ VS_M_DRIVE, VS_M_DTYPE, VS_M_SHAPE, VS_M_BIAS,
    /* OUTPUT */ VS_M_BITS, VS_M_TONE, VS_M_MIX, VS_M_OUT,
    /* GLOBAL */ VS_M_TEMPO, VS_M_SWING, VS_M_LENGTH, VS_M_PATTERN,
    VS_NMPARAM
};

enum vs_dist { VS_D_SOFT, VS_D_HARD, VS_D_FOLD, VS_D_RECT, VS_D_FUZZ, VS_D_RASP, VS_NDIST };
enum vs_noise { VS_N_WHITE, VS_N_METAL, VS_N_RING, VS_NNOISE };

/* Step flags */
#define VS_STEP_ON      0x01u
#define VS_STEP_ACCENT  0x02u
#define VS_STEP_RATCHET 0x0cu   /* (flags>>2)&3 -> 1..4 hits */
#define VS_STEP_NOTE    0xf0u   /* flags>>4: scale degree 0..15 above TUNE (minor) */

/* A parameter lock: one sound parameter of one track, set for one step.
 * step 0xff = unused. Each pattern has a pool of VS_LOCKS. */
#define VS_LOCKS 16
struct vs_lock { uint8_t step, track, param, value; };

/* Song: a list of patterns, each played for a number of 16-step bars. */
#define VS_SONG_LEN 64
struct vs_song_step { uint8_t pattern, bars; };   /* pattern 0..15, bars 1..64 */

struct vs_pattern {
    uint8_t steps[VS_TRACKS][VS_MAX_STEPS];
    uint8_t length[VS_TRACKS];     /* 1..64 */
};

/* Persistent state: everything a save writes. */
struct vs_state {
    uint8_t param[VS_TRACKS][VS_NPARAM];
    uint8_t mparam[VS_NMPARAM];
    uint8_t mute;                  /* bit per track */
    uint8_t current;               /* pattern index */
    struct vs_pattern pattern[VS_PATTERNS];
    char name[12];                 /* project name, A-Z 0-9 space - # (no terminator) */
    uint8_t slot;                  /* project slot it was last saved to/loaded from, 0xff none */
    uint8_t bass[VS_TRACKS];       /* low-end boost per track, 0..127 (added in v5) */
    uint8_t fx_on;                 /* bit per track: its sends reach the FX (added in v6) */
    struct vs_lock lock[VS_PATTERNS][VS_LOCKS];   /* parameter locks (added in v7) */
    struct vs_song_step song[VS_SONG_LEN];        /* song (added in v8: keep last) */
    uint8_t song_len, song_on, song_stop;          /* entries; song mode; stop at the end (else loop) */
};
/* Older saves are this struct cut short: v7 has no song, v6 no locks, v5 no fx_on, v4 no bass[]. */
#define VS_STATE_V7_BYTES (sizeof(struct vs_state) - sizeof(struct vs_song_step) * VS_SONG_LEN - 3)
#define VS_STATE_V6_BYTES (VS_STATE_V7_BYTES - sizeof(struct vs_lock) * VS_PATTERNS * VS_LOCKS)
#define VS_STATE_V5_BYTES (VS_STATE_V6_BYTES - 1)
#define VS_STATE_V4_BYTES (VS_STATE_V5_BYTES - VS_TRACKS)
#define VS_SLOTS 16
#define VS_NAME_LEN 12

/* Performance macros, held from the panel. */
enum { VS_PERF_FILL = 1, VS_PERF_STUTTER = 2, VS_PERF_BLAST = 4, VS_PERF_GLITCH = 8 };

/* --- Lifecycle --- */
void vs_engine_init(void);                         /* defaults + demo kit */
struct vs_state *vs_state(void);
void vs_engine_load_defaults(void);
void vs_engine_apply_all(void);                    /* after loading a state */

/* --- Control-context edits (UI / MIDI task) --- */
void vs_param_set(unsigned track, unsigned p, int value);
void vs_bass_set(unsigned track, int value);
void vs_fx_route(unsigned track, int on);       /* the track's sends reach the FX or not */
/* Parameter locks (control context). get: the value or -1. set: 0, or -1 when the
 * pattern's pool is full. clear: step 0xff = every step; returns how many went. */
int vs_lock_get(unsigned pattern, unsigned step, unsigned track, unsigned param);
int vs_lock_set(unsigned pattern, unsigned step, unsigned track, unsigned param, int value);
unsigned vs_lock_clear(unsigned pattern, unsigned step, unsigned track);
unsigned vs_lock_count(unsigned pattern);
/* Call often from the control loop: readies the sound for the next locked steps. */
void vs_locks_prepare(void);
/* Song mode: PLAY starts at entry `from`; status gives the entry and bar playing
 * (entry 0xff when the song is not running). */
void vs_song_from(unsigned entry);
void vs_song_status(unsigned *entry, unsigned *bar);
void vs_value_format(unsigned track, unsigned p, int value, char out[8]);   /* 0..127: 0 = flat, 127 = about +12 dB below 120 Hz */
void vs_mparam_set(unsigned p, int value);
void vs_trigger(unsigned track, unsigned velocity);   /* panel task, queued, 1..127 */
void vs_trigger_midi(unsigned track, unsigned velocity); /* MIDI task, separate queue */
void vs_trigger_note(unsigned track, unsigned velocity, unsigned note);  /* panel task, note 0..15 */
void vs_note_name(unsigned track, unsigned note, char out[5]);   /* e.g. "F#3" for a step note */
void vs_transport(int run);                        /* 1 start, 0 stop */
int  vs_running(void);
void vs_perf(unsigned mask);
void vs_pattern_select(unsigned index);            /* queued to bar end if running */
unsigned vs_pattern_pending(void);                 /* 0xff when none */
void vs_record_hit(unsigned track, unsigned accent); /* quantized live record */

/* --- Read-back for the UI --- */
unsigned vs_track_position(unsigned track);        /* current step index */
unsigned vs_track_activity(unsigned track);        /* 0..255 envelope for meters */
void vs_scope_read(int8_t out[120]);               /* recent master output */
unsigned vs_output_peak(void);                     /* 0..255 */

/* --- Audio context --- */
VS_AUDIO_CODE void vs_render(int32_t *out_q23, unsigned frames); /* interleaved L/R */

/* --- Text helpers for the UI --- */
const char *vs_param_name(unsigned p);
const char *vs_mparam_name(unsigned p);
void vs_param_format(unsigned track, unsigned p, char out[8]);
void vs_mparam_format(unsigned p, char out[8]);
const char *vs_track_name(unsigned track);
const char *vs_dist_name(unsigned type);
unsigned vs_dist_type(int track);                  /* -1 = master */
/* Transfer curve of a dirt stage for display (-1 = master). The audio side
 * computes it, so the panel task needs no floating point. read returns the
 * type; out[] holds 64 points, -120..120 (100 = full scale). */
void vs_curve_request(int track);
unsigned vs_curve_read(int8_t out[64]);
/* Raised around Flash erase/write: the audio side then skips non-RAM setup. */
void vs_flash_busy(int busy);

/* --- Persistence helpers --- */
uint32_t vs_crc32(const void *data, size_t bytes);
int vs_state_valid(const struct vs_state *s);

#endif
