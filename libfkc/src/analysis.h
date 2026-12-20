/* SPDX-License-Identifier: MIT
 *
 * The encoder's analysis (SPEC §7.3, §7.4, §7.6). It does not depend on
 * the depth D, so it runs once per file and every rate-control probe only
 * selects: per frame up to ENC_MAX_CAND peak candidates (loudest first) with
 * their local floors, and the power spectrum for the noise bands.
 */
#ifndef FKC_ANALYSIS_H
#define FKC_ANALYSIS_H

#include "fkc_internal.h"
#include "enc_config.h"
#include "threadpool.h"

typedef struct {
    uint32_t nf;                 /* frames: (n / FKC_HOP + 2) / 2 */
    int     *n;                  /* [nf] candidates in the frame */
    double  *freq;               /* [nf * ENC_MAX_CAND] Hz */
    double  *amp;                /* [nf * ENC_MAX_CAND] sine amplitude */
    double  *floorp;             /* [nf * ENC_MAX_CAND] local floor power */
    float   *power;              /* [nf * ENC_NBINS] power spectrum */
    uint8_t *sw;                 /* [nf] the frame's window was switched */
} fkc_analysis;

/* Analyse mono 16 kHz PCM (threaded over frames). `onsets` holds ascending
 * sample positions (may be NULL): a frame whose 64 ms window would straddle
 * an onset gets a shorter Hann (2 x its distance to the onset, at least
 * ENC_ONSET_MIN_WIN samples) on its own side, so the frames next to an attack
 * describe only before or only after it. Sine amplitudes are scaled by the
 * window sum and the power row by L/1024 (the 64 ms window's noise density).
 * Returns 0 when out of memory. */
int  fkc_analysis_run(fkc_analysis *an, const float *pcm, size_t nsamples, fkc_pool *pool,
                      const uint32_t *onsets, size_t n_onsets);
void fkc_analysis_free(fkc_analysis *an);

/* De-chirped analysis along the comb: a harmonic whose pitch moves
 * during the 64 ms window is smeared over several bins: it reads low, as two
 * or three peaks, at the window's mean frequency. With the comb's pitch track
 * f0 [nf] known (0 = none), every unswitched frame whose pitch slope is at
 * least ENC_CHIRP_MIN (relative, per second) is analysed again on a time-warped copy in
 * which the pitch stands still at its value in the frame's centre (a fan-chirp
 * analysis). On every tooth of the comb where that spectrum has a peak, the
 * strongest such peak replaces the frame's candidates on the tooth; the other
 * candidates stay (what does not move with the comb is smeared in the warped
 * spectrum). The power rows are not changed. Call after the candidates are
 * scored and the comb is known, then score again. Returns 0 when out of
 * memory. */
int  fkc_analysis_chirp(fkc_analysis *an, const float *pcm, size_t nsamples, const float *f0);

/* FFT bins of the noise bands: band b covers bins fkc_band_bin[b] ..
 * fkc_band_bin[b + 1] - 1, with fkc_band_bin[b] = floor(FKC_NOISE_EDGES[b] /
 * ENC_BIN_HZ). */
extern const int fkc_band_bin[FKC_N_NOISE + 1];

/* Frame input power: the sum of a power row over the bins of all noise
 * bands. */
double fkc_frame_power(const float *power_row);

/* Residual noise bands for one frame: mean power of the bins not within
 * +-ENC_MASK_HZ of an active track, per band, natural log. */
void fkc_noise_bands(const float *power_row, const double *track_f,
                     const double *track_a, int K, double out[FKC_N_NOISE]);

#endif
