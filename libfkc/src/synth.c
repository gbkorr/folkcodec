/* SPDX-License-Identifier: MIT
 *
 * Synthesis (SPEC §6.5–§6.7): the oscillator bank with harmonic locking, the
 * shaped noise and the soft limiter. Details:
 *  - the oscillator phase accumulator is an INCLUSIVE cumulative sum: the
 *    first sample of a hop is already advanced by one increment;
 *  - a slot that switches partials mid-stream renders the dying partial
 *    (fading out at its old frequency) and the newborn one (fading in) in the
 *    same hop;
 *  - tracks on the hop's harmonic series are locked to it (see synth.h);
 *    a free newborn starts at (tab[slot] + 0.37*(hop+1)) mod 2pi.
 */
#include "synth.h"
#include <math.h>
#include <string.h>

void fkc_phase_table(double *tab, int n)
{
    fkc_mt rng;
    fkc_mt_seed(&rng, FKC_PHASE_SEED);
    for (int i = 0; i < n; i++)
        tab[i] = 2.0 * M_PI * fkc_mt_double(&rng);
}

/* ---- noise ---- */

int fkc_noise_init(fkc_noise_synth *ns)
{
    memset(ns, 0, sizeof *ns);
    ns->fft = fkc_rfft_new(FKC_NOISE_NFFT);
    if (!ns->fft)
        return 0;
    fkc_hann_periodic(ns->win, FKC_NOISE_NFFT);
    /* geometric-mean band centres; band 0 special-cased */
    for (int b = 0; b < FKC_N_NOISE; b++)
        ns->centres[b] = sqrt(FKC_NOISE_EDGES[b] * FKC_NOISE_EDGES[b + 1]);
    ns->centres[0] = FKC_NOISE_EDGES[1] / 2.0;
    ns->dcent = ns->centres[FKC_N_NOISE - 1] - ns->centres[FKC_N_NOISE - 2];
    fkc_noise_reset(ns);
    return 1;
}

void fkc_noise_reset(fkc_noise_synth *ns)
{
    fkc_mt_seed(&ns->rng, FKC_NOISE_SEED);
    memset(ns->ring, 0, sizeof ns->ring);
    ns->win_done = 0;
    ns->prefix_from = ns->prefix_to = 0;
}

void fkc_noise_set_prefix(fkc_noise_synth *ns, uint64_t from, uint64_t to)
{
    ns->prefix_from = from;
    ns->prefix_to = to;
}

void fkc_noise_clear_prefix(fkc_noise_synth *ns)
{
    for (uint64_t p = ns->prefix_from; p < ns->prefix_to; p++)
        ns->ring[p & 2047] = 0.0;
    ns->prefix_from = ns->prefix_to = 0;
}

void fkc_noise_destroy(fkc_noise_synth *ns)
{
    fkc_rfft_free(ns->fft);
    ns->fft = NULL;
}

void fkc_noise_add_window(fkc_noise_synth *ns, const double nlog[FKC_N_NOISE])
{
    enum { N = FKC_NOISE_NFFT, NB = FKC_NOISE_NFFT / 2 + 1 };
    double seg[N], re[NB], im[NB];

    for (int i = 0; i < N; i++)
        seg[i] = fkc_mt_gauss(&ns->rng) * ns->win[i];
    fkc_rfft_forward(ns->fft, seg, re, im);

    /* per-bin amplitude gain exp(0.5 * g), g linearly interpolated over the
     * band centres in the natural-log power domain, clamped outside */
    int b = 0;
    for (int k = 0; k < NB; k++) {
        double fr = k * ((double)FKC_SR / N);
        double g;
        if (fr <= ns->centres[0]) {
            g = nlog[0];
        } else if (fr >= ns->centres[FKC_N_NOISE - 1]) {
            /* extrapolate the slope of the top two bands, never rising: a flat
             * hold would overstate the 3-8 kHz noise by about 8 dB on
             * narrowband material */
            double slope = (nlog[FKC_N_NOISE - 1] - nlog[FKC_N_NOISE - 2]) / ns->dcent;
            if (slope > 0.0)
                slope = 0.0;
            g = nlog[FKC_N_NOISE - 1] + slope * (fr - ns->centres[FKC_N_NOISE - 1]);
        } else {
            while (ns->centres[b + 1] < fr)
                b++;
            double w = (fr - ns->centres[b]) / (ns->centres[b + 1] - ns->centres[b]);
            g = nlog[b] * (1.0 - w) + nlog[b + 1] * w;
        }
        double s = exp(0.5 * g);
        re[k] *= s;
        im[k] *= s;
    }
    fkc_rfft_inverse(ns->fft, re, im, seg);

    uint64_t start = (uint64_t)ns->win_done * FKC_HOP;
    for (int i = 0; i < N; i++)
        ns->ring[(start + i) & 2047] += seg[i] * ns->win[i];
    ns->win_done++;
}

void fkc_noise_skip_window(fkc_noise_synth *ns)
{
    for (int i = 0; i < FKC_NOISE_NFFT; i++)
        (void)fkc_mt_gauss(&ns->rng);
    ns->win_done++;
}

double fkc_noise_read(fkc_noise_synth *ns, uint64_t pos)
{
    uint64_t p = pos + FKC_NOISE_NFFT / 2;      /* analysis-window delay */
    double v = ns->ring[p & 2047];
    ns->ring[p & 2047] = 0.0;                   /* recycle for future windows */
    return v / 1.5 * FKC_NOISE_CAL;
}

double fkc_soft_limit(double y)
{
    double a = fabs(y);
    if (a <= FKC_LIMIT_KNEE)
        return y;
    double knee = FKC_LIMIT_KNEE;
    double v = knee + (1.0 - knee) * tanh((a - knee) / (1.0 - knee));
    return y < 0 ? -v : v;
}

/* ---- oscillator bank with harmonic locking ---- */

/* Harmonic number of f against fundamental f0 when within tol grid steps. */
static int lock_n(double f, double f0, double tol)
{
    if (f0 <= 0.0 || f <= 0.0)
        return 0;
    double n = rint(f / f0);
    if (n < 1.0 || n > FKC_COH_NMAX || fabs(72.0 * log2(f / (n * f0))) > tol + FKC_TIE_EPS)
        return 0;
    return (int)n;
}

void fkc_coh_reset(fkc_coh *coh, const double *tab)
{
    coh->ph0 = 0.0;
    memset(coh->lockn, 0, sizeof coh->lockn);
    for (int n = 0; n <= FKC_COH_NMAX; n++)
        coh->theta[n] = tab[n % FKC_MAX_HARM];
}

void fkc_osc_hop(const fkc_hop_row *r0, const fkc_hop_row *r1, int K,
                 const double *tab, double *ph, fkc_coh *coh, uint32_t hop,
                 double *out)
{
    const double w0 = 2.0 * M_PI / FKC_SR;
    double fa = r0->f0, fb = r1->f0;
    int voiced = fa > 0.0 && fb > 0.0 && fabs(log(fb / fa)) < FKC_F0_GLIDE;
    if (fa > 0.0 && !voiced)
        fb = fa;
    double phi[FKC_HOP];                       /* fundamental phase, inclusive */
    double cum0 = 0.0;
    for (int j = 0; j < FKC_HOP; j++) {
        cum0 += w0 * (fa + (fb - fa) * (double)j / FKC_HOP);
        phi[j] = coh->ph0 + cum0;
    }

    for (int s = 0; s < K; s++) {
        double a0 = r0->a[s], a1 = r1->a[s];
        int birth = r1->born[s] && a0 > 0.0;
        double f0 = r0->f[s], f1 = r1->f[s];
        double ba1 = a1;
        if (birth) {
            f1 = f0;
            a1 = 0.0;
        }
        if (!(a0 > 0.0 || ba1 > 0.0)) {
            coh->lockn[s] = 0;
            continue;
        }
        if (a0 <= 0.0)
            f0 = f1;
        if (a1 <= 0.0)
            f1 = f0;

        if (a0 > 0.0 || a1 > 0.0) {            /* main (possibly dying) partial */
            /* enter the lock within tol, stay in it within 2 tol */
            int held = coh->lockn[s];
            double tol = held ? 2.0 * FKC_COH_TOL : FKC_COH_TOL;
            int n = voiced ? lock_n(f0, fa, tol) : 0;
            if (held && n != held)
                n = voiced ? lock_n(f0, fa, FKC_COH_TOL) : 0;
            if (n && a1 > 0.0 && lock_n(f1, fb, 2.0 * FKC_COH_TOL) != n)
                n = 0;
            if (n && n != held && a0 > 0.0)    /* entering: adopt own phase */
                coh->theta[n] = fmod(ph[s] - n * coh->ph0, 2.0 * M_PI);
            double th = n ? coh->theta[n] : 0.0;
            double cum = 0.0;
            if (out) {
                for (int j = 0; j < FKC_HOP; j++) {
                    double r = (double)j / FKC_HOP;
                    double a = a0 * (1.0 - r) + a1 * r;
                    cum += w0 * (f0 + (f1 - f0) * r);
                    out[j] += a * cos(n ? n * phi[j] + th : ph[s] + cum);
                }
            } else {
                cum = w0 * (FKC_HOP * f0 + (f1 - f0) * ((FKC_HOP - 1) / 2.0));
            }
            ph[s] = n ? fmod(n * phi[FKC_HOP - 1] + th, 2.0 * M_PI)
                      : fmod(ph[s] + cum, 2.0 * M_PI);
            coh->lockn[s] = n;
        }

        if (birth) {
            /* newborn: harmonic n's remembered phase if on the series, else
             * a fresh phase */
            double fbn = r1->f[s];
            int n = voiced ? lock_n(fbn, fb, FKC_COH_TOL) : 0;
            double th = n ? coh->theta[n] : 0.0;
            double phb = fmod(tab[s] + 0.37 * (double)(hop + 1), 2.0 * M_PI);
            double cum = 0.0;
            if (out && ba1 > 0.0) {
                for (int j = 0; j < FKC_HOP; j++) {
                    double r = (double)j / FKC_HOP;
                    cum += w0 * fbn;
                    double ab = ba1 * r;
                    out[j] += ab * cos(n ? n * phi[j] + th : phb + cum);
                }
            }
            cum = w0 * fbn * FKC_HOP;
            ph[s] = n ? fmod(n * phi[FKC_HOP - 1] + th, 2.0 * M_PI)
                      : fmod(phb + cum, 2.0 * M_PI);
            coh->lockn[s] = n;
        }
    }
    coh->ph0 = fmod(coh->ph0 + cum0, 2.0 * M_PI);
}
