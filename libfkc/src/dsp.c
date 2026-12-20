/* SPDX-License-Identifier: MIT
 *
 * Real FFT wrapper and Hann window (see dsp.h).
 */
#include "dsp.h"
#include <stdlib.h>
#include <math.h>
#include "kiss_fftr.h"

struct fkc_rfft {
    int n;
    kiss_fftr_cfg fwd, inv;
    kiss_fft_cpx *cpx;                 /* n/2+1 scratch */
};

fkc_rfft *fkc_rfft_new(int n)
{
    fkc_rfft *p = calloc(1, sizeof *p);
    if (!p)
        return NULL;
    p->n = n;
    p->fwd = kiss_fftr_alloc(n, 0, NULL, NULL);
    p->inv = kiss_fftr_alloc(n, 1, NULL, NULL);
    p->cpx = malloc(((size_t)n / 2 + 1) * sizeof *p->cpx);
    if (!p->fwd || !p->inv || !p->cpx) {
        fkc_rfft_free(p);
        return NULL;
    }
    return p;
}

void fkc_rfft_free(fkc_rfft *p)
{
    if (!p)
        return;
    free(p->fwd);
    free(p->inv);
    free(p->cpx);
    free(p);
}

void fkc_rfft_forward(fkc_rfft *p, const double *in, double *re, double *im)
{
    kiss_fftr(p->fwd, in, p->cpx);
    int nb = p->n / 2 + 1;
    for (int i = 0; i < nb; i++) {
        re[i] = p->cpx[i].r;
        im[i] = p->cpx[i].i;
    }
}

void fkc_rfft_inverse(fkc_rfft *p, const double *re, const double *im, double *out)
{
    int nb = p->n / 2 + 1;
    for (int i = 0; i < nb; i++) {
        p->cpx[i].r = re[i];
        p->cpx[i].i = im[i];
    }
    kiss_fftri(p->inv, p->cpx, out);
    double s = 1.0 / p->n;             /* kissfft inverse is unnormalised */
    for (int i = 0; i < p->n; i++)
        out[i] *= s;
}

void fkc_hann_periodic(double *w, int n)
{
    for (int k = 0; k < n; k++)
        w[k] = 0.5 - 0.5 * cos(2.0 * M_PI * k / n);
}
