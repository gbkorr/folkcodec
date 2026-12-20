/* SPDX-License-Identifier: MIT
 *
 * The command-line tool's resampler (cli/resample.c): output length, zero
 * delay (a sine comes out with the phase it had at time 0), passband level,
 * stopband attenuation above 8 kHz, images when upsampling, a constant
 * input staying constant, and the interpolated-phase path for a rate that
 * shares no factor with 16000.
 */
#include "resample.h"
#include "test_util.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#define OUT_RATE 16000
static const double PI = 3.14159265358979323846;

/* Resamples 1 s of a * sin(2 pi f t + 0.3) from rate Hz to 16 kHz and
 * returns the largest deviation from the same sine sampled at 16 kHz, over
 * the output away from both ends (where the filter sees zeros). When
 * expect_silence, returns the largest output sample instead. */
static double sine_error(int rate, double f, double a, int expect_silence)
{
    size_t n = (size_t)rate;
    float *x = malloc(n * sizeof *x), *y;
    size_t m;
    for (size_t i = 0; i < n; i++)
        x[i] = (float)(a * sin(2.0 * PI * f * (double)i / rate + 0.3));
    const char *err = resample(x, n, rate, OUT_RATE, &y, &m);
    free(x);
    CHECK(err == NULL);
    if (err)
        return INFINITY;
    CHECK(m == OUT_RATE);
    double worst = 0.0;
    for (size_t k = OUT_RATE / 10; k < m - OUT_RATE / 10; k++) {
        double want = expect_silence ? 0.0 : a * sin(2.0 * PI * f * (double)k / OUT_RATE + 0.3);
        double d = fabs((double)y[k] - want);
        if (d > worst)
            worst = d;
    }
    free(y);
    return worst;
}

int main(void)
{
    /* rates from 8 kHz (upsampling) to 96 kHz; 44100 and 22050 have many
     * phases, 47999 shares no factor with 16000 (interpolated phases) */
    static const int rates[] = { 8000, 11025, 22050, 32000, 44100, 47999, 48000, 96000 };
    enum { NR = sizeof rates / sizeof rates[0] };

    for (int r = 0; r < NR; r++) {
        int rate = rates[r];
        /* a 1 kHz sine at the right frequency, level and phase: the error
         * is that of float input samples, far below -90 dB */
        CHECK(sine_error(rate, 1000.0, 0.5, 0) < 0.5 * 3e-5);
        /* passband: up to 0.45 x the lower rate (3.6 kHz from 8 kHz) */
        double top = 0.44 * (rate < OUT_RATE ? rate : OUT_RATE);
        CHECK(sine_error(rate, top, 0.5, 0) < 0.5 * 3e-5);
    }

    /* stopband: what lies above 8 kHz would fold back below it */
    {
        static const struct { int rate; double f; } stop[] = {
            { 44100, 8000.0 }, { 44100, 9000.0 }, { 44100, 15000.0 }, { 44100, 21000.0 },
            { 48000, 8000.0 }, { 48000, 12000.0 }, { 96000, 8500.0 }, { 96000, 40000.0 },
            { 47999, 8000.0 }, { 47999, 16000.0 },
        };
        for (size_t i = 0; i < sizeof stop / sizeof stop[0]; i++) {
            double e = sine_error(stop[i].rate, stop[i].f, 0.5, 1);
            if (!(e < 0.5 * 3.2e-5))                            /* -90 dB */
                fprintf(stderr, "stopband %d Hz, %.0f Hz: %.1f dB\n", stop[i].rate,
                        stop[i].f, 20.0 * log10(e / 0.5));
            CHECK(e < 0.5 * 3.2e-5);
        }
    }

    /* a constant stays constant, whatever the phase (rows sum to 1) */
    {
        enum { N = 44100 };
        float *x = malloc(N * sizeof *x), *y;
        size_t m;
        for (int i = 0; i < N; i++)
            x[i] = 0.25f;
        CHECK(resample(x, N, 44100, OUT_RATE, &y, &m) == NULL);
        double worst = 0.0;
        for (size_t k = 1000; k < m - 1000; k++)
            worst = fmax(worst, fabs(y[k] - 0.25));
        CHECK(worst < 1e-7);
        free(y);
        free(x);
    }

    /* zero delay: an impulse at input sample 3k (48 kHz) comes out centred
     * on output sample k, symmetrically */
    {
        enum { N = 4800, K = 800 };
        float *x = calloc(N, sizeof *x), *y;
        size_t m;
        x[3 * K] = 1.0f;
        CHECK(resample(x, N, 48000, OUT_RATE, &y, &m) == NULL);
        CHECK(m == N / 3);
        size_t peak = 0;
        for (size_t k = 0; k < m; k++)
            if (fabs(y[k]) > fabs(y[peak]))
                peak = k;
        CHECK(peak == K);
        for (int j = 1; j < 200; j++)
            CHECK(y[K - j] == y[K + j]);
        free(y);
        free(x);
    }

    /* lengths: ceil(n * 16000 / rate), so the duration is kept */
    {
        static const struct { int rate; size_t n, m; } len[] = {
            { 44100, 0, 0 }, { 44100, 1, 1 }, { 44100, 441, 160 }, { 44100, 442, 161 },
            { 48000, 3, 1 }, { 48000, 4, 2 }, { 8000, 5, 10 }, { 22050, 2205, 1600 },
        };
        float x[2205] = { 0 };
        for (size_t i = 0; i < sizeof len / sizeof len[0]; i++) {
            float *y;
            size_t m;
            CHECK(resample(x, len[i].n, len[i].rate, OUT_RATE, &y, &m) == NULL);
            CHECK(m == len[i].m);
            free(y);
        }
    }

    /* equal rates: a copy */
    {
        float x[3] = { 0.5f, -0.25f, 1.0f }, *y;
        size_t m;
        CHECK(resample(x, 3, OUT_RATE, OUT_RATE, &y, &m) == NULL);
        CHECK(m == 3 && y[0] == x[0] && y[1] == x[1] && y[2] == x[2]);
        free(y);
    }

    /* rates it refuses */
    {
        float x[1] = { 0 }, *y;
        size_t m;
        CHECK(resample(x, 1, 0, OUT_RATE, &y, &m) != NULL);
        CHECK(resample(x, 1, -44100, OUT_RATE, &y, &m) != NULL);
        CHECK(resample(x, 1, 100000000, OUT_RATE, &y, &m) != NULL);
    }

    return t_done("resample");
}
