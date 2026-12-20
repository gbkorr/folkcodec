/* SPDX-License-Identifier: MIT
 *
 * Selection (see select.h): the comb, linking, whole-track selection and
 * the amplitude median. The candidate scores and the
 * proto-tracks are computed once per file; fkc_proto_select runs once per
 * rate-control probe. A candidate continues a track when its relative
 * deviation from the track's previous frequency, or from that frequency
 * moved by the frame's common pitch shift, is below the link tolerance
 * ENC_LINK_TOL; a track on a tooth of the comb follows its tooth.
 */
#include "select.h"
#include "enc_config.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static int dbl_cmp_asc(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return x < y ? -1 : (x > y ? 1 : 0);
}

/* ---- the comb: the main voice's pitch track ----
 *
 * Hypotheses of a frame: each of its CT_TOP loudest clear peaks as harmonic
 * 1 .. CT_HMAX. Salience of a hypothesis g: over its teeth up to CT_FTOP Hz
 * (weights 0.9^(k-1)), the strength of the tooth's strongest candidate minus
 * CT_GAP x that of the strongest candidate between this tooth and the one
 * before, where strength = clip(SNR - 6, 0, 30) dB: the octave below has
 * every other tooth empty, a multiple has the skipped harmonics between its
 * teeth. The CT_KEEP best hypotheses that are more than 1.5 % apart go into
 * a Viterbi search over the file with an unvoiced state (costs in dB of
 * salience: CT_STEP per 1 % of pitch movement, at most CT_JUMP; CT_UV to
 * start or end; an unvoiced frame costs as much as a comb of salience
 * CT_THETA). */
#define CT_TOP 12
#define CT_HMAX 10
#define CT_KEEP 6
#define CT_KMAX 20
#define CT_FTOP 5000.0
#define CT_GAP 0.5
#define CT_STEP 0.5
#define CT_JUMP 6.0
#define CT_UV 3.0
#define CT_THETA 5.0

typedef struct {
    double s, g;
} ct_hyp;

static int ct_hyp_desc(const void *a, const void *b)
{
    const ct_hyp *x = a, *y = b;
    if (x->s != y->s)
        return x->s > y->s ? -1 : 1;
    return x->g > y->g ? -1 : (x->g < y->g ? 1 : 0);
}

static double ct_salience(const double *F, const float *snr, int n, double g)
{
    double pk[CT_KMAX + 2] = { 0 }, gp[CT_KMAX + 2] = { 0 };
    int nk = (int)(CT_FTOP / g);
    if (nk > CT_KMAX)
        nk = CT_KMAX;
    for (int i = 0; i < n; i++) {
        double st = fmin(30.0, fmax(0.0, snr[i] - 6.0));
        if (st <= 0.0)
            continue;
        double h = F[i] / g, k = floor(h + 0.5);
        if (k >= 1.0 && k <= nk && fabs(F[i] - k * g) < fmin(0.03 * k * g, 0.2 * g)) {
            if (st > pk[(int)k])
                pk[(int)k] = st;
        } else {
            double kc = ceil(h);
            if (kc >= 1.0 && kc <= nk && fabs(h - k) >= 0.2 && st > gp[(int)kc])
                gp[(int)kc] = st;
        }
    }
    double acc = 0.0, wsum = 0.0, w = 1.0;
    for (int k = 1; k <= nk; k++, w *= 0.9) {
        acc += w * (pk[k] - CT_GAP * gp[k]);
        wsum += w;
    }
    return acc / wsum;
}

/* f0 of every frame into out (0 = none). Returns 0 when out of memory. */
static int comb_track(const fkc_cand_scores *sc, const fkc_analysis *an, double *out)
{
    const uint32_t nf = an->nf;
    ct_hyp *H = malloc((size_t)(nf ? nf : 1) * CT_KEEP * sizeof *H);
    uint8_t *nh = calloc(nf ? nf : 1, 1);
    int8_t *back = malloc((size_t)(nf ? nf : 1) * (CT_KEEP + 1));
    if (!H || !nh || !back) {
        free(H); free(nh); free(back);
        return 0;
    }
    for (uint32_t t = 0; t < nf; t++) {
        const double *F = an->freq + (size_t)t * ENC_MAX_CAND;
        const float *snr = sc->snr + (size_t)t * ENC_MAX_CAND;
        ct_hyp all[CT_TOP * CT_HMAX];
        int na = 0, nt = 0;
        for (int i = 0; i < an->n[t] && nt < CT_TOP; i++) {      /* loudest first */
            if (snr[i] < ENC_BIRTH_SNR_DB)
                continue;
            nt++;
            for (int h = 1; h <= CT_HMAX; h++) {
                double g = F[i] / h;
                if (g >= 60.0 && g <= 1300.0) {
                    all[na].g = g;
                    all[na++].s = ct_salience(F, snr, an->n[t], g);
                }
            }
        }
        qsort(all, (size_t)na, sizeof *all, ct_hyp_desc);
        ct_hyp *Ht = H + (size_t)t * CT_KEEP;
        for (int i = 0; i < na && nh[t] < CT_KEEP; i++) {
            int far = 1;
            for (int j = 0; j < nh[t] && far; j++)
                far = fabs(all[i].g / Ht[j].g - 1.0) > 0.015;
            if (far)
                Ht[nh[t]++] = all[i];
        }
    }
    /* Viterbi; state CT_KEEP = unvoiced */
    double cost[CT_KEEP + 1], nxt[CT_KEEP + 1];
    for (int j = 0; j < nh[0]; j++)
        cost[j] = -H[j].s;
    cost[CT_KEEP] = -CT_THETA;
    for (uint32_t t = 1; t < nf; t++) {
        const ct_hyp *Hp = H + (size_t)(t - 1) * CT_KEEP, *Hc = H + (size_t)t * CT_KEEP;
        int8_t *bt = back + (size_t)t * (CT_KEEP + 1);
        for (int j = 0; j < nh[t]; j++) {
            double best = INFINITY;
            int bi = CT_KEEP;
            for (int i = 0; i < nh[t - 1]; i++) {
                double c = cost[i] + fmin(CT_STEP * 100.0 * fabs(log(Hc[j].g / Hp[i].g)), CT_JUMP);
                if (c < best) {
                    best = c;
                    bi = i;
                }
            }
            if (cost[CT_KEEP] + CT_UV < best) {
                best = cost[CT_KEEP] + CT_UV;
                bi = CT_KEEP;
            }
            nxt[j] = best - Hc[j].s;
            bt[j] = (int8_t)bi;
        }
        double best = INFINITY;
        int bi = CT_KEEP;
        for (int i = 0; i < nh[t - 1]; i++)
            if (cost[i] + CT_UV < best) {
                best = cost[i] + CT_UV;
                bi = i;
            }
        if (cost[CT_KEEP] < best) {
            best = cost[CT_KEEP];
            bi = CT_KEEP;
        }
        nxt[CT_KEEP] = best - CT_THETA;
        bt[CT_KEEP] = (int8_t)bi;
        memcpy(cost, nxt, sizeof cost);
    }
    if (nf) {
        int j = CT_KEEP;
        double best = cost[CT_KEEP];
        for (int i = nh[nf - 1] - 1; i >= 0; i--)
            if (cost[i] <= best) {
                best = cost[i];
                j = i;
            }
        for (uint32_t t = nf; t-- > 0;) {
            out[t] = j < CT_KEEP ? H[(size_t)t * CT_KEEP + j].g : 0.0;
            if (t)
                j = back[(size_t)t * (CT_KEEP + 1) + j];
        }
    }
    free(H); free(nh); free(back);
    return 1;
}

/* The comb of the file and every candidate's place on it (sc->f0, sc->hk). */
static int comb_build(fkc_cand_scores *sc, const fkc_analysis *an)
{
    const uint32_t nf = an->nf;
    sc->f0 = calloc(nf ? nf : 1, sizeof(float));
    sc->hk = calloc((size_t)(nf ? nf : 1) * ENC_MAX_CAND, 1);
    double *raw = malloc((nf ? nf : 1) * sizeof(double));
    if (!sc->f0 || !sc->hk || !raw || !comb_track(sc, an, raw)) {
        free(raw);
        return 0;
    }
    for (uint32_t t = 0; t < nf; t++) {
        const double g = raw[t];
        sc->f0[t] = (float)g;
        if (g <= 0.0)
            continue;
        const double *F = an->freq + (size_t)t * ENC_MAX_CAND;
        int8_t *H = sc->hk + (size_t)t * ENC_MAX_CAND;
        for (int i = 0; i < an->n[t]; i++) {
            double k = floor(F[i] / g + 0.5);
            if (k >= 1.0 && fabs(F[i] - k * g) < fmin(0.03 * k * g, 0.2 * g))
                H[i] = (int8_t)(k > 127.0 ? 127 : k);
            else
                H[i] = -1;                         /* between the teeth */
        }
    }
    free(raw);
    return 1;
}

int fkc_score_candidates(fkc_cand_scores *sc, const fkc_analysis *an)
{
    const uint32_t nf = an->nf;
    memset(sc, 0, sizeof *sc);
    sc->an = an;
    sc->snr = malloc((size_t)nf * ENC_MAX_CAND * sizeof(float));
    sc->rel = malloc((size_t)nf * ENC_MAX_CAND * sizeof(float));
    double *top = malloc((nf ? nf : 1) * sizeof(double));
    if (!sc->snr || !sc->rel || !top) {
        free(top);
        fkc_cand_scores_free(sc);
        return 0;
    }
    for (uint32_t t = 0; t < nf; t++) {
        const double *A = an->amp + (size_t)t * ENC_MAX_CAND;
        const double *FL = an->floorp + (size_t)t * ENC_MAX_CAND;
        float *S = sc->snr + (size_t)t * ENC_MAX_CAND;
        for (int i = 0; i < an->n[t]; i++) {
            double fl = FL[i] > 1e-20 ? FL[i] : 1e-20;
            S[i] = (float)(10.0 * log10(A[i] * A[i] / 2.0 / fl));
        }
        top[t] = an->n[t] > 0 ? 20.0 * log10(A[0]) : -400.0;
    }
    if (!comb_build(sc, an)) {
        free(top);
        fkc_cand_scores_free(sc);
        return 0;
    }
    for (uint32_t t = 0; t < nf; t++) {
        double ref = -400.0;
        for (long u = (long)t - ENC_DEPTH_WIN; u <= (long)t + ENC_DEPTH_WIN; u++)
            if (u >= 0 && u < (long)nf && top[u] > ref)
                ref = top[u];
        const double *A = an->amp + (size_t)t * ENC_MAX_CAND;
        float *R = sc->rel + (size_t)t * ENC_MAX_CAND;
        for (int i = 0; i < an->n[t]; i++) {
            double L = 20.0 * log10(A[i]);
            /* the level score: a tonal peak ranks above a noisy one */
            double sv = sc->snr[(size_t)t * ENC_MAX_CAND + i];
            L += ENC_SNR_WEIGHT * (fmin(ENC_SNR_CLIP, fmax(0.0, sv)) - ENC_SNR_CENTRE);
            R[i] = (float)(L - ref);
        }
    }
    free(top);
    return 1;
}

void fkc_cand_scores_free(fkc_cand_scores *sc)
{
    free(sc->snr);
    free(sc->rel);
    free(sc->f0);
    free(sc->hk);
    memset(sc, 0, sizeof *sc);
}

/* Common log-frequency shift of the continuing tracks this frame: for each
 * previously active slot, the log ratio to its nearest candidate within
 * +-6 %, then the amplitude-weighted median over slots (0 with fewer than 3
 * votes). Vibrato and glides move every harmonic of a source by the same
 * log ratio, often by more than the 3 % link tolerance per 20 ms frame. */
static double common_shift(const double *prev_f, const double *prev_a,
                           const uint8_t *prev_on, int K, const double *cf, int nc)
{
    double r[FKC_K_MAX], w[FKC_K_MAX];
    int n = 0;
    for (int s = 0; s < K; s++) {
        if (!prev_on[s])
            continue;
        double best = 1.0;
        int bj = -1;
        for (int j = 0; j < nc; j++) {
            double d = fabs(cf[j] / prev_f[s] - 1.0);
            if (d < best) {
                best = d;
                bj = j;
            }
        }
        if (bj >= 0 && best < ENC_SHIFT_DEV) {
            /* insertion by ratio, ties keep slot order */
            double v = log(cf[bj] / prev_f[s]);
            int i = n++;
            while (i > 0 && r[i - 1] > v) {
                r[i] = r[i - 1];
                w[i] = w[i - 1];
                i--;
            }
            r[i] = v;
            w[i] = prev_a[s];
        }
    }
    if (n < ENC_SHIFT_VOTES)
        return 0.0;
    double tot = 0.0, acc = 0.0;
    for (int i = 0; i < n; i++)
        tot += w[i];
    for (int i = 0; i < n; i++) {
        acc += w[i];
        if (acc >= 0.5 * tot)
            return r[i];
    }
    return r[n - 1];
}

static void sort_slots_desc(int *order, int n, const double *key)
{
    for (int i = 1; i < n; i++) {        /* insertion: descending key, tie -> ascending slot */
        int s = order[i], j = i;
        while (j > 0 && key[order[j - 1]] < key[s]) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = s;
    }
}

/* Selection state carried from frame to frame, per slot. */
typedef struct {
    int K;
    double prev_f[FKC_K_MAX], prev_a[FKC_K_MAX];   /* the track's last frequency, amplitude */
    uint8_t prev_on[FKC_K_MAX];       /* the slot was active in the previous frame */
    uint8_t cur_on[FKC_K_MAX];        /* ... and is in this frame */
    int8_t hk[FKC_K_MAX];             /* the track's place on the comb (its last cell) */
    double hf0[FKC_K_MAX];            /* ... and the comb's f0 in that frame (0 = on no tooth) */
} sel_state;

/* The frame being selected. */
typedef struct {
    uint32_t t;
    int nc;                           /* candidates */
    const double *fa, *aa;            /* their frequencies and amplitudes */
    const float *rl, *sn;             /* their relative levels and SNRs */
    const int8_t *hk;                 /* their places on the comb */
    double D;                         /* birth depth */
    double shift;                     /* common pitch shift, as a ratio */
    double *Ft, *At;                  /* the frame's output rows */
    uint8_t *Bt;
    uint8_t used[ENC_MAX_CAND];       /* candidates claimed in this frame */
    const float *f0;                  /* the comb of every frame (fkc_cand_scores.f0) */
    uint8_t tooth[128];               /* teeth taken by a track in this frame */
} sel_frame;

/* The comb of frame t continues a comb of pitch g: it moved less than
 * ENC_COMB_NOTE. */
static int comb_cont(const sel_frame *fr, uint32_t t, double g)
{
    double f = fr->f0[t];
    return f > 0.0 && fabs(f / g - 1.0) < ENC_COMB_NOTE;
}

/* Slot s takes candidate j in this frame and remembers its place on the
 * comb. */
static void take(sel_state *S, sel_frame *fr, int s, int j)
{
    fr->Ft[s] = fr->fa[j];
    fr->At[s] = fr->aa[j];
    fr->used[j] = 1;
    S->cur_on[s] = 1;
    S->hk[s] = fr->hk[j];
    S->hf0[s] = S->hk[s] > 0 ? fr->f0[fr->t] : 0.0;
}

/* Step 2 of SPEC §7.7: the tracks of the previous frame, loudest first. */
static void continue_tracks(sel_state *S, sel_frame *fr, fkc_select_stats *st)
{
    const int K = S->K, nc = fr->nc;
    const double *fa = fr->fa;
    const float *rl = fr->rl, *sn = fr->sn;
    int order[FKC_K_MAX], non = 0;
    for (int s = 0; s < K; s++)
        if (S->prev_on[s])
            order[non++] = s;
    sort_slots_desc(order, non, S->prev_a);
    const double shift = fr->shift;
    for (int oi = 0; oi < non; oi++) {
        int s = order[oi];
        double pf = S->prev_f[s] * shift;
        int best = -1, weak = 0, taken = 0;
        double bestsc = -INFINITY;
        /* inside a note the track of tooth k takes a candidate on tooth k,
         * the nearest to where the comb moved it, however far the tooth
         * moved; a tooth serves one track per frame */
        const int onk = S->hk[s] > 0 && S->hf0[s] > 0.0 && comb_cont(fr, fr->t, S->hf0[s]);
        const double cpf = onk ? S->prev_f[s] * fr->f0[fr->t] / S->hf0[s] : 0.0;
        if (onk && fr->tooth[S->hk[s]]) {
            st->deaths[FKC_DEATH_TAKEN]++;
            continue;
        }
        for (int j = 0; j < nc; j++) {
            double dev = fabs(fa[j] / S->prev_f[s] - 1.0);
            if (onk) {
                if (fr->hk[j] != S->hk[s])
                    continue;
                dev = fabs(fa[j] / cpf - 1.0);
            } else {
                if (shift != 1.0)
                    dev = fmin(dev, fabs(fa[j] / pf - 1.0));
                if (dev >= ENC_LINK_TOL)
                    continue;
            }
            if (fr->used[j]) {
                taken = 1;
                continue;
            }
            if (sn[j] < ENC_CONT_MIN_SNR_DB) {
                weak = 1;
                continue;
            }
            double score = rl[j] - ENC_CONT_PICK_DB * 100.0 * dev;
            if (score > bestsc) {
                bestsc = score;
                best = j;
            }
        }
        if (best < 0) {
            st->deaths[weak ? FKC_DEATH_WEAK : (taken ? FKC_DEATH_TAKEN : FKC_DEATH_GONE)]++;
            continue;
        }
        take(S, fr, s, best);
        if (S->hk[s] > 0)
            fr->tooth[S->hk[s]] = 1;
    }
}

/* Step 3: births into the free slots, loudest first. One birth per tooth of
 * the comb: a harmonic that sweeps during the analysis window shows as two
 * or three peaks on its tooth, and a tooth that a continuing track holds, or
 * that a louder candidate of this frame is about to take, accepts no birth. */
static void add_births(sel_state *S, sel_frame *fr)
{
    const int K = S->K, nc = fr->nc;
    const float *rl = fr->rl, *sn = fr->sn;
    int rest[ENC_MAX_CAND], nrest = 0;
    uint8_t tooth[128];
    memset(tooth, 0, sizeof tooth);
    for (int s = 0; s < K; s++)
        if (S->cur_on[s] && S->hk[s] > 0)
            tooth[S->hk[s]] = 1;
    for (int j = 0; j < nc; j++)                  /* loudest first */
        if (!fr->used[j] && rl[j] >= -fr->D && sn[j] >= ENC_BIRTH_SNR_DB) {
            if (fr->hk[j] > 0) {
                if (tooth[fr->hk[j]])
                    continue;
                tooth[fr->hk[j]] = 1;
            }
            rest[nrest++] = j;
        }
    for (int i = 1; i < nrest; i++) {    /* stable: descending level */
        int j = rest[i], k = i;
        while (k > 0 && rl[rest[k - 1]] < rl[j]) {
            rest[k] = rest[k - 1];
            k--;
        }
        rest[k] = j;
    }
    for (int s = 0, ri = 0; s < K && ri < nrest; s++)
        if (!S->cur_on[s]) {
            take(S, fr, s, rest[ri++]);
            fr->Bt[s] = 1;
        }
}

void fkc_select_tracks(const fkc_cand_scores *sc, double D, int K, double *F, double *A,
                       uint8_t *B, fkc_select_stats *st)
{
    const fkc_analysis *an = sc->an;
    const uint32_t nf = an->nf;
    sel_state S;
    memset(&S, 0, sizeof S);
    S.K = K;
    sel_frame fr;
    fr.f0 = sc->f0;
    fr.D = D;

    memset(F, 0, (size_t)nf * K * sizeof(double));
    memset(A, 0, (size_t)nf * K * sizeof(double));
    memset(B, 0, (size_t)nf * K);

    for (uint32_t t = 0; t < nf; t++) {
        fr.t = t;
        fr.nc = an->n[t];
        fr.fa = an->freq + (size_t)t * ENC_MAX_CAND;
        fr.aa = an->amp + (size_t)t * ENC_MAX_CAND;
        fr.rl = sc->rel + (size_t)t * ENC_MAX_CAND;
        fr.sn = sc->snr + (size_t)t * ENC_MAX_CAND;
        fr.hk = sc->hk + (size_t)t * ENC_MAX_CAND;
        memset(fr.tooth, 0, sizeof fr.tooth);
        fr.Ft = F + (size_t)t * K;
        fr.At = A + (size_t)t * K;
        fr.Bt = B + (size_t)t * K;
        memset(S.cur_on, 0, sizeof S.cur_on);
        memset(fr.used, 0, (size_t)(fr.nc > 0 ? fr.nc : 1));
        /* step 1: the common pitch shift */
        fr.shift = exp(common_shift(S.prev_f, S.prev_a, S.prev_on, K, fr.fa, fr.nc));

        continue_tracks(&S, &fr, st);
        add_births(&S, &fr);

        for (int s = 0; s < K; s++) {
            if (S.cur_on[s]) {
                S.prev_f[s] = fr.Ft[s];
                S.prev_a[s] = fr.At[s];
            }
            S.prev_on[s] = S.cur_on[s];
        }
    }
}

/* ---- whole-track selection (select.h) ---- */

void fkc_proto_free(fkc_proto *P)
{
    free(P->F); free(P->A); free(P->B); free(P->lev);
    free(P->t0); free(P->t1); free(P->slot); free(P->imp);
    memset(P, 0, sizeof *P);
}

/* Cut every proto-track that continues across an onset frame
 * t (onf[t]) and rises there by ENC_SPLIT_RISE_DB or more, where both pieces
 * keep at least ENC_MIN_TRACK frames: frame t becomes a birth, and cut[t]
 * marks it so that the importance treats the pieces as one track. */
static void split_at_onsets(fkc_proto *P, const uint8_t *onf, uint8_t *cut)
{
    const uint32_t nf = P->nf;
    const int K = P->K;
    const double rise = pow(10.0, ENC_SPLIT_RISE_DB / 20.0);
    for (int s = 0; s < K; s++) {
        uint32_t start = 0;            /* first frame of the current piece */
        for (uint32_t t = 0; t < nf; t++) {
            const size_t c = (size_t)t * K + s;
            if (P->A[c] <= 0.0)
                continue;
            if (t == 0 || P->A[c - K] <= 0.0 || P->B[c]) {
                start = t;
                continue;
            }
            if (!onf[t] || P->A[c] < rise * P->A[c - K] || t - start < ENC_MIN_TRACK)
                continue;
            uint32_t u = t + 1;        /* the rest of the track from t */
            while (u < nf && u - t < ENC_MIN_TRACK && P->A[(size_t)u * K + s] > 0.0 &&
                   !P->B[(size_t)u * K + s])
                u++;
            if (u - t < ENC_MIN_TRACK)
                continue;
            P->B[c] = 1;
            cut[c] = 1;
            start = t;
        }
    }
}

int fkc_proto_build(fkc_proto *P, const fkc_cand_scores *sc, const uint8_t *onf)
{
    const fkc_analysis *an = sc->an;
    const uint32_t nf = an->nf;
    const int K = FKC_K_MAX;
    const size_t cells = (size_t)nf * K;
    memset(P, 0, sizeof *P);
    P->nf = nf;
    P->K = K;
    P->F = malloc(cells * sizeof(double));
    P->A = malloc(cells * sizeof(double));
    P->B = malloc(cells);
    P->lev = malloc(cells * sizeof(float));
    double *top = malloc((nf ? nf : 1) * sizeof(double));
    if (!P->F || !P->A || !P->B || !P->lev || !top) {
        free(top);
        fkc_proto_free(P);
        return 0;
    }
    fkc_select_tracks(sc, ENC_TRACK_DEPTH, K, P->F, P->A, P->B, &P->st);
    uint8_t *cut = calloc(cells, 1);
    if (!cut) {
        free(top);
        fkc_proto_free(P);
        return 0;
    }
    split_at_onsets(P, onf, cut);

    /* the file reference: the 90th percentile over the frames of the
     * loudest candidate's level */
    for (uint32_t t = 0; t < nf; t++)
        top[t] = an->n[t] > 0 ? 20.0 * log10(an->amp[(size_t)t * ENC_MAX_CAND]) : -400.0;
    qsort(top, nf, sizeof(double), dbl_cmp_asc);
    const double fref = top[(size_t)(0.9 * (nf - 1))];
    free(top);
    /* the level of every cell: that of the candidate it took, with the SNR
     * weighting of the level score */
    for (size_t c = 0; c < cells; c++) {
        P->lev[c] = -400.0f;
        if (P->A[c] <= 0.0)
            continue;
        const size_t o = c / K * ENC_MAX_CAND;
        for (int j = 0; j < an->n[c / K]; j++)
            if (an->freq[o + j] == P->F[c]) {
                double sv = sc->snr[o + j];
                P->lev[c] = (float)(20.0 * log10(an->amp[o + j]) - fref + ENC_SNR_WEIGHT *
                            (fmin(ENC_SNR_CLIP, fmax(0.0, sv)) - ENC_SNR_CENTRE));
                break;
            }
    }
    /* the tracks and their importance: the mean level plus the length bonus;
     * NAN refuses a track at every depth. The pieces of a track cut at onsets
     * (cut) form one chain and share the chain's importance. */
    uint32_t n = 0;
    double chain_imp = NAN;
    for (int pass = 0; pass < 2; pass++) {
        n = 0;
        for (int s = 0; s < K; s++) {
            uint32_t t = 0;
            while (t < nf) {
                if (P->A[(size_t)t * K + s] <= 0.0) {
                    t++;
                    continue;
                }
                uint32_t u = t + 1;
                while (u < nf && P->A[(size_t)u * K + s] > 0.0 && !P->B[(size_t)u * K + s])
                    u++;
                if (pass && !cut[(size_t)t * K + s]) {
                    /* the chain: this piece and the pieces cut from it */
                    uint32_t v = u;
                    while (v < nf && cut[(size_t)v * K + s]) {
                        v++;
                        while (v < nf && P->A[(size_t)v * K + s] > 0.0 && !P->B[(size_t)v * K + s])
                            v++;
                    }
                    const uint32_t len = v - t;
                    double sum = 0.0;
                    for (uint32_t i = t; i < v; i++)
                        sum += P->lev[(size_t)i * K + s];
                    chain_imp = len < ENC_MIN_TRACK ? NAN : sum / len +
                        ENC_TRACK_LEN_DB * log2(fmin((double)len, ENC_TRACK_LEN_CAP) / ENC_TRACK_LEN0);
                }
                if (pass) {
                    P->t0[n] = t;
                    P->t1[n] = u;
                    P->slot[n] = (uint8_t)s;
                    P->imp[n] = chain_imp;
                }
                n++;
                t = u;
            }
        }
        if (!pass) {
            P->t0 = malloc((n ? n : 1) * sizeof(uint32_t));
            P->t1 = malloc((n ? n : 1) * sizeof(uint32_t));
            P->slot = malloc(n ? n : 1);
            P->imp = malloc((n ? n : 1) * sizeof(double));
            if (!P->t0 || !P->t1 || !P->slot || !P->imp) {
                free(cut);
                fkc_proto_free(P);
                return 0;
            }
        }
    }
    free(cut);
    P->ntr = n;
    return 1;
}

typedef struct {
    double imp;
    uint32_t i;
} proto_pick;

static int pick_desc(const void *x, const void *y)
{
    const proto_pick *p = x, *q = y;
    if (p->imp != q->imp)
        return p->imp > q->imp ? -1 : 1;
    return p->i < q->i ? -1 : (p->i > q->i ? 1 : 0);
}

int fkc_proto_select(const fkc_proto *P, double D, int K, const uint8_t *skip,
                     double *F, double *A, uint8_t *B)
{
    const uint32_t nf = P->nf;
    const int PK = P->K;
    memset(F, 0, (size_t)nf * K * sizeof(double));
    memset(A, 0, (size_t)nf * K * sizeof(double));
    memset(B, 0, (size_t)nf * K);
    proto_pick *pk = malloc((P->ntr ? P->ntr : 1) * sizeof *pk);
    if (!pk)
        return 0;
    uint32_t np = 0;
    for (uint32_t i = 0; i < P->ntr; i++)
        if (P->imp[i] >= -D && !(skip && skip[i]))   /* false for NAN */
            pk[np++] = (proto_pick){ .imp = P->imp[i], .i = i };
    qsort(pk, np, sizeof *pk, pick_desc);
    for (uint32_t n = 0; n < np; n++) {
        const uint32_t i = pk[n].i, a = P->t0[i], b = P->t1[i];
        const int s = P->slot[i];
        int dst = -1;
        for (int k = 0; k < K && dst < 0; k++) {
            int free_ = 1;
            for (uint32_t t = a; t < b && free_; t++)
                free_ = A[(size_t)t * K + k] <= 0.0;
            if (free_)
                dst = k;
        }
        if (dst < 0)
            continue;
        for (uint32_t t = a; t < b; t++) {
            F[(size_t)t * K + dst] = P->F[(size_t)t * PK + s];
            A[(size_t)t * K + dst] = P->A[(size_t)t * PK + s];
        }
        B[(size_t)a * K + dst] = 1;
    }
    free(pk);
    return 1;
}

int fkc_amp_median(double *A, const uint8_t *B, const uint8_t *onf, uint32_t nf, int K)
{
    if (nf == 0)
        return 1;
    double *col = malloc(nf * sizeof(double));
    if (!col)
        return 0;
    for (int s = 0; s < K; s++) {
        for (uint32_t t = 0; t < nf; t++)
            col[t] = A[(size_t)t * K + s];
        for (uint32_t t = 0; t < nf; t++) {
            if (col[t] <= 0.0)
                continue;
            uint32_t lo = t > 0 ? t - 1 : t;
            uint32_t hi = t + 2 < nf ? t + 2 : nf;
            /* the window stops at onsets and births; the first frame
             * after either stays as measured */
            if (onf[t] || B[(size_t)t * K + s])
                continue;
            if (hi == t + 2 && (onf[t + 1] || B[(size_t)(t + 1) * K + s]))
                hi = t + 1;
            double v[3];
            int m = 0;
            for (uint32_t i = lo; i < hi; i++)
                if (col[i] > 0.0)
                    v[m++] = col[i];
            double med;
            if (m == 1)
                med = v[0];
            else if (m == 2)
                med = 0.5 * (v[0] + v[1]);
            else {                     /* median of three */
                double a = v[0], b = v[1], c = v[2];
                med = a < b ? (b < c ? b : (a < c ? c : a))
                            : (a < c ? a : (b < c ? c : b));
            }
            A[(size_t)t * K + s] = med;
        }
    }
    free(col);
    return 1;
}
