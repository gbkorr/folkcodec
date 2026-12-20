/* SPDX-License-Identifier: MIT
 *
 * The quantisation grids: dequantisation (SPEC §6.1) and the encoder's
 * quantisers (SPEC §7.10). Rounding is round half to even, rint() under the
 * default rounding mode.
 */
#ifndef FKC_QUANT_H
#define FKC_QUANT_H

#include "fkc_internal.h"

int32_t fkc_q_freq(double f);        /* Hz -> 1/6-semitone index, clipped [0, 504] */
double  fkc_dq_freq(int32_t q);
int32_t fkc_q_amp(double a);         /* linear amp -> 3 dB index, clipped [-22, 0] */
double  fkc_dq_amp(int32_t q);
double  fkc_dq_noise(int32_t q);    /* 3 dB index -> natural-log density */

#endif
