/* SPDX-License-Identifier: MIT
 *
 * Format constants (SPEC §5.1) and small helpers shared by the decoder and the
 * encoder.
 *
 * Arithmetic conventions of the format, followed throughout:
 *  - halvings of possibly negative integers are floor divisions (toward
 *    -inf): fkc_floordiv2(), not C's truncating `/`;
 *  - rounding is round half to even: rint() under the default rounding
 *    mode, never round();
 *  - the range coder compares `low + range` exactly, in 64 bits
 *    (rangecoder.c).
 */
#ifndef FKC_INTERNAL_H
#define FKC_INTERNAL_H

#include "fkc.h"
#include <stdint.h>
#include <stddef.h>
#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#ifndef M_LN10
#define M_LN10 2.30258509299404568402
#endif

/* ---- time ---- */
#define FKC_SR    16000
#define FKC_HOP   160                /* 10 ms synthesis hop */
#define FKC_HOPS_PER_FRAME 2         /* hops per parameter frame (20 ms) */

/* ---- quantisation grids ---- */
#define FKC_F_REF 50.0               /* frequency index 0, Hz */
#define FKC_F_STEPS_PER_OCT 72       /* 1/6 semitone */
#define FKC_F_QMAX (FKC_F_STEPS_PER_OCT * 7)             /* 504: up to 6400 Hz */
#define FKC_AMP_STEP_DB 3.0
#define FKC_AMP_QMIN (-22)           /* -66 dBFS; FKC_AMP_QMIN - 1 = -23 is "inactive" */
#define FKC_NOISE_STEP_DB 3.0
#define FKC_NOISE_QMIN (-34)
#define FKC_NOISE_QMAX 6
#define FKC_N_NOISE 11               /* noise bands */
extern const double FKC_NOISE_EDGES[FKC_N_NOISE + 1];   /* band edges, Hz */

/* ---- stream header (FKC_HEADER_BYTES in fkc.h) ---- */
#define FKC_MAGIC "FKC"
#define FKC_FORMAT_VERSION 1
#define FKC_MAX_FRAMES (1u << 22)    /* about 23 hours; bounds the decoder's memory */
/* FKC_K_MAX (fkc.h): the decoder accepts K in [1, FKC_K_MAX] */
#define FKC_GAIN_QMAX 127

/* ---- body ---- */
#define FKC_DF_MAX 8                 /* frequency delta range (x2 in two-frame updates) */
#define FKC_DA_MAX 6                 /* amplitude delta range (x2 in two-frame updates) */
#define FKC_DN_MAX 10                /* noise delta range */
#define FKC_NOISE_IMAX 4             /* longest gap between noise updates, frames */
#define FKC_FS 6                     /* fine frequency steps per semitone */
#define FKC_BIRTH_CMAX 87            /* largest birth semitone */
#define FKC_RING_SIZE 16             /* re-birth ring capacity */
#define FKC_RING_LIFE 50             /* ... entries expire after this many frames */

/* ---- synthesis ---- */
#define FKC_MAX_HARM 80              /* size of the fixed phase table */
#define FKC_PHASE_SEED 12345u
#define FKC_NOISE_NFFT 512           /* noise window and transform */
#define FKC_NOISE_SEED 20260829u
#define FKC_NOISE_CAL 30.483884367790157   /* noise calibration (divided by 1.5) */
#define FKC_LIMIT_KNEE 0.8           /* soft limiter */
#define FKC_F0_GLIDE 0.058           /* f0 glides when |ln(ratio)| is below this */
/* Tolerance tests on distances in grid steps are inclusive with this margin.
 * Frequencies sit on a grid, so exact ties are common; the margin makes their
 * outcome independent of floating-point rounding. */
#define FKC_TIE_EPS 1e-6

/* Floor division by 2 (toward -inf) of a possibly negative integer. A right
 * shift of a negative value is implementation-defined in C; GCC and Clang
 * shift arithmetically, which is the floor division. */
_Static_assert((-3 >> 1) == -2, "fkc_floordiv2 needs an arithmetic right shift");
static inline int32_t fkc_floordiv2(int32_t x) { return x >> 1; }

static inline int32_t fkc_imin(int32_t a, int32_t b) { return a < b ? a : b; }
static inline int32_t fkc_iclip(int32_t x, int32_t lo, int32_t hi)
{ return x < lo ? lo : (x > hi ? hi : x); }

/* rint(v) clipped to [lo, hi] as an integer, converted without undefined
 * behaviour for any v: the clip comes before the conversion, so an infinite
 * or huge value saturates and NaN maps to lo (fmax returns the other
 * argument). For finite v the result equals fkc_iclip((int32_t)rint(v), lo,
 * hi) whenever that is defined (lo and hi are integers). */
static inline int32_t fkc_rint_clip(double v, int32_t lo, int32_t hi)
{ return (int32_t)rint(fmin(fmax(v, (double)lo), (double)hi)); }

/* The decoded parameters are stored saturated to 16 bits (SPEC §5.9). */
static inline int16_t fkc_sat16(int32_t x)
{ return (int16_t)fkc_iclip(x, INT16_MIN, INT16_MAX); }

#endif /* FKC_INTERNAL_H */
