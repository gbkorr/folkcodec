/* SPDX-License-Identifier: MIT
 *
 * The encoder's noise level policy (see enc_noise.h).
 */
#include "enc_noise.h"
#include "enc_config.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* The policy bands: those below ENC_NOISE_HI_HZ (the treble bands are
 * exempt from the ceiling and the cap). */
static int policy_bands(void)
{
    int hi_band = 0;
    while (hi_band < FKC_N_NOISE && FKC_NOISE_EDGES[hi_band] < ENC_NOISE_HI_HZ)
        hi_band++;
    return hi_band;
}

static int dbl_cmp(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

int fkc_noise_ceiling(const double *frame_pow, uint32_t nf, double *ceiling)
{
    double *fp = malloc((size_t)nf * sizeof(double));
    if (!fp)
        return 0;
    memcpy(fp, frame_pow, (size_t)nf * sizeof(double));
    qsort(fp, nf, sizeof(double), dbl_cmp);
    *ceiling = fp[(size_t)(ENC_NOISE_CEIL_PCT * (nf - 1))] * pow(10.0, ENC_NOISE_CEIL_DB / 10.0);
    free(fp);
    return 1;
}

typedef struct {
    const fkc_noise_file *file;
    const double *F;
    double *A;
    int K, hi_band;
    double *nlog;
    uint8_t *ncut;
} measure_ctx;

static int band_bins(int b) { return fkc_band_bin[b + 1] - fkc_band_bin[b]; }

/* The file-level ceiling (SPEC §7.9 step 3): when the frame's coded noise
 * power exceeds the ceiling, the policy bands are lowered together by the
 * factor needed (the treble bands keep their level), and the removed power
 * goes to the frame's partials as one common gain, at most ENC_COMP_MAX in
 * power, so capped passages keep their loudness. A partial of amplitude a
 * sums to 3 a^2 / 2 over its Hann main lobe in the units of the power rows.
 * The noise mask of frame t is already measured, so scaling A here is
 * safe. */
static void noise_ceiling(const measure_ctx *c, size_t t, double *nlog)
{
    const double ceil_pow = c->file->ceiling;
    double nn = 0.0;
    for (int b = 0; b < FKC_N_NOISE; b++)
        nn += exp(nlog[b]) * band_bins(b);
    nn *= pow(10.0, ENC_NOISE_GAIN_DB / 10.0);   /* the level as coded */
    if (nn <= ceil_pow)
        return;
    double cut = log(nn / ceil_pow);
    double lo = 0.0;
    for (int b = 0; b < c->hi_band; b++)
        lo += exp(nlog[b]) * band_bins(b);
    double removed = lo * pow(10.0, ENC_NOISE_GAIN_DB / 10.0) * (1.0 - ceil_pow / nn);
    for (int b = 0; b < c->hi_band; b++)
        nlog[b] -= cut;
    double pp = 0.0;
    for (int s = 0; s < c->K; s++) {
        double a = c->A[t * c->K + s];
        pp += 3.0 * a * a / 2.0;
    }
    if (pp > 0.0) {
        double g = sqrt(fmin(ENC_COMP_MAX, (pp + removed) / pp));
        for (int s = 0; s < c->K; s++)
            c->A[t * c->K + s] *= g;
    }
}

/* The band cap (SPEC §7.9 step 4): policy band b's coded noise power stays
 * within ENC_NOISE_CAP_DB of R_b = max_j P_j 10^(-ENC_CAP_SLOPE_DB |o_b - o_j|
 * / 10), P_j the power of the frame's partials in band j and o the band's
 * geometric centre in octaves. The cut ramps in as the partials' share of
 * the frame input power goes from 10 to 30 %, so unvoiced sounds keep their
 * noise. */
static void noise_cap(const measure_ctx *c, size_t t, double *nlog)
{
    c->ncut[t] = 0;
    double P[FKC_N_NOISE] = {0}, pp = 0.0;
    for (int s = 0; s < c->K; s++) {
        double a = c->A[t * c->K + s], f = c->F[t * c->K + s];
        if (a <= 0.0)
            continue;
        int b = 0;
        while (b < FKC_N_NOISE - 1 && f >= FKC_NOISE_EDGES[b + 1])
            b++;
        P[b] += 3.0 * a * a / 2.0;
        pp += 3.0 * a * a / 2.0;
    }
    double ein = c->file->frame_pow[t];
    double w = fmin(1.0, fmax(0.0, (pp / (ein + 1e-20) - ENC_CAP_RAMP_LO) / ENC_CAP_RAMP_SPAN));
    if (w <= 0.0)
        return;
    double gain = pow(10.0, ENC_NOISE_GAIN_DB / 10.0);
    uint8_t n = 0;
    for (int b = 0; b < c->hi_band; b++) {
        double cb = log2(FKC_NOISE_EDGES[b] * FKC_NOISE_EDGES[b + 1]) / 2.0;
        double r = 0.0;
        for (int j = 0; j < FKC_N_NOISE; j++)
            if (P[j] > 0.0) {
                double cj = log2(FKC_NOISE_EDGES[j] * FKC_NOISE_EDGES[j + 1]) / 2.0;
                r = fmax(r, P[j] * pow(10.0, -ENC_CAP_SLOPE_DB * fabs(cb - cj) / 10.0));
            }
        double nb = exp(nlog[b]) * band_bins(b) * gain;
        double over = 10.0 * log10(nb / (r * pow(10.0, ENC_NOISE_CAP_DB / 10.0) + 1e-30));
        if (over > 0.0) {
            nlog[b] -= w * over * M_LN10 / 10.0;
            n += w * over > 1.0;
        }
    }
    c->ncut[t] = n;
}

static void measure_frames(void *vctx, size_t begin, size_t end, int tid)
{
    (void)tid;
    const measure_ctx *c = vctx;
    for (size_t t = begin; t < end; t++) {
        double *nlog = c->nlog + t * FKC_N_NOISE;
        fkc_noise_bands(c->file->an->power + t * ENC_NBINS, c->F + t * c->K, c->A + t * c->K,
                        c->K, nlog);
        if (c->file->ceiling > 0.0)
            noise_ceiling(c, t, nlog);
        noise_cap(c, t, nlog);
    }
}

void fkc_noise_measure(const fkc_noise_file *nfile, fkc_pool *pool, const double *F,
                       double *A, int K, double *nlog, uint8_t *ncut)
{
    measure_ctx c = { .file = nfile, .F = F, .A = A, .K = K, .hi_band = policy_bands(),
                      .nlog = nlog, .ncut = ncut };
    fkc_pool_for(pool, nfile->an->nf, 8, measure_frames, &c);
}

void fkc_noise_targets(const double *nlog, uint32_t nf, const uint8_t *onf, int16_t *qn)
{
    const int hi_band = policy_bands();
    const double off_lo = ENC_NOISE_GAIN_DB * M_LN10 / 10.0,
                 off_hi = ENC_NOISE_HI_GAIN_DB * M_LN10 / 10.0;
    for (int b = 0; b < FKC_N_NOISE; b++) {
        double off = b < hi_band ? off_lo : off_hi;
        for (uint32_t t = 0; t < nf; t++) {
            /* an onset is an edge, like the file's ends */
            uint32_t tl = t > 0 && !onf[t] ? t - 1 : t;
            uint32_t th = t + 1 < nf && !onf[t + 1] ? t + 1 : t;
            double l0 = nlog[(size_t)tl * FKC_N_NOISE + b];
            double l1 = nlog[(size_t)t * FKC_N_NOISE + b];
            double l2 = nlog[(size_t)th * FKC_N_NOISE + b];
            double m3 = (l0 + l1 + l2) / 3.0;
            double v = (m3 + off) * 10.0 / M_LN10 / FKC_NOISE_STEP_DB;
            qn[(size_t)t * FKC_N_NOISE + b] = (int16_t)fkc_rint_clip(v, FKC_NOISE_QMIN, FKC_NOISE_QMAX);
        }
    }
}
