/* SPDX-License-Identifier: MIT
 *
 * The encoder's choices inside the bitstream writer (SPEC §7.10): the noise
 * update planning and the frequency trajectory choice. They change which
 * symbols are sent, never how they are read.
 */
#ifndef FKC_BS_RDO_H
#define FKC_BS_RDO_H

#include "fkc_internal.h"
#include "rangecoder.h"

/* ---- noise ---- */

/* After an update in frame t that leaves the decoder at the values cur, the
 * next update frame: t + g for the largest g (2 .. FKC_NOISE_IMAX, t + g <
 * nf) whose back-fill toward the targets qn of frame t + g reproduces every
 * band's targets in between within ENC_NOISE_THR steps, extended while that
 * holds; t + 1 otherwise. */
uint32_t fkc_bs_noise_next_update(const int16_t *qn, const int32_t *cur, uint32_t t, uint32_t nf);

/* ---- frequency trajectories ---- */

/* What a writer pass records for the trajectory choice, per caller cell
 * (frame t, caller slot s at t * K + s). */
enum { TR_OFF, TR_BIRTH, TR_REBIRTH, TR_ONE, TR_TWO, TR_HELD };

#define TR_FN (4 * FKC_DF_MAX + 2)       /* a model snapshot: total + up to 33 counts */
#define TR_SNAP (3 * TR_FN)              /* the snapshots of one coded cell */

typedef struct {
    int8_t *role;                     /* [nf * K] TR_* */
    int32_t *tid;                     /* [nf * K] track id, -1 = none */
    int32_t *snap;                    /* [nf * K] coded cells: snapshot index into pool */
    uint16_t *pool;                   /* TR_SNAP entries per snapshot: the DF1/DF2
                                         model of the cell for each class of the
                                         track's own previous delta */
    size_t npool, cap;                /* in snapshots */
    int32_t ntid;
    int oom;
} bs_track_rec;

int  fkc_bs_track_rec_init(bs_track_rec *R, size_t cells);
void fkc_bs_track_rec_free(bs_track_rec *R);

/* Choose the frequencies of every track of record R: a Viterbi per track
 * over its coded frames (SPEC §7.10) against the model state R recorded.
 * base: the recording pass's reconstruction (the births' values); pass0:
 * pass 0's reconstruction (the error bound); v: the unquantised
 * frequencies in steps; q: receives the chosen values at the coded cells.
 * Returns 0 when out of memory. */
int fkc_bs_choose_freqs(const bs_track_rec *R, const int16_t *base, const int16_t *pass0,
                        const float *v, int16_t *q, uint32_t nf, int K);

#endif
