/* SPDX-License-Identifier: MIT
 *
 * DSP primitives of both sides: the real FFT (kissfft in double precision)
 * and the periodic Hann window.
 */
#ifndef FKC_DSP_H
#define FKC_DSP_H

#include "fkc_internal.h"

/* Real FFT plan for a fixed power-of-two size. A plan carries scratch
 * space: use one per thread. */
typedef struct fkc_rfft fkc_rfft;

fkc_rfft *fkc_rfft_new(int n);
void fkc_rfft_free(fkc_rfft *p);
/* Forward: in[n] -> re/im[n/2+1], X[k] = sum in[j] e^(-2 pi i jk/n), unnormalised. */
void fkc_rfft_forward(fkc_rfft *p, const double *in, double *re, double *im);
/* Inverse: re/im[n/2+1] -> out[n], scaled by 1/n (the inverse of forward). */
void fkc_rfft_inverse(fkc_rfft *p, const double *re, const double *im, double *out);

/* The periodic Hann window: w[k] = 0.5 - 0.5 cos(2 pi k / n), k = 0 .. n-1. */
void fkc_hann_periodic(double *w, int n);

#endif
