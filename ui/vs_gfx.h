/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Velvet Static: 8-bit palette framebuffer for the FM-1's 240x240 LCD. */
#ifndef VS_GFX_H
#define VS_GFX_H
#include <stdint.h>

#define VS_W 240
#define VS_H 240

enum vs_color {
    C_BLACK = 0,
    C_V1, C_V2, C_V3, C_V4, C_V5, C_V6, C_V7, C_V8, C_V9, C_V10,   /* velvet ramp */
    C_RED,                                                        /* hot red */
    C_B1, C_B2, C_B3, C_B4,                                       /* bone ramp */
    C_S1, C_S2, C_S3, C_S4,                                       /* static grays */
    C_FLASH, C_VOID,
    C_EMBER, C_FLAME,                                             /* fire */
    C_TEAR1, C_TEAR2, C_TEAR3,                                    /* blue light */
    C_MUD, C_DIRT,                                                /* pond dirt */
    VS_NCOLORS
};

extern uint8_t vs_fb[VS_W * VS_H];
/* One scratch block shared by things that never run at the same time:
 * the boot fire (boot only) and the platform's save/load copy. */
#define VS_SCRATCH_BYTES 8704
extern uint8_t vs_scratch[VS_SCRATCH_BYTES];

/* Effects applied while converting rows (scanlines, roll bar, flicker). */
struct vs_crt { int roll_y; int flicker; int invert; int shake; };
extern struct vs_crt vs_crt_state;

void vs_gfx_clear(uint8_t c);
void vs_gfx_rect(int x, int y, int w, int h, uint8_t c);
void vs_gfx_frame(int x, int y, int w, int h, uint8_t c);
void vs_gfx_hline(int x, int y, int w, uint8_t c);
void vs_gfx_vline(int x, int y, int h, uint8_t c);
void vs_gfx_pixel(int x, int y, uint8_t c);
void vs_gfx_line(int x0, int y0, int x1, int y1, uint8_t c);
int  vs_gfx_text(int x, int y, const char *s, uint8_t c, int scale);   /* returns end x */
int  vs_gfx_text_width(const char *s, int scale);
void vs_gfx_text_center(int cx, int y, const char *s, uint8_t c, int scale);
uint32_t vs_gfx_rand(void);

/* Convert row y to RGB565 / RGBA8888 with the CRT treatment. */
void vs_gfx_row_rgb565(int y, uint16_t *out);
void vs_gfx_row_rgba(int y, uint8_t *out);

/* Small integer sine for animation: phase 0..255 -> -127..127 */
int vs_gfx_isin(int phase);

#endif
