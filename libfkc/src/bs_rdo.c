/* SPDX-License-Identifier: MIT
 *
 * The encoder's choices inside the bitstream writer (see bs_rdo.h).
 */
#include "bs_rdo.h"
#include "bs_model.h"
#include "enc_config.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---- noise update planning ---- */

uint32_t fkc_bs_noise_next_update(const int16_t *qn, const int32_t *cur, uint32_t t, uint32_t nf)
{
    uint32_t best = 1;
    for (uint32_t g = 2; g <= FKC_NOISE_IMAX && t + g < nf; g++) {
        const int16_t *Z = qn + (size_t)(t + g) * FKC_N_NOISE;
        int ok = 1;
        for (int b = 0; b < FKC_N_NOISE && ok; b++) {
            int32_t z = cur[b] + fkc_iclip(Z[b] - cur[b], -FKC_DN_MAX, FKC_DN_MAX);
            for (uint32_t k = 1; k < g && ok; k++)
                ok = abs(backfill_value(cur[b], z, (int32_t)k, (int32_t)g) -
                         qn[(size_t)(t + k) * FKC_N_NOISE + b]) <= ENC_NOISE_THR;
        }
        if (!ok)
            break;
        best = g;
    }
    return t + best;
}

/* ---- frequency trajectory choice ---- */

#define TR_NZ (2 * ENC_TR_RANGE + 1)        /* candidates: round(v) - 2 .. round(v) + 2 */
#define TR_NS (TR_NZ * 3)                 /* x the class of the track's own previous delta */

typedef struct {
    const bs_track_rec *R;
    const int16_t *base;                  /* the recording pass's reconstruction (births) */
    const int16_t *pass0;                 /* pass 0's reconstruction (the error bound) */
    const float *v;                       /* unquantised frequencies, steps */
    int16_t *q;                           /* out: the chosen values at coded cells */
} freq_choice;

/* One track: cells[0 .. n) are its caller cells in time order (cells[0] its
 * birth); the other arguments are scratch of at least n stages. */
static int choose_track(const freq_choice *P, const uint32_t *cells, int n, double *lim,
                         double *acc, int8_t *bp, int32_t *zc, int8_t *nz, int *sc)
{
    const int nctx = 3, MAX = FKC_DF_MAX, lo = 0, hi = FKC_F_QMAX, FN = TR_FN;
#define VV(i) ((double)P->v[cells[i]])
    /* the error bounds */
    for (int i = 0; i < n; i++)
        lim[i] = fmax(ENC_TR_TOL, fabs(P->pass0[cells[i]] - VV(i))) + 1e-9;
    /* stage 0: the birth's value, own context "no previous delta" */
    zc[0] = P->base[cells[0]];
    nz[0] = 1;
    for (int s = 0; s < TR_NS; s++)
        acc[s] = INFINITY;
    acc[dcls(0)] = 0.0;
    int pend = -1, nst = 1;
    for (int i = 1; i < n; i++) {
        uint32_t cell = cells[i];
        int r = P->R->role[cell];
        if (r == TR_HELD) {
            pend = i;
            continue;
        }
        if (r != TR_ONE && r != TR_TWO)
            break;
        int two = r == TR_TWO, m = two ? 2 : 1;
        const uint16_t *snap = P->R->pool + (size_t)P->R->snap[cell] * TR_SNAP;
        double v = VV(i);
        int32_t q = fkc_rint_clip(v, lo, hi);
        /* sorted distinct candidates */
        int32_t cz[TR_NZ];
        int ncz = 0;
        for (int d = -ENC_TR_RANGE; d <= ENC_TR_RANGE; d++) {
            int32_t z = fkc_iclip(q + d, lo, hi);
            if (ncz == 0 || z != cz[ncz - 1])
                cz[ncz++] = z;
        }
        const double *pa = acc + (size_t)(nst - 1) * TR_NS;
        const int32_t *pz = zc + (size_t)(nst - 1) * TR_NZ;
        double *ca = acc + (size_t)nst * TR_NS;
        int8_t *cb = bp + (size_t)nst * TR_NS;
        int32_t *czs = zc + (size_t)nst * TR_NZ;
        for (int s = 0; s < TR_NS; s++) {
            ca[s] = INFINITY;
            cb[s] = -1;
        }
        int any = 0;
        for (int j = 0; j < ncz; j++) {
            int32_t z = cz[j];
            czs[j] = z;
            if (fabs(z - v) > lim[i] && z != q)
                continue;
            double ez = ENC_TR_W * ((z - v) * (z - v));
            for (int k = 0; k < nz[nst - 1]; k++)
                for (int c = 0; c < nctx; c++) {
                    double cprev = pa[k * 3 + c];
                    if (!isfinite(cprev))
                        continue;
                    int32_t a = pz[k], d = z - a;
                    if (abs(d) > m * MAX)
                        continue;
                    double e = ez;
                    if (pend == i - 1) {
                        double x = a + fkc_floordiv2(d);
                        double vp = VV(pend);
                        if (fabs(x - vp) > lim[pend])
                            continue;
                        e += ENC_TR_W * ((x - vp) * (x - vp));
                    }
                    const uint16_t *mm = snap + c * FN;
                    double cost = cprev + log2((double)mm[0] / mm[1 + d + m * MAX]) + e;
                    int nc = dcls(two ? fkc_floordiv2(d) : d);
                    if (cost < ca[j * 3 + nc]) {
                        ca[j * 3 + nc] = cost;
                        cb[j * 3 + nc] = (int8_t)(k * 3 + c);
                    }
                    any = 1;
                }
        }
        if (!any) {
            /* infeasible: pass 0's value (as reachable) from the cheapest state */
            int bk = -1;
            for (int k = 0; k < nz[nst - 1]; k++)
                for (int c = 0; c < nctx; c++)
                    if (isfinite(pa[k * 3 + c]) && (bk < 0 || pa[k * 3 + c] < pa[bk]))
                        bk = k * 3 + c;
            int32_t a = pz[bk / 3];
            int32_t z = a + fkc_iclip(P->pass0[cell] - a, -m * MAX, m * MAX), d = z - a;
            const uint16_t *mm = snap + (bk % 3) * FN;
            int nc = dcls(two ? fkc_floordiv2(d) : d);
            for (int s = 0; s < TR_NS; s++)
                ca[s] = INFINITY, cb[s] = -1;
            czs[0] = z;
            ncz = 1;
            ca[nc] = pa[bk] + log2((double)mm[0] / mm[1 + d + m * MAX]);
            cb[nc] = (int8_t)bk;
        }
        nz[nst] = (int8_t)ncz;
        sc[nst] = i;
        nst++;
        pend = -1;
    }
    if (nst < 2)
        return 0;
    /* a trailing odd frame holds the last value */
    double *la = acc + (size_t)(nst - 1) * TR_NS;
    const int32_t *lz = zc + (size_t)(nst - 1) * TR_NZ;
    if (pend >= 0)
        for (int k = 0; k < nz[nst - 1]; k++)
            for (int c = 0; c < nctx; c++) {
                double *x = &la[k * 3 + c];
                if (!isfinite(*x))
                    continue;
                double e = lz[k] - VV(pend);
                *x = *x + ENC_TR_W * (e * e) + (fabs(e) <= lim[pend] ? 0.0 : 1e6);
            }
    int best = -1;
    for (int k = 0; k < nz[nst - 1]; k++)
        for (int c = 0; c < nctx; c++)
            if (isfinite(la[k * 3 + c]) && (best < 0 || la[k * 3 + c] < la[best]))
                best = k * 3 + c;
    for (int g = nst - 1; g > 0; g--) {
        P->q[cells[sc[g]]] = (int16_t)zc[(size_t)g * TR_NZ + best / 3];
        best = bp[(size_t)g * TR_NS + best];
    }
    return 1;
#undef VV
}

int fkc_bs_choose_freqs(const bs_track_rec *R, const int16_t *base, const int16_t *pass0,
                        const float *v, int16_t *q, uint32_t nf, int K)
{
    const freq_choice c = { .R = R, .base = base, .pass0 = pass0, .v = v, .q = q };
    const freq_choice *P = &c;
    size_t n = (size_t)nf * K;
    int32_t nt = R->ntid;
    if (nt == 0)
        return 1;
    uint32_t *cnt = calloc((size_t)nt + 1, sizeof(uint32_t));
    uint32_t *cells = malloc(n * sizeof(uint32_t));
    int ok = cnt && cells;
    uint32_t maxlen = 0;
    if (ok) {
        for (size_t i = 0; i < n; i++)
            if (R->tid[i] >= 0)
                cnt[R->tid[i] + 1]++;
        for (int32_t k = 0; k < nt; k++) {
            maxlen = cnt[k + 1] > maxlen ? cnt[k + 1] : maxlen;
            cnt[k + 1] += cnt[k];
        }
        uint32_t *fill = malloc((size_t)nt * sizeof(uint32_t));
        ok = fill != NULL;
        if (ok) {
            memcpy(fill, cnt, (size_t)nt * sizeof(uint32_t));
            for (size_t i = 0; i < n; i++)        /* t ascending: time order */
                if (R->tid[i] >= 0)
                    cells[fill[R->tid[i]]++] = (uint32_t)i;
            free(fill);
        }
    }
    double *lim = ok ? malloc(maxlen * sizeof(double)) : NULL;
    double *acc = ok ? malloc((size_t)maxlen * TR_NS * sizeof(double)) : NULL;
    int8_t *bp = ok ? malloc((size_t)maxlen * TR_NS) : NULL;
    int32_t *zc = ok ? malloc((size_t)maxlen * TR_NZ * sizeof(int32_t)) : NULL;
    int8_t *nz = ok ? malloc(maxlen) : NULL;
    int *sc = ok ? malloc(maxlen * sizeof(int)) : NULL;
    ok = ok && lim && acc && bp && zc && nz && sc;
    for (int32_t k = 0; ok && k < nt; k++)
        choose_track(P, cells + cnt[k], (int)(cnt[k + 1] - cnt[k]), lim, acc, bp, zc, nz, sc);
    free(cnt); free(cells); free(lim); free(acc); free(bp); free(zc); free(nz); free(sc);
    return ok;
}

void fkc_bs_track_rec_free(bs_track_rec *R)
{
    free(R->role); free(R->tid); free(R->snap); free(R->pool);
    memset(R, 0, sizeof *R);
}

int fkc_bs_track_rec_init(bs_track_rec *R, size_t cells)
{
    memset(R, 0, sizeof *R);
    R->role = calloc(cells, 1);
    R->tid = malloc(cells * sizeof(int32_t));
    R->snap = malloc(cells * sizeof(int32_t));
    if (!R->role || !R->tid || !R->snap) {
        fkc_bs_track_rec_free(R);
        return 0;
    }
    for (size_t i = 0; i < cells; i++)
        R->tid[i] = R->snap[i] = -1;
    return 1;
}
