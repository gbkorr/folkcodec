/* SPDX-License-Identifier: MIT
 *
 * What stream decoding (bs_decode.c) and encoding (bs_encode.c) share, SPEC
 * §5.5–§5.8: the model bank and its context functions, the per-slot state,
 * the re-birth ring and the noise back-fill. The encoder replays the decoder
 * with exactly these definitions.
 */
#ifndef FKC_BS_MODEL_H
#define FKC_BS_MODEL_H

#include "fkc_internal.h"
#include "rangecoder.h"
#include "noise_prior.h"
#include <stdlib.h>
#include <string.h>

/* ---- the model bank (SPEC §5.5) ---- */

typedef struct {
    fkc_model alive[3];               /* ALIVE, 2 symbols */
    fkc_model df1[12], da1[9];        /* DF1 17, DA1 13 symbols; the last 3 of
                                         each serve the first update after birth */
    fkc_model df2[9], da2[6];         /* DF2 33, DA2 25: two-frame updates */
    fkc_model nb[3];                  /* NB, K + 1: births in the frame */
    fkc_model rebirth;                /* REBIRTH, FKC_RING_SIZE + 1: 0 = fresh birth,
                                         x = re-birth of ring entry x - 1 */
    fkc_model rbda;                   /* RBDA, 13: amplitude change of a re-birth */
    fkc_model bcoarse[2];             /* BCOARSE, 88: the frame's first fresh birth's
                                         semitone / semitones above the previous one */
    fkc_model bfine;                  /* BFINE, 6 */
    fkc_model bamp[8];                /* BAMP, 23: per octave of the birth */
    fkc_model nupd[3];                /* NUPD, 2: the frame updates the noise */
    fkc_model n0[5 * FKC_N_NOISE];    /* N0, 21: noise deltas of frame 0 */
    fkc_model np[FKC_NOISE_PRIOR_NCTX];   /* NP, 21: noise deltas of later frames,
                                             starting from the trained counts */
} bs_models;

static inline void bs_models_init(bs_models *M, int K)
{
    for (int i = 0; i < 3; i++) fkc_model_init(&M->alive[i], 2);
    for (int i = 0; i < 12; i++) fkc_model_init(&M->df1[i], 2 * FKC_DF_MAX + 1);
    for (int i = 0; i < 9; i++) fkc_model_init(&M->da1[i], 2 * FKC_DA_MAX + 1);
    for (int i = 0; i < 9; i++) fkc_model_init(&M->df2[i], 4 * FKC_DF_MAX + 1);
    for (int i = 0; i < 6; i++) fkc_model_init(&M->da2[i], 4 * FKC_DA_MAX + 1);
    for (int i = 0; i < 3; i++) fkc_model_init(&M->nb[i], K + 1);
    fkc_model_init(&M->rebirth, FKC_RING_SIZE + 1);
    fkc_model_init(&M->rbda, 2 * FKC_DA_MAX + 1);
    for (int i = 0; i < 2; i++) fkc_model_init(&M->bcoarse[i], FKC_BIRTH_CMAX + 1);
    fkc_model_init(&M->bfine, FKC_FS);
    for (int i = 0; i < 8; i++) fkc_model_init(&M->bamp[i], -FKC_AMP_QMIN + 1);
    for (int i = 0; i < 5 * FKC_N_NOISE; i++)
        fkc_model_init(&M->n0[i], 2 * FKC_DN_MAX + 1);
    for (int i = 0; i < 3; i++) fkc_model_init(&M->nupd[i], 2);
    for (int i = 0; i < FKC_NOISE_PRIOR_NCTX; i++) {
        fkc_model *m = &M->np[i];
        m->n = 2 * FKC_DN_MAX + 1;
        m->total = 0;
        for (int s = 0; s < m->n; s++)
            m->total += m->freq[s] = fkc_noise_prior[i][s];
    }
}

/* ---- context functions (SPEC §5.5) ---- */

static inline int agecls(int32_t a) { return a <= 1 ? 0 : (a <= 4 ? 1 : 2); }
static inline int dcls(int32_t d)   { return d == 0 ? 0 : (abs(d) <= 2 ? 1 : 2); }
static inline int sgn3(int32_t d)   { return d == 0 ? 0 : (d > 0 ? 1 : 2); }
static inline int ncls(int32_t d)   { return d < -2 ? 0 : (d > 2 ? 4 : d + 2); }
static inline int nbcls(int32_t n)  { return n < 2 ? n : 2; }
/* noise band group: band 0, bands 1-2, bands 3-5, bands 6-10 */
static inline int grp(int b)
{
    static const uint8_t g[FKC_N_NOISE] = { 0, 1, 1, 2, 2, 2, 3, 3, 3, 3, 3 };
    return g[b];
}

/* Frequency delta model of a track update: two-frame (DF2) or single-frame
 * (DF1); `first` selects the contexts of the first update after birth, whose
 * own previous delta is only the birth's placeholder 0. pdf is the track's
 * previous delta, last the frame's last coded delta of a lower slot. */
static inline fkc_model *df_model(bs_models *M, int two, int first, int32_t pdf, int32_t last)
{
    if (two)
        return &M->df2[3 * dcls(pdf) + sgn3(last)];
    return &M->df1[first ? 9 + sgn3(last) : 3 * dcls(pdf) + sgn3(last)];
}

/* ... and the amplitude delta model. */
static inline fkc_model *da_model(bs_models *M, int two, int first, int32_t pda, int32_t last)
{
    if (two)
        return &M->da2[3 * (pda == 0) + sgn3(last)];
    return &M->da1[first ? 6 + sgn3(last) : 3 * (pda == 0) + sgn3(last)];
}

/* Model of the noise update flag; g = frames since the last update, 1 .. 3
 * (at FKC_NOISE_IMAX the update is forced and no flag is coded). */
static inline fkc_model *nupd_model(bs_models *M, uint32_t g)
{
    return &M->nupd[g < 3 ? (int)g - 1 : 2];
}

/* Model of band b's delta in an update frame t that comes g frames (1 ..
 * FKC_NOISE_IMAX) after the previous update; prev = the delta just coded for
 * band b - 1 (0 for band 0). */
static inline fkc_model *noise_model(bs_models *M, uint32_t t, uint32_t g, int b, int32_t prev)
{
    if (t == 0)
        return &M->n0[5 * b + ncls(prev)];
    return &M->np[(grp(b) * 5 + ncls(prev)) * 4 + (int)g - 1];
}

/* ---- the re-birth ring (SPEC §5.8): recently dead tracks, most recent at
 * index 0 ---- */

typedef struct {
    int32_t qf[FKC_RING_SIZE], qa[FKC_RING_SIZE], age[FKC_RING_SIZE];
    int count;
} bs_ring;

static inline void ring_insert(bs_ring *r, int32_t qf, int32_t qa)
{
    int n = r->count < FKC_RING_SIZE ? r->count : FKC_RING_SIZE - 1;
    memmove(r->qf + 1, r->qf, (size_t)n * sizeof *r->qf);
    memmove(r->qa + 1, r->qa, (size_t)n * sizeof *r->qa);
    memmove(r->age + 1, r->age, (size_t)n * sizeof *r->age);
    r->qf[0] = qf;
    r->qa[0] = qa;
    r->age[0] = 0;
    r->count = n + 1;
}

/* Step 2 of every frame: age the entries, drop the expired ones. */
static inline void ring_age(bs_ring *r)
{
    int w = 0;
    for (int i = 0; i < r->count; i++) {
        if (++r->age[i] <= FKC_RING_LIFE) {
            r->qf[w] = r->qf[i];
            r->qa[w] = r->qa[i];
            r->age[w] = r->age[i];
            w++;
        }
    }
    r->count = w;
}

static inline void ring_remove(bs_ring *r, int i, int32_t *qf, int32_t *qa)
{
    *qf = r->qf[i];
    *qa = r->qa[i];
    int n = r->count - i - 1;
    memmove(r->qf + i, r->qf + i + 1, (size_t)n * sizeof *r->qf);
    memmove(r->qa + i, r->qa + i + 1, (size_t)n * sizeof *r->qa);
    memmove(r->age + i, r->age + i + 1, (size_t)n * sizeof *r->age);
    r->count--;
}

/* ---- decoder state (SPEC §5.6) ---- */

typedef struct {
    uint8_t *on, *pending;            /* [K] */
    int32_t *age, *qf, *qa;           /* [K] */
    int32_t *pdf, *pda;               /* [K] the track's previous deltas */
    int32_t nb_prev;                  /* the previous frame's birth count */
    int32_t qn[FKC_N_NOISE];          /* the noise indices of the last update */
    uint32_t tu;                      /* frame of the last noise update */
} bs_state;

/* Returns 0 when out of memory (bs_state_free still applies). */
static inline int bs_state_init(bs_state *S, int K)
{
    S->on = calloc((size_t)K, 1);
    S->pending = calloc((size_t)K, 1);
    S->age = calloc((size_t)K, sizeof(int32_t));
    S->qf = calloc((size_t)K, sizeof(int32_t));
    S->qa = calloc((size_t)K, sizeof(int32_t));
    S->pdf = calloc((size_t)K, sizeof(int32_t));
    S->pda = calloc((size_t)K, sizeof(int32_t));
    S->nb_prev = 0;
    /* the noise starts at the floor: a start at 0 dB would need about three
     * updates of clipped deltas to come down */
    for (int b = 0; b < FKC_N_NOISE; b++)
        S->qn[b] = FKC_NOISE_QMIN;
    S->tu = 0;
    return S->on && S->pending && S->age && S->qf && S->qa && S->pdf && S->pda;
}

static inline void bs_state_free(bs_state *S)
{
    free(S->on); free(S->pending); free(S->age);
    free(S->qf); free(S->qa); free(S->pdf); free(S->pda);
}

/* ---- noise back-fill (SPEC §5.7 step 5) ---- */

/* a + (z - a) * k / g rounded to the nearest integer, halves upward:
 * a + floor((2 (z - a) k + g) / (2 g)) */
static inline int32_t backfill_value(int32_t a, int32_t z, int32_t k, int32_t g)
{
    int32_t num = 2 * (z - a) * k + g, den = 2 * g;
    return a + num / den - (num % den < 0);
}

/* Band b's frames strictly between its updates at frames `from` and `to`. */
static inline void noise_backfill(int16_t *qn, uint32_t from, uint32_t to, int b)
{
    int32_t a = qn[(size_t)from * FKC_N_NOISE + b], z = qn[(size_t)to * FKC_N_NOISE + b];
    for (uint32_t k = from + 1; k < to; k++)
        qn[(size_t)k * FKC_N_NOISE + b] =
            (int16_t)backfill_value(a, z, (int32_t)(k - from), (int32_t)(to - from));
}

#endif
