/* Host test: firmware/screen.c storage against a simulated user partition.
 * Built with FM1_HOST_TEST and the fm1_open headers. */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "fm1.h"
#include "instrument.h"
#include "velvet/vs_engine.h"

static uint8_t part[536576];
static int fail_after = -1;     /* simulate power loss: fail the Nth write */
static int writes;
uint32_t fm1_flash_size(void) { return sizeof part; }
int fm1_flash_read(uint32_t o, void *d, size_t n) { if (o + n > sizeof part) return -1; memcpy(d, part + o, n); return 0; }
int fm1_flash_erase(uint32_t o) { if (o % 4096) return -1; memset(part + o, 0xff, 4096); return 0; }
int fm1_flash_write(uint32_t o, const void *d, size_t n)
{
    if (fail_after >= 0 && writes++ >= fail_after) return -2;
    const uint8_t *s = d;
    for (size_t i = 0; i < n; ++i) { if ((part[o + i] & s[i]) != s[i]) return -4; part[o + i] &= s[i]; }
    return 0;
}
/* panel/LCD stubs */
void fm1_controls_init(void) {}
void fm1_controls_read(struct fm1_controls *c) { memset(c, 0, sizeof *c); }
void fm1_led_set(unsigned k, int on) { (void)k; (void)on; }
void fm1_screen_init(void) {}
int fm1_screen_pending(void);
void fm1_screen_fill(unsigned x, unsigned y, unsigned w, unsigned h, uint16_t c) { (void)x; (void)y; (void)w; (void)h; (void)c; }
int fm1_screen_pending(void) { return 0; }
int fm1_screen_submit(unsigned x, unsigned y, unsigned w, unsigned h, uint16_t *p, size_t c) { (void)x;(void)y;(void)w;(void)h;(void)p;(void)c; return 0; }
uint32_t fm1_millis(void) { static uint32_t t; return t += 50; }
void fm1_audio_stats_read(struct fm1_audio_stats *s) { memset(s, 0, sizeof *s); }
/* Bluetooth API: only referenced (SDK link contract), never called here */
int fm1_ble_set_role(enum fm1_ble_role r) { (void)r; return 0; }
int fm1_ble_scan(void) { return 0; }
int fm1_ble_connect(unsigned i) { (void)i; return 0; }
int fm1_ble_disconnect(void) { return 0; }
int fm1_ble_forget_bonds(void) { return 0; }
void fm1_ble_get_status(struct fm1_ble_status *s) { memset(s, 0, sizeof *s); }
int fm1_ble_get_device(unsigned i, struct fm1_ble_device *d) { (void)i; memset(d, 0, sizeof *d); return -1; }
int fm1_bluetooth_configure(unsigned f) { (void)f; return 0; }
int groove_master_update(unsigned adc) { (void)adc; return 0; }
unsigned fm1_engine_output_level(void) { return 100; }
void fm1_bluetooth_get_status(struct fm1_bluetooth_status *s) { memset(s, 0, sizeof *s); }

/* the functions under test, plus the UI hook that calls save */
#include "../firmware/screen.c"

#define CHECK(c, msg) do { if (!(c)) { printf("FAIL: %s\n", msg); return 1; } } while (0)

int main(void)
{
    memset(part, 0xff, sizeof part);
    groove_screen_init();                                  /* blank flash: defaults */
    CHECK(vs_state()->param[0][VS_TUNE] == 20, "defaults on blank flash");
    vs_param_set(0, VS_TUNE, 77); vs_state()->pattern[3].steps[2][40] = 3;
    CHECK(storage_save() == 0, "save 1");
    vs_param_set(0, VS_TUNE, 88);
    CHECK(storage_save() == 0, "save 2 (other slot)");
    vs_engine_load_defaults();
    storage_load();
    CHECK(vs_state()->param[0][VS_TUNE] == 88, "newest slot wins");
    CHECK(vs_state()->pattern[3].steps[2][40] == 3, "pattern data round-trips");
    /* corrupt the newer slot's payload: CRC must reject it, older (77) loads */
    uint32_t newer = (save_sequence & 1u);
    uint8_t saved_byte = part[VS_FLASH_BASE + newer * VS_SLOT_BYTES + 100];
    part[VS_FLASH_BASE + newer * VS_SLOT_BYTES + 100] ^= 0x5a;
    vs_engine_load_defaults(); storage_load();
    CHECK(vs_state()->param[0][VS_TUNE] == 77, "corrupt slot rejected, older slot used");
    part[VS_FLASH_BASE + newer * VS_SLOT_BYTES + 100] = saved_byte;
    vs_engine_load_defaults(); storage_load();
    CHECK(vs_state()->param[0][VS_TUNE] == 88, "repaired slot is newest again");
    /* power cut during save 3: the newest complete save (88) must survive */
    vs_param_set(0, VS_TUNE, 99);
    for (int cut = 0; cut < 3; ++cut) {
        fail_after = cut; writes = 0;
        CHECK(storage_save() != 0, "interrupted save reports failure");
        fail_after = -1;
        vs_engine_load_defaults(); storage_load();
        CHECK(vs_state()->param[0][VS_TUNE] == 88, "previous save survives an interrupted write");
        vs_param_set(0, VS_TUNE, 99);
    }
    CHECK(storage_save() == 0, "save after recovery");
    vs_engine_load_defaults(); storage_load();
    CHECK(vs_state()->param[0][VS_TUNE] == 99, "new save loads");
    /* project slots: save two projects, load them back, clear one */
    struct vs_state *st = vs_state();
    vs_param_set(0, VS_TUNE, 11); memcpy(st->name, "INDUSTRY ONE", 12);
    CHECK(project_save(3) == 0, "project save slot 4");
    vs_param_set(0, VS_TUNE, 33); memcpy(st->name, "RUST TWO    ", 12);
    CHECK(project_save(9) == 0, "project save slot 10");
    char nm[13];
    CHECK(project_info(3, nm) == 1 && strcmp(nm, "INDUSTRY ONE") == 0, "slot info name");
    CHECK(project_info(9, nm) == 1 && strcmp(nm, "RUST TWO") == 0, "slot info trimmed name");
    CHECK(project_info(0, nm) == 0, "empty slot reports empty");
    CHECK(project_load(3) == 0 && st->param[0][VS_TUNE] == 11 && st->slot == 3, "load slot 4");
    CHECK(project_load(9) == 0 && st->param[0][VS_TUNE] == 33 && st->slot == 9, "load slot 10");
    vs_engine_load_defaults(); storage_load();
    CHECK(st->param[0][VS_TUNE] == 33 && st->slot == 9, "boot restores the last loaded project");
    CHECK(project_erase(3) == 0 && project_info(3, nm) == 0, "clear slot");
    CHECK(project_load(3) != 0, "cleared slot will not load");
    CHECK(project_info(9, nm) == 1, "other slot untouched");
    /* an older v4 project (no bass) still loads, with flat bass */
    {
        struct vs_header h4 = { VS_PMAGIC, 4u, 0, (uint32_t)VS_STATE_V4_BYTES, 0 };
        struct vs_state old = *st; old.param[0][VS_TUNE] = 77; old.slot = 5;
        memcpy(old.name, "OLD SAVE    ", 12);
        h4.crc = vs_crc32(&old, VS_STATE_V4_BYTES);
        uint32_t at = VS_PROJ_BASE + 5u * VS_SLOT_BYTES;
        memset(part + at, 0xff, VS_SLOT_BYTES);
        memcpy(part + at, &h4, sizeof h4); memcpy(part + at + sizeof h4, &old, VS_STATE_V4_BYTES);
        st->bass[0] = 99;
        CHECK(project_info(5, nm) == 1 && strcmp(nm, "OLD SAVE") == 0, "v4 slot listed");
        CHECK(project_load(5) == 0 && st->param[0][VS_TUNE] == 77 && st->bass[0] == 0, "v4 slot loads, bass flat");
        CHECK(st->fx_on == 0xff, "v4 slot: every track routed to the FX, as before");
    }
    /* a v5 project (bass, no FX routing) */
    {
        struct vs_header h5 = { VS_PMAGIC, 5u, 0, (uint32_t)VS_STATE_V5_BYTES, 0 };
        struct vs_state old = *st; old.param[0][VS_TUNE] = 66; old.bass[2] = 50; old.slot = 6;
        h5.crc = vs_crc32(&old, VS_STATE_V5_BYTES);
        uint32_t at = VS_PROJ_BASE + 6u * VS_SLOT_BYTES;
        memset(part + at, 0xff, VS_SLOT_BYTES);
        memcpy(part + at, &h5, sizeof h5); memcpy(part + at + sizeof h5, &old, VS_STATE_V5_BYTES);
        st->fx_on = 0;
        CHECK(project_load(6) == 0 && st->param[0][VS_TUNE] == 66 && st->bass[2] == 50 && st->fx_on == 0xff, "v5 slot loads");
        CHECK(vs_lock_count(0) == 0 && vs_lock_count(15) == 0, "v5 slot: no locks");
    }
    /* a v6 project (routing, no locks), then locks round-trip in a v7 save */
    {
        struct vs_header h6 = { VS_PMAGIC, 6u, 0, (uint32_t)VS_STATE_V6_BYTES, 0 };
        struct vs_state old = *st; old.fx_on = 0x21; old.slot = 7;
        h6.crc = vs_crc32(&old, VS_STATE_V6_BYTES);
        uint32_t at = VS_PROJ_BASE + 7u * VS_SLOT_BYTES;
        memset(part + at, 0xff, VS_SLOT_BYTES);
        memcpy(part + at, &h6, sizeof h6); memcpy(part + at + sizeof h6, &old, VS_STATE_V6_BYTES);
        vs_lock_set(0, 3, 1, VS_DRIVE, 99);
        CHECK(project_load(7) == 0 && st->fx_on == 0x21 && vs_lock_count(0) == 0, "v6 slot loads, no locks");
        CHECK(vs_lock_set(2, 5, 0, VS_DRIVE, 120) == 0 && vs_lock_set(2, 5, 0, VS_DTYPE, 40) == 0, "set locks");
        CHECK(project_save(8) == 0, "save with locks");
        vs_lock_clear(2, 0xff, 0);
        CHECK(project_load(8) == 0 && vs_lock_get(2, 5, 0, VS_DRIVE) == 120 && vs_lock_get(2, 5, 0, VS_DTYPE) == 40, "locks round-trip");
        for (int i = 0; i < VS_LOCKS - 2; ++i) vs_lock_set(2, (unsigned)(10 + i), 3, VS_DRIVE, i);
        CHECK(vs_lock_set(2, 60, 3, VS_DRIVE, 1) == -1, "pool full reported");
        /* a v7 project (locks, no song) loads with an empty song; v8 keeps the song */
        struct vs_header h7 = { VS_PMAGIC, 7u, 0, (uint32_t)VS_STATE_V7_BYTES, 0 };
        struct vs_state o7 = *st; o7.slot = 9;
        h7.crc = vs_crc32(&o7, VS_STATE_V7_BYTES);
        at = VS_PROJ_BASE + 9u * VS_SLOT_BYTES;
        memset(part + at, 0xff, VS_SLOT_BYTES);
        memcpy(part + at, &h7, sizeof h7); memcpy(part + at + sizeof h7, &o7, VS_STATE_V7_BYTES);
        CHECK(project_load(9) == 0 && st->song_len == 0 && !st->song_on && vs_lock_get(2, 5, 0, VS_DRIVE) == 120, "v7 slot loads, no song");
        st->song[0].pattern = 4; st->song[0].bars = 3; st->song[1].pattern = 1; st->song[1].bars = 1;
        st->song_len = 2; st->song_on = 1; st->song_stop = 1;
        CHECK(project_save(10) == 0, "save with a song");
        st->song_len = 0; st->song_on = 0;
        CHECK(project_load(10) == 0 && st->song_len == 2 && st->song_on && st->song_stop && st->song[0].bars == 3, "song round-trips");
    }
    /* MIDI routing */
    vs_device_midi((const uint8_t[]){0xfa}, 1);
    int32_t buf[256]; vs_render(buf, 128);
    CHECK(vs_running(), "MIDI start runs transport");
    vs_device_midi((const uint8_t[]){0xfc}, 1); vs_render(buf, 128);
    CHECK(!vs_running(), "MIDI stop");
    groove_screen_control(); groove_screen_control();
    printf("flash, project slots + MIDI glue: all checks passed (state %zu bytes, slot %u bytes)\n",
           sizeof(struct vs_state), (unsigned)VS_SLOT_BYTES);
    return 0;
}
