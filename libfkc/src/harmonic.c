/* SPDX-License-Identifier: MIT
 *
 * The harmonic sieve (SPEC §6.4) on the integer frequency grid:
 * harmonic n of a fundamental at frequency index q0 sits at q0 + harm_off[n].
 * The sieve's f0 is then refined to the amplitude-weighted geometric mean of
 * f_i / n_i over the tracks on its grid (the grid step alone is 0.5 %).
 */
#include "harmonic.h"
#include "quant.h"
#include <math.h>
#include <stdlib.h>

#define HARM_N 32
#define Q0_MIN 19                    /* 60 Hz */
#define Q0_MAX 330                   /* 1200 Hz */

/* rint(72 * log2(n)), n = 0..32 (n = 0 unused) */
static const int16_t harm_off[HARM_N + 1] = {
    0, 0, 72, 114, 144, 167, 186, 202, 216, 228, 239, 249, 258, 266, 274,
    281, 288, 294, 300, 306, 311, 316, 321, 326, 330, 334, 338, 342, 346,
    350, 353, 357, 360
};
/* rint(1024 * 10^(3 qa / 20)), qa = -22..0: linear amplitude weights */
static const int16_t amp_w[-FKC_AMP_QMIN + 1] = {
    1, 1, 1, 1, 2, 3, 4, 6, 8, 11, 16, 23, 32, 46, 65, 91, 129, 182, 257,
    363, 513, 725, 1024
};

/* Nearest harmonic number (1..HARM_N, ties to the lower) to an offset d
 * above the fundamental; its distance in steps goes to *dist. */
static int harm_near(int32_t d, int32_t *dist)
{
    int lo = 1, hi = HARM_N;
    while (lo < hi) {                 /* first n with harm_off[n] >= d */
        int mid = (lo + hi) / 2;
        if (harm_off[mid] < d)
            lo = mid + 1;
        else
            hi = mid;
    }
    int n = lo;
    if (n > 1 && d - harm_off[n - 1] <= abs(harm_off[n] - d))
        n--;
    *dist = abs(d - harm_off[n]);
    return n;
}

double fkc_harm_f0(const int16_t *qf, const int16_t *qa, int K)
{
    int32_t f[FKC_K_MAX], w[FKC_K_MAX];
    double fh[FKC_K_MAX];
    int n = 0;
    int64_t total = 0;
    for (int s = 0; s < K; s++)
        if (qa[s] > FKC_AMP_QMIN - 1) {
            fh[n] = fkc_dq_freq(qf[s]);
            f[n] = qf[s];
            w[n] = amp_w[fkc_iclip(qa[s], FKC_AMP_QMIN, 0) - FKC_AMP_QMIN];
            total += w[n];
            n++;
        }
    if (n < 3)
        return 0.0;
    /* candidates: the 6 strongest tracks divided by 1..10 */
    int top[6], ntop = 0;             /* strongest first, ties: lower slot */
    for (int i = 0; i < n; i++) {
        int j = ntop < 6 ? ntop++ : 6;
        while (j > 0 && w[top[j - 1]] < w[i]) {
            if (j < 6)
                top[j] = top[j - 1];
            j--;
        }
        if (j < 6)
            top[j] = i;
    }
    int64_t sc[Q0_MAX + 1] = {0};
    uint8_t done[Q0_MAX + 1] = {0};
    int64_t best = 0;
    for (int k = 0; k < ntop; k++)
        for (int h = 1; h <= 10; h++) {
            int32_t c = f[top[k]] - harm_off[h];
            if (c < Q0_MIN || c > Q0_MAX || done[c])
                continue;
            done[c] = 1;
            for (int i = 0; i < n; i++) {
                int32_t dist;
                if (f[i] - c >= -1) {
                    harm_near(f[i] - c, &dist);
                    if (dist <= 1)
                        sc[c] += w[i];
                }
            }
            if (sc[c] > best)
                best = sc[c];
        }
    /* 60 % of the weight on the grid; the highest candidate within 90 % of
     * the best wins (against sub-harmonics) */
    if (10 * best < 6 * total)
        return 0.0;
    int32_t q0 = -1;
    for (int32_t c = Q0_MAX; c >= Q0_MIN && q0 < 0; c--)
        if (done[c] && 10 * sc[c] >= 9 * best)
            q0 = c;
    double f0 = fkc_dq_freq(q0), sl = 0.0, sw = 0.0;
    for (int i = 0; i < n; i++) {
        double fi = fh[i];
        double h = rint(fi / f0);
        if (h >= 1.0 && fabs(72.0 * log2(fi / (h * f0))) <= 1.0 + FKC_TIE_EPS) {
            sl += w[i] * log(fi / h);
            sw += w[i];
        }
    }
    return sw > 0.0 ? exp(sl / sw) : f0;
}
