/* SPDX-License-Identifier: MIT
 *
 * Onset detection on the 5 ms log-energy envelope (the window switching
 * lives in analysis.c).
 */
#ifndef FKC_ONSET_H
#define FKC_ONSET_H

#include <stddef.h>
#include <stdint.h>
#include "enc_config.h"

/* Capacity fkc_detect_onsets needs for n samples: onsets are more than 50 ms
 * (800 samples) apart. */
static inline size_t fkc_onset_capacity(size_t n)
{
    return n / (ENC_ONSET_GAP * ENC_ONSET_BLOCK) + 1;
}

/* Onsets of mono PCM x[n]: the 5 ms (80-sample) log-energy envelope rises
 * more than ENC_ONSET_RISE_DB within 20 ms and ends within 30 dB of the
 * loudest block; at most one per 50 ms. The attack position is the first
 * block of the rise whose level is halfway in dB from the start to the level
 * the rise reaches, at least 3 dB above the start. pos (fkc_onset_capacity(n)
 * entries) receives the ascending sample positions, *count their number.
 * Returns 0 when out of memory, else 1. */
int fkc_detect_onsets(const float *x, size_t n, uint32_t *pos, size_t *count);

#endif
