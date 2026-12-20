/* SPDX-License-Identifier: MIT
 *
 * Hop rows (SPEC §6.3): frame-rate (20 ms) to hop-rate (10 ms) parameter
 * interpolation, one hop row at a time.
 */
#ifndef FKC_UPSAMPLE_H
#define FKC_UPSAMPLE_H

#include "fkc_internal.h"

/* One dequantised parameter frame: K active tracks + 11 noise band densities. */
typedef struct {
    double f[FKC_K_MAX];        /* Hz; 0 when inactive */
    double a[FKC_K_MAX];        /* linear amplitude; 0 when inactive */
    uint8_t born[FKC_K_MAX];
    double nlog[FKC_N_NOISE];   /* natural-log power density */
    double f0;                  /* harmonic fundamental, Hz; 0 = none */
} fkc_frame_params;

/* One hop-rate row of upsampled track parameters. */
typedef struct {
    double f[FKC_K_MAX];
    double a[FKC_K_MAX];
    uint8_t born[FKC_K_MAX];    /* birth placed on the interior hop of the
                                   interval before its frame */
    double f0;                  /* harmonic fundamental, Hz; 0 = none */
} fkc_hop_row;

/* Row `hop` (0 .. (nframes-1)*2) from source frames c0 = frames[hop/2] and
 * c1 = frames[hop/2 + 1] (pass c1 = c0 for the final row). */
void fkc_upsample_tracks_row(const fkc_frame_params *c0, const fkc_frame_params *c1,
                             uint32_t hop, uint32_t last_hop, int K, fkc_hop_row *out);

/* Noise densities for row `hop` (plain linear interpolation). */
void fkc_upsample_noise_row(const fkc_frame_params *c0, const fkc_frame_params *c1,
                            uint32_t hop, uint32_t last_hop, double out[FKC_N_NOISE]);

#endif
