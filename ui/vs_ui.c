/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Velvet Static: panel logic and screens.
 * Look: oxblood velvet curtains, scanlines and static, bone-white type. */
#include "vs_ui.h"
#include "vs_gfx.h"
#include "../engine/vs_engine.h"

enum { VIEW_BOOT, VIEW_SEQ, VIEW_SOUND, VIEW_FX, VIEW_GLO, VIEW_FILE, VIEW_USHER, VIEW_BASS, VIEW_MIX, VIEW_SENDS, VIEW_SONG };

static const uint8_t white_keys[16] = { 0,2,4,6,7,9,11,12,14,16,18,19,21,23,24,26 };
static const uint8_t black_keys[11] = { 1,3,5,8,10,13,15,17,20,22,25 };
#define N_SOUND 9
#define N_FX 5
static const char *const sound_pages[N_SOUND] = { "BODY", "SHAPE", "FM", "NOISE", "HIT", "DIRT", "GRIT", "SEND", "OUT" };
static const char *const fx_pages[N_FX] = { "CHORUS", "DELAY", "REVERB", "M.DIRT", "OUTPUT" };

/* The Magic Maker's lines: all original. Up to three lines of 23 characters. */
static const char *const usher_lines[] = {
    "THE KICK REMEMBERS\nWHAT THE SNARE FORGOT.",
    "EVERY LOOP IS A DOOR.\nSOME OPEN INWARD.",
    "STATIC IS APPLAUSE\nFROM VERY FAR AWAY.",
    "THE METRONOME NEVER\nSLEEPS. NOR WILL YOU.",
    "I HEARD YOUR HATS\nFROM THE OTHER SIDE\nOF THE CURTAIN.",
    "DISTORTION IS HONESTY,\nTURNED UP.",
    "COUNT TO THIRTY-FOUR.\nTHEN COUNT AGAIN.",
    "THE MACHINE DREAMS\nIN SQUARE WAVES.",
    "SOMETHING IN THE\nREVERB IS LISTENING.",
    "THE FEEDBACK IS HUNGRY.\nDO NOT FEED IT.",
    "VELVET HIDES\nTHE WIRING.",
    "THE BASS ALREADY\nKNOWS HOW THIS ENDS.",
    "TURN IT UP UNTIL\nTHE ROOM ANSWERS.",
    "SWING IS A RUMOR THE\nGRID TELLS ABOUT\nITSELF.",
    "EVERY REST IS A HIT\nWAITING ITS TURN.",
    "THE SIXTEENTH STEP\nIS WHERE THEY KEEP\nTHE SECRETS.",
    "FOLD IT AGAIN.\nIT LIKES THAT.",
    "BITS FALL OFF THE\nSOUND LIKE OLD PAINT.",
    "THE SNARE HAS A\nSECOND SHADOW.",
    "KEEP TIME.\nTIME WILL NOT\nKEEP YOU.",
    "ALL GRIDS LEAD\nBACK HERE.",
    "THE TOM IS LATE\nON PURPOSE.",
};
#define N_LINES ((int)(sizeof usher_lines / sizeof usher_lines[0]))

static struct {
    int view, sound_page, fx_page, step_page, track, live;
    uint32_t prev_keys, prev_buttons;
    int knob_last, knob_init;
    char notice[32]; uint32_t notice_until;
    uint32_t boot_start, frame;
    struct vs_ui_hooks hooks;
    /* home-screen flavor */
    const char *line; uint32_t line_at; int line_next;
    uint32_t saved_at, loaded_at, stopped_at, seam_until, moth_at;
    unsigned perf; int was_running, ever_played;
    /* FILES page */
    int file_cur, name_pos;
    int confirm_key; uint32_t confirm_until;           /* armed double-press action */
    char slot_name[VS_SLOTS][13]; uint8_t slot_used[VS_SLOTS], slots_known;
    /* Usher scene */
    uint8_t scene_fire_ready; uint32_t fire_at;
    /* SCL / ARP: a tap opens BASS / MIXER, held with a step key they edit */
    uint32_t scl_at, arp_at; uint8_t scl_used, arp_used;
    /* a held step key: K1-K4 set its note; released untouched, an on step turns off */
    int hold_key, hold_step, hold_track; uint8_t hold_was_on, hold_edit;
    /* LFO: a tap opens SENDS; held on its own, Possession (a glitching 1/16 beat repeat) */
    uint32_t lfo_at; uint8_t lfo_used, possessed;
    /* the man in the well keeps his own clock, which runs only while the pattern plays */
    uint32_t well_t, well_last; uint8_t well_verse;
    int song_cur, song_top; uint8_t song_from;        /* SONG page: cursor, scroll, start entry */
} ui;

/* Boot fire: third-resolution heat field (3x3 screen pixels per cell), 0..15 */
#define FIRE_W 80
#define FIRE_H 80
#define FIRE_S 3
#define fire vs_scratch      /* shared scratch: only the boot uses it */
_Static_assert(FIRE_W * FIRE_H <= VS_SCRATCH_BYTES, "fire grid exceeds scratch");
static uint32_t fire_step_at; static uint8_t fire_ready;

/* ------------------------------------------------------------------ */
static void scopy(char *d, const char *s, int max) { int i = 0; while (s[i] && i < max - 1) { d[i] = s[i]; ++i; } d[i] = 0; }
static int slen(const char *s) { int n = 0; while (s[n]) ++n; return n; }
static void sint(char *o, int v, int width)
{
    char t[12]; int n = 0; unsigned u = (unsigned)(v < 0 ? -v : v);
    do { t[n++] = (char)('0' + u % 10); u /= 10; } while (u);
    while (n < width) t[n++] = '0';
    int k = 0; if (v < 0) o[k++] = '-';
    while (n) o[k++] = t[--n];
    o[k] = 0;
}
static void scat(char *d, const char *s, int max) { int n = slen(d); scopy(d + n, s, max - n); }

void vs_ui_notice(const char *text, uint32_t now, uint32_t ms)
{
    scopy(ui.notice, text, sizeof ui.notice);
    ui.notice_until = now + ms;
}

void vs_ui_init(const struct vs_ui_hooks *hooks)
{
    ui.confirm_key = -1; ui.hold_key = -1;
    ui.well_t = 19000u; ui.well_verse = 6;          /* first verse comes up a few seconds after PLAY */
    ui.view = VIEW_BOOT;
    ui.track = 0;
    if (hooks) ui.hooks = *hooks;
    ui.boot_start = 0xffffffffu;
}

static struct vs_pattern *pat(void) { struct vs_state *s = vs_state(); return &s->pattern[s->current]; }
static int track_len(int t) { int l = pat()->length[t]; return l ? l : 16; }

/* Stepped parameters move one option per detent. */
static int param_step(int p)
{
    switch (p) {
    case VS_DTYPE: return 22;
    case VS_RATIO: return 8;
    case VS_CHOKE: return 32;
    case VS_NZTYPE: return 43;
    default: return 1;
    }
}
static int mparam_step(int p)
{
    switch (p) {
    case VS_M_DTYPE: return 22;
    case VS_M_DLTIME: return 11;
    default: return 1;
    }
}
static int snap(int v, int step) { return step > 1 ? (v / step) * step + step / 2 : v; }

/* GLO page and SEQ-page knobs: TEMPO, SWING, LENGTH, PATTERN */
static void glo_edit(int k, int d, uint32_t now)
{
    struct vs_state *s = vs_state();
    char b[24];
    switch (k) {
    case 0: vs_mparam_set(VS_M_TEMPO, s->mparam[VS_M_TEMPO] + d); break;
    case 1: vs_mparam_set(VS_M_SWING, s->mparam[VS_M_SWING] + d); break;
    case 2: {
        int l = track_len(ui.track) + d; if (l < 1) l = 1; if (l > VS_MAX_STEPS) l = VS_MAX_STEPS;
        pat()->length[ui.track] = (uint8_t)l;
        break;
    }
    case 3: {
        int target = (vs_pattern_pending() != 0xff ? (int)vs_pattern_pending() : s->current) + (d > 0 ? 1 : -1);
        if (target < 0) target = 0;
        if (target >= VS_PATTERNS) target = VS_PATTERNS - 1;
        vs_pattern_select((unsigned)target);
        scopy(b, vs_running() ? "QUEUED PATTERN " : "PATTERN ", sizeof b);
        char n[4]; sint(n, target + 1, 2); scat(b, n, sizeof b);
        vs_ui_notice(b, now, 900);
        break;
    }
    }
}

static void step_press(int i, uint32_t held, uint32_t now)
{
    struct vs_pattern *p = pat();
    int t = ui.track, s = ui.step_page * 16 + i;
    if (held & (1u << VS_B_EDIT)) {           /* EDIT + key: clear the step's locks */
        unsigned n = vs_lock_clear(vs_state()->current, (unsigned)s, (unsigned)t);
        vs_ui_notice(n ? "LOCKS CLEARED" : "NO LOCKS ON STEP", now, 900);
        return;
    }
    if (held & (1u << VS_B_HOME)) {           /* HOME + key: pattern */
        vs_pattern_select((unsigned)i);
        char b[24]; scopy(b, vs_running() ? "QUEUED PATTERN " : "PATTERN ", sizeof b);
        char n[4]; sint(n, i + 1, 2); scat(b, n, sizeof b);
        vs_ui_notice(b, now, 900);
        return;
    }
    if (held & (1u << VS_B_SCL)) {            /* SCL + key: length */
        ui.scl_used = 1;
        p->length[t] = (uint8_t)(s + 1);
        char b[24]; scopy(b, "LENGTH ", sizeof b); char n[4]; sint(n, s + 1, 1); scat(b, n, sizeof b);
        vs_ui_notice(b, now, 900);
        return;
    }
    if (s >= track_len(t)) { vs_ui_notice("PAST TRACK LENGTH", now, 900); return; }
    uint8_t v = p->steps[t][s];
    if (held & (1u << VS_B_LFO)) {            /* LFO + key: accent */
        ui.lfo_used = 1;
        v = (uint8_t)((v & VS_STEP_ACCENT) ? (v & ~VS_STEP_ACCENT) : (v | VS_STEP_ACCENT | VS_STEP_ON));
    } else if (held & (1u << VS_B_ARP)) {     /* ARP + key: ratchet 1..4 */
        ui.arp_used = 1;
        unsigned r = ((v >> 2) & 3u) + 1u; if (!(v & VS_STEP_ON)) r = 0;
        v = (uint8_t)((v & ~VS_STEP_RATCHET) | VS_STEP_ON | ((r & 3u) << 2));
        char b[16]; scopy(b, "RATCHET X", sizeof b); char n[3]; sint(n, (int)(r & 3u) + 1, 1); scat(b, n, sizeof b);
        vs_ui_notice(b, now, 700);
    } else {                                  /* plain: on now; off on release unless a note was set */
        ui.hold_key = i; ui.hold_step = s; ui.hold_track = t;
        ui.hold_was_on = (uint8_t)(v & VS_STEP_ON); ui.hold_edit = 0;
        v = (uint8_t)(v | VS_STEP_ON);
    }
    p->steps[t][s] = v;
}

/* ---------------- Possession (LFO held alone) ---------------- */
static void possess(int on, uint32_t now)
{
    if (on && !ui.possessed) vs_ui_notice("POSSESSED", now, 60000);
    else if (!on && ui.possessed) vs_ui_notice("", now, 0);
    ui.possessed = (uint8_t)on;
}

/* ---------------- SONG page ---------------- */
static void song_action(int key, uint32_t now)
{
    struct vs_state *s = vs_state();
    int c = ui.song_cur;
    if (key == 0) {                                   /* ADD: a copy of this entry after it */
        if (s->song_len >= VS_SONG_LEN) { vs_ui_notice("SONG FULL (64)", now, 1000); return; }
        struct vs_song_step e;
        if (s->song_len) e = s->song[c];
        else {                                         /* the first: this pattern, its longest track */
            int bars = 1;
            for (int t = 0; t < VS_TRACKS; ++t) { int b = (track_len(t) + 15) / 16; if (b > bars) bars = b; }
            e.pattern = s->current; e.bars = (uint8_t)bars;
        }
        int at = s->song_len ? c + 1 : 0;
        for (int i = s->song_len; i > at; --i) s->song[i] = s->song[i - 1];
        s->song[at] = e; ++s->song_len; ui.song_cur = at;
        vs_ui_notice("ADDED", now, 700);
    } else if (key == 1) {                            /* DELETE this entry */
        if (!s->song_len) return;
        for (int i = c; i + 1 < s->song_len; ++i) s->song[i] = s->song[i + 1];
        --s->song_len;
        if (ui.song_cur >= s->song_len && ui.song_cur) --ui.song_cur;
        vs_ui_notice("REMOVED", now, 700);
    } else if (key == 2) {                            /* SONG MODE on / off */
        s->song_on = !s->song_on;
        vs_ui_notice(s->song_on ? "SONG MODE ON" : "SONG MODE OFF", now, 1000);
    } else {                                          /* PLAY starts here */
        ui.song_from = (uint8_t)c; vs_song_from((unsigned)c);
        char b[24], n[4]; scopy(b, "PLAY STARTS AT ", sizeof b); sint(n, c + 1, 2); scat(b, n, sizeof b);
        vs_ui_notice(b, now, 1000);
    }
}

/* ---------------- FILES page ---------------- */
static const char name_chars[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-#";

static void files_refresh(void)
{
    for (unsigned i = 0; i < VS_SLOTS; ++i) {
        ui.slot_used[i] = 0; ui.slot_name[i][0] = 0;
        if (ui.hooks.slot_info) ui.slot_used[i] = (uint8_t)(ui.hooks.slot_info(i, ui.slot_name[i]) == 1);
    }
    ui.slots_known = 1;
}

static void name_char(int d)
{
    struct vs_state *s = vs_state();
    int n = (int)sizeof name_chars - 1, k = 0;
    while (k < n && name_chars[k] != s->name[ui.name_pos]) ++k;
    if (k >= n) k = 0;
    k = (k + d + n) % n;
    s->name[ui.name_pos] = name_chars[k];
}

static void slot_label(char *b, int slot, int bmax)
{
    char n[4]; sint(n, slot + 1, 2);
    scopy(b, "SLOT ", bmax); scat(b, n, bmax);
}

/* Double-press confirm: returns 1 when this press completes an armed action. */
static int confirmed(int key, uint32_t now, const char *ask)
{
    if (ui.confirm_key == key && (int32_t)(ui.confirm_until - now) > 0) { ui.confirm_key = -1; return 1; }
    ui.confirm_key = key; ui.confirm_until = now + 2500u;
    vs_ui_notice(ask, now, 2500);
    return 0;
}

/* 0 LOAD, 1 SAVE, 2 CLEAR, 3 NEW */
static void file_action(int act, uint32_t now)
{
    struct vs_state *s = vs_state();
    int slot = ui.file_cur;
    char b[32];
    possess(0, now);
    if (act == 0) {
        if (!ui.slot_used[slot]) { vs_ui_notice("EMPTY SLOT", now, 1000); return; }
        int r = ui.hooks.slot_load ? ui.hooks.slot_load((unsigned)slot) : -1;
        if (r == 0) { scopy(b, "LOADED ", sizeof b); scat(b, ui.slot_name[slot], sizeof b); ui.loaded_at = now; }
        else scopy(b, "LOAD FAILED", sizeof b);
        vs_ui_notice(b, now, 1400);
    } else if (act == 1) {
        if (ui.slot_used[slot] && s->slot != slot && !confirmed(1, now, "SLOT USED: SAVE AGAIN")) return;
        int r = ui.hooks.slot_save ? ui.hooks.slot_save((unsigned)slot) : -1;
        if (r == 0) { slot_label(b, slot, sizeof b); scat(b, " SAVED", sizeof b); ui.saved_at = now; }
        else scopy(b, "SAVE FAILED", sizeof b);
        vs_ui_notice(b, now, 1400);
        files_refresh();
    } else if (act == 2) {
        if (!ui.slot_used[slot]) { vs_ui_notice("ALREADY EMPTY", now, 1000); return; }
        if (!confirmed(2, now, "CLEAR SLOT: PRESS AGAIN")) return;
        int r = ui.hooks.slot_erase ? ui.hooks.slot_erase((unsigned)slot) : -1;
        if (r == 0 && s->slot == slot) s->slot = 0xff;
        slot_label(b, slot, sizeof b); scat(b, r == 0 ? " CLEARED" : " CLEAR FAILED", sizeof b);
        vs_ui_notice(b, now, 1400);
        files_refresh();
    } else if (act == 3) {
        if (!confirmed(3, now, "NEW PROJECT: PRESS AGAIN")) return;
        vs_transport(0);
        vs_engine_load_defaults();
        vs_engine_apply_all();
        vs_ui_notice("NEW PROJECT", now, 1200);
    }
}

void vs_ui_update(const struct vs_input *in, uint32_t now)
{
    struct vs_state *st = vs_state();
    if (ui.boot_start == 0xffffffffu) ui.boot_start = now;
    uint32_t held = in->buttons, press = in->buttons & ~ui.prev_buttons;
    uint32_t kpress = in->keys & ~ui.prev_keys;
    uint32_t release = ui.prev_buttons & ~in->buttons;
    ui.prev_buttons = in->buttons; ui.prev_keys = in->keys;

    if (ui.view == VIEW_BOOT) {
        if (now - ui.boot_start > 4200u || press || kpress) ui.view = VIEW_SEQ;
        if (!press && !kpress) return;
    }

    /* --- buttons --- */
    if (press & (1u << VS_B_PLAY)) vs_transport(!vs_running());
    if (press & (1u << VS_B_REC)) {
        ui.live = !ui.live;
        vs_ui_notice(ui.live ? "LIVE: BLACK KEYS PLAY" : "LIVE OFF", now, 1100);
    }
    if (press & (1u << VS_B_SEQ)) ui.view = VIEW_SEQ;
    if (press & (1u << VS_B_ENV)) {
        if (ui.view == VIEW_SOUND) ui.sound_page = (ui.sound_page + 1) % N_SOUND;
        ui.view = VIEW_SOUND;
    }
    if (press & (1u << VS_B_FX)) {
        if (ui.view == VIEW_FX) ui.fx_page = (ui.fx_page + 1) % N_FX;
        ui.view = VIEW_FX;
    }
    if (press & (1u << VS_B_GLO)) ui.view = ui.view == VIEW_GLO ? VIEW_SONG : VIEW_GLO;   /* GLO again: SONG */
    /* SCL / ARP: a quick tap on its own opens BASS / MIXER (tap again: grid) */
    if (press & (1u << VS_B_SCL)) { ui.scl_at = now; ui.scl_used = 0; }
    if (press & (1u << VS_B_ARP)) { ui.arp_at = now; ui.arp_used = 0; }
    if ((release & (1u << VS_B_SCL)) && !ui.scl_used && now - ui.scl_at < 500u)
        ui.view = ui.view == VIEW_BASS ? VIEW_SEQ : VIEW_BASS;
    if ((release & (1u << VS_B_ARP)) && !ui.arp_used && now - ui.arp_at < 500u)
        ui.view = ui.view == VIEW_MIX ? VIEW_SEQ : VIEW_MIX;
    if (press & (1u << VS_B_HOME)) {                         /* HOME: the Usher's room, again: the grid */
        if (ui.view == VIEW_USHER) ui.view = VIEW_SEQ;
        else { ui.view = VIEW_USHER; ui.scene_fire_ready = 0; }
    }
    if (press & (1u << VS_B_OCT_DOWN)) {
        if (held & (1u << VS_B_EDIT)) {
            for (int s = 0; s < VS_MAX_STEPS; ++s) pat()->steps[ui.track][s] = 0;
            vs_lock_clear(st->current, 0xff, (unsigned)ui.track);
            vs_ui_notice("TRACK CLEARED", now, 1000);
        } else if (ui.step_page > 0) --ui.step_page;
    }
    if (press & (1u << VS_B_OCT_UP)) {
        if (held & (1u << VS_B_EDIT)) {
            int next = (st->current + 1) % VS_PATTERNS;
            st->pattern[next] = st->pattern[st->current];
            for (int i = 0; i < VS_LOCKS; ++i) st->lock[next][i] = st->lock[st->current][i];
            char b[24]; scopy(b, "COPIED TO ", sizeof b); char n[4]; sint(n, next + 1, 2); scat(b, n, sizeof b);
            vs_ui_notice(b, now, 1100);
        } else if (ui.step_page < 3) ++ui.step_page;
    }
    /* LFO alone: after a moment, Possession for as long as it is held */
    if (press & (1u << VS_B_LFO)) { ui.lfo_at = now; ui.lfo_used = 0; }
    if (held & (1u << VS_B_LFO)) {
        if (!ui.lfo_used && !ui.possessed && now - ui.lfo_at >= 220u) possess(1, now);
    } else {
        if ((release & (1u << VS_B_LFO)) && !ui.lfo_used && !ui.possessed)   /* a tap: SENDS */
            ui.view = ui.view == VIEW_SENDS ? VIEW_SEQ : VIEW_SENDS;
        possess(0, now);
    }
    if (ui.hold_key >= 0 && !(in->keys >> white_keys[ui.hold_key] & 1u)) {
        if (ui.hold_was_on && !ui.hold_edit) pat()->steps[ui.hold_track][ui.hold_step] &= VS_STEP_NOTE;
        ui.hold_key = -1;
    }
    if (press & (1u << VS_B_SAVE)) {
        possess(0, now);
        if (ui.view == VIEW_FILE) file_action(1, now);            /* SAVE again = save slot */
        else {
            ui.view = VIEW_FILE;
            ui.file_cur = vs_state()->slot < VS_SLOTS ? vs_state()->slot : ui.file_cur;
            files_refresh();
        }
    }

    /* --- black keys: tracks and performance macros --- */
    for (int b = 0; b < 8; ++b) {
        if (!(kpress >> black_keys[b] & 1u)) continue;
        if (held & (1u << VS_B_EDIT)) {
            st->mute ^= (uint8_t)(1u << b);
            continue;
        }
        ui.track = b;
        if (ui.live) {
            int acc = (held & (1u << VS_B_LFO)) != 0;
            if (acc) ui.lfo_used = 1;
            vs_trigger((unsigned)b, acc ? 127 : 100);
            if (vs_running()) vs_record_hit((unsigned)b, (unsigned)acc);
        }
    }
    unsigned perf = 0;
    if (in->keys >> black_keys[8] & 1u) perf |= VS_PERF_FILL;
    if (in->keys >> black_keys[9] & 1u) perf |= VS_PERF_STUTTER;
    if (in->keys >> black_keys[10] & 1u) perf |= VS_PERF_BLAST;
    vs_perf(perf | (ui.possessed ? VS_PERF_STUTTER | VS_PERF_GLITCH : 0u));
    if (perf == 7u && ui.perf != 7u) ui.seam_until = now + 2500u;   /* easter egg */
    ui.perf = perf;

    /* --- white keys: steps (on the FILES page, keys 1-4 are actions) --- */
    for (int i = 0; i < 16; ++i) {
        if (!(kpress >> white_keys[i] & 1u)) continue;
        if (ui.view == VIEW_FILE) { if (i < 4) file_action(i, now); }
        else if (ui.view == VIEW_SONG && !held) { if (i < 4) song_action(i, now); }
        else if (ui.view == VIEW_SENDS && !held) {             /* keys 1-8: that track to the FX, or not */
            if (i < VS_TRACKS) {
                int on = !(st->fx_on >> i & 1u);
                vs_fx_route((unsigned)i, on);
                char b[16]; scopy(b, vs_track_name((unsigned)i), sizeof b); scat(b, on ? " FX ON" : " FX OFF", sizeof b);
                vs_ui_notice(b, now, 900);
            }
        }
        else if (ui.view == VIEW_USHER && !(held & (1u << VS_B_HOME))) continue;   /* the room is for watching */
        else step_press(i, held, now);
    }

    /* --- encoders --- */
    if (ui.view == VIEW_FILE) {
        /* SELECT or K1 moves through slots; K3/K4 edit the project name */
        int d = in->enc[0] + in->enc[2];
        if (d) { ui.file_cur = (ui.file_cur + (d > 0 ? 1 : -1) + VS_SLOTS) % VS_SLOTS; ui.confirm_key = -1; }
        if (in->enc[4]) { ui.name_pos += in->enc[4] > 0 ? 1 : -1; if (ui.name_pos < 0) ui.name_pos = 0; if (ui.name_pos >= VS_NAME_LEN) ui.name_pos = VS_NAME_LEN - 1; }
        if (in->enc[5]) name_char(in->enc[5] > 0 ? 1 : -1);
        ui.prev_buttons = in->buttons;
        return;
    }
    if (in->enc[0]) {
        ui.track = (ui.track + (in->enc[0] > 0 ? 1 : -1) + VS_TRACKS) % VS_TRACKS;
    }
    if (in->enc[1]) vs_mparam_set(VS_M_TEMPO, st->mparam[VS_M_TEMPO] + in->enc[1]);
    if (in->enc[6]) {
        int d = in->enc[6] > 0 ? 1 : -1;
        if (ui.view == VIEW_SOUND) ui.sound_page = (ui.sound_page + d + N_SOUND) % N_SOUND;
        else if (ui.view == VIEW_FX) ui.fx_page = (ui.fx_page + d + N_FX) % N_FX;
        else { ui.step_page += d; if (ui.step_page < 0) ui.step_page = 0; if (ui.step_page > 3) ui.step_page = 3; }
    }
    if (ui.hold_key >= 0) {        /* a held step: knobs lock that step's sound, or set its note */
        for (int k = 0; k < 4; ++k) {
            int d = in->enc[2 + k];
            if (!d) continue;
            int p = -1;                                       /* -1: the note */
            if (ui.view == VIEW_SOUND) p = ui.sound_page * 4 + k;
            else if (ui.view == VIEW_SEQ && k < 3) { static const uint8_t ql[3] = { VS_DRIVE, VS_DTYPE, VS_DECAY }; p = ql[k]; }
            uint8_t *sp = &pat()->steps[ui.hold_track][ui.hold_step];
            *sp |= VS_STEP_ON;
            ui.hold_edit = 1;
            char b[24], nm[8];
            if (p < 0) {
                int n = (*sp >> 4) + (d > 0 ? 1 : -1);
                if (n < 0) n = 0;
                if (n > 15) n = 15;
                *sp = (uint8_t)((*sp & 0x0fu) | (unsigned)n << 4);
                vs_note_name((unsigned)ui.hold_track, (unsigned)n, nm);
                scopy(b, "NOTE ", sizeof b); scat(b, nm, sizeof b);
                if (!vs_running()) vs_trigger_note((unsigned)ui.hold_track, 100, (unsigned)n);
            } else {
                if (d > 2 || d < -2) d *= 2;
                int v = vs_lock_get(st->current, (unsigned)ui.hold_step, (unsigned)ui.hold_track, (unsigned)p);
                if (v < 0) v = st->param[ui.hold_track][p];
                int stp = param_step(p);
                v = stp > 1 ? snap(v, stp) + (d > 0 ? stp : -stp) : v + d;
                v = v < 0 ? 0 : (v > 127 ? 127 : v);
                if (vs_lock_set(st->current, (unsigned)ui.hold_step, (unsigned)ui.hold_track, (unsigned)p, v) < 0) {
                    vs_ui_notice("LOCKS FULL (16)", now, 1200);
                    continue;
                }
                vs_value_format((unsigned)ui.hold_track, (unsigned)p, v, nm);
                scopy(b, "LOCK ", sizeof b); scat(b, vs_param_name((unsigned)p), sizeof b);
                scat(b, " ", sizeof b); scat(b, nm, sizeof b);
            }
            vs_ui_notice(b, now, 900);
        }
    } else
    for (int k = 0; k < 4; ++k) {
        int d = in->enc[2 + k];
        if (!d) continue;
        if (d > 2 || d < -2) d *= 2;
        if (ui.view == VIEW_SOUND || (ui.view == VIEW_SENDS && k < 3)) {
            int p = ui.view == VIEW_SENDS ? VS_CHO + k : ui.sound_page * 4 + k, step = param_step(p);
            int v = st->param[ui.track][p];
            v = step > 1 ? snap(v, step) + (d > 0 ? step : -step) : v + d;
            vs_param_set((unsigned)ui.track, (unsigned)p, v);
            /* turning a send up on a track that is not routed to the FX routes it */
            if (p >= VS_CHO && p <= VS_VRB && d > 0 && !(st->fx_on >> ui.track & 1u)) {
                vs_fx_route((unsigned)ui.track, 1);
                vs_ui_notice("FX ON", now, 900);
            }
        } else if (ui.view == VIEW_SONG) {
            struct vs_song_step *e = &st->song[ui.song_cur];
            int dd = d > 0 ? 1 : -1;
            if (k == 0) {                                      /* K1: which entry */
                ui.song_cur += dd;
                if (ui.song_cur < 0) ui.song_cur = 0;
                if (ui.song_cur >= st->song_len) ui.song_cur = st->song_len ? st->song_len - 1 : 0;
            } else if (k == 1 && st->song_len) {               /* K2: its pattern */
                e->pattern = (uint8_t)((e->pattern + dd + VS_PATTERNS) % VS_PATTERNS);
            } else if (k == 2 && st->song_len) {               /* K3: its bars */
                int b = e->bars + dd; e->bars = (uint8_t)(b < 1 ? 1 : (b > 64 ? 64 : b));
            } else if (k == 3) {                               /* K4: loop or stop at the end */
                st->song_stop = d > 0;
                vs_ui_notice(st->song_stop ? "SONG ENDS: STOP" : "SONG ENDS: LOOP", now, 900);
            }
        } else if (ui.view == VIEW_SENDS) {                    /* K4: track */
            ui.track = (ui.track + (d > 0 ? 1 : -1) + VS_TRACKS) % VS_TRACKS;
        } else if (ui.view == VIEW_FX) {
            int p = ui.fx_page * 4 + k, step = mparam_step(p);
            int v = st->mparam[p];
            v = step > 1 ? snap(v, step) + (d > 0 ? step : -step) : v + d;
            vs_mparam_set((unsigned)p, v);
        } else if (ui.view == VIEW_GLO) {
            glo_edit(k, d, now);
        } else if (ui.view == VIEW_BASS || ui.view == VIEW_MIX) {   /* K1-K4: the selected track's bank of four */
            int t = (ui.track & ~3) + k;
            if (ui.view == VIEW_BASS) vs_bass_set((unsigned)t, st->bass[t] + d);
            else vs_param_set((unsigned)t, VS_LEVEL, st->param[t][VS_LEVEL] + d);
        } else {                                   /* SEQ: quick sound shaping */
            static const uint8_t quick[4] = { VS_DRIVE, VS_DTYPE, VS_DECAY, VS_TUNE };
            int p = quick[k], step = param_step(p);
            int v = st->param[ui.track][p];
            v = step > 1 ? snap(v, step) + (d > 0 ? step : -step) : v + d;
            vs_param_set((unsigned)ui.track, (unsigned)p, v);
        }
    }

    vs_locks_prepare();

    /* The MASTER knob is hardware volume (SDK output level, set by the
     * platform each loop); OUT on the FX OUTPUT page trims the engine. */
    (void)in->knob;
}

/* ------------------------------------------------------------------ */
/* Drawing                                                             */
/* ------------------------------------------------------------------ */
#define CX0 14
#define CX1 226

/* Velvet curtain: vertical folds with a slow sway, darker toward the hem. */
static int bleached;   /* tempo 66: the room changes */
static void curtain(int x0, int w, int y0, int y1, int sway, int seed)
{
    /* Fold shading = A(x + ripple(y)) + B(x): both terms are tabulated once
     * per call, so each pixel is two lookups instead of two sines. */
    static int8_t fa[VS_W + 8], fb[VS_W];
    if (w <= 0) return;
    for (int i = 0; i < w + 8; ++i) fa[i] = (int8_t)vs_gfx_isin((x0 + i - 4 + seed) * 21);
    for (int i = 0; i < w; ++i) fb[i] = (int8_t)(vs_gfx_isin((x0 + i + seed) * 9 + 40) / 2);
    for (int y = y0; y < y1; ++y) {
        int ripple = vs_gfx_isin(y * 2 + sway) / 32;          /* -3..3 */
        int hem = y > y1 - 20 ? (y - (y1 - 20)) / 5 : 0;
        uint8_t *row = &vs_fb[y * VS_W + x0];
        for (int i = 0; i < w; ++i) {
            int shade = 5 + (fa[i + 4 + ripple] + fb[i]) / 40 - hem;
            if (shade < 1) shade = 1;
            if (shade > 10) shade = 10;
            row[i] = bleached ? (uint8_t)(shade < 4 ? C_BLACK : shade < 6 ? C_S1 : shade < 8 ? C_B1 : C_B2)
                              : (uint8_t)(C_V1 + shade - 1);
        }
    }
}

static void valance(uint32_t now)
{
    for (int x = 0; x < VS_W; ++x) {
        int bump = vs_gfx_isin((x * 128 / 40) & 127);          /* 0..127 scallop */
        int edge = 13 + bump * 6 / 127;
        int pleat = vs_gfx_isin(x * 26 + (int)(now / 40)) / 30; /* -4..4 */
        for (int y = 0; y <= edge; ++y) {
            int shade = 6 + pleat - (y < 2 ? 2 : 0) - (edge - y < 2 ? 1 : 0);
            if (shade < 1) shade = 1;
            if (shade > 10) shade = 10;
            vs_fb[y * VS_W + x] = (uint8_t)(C_V1 + shade - 1);
        }
        vs_gfx_pixel(x, edge + 1, (x % 40 == 20) ? C_B2 : C_V2);
        if (x % 40 == 20) { vs_gfx_vline(x, edge + 1, 3, C_B1); vs_gfx_pixel(x, edge + 4, C_B2); }
    }
}

static void static_noise(int x0, int y0, int w, int h, int density)
{
    for (int i = 0; i < density; ++i) {
        uint32_t r = vs_gfx_rand();
        int x = x0 + (int)(r % (uint32_t)w), y = y0 + (int)((r >> 12) % (uint32_t)h);
        uint8_t c = (r >> 28) < 11 ? C_S1 : ((r >> 28) < 15 ? C_S2 : C_S3);
        vs_fb[y * VS_W + x] = c;
    }
}

static void tear(int y0, int h)
{
    if (vs_gfx_rand() % 45u) return;
    int y = y0 + (int)(vs_gfx_rand() % (uint32_t)h);
    for (int x = CX0; x < CX1; ++x) {
        uint32_t r = vs_gfx_rand();
        vs_fb[y * VS_W + x] = (uint8_t)(r & 1 ? C_S2 : (r & 2 ? C_S3 : C_S1));
    }
}

static void header(uint32_t now)
{
    valance(now);
    vs_gfx_text(8, 3, "VELVET STATIC", C_B4, 1);
    struct vs_state *s = vs_state();
    char b[16]; sint(b, s->mparam[VS_M_TEMPO], 1); scat(b, " BPM", sizeof b);
    int w = vs_gfx_text_width(b, 1);
    vs_gfx_text(VS_W - 8 - w, 3, b, C_B3, 1);
    /* transport glyph: a small eye that opens while running */
    int ex = VS_W - 8 - w - 16, ey = 6;
    if (vs_running()) {
        int blink = (now / 120) % 16 == 0;
        vs_gfx_hline(ex - 4, ey, 9, C_B3);
        if (!blink) { vs_gfx_rect(ex - 2, ey - 2, 5, 5, C_B4); vs_gfx_rect(ex - 1, ey - 1, 3, 3, C_RED); vs_gfx_pixel(ex, ey, C_BLACK); }
    } else {
        vs_gfx_hline(ex - 4, ey, 9, C_V6);
    }
}

static void footer(uint32_t now, const char *hint)
{
    vs_gfx_rect(0, 222, VS_W, 18, C_BLACK);
    vs_gfx_hline(0, 222, VS_W, C_V3);
    const char *t = hint;
    uint8_t col = C_B2;
    if ((int32_t)(ui.notice_until - now) > 0) { t = ui.notice; col = C_B4; }
    vs_gfx_text_center(VS_W / 2, 228, t, col, 1);
    if (ui.live) { vs_gfx_rect(4, 227, 9, 9, C_RED); vs_gfx_text(16, 228, "LIVE", C_RED, 1); }
}

static void frame_base(uint32_t now)
{
    vs_gfx_clear(C_VOID);
    static_noise(CX0, 20, CX1 - CX0, 200, 260);
    int sway = (int)(now / 30);
    curtain(0, CX0, 0, 222, sway, 0);
    curtain(CX1, VS_W - CX1, 0, 222, sway + 90, 7);
    /* inner shadow at the curtain edges */
    vs_gfx_vline(CX0, 18, 204, C_BLACK); vs_gfx_vline(CX1 - 1, 18, 204, C_BLACK);
    header(now);
}

/* --- The Magic Maker: an original hooded figure who comments on the music.
 * He weeps light: a blue stream runs from each eye, with drops sliding down
 * it that glow brighter on loud hits. --- */
static void tears(int ex_l, int ex_r, int ey, int len, int S, uint32_t now)
{
    int glow = (int)vs_output_peak() > 140;
    for (int e = 0; e < 2; ++e) {
        int x = e ? ex_r : ex_l;
        for (int k = 0; k < len; ++k) {                   /* the stream, wavering slightly */
            int wob = vs_gfx_isin((int)(now / 20u) + k * 9 + e * 80) / 90;
            vs_gfx_rect(x + wob * S, ey + k * S, S, S, k < 2 ? C_TEAR2 : C_TEAR1);
        }
        for (int d = 0; d < 2; ++d) {                     /* drops travelling down it */
            int pos = (int)((now / 45u + (unsigned)(d * len / 2 + e * 5)) % (unsigned)len);
            int wob = vs_gfx_isin((int)(now / 20u) + pos * 9 + e * 80) / 90;
            vs_gfx_rect(x + wob * S, ey + pos * S, S, S * 2, glow ? C_FLASH : C_TEAR3);
            if (S > 1) vs_gfx_rect(x + wob * S - 1, ey + pos * S - 1, S + 2, S * 2 + 2, C_TEAR2),
                       vs_gfx_rect(x + wob * S, ey + pos * S, S, S * 2, glow ? C_FLASH : C_TEAR3);
        }
    }
}

static void usher_portrait(int x0, int y0, uint32_t now, int turned, int asleep, int speaking)
{
    const int W = 44, H = 48, cx = x0 + W / 2;
    vs_gfx_rect(x0, y0, W, H, C_BLACK);
    static_noise(x0, y0, W, H, 40);
    for (int y = 0; y < H; ++y) {
        int hw = y < 22 ? 18 * vs_gfx_isin(y * 64 / 22) / 127 + 2 : 20 + (y - 22) / 4;
        if (hw > W / 2) hw = W / 2;
        for (int x = -hw; x < hw; ++x) {
            int f = vs_gfx_isin((x + 40) * 22 + y * 2) / 42;   /* fold shading */
            int shade = 4 + f - (y < 3 ? 2 : 0) + (y > H - 8 ? -1 : 0);
            if (shade < 1) shade = 1;
            if (shade > 8) shade = 8;
            vs_gfx_pixel(cx + x, y0 + y, (uint8_t)(C_V1 + shade - 1));
        }
    }
    if (turned) {                       /* the back of the hood: a seam, no face */
        vs_gfx_vline(cx, y0 + 4, H - 10, C_V1);
        return;
    }
    /* face opening: black oval full of static */
    for (int y = -13; y <= 13; ++y)
        for (int x = -9; x <= 9; ++x)
            if (x * x * 169 + y * y * 81 <= 169 * 81 && y0 + 25 + y < y0 + H) {
                uint32_t r = vs_gfx_rand();
                uint8_t c = C_BLACK;
                if ((r & 15u) < (speaking ? 4u : 1u)) c = (r >> 8 & 1u) ? C_S1 : C_S2;
                vs_gfx_pixel(cx + x, y0 + 25 + y, c);
            }
    int kick = (int)vs_track_activity(0);
    int blink = (now % 5200u) < 130u;
    int ey = y0 + 22;
    tears(cx - 5, cx + 4, ey + 2, 16, 1, now);
    if (asleep || blink) {
        vs_gfx_hline(cx - 6, ey + 1, 3, C_V5); vs_gfx_hline(cx + 3, ey + 1, 3, C_V5);
    } else {
        uint8_t eye = kick > 190 || ui.possessed ? C_FLASH : (kick > 90 ? C_RED : C_V8);
        if (kick > 190) { vs_gfx_rect(cx - 7, ey - 1, 5, 4, C_V10); vs_gfx_rect(cx + 2, ey - 1, 5, 4, C_V10); }
        vs_gfx_rect(cx - 6, ey, 3, 2, eye); vs_gfx_rect(cx + 3, ey, 3, 2, eye);
    }
}

static void moth(int x0, int y0, int w, int h, uint32_t now)
{
    uint32_t t = now - ui.moth_at;
    if (t > 7000u) return;
    int x = x0 + w - (int)(t * (uint32_t)w / 7000u);
    int y = y0 + h / 2 + vs_gfx_isin((int)(t / 9u)) * (h / 3) / 127;
    int flap = (t / 70u) & 1u;
    vs_gfx_rect(x, y, 2, 3, C_B2);
    vs_gfx_rect(x - 3, y - (flap ? 2 : 0), 3, flap ? 3 : 2, C_B1);
    vs_gfx_rect(x + 2, y - (flap ? 2 : 0), 3, flap ? 3 : 2, C_B1);
}

static const char *usher_say(uint32_t now, int *speaking)
{
    struct vs_state *s = vs_state();
    *speaking = 1;
    if ((int32_t)(ui.seam_until - now) > 0) return "YOU FOUND THE SEAM.";
    if (ui.possessed) return "SOMETHING ELSE\nIS PLAYING NOW.";
    if (ui.perf & VS_PERF_BLAST) return "YES.\nLOUDER.";
    if (ui.perf & VS_PERF_STUTTER) return "AGAIN. AGAIN.\nAGAIN. AGAIN.";
    if (ui.perf & VS_PERF_FILL) return "EVERYTHING\nAT ONCE.";
    if (ui.saved_at && now - ui.saved_at < 4000u) return "IT WILL REMEMBER.";
    if (ui.loaded_at && now - ui.loaded_at < 4000u) return "IT REMEMBERS YOU.";
    if (s->current == 12) return "NOT THIS ONE.";
    if (s->mparam[VS_M_TEMPO] == 66) return "THE ROOM\nHAS CHANGED.";
    if (!vs_running()) {
        if (now - ui.stopped_at > 120000u) { *speaking = 0; return "Z Z Z"; }
        if (!ui.ever_played) return "WAKE THE MACHINE.\nPRESS PLAY.";
        return "PRESS PLAY.\nTHE ROOM IS WAITING.";
    }
    if (!ui.line || now - ui.line_at > 9000u) {
        ui.line_next = (ui.line_next + 1 + (int)(vs_gfx_rand() % 5u)) % N_LINES;
        ui.line = usher_lines[ui.line_next];
        ui.line_at = now;
    }
    return ui.line;
}

static void usher_panel(uint32_t now, int y0)
{
    const int x0 = CX0 + 2, w = CX1 - CX0 - 4, h = 218 - y0;
    vs_gfx_rect(x0, y0, w, h, C_BLACK);
    vs_gfx_frame(x0, y0, w, h, C_V3);
    int speaking;
    const char *say = usher_say(now, &speaking);
    static const char *shown; static uint32_t shown_at;
    if (say != shown) { shown = say; shown_at = now; }
    int asleep = !vs_running() && now - ui.stopped_at > 120000u;
    usher_portrait(x0 + 3, y0 + 3, now, vs_state()->current == 12, asleep, speaking);
    /* typewriter */
    int reveal = (int)((now - shown_at) / 40u);
    int typing = reveal < slen(say);
    int tx = x0 + 52, ty = y0 + 7, n = 0;
    char line[26]; int li = 0;
    for (const char *c = say;; ++c) {
        if (*c == '\n' || *c == 0 || li == 24) {
            line[li] = 0;
            vs_gfx_text(tx, ty, line, C_B3, 1);
            ty += 11; li = 0;
            if (!*c) break;
            continue;
        }
        if (n++ >= reveal) { line[li] = 0; vs_gfx_text(tx, ty, line, C_B3, 1); ty = -1; break; }
        line[li++] = *c;
    }
    if (typing && ty >= 0 && ((now / 120u) & 1u)) vs_gfx_rect(tx, ty + 7, 5, 1, C_B3);
    vs_gfx_text(x0 + w - 4 - vs_gfx_text_width("THE MAGIC MAKER", 1), y0 + h - 11, "THE MAGIC MAKER", C_V6, 1);
    if (now - ui.moth_at > 45000u) ui.moth_at = now;
    moth(x0 + 50, y0 + 2, w - 52, h - 16, now);
}

/* --- Dirt transfer curve --- */
static void curve_box(int track, int y0, int h)
{
    int x0 = CX0 + 5, w = CX1 - CX0 - 10;
    vs_gfx_rect(x0, y0, w, h, C_BLACK);
    static_noise(x0, y0, w, h, 50);
    vs_gfx_frame(x0, y0, w, h, C_V3);
    int pw = h - 8, px0 = x0 + 6, py0 = y0 + 4, mid = py0 + pw / 2;
    vs_gfx_hline(px0, mid, pw, C_V2); vs_gfx_vline(px0 + pw / 2, py0, pw, C_V2);
    vs_gfx_line(px0, py0 + pw - 1, px0 + pw - 1, py0, C_V3);               /* unity */
    /* 64 points computed by the audio side (integers here: no FPU in this task) */
    vs_curve_request(track);
    int8_t pts[64];
    vs_curve_read(pts);
    int lx = -1, ly = 0;
    for (int i = 0; i < 64; ++i) {
        int x = px0 + i * (pw - 1) / 63;
        int sy = mid - pts[i] * (pw / 2 - 1) / 100;
        if (lx >= 0) { vs_gfx_line(lx, ly + 1, x, sy + 1, C_V6); vs_gfx_line(lx, ly, x, sy, C_B4); }
        lx = x; ly = sy;
    }
    static const char *const shape_text[VS_NDIST] = {
        "KNEE", "DEAD ZONE", "FOLDS", "HALF>FULL", "SPUTTER", "ROOT"
    };
    unsigned type = vs_curve_read(pts);
    /* every type listed, the active one lit: turn TYPE to walk the list */
    int tx = px0 + pw + 8;
    for (unsigned i = 0; i < VS_NDIST; ++i) {
        int y = y0 + 5 + (int)i * 11;
        if (i == type) { vs_gfx_rect(tx - 3, y - 2, 50, 11, C_V3); vs_gfx_text(tx, y, vs_dist_name(i), C_FLASH, 1); }
        else vs_gfx_text(tx, y, vs_dist_name(i), C_V6, 1);
    }
    vs_gfx_text(tx + 52, y0 + 5, "SHAPE:", C_V7, 1);
    vs_gfx_text(tx + 52, y0 + 16, shape_text[type], C_B3, 1);
}

/* --- Boot: curtains part, the title burns away --- */
static void fire_step(void)
{
    for (int y = 0; y < FIRE_H - 1; ++y)
        for (int x = 0; x < FIRE_W; ++x) {
            uint32_t r = vs_gfx_rand();
            int src = fire[(y + 1) * FIRE_W + x];
            int dx = x + (int)(r % 3u) - 1;   /* symmetric flicker */
            if (dx < 0) dx = 0;
            if (dx >= FIRE_W) dx = FIRE_W - 1;
            int v = src - (int)((r >> 4) & 1u) - ((r >> 5 & 7u) == 0);
            fire[y * FIRE_W + dx] = (uint8_t)(v < 0 ? 0 : v);
        }
}
static const uint8_t fire_color[16] = {
    C_BLACK, C_V1, C_V2, C_V3, C_V5, C_V6, C_V7, C_V8, C_V9, C_V10, C_RED, C_RED, C_EMBER, C_EMBER, C_FLAME, C_FLASH
};


/* ---------------- The Usher's room (HOME) ----------------
 * Full-screen scene, all reacting to the music:
 *   kick  -> floor flames rise, the Usher's eyes flare, the picture shakes
 *   snare -> the bulb stutters
 *   hats  -> the blue birds flap harder
 *   and a man climbs out of the well now and then to recite a verse
 * Every figure here is original to Velvet Static. */
static void scene_flames(uint32_t now)
{
    int kick = (int)vs_track_activity(0), peak = (int)vs_output_peak();
    if (!ui.scene_fire_ready) {
        for (int i = 0; i < FIRE_W * FIRE_H; ++i) fire[i] = 0;
        ui.fire_at = now; ui.scene_fire_ready = 1;
    }
    while ((int32_t)(now - ui.fire_at) >= 30) {
        ui.fire_at += 30u;
        int base = 3 + kick / 22 + peak / 64;           /* 3 (embers) .. 15 (roaring) */
        if (base > 15) base = 15;
        for (int x = 0; x < FIRE_W; ++x) {
            uint32_t r = vs_gfx_rand();
            int h = base - (int)(r & 3u);
            fire[(FIRE_H - 1) * FIRE_W + x] = (uint8_t)(h < 0 ? 0 : h);
        }
        fire_step();
    }
    for (int y = FIRE_H / 2; y < FIRE_H; ++y)
        for (int x = 0; x < FIRE_W; ++x) {
            uint8_t h = fire[y * FIRE_W + x];
            if (h) vs_gfx_rect(x * FIRE_S, y * FIRE_S, FIRE_S, FIRE_S, fire_color[h]);
        }
}

static void scene_bulb(uint32_t now, int *bx, int *by)
{
    int snare = (int)vs_track_activity(1);
    int sway = vs_gfx_isin((int)(now / 9u)) * 7 / 127 + (snare > 160 ? (int)(vs_gfx_rand() % 5u) - 2 : 0);
    int x = 62 + sway, y = 62;
    vs_gfx_line(62, 18, x, y - 5, C_S2);                  /* cord */
    int lit = !(snare > 150 && (vs_gfx_rand() & 1u)) && (now % 7300u) > 90u;
    if (lit) {
        for (int k = 0; k < 14; ++k) {                       /* glow speckle */
            int ph = (int)(vs_gfx_rand() & 255u), rr = 7 + (int)(vs_gfx_rand() % 9u);
            vs_gfx_pixel(x + vs_gfx_isin(ph + 64) * rr / 127, y + vs_gfx_isin(ph) * rr / 127, C_B1);
        }
    }
    vs_gfx_rect(x - 2, y - 6, 5, 2, C_S3);                  /* socket */
    vs_gfx_rect(x - 3, y - 4, 7, 7, lit ? C_B4 : C_S1);
    vs_gfx_rect(x - 2, y + 3, 5, 2, lit ? C_B3 : C_S1);
    if (lit) vs_gfx_rect(x - 1, y - 2, 3, 3, C_FLASH);
    *bx = x; *by = y;
}

/* The Magic Maker, twice the size: velvet hood, a face of static, two eyes
 * weeping blue light. */
static void scene_usher(uint32_t now, int cx, int top)
{
    const int S = 2, W = 46, H = 52;
    int kick = (int)vs_track_activity(0);
    for (int y = 0; y < H; ++y) {
        int hw = y < 22 ? 19 * vs_gfx_isin(y * 64 / 22) / 127 + 2 : 21 + (y - 22) / 3;
        if (hw > W / 2) hw = W / 2;
        for (int x = -hw; x < hw; ++x) {
            int f = vs_gfx_isin((x + 40) * 22 + y * 2 + (int)(now / 40u)) / 42;
            int shade = 4 + f - (y < 3 ? 2 : 0) + (y > H - 8 ? -1 : 0);
            if (shade < 1) shade = 1;
            if (shade > 8) shade = 8;
            vs_gfx_rect(cx + x * S, top + y * S, S, S, (uint8_t)(C_V1 + shade - 1));
        }
    }
    int speak = (int)(vs_track_activity(0) + vs_track_activity(1)) / 64;
    for (int y = -13; y <= 13; ++y)
        for (int x = -9; x <= 9; ++x)
            if (x * x * 169 + y * y * 81 <= 169 * 81) {
                uint32_t r = vs_gfx_rand();
                uint8_t c = C_BLACK;
                if ((r & 15u) < (uint32_t)(1 + speak)) c = (r >> 8 & 1u) ? C_S1 : C_S2;
                vs_gfx_rect(cx + x * S, top + (25 + y) * S, S, S, c);
            }
    int blink = (now % 5200u) < 130u, ey = top + 22 * S;
    tears(cx - 10, cx + 8, ey + 4, 15, S, now);
    if (blink) { vs_gfx_hline(cx - 12, ey + 2, 6, C_V5); vs_gfx_hline(cx + 6, ey + 2, 6, C_V5); return; }
    if (kick > 150) {                                      /* flare: a halo that grows with the kick */
        int g = 2 + kick / 64;
        vs_gfx_rect(cx - 12 - g, ey - g, 6 + 2 * g, 4 + 2 * g, C_V9);
        vs_gfx_rect(cx + 6 - g, ey - g, 6 + 2 * g, 4 + 2 * g, C_V9);
    }
    uint8_t eye = kick > 190 ? C_FLASH : (kick > 90 ? C_RED : C_V8);
    vs_gfx_rect(cx - 12, ey, 6, 4, eye); vs_gfx_rect(cx + 6, ey, 6, 4, eye);
}

/* Blue birds crossing the room. They flap harder with the hats. */
static void scene_birds(uint32_t now)
{
    int hats = (int)(vs_track_activity(3) > vs_track_activity(4) ? vs_track_activity(3) : vs_track_activity(4));
    for (int i = 0; i < 4; ++i) {
        int dir = (i & 1) ? -1 : 1;
        int x = (int)((now / 10u * (unsigned)(2 + i % 3) / 10u + (unsigned)i * 97u) % 300u) - 30;
        if (dir < 0) x = VS_W - x;
        int y = 26 + (i * 13) % 40 + vs_gfx_isin((int)(now / 6u) + i * 60) * 3 / 127;
        int beat = (int)(now / (hats > 120 ? 55u : 140u)) + i;
        static const int8_t wing[4] = { -5, -2, 3, -2 };
        int dy = wing[beat & 3];
        vs_gfx_line(x, y, x - 7, y + dy, C_TEAR1);
        vs_gfx_line(x, y, x + 7, y + dy, C_TEAR1);
        vs_gfx_rect(x - 3, y - 1, 7, 3, C_TEAR2);                  /* body */
        vs_gfx_rect(x + dir * 4 - 1, y - 2, 3, 3, C_TEAR2);       /* head */
        vs_gfx_pixel(x + dir * 4, y - 2, C_RED);                  /* eye */
        vs_gfx_pixel(x + dir * 6, y - 1, C_S3);                   /* beak */
        vs_gfx_pixel(x - dir * 5, y, C_TEAR3);                    /* tail */
    }
}

/* The man in the well: while the pattern plays, now and then he hauls
 * himself up over the stones, recites the next verse, and goes back down.
 * Stop the pattern and he sinks out of sight. Kicks jolt him upward. */
static const char *const well_verses[] = {
    "YOUR WELL\nMAGIC MAKER\nRUNS DEEP AND DARK",
    "LOWER ME\nRESPLENDENT ANGEL\nLAY ME STILL IN MY CRADLE",
    "GRIP MIGHTILY THIS ROPE\nAND UNFIX ME FROM TIME",
    "I SOUGHT THE FROTHING\nATOP THE CRESTING TIDE",
    "AND I CHANTED\nI CHANTED\nDESCENT",
    "YOUR WELL\nSEWAGE CREATOR\nRUNS DEEP AND DARK",
    "DRAG ME\nINTO THE NIGHT\nA WORTHY CROW OF CATABASIS",
};
#define WELL_CYCLE 22000u

static void scene_well(uint32_t now)
{
    const int wx = 196, ry = 210;
    uint32_t dt = now - ui.well_last; ui.well_last = now;
    if (dt > 200u) dt = 33u;
    uint32_t t = ui.well_t;
    if (vs_running()) {
        t += dt;
        if (t >= WELL_CYCLE) {
            t -= WELL_CYCLE;
            ui.well_verse = (uint8_t)((ui.well_verse + 1) % (sizeof well_verses / sizeof well_verses[0]));
        }
    } else {                                                     /* stopped: back down, then wait */
        if (t < 3500u) t = 13500u + (3500u - t) * 2000u / 3500u;   /* from where he had got to */
        else if (t < 13500u) t = 13500u;
        t += dt;
        if (t >= 15500u) t = 19000u;                            /* hidden; up a few seconds after PLAY */
    }
    ui.well_t = t;
    int e;                                                       /* how far out, 0..24 */
    if (t < 3500u) e = (int)t * 24 / 3500 - ((t / 260u) & 1u) * 2;   /* hauling, in heaves */
    else if (t < 13500u) e = 24;
    else if (t < 15500u) e = 24 - (int)(t - 13500u) * 24 / 2000;
    else e = 0;
    if (e < 0) e = 0;
    if (e) e += (int)vs_track_activity(0) / 64;
    /* the opening */
    for (int y = -4; y <= 4; ++y) { int hw = 19 - y * y; vs_gfx_hline(wx - hw, ry + y, hw * 2, C_BLACK); }
    /* him: grey skin, hair hanging over the face, holes for eyes */
    int hy = ry + 4 - e;
    vs_gfx_rect(wx - 5, hy, 11, 12, C_B1);
    vs_gfx_rect(wx - 7, hy + 12, 15, 14, C_S1);                  /* shoulders */
    vs_gfx_rect(wx - 6, hy - 2, 13, 3, C_S1);                    /* hair */
    vs_gfx_vline(wx - 6, hy, 10, C_S1); vs_gfx_vline(wx + 6, hy, 11, C_S1);
    vs_gfx_vline(wx - 3, hy + 1, 5, C_S1); vs_gfx_vline(wx + 4, hy + 1, 7, C_S1);
    vs_gfx_rect(wx - 2, hy + 4, 2, 2, C_BLACK); vs_gfx_rect(wx + 2, hy + 4, 2, 2, C_BLACK);
    const char *verse = well_verses[ui.well_verse];
    int n = t >= 3500u && t < 13500u ? (int)(t - 3500u) / 40 : -1;     /* letters said so far */
    int len = 0; while (verse[len]) ++len;
    int mouth = n >= 0 && n < len && ((now / 110u) & 1u);
    vs_gfx_rect(wx - 1, hy + 8, 4, mouth ? 3 : 1, C_BLACK);
    /* the well wall in front of him */
    for (int row = 0; row < 4; ++row)
        for (int b = 0; b < 4; ++b) {
            int bx = wx - 22 + b * 11 + (row & 1) * 5, by = ry + 3 + row * 6;
            int bw = 10; if (bx + bw > wx + 22) bw = wx + 22 - bx;
            if (bx < wx - 22) { bw -= wx - 22 - bx; bx = wx - 22; }
            vs_gfx_rect(bx, by, bw, 5, (b + row) & 1 ? C_S3 : C_S2);
        }
    vs_gfx_rect(wx - 23, ry, 47, 3, C_S4);                       /* rim */
    if (e > 12) {                                                /* hands over the rim */
        vs_gfx_line(wx - 7, hy + 14, wx - 15, ry, C_B1); vs_gfx_rect(wx - 18, ry - 1, 5, 3, C_B1);
        vs_gfx_line(wx + 7, hy + 14, wx + 15, ry, C_B1); vs_gfx_rect(wx + 13, ry - 1, 5, 3, C_B1);
    }
    if (n >= 0) {          /* the verse, letter by letter, in a box like the Magic Maker's */
        int lines = 1;
        for (int k = 0; k < len; ++k) lines += verse[k] == '\n';
        const int bx = CX0 + 10, bw = CX1 - CX0 - 20, by = 138;   /* where the Magic Maker's box sits */
        int bh = lines * 11 + 6;
        vs_gfx_rect(bx, by, bw, bh, C_BLACK);
        vs_gfx_frame(bx, by, bw, bh, C_V4);
        vs_gfx_line(wx, by + bh, wx, hy - 3, C_V4);
        char b[28]; int k = 0, bl = 0, ln = 0;
        for (; k <= len; ++k) {
            if (k == len || verse[k] == '\n' || k >= n) {
                b[bl] = 0;
                vs_gfx_text_center(bx + bw / 2, by + 4 + ln * 11, b, C_B3, 1);
                if (k >= n || k == len) break;
                bl = 0; ++ln;
            } else if (bl < 27) b[bl++] = verse[k];
        }
    }
}

static void draw_room(uint32_t now)
{
    int kick = (int)vs_track_activity(0), peak = (int)vs_output_peak();
    vs_gfx_clear(C_VOID);
    static_noise(CX0, 18, CX1 - CX0, 204, 160 + peak * 2);
    scene_flames(now);
    int sway = (int)(now / 30u);
    curtain(0, CX0, 0, VS_H, sway, 0);
    curtain(CX1, VS_W - CX1, 0, VS_H, sway + 90, 7);
    int bx, by;
    scene_bulb(now, &bx, &by);
    (void)bx; (void)by;
    scene_usher(now, VS_W / 2 + 14, 30);
    scene_birds(now);
    /* the Magic Maker keeps quiet in here: the man in the well does the talking */
    scene_well(now);
    header(now);
    vs_crt_state.shake = kick > 200 ? (int)(vs_gfx_rand() % 5u) - 2 : 0;
}

/* --- SEQ view --- */
static void draw_seq(uint32_t now)
{
    struct vs_state *s = vs_state();
    struct vs_pattern *p = pat();
    char b[40], n[8];
    scopy(b, "PAT ", sizeof b); sint(n, s->current + 1, 2); scat(b, n, sizeof b);
    {   unsigned se, sb; vs_song_status(&se, &sb);
        if (se != 0xffu) { scat(b, "  SONG ", sizeof b); sint(n, (int)se + 1, 1); scat(b, n, sizeof b);
                           scat(b, ".", sizeof b); sint(n, (int)sb + 1, 1); scat(b, n, sizeof b); } }
    if (vs_pattern_pending() != 0xff && ((now / 200) & 1)) {
        scat(b, ">", sizeof b); sint(n, (int)vs_pattern_pending() + 1, 2); scat(b, n, sizeof b);
    }
    vs_gfx_text(CX0 + 4, 24, b, C_B3, 1);
    scopy(b, "STEPS ", sizeof b); sint(n, ui.step_page * 16 + 1, 1); scat(b, n, sizeof b);
    scat(b, "-", sizeof b); sint(n, ui.step_page * 16 + 16, 1); scat(b, n, sizeof b);
    vs_gfx_text(CX1 - 4 - vs_gfx_text_width(b, 1), 24, b, C_B3, 1);

    const int gx = 45, gy = 33, cw = 11, rh = 14;
    for (int t = 0; t < VS_TRACKS; ++t) {
        int y = gy + t * rh, len = track_len(t);
        int muted = s->mute >> t & 1;
        if (t == ui.track) vs_gfx_rect(CX0 + 1, y - 2, CX1 - CX0 - 2, rh, C_V2);
        uint8_t nc = muted ? C_V5 : (t == ui.track ? C_B4 : C_B2);
        vs_gfx_text(CX0 + 4, y + 1, vs_track_name(t), nc, 1);
        if (muted) vs_gfx_hline(CX0 + 3, y + 4, 26, C_V7);
        int a = (int)vs_track_activity(t) * 10 / 255;
        if (a) vs_gfx_rect(gx - 5, y + 10 - a, 2, a, t == ui.track ? C_RED : C_V7);
        unsigned pos = vs_track_position(t);
        uint64_t locked = 0;
        for (int k = 0; k < VS_LOCKS; ++k) {
            const struct vs_lock *l = &vs_state()->lock[vs_state()->current][k];
            if (l->step < VS_MAX_STEPS && l->track == t) locked |= (uint64_t)1 << l->step;
        }
        for (int i = 0; i < 16; ++i) {
            int st = ui.step_page * 16 + i, x = gx + i * cw;
            if (st >= len) { vs_gfx_pixel(x + 4, y + 5, C_V2); continue; }
            uint8_t v = p->steps[t][st];
            int head = vs_running() && (int)pos == st;
            if (v & VS_STEP_ON) {
                uint8_t c = (v & VS_STEP_ACCENT) ? C_RED : C_B3;
                if (muted) c = C_V5;
                if (head) c = C_FLASH;
                vs_gfx_rect(x, y, cw - 2, rh - 4, c);
                int r = (int)((v >> 2) & 3u);
                for (int k = 0; k < r; ++k) vs_gfx_hline(x + 2, y + 2 + k * 2, cw - 6, C_BLACK);
                if (v >> 4) vs_gfx_rect(x + cw - 4, y + 8 - (v >> 5), 2, 1 + (v >> 5), C_BLACK);   /* note height */
                if (locked >> st & 1u) vs_gfx_rect(x + 1, y + rh - 8, 3, 3, C_TEAR2);             /* locks */
            } else {
                vs_gfx_frame(x, y, cw - 2, rh - 4, (i & 3) == 0 ? C_V5 : C_V3);
                if (head) vs_gfx_rect(x + 1, y + 1, cw - 4, rh - 6, C_V7);
            }
        }
    }
    int ry = gy + 8 * rh;
    for (int pg = 0; pg < 4; ++pg) {
        int x = gx + pg * 44, len = track_len(ui.track);
        int used = len - pg * 16; if (used < 0) used = 0; if (used > 16) used = 16;
        vs_gfx_rect(x, ry, 40, 3, C_V2);
        if (used) vs_gfx_rect(x, ry, used * 40 / 16, 3, pg == ui.step_page ? C_RED : C_V6);
    }
    {   /* quick sound strip: what the four knobs do on this page */
        static const uint8_t quick[4] = { VS_DRIVE, VS_DTYPE, VS_DECAY, VS_TUNE };
        static const char *const tag[4] = { "DRV", "", "DEC", "" };
        int qy = ry + 6;
        for (int k = 0; k < 4; ++k) {
            char v[8], b[16]; vs_param_format((unsigned)ui.track, quick[k], v);
            scopy(b, tag[k], sizeof b); if (tag[k][0]) scat(b, " ", sizeof b); scat(b, v, sizeof b);
            static const int qx[4] = { 0, 50, 90, 162 };
            vs_gfx_text(CX0 + 4 + qx[k], qy, b, k == 1 ? C_RED : C_B3, 1);
        }
    }
    usher_panel(now, ry + 17);
    footer(now, "K1-K4: DRIVE TYPE DECAY TUNE");
}

/* --- dials --- */
static void dial(int cx, int cy, const char *label, const char *value, int v, int max)
{
    const int r = 19, ticks = 25;
    int lit = max ? v * (ticks - 1) / max : 0;
    for (int k = 0; k < ticks; ++k) {
        int deg = 135 + k * 270 / (ticks - 1);
        int ph = deg * 256 / 360;
        int sx = vs_gfx_isin(ph + 64), sy = vs_gfx_isin(ph);
        uint8_t c = C_V2;
        if (k <= lit) c = k < 10 ? C_V7 : (k < 19 ? C_RED : C_B3);
        int x0 = cx + sx * (r - 5) / 127, y0 = cy + sy * (r - 5) / 127;
        int x1 = cx + sx * r / 127, y1 = cy + sy * r / 127;
        vs_gfx_line(x0, y0, x1, y1, c);
    }
    vs_gfx_text_center(cx, cy - 4, value, C_B4, 1);
    vs_gfx_text_center(cx, cy + r + 4, label, C_B2, 1);
}

static void scope_box(int y0, int h)
{
    int x0 = CX0 + 5, w = CX1 - CX0 - 10;
    vs_gfx_rect(x0, y0, w, h, C_BLACK);
    static_noise(x0, y0, w, h, 90);
    vs_gfx_frame(x0, y0, w, h, C_V3);
    int mid = y0 + h / 2;
    vs_gfx_hline(x0 + 1, mid, w - 2, C_V2);
    int8_t sc[120]; vs_scope_read(sc);
    int px = -1, py = 0;
    for (int i = 0; i < 120; ++i) {
        int x = x0 + 2 + i * (w - 4) / 120;
        int y = mid - sc[i] * (h / 2 - 3) / 127;
        if (px >= 0) { vs_gfx_line(px, py + 1, x, y + 1, C_V6); vs_gfx_line(px, py, x, y, C_B4); }
        px = x; py = y;
    }
}

static void page_dots(int x, int y, int n, int cur)
{
    for (int i = 0; i < n; ++i) vs_gfx_rect(x + i * 7, y, 5, 5, i == cur ? C_RED : C_V4);
}

static void draw_sound(uint32_t now)
{
    struct vs_state *s = vs_state();
    vs_gfx_text(CX0 + 4, 24, vs_track_name(ui.track), C_B4, 2);
    const char *pg = sound_pages[ui.sound_page];
    vs_gfx_text(CX1 - 4 - vs_gfx_text_width(pg, 2), 24, pg, C_RED, 2);
    page_dots(CX1 - 4 - N_SOUND * 7, 44, N_SOUND, ui.sound_page);
    for (int k = 0; k < 4; ++k) {
        int p = ui.sound_page * 4 + k;
        int val = s->param[ui.track][p];
        if (ui.hold_key >= 0 && ui.hold_track == ui.track) {
            int lv = vs_lock_get(s->current, (unsigned)ui.hold_step, (unsigned)ui.track, (unsigned)p);
            if (lv >= 0) val = lv;
        }
        char v[8]; vs_value_format((unsigned)ui.track, (unsigned)p, val, v);
        dial(CX0 + 27 + k * 53, 88, vs_param_name((unsigned)p), v, val, 127);
    }
    if (ui.sound_page == 5 || ui.sound_page == 6) curve_box(ui.track, 138, 78);
    else scope_box(138, 78);
    footer(now, ui.hold_key >= 0 ? "K1-K4: LOCK THIS STEP" : "ENV: NEXT PAGE  K1-K4 EDIT");
}

static void draw_fx(uint32_t now)
{
    struct vs_state *s = vs_state();
    vs_gfx_text(CX0 + 4, 24, "FX", C_B4, 2);
    const char *pg = fx_pages[ui.fx_page];
    vs_gfx_text(CX1 - 4 - vs_gfx_text_width(pg, 2), 24, pg, C_RED, 2);
    page_dots(CX1 - 4 - N_FX * 7, 44, N_FX, ui.fx_page);
    for (int k = 0; k < 4; ++k) {
        int p = ui.fx_page * 4 + k;
        char v[8]; vs_mparam_format((unsigned)p, v);
        dial(CX0 + 27 + k * 53, 88, vs_mparam_name((unsigned)p), v, s->mparam[p], 127);
    }
    if (ui.fx_page >= 3) curve_box(-1, 138, 78);
    else scope_box(138, 78);
    footer(now, "FX: NEXT PAGE  K1-K4 EDIT");
}

static void draw_files(uint32_t now)
{
    struct vs_state *s = vs_state();
    if (!ui.slots_known) files_refresh();
    vs_gfx_text(CX0 + 4, 24, "FILES", C_B4, 2);
    /* current project name, editable with K3 (position) / K4 (letter) */
    char nm[VS_NAME_LEN + 1];
    for (int i = 0; i < VS_NAME_LEN; ++i) nm[i] = s->name[i];
    nm[VS_NAME_LEN] = 0;
    int nx = CX1 - 4 - VS_NAME_LEN * 6;
    vs_gfx_text(nx, 24, nm, C_RED, 1);
    if ((now / 250u) & 1u) vs_gfx_hline(nx + ui.name_pos * 6, 33, 5, C_FLASH);
    vs_gfx_text(nx, 37, s->slot < VS_SLOTS ? "IN SLOT" : "NOT SAVED", C_V6, 1);
    if (s->slot < VS_SLOTS) { char n[4]; sint(n, s->slot + 1, 2); vs_gfx_text(nx + 48, 37, n, C_B3, 1); }

    /* 16 slots, two columns of eight */
    for (int i = 0; i < VS_SLOTS; ++i) {
        int col = i / 8, row = i % 8;
        int x = CX0 + 4 + col * 104, y = 52 + row * 19;
        int sel = i == ui.file_cur;
        if (sel) vs_gfx_rect(x - 2, y - 3, 102, 15, C_V3);
        char n[4]; sint(n, i + 1, 2);
        vs_gfx_text(x, y, n, sel ? C_FLASH : C_V7, 1);
        if (ui.slot_used[i]) vs_gfx_text(x + 16, y, ui.slot_name[i], sel ? C_B4 : C_B2, 1);
        else vs_gfx_text(x + 16, y, "- - -", C_V4, 1);
        if (i == s->slot) vs_gfx_rect(x + 92, y + 1, 5, 5, C_RED);
    }
    /* soft keys */
    static const char *const soft[4] = { "1 LOAD", "2 SAVE", "3 CLEAR", "4 NEW" };
    for (int k = 0; k < 4; ++k) {
        int x = CX0 + 4 + k * 52, armed = ui.confirm_key == k && (int32_t)(ui.confirm_until - now) > 0;
        vs_gfx_rect(x, 206, 48, 12, armed && ((now / 150u) & 1u) ? C_RED : C_V2);
        vs_gfx_text_center(x + 24, 208, soft[k], armed ? C_FLASH : C_B3, 1);
    }
    footer(now, "K1 SLOT  K3/K4 NAME  SAVE: STORE");
}

/* BASS (SCL tap) and MIXER (ARP tap): eight faders, K1-K4 move the selected
 * track's bank of four. */
static void draw_faders(uint32_t now, int mix)
{
    struct vs_state *s = vs_state();
    vs_gfx_text(CX0 + 4, 24, mix ? "MIXER" : "BASS", C_B4, 2);
    vs_gfx_text(CX1 - 4 - vs_gfx_text_width(mix ? "LEVELS" : "LOW END", 1), 30, mix ? "LEVELS" : "LOW END", C_RED, 1);
    int bank = ui.track & ~3;
    for (int t = 0; t < VS_TRACKS; ++t) {
        int x = CX0 + 4 + t * 26, inb = t >= bank && t < bank + 4;
        int v = mix ? s->param[t][VS_LEVEL] : s->bass[t];
        if (inb) vs_gfx_rect(x - 2, 46, 25, 160, C_V2);
        vs_gfx_text(x, 50, vs_track_name(t), t == ui.track ? C_FLASH : (inb ? C_B3 : C_V7), 1);
        const int top = 64, h = 112;
        vs_gfx_rect(x + 7, top, 4, h, C_BLACK);
        int f = v * h / 127;
        if (f) vs_gfx_rect(x + 8, top + h - f, 2, f, mix ? C_B2 : C_RED);
        vs_gfx_rect(x + 2, top + h - f - 2, 14, 4, inb ? C_B4 : C_V7);   /* cap */
        if (mix) {                                                   /* live meter */
            int a = (int)vs_track_activity(t) * h / 255;
            if (a) vs_gfx_rect(x + 19, top + h - a, 2, a, a > h * 3 / 4 ? C_RED : C_V8);
        }
        char b[8];
        if (mix) vs_param_format((unsigned)t, VS_LEVEL, b);
        else {   /* low-shelf gain 1 + v^2/5376, shown in whole dB */
            static const uint16_t db[13] = { 100, 112, 126, 141, 158, 178, 200, 224, 251, 282, 316, 355, 398 };
            int g = 100 + v * v * 100 / 5376, d = 0;
            while (d < 12 && g >= (db[d] + db[d + 1]) / 2) ++d;
            b[0] = '+'; sint(b + 1, d, 1);
        }
        vs_gfx_text_center(x + 9, 182, b, inb ? C_B4 : C_V7, 1);
        if (inb) { char k[3] = { 'K', (char)('1' + t - bank), 0 }; vs_gfx_text_center(x + 9, 195, k, C_V8, 1); }
    }
    footer(now, mix ? "K1-K4 LEVEL  TRACK: BANK" : "K1-K4 BASS  TRACK: BANK");
}

/* SENDS (LFO tap): which tracks reach the FX, and how much of each goes in. */
static void draw_sends(uint32_t now)
{
    struct vs_state *s = vs_state();
    vs_gfx_text(CX0 + 4, 24, "SENDS", C_B4, 2);
    vs_gfx_text(CX1 - 4 - vs_gfx_text_width("FX ROUTING", 1), 30, "FX ROUTING", C_RED, 1);
    for (int t = 0; t < VS_TRACKS; ++t) {
        int x = CX0 + 4 + t * 26, sel = t == ui.track, on = s->fx_on >> t & 1;
        if (sel) vs_gfx_rect(x - 2, 46, 25, 154, C_V2);
        vs_gfx_text(x, 50, vs_track_name((unsigned)t), sel ? C_FLASH : C_B3, 1);
        vs_gfx_rect(x, 62, 21, 11, on ? C_RED : C_BLACK);
        vs_gfx_frame(x, 62, 21, 11, on ? C_RED : C_V4);
        vs_gfx_text_center(x + 11, 64, on ? "ON" : "OFF", on ? C_FLASH : C_V6, 1);
        for (int e = 0; e < 3; ++e) {                          /* chorus, delay, reverb */
            int bx = x + 1 + e * 7, v = s->param[t][VS_CHO + e], h = v * 96 / 127;
            vs_gfx_rect(bx, 80, 5, 96, C_BLACK);
            if (h) vs_gfx_rect(bx, 176 - h, 5, h, on ? (e == 0 ? C_TEAR2 : e == 1 ? C_B3 : C_RED) : C_V4);
            char l[2] = { "CDR"[e], 0 };
            vs_gfx_text(bx, 180, l, sel ? C_B4 : C_V7, 1);
        }
    }
    footer(now, "KEYS 1-8 ON/OFF  K1-3 C D R");
}

static void draw_song(uint32_t now)
{
    struct vs_state *s = vs_state();
    unsigned pe, pb; vs_song_status(&pe, &pb);
    vs_gfx_text(CX0 + 4, 24, "SONG", C_B4, 2);
    const char *mode = s->song_on ? (s->song_stop ? "ON  STOPS" : "ON  LOOPS") : "OFF";
    vs_gfx_text(CX1 - 4 - vs_gfx_text_width(mode, 1), 30, mode, s->song_on ? C_RED : C_V6, 1);
    /* the list, ten rows, scrolled to the cursor */
    int focus = ui.song_cur;
    if (focus < ui.song_top) ui.song_top = focus;
    if (focus >= ui.song_top + 10) ui.song_top = focus - 9;
    int total = 0;
    for (int i = 0; i < s->song_len; ++i) total += s->song[i].bars;
    for (int r = 0; r < 10; ++r) {
        int i = ui.song_top + r, y = 48 + r * 14;
        if (i >= s->song_len) {
            if (i == 0) vs_gfx_text(CX0 + 8, y + 3, "EMPTY: KEY 1 ADDS THIS PATTERN", C_V6, 1);
            break;
        }
        const struct vs_song_step *e = &s->song[i];
        int cur = i == ui.song_cur, play = (unsigned)i == pe;
        if (cur) vs_gfx_rect(CX0 + 4, y, CX1 - CX0 - 8, 13, C_V2);
        char b[24], n[4];
        sint(n, i + 1, 2); vs_gfx_text(CX0 + 8, y + 3, n, i == ui.song_from ? C_RED : C_V7, 1);
        if (play) vs_gfx_text(CX0 + 24, y + 3, ">", C_FLASH, 1);
        scopy(b, "PAT ", sizeof b); sint(n, e->pattern + 1, 2); scat(b, n, sizeof b);
        vs_gfx_text(CX0 + 36, y + 3, b, cur ? C_FLASH : C_B3, 1);
        sint(n, e->bars, 1); scopy(b, "X", sizeof b); scat(b, n, sizeof b); scat(b, e->bars == 1 ? " BAR" : " BARS", sizeof b);
        vs_gfx_text(CX0 + 92, y + 3, b, cur ? C_B4 : C_B2, 1);
        int bw = 60, x = CX1 - 8 - bw;                 /* bars: progress while it plays */
        vs_gfx_rect(x, y + 4, bw, 5, C_BLACK);
        if (play) vs_gfx_rect(x, y + 4, (int)(pb + 1) * bw / e->bars, 5, C_RED);
        else vs_gfx_rect(x, y + 4, (e->bars > 16 ? 16 : e->bars) * bw / 16, 5, C_V5);   /* a full bar = 16 */
    }
    /* length at this tempo */
    char b[32], n[8];
    int secs = total * 240 / (s->mparam[VS_M_TEMPO] ? s->mparam[VS_M_TEMPO] : 120);
    sint(n, s->song_len, 1); scopy(b, n, sizeof b); scat(b, s->song_len == 1 ? " ENTRY  " : " ENTRIES  ", sizeof b);
    sint(n, total, 1); scat(b, n, sizeof b); scat(b, " BARS  ", sizeof b);
    sint(n, secs / 60, 1); scat(b, n, sizeof b); scat(b, ":", sizeof b); sint(n, secs % 60, 2); scat(b, n, sizeof b);
    vs_gfx_text(CX0 + 8, 192, b, C_B3, 1);
    vs_gfx_text(CX0 + 8, 204, "K1 ENTRY K2 PAT K3 BARS K4 END", C_V7, 1);
    footer(now, "1 ADD 2 DEL 3 ON/OFF 4 START HERE");
}

static void draw_glo(uint32_t now)
{
    struct vs_state *s = vs_state();
    vs_gfx_text(CX0 + 4, 24, "GLOBAL", C_B4, 2);
    char v[8];
    sint(v, s->mparam[VS_M_TEMPO], 1);
    dial(CX0 + 27, 88, "TEMPO", v, s->mparam[VS_M_TEMPO] - 40, 210);
    vs_mparam_format(VS_M_SWING, v);
    dial(CX0 + 80, 88, "SWING", v, s->mparam[VS_M_SWING], 127);
    sint(v, track_len(ui.track), 1);
    dial(CX0 + 133, 88, "LENGTH", v, track_len(ui.track), 64);
    int shown = vs_pattern_pending() != 0xff ? (int)vs_pattern_pending() : s->current;
    sint(v, shown + 1, 2);
    dial(CX0 + 186, 88, "PATTERN", v, shown, 15);
    /* pattern map */
    vs_gfx_text(CX0 + 6, 140, "PATTERNS", C_B2, 1);
    for (int i = 0; i < VS_PATTERNS; ++i) {
        int x = CX0 + 8 + (i % 8) * 25, y = 154 + (i / 8) * 26;
        int used = 0;
        for (int t = 0; t < VS_TRACKS && !used; ++t)
            for (int k = 0; k < VS_MAX_STEPS; ++k) if (s->pattern[i].steps[t][k]) { used = 1; break; }
        uint8_t fill = used ? C_V5 : C_BLACK;
        if (i == s->current) fill = C_RED;
        vs_gfx_rect(x, y, 21, 20, fill);
        vs_gfx_frame(x, y, 21, 20, (i == (int)vs_pattern_pending() && ((now / 200) & 1)) ? C_B4 : C_V3);
        char n[4]; sint(n, i + 1, 2);
        vs_gfx_text_center(x + 11, y + 6, n, i == s->current ? C_B4 : C_B2, 1);
    }
    footer(now, "HOME+KEY: PATTERN  SAVE: STORE");
}

static void draw_boot(uint32_t now)
{
    uint32_t t = now - ui.boot_start;
    vs_gfx_clear(C_VOID);
    static_noise(0, 0, VS_W, VS_H, t < 3600u ? 1800 : 600);
    /* title, until the fire has eaten it */
    int burn = t > 1700u;
    uint32_t bt = burn ? t - 1700u : 0;
    if (bt < 1400u) {
        int jitter = (vs_gfx_rand() % (burn ? 3u : 9u) == 0) ? (int)(vs_gfx_rand() % 5u) - 2 : 0;
        vs_gfx_text_center(VS_W / 2 + jitter, 86, "VELVET", C_B4, 3);
        vs_gfx_text_center(VS_W / 2 - jitter, 116, "STATIC", C_RED, 3);
        if (!burn) vs_gfx_text_center(VS_W / 2, 150, "INDUSTRIAL FM DRUMS", C_B2, 1);
    }
    /* step the fire at a fixed rate whatever the frame rate */
    if (!fire_ready) {   /* first boot frame: the scratch may hold the loaded save */
        for (int i = 0; i < FIRE_W * FIRE_H; ++i) fire[i] = 0;
        fire_step_at = now; fire_ready = 1;
    }
    while ((int32_t)(now - fire_step_at) >= 30) {
        fire_step_at += 30u;
        if (burn && bt < 1500u) {
            /* the title is the fuel: its pixels catch, more of them each step */
            uint32_t chance = bt * 255u / 900u; if (chance > 255u) chance = 255u;
            for (int y = 27; y < 50; ++y)
                for (int x = 0; x < FIRE_W; ++x) {
                    uint8_t c = vs_fb[(y * FIRE_S + 1) * VS_W + x * FIRE_S + 1];
                    if ((c == C_B4 || c == C_RED) && (vs_gfx_rand() & 255u) < chance) fire[y * FIRE_W + x] = 15;
                }
            for (int x = 0; x < FIRE_W; ++x) fire[(FIRE_H - 1) * FIRE_W + x] = (uint8_t)(bt > 300u ? 15 : bt / 20u);
        } else if (burn) {
            for (int x = 0; x < FIRE_W; ++x)
                if (fire[(FIRE_H - 1) * FIRE_W + x]) --fire[(FIRE_H - 1) * FIRE_W + x];
        }
        fire_step();
    }
    for (int y = 0; y < FIRE_H; ++y)
        for (int x = 0; x < FIRE_W; ++x) {
            uint8_t h = fire[y * FIRE_W + x];
            if (!h) continue;
            uint8_t c = fire_color[h];
            vs_gfx_rect(x * FIRE_S, y * FIRE_S, FIRE_S, FIRE_S, c);
        }
    if (t > 3300u) vs_gfx_text_center(VS_W / 2, 200, "ALL GRIDS LEAD BACK HERE", C_B2, 1);
    /* curtains part between 400 and 1500 ms */
    int open = t < 400u ? 0 : (t > 1500u ? 100 : (int)(t - 400u) * 100 / 1100);
    int half = VS_W / 2 - (VS_W / 2 - 14) * open / 100;
    curtain(0, half, 0, VS_H, (int)(now / 30), 0);
    curtain(VS_W - half, half, 0, VS_H, (int)(now / 30) + 90, 3);
    if (half > 1) { vs_gfx_vline(half - 1, 0, VS_H, C_BLACK); vs_gfx_vline(VS_W - half, 0, VS_H, C_BLACK); }
    valance(now);
}

void vs_ui_draw(uint32_t now)
{
    ++ui.frame;
    if (ui.boot_start == 0xffffffffu) ui.boot_start = now;
    vs_crt_state.roll_y = (int)((now / 14) % 320) - 40;
    vs_crt_state.flicker = (vs_gfx_rand() % 73u) == 0;
    vs_crt_state.invert = (int32_t)(ui.seam_until - now) > 0 && ((now / 90u) % 3u) != 0;
    vs_crt_state.shake = 0;
    bleached = vs_state()->mparam[VS_M_TEMPO] == 66;
    int run = vs_running();
    if (ui.was_running && !run) ui.stopped_at = now;
    if (!ui.stopped_at) ui.stopped_at = now;
    ui.was_running = run;
    if (run) ui.ever_played = 1;
    if (ui.view == VIEW_BOOT) { draw_boot(now); return; }
    frame_base(now);
    switch (ui.view) {
    case VIEW_SEQ: draw_seq(now); break;
    case VIEW_SOUND: draw_sound(now); break;
    case VIEW_FX: draw_fx(now); break;
    case VIEW_FILE: draw_files(now); break;
    case VIEW_BASS: draw_faders(now, 0); break;
    case VIEW_MIX: draw_faders(now, 1); break;
    case VIEW_SENDS: draw_sends(now); break;
    case VIEW_SONG: draw_song(now); break;
    case VIEW_USHER: draw_room(now); break;
    default: draw_glo(now); break;
    }
    if (ui.view != VIEW_USHER) tear(24, 190);
    if (ui.possessed) {
        vs_crt_state.shake = (vs_gfx_rand() & 3u) ? 0 : (int)(vs_gfx_rand() % 5u) - 2;
        if ((vs_gfx_rand() & 31u) == 0) vs_crt_state.invert ^= 1;
    }
}

void vs_ui_leds(uint8_t out[41])
{
    for (int i = 0; i < 41; ++i) out[i] = 0;
    out[VS_B_PLAY] = (uint8_t)vs_running();
    out[VS_B_REC] = (uint8_t)ui.live;
    out[VS_B_SEQ] = ui.view == VIEW_SEQ;
    out[VS_B_ENV] = ui.view == VIEW_SOUND;
    out[VS_B_FX] = ui.view == VIEW_FX;
    out[VS_B_GLO] = ui.view == VIEW_GLO || (ui.view == VIEW_SONG && (ui.frame & 4u));
    out[VS_B_SAVE] = ui.view == VIEW_FILE;
    out[VS_B_HOME] = ui.view == VIEW_USHER;
    out[VS_B_SCL] = ui.view == VIEW_BASS;
    out[VS_B_ARP] = ui.view == VIEW_MIX;
    out[VS_B_LFO] = ui.possessed ? (ui.frame & 2u) != 0 : ui.view == VIEW_SENDS;
    struct vs_pattern *p = pat();
    unsigned pos = vs_track_position((unsigned)ui.track);
    for (int i = 0; i < 16; ++i) {
        int s = ui.step_page * 16 + i;
        int on = s < track_len(ui.track) && (p->steps[ui.track][s] & VS_STEP_ON);
        if (vs_running() && (int)pos == s) on = !on;
        out[14 + white_keys[i]] = (uint8_t)on;
    }
    out[14 + black_keys[ui.track]] = 1;
}
