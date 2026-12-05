/* Host test: drive the UI through a simulated panel and dump each screen as
 * raw RGBA (240x240) for inspection. */
#include <stdio.h>
#include <string.h>
#include "../engine/vs_engine.h"
#include "../ui/vs_ui.h"
#include "../ui/vs_gfx.h"

static uint32_t now;
static struct vs_input in;
static int32_t audio[256];

static void tick_ms(unsigned ms)
{
    /* ~2.9 ms per audio block */
    for (unsigned t = 0; t < ms; t += 3) {
        vs_render(audio, 128); now += 3;
        if (t % 33u == 0) vs_ui_draw(now);   /* keep animations running as on hardware */
    }
}
static void step(void) { vs_ui_update(&in, now); memset(in.enc, 0, sizeof in.enc); tick_ms(30); }
static void press_button(int b) { in.buttons |= 1u << b; step(); in.buttons &= ~(1u << b); step(); }
static void dump(const char *name)
{
    vs_ui_draw(now);
    char path[128]; snprintf(path, sizeof path, "build/screen_%s.rgba", name);
    FILE *f = fopen(path, "wb");
    uint8_t row[VS_W * 4];
    for (int y = 0; y < VS_H; ++y) { vs_gfx_row_rgba(y, row); fwrite(row, 1, sizeof row, f); }
    fclose(f);
}
static int fake_save(void) { return 0; }

int main(void)
{
    vs_engine_init();
    struct vs_ui_hooks h = { fake_save };
    vs_ui_init(&h);
    in.knob = 600;
    step();
    /* boot sequence: draw every frame so the fire evolves as on hardware */
    const struct { uint32_t at; const char *name; } boots[] = {
        { 1000, "boot_a" }, { 1600, "boot_b" }, { 2150, "boot_c" }, { 2600, "boot_d" }, { 3500, "boot_e" } };
    unsigned bi = 0;
    for (now = 0; now <= 3600; now += 33) {
        vs_ui_draw(now);
        if (bi < 5 && now >= boots[bi].at) { dump(boots[bi].name); ++bi; }
    }
    now = 4300; step();
    press_button(VS_B_PLAY);
    tick_ms(1800);
    dump("seq");
    press_button(VS_B_ENV);              /* sound: BODY */
    tick_ms(400); dump("sound_body");
    press_button(VS_B_ENV); in.enc[2] = 70; step(); tick_ms(300); dump("sound_shape");
    press_button(VS_B_ENV); press_button(VS_B_ENV); press_button(VS_B_ENV); press_button(VS_B_ENV); /* SHAPE -> DIRT */
    in.enc[3] = 1; step();               /* TYPE -> HARD */
    in.enc[4] = 60; step();              /* SHAPE: dead zone */
    tick_ms(400); dump("sound_dirt");
    in.enc[3] = 1; step(); in.enc[4] = -20; step(); in.enc[2] = 30; step();   /* FOLD, more drive */
    tick_ms(200); dump("sound_fold");
    press_button(VS_B_ENV);              /* GRIT */
    in.enc[2] = 90; step();              /* bits */
    tick_ms(200); dump("sound_grit");
    press_button(VS_B_FX); press_button(VS_B_FX); press_button(VS_B_FX); press_button(VS_B_FX); /* M.DIRT */
    tick_ms(300); dump("fx_mdirt");
    press_button(VS_B_GLO);
    tick_ms(300); dump("glo");
    /* live mode + mute + accent edit on SEQ */
    press_button(VS_B_SEQ);
    press_button(VS_B_REC);
    in.buttons |= 1u << VS_B_EDIT; in.keys |= 1u << 5; step(); in.keys = 0; step(); in.buttons = 0; step(); /* mute CLNG */
    tick_ms(200); dump("seq_live");
    /* easter eggs: all three performance keys, pattern 13 */
    in.keys = (1u << 20) | (1u << 22) | (1u << 25); step(); tick_ms(300); dump("egg_seam"); in.keys = 0; step();
    in.buttons = 1u << VS_B_HOME; in.keys = 1u << 21; step(); in.keys = 0; step(); in.buttons = 0; step();
    tick_ms(600); dump("egg_13");
    printf("ok\n");
    return 0;
}
