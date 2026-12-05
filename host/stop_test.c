/* Host test: after STOP, output must fall silent quickly. */
#include <stdio.h>
#include <math.h>
#include "../engine/vs_engine.h"
int main(void)
{
    vs_engine_init();
    int32_t b[256];
    vs_transport(1);
    for (int i = 0; i < 344 * 4; ++i) vs_render(b, 128);       /* ~4 s */
    vs_transport(0);
    int last_loud = -1;
    for (int i = 0; i < 344 * 8; ++i) {                          /* 8 s after stop */
        vs_render(b, 128);
        double pk = 0; for (int k = 0; k < 256; ++k) { double x = fabs(b[k] / 8388608.0); if (x > pk) pk = x; }
        if (pk > 0.001) last_loud = i;                           /* -60 dBFS */
    }
    double ms = (last_loud + 1) * 128 * 1000.0 / VS_SR;
    printf("sound after stop: %.0f ms\n", ms);
    return ms > 300.0;
}
