/* SPDX-License-Identifier: MIT
 *
 * Deterministic integer parameter sets for the bitstream tests and the
 * parameter-made conformance vectors: gen_params() fills the arrays of a
 * stream (layout of bitstream.h, caller slots) from an integer
 * pseudo-random generator, so the sets are the same on every platform. All
 * values lie in the ranges of SPEC §5.1.
 */
#ifndef FKC_TEST_PARAM_SETS_H
#define FKC_TEST_PARAM_SETS_H

#include "fkc_internal.h"
#include <stdint.h>

static inline uint32_t ps_rnd(uint32_t *s, uint32_t n)
{
    *s = *s * 1664525u + 1013904223u;
    return (*s >> 8) % n;
}

static inline int32_t ps_clampi(int32_t x, int32_t lo, int32_t hi)
{ return x < lo ? lo : x > hi ? hi : x; }

/* Tracks for every slot: slot 0 holds one track for the whole stream (ages
 * beyond 255), with ramps of +9 / -9 frequency steps and +-7 amplitude steps
 * per frame (two-frame deltas beyond their limits); the other slots hold
 * tracks of 1 .. 60 frames that move by +-3 steps and sometimes jump by up
 * to 20, separated by gaps of 0 .. 7 frames (re-births within +-2 steps of
 * the ended track) or 51 .. 60 frames (the ring entry has expired). With
 * K >= 20, every track of slots 2 .. K-1 ends before frames 100 and 200 and
 * restarts at once near its old frequency (more deaths in a frame than the
 * ring holds). The noise alternates between constant stretches (forced
 * updates after 4 frames), ramps, random steps, jumps of 15 (deltas clipped
 * at +-10) and slopes of 3/4 step per frame (back-fill rounding of negative
 * values). */
static inline void gen_params(int K, uint32_t NF, uint32_t seed, int16_t *qf, int16_t *qa,
                              uint8_t *bn, int16_t *qn)
{
    for (size_t i = 0; i < (size_t)NF * K; i++) {
        qf[i] = 0;
        qa[i] = FKC_AMP_QMIN - 1;
        bn[i] = 0;
    }
    uint32_t r = seed;
    for (int s = 0; s < K; s++) {
        uint32_t t = s == 0 ? 0 : ps_rnd(&r, 10);
        int32_t f = 60 + (int32_t)ps_rnd(&r, 400), a = -(int32_t)ps_rnd(&r, 15);
        while (t < NF) {
            uint32_t len = s == 0 ? NF : 1 + ps_rnd(&r, 60), i;
            int mass = 0;
            for (i = 0; i < len && t + i < NF; i++) {
                uint32_t u = t + i;
                if (K >= 20 && s >= 2 && i > 0 && (u == 100 || u == 200)) {
                    mass = 1;
                    break;
                }
                size_t c = (size_t)u * K + s;
                bn[c] = i == 0;
                qf[c] = (int16_t)f;
                qa[c] = (int16_t)a;
                if (s == 0 && u % 50 >= 40)                /* ramps */
                    f += u % 100 < 50 ? 9 : -9;
                else if (ps_rnd(&r, 12) == 0)
                    f += (int32_t)ps_rnd(&r, 41) - 20;
                else
                    f += (int32_t)ps_rnd(&r, 7) - 3;
                if (s == 0 && u % 70 < 6)
                    a = u % 70 < 3 ? -21 + 7 * (int32_t)(u % 70) : -7 * (int32_t)(u % 70 - 3);
                else
                    a += (int32_t)ps_rnd(&r, 3) - 1;
                f = ps_clampi(f, 0, FKC_F_QMAX);
                a = ps_clampi(a, FKC_AMP_QMIN, 0);
            }
            t += i;
            uint32_t gap = mass ? ps_rnd(&r, 2) : ps_rnd(&r, 5) == 0 ? 51 + ps_rnd(&r, 10) : ps_rnd(&r, 8);
            t += gap;
            if (gap <= 7) {                                /* close to the ended track */
                f = ps_clampi(f + (int32_t)ps_rnd(&r, 5) - 2, 0, FKC_F_QMAX);
                a = ps_clampi(a + (int32_t)ps_rnd(&r, 9) - 4, FKC_AMP_QMIN, 0);
            } else {
                f = (int32_t)ps_rnd(&r, FKC_F_QMAX + 1);
                a = -(int32_t)ps_rnd(&r, 23);
            }
        }
    }
    int32_t n[FKC_N_NOISE];
    for (int b = 0; b < FKC_N_NOISE; b++)
        n[b] = -30 + (int32_t)ps_rnd(&r, 20);
    for (uint32_t t = 0; t < NF; t++) {
        int kind = (int)((t / 12) % 5), k = (int)(t % 12);
        for (int b = 0; b < FKC_N_NOISE; b++) {
            if (kind == 1)
                n[b] += b & 1 ? 1 : -1;
            else if (kind == 2)
                n[b] += (int32_t)ps_rnd(&r, 7) - 3;
            else if (kind == 3 && k == 0)
                n[b] += n[b] > -14 ? -15 : 15;
            else if (kind == 4) {
                int step = ((k + 1) * 3) / 4 - (k * 3) / 4;
                n[b] += b < 5 ? step : -step;
            }
            n[b] = ps_clampi(n[b], FKC_NOISE_QMIN, FKC_NOISE_QMAX);
            qn[(size_t)t * FKC_N_NOISE + b] = (int16_t)n[b];
        }
    }
}

#endif
