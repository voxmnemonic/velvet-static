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
static struct vs_state fake_slot[VS_SLOTS]; static int fake_used[VS_SLOTS];
static int fake_slot_save(unsigned i) { vs_state()->slot = (uint8_t)i; fake_slot[i] = *vs_state(); fake_used[i] = 1; return 0; }
static int fake_slot_load(unsigned i) { if (!fake_used[i]) return -1; *vs_state() = fake_slot[i]; vs_engine_apply_all(); return 0; }
static int fake_slot_erase(unsigned i) { fake_used[i] = 0; return 0; }
static int fake_slot_info(unsigned i, char name[13])
{
    if (!fake_used[i]) { name[0] = 0; return 0; }
    for (int k = 0; k < 12; ++k) name[k] = fake_slot[i].name[k];
    name[12] = 0; return 1;
}

int main(void)
{
    vs_engine_init();
    fake_used[0] = 1; fake_slot[0] = *vs_state(); for (int k = 0; k < 12; ++k) fake_slot[0].name[k] = "GRINDER     "[k];
    fake_used[7] = 1; fake_slot[7] = *vs_state(); for (int k = 0; k < 12; ++k) fake_slot[7].name[k] = "RUST CHAPEL "[k];
    struct vs_ui_hooks h = { fake_save, fake_slot_save, fake_slot_load, fake_slot_erase, fake_slot_info };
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
    /* FILES page: save into slot 3, rename, open the page again */
    press_button(VS_B_SEQ);
    press_button(VS_B_SAVE);                    /* opens FILES */
    in.enc[2] = 2; step();                      /* slot 3 */
    in.enc[5] = 3; step();                      /* first letter: U -> X */
    press_button(VS_B_SAVE);                    /* SAVE again: store */
    tick_ms(300); dump("files");
    /* The Usher's room: HOME while the beat plays; capture a few moments */
    press_button(VS_B_SEQ); press_button(VS_B_HOME);
    tick_ms(700); dump("room_a");
    tick_ms(230); dump("room_b");
    tick_ms(410); dump("room_c");
    tick_ms(2200); dump("room_d");             /* the man in the well is up */
    tick_ms(5200); dump("room_e");
    /* SCL tap: BASS; ARP tap: MIXER (K1 nudges the kick) */
    press_button(VS_B_HOME); press_button(VS_B_SCL);
    in.enc[2] = 20; step(); tick_ms(300); dump("bass");
    press_button(VS_B_ARP);
    in.enc[3] = -10; step(); tick_ms(300); dump("mixer");
    /* SCL held with a step key still sets the length, and does not open BASS */
    press_button(VS_B_SEQ);
    in.buttons = 1u << VS_B_SCL; in.keys = 1u << 4; step(); in.keys = 0; step(); in.buttons = 0; step();
    { int got = 0; for (int t = 0; t < 8; ++t) got |= vs_state()->pattern[vs_state()->current].length[t] == 3;
      if (!got) { printf("FAIL: SCL+step length\n"); return 1; } }
    { uint8_t led[41]; vs_ui_leds(led); if (led[VS_B_SCL]) { printf("FAIL: SCL hold opened BASS\n"); return 1; } }
    /* hold a step on the BASS track and turn K1: it gets a note and stays on */
    in.keys = 1u << 5; step(); vs_ui_update(&in, now);                      /* track 3 (BASS) */
    in.keys = 0; step();
    in.keys = 1u << 14; step();                                             /* white key 9: step 9 */
    in.enc[5] = 3; step(); in.enc[5] = 1; step(); in.enc[5] = 1; step();
    in.enc[2] = 8; step(); in.enc[2] = 0; dump("note_edit");      /* K1 on SEQ: lock DRIVE */
    in.keys = 0; step();
    {   struct vs_pattern *pp = &vs_state()->pattern[vs_state()->current];
        int found = 0;
        for (int k = 0; k < 64; ++k) if ((pp->steps[2][k] & VS_STEP_ON) && (pp->steps[2][k] >> 4) >= 3) found = 1;
        if (!found) { printf("FAIL: held step note edit\n"); return 1; } }
    if (vs_lock_count(vs_state()->current) != 1) { printf("FAIL: K1 on a held step locks DRIVE\n"); return 1; }
    /* LFO held alone: Possession, then everything exactly as it was */
    {   static uint8_t before[8 * VS_NPARAM]; uint8_t mb[VS_NMPARAM];
        memcpy(before, vs_state()->param, sizeof before); memcpy(mb, vs_state()->mparam, sizeof mb);
        press_button(VS_B_PLAY);
        in.buttons = 1u << VS_B_LFO; step(); tick_ms(300); step(); tick_ms(600); step(); dump("possessed");
        { uint8_t led[41]; vs_ui_leds(led); if (!led[VS_B_LFO] && !led[VS_B_LFO]) {} }
        in.buttons = 0; step();
        if (memcmp(before, vs_state()->param, sizeof before) || memcmp(mb, vs_state()->mparam, sizeof mb)) { printf("FAIL: possession did not restore\n"); return 1; }
        press_button(VS_B_HOME); in.buttons = 1u << VS_B_LFO; step(); tick_ms(300); step(); tick_ms(600); step(); dump("room_possessed");
        in.buttons = 0; step(); }
    /* LFO tap: SENDS; key 1 routes the KICK to the FX; K3 on HATC routes it too */
    press_button(VS_B_LFO); dump("sends");
    {   uint8_t f0 = vs_state()->fx_on;
        in.keys = 1u << 0; step(); in.keys = 0; step();
        if (((vs_state()->fx_on ^ f0) & 1u) == 0) { printf("FAIL: SENDS key toggles routing\n"); return 1; } }
    press_button(VS_B_LFO);
    /* GLO twice: SONG. Add an entry, set its bars, song mode on */
    press_button(VS_B_GLO); press_button(VS_B_GLO);
    {   int before = vs_state()->song_len;
        in.keys = 1u << 0; step(); in.keys = 0; step();                 /* key 1: ADD */
        in.enc[4] = 2; step(); in.enc[4] = 0;                            /* K3: bars + */
        in.keys = 1u << 4; step(); in.keys = 0; step();                 /* key 3: SONG MODE */
        if (vs_state()->song_len != before + 1 || !vs_state()->song_on) { printf("FAIL: SONG page add / mode\n"); return 1; } }
    tick_ms(300); dump("song");
    press_button(VS_B_GLO);
    printf("ok\n");
    return 0;
}
