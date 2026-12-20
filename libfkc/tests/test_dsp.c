/* SPDX-License-Identifier: MIT
 *
 * FFT wrapper and Hann window against reference vectors, the 30 Hz
 * high-pass against its reference output, and the downmix rule, also in
 * place.
 */
#include "dsp.h"
#include "enc_config.h"
#include "analysis.h"
#include "preproc.h"
#include "fkc.h"
#include "golden.h"
#include "test_util.h"
#include <stdlib.h>
#include <string.h>

int main(void)
{
    /* forward and inverse FFT against the reference (32-point) */
    fkc_rfft *p = fkc_rfft_new(32);
    CHECK(p != NULL);
    double re[17], im[17], back[32];
    fkc_rfft_forward(p, G_FFT_IN, re, im);
    for (int i = 0; i < 17; i++) {
        CHECK_NEAR(re[i], G_FFT_RE[i], 1e-12);
        CHECK_NEAR(im[i], G_FFT_IM[i], 1e-12);
    }
    fkc_rfft_inverse(p, re, im, back);
    for (int i = 0; i < 32; i++)
        CHECK_NEAR(back[i], G_FFT_IN[i], 1e-12);
    fkc_rfft_free(p);

    /* periodic Hann: w[0] = 0, sum(1024) = 512 exactly */
    double w[1024];
    fkc_hann_periodic(w, 1024);
    CHECK_EQD(w[0], 0.0);
    double sum = 0;
    for (int i = 0; i < 1024; i++)
        sum += w[i];
    CHECK_NEAR(sum, ENC_WIN_SUM, 1e-9);

    /* the noise bands' bin ranges: floor(edge / bin spacing) */
    for (int b = 0; b <= FKC_N_NOISE; b++)
        CHECK(fkc_band_bin[b] == (int)(FKC_NOISE_EDGES[b] / ENC_BIN_HZ));

    /* 30 Hz zero-phase high-pass against the reference output */
    float hp[64];
    CHECK(fkc_highpass30(G_HP_IN, 64, hp) == FKC_OK);
    for (int i = 0; i < 64; i++)
        CHECK_NEAR(hp[i], G_HP_OUT[i], 2e-7);   /* float32 output precision */

    /* downmix: correlated -> mid; anti-phase -> (L-R)/sqrt(2) */
    enum { N = 256 };
    float st[2 * N], mono[N];
    double corr;
    for (int i = 0; i < N; i++) {
        st[2 * i] = (float)(i % 7) - 3.0f;
        st[2 * i + 1] = st[2 * i] * 0.9f;
    }
    CHECK(fkc_downmix_stereo(st, N, mono, &corr) == FKC_OK);
    CHECK(corr > 0.5);
    CHECK_NEAR(mono[5], 0.5 * (st[10] + st[11]), 1e-12);
    for (int i = 0; i < N; i++)
        st[2 * i + 1] = -st[2 * i];
    CHECK(fkc_downmix_stereo(st, N, mono, &corr) == FKC_OK);
    CHECK(corr < -0.5);
    CHECK_NEAR(mono[5], (float)((st[10] - st[11]) / sqrt(2.0)), 1e-7);

    /* in place (mono_out == interleaved) equals a separate output buffer, in
     * every branch: mid, (L + R) / sqrt(2) and (L - R) / sqrt(2) */
    for (int k = 0; k < 3; k++) {
        float sep[N], inpl[2 * N];
        uint32_t r = 5;
        for (int i = 0; i < N; i++) {
            r = r * 1664525u + 1013904223u;
            float l = (float)((int)(r >> 20) - 2048) / 2048.0f;
            r = r * 1664525u + 1013904223u;
            float u = (float)((int)(r >> 20) - 2048) / 2048.0f;
            st[2 * i] = l;
            st[2 * i + 1] = k == 0 ? 0.8f * l + 0.1f * u : k == 1 ? u : -0.3f * l + u;
        }
        double c1, c2;
        CHECK(fkc_downmix_stereo(st, N, sep, &c1) == FKC_OK);
        memcpy(inpl, st, sizeof inpl);
        CHECK(fkc_downmix_stereo(inpl, N, inpl, &c2) == FKC_OK);
        CHECK(c1 == c2 && memcmp(sep, inpl, sizeof sep) == 0);
        CHECK(k == 0 ? c1 > 0.5 : k == 1 ? c1 >= 0.0 && c1 <= 0.5 : c1 < 0.0);
    }

    return t_done("dsp");
}
