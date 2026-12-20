/* SPDX-License-Identifier: MIT
 *
 * Track selection (SPEC §7.5, §7.7, §7.8): the pitch track (the comb),
 * linking candidates into proto-tracks and cutting them at onsets,
 * whole-track selection per rate-control probe, and the amplitude median.
 * Which proto-tracks the high-frequency tilt makes inaudible is decided in
 * encoder.c (hf_inaudible); the selection only leaves them out.
 */
#ifndef FKC_SELECT_H
#define FKC_SELECT_H

#include "fkc_internal.h"
#include "fkc.h"
#include "analysis.h"

/* Per-candidate scores, computed once per file. */
typedef struct {
    const fkc_analysis *an;
    float   *snr;                /* [nf * ENC_MAX_CAND] SNR over the local floor, dB */
    float   *rel;                /* [nf * ENC_MAX_CAND] level score relative to the
                                    frame reference, dB */
    /* The comb: the main voice's pitch track over the file (comb_track in
     * select.c) and every candidate's place on it. */
    float   *f0;                 /* [nf] Hz; 0 = none */
    int8_t  *hk;                 /* [nf * ENC_MAX_CAND] harmonic number (1 .. 127) of a
                                    candidate within min(3 %, 0.2 f0) of a tooth; -1 =
                                    between the teeth; 0 = the frame has no comb */
} fkc_cand_scores;

/* Score the candidates of `an` (kept by reference) and track the comb.
 * Returns 0 when out of memory. */
int  fkc_score_candidates(fkc_cand_scores *sc, const fkc_analysis *an);
void fkc_cand_scores_free(fkc_cand_scores *sc);

/* Track diagnostics of the linking (fkc_enc_stats). */
typedef struct {
    uint32_t deaths[FKC_DEATH_COUNT];
} fkc_select_stats;

/* Link the nf frames into K slots at depth D. F/A/B are nf*K row-major
 * outputs (A == 0 means inactive; B marks births). Continuing tracks, loudest
 * first, take the unclaimed candidate within the link tolerance (of their
 * frequency or that moved by the common pitch shift) that has
 * ENC_CONT_MIN_SNR_DB and scores best (ENC_CONT_PICK_DB); a track on a tooth
 * of the comb follows its tooth instead. Births (level score within D of the
 * frame reference, ENC_BIRTH_SNR_DB, one per tooth) take the free slots,
 * loudest first. Strictly serial in t. */
void fkc_select_tracks(const fkc_cand_scores *sc, double D, int K, double *F, double *A,
                       uint8_t *B, fkc_select_stats *st);

/* Whole-track selection. The linker runs once per file at depth
 * ENC_TRACK_DEPTH with FKC_K_MAX slots, which gives every track the
 * candidates can form (the proto-tracks). A probe then keeps tracks, not
 * peaks: a track's importance is its mean level (relative to the file's
 * 90th-percentile loudest candidate, with the SNR weighting of the level
 * score) plus a bonus for its length (ENC_TRACK_LEN_DB per doubling relative
 * to ENC_TRACK_LEN0 frames, counted up to ENC_TRACK_LEN_CAP); tracks shorter
 * than ENC_MIN_TRACK frames are refused, and the depth D of the rate control
 * is the bar on the importance. The kept tracks, most important first, take
 * the lowest slot that is free for their whole life (at most K at once; a
 * track that finds none is dropped). */
typedef struct {
    uint32_t nf;
    int K;                       /* proto slots (FKC_K_MAX) */
    double *F, *A;               /* [nf * K] the proto-tracks, as fkc_select_tracks writes them */
    uint8_t *B;
    float *lev;                  /* [nf * K] level of every active cell, dB */
    uint32_t ntr;
    uint32_t *t0, *t1;           /* [ntr] frames t0 .. t1 - 1 */
    uint8_t *slot;               /* [ntr] proto slot */
    double *imp;                 /* [ntr] importance, dB; NAN = refused */
    fkc_select_stats st;         /* the linking's diagnostics */
} fkc_proto;

/* Returns 0 when out of memory. */
/* onf [nf]: the onset frames (the first frame after an onset); a track that
 * rises at one is cut there (split_at_onsets in select.c). */
int  fkc_proto_build(fkc_proto *P, const fkc_cand_scores *sc, const uint8_t *onf);
void fkc_proto_free(fkc_proto *P);

/* The selection of one probe at depth D into K slots (F/A/B as
 * fkc_select_tracks). skip (NULL = none) [ntr]: nonzero refuses that
 * proto-track. Returns 0 when out of memory. */
int  fkc_proto_select(const fkc_proto *P, double D, int K, const uint8_t *skip,
                      double *F, double *A, uint8_t *B);

/* 3-frame median of each slot's amplitudes (in place, out-of-place
 * semantics; positive window entries only, the median of two is their
 * mean). The window does not reach across an onset frame (onf [nf]) or a
 * birth (B), and those frames keep their own value. Returns 0 when out of
 * memory. */
int fkc_amp_median(double *A, const uint8_t *B, const uint8_t *onf, uint32_t nf, int K);

#endif
