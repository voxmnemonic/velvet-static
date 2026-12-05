/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Velvet Static: WebAssembly bindings for the browser preview.
 * The engine and UI are the exact sources the firmware uses. */
#include <stdint.h>
#include <stddef.h>
#include "../engine/vs_engine.h"
#include "../ui/vs_ui.h"
#include "../ui/vs_gfx.h"

#define EXPORT __attribute__((visibility("default")))

/* freestanding libc pieces the compiler may call */
void *memcpy(void *d, const void *s, size_t n) { uint8_t *a = d; const uint8_t *b = s; while (n--) *a++ = *b++; return d; }
void *memset(void *d, int c, size_t n) { uint8_t *a = d; while (n--) *a++ = (uint8_t)c; return d; }
void *memmove(void *d, const void *s, size_t n)
{
    uint8_t *a = d; const uint8_t *b = s;
    if (a < b) while (n--) *a++ = *b++; else { a += n; b += n; while (n--) *--a = *--b; }
    return d;
}

static uint8_t rgba[VS_W * VS_H * 4];
static int32_t audio[FM1_BLOCK_WORDS_WEB];
static uint8_t leds[41];
static struct vs_state saved;
static int saved_dirty;

static int web_save(void) { saved = *vs_state(); saved_dirty = 1; return 0; }

/* Project slots: kept here and persisted by the page (localStorage). */
static struct { uint8_t used[VS_SLOTS]; struct vs_state st[VS_SLOTS]; } slots;
static int slots_dirty;
static int web_slot_save(unsigned i)
{
    if (i >= VS_SLOTS) return -1;
    vs_state()->slot = (uint8_t)i;
    slots.st[i] = *vs_state(); slots.used[i] = 1; slots_dirty = 1;
    return web_save();
}
static int web_slot_load(unsigned i)
{
    if (i >= VS_SLOTS || !slots.used[i] || !vs_state_valid(&slots.st[i])) return -1;
    *vs_state() = slots.st[i]; vs_state()->slot = (uint8_t)i;
    vs_engine_apply_all();
    return web_save();
}
static int web_slot_erase(unsigned i) { if (i >= VS_SLOTS) return -1; slots.used[i] = 0; slots_dirty = 1; return 0; }
static int web_slot_info(unsigned i, char name[13])
{
    name[0] = 0;
    if (i >= VS_SLOTS || !slots.used[i]) return 0;
    int n = VS_NAME_LEN; while (n > 0 && slots.st[i].name[n - 1] == ' ') --n;
    for (int k = 0; k < n; ++k) name[k] = slots.st[i].name[k];
    name[n] = 0;
    return 1;
}
EXPORT uint8_t *vsw_slots_ptr(void) { return (uint8_t *)&slots; }
EXPORT int vsw_slots_size(void) { return (int)sizeof slots; }
EXPORT int vsw_slots_dirty(void) { int d = slots_dirty; slots_dirty = 0; return d; }

EXPORT void vsw_init(void)
{
    vs_engine_init();
    struct vs_ui_hooks h = { web_save, web_slot_save, web_slot_load, web_slot_erase, web_slot_info };
    vs_ui_init(&h);
}
EXPORT void vsw_update(uint32_t keys, uint32_t buttons, int e0, int e1, int e2, int e3,
                       int e4, int e5, int e6, int knob, uint32_t now)
{
    struct vs_input in = { keys, buttons, { (int16_t)e0, (int16_t)e1, (int16_t)e2, (int16_t)e3,
                           (int16_t)e4, (int16_t)e5, (int16_t)e6 }, (uint16_t)knob };
    vs_ui_update(&in, now);
}
EXPORT uint8_t *vsw_draw(uint32_t now)
{
    vs_ui_draw(now);
    for (int y = 0; y < VS_H; ++y) vs_gfx_row_rgba(y, &rgba[y * VS_W * 4]);
    return rgba;
}
EXPORT int32_t *vsw_render(void) { vs_render(audio, 128); return audio; }
EXPORT uint8_t *vsw_leds(void) { vs_ui_leds(leds); return leds; }
/* Save/restore through the page's own storage. */
EXPORT int vsw_saved_dirty(void) { int d = saved_dirty; saved_dirty = 0; return d; }
EXPORT uint8_t *vsw_state_ptr(void) { return (uint8_t *)&saved; }
EXPORT int vsw_state_size(void) { return (int)sizeof saved; }
EXPORT int vsw_state_load(void)
{
    if (!vs_state_valid(&saved)) return -1;
    *vs_state() = saved;
    vs_engine_apply_all();
    return 0;
}
/* Read-back for tests: flags of one step in the current pattern. */
EXPORT int vsw_step(int track, int step)
{
    struct vs_state *s = vs_state();
    if (track < 0 || track >= VS_TRACKS || step < 0 || step >= VS_MAX_STEPS) return -1;
    return s->pattern[s->current].steps[track][step];
}
