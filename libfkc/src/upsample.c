/* SPDX-License-Identifier: MIT
 *
 * Hop rows (SPEC §6.3): frame-rate to hop-rate interpolation of the decoded
 * parameters.
 * Per source frame t and slot: a track alive in both frames (and not re-born)
 * is linearly interpolated; a dying track fades out at constant frequency; a
 * newborn track fades in from the interior (mid-frame) hop of the interval,
 * which carries its birth flag. The last row repeats the final frame's
 * values.
 */
#include "upsample.h"
#include <math.h>

void fkc_upsample_tracks_row(const fkc_frame_params *c0, const fkc_frame_params *c1,
                             uint32_t hop, uint32_t last_hop, int K, fkc_hop_row *out)
{
    if (hop >= last_hop) {                      /* the last row: the last frame */
        out->f0 = c0->f0;
        for (int s = 0; s < K; s++) {
            out->f[s] = c0->f[s];
            out->a[s] = c0->a[s];
            out->born[s] = 0;
        }
        return;
    }
    int k = (int)(hop % FKC_HOPS_PER_FRAME);    /* 1: the interior hop */
    double w = (double)k / FKC_HOPS_PER_FRAME;
    /* f0 glides geometrically between frames within FKC_F0_GLIDE (about a
     * semitone), and otherwise holds the frame's own value */
    if (c0->f0 > 0.0 && c1->f0 > 0.0 && fabs(log(c1->f0 / c0->f0)) < FKC_F0_GLIDE)
        out->f0 = c0->f0 * pow(c1->f0 / c0->f0, w);
    else
        out->f0 = k > 0 && c0->f0 <= 0.0 ? c1->f0 : c0->f0;
    for (int s = 0; s < K; s++) {
        int on0 = c0->a[s] > 0.0, on1 = c1->a[s] > 0.0;
        int cont = on0 && on1 && !c1->born[s];
        double a, f;
        uint8_t b = 0;
        if (cont) {
            a = c0->a[s] * (1.0 - w) + c1->a[s] * w;
            f = c0->f[s] * (1.0 - w) + c1->f[s] * w;
        } else {
            a = on0 ? c0->a[s] * (1.0 - w) : 0.0;
            f = c0->f[s];
        }
        if (k > 0 && on1 && !cont) {            /* newborn: fade in from mid-hop */
            a = c1->a[s] * w;
            f = c1->f[s];
            b = 1;
        }
        out->f[s] = f;
        out->a[s] = a;
        out->born[s] = b;
    }
}

void fkc_upsample_noise_row(const fkc_frame_params *c0, const fkc_frame_params *c1,
                            uint32_t hop, uint32_t last_hop, double out[FKC_N_NOISE])
{
    if (hop >= last_hop) {
        for (int b = 0; b < FKC_N_NOISE; b++)
            out[b] = c0->nlog[b];
        return;
    }
    double w = (double)(hop % FKC_HOPS_PER_FRAME) / FKC_HOPS_PER_FRAME;
    for (int b = 0; b < FKC_N_NOISE; b++)
        out[b] = c0->nlog[b] * (1.0 - w) + c1->nlog[b] * w;
}
