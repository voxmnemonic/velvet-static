/* Host check: one snare into the reverb, dry level off, 3 s of tail as a WAV.
 * reverb_tail out.wav [size 0..127] [damp 0..127] */
#include <stdio.h>
#include <stdlib.h>
#include "../engine/vs_engine.h"

int main(int argc, char **argv)
{
    vs_engine_init();
    for (unsigned t = 0; t < VS_TRACKS; ++t) {
        vs_param_set(t, VS_CHO, 0); vs_param_set(t, VS_DLY, 0); vs_param_set(t, VS_VRB, 0);
    }
    vs_param_set(1, VS_VRB, 127);
    vs_mparam_set(VS_M_RVRET, 127);
    if (argc > 2) vs_mparam_set(VS_M_RVSIZE, atoi(argv[2]));
    if (argc > 3) vs_mparam_set(VS_M_RVDAMP, atoi(argv[3]));
    int32_t buf[256];
    for (int k = 0; k < 40; ++k) vs_render(buf, 128);
    vs_trigger(1, 127);
    unsigned n = 3 * VS_SR / 128 * 128;
    FILE *f = fopen(argv[1], "wb");
    unsigned data = n * 4, rate = VS_SR, v; unsigned short h;
    fwrite("RIFF", 1, 4, f); v = 36 + data; fwrite(&v, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
    v = 16; fwrite(&v, 4, 1, f); h = 1; fwrite(&h, 2, 1, f); h = 2; fwrite(&h, 2, 1, f);
    fwrite(&rate, 4, 1, f); v = rate * 4; fwrite(&v, 4, 1, f); h = 4; fwrite(&h, 2, 1, f); h = 16; fwrite(&h, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
    for (unsigned i = 0; i < n; i += 128) {
        vs_render(buf, 128);
        for (int k = 0; k < 256; ++k) { int x = buf[k] >> 8; short s = (short)(x > 32767 ? 32767 : x < -32768 ? -32768 : x); fwrite(&s, 2, 1, f); }
    }
    fclose(f);
    return 0;
}
