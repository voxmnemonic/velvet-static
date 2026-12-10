/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Velvet Static: FM-1 device glue. Replaces fm1_open's app/screen.c.
 *
 * The SDK's main loop calls groove_screen_init() once and
 * groove_screen_control() repeatedly from the control task. This file:
 *   - reads the panel and feeds the platform-neutral UI (velvet/vs_ui.c)
 *   - streams the palette framebuffer to the LCD in 16-row DMA bands
 *   - drives the panel LEDs
 *   - stores the kit + patterns in user Flash (A/B slots, CRC, sequence)
 *   - takes MIDI notes/transport from midi_router.c
 * Audio: board/audio.c calls vs_render() in place of fm1_engine_render(). */
#include <string.h>
#include <stddef.h>
#include "fm1.h"
#include "fm1_engine_control.h"
#include "instrument.h"
#include "velvet/vs_engine.h"
#include "velvet/vs_ui.h"
#include "velvet/vs_gfx.h"

/* ---------------- Flash storage ----------------
 * Velvet Static has no use for the stock sample bank, so its first sectors
 * hold two save slots. Uploading samples with the M-VAVE workbench while this
 * firmware is installed overwrites them (the CRC then rejects the slot and the
 * default kit loads). */
#define VS_FLASH_BASE   ((uint32_t)GROOVE_SAMPLE_OFFSET)
#define VS_SLOT_SECTORS 3u
#define VS_SLOT_BYTES   (VS_SLOT_SECTORS * FM1_FLASH_SECTOR_BYTES)
#define VS_MAGIC        0x54564c56u   /* "VLVT": working copy (A/B) */
#define VS_PMAGIC       0x50564c56u   /* "VLVP": project slot */
#define VS_VERSION      8u   /* 8: song appended; v7, v6, v5 and v4 saves still load */
/* Layout: working copy A/B, then VS_SLOTS project slots. */
#define VS_PROJ_BASE    (VS_FLASH_BASE + 2u * VS_SLOT_BYTES)
_Static_assert(GROOVE_SAMPLE_OFFSET + (2u + VS_SLOTS) * 3u * 4096u <= GROOVE_LIBRARY_OFFSET,
               "project slots overlap the stock voice library");

struct vs_header { uint32_t magic, version, sequence, size, crc; };
_Static_assert(sizeof(struct vs_header) + sizeof(struct vs_state) <= VS_SLOT_BYTES, "save slot too small");

/* The save/load copy lives in the UI's shared scratch block (the boot fire
 * uses it only before any save can happen). */
#define save_buffer (*(struct vs_state *)vs_scratch)
_Static_assert(sizeof(struct vs_state) <= VS_SCRATCH_BYTES, "save copy exceeds scratch");
static uint32_t save_sequence;

static int record_read(uint32_t at, uint32_t magic, struct vs_header *h, struct vs_state *s)
{
    if (fm1_flash_read(at, h, sizeof *h) != FM1_FLASH_OK) return -1;
    if (h->magic != magic) return -1;
    size_t bytes;
    if (h->version == VS_VERSION && h->size == sizeof *s) bytes = sizeof *s;
    else if (h->version == 7u && h->size == VS_STATE_V7_BYTES) bytes = VS_STATE_V7_BYTES;
    else if (h->version == 6u && h->size == VS_STATE_V6_BYTES) bytes = VS_STATE_V6_BYTES;
    else if (h->version == 5u && h->size == VS_STATE_V5_BYTES) bytes = VS_STATE_V5_BYTES;   /* older saves */
    else if (h->version == 4u && h->size == VS_STATE_V4_BYTES) bytes = VS_STATE_V4_BYTES;
    else return -1;
    if (fm1_flash_read(at + sizeof *h, s, bytes) != FM1_FLASH_OK) return -1;
    if (vs_crc32(s, bytes) != h->crc) return -1;
    if (bytes < VS_STATE_V5_BYTES) for (unsigned t = 0; t < VS_TRACKS; ++t) s->bass[t] = 0;   /* v4: flat */
    if (bytes < VS_STATE_V6_BYTES) s->fx_on = 0xff;     /* before routing: every track reached the FX */
    if (bytes < sizeof *s) { s->song_len = 0; s->song_on = 0; s->song_stop = 0; }   /* before songs */
    if (bytes < VS_STATE_V7_BYTES)                      /* before locks: none */
        for (unsigned q = 0; q < VS_PATTERNS; ++q) for (unsigned i = 0; i < VS_LOCKS; ++i) s->lock[q][i].step = 0xff;
    if (!vs_state_valid(s)) return -1;
    return 0;
}
static int slot_read(unsigned slot, struct vs_header *h, struct vs_state *s)
{
    return record_read(VS_FLASH_BASE + slot * VS_SLOT_BYTES, VS_MAGIC, h, s);
}

static void storage_load(void)
{
    struct vs_header h[2];
    int ok0 = slot_read(0, &h[0], &save_buffer) == 0;
    uint32_t seq0 = ok0 ? h[0].sequence : 0;
    struct vs_state *s = vs_state();
    if (ok0) *s = save_buffer;
    int ok1 = slot_read(1, &h[1], &save_buffer) == 0;
    if (ok1 && (!ok0 || (int32_t)(h[1].sequence - seq0) > 0)) { *s = save_buffer; save_sequence = h[1].sequence; }
    else save_sequence = seq0;
    if (ok0 || ok1) vs_engine_apply_all();
}

static int storage_write(uint32_t at, uint32_t magic, uint32_t sequence);
static int storage_save(void)
{
    if (fm1_flash_size() < VS_FLASH_BASE + 2u * VS_SLOT_BYTES) return -1;
    save_buffer = *vs_state();                 /* stable copy: the audio side may change "current" */
    unsigned slot = (save_sequence + 1u) & 1u; /* alternate: the other slot survives a power cut */
    uint32_t at = VS_FLASH_BASE + slot * VS_SLOT_BYTES;
    vs_flash_busy(1);                          /* audio side: no Flash-resident setup now */
    int r = storage_write(at, VS_MAGIC, save_sequence + 1u);
    vs_flash_busy(0);
    if (r == 0) save_sequence += 1u;
    return r;
}

static int storage_write(uint32_t at, uint32_t magic, uint32_t sequence)
{
    for (unsigned k = 0; k < VS_SLOT_SECTORS; ++k)
        if (fm1_flash_erase(at + k * FM1_FLASH_SECTOR_BYTES) != FM1_FLASH_OK) return -1;
    struct vs_header h = { 0xffffffffu, VS_VERSION, sequence, sizeof save_buffer,
                           vs_crc32(&save_buffer, sizeof save_buffer) };
    if (fm1_flash_write(at + sizeof h, &save_buffer, sizeof save_buffer) != FM1_FLASH_OK) return -1;
    if (fm1_flash_write(at, &h, sizeof h) != FM1_FLASH_OK) return -1;
    /* commit last: an interrupted write leaves no valid magic */
    if (fm1_flash_write(at, &magic, sizeof magic) != FM1_FLASH_OK) return -1;
    return 0;
}

/* ---------------- Project slots ---------------- */
static int project_save(unsigned slot)
{
    if (slot >= VS_SLOTS) return -1;
    vs_state()->slot = (uint8_t)slot;
    save_buffer = *vs_state();
    vs_flash_busy(1);
    int r = storage_write(VS_PROJ_BASE + slot * VS_SLOT_BYTES, VS_PMAGIC, 0);
    vs_flash_busy(0);
    if (r == 0) r = storage_save();            /* working copy: boot comes back here */
    return r;
}

static int project_load(unsigned slot)
{
    struct vs_header h;
    if (slot >= VS_SLOTS) return -1;
    if (record_read(VS_PROJ_BASE + slot * VS_SLOT_BYTES, VS_PMAGIC, &h, &save_buffer) != 0) return -1;
    save_buffer.slot = (uint8_t)slot;
    *vs_state() = save_buffer;
    vs_engine_apply_all();
    return storage_save();
}

static int project_erase(unsigned slot)
{
    if (slot >= VS_SLOTS) return -1;
    vs_flash_busy(1);
    int r = fm1_flash_erase(VS_PROJ_BASE + slot * VS_SLOT_BYTES) == FM1_FLASH_OK ? 0 : -1;  /* header sector */
    vs_flash_busy(0);
    return r;
}

static int project_info(unsigned slot, char name[13])
{
    struct vs_header h;
    uint32_t at = VS_PROJ_BASE + slot * VS_SLOT_BYTES;
    name[0] = 0;
    if (slot >= VS_SLOTS || fm1_flash_read(at, &h, sizeof h) != FM1_FLASH_OK) return 0;
    if (h.magic != VS_PMAGIC) return 0;
    if (!(h.version == VS_VERSION && h.size == sizeof(struct vs_state)) &&
        !(h.version == 7u && h.size == VS_STATE_V7_BYTES) &&
        !(h.version == 6u && h.size == VS_STATE_V6_BYTES) &&
        !(h.version == 5u && h.size == VS_STATE_V5_BYTES) &&
        !(h.version == 4u && h.size == VS_STATE_V4_BYTES)) return 0;
    char raw[VS_NAME_LEN];
    if (fm1_flash_read(at + sizeof h + offsetof(struct vs_state, name), raw, sizeof raw) != FM1_FLASH_OK) return 0;
    int n = VS_NAME_LEN;
    while (n > 0 && raw[n - 1] == ' ') --n;     /* trim */
    for (int i = 0; i < n; ++i) name[i] = (raw[i] >= 0x20 && raw[i] <= 0x5f) ? raw[i] : '?';
    name[n] = 0;
    return 1;
}

/* ---------------- MIDI (routing task) ----------------
 * Notes 36..43 on any channel play tracks 1..8. Start/Continue/Stop and MMC
 * drive the transport. External clock sync is not implemented yet. */
void vs_device_midi(const uint8_t *m, size_t n)
{
    if (!m || !n) return;
    uint8_t status = m[0];
    if (status == 0xfa || status == 0xfb) { vs_transport(1); return; }
    if (status == 0xfc) { vs_transport(0); return; }
    if ((status & 0xf0) == 0x90 && n >= 3 && m[2]) {
        unsigned note = m[1];
        if (note >= 36 && note < 36 + VS_TRACKS) vs_trigger_midi(note - 36, m[2]);
    }
}

void groove_screen_mmc(unsigned command)
{
    if (command == 1) vs_transport(0);           /* MMC stop */
    else if (command == 2 || command == 3) vs_transport(1); /* play / deferred play */
}
void groove_screen_tap(uint32_t now) { (void)now; }

/* ---------------- Boot progress stripes ----------------
 * Diagnostics until the first frame is on screen: one 8-pixel stripe per
 * startup step, top to bottom. The first full frame paints over them.
 *   dark red: init entered   orange: engine   yellow: storage   green: UI
 *   blue: main loop reached  white: first frame drawn (about to stream) */
static uint8_t first_frame_sent;
static void progress(unsigned step, uint16_t rgb565)
{
    if (first_frame_sent || fm1_screen_pending() > 0) return;
    fm1_screen_fill(0, step * 8u, FM1_SCREEN_WIDTH, 8, rgb565);
}

/* ---------------- LCD streaming ---------------- */
#define BAND_ROWS 16u
_Static_assert(FM1_SCREEN_WIDTH * BAND_ROWS <= FM1_SCREEN_DMA_PIXELS, "band too large");
/* One band buffer: a band is only refilled once the previous DMA has finished. */
static uint16_t band_buf[FM1_SCREEN_WIDTH * BAND_ROWS] __attribute__((aligned(4)));
static int band_next = -1;          /* next band to send, -1 when idle */
static uint32_t frame_at;

static void band_fill(uint16_t *buf, unsigned band)
{
    for (unsigned r = 0; r < BAND_ROWS; ++r)
        vs_gfx_row_rgb565((int)(band * BAND_ROWS + r), &buf[r * FM1_SCREEN_WIDTH]);
}

static void lcd_pump(uint32_t now)
{
    if (band_next < 0) {
        if (now - frame_at < 40u) return;      /* ~25 fps ceiling */
        frame_at = now;
        vs_ui_draw(now);
        if (!first_frame_sent) { progress(5, 0xFFFF); first_frame_sent = 1; }   /* white */
        band_next = 0;
    }
    /* Submit as many bands as the DMA accepts this call. */
    while (band_next >= 0) {
        int pending = fm1_screen_pending();
        if (pending > 0) return;              /* still busy: come back next call */
        uint16_t *buf = band_buf;
        band_fill(buf, (unsigned)band_next);
        int r = fm1_screen_submit(0, (unsigned)band_next * BAND_ROWS, FM1_SCREEN_WIDTH, BAND_ROWS,
                                  buf, FM1_SCREEN_WIDTH * BAND_ROWS);
        if (r == 1) return;                   /* busy, buffer untouched: retry later */
        if (r < 0) { band_next = -1; return; }/* transport error: drop this frame */
        if (++band_next >= (int)(FM1_SCREEN_HEIGHT / BAND_ROWS)) band_next = -1;
    }
}

/* ---------------- LEDs ---------------- */
static uint8_t led_shown[41];
static void leds_update(void)
{
    uint8_t want[41];
    vs_ui_leds(want);
    for (unsigned i = 0; i < 41; ++i)
        if (want[i] != led_shown[i]) { fm1_led_set(i, want[i]); led_shown[i] = want[i]; }
}

/* ---------------- Health ---------------- */
static uint32_t health_at, overruns_seen;
static void health_check(uint32_t now)
{
    if (now - health_at < 500u) return;
    health_at = now;
    struct fm1_audio_stats a;
    fm1_audio_stats_read(&a);
    if (a.overruns != overruns_seen) {
        overruns_seen = a.overruns;
        vs_ui_notice("AUDIO OVERLOAD", now, 1500);
    }
}

/* ---------------- SDK link contract ----------------
 * fm1_open's Build.ps1 (hash-pinned) requires these runtime symbols to be in
 * the image. The stock screen reached them through its Bluetooth menu; this
 * one does not, so keep them referenced or the linker drops them. */
void *volatile vs_sdk_keep;
static void sdk_keep(void)
{
    static void *const keep[] = {
        (void *)fm1_ble_set_role, (void *)fm1_ble_scan, (void *)fm1_ble_connect,
        (void *)fm1_ble_disconnect, (void *)fm1_ble_get_status, (void *)fm1_ble_get_device,
        (void *)fm1_ble_forget_bonds, (void *)fm1_bluetooth_configure, (void *)fm1_bluetooth_get_status,
    };
    for (unsigned i = 0; i < sizeof keep / sizeof keep[0]; ++i) vs_sdk_keep = keep[i];
}

/* ---------------- SDK entry points ---------------- */
void groove_screen_init(void)
{
    sdk_keep();
    fm1_controls_init();
    for (unsigned key = 0; key < 41; ++key) fm1_led_set(key, 0);
    memset(led_shown, 0, sizeof led_shown);
    fm1_screen_init();
    fm1_screen_fill(0, 0, FM1_SCREEN_WIDTH, FM1_SCREEN_HEIGHT, 0x3800);   /* sign of life: dark red */
    vs_engine_init();
    progress(1, 0xFC00);                       /* orange */
    storage_load();
    progress(2, 0xFFE0);                       /* yellow */
    static const struct vs_ui_hooks hooks = { storage_save, project_save, project_load, project_erase, project_info };
    vs_ui_init(&hooks);
    progress(3, 0x07E0);                       /* green */
    struct fm1_audio_stats a;
    fm1_audio_stats_read(&a);
    overruns_seen = a.overruns;
    health_at = frame_at = fm1_millis();
    band_next = -1;
}

void groove_screen_control(void)
{
    static uint8_t entered;
    if (!entered) { entered = 1; progress(4, 0x001F); }   /* blue */
    struct fm1_controls c;
    fm1_controls_read(&c);
    struct vs_input in;
    in.keys = c.keys;
    in.buttons = c.buttons;
    for (unsigned i = 0; i < 7; ++i) in.enc[i] = c.encoders[i];
    in.knob = c.knob;
    uint32_t now = fm1_millis();
    /* MASTER knob -> SDK output level. The output stage scales by this, so
     * without it the FM-1 is silent (the stock screen did the same). */
    if (groove_master_update(c.knob)) {
        char note[16] = "VOLUME ";
        unsigned level = fm1_engine_output_level() * 100u / 127u, n = 7;
        if (level >= 100) note[n++] = '1';
        if (level >= 10) note[n++] = (char)('0' + (level / 10) % 10);
        note[n++] = (char)('0' + level % 10); note[n] = 0;
        vs_ui_notice(note, now, 900);
    }
    vs_ui_update(&in, now);
    leds_update();
    health_check(now);
    lcd_pump(now);
}
