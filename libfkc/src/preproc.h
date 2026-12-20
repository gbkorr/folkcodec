/* SPDX-License-Identifier: MIT
 *
 * The encoder front end (SPEC §7.2). The stereo downmix,
 * fkc_downmix_stereo, is public (fkc.h).
 */
#ifndef FKC_PREPROC_H
#define FKC_PREPROC_H

#include "fkc_internal.h"
#include "fkc.h"

/* Zero-phase (forward-backward) second-order Butterworth high-pass at
 * 30 Hz. out == in is allowed. FKC_E_ARG for fewer than 10 samples. */
fkc_status fkc_highpass30(const float *in, size_t n, float *out);

/* Boost-only level normalisation: lift quiet sources toward -20 dBFS RMS,
 * never past -1 dBFS peak, so they clear the -66 dB amplitude floor. x is
 * multiplied by 10^(gain_q / 40) in place; returns gain_q (0 .. 127, the
 * header field; the decoder divides the gain out). */
int fkc_level_boost(float *x, size_t n);

#endif
