/* SPDX-License-Identifier: MIT
 *
 * Analysis (SPEC §7.3, §7.4, §7.6): per parameter frame, the spectrum of
 * the (possibly switched) analysis window, its peak candidates with QIFFT
 * interpolation and local floors; the long-window candidates of switched
 * frames; the de-chirped analysis along the comb; the noise band
 * measurement (§7.9).
 *
 * Details that the output depends on:
 *  - the peak test is asymmetric (> left, >= right) and the threshold is
 *    relative to the largest magnitude of the whole 1025-bin row;
 *  - candidates are sorted by descending magnitude, ties on ascending bin;
 *  - the floor quantile interpolates linearly between order statistics, and
 *    the bin ranges truncate toward zero.
 */
#include "analysis.h"
#include "dsp.h"
#include "enc_config.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int bin;
    double mag;
} cand;

static int cand_cmp(const void *a, const void *b)
{
    const cand *x = a, *y = b;
    if (x->mag > y->mag) return -1;
    if (x->mag < y->mag) return 1;
    return x->bin - y->bin;            /* total order: tie -> ascending bin */
}

static int dbl_cmp(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

/* The q-quantile of the power within +-ENC_FLOOR_HZ of f, without the bins
 * within +-ENC_FLOOR_GAP_HZ. */
static double floor_quantile(const double *power, double f, double q, double *scratch)
{
    int lo = (int)((f - ENC_FLOOR_HZ) / ENC_BIN_HZ);
    if (lo < 0)
        lo = 0;
    int hi = (int)((f + ENC_FLOOR_HZ) / ENC_BIN_HZ);
    if (hi > ENC_NBINS)
        hi = ENC_NBINS;
    int c0 = (int)((f - ENC_FLOOR_GAP_HZ) / ENC_BIN_HZ) - lo;
    if (c0 < 0)
        c0 = 0;
    int c1 = (int)((f + ENC_FLOOR_GAP_HZ) / ENC_BIN_HZ) - lo;
    int n = 0;
    for (int i = lo; i < hi; i++) {
        int rel = i - lo;
        if (rel >= c0 && rel < c1)
            continue;
        scratch[n++] = power[i];
    }
    if (n == 0)
        return 0.0;
    qsort(scratch, (size_t)n, sizeof(double), dbl_cmp);
    double pos = q * (n - 1);
    int i = (int)pos;
    if (i >= n - 1)
        return scratch[n - 1];
    double w = pos - i;
    return scratch[i] * (1.0 - w) + scratch[i + 1] * w;
}

/* ---- the per-frame analysis (threaded over frames) ---- */

typedef struct {
    fkc_analysis *an;
    const float *pcm;
    size_t nsamples;
    double win[ENC_WIN];
    fkc_rfft **fft;                    /* one per thread */
    const uint32_t *onsets;            /* window switching (may be NULL) */
    size_t n_onsets;
} frame_ctx;

/* Analysis window of the frame centred on sample c (window switching): the
 * regular 64 ms Hann, unless the nearest onset o lies inside it; then a Hann
 * of 2 |o - c| samples (ENC_ONSET_MIN_WIN .. ENC_WIN, even) on the frame's
 * own side of the onset: it starts at the onset for a frame after it and
 * ends there for a frame before it, moved off-centre as little as needed. */
static void frame_window(const frame_ctx *hc, long c, long *start, int *len)
{
    *len = ENC_WIN;
    *start = c - ENC_WIN / 2;
    if (!hc->onsets)
        return;
    long best = -1, bd = ENC_WIN / 2;
    for (size_t i = 0; i < hc->n_onsets; i++) {          /* few per file: linear is fine */
        long d = labs((long)hc->onsets[i] - c);
        if (d < bd) {
            bd = d;
            best = (long)hc->onsets[i];
        }
    }
    if (best < 0)
        return;
    int L = (int)fkc_iclip((int32_t)(2 * bd), ENC_ONSET_MIN_WIN, ENC_WIN);
    L &= ~1;
    *len = L;
    if (best <= c)                     /* after the onset: window starts there */
        *start = best > c - L / 2 ? best : c - L / 2;
    else                               /* before it: window ends there */
        *start = (best - L < c - L / 2 ? best - L : c - L / 2);
}

static void analyse_frames(void *vctx, size_t begin, size_t end, int tid)
{
    frame_ctx *hc = vctx;
    fkc_analysis *an = hc->an;
    fkc_rfft *fft = hc->fft[tid];

    double frame[ENC_NFFT];
    double re[ENC_NBINS], im[ENC_NBINS];
    double mag[ENC_NBINS], power[ENC_NBINS];
    double scratch[80];                /* floor window: <= 77 bins */
    cand cands[ENC_NBINS];

    const int lo_bin = (int)(ENC_PEAK_FMIN / ENC_BIN_HZ);   /* 7 */
    const int hi_bin = (int)(ENC_PEAK_FMAX / ENC_BIN_HZ);   /* 768 */
    const double thr_scale = pow(10.0, -ENC_PEAK_REL_DB / 20.0);
    const double amp_floor = pow(10.0, (FKC_AMP_QMIN - 0.5) * FKC_AMP_STEP_DB / 20.0);

    double swin[ENC_WIN];
    for (size_t t = begin; t < end; t++) {
        /* the frame is centred on sample 320 t; samples outside the input are 0 */
        long start;
        int L;
        frame_window(hc, (long)t * FKC_HOPS_PER_FRAME * FKC_HOP, &start, &L);
        an->sw[t] = L != ENC_WIN || start != (long)t * FKC_HOPS_PER_FRAME * FKC_HOP - ENC_WIN / 2;
        const double *w = hc->win;
        if (L != ENC_WIN) {
            fkc_hann_periodic(swin, L);
            w = swin;
        }
        for (int i = 0; i < L; i++) {
            long p = start + i;
            double v = (p >= 0 && p < (long)hc->nsamples) ? (double)hc->pcm[p] : 0.0;
            frame[i] = v * w[i];
        }
        memset(frame + L, 0, (size_t)(ENC_NFFT - L) * sizeof(double));
        fkc_rfft_forward(fft, frame, re, im);

        /* sine amplitudes scale with the window sum (L/2); broadband power
         * per bin with L, so a short window's power row is rescaled to the
         * 64 ms window's noise density (noise bands, SNR floors) */
        const double wsum = L == ENC_WIN ? ENC_WIN_SUM : L / 2.0;
        const double bscale = (double)L / ENC_WIN;
        double rowmax = 0.0;
        for (int k = 0; k < ENC_NBINS; k++) {
            mag[k] = hypot(re[k], im[k]);
            power[k] = mag[k] * (2.0 / wsum);
            power[k] = power[k] * power[k] / 2.0;
            if (L != ENC_WIN)
                power[k] *= bscale;
            if (mag[k] > rowmax)
                rowmax = mag[k];
            an->power[t * ENC_NBINS + k] = (float)power[k];
        }

        /* peaks: local max in bins (lo_bin+1 .. hi_bin-2), > -50 dB of row max */
        double thr = rowmax * thr_scale;
        int nc = 0;
        for (int k = lo_bin + 1; k <= hi_bin - 2; k++)
            if (mag[k] > mag[k - 1] && mag[k] >= mag[k + 1] && mag[k] > thr) {
                cands[nc].bin = k;
                cands[nc].mag = mag[k];
                nc++;
            }
        qsort(cands, (size_t)nc, sizeof(cand), cand_cmp);
        if (nc > ENC_MAX_CAND)
            nc = ENC_MAX_CAND;

        double *F = an->freq + t * ENC_MAX_CAND;
        double *A = an->amp + t * ENC_MAX_CAND;
        double *FL = an->floorp + t * ENC_MAX_CAND;
        int m = 0;
        for (int i = 0; i < nc; i++) {
            int k = cands[i].bin;
            /* QIFFT in natural-log magnitude, offset clipped to +-0.5 bin */
            double a = log(mag[k - 1] + 1e-12);
            double b = log(mag[k] + 1e-12);
            double c = log(mag[k + 1] + 1e-12);
            double p = 0.5 * (a - c) / (a - 2.0 * b + c + 1e-12);
            if (p > 0.5) p = 0.5;
            if (p < -0.5) p = -0.5;
            if (isnan(p)) p = 0.0;        /* 0 / 0: keep the frequency finite */
            double amp = exp(b - 0.25 * (a - c) * p) * (2.0 / wsum);
            /* below the quantiser floor: the peak would be clipped UP to
             * -66 dBFS, turning near-silence into audible partials */
            if (amp < amp_floor)
                continue;
            F[m] = (k + p) * ENC_BIN_HZ;
            A[m] = amp;
            FL[m] = floor_quantile(power, F[m], ENC_FLOOR_Q, scratch);
            m++;
        }
        an->n[t] = m;
    }
}

int fkc_analysis_run(fkc_analysis *an, const float *pcm, size_t nsamples, fkc_pool *pool,
                     const uint32_t *onsets, size_t n_onsets)
{
    memset(an, 0, sizeof *an);
    /* (n / FKC_HOP + 1) hops, every second one a frame centre */
    size_t nf_hop = nsamples / FKC_HOP + 1;
    an->nf = (uint32_t)((nf_hop + FKC_HOPS_PER_FRAME - 1) / FKC_HOPS_PER_FRAME);

    an->n = calloc(an->nf, sizeof(int));
    an->freq = malloc((size_t)an->nf * ENC_MAX_CAND * sizeof(double));
    an->amp = malloc((size_t)an->nf * ENC_MAX_CAND * sizeof(double));
    an->floorp = malloc((size_t)an->nf * ENC_MAX_CAND * sizeof(double));
    an->power = malloc((size_t)an->nf * ENC_NBINS * sizeof(float));
    an->sw = malloc(an->nf ? an->nf : 1);
    if (!an->n || !an->freq || !an->amp || !an->floorp || !an->power || !an->sw) {
        fkc_analysis_free(an);
        return 0;
    }

    int nt = fkc_pool_size(pool);
    frame_ctx hc = { .an = an, .pcm = pcm, .nsamples = nsamples,
                     .onsets = n_onsets ? onsets : NULL, .n_onsets = n_onsets };
    fkc_hann_periodic(hc.win, ENC_WIN);
    hc.fft = calloc((size_t)nt, sizeof(fkc_rfft *));
    if (!hc.fft) {
        fkc_analysis_free(an);
        return 0;
    }
    int ok = 1;
    for (int i = 0; i < nt; i++)
        if (!(hc.fft[i] = fkc_rfft_new(ENC_NFFT)))
            ok = 0;
    if (ok)
        fkc_pool_for(pool, an->nf, 4, analyse_frames, &hc);
    for (int i = 0; i < nt; i++)
        fkc_rfft_free(hc.fft[i]);
    free(hc.fft);
    if (!ok)
        fkc_analysis_free(an);
    return ok;
}

void fkc_analysis_free(fkc_analysis *an)
{
    free(an->n);
    free(an->freq);
    free(an->amp);
    free(an->floorp);
    free(an->power);
    free(an->sw);
    memset(an, 0, sizeof *an);
}

/* ---- de-chirped analysis along the comb (see analysis.h) ---- */

typedef struct {
    double f, a, fl;
    int src, idx;                      /* 0 de-chirped / 1 the frame's own, index in its list */
} ucand;

static int ucand_cmp(const void *x, const void *y)
{
    const ucand *p = x, *q = y;
    if (p->a > q->a) return -1;
    if (p->a < q->a) return 1;
    if (p->src != q->src) return p->src - q->src;       /* de-chirped first at a tie */
    return p->idx - q->idx;
}

#define CHIRP_TAPS 8                   /* interpolation: Hann-windowed sinc, +-this many samples */

static double chirp_sample(const float *x, size_t n, double pos)
{
    long i0 = (long)floor(pos);
    double fr = pos - (double)i0, acc = 0.0;
    for (int j = 1 - CHIRP_TAPS; j <= CHIRP_TAPS; j++) {
        long p = i0 + j;
        if (p < 0 || p >= (long)n)
            continue;
        double d = (double)j - fr, w = 1.0;
        if (fabs(d) > 1e-9)
            w = sin(M_PI * d) / (M_PI * d);
        w *= 0.5 + 0.5 * cos(M_PI * d / CHIRP_TAPS);
        acc += w * (double)x[p];
    }
    return acc;
}

int fkc_analysis_chirp(fkc_analysis *an, const float *pcm, size_t nsamples, const float *f0)
{
    const uint32_t nf = an->nf;
    fkc_rfft *fft = fkc_rfft_new(ENC_NFFT);
    double *buf = malloc((ENC_NFFT + 4 * ENC_NBINS) * sizeof(double));
    cand *cands = malloc(ENC_NBINS * sizeof(cand));
    ucand *u = malloc(2 * ENC_MAX_CAND * sizeof(ucand));
    if (!fft || !buf || !cands || !u) {
        fkc_rfft_free(fft);
        free(buf); free(cands); free(u);
        return 0;
    }
    double *frame = buf, *re = buf + ENC_NFFT, *im = re + ENC_NBINS, *mag = im + ENC_NBINS,
           *power = mag + ENC_NBINS;
    double win[ENC_WIN], scratch[80];
    fkc_hann_periodic(win, ENC_WIN);
    const int lo_bin = (int)(ENC_PEAK_FMIN / ENC_BIN_HZ), hi_bin = (int)(ENC_PEAK_FMAX / ENC_BIN_HZ);
    const double thr_scale = pow(10.0, -ENC_PEAK_REL_DB / 20.0);
    const double amp_floor = pow(10.0, (FKC_AMP_QMIN - 0.5) * FKC_AMP_STEP_DB / 20.0);
    const double frame_s = (double)(FKC_HOPS_PER_FRAME * FKC_HOP) / FKC_SR;

    for (uint32_t t = 0; t < nf; t++) {
        const double g = f0[t];
        if (g <= 0.0 || an->sw[t])
            continue;
        const size_t o = (size_t)t * ENC_MAX_CAND;
        /* the pitch slope, relative, per second, from the comb of the frames next to this one */
        double before = t > 0 && f0[t - 1] > 0.0f && fabs(f0[t - 1] / g - 1.0) < 0.08 ? log(g / f0[t - 1]) : NAN;
        double after = t + 1 < nf && f0[t + 1] > 0.0f && fabs(f0[t + 1] / g - 1.0) < 0.08 ? log(f0[t + 1] / g) : NAN;
        double alpha;
        if (!isnan(before) && !isnan(after))
            alpha = 0.5 * (before + after) / frame_s;
        else if (!isnan(before))
            alpha = before / frame_s;
        else if (!isnan(after))
            alpha = after / frame_s;
        else
            continue;
        if (fabs(alpha) < ENC_CHIRP_MIN)
            continue;
        /* warp: sample j of the frame is taken where the warped time u = n +
         * a n^2 / 2 equals j, so that f(n) / f(centre) = 1 + a n stands still */
        const double a = alpha / FKC_SR;
        const double c = (double)t * FKC_HOPS_PER_FRAME * FKC_HOP;
        for (int i = 0; i < ENC_WIN; i++) {
            double n = (double)(i - ENC_WIN / 2);
            double pos = (sqrt(fmax(1.0 + 2.0 * a * n, 1e-6)) - 1.0) / a;
            frame[i] = chirp_sample(pcm, nsamples, c + pos) * win[i];
        }
        memset(frame + ENC_WIN, 0, (size_t)(ENC_NFFT - ENC_WIN) * sizeof(double));
        fkc_rfft_forward(fft, frame, re, im);
        double rowmax = 0.0;
        for (int k = 0; k < ENC_NBINS; k++) {
            mag[k] = hypot(re[k], im[k]);
            power[k] = mag[k] * (2.0 / ENC_WIN_SUM);
            power[k] = power[k] * power[k] / 2.0;
            if (mag[k] > rowmax)
                rowmax = mag[k];
        }
        const double thr = rowmax * thr_scale;
        int nc = 0;
        for (int k = lo_bin + 1; k <= hi_bin - 2; k++)
            if (mag[k] > mag[k - 1] && mag[k] >= mag[k + 1] && mag[k] > thr) {
                cands[nc].bin = k;
                cands[nc].mag = mag[k];
                nc++;
            }
        qsort(cands, (size_t)nc, sizeof(cand), cand_cmp);
        /* the strongest de-chirped peak of every tooth */
        uint8_t have[256] = { 0 };
        int m = 0;
        for (int i = 0; i < nc; i++) {
            int k = cands[i].bin;
            double la = log(mag[k - 1] + 1e-12), lb = log(mag[k] + 1e-12), lc = log(mag[k + 1] + 1e-12);
            double p = 0.5 * (la - lc) / (la - 2.0 * lb + lc + 1e-12);
            if (p > 0.5) p = 0.5;
            if (p < -0.5) p = -0.5;
            if (isnan(p)) p = 0.0;
            double amp = exp(lb - 0.25 * (la - lc) * p) * (2.0 / ENC_WIN_SUM);
            double f = (k + p) * ENC_BIN_HZ, h = floor(f / g + 0.5);
            if (amp < amp_floor || h < 1.0 || h > 255.0 || have[(int)h] ||
                fabs(f - h * g) >= fmin(0.03 * h * g, 0.2 * g))
                continue;
            have[(int)h] = 1;
            u[m] = (ucand){ f, amp, floor_quantile(power, f, ENC_FLOOR_Q, scratch), 0, m };
            m++;
        }
        if (m == 0)
            continue;
        /* the frame's own candidates stay, except on the teeth that now have a de-chirped peak */
        for (int i = 0; i < an->n[t]; i++) {
            double f = an->freq[o + i], h = floor(f / g + 0.5);
            int on = h >= 1.0 && h <= 255.0 && fabs(f - h * g) < fmin(0.03 * h * g, 0.2 * g);
            if (on && have[(int)h])
                continue;
            u[m++] = (ucand){ f, an->amp[o + i], an->floorp[o + i], 1, i };
        }
        qsort(u, (size_t)m, sizeof *u, ucand_cmp);
        if (m > ENC_MAX_CAND)
            m = ENC_MAX_CAND;
        for (int k = 0; k < m; k++) {
            an->freq[o + k] = u[k].f;
            an->amp[o + k] = u[k].a;
            an->floorp[o + k] = u[k].fl;
        }
        an->n[t] = m;
    }
    fkc_rfft_free(fft);
    free(buf); free(cands); free(u);
    return 1;
}

static void mask_around(uint8_t *mask, double f)
{
    int lo = (int)((f - ENC_MASK_HZ) / ENC_BIN_HZ);
    int hi = (int)((f + ENC_MASK_HZ) / ENC_BIN_HZ) + 1;
    if (lo < 0)
        lo = 0;
    if (hi > ENC_NBINS)
        hi = ENC_NBINS;
    for (int k = lo; k < hi; k++)
        mask[k] = 0;
}

const int fkc_band_bin[FKC_N_NOISE + 1] = {
    6, 19, 38, 64, 102, 153, 230, 332, 435, 537, 665, 1024
};

double fkc_frame_power(const float *power_row)
{
    double e = 0.0;
    for (int k = fkc_band_bin[0]; k < fkc_band_bin[FKC_N_NOISE]; k++)
        e += power_row[k];
    return e;
}

void fkc_noise_bands(const float *power_row, const double *track_f,
                     const double *track_a, int K, double out[FKC_N_NOISE])
{
    /* mask +-40 Hz (inclusive upper bin) around every active track */
    uint8_t mask[ENC_NBINS];
    memset(mask, 1, sizeof mask);
    for (int s = 0; s < K; s++)
        if (track_a[s] > 0.0)
            mask_around(mask, track_f[s]);
    for (int b = 0; b < FKC_N_NOISE; b++) {
        double sum = 0.0;
        int n = 0;
        for (int k = fkc_band_bin[b]; k < fkc_band_bin[b + 1]; k++)
            if (mask[k]) {
                sum += (double)power_row[k];
                n++;
            }
        out[b] = n ? log(sum / n + 1e-12) : log(1e-12);
    }
}
