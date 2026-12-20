/* SPDX-License-Identifier: MIT
 *
 * The fundamental of a frame's decoded tracks (SPEC §6.4), for the harmonic
 * locking of the oscillators.
 */
#ifndef FKC_HARMONIC_H
#define FKC_HARMONIC_H

#include "fkc_internal.h"

/* Fundamental (Hz) of a frame's active tracks (qa > FKC_AMP_QMIN - 1), or 0
 * when they do not form a harmonic series. */
double fkc_harm_f0(const int16_t *qf, const int16_t *qa, int K);

#endif
