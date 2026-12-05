/* Host test: trigger each drum alone, write one WAV per track and report its
 * peak, attack and decay so the kit can be checked without listening. */
#include <stdio.h>
#include <math.h>
#include <string.h>
#include "../engine/vs_engine.h"

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : ".";
    vs_engine_init();
    struct vs_state *s = vs_state();
    /* dry kit: no sends so the FX tails don't blur the measurement */
    for (unsigned t = 0; t < VS_TRACKS; ++t) {
        vs_param_set(t, VS_CHO, 0); vs_param_set(t, VS_DLY, 0); vs_param_set(t, VS_VRB, 0);
    }
    (void)s;
    static float mono[VS_SR];
    int32_t buf[256];
    printf("%-5s %6s %8s %8s %8s %9s\n", "track", "peak", "pk_ms", "-20dB_ms", "-40dB_ms", "zc/10ms");
    for (unsigned t = 0; t < VS_TRACKS; ++t) {
        for (int k = 0; k < 40; ++k) vs_render(buf, 128);         /* settle */
        vs_trigger(t, 127);
        unsigned n = 0;
        while (n + 128 <= VS_SR) {
            vs_render(buf, 128);
            for (int i = 0; i < 128; ++i) mono[n + i] = (buf[2 * i] + buf[2 * i + 1]) / 16777216.0f;
            n += 128;
        }
        float peak = 0; unsigned pk_at = 0;
        for (unsigned i = 0; i < n; ++i) if (fabsf(mono[i]) > peak) { peak = fabsf(mono[i]); pk_at = i; }
        /* envelope via 5 ms windows */
        int t20 = -1, t40 = -1;
        for (unsigned i = pk_at; i + 220 < n; i += 220) {
            float m = 0; for (int k = 0; k < 220; ++k) if (fabsf(mono[i + k]) > m) m = fabsf(mono[i + k]);
            if (t20 < 0 && m < peak * 0.1f) t20 = (int)(i * 1000 / VS_SR);
            if (t40 < 0 && m < peak * 0.01f) { t40 = (int)(i * 1000 / VS_SR); break; }
        }
        /* zero crossings in the 10 ms after peak, a crude brightness gauge */
        int zc = 0; for (unsigned i = pk_at; i < pk_at + 441 && i + 1 < n; ++i) if ((mono[i] < 0) != (mono[i + 1] < 0)) ++zc;
        printf("%-5s %6.3f %8.1f %8d %8d %9d\n", vs_track_name(t), peak, pk_at * 1000.0 / VS_SR, t20, t40, zc);
        char path[256]; snprintf(path, sizeof path, "%s/hit_%u_%s.wav", dir, t + 1, vs_track_name(t));
        FILE *f = fopen(path, "wb");
        unsigned data = n * 2, rate = VS_SR, v; unsigned short h;
        fwrite("RIFF", 1, 4, f); v = 36 + data; fwrite(&v, 4, 1, f); fwrite("WAVEfmt ", 1, 8, f);
        v = 16; fwrite(&v, 4, 1, f); h = 1; fwrite(&h, 2, 1, f); fwrite(&h, 2, 1, f);
        fwrite(&rate, 4, 1, f); v = rate * 2; fwrite(&v, 4, 1, f); h = 2; fwrite(&h, 2, 1, f); h = 16; fwrite(&h, 2, 1, f);
        fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
        for (unsigned i = 0; i < n; ++i) { short x = (short)(mono[i] * 32767); fwrite(&x, 2, 1, f); }
        fclose(f);
    }
    return 0;
}
