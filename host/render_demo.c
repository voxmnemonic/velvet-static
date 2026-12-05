/* Host test: render the demo patterns to a WAV and report level/CPU stats. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <math.h>
#include "../engine/vs_engine.h"

static void wav_header(FILE *f, unsigned frames)
{
    unsigned data = frames * 4, rate = VS_SR;
    fwrite("RIFF", 1, 4, f); unsigned v = 36 + data; fwrite(&v, 4, 1, f);
    fwrite("WAVEfmt ", 1, 8, f); v = 16; fwrite(&v, 4, 1, f);
    unsigned short s = 1; fwrite(&s, 2, 1, f); s = 2; fwrite(&s, 2, 1, f);
    fwrite(&rate, 4, 1, f); v = rate * 4; fwrite(&v, 4, 1, f);
    s = 4; fwrite(&s, 2, 1, f); s = 16; fwrite(&s, 2, 1, f);
    fwrite("data", 1, 4, f); fwrite(&data, 4, 1, f);
}

int main(int argc, char **argv)
{
    const char *path = argc > 1 ? argv[1] : "demo.wav";
    float seconds = argc > 2 ? (float)atof(argv[2]) : 16.0f;
    vs_engine_init();
    unsigned blocks = (unsigned)(seconds * VS_SR / 128);
    FILE *f = fopen(path, "wb"); if (!f) return 1;
    wav_header(f, blocks * 128);
    int32_t buf[256]; int16_t pcm[256];
    double peak = 0, sumsq = 0; long clipped = 0, nan = 0;
    clock_t start = clock();
    vs_transport(1);
    for (unsigned b = 0; b < blocks; ++b) {
        /* half way: switch to pattern 2, then hold FILL for a bar near the end */
        if (b == blocks / 2) vs_pattern_select(1);
        if (b == blocks * 7 / 8) vs_perf(VS_PERF_FILL);
        vs_render(buf, 128);
        for (int i = 0; i < 256; ++i) {
            double x = buf[i] / 8388608.0;
            if (x != x) ++nan;
            if (fabs(x) > peak) peak = fabs(x);
            if (fabs(x) > 0.999) ++clipped;
            sumsq += x * x;
            pcm[i] = (int16_t)(x * 32767.0);
        }
        fwrite(pcm, 2, 256, f);
    }
    double cpu = (double)(clock() - start) / CLOCKS_PER_SEC;
    fclose(f);
    printf("wrote %s: %.1fs, peak %.3f, rms %.3f, clipped %ld, nan %ld\n", path, seconds,
           peak, sqrt(sumsq / (blocks * 256.0)), clipped, nan);
    printf("host CPU: %.3fs for %.1fs audio (%.2f%% realtime), %.2f us/block\n",
           cpu, seconds, cpu / seconds * 100.0, cpu / blocks * 1e6);
    return nan ? 2 : 0;
}
