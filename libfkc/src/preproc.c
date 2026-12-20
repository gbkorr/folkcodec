/* SPDX-License-Identifier: MIT
 *
 * The encoder front end (SPEC §7.2): stereo downmix, 30 Hz zero-phase
 * high-pass and boost-only level normalisation.
 */
#include "preproc.h"
#include "enc_config.h"
#include <math.h>
#include <stdlib.h>

/* ---- correlation-gated stereo downmix ---- */

fkc_status fkc_downmix_stereo(const float *interleaved, size_t nframes,
                              float *mono_out, double *corr_out)
{
    if ((!interleaved || !mono_out) && nframes)
        return FKC_E_ARG;
    double sll = 0.0, srr = 0.0, slr = 0.0;
    for (size_t i = 0; i < nframes; i++) {
        double l = interleaved[2 * i], r = interleaved[2 * i + 1];
        sll += l * l;
        srr += r * r;
        slr += l * r;
    }
    double n = nframes ? (double)nframes : 1.0;
    double pl = sll / n + 1e-12, pr = srr / n + 1e-12;
    double corr = (slr / n) / sqrt(pl * pr);
    if (corr_out)
        *corr_out = corr;
    if (corr > 0.5) {
        for (size_t i = 0; i < nframes; i++)
            mono_out[i] = (float)(0.5 * ((double)interleaved[2 * i] + interleaved[2 * i + 1]));
    } else {
        double s = corr >= 0.0 ? 1.0 : -1.0;
        double inv = 1.0 / sqrt(2.0);
        for (size_t i = 0; i < nframes; i++)
            mono_out[i] = (float)(((double)interleaved[2 * i] + s * interleaved[2 * i + 1]) * inv);
    }
    return FKC_OK;
}

/* ---- zero-phase 30 Hz high-pass ----
 *
 * One biquad, the second-order Butterworth high-pass at 30 Hz (16 kHz), run
 * forward and then backward over the signal with an odd-symmetric extension
 * of HP_PADLEN samples at each end; each run starts in the filter's steady
 * state for its first input sample (HP_ZI scaled by that sample). These are
 * the coefficients and the steady state scipy.signal.butter and sosfilt_zi
 * give, and the procedure is scipy.signal.sosfiltfilt's; the unit test pins
 * the output. */

static const double HP_B[3] = { 0.991704195577231, -1.983408391154462, 0.991704195577231 };
static const double HP_A[2] = { -1.9833395695993392, 0.9834772127095841 };   /* a1, a2 (a0 = 1) */
static const double HP_ZI[2] = { -0.9917041955767975, 0.9917041955768046 };
#define HP_PADLEN 9

/* Direct form II transposed biquad over buf[0 .. n) in place, from the state
 * (z0, z1). */
static void biquad(double *buf, size_t n, double z0, double z1)
{
    for (size_t i = 0; i < n; i++) {
        double x = buf[i];
        double y = HP_B[0] * x + z0;
        z0 = HP_B[1] * x - HP_A[0] * y + z1;
        z1 = HP_B[2] * x - HP_A[1] * y;
        buf[i] = y;
    }
}

static void reverse(double *buf, size_t n)
{
    for (size_t i = 0, j = n - 1; i < j; i++, j--) {
        double t = buf[i];
        buf[i] = buf[j];
        buf[j] = t;
    }
}

fkc_status fkc_highpass30(const float *in, size_t n, float *out)
{
    if (!in || !out)
        return FKC_E_ARG;
    /* the extension needs more than HP_PADLEN samples */
    if (n <= HP_PADLEN)
        return FKC_E_ARG;

    size_t ext_n = n + 2 * HP_PADLEN;
    double *buf = malloc(ext_n * sizeof(double));
    if (!buf)
        return FKC_E_NOMEM;

    /* odd extension: 2 x[0] - x[padlen .. 1], x, 2 x[n-1] - x[n-2 .. n-1-padlen] */
    for (int i = 0; i < HP_PADLEN; i++)
        buf[i] = 2.0 * (double)in[0] - (double)in[HP_PADLEN - i];
    for (size_t i = 0; i < n; i++)
        buf[HP_PADLEN + i] = (double)in[i];
    for (int i = 0; i < HP_PADLEN; i++)
        buf[HP_PADLEN + n + i] = 2.0 * (double)in[n - 1] - (double)in[n - 2 - i];

    double x0 = buf[0];
    biquad(buf, ext_n, HP_ZI[0] * x0, HP_ZI[1] * x0);
    reverse(buf, ext_n);
    double y0 = buf[0];
    biquad(buf, ext_n, HP_ZI[0] * y0, HP_ZI[1] * y0);
    reverse(buf, ext_n);

    for (size_t i = 0; i < n; i++)
        out[i] = (float)buf[HP_PADLEN + i];
    free(buf);
    return FKC_OK;
}

int fkc_level_boost(float *x, size_t n)
{
    double sq = 0.0, pk = 0.0;
    for (size_t i = 0; i < n; i++) {
        double v = x[i];
        sq += v * v;
        if (fabs(v) > pk)
            pk = fabs(v);
    }
    double rms_db = 20.0 * log10(sqrt(sq / (double)n) + 1e-12);
    double peak_db = 20.0 * log10(pk + 1e-12);
    double gain_db = fmax(0.0, fmin(ENC_LEVEL_RMS_DB - rms_db, ENC_LEVEL_PEAK_DB - peak_db));
    int gain_q = fkc_rint_clip(2.0 * gain_db, 0, FKC_GAIN_QMAX);
    if (gain_q > 0) {
        float g = (float)pow(10.0, gain_q / 40.0);
        for (size_t i = 0; i < n; i++)
            x[i] = x[i] * g;
    }
    return gain_q;
}
