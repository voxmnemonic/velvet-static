/* Host test: HOLD + SUB make a long sustained kick. */
#include <stdio.h>
#include <math.h>
#include "../engine/vs_engine.h"
int main(void)
{
    vs_engine_init();
    for (unsigned t = 0; t < VS_TRACKS; ++t) { vs_param_set(t, VS_DLY, 0); vs_param_set(t, VS_VRB, 0); }
    vs_param_set(0, VS_HOLD, 90); vs_param_set(0, VS_DECAY, 105); vs_param_set(0, VS_SUB, 70);
    int32_t b[256];
    vs_trigger(0, 127);
    int last = 0; double first = 0;
    FILE *f = fopen("build/long_kick.raw", "wb");
    for (int i = 0; i < 344 * 5; ++i) {
        vs_render(b, 128);
        double pk = 0; for (int k = 0; k < 256; ++k) { double x = fabs(b[k] / 8388608.0); if (x > pk) pk = x; }
        if (i < 10 && pk > first) first = pk;
        if (pk > first * 0.1) last = i;                        /* within 20 dB of the hit */
        for (int k = 0; k < 256; k += 2) { short s = (short)(b[k] / 256); fwrite(&s, 2, 1, f); }
    }
    fclose(f);
    printf("long kick: peak %.2f, stays within 20 dB for %.0f ms\n", first, (last + 1) * 128 * 1000.0 / VS_SR);
    return 0;
}
