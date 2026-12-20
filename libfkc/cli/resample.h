/* SPDX-License-Identifier: MIT
 *
 * Sample-rate conversion for the fkc command-line tool: a Kaiser-windowed
 * sinc filter evaluated as a polyphase filter bank, in double precision.
 *
 * - Any pair of integer rates. The ratio out/in is reduced to L/M; output
 *   sample k lies at input position k*M/L, computed exactly in integers.
 * - Zero delay: the filter is symmetric and centred on each output instant,
 *   so output sample 0 is the signal at time 0 (as for input sample 0).
 *   Samples before the start and after the end of the input count as zero.
 * - n_out = ceil(n * L / M): the output covers the same duration.
 * - Passband to 0.45 x the lower of the two rates, stopband from 0.5 x it
 *   (7.2 kHz and 8 kHz when converting to 16 kHz), attenuation >= 90 dB.
 * - Deterministic: the result depends only on the input and the two rates.
 *   Equal rates give a copy of the input.
 */
#ifndef FKC_CLI_RESAMPLE_H
#define FKC_CLI_RESAMPLE_H

#include <stddef.h>

/* Converts n mono samples at rate_in Hz to rate_out Hz into *out (malloc'd,
 * the caller frees) of *n_out samples. Returns NULL on success and a static
 * error message otherwise. */
const char *resample(const float *in, size_t n, int rate_in, int rate_out,
                     float **out, size_t *n_out);

#endif
