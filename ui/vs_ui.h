/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Velvet Static: panel logic and screens. Platform-neutral. */
#ifndef VS_UI_H
#define VS_UI_H
#include <stdint.h>

/* Same shape as the FM-1 panel read (struct fm1_controls). */
struct vs_input {
    uint32_t keys;        /* bits 0..26: F3..G5 */
    uint32_t buttons;     /* bits 0..13, order below */
    int16_t enc[7];       /* detents since last read */
    uint16_t knob;        /* 0..1023 */
};

/* FM-1 button order (from the stock firmware's panel enum). */
enum {
    VS_B_OCT_DOWN, VS_B_OCT_UP, VS_B_FX, VS_B_SCL, VS_B_ENV, VS_B_LFO, VS_B_EDIT,
    VS_B_GLO, VS_B_HOME, VS_B_SAVE, VS_B_ARP, VS_B_SEQ, VS_B_PLAY, VS_B_REC
};

/* Platform storage. Project slots 0..VS_SLOTS-1 hold a whole project
 * (kit, patterns, FX, tempo, name). All return 0 on success. */
struct vs_ui_hooks {
    int (*save)(void);                               /* working copy (restored at boot) */
    int (*slot_save)(unsigned slot);
    int (*slot_load)(unsigned slot);
    int (*slot_erase)(unsigned slot);
    int (*slot_info)(unsigned slot, char name[13]);  /* 1 used, 0 empty */
};

void vs_ui_init(const struct vs_ui_hooks *hooks);
void vs_ui_update(const struct vs_input *in, uint32_t now_ms);
void vs_ui_draw(uint32_t now_ms);
/* LED state: indexes 0..13 buttons, 14..40 note keys (FM-1 numbering). */
void vs_ui_leds(uint8_t out[41]);
void vs_ui_notice(const char *text, uint32_t now_ms, uint32_t duration_ms);

#endif
