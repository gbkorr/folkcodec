/* SPDX-License-Identifier: MIT
 *
 * Sample-rate conversion (see resample.h).
 *
 * The ideal converter puts a low-pass sinc kernel at every output instant
 * and sums the input samples weighted by it. Here the kernel is a sinc
 * truncated by a Kaiser window. Because rate_out / rate_in = L / M is
 * rational, an output instant k*M/L always falls at one of L fractional
 * offsets from an input sample ("phases"); the kernel is tabulated once
 * per phase. When L is large (a rate that shares few factors with the
 * other, such as 47999 Hz) the table holds fewer, equally spaced phases and
 * the output is interpolated linearly between the two nearest; the kernel
 * is smooth at that spacing and the interpolation error stays below
 * -120 dB.
 */
#include "resample.h"
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static const char E_NOMEM[] = "out of memory";
static const char E_RATE[] = "unsupported sample rate";

#define ATTEN_DB   100.0   /* Kaiser design attenuation; measured >= 90 dB */
#define PASS_EDGE  0.45    /* passband edge, as a fraction of the lower rate */
#define STOP_EDGE  0.50    /* stopband edge: the lower rate's Nyquist frequency */
#define MAX_PHASES 4096   /* when upsampling; fewer when downsampling, see below */
#define MAX_RATE   1000000

static const double PI = 3.14159265358979323846;

static int64_t gcd64(int64_t a, int64_t b)
{
    while (b) {
        int64_t t = a % b;
        a = b;
        b = t;
    }
    return a;
}

/* Modified Bessel function of the first kind, order 0 (power series). */
static double bessel_i0(double x)
{
    double q = 0.25 * x * x, term = 1.0, sum = 1.0;
    for (int k = 1; k < 500 && term > 1e-17 * sum; k++) {
        term *= q / ((double)k * k);
        sum += term;
    }
    return sum;
}

/* The kernel at t input samples from its centre: a sinc with cutoff fc
 * (cycles per input sample) and unit gain at DC, times a Kaiser window
 * reaching zero at +-half. */
static double kernel(double t, double fc, double half, double beta)
{
    if (fabs(t) >= half)
        return 0.0;
    double x = 2.0 * fc * t;
    double sinc = x == 0.0 ? 1.0 : sin(PI * x) / (PI * x);
    double r = t / half;
    return 2.0 * fc * sinc * bessel_i0(beta * sqrt(1.0 - r * r)) / bessel_i0(beta);
}

/* The sum of x[i] * c[i] for i < n, in four interleaved partial sums: the
 * compiler may not reorder a floating-point sum by itself, and one chain of
 * dependent additions runs about three times slower. */
static double dot(const float *x, const double *c, int64_t n)
{
    double s0 = 0.0, s1 = 0.0, s2 = 0.0, s3 = 0.0;
    int64_t i = 0;
    for (; i + 4 <= n; i += 4) {
        s0 += x[i] * c[i];
        s1 += x[i + 1] * c[i + 1];
        s2 += x[i + 2] * c[i + 2];
        s3 += x[i + 3] * c[i + 3];
    }
    for (; i < n; i++)
        s0 += x[i] * c[i];
    return (s0 + s1) + (s2 + s3);
}

const char *resample(const float *in, size_t n, int rate_in, int rate_out,
                     float **out, size_t *n_out)
{
    *out = NULL;
    *n_out = 0;
    if (rate_in <= 0 || rate_out <= 0 || rate_in > MAX_RATE || rate_out > MAX_RATE)
        return E_RATE;
    if (rate_in == rate_out) {                       /* nothing to do: a copy */
        float *y = malloc((n ? n : 1) * sizeof *y);
        if (!y)
            return E_NOMEM;
        memcpy(y, in, n * sizeof *y);
        *out = y;
        *n_out = n;
        return NULL;
    }
    int64_t g = gcd64(rate_in, rate_out);
    int64_t L = rate_out / g, M = rate_in / g;

    /* Filter design (Kaiser's formulas), in input samples. The transition
     * band ends at the lower rate's Nyquist frequency, so nothing above it
     * folds back when downsampling, and no image appears when upsampling. */
    double lower = rate_in < rate_out ? rate_in : rate_out;
    double fc = 0.5 * (PASS_EDGE + STOP_EDGE) * lower / rate_in;          /* -6 dB point */
    double dw = 2.0 * PI * (STOP_EDGE - PASS_EDGE) * lower / rate_in;     /* rad/sample */
    double beta = 0.1102 * (ATTEN_DB - 8.7);
    double half = 0.5 * (ATTEN_DB - 7.95) / (2.285 * dw);

    /* Output instant k*M/L = i0 + frac. The taps cover input samples
     * i0 - H .. i0 + H + 1, the support of the kernel for any frac in [0, 1]. */
    int64_t H = (int64_t)half;
    int64_t T = 2 * H + 2;
    /* The number of phases needed for a given interpolation accuracy grows
     * with the kernel's bandwidth in input samples, so downsampling by a large
     * factor needs proportionally fewer (and has proportionally more taps). */
    int64_t Pmax = (int64_t)ceil(MAX_PHASES * lower / rate_in);
    int64_t P = L <= Pmax ? L : Pmax;

    /* P + 1 rows: row p holds the kernel for frac = p / P (row P, frac = 1,
     * is needed only to interpolate). Each row is scaled to sum to 1,
     * so that a constant input gives a constant output whatever the phase. */
    double *tab = malloc((size_t)((P + 1) * T) * sizeof *tab);
    if (!tab)
        return E_NOMEM;
    for (int64_t p = 0; p <= P; p++) {
        double *row = tab + p * T, sum = 0.0;
        for (int64_t m = 0; m < T; m++) {
            row[m] = kernel((double)p / (double)P + (double)(H - m), fc, half, beta);
            sum += row[m];
        }
        for (int64_t m = 0; m < T; m++)
            row[m] /= sum;
    }

    uint64_t len = ((uint64_t)n * (uint64_t)L + (uint64_t)M - 1) / (uint64_t)M;
    float *y = malloc((len ? len : 1) * sizeof *y);
    if (!y) {
        free(tab);
        return E_NOMEM;
    }
    for (uint64_t k = 0; k < len; k++) {
        uint64_t pos = k * (uint64_t)M;              /* the output instant, times L */
        int64_t i0 = (int64_t)(pos / (uint64_t)L);
        uint64_t ph = pos % (uint64_t)L;
        const double *c0;
        double w = 0.0;                              /* weight of the next row */
        if (P == L) {
            c0 = tab + (int64_t)ph * T;
        } else {
            uint64_t q = ph * (uint64_t)P;
            c0 = tab + (int64_t)(q / (uint64_t)L) * T;
            w = (double)(q % (uint64_t)L) / (double)L;
        }

        /* taps m = lo .. hi-1 read input samples first + m inside [0, n) */
        int64_t first = i0 - H;
        int64_t lo = first < 0 ? -first : 0;
        int64_t hi = (int64_t)n - first < T ? (int64_t)n - first : T;
        double acc = dot(in + first + lo, c0 + lo, hi - lo);
        if (w != 0.0)
            acc += w * (dot(in + first + lo, c0 + T + lo, hi - lo) - acc);
        y[k] = (float)acc;
    }
    free(tab);
    *out = y;
    *n_out = (size_t)len;
    return NULL;
}
