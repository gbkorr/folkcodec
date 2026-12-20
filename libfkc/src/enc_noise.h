/* SPDX-License-Identifier: MIT
 *
 * The encoder's noise level policy: file-level ceiling with compensation of
 * the partials, band-wise cap, treble exemption, 3-frame mean, offsets and
 * the quantiser targets.
 */
#ifndef FKC_ENC_NOISE_H
#define FKC_ENC_NOISE_H

#include "fkc_internal.h"
#include "analysis.h"
#include "threadpool.h"

/* Per-file inputs of the policy. */
typedef struct {
    const fkc_analysis *an;      /* power rows */
    const double *frame_pow;     /* [nf] frame input power (fkc_frame_power) */
    double ceiling;              /* file-level ceiling C; 0 = none */
} fkc_noise_file;

/* The ceiling C: ENC_NOISE_CEIL_DB below the 90th-percentile frame input
 * power. Returns 0 when out of memory. */
int fkc_noise_ceiling(const double *frame_pow, uint32_t nf, double *ceiling);

/* Band levels of every frame for the K-slot tracks F/A (natural log, nlog
 * [nf * FKC_N_NOISE]) with the ceiling and the band cap applied; the
 * ceiling's compensation scales A. ncut[t] receives the number of bands the
 * cap lowered by more than 1 dB. Threaded over frames. */
void fkc_noise_measure(const fkc_noise_file *nfile, fkc_pool *pool, const double *F,
                       double *A, int K, double *nlog, uint8_t *ncut);

/* 3-frame mean and offsets: the quantiser targets qn [nf * FKC_N_NOISE]. */
/* The noise targets: each band's 3-frame mean, which does not reach across an
 * onset frame (onf [nf]), plus the level offsets, quantised. */
void fkc_noise_targets(const double *nlog, uint32_t nf, const uint8_t *onf, int16_t *qn);

#endif
