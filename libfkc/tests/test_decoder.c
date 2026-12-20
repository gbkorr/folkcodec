/* SPDX-License-Identifier: MIT
 *
 * Encoder -> decoder end to end: output length,
 * thread-count determinism, decode_frame == fkc_decode_all, seek ==
 * straight-through decode (seeking fast-forwards the oscillator phases in
 * closed form, so allow ulp-level drift), also beyond the noise checkpoints
 * recorded so far, the noise-layer gain, and invalid arguments.
 */
#include "fkc.h"
#include "test_util.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { SR = 16000, N = SR * 6 };
static const double PI = 3.14159265358979323846;   /* M_PI is not ISO C */

static void synth(float *x)
{
    /* a vibrato voice-like tone (6 harmonics), a pause, and noise */
    unsigned s = 1;
    double ph = 0.0;
    for (int i = 0; i < N; i++) {
        double t = (double)i / SR;
        double f0 = 220.0 * pow(2.0, 0.06 * sin(2 * PI * 5.5 * t));
        ph += 2 * PI * f0 / SR;
        double v = 0.0;
        if (t < 2.5 || t > 3.5)
            for (int h = 1; h <= 6; h++)
                v += 0.15 / h * sin(h * ph);
        s = s * 1103515245u + 12345u;
        v += 0.003 * ((double)(s >> 8) / (1u << 24) - 0.5);
        x[i] = (float)v;
    }
}

/* Decode every frame from the current position to the end into pcm. */
static void decode_rest(fkc_decoder *d, float *pcm)
{
    for (uint32_t f = fkc_decoder_tell(d); f < fkc_decoder_total_frames(d); f++)
        CHECK(fkc_decoder_decode_frame(d, pcm + (size_t)f * FKC_FRAME_SAMPLES) == FKC_OK);
    float fr[FKC_FRAME_SAMPLES];
    CHECK(fkc_decoder_decode_frame(d, fr) == FKC_E_RANGE);
}

/* Seek against a straight decode. The documented guarantee (SPEC §6.8) is
 * conservative, 1e-4; the implementation agrees to about 1e-9 before the
 * conversion to float (here: 0 or a few float steps), so the test is much
 * tighter: an error of 3e-5 in the closed-form phase advance must fail. */
#define SEEK_TOL 1e-6

/* Largest difference between frame f decoded at the decoder's position and
 * frame f of pcm. */
static double frame_diff(fkc_decoder *d, const float *pcm, uint32_t f)
{
    float fr[FKC_FRAME_SAMPLES];
    CHECK(fkc_decoder_decode_frame(d, fr) == FKC_OK);
    double md = 0.0;
    for (int i = 0; i < FKC_FRAME_SAMPLES; i++)
        md = fmax(md, fabs(fr[i] - pcm[(size_t)f * FKC_FRAME_SAMPLES + i]));
    return md;
}

/* Decode a whole stream at noise gain db (malloc'd, total_samples long). */
static float *decode_gain(const uint8_t *a, size_t la, double db)
{
    fkc_decoder *d;
    CHECK(fkc_decoder_open(a, la, &d) == FKC_OK);
    CHECK(fkc_decoder_set_noise_gain(d, db) == FKC_OK);
    float *pcm = malloc((size_t)fkc_decoder_total_samples(d) * sizeof *pcm);
    decode_rest(d, pcm);
    fkc_decoder_close(d);
    return pcm;
}

/* 0 dB is the default output bit for bit; -inf removes the noise layer
 * (deterministic, equal to a gain that underflows to 0, different from the
 * default here: the input has a noise floor and a pause); a finite gain
 * scales the noise (below the limiter knee the output is linear in it);
 * changing the gain mid-stream keeps the position and is exact from the next
 * frame on; seeking works at any gain; NaN / +inf / overflow are rejected
 * and leave the gain alone. */
static void noise_gain(const uint8_t *a, size_t la, const float *ref, size_t n)
{
    float *z = decode_gain(a, la, 0.0);
    CHECK(memcmp(z, ref, n * sizeof *z) == 0);
    float *p = decode_gain(a, la, -INFINITY);
    float *p2 = decode_gain(a, la, -INFINITY);
    float *u = decode_gain(a, la, -1e4);
    CHECK(memcmp(p, p2, n * sizeof *p) == 0);
    CHECK(memcmp(p, u, n * sizeof *p) == 0);
    double dif = 0.0;
    for (size_t i = 0; i < n; i++)
        dif += fabs(p[i] - ref[i]);
    CHECK(dif > 0.0);

    const double db = -6.0, g = pow(10.0, db / 20.0);
    float *h = decode_gain(a, la, db);
    size_t lin = 0;
    for (size_t i = 0; i < n; i++)
        if (fabs(ref[i]) < 0.75 && fabs(p[i]) < 0.75 && fabs(h[i]) < 0.75) {
            CHECK(fabs(h[i] - (p[i] + g * (ref[i] - p[i]))) < 1e-6);
            lin++;
        }
    CHECK(lin > n / 2);

    fkc_decoder *d;
    CHECK(fkc_decoder_open(a, la, &d) == FKC_OK);
    uint32_t nout = fkc_decoder_total_frames(d);
    CHECK(fkc_decoder_set_noise_gain(d, NAN) == FKC_E_ARG);
    CHECK(fkc_decoder_set_noise_gain(d, INFINITY) == FKC_E_ARG);
    CHECK(fkc_decoder_set_noise_gain(d, 1e4) == FKC_E_ARG);
    CHECK(fkc_decoder_set_noise_gain(NULL, 0.0) == FKC_E_ARG);
    for (uint32_t f = 0; f < 60; f++)       /* the rejected gains changed nothing */
        CHECK(frame_diff(d, ref, f) == 0.0);
    CHECK(fkc_decoder_set_noise_gain(d, -INFINITY) == FKC_OK);
    CHECK(fkc_decoder_tell(d) == 60);
    for (uint32_t f = 60; f < 90; f++)
        CHECK(frame_diff(d, p, f) == 0.0);
    CHECK(fkc_decoder_set_noise_gain(d, db) == FKC_OK);
    for (uint32_t f = 90; f < 100; f++)
        CHECK(frame_diff(d, h, f) == 0.0);
    CHECK(fkc_decoder_set_noise_gain(d, 0.0) == FKC_OK);
    CHECK(fkc_decoder_tell(d) == 100);
    for (uint32_t f = 100; f < nout; f++)
        CHECK(frame_diff(d, ref, f) == 0.0);
    CHECK(fkc_decoder_set_noise_gain(d, -INFINITY) == FKC_OK);
    uint32_t targets[] = { 151, 3, nout - 2 };
    for (int k = 0; k < 3; k++) {
        CHECK(fkc_decoder_seek(d, targets[k]) == FKC_OK);
        for (uint32_t f = targets[k]; f < targets[k] + 2 && f < nout; f++)
            CHECK(frame_diff(d, p, f) < SEEK_TOL);
    }
    fkc_decoder_close(d);
    free(z);
    free(p);
    free(p2);
    free(u);
    free(h);
}

static void run(void)
{
    float *x = malloc(N * sizeof *x);
    synth(x);
    fkc_enc_params p;
    fkc_enc_params_default(&p);
    p.bitrate_bps = 3000;
    p.nthreads = 1;
    uint8_t *a, *b;
    size_t la, lb;
    CHECK(fkc_encode(x, N, &p, &a, &la) == FKC_OK);
    p.nthreads = 4;
    CHECK(fkc_encode(x, N, &p, &b, &lb) == FKC_OK);
    CHECK(la == lb && memcmp(a, b, la) == 0);

    fkc_stream_info h;
    CHECK(fkc_parse_header(a, la, &h) == FKC_OK);
    CHECK(h.version == 1 && h.nframes > 1);

    float *ref;
    size_t n;
    CHECK(fkc_decode_all(a, la, &ref, &n) == FKC_OK);
    CHECK(n % FKC_FRAME_SAMPLES == 0);
    CHECK(n == (size_t)(h.nframes - 1) * FKC_FRAME_SAMPLES);
    CHECK(labs((long)n - (long)N) <= 2 * FKC_FRAME_SAMPLES);
    double e = 0.0;
    for (size_t i = 0; i < n; i++)
        e += (double)ref[i] * ref[i];
    CHECK(e > 1.0);                        /* not silent */

    fkc_decoder *d;
    CHECK(fkc_decoder_open(a, la, &d) == FKC_OK);
    CHECK(memcmp(fkc_decoder_info(d), &h, sizeof h) == 0);
    CHECK(fkc_decoder_total_frames(d) == h.nframes - 1);
    CHECK(fkc_decoder_total_samples(d) == n);
    float *pcm = malloc(n * sizeof *pcm);
    decode_rest(d, pcm);
    CHECK(memcmp(pcm, ref, n * sizeof *pcm) == 0);

    uint32_t targets[] = { 7, 151, 3, fkc_decoder_total_frames(d) - 2 };
    for (int k = 0; k < 4; k++) {
        CHECK(fkc_decoder_seek(d, targets[k]) == FKC_OK);
        CHECK(fkc_decoder_tell(d) == targets[k]);
        for (uint32_t f = targets[k]; f < targets[k] + 2 && f < fkc_decoder_total_frames(d); f++)
            CHECK(frame_diff(d, ref, f) < SEEK_TOL);
    }
    CHECK(fkc_decoder_seek(d, fkc_decoder_total_frames(d) + 1) == FKC_E_RANGE);
    /* a seek beyond the noise checkpoints recorded so far (one, after a
     * single frame from the start) */
    {
        fkc_decoder *d3;
        float fr[FKC_FRAME_SAMPLES];
        uint32_t far = fkc_decoder_total_frames(d) - 3;
        CHECK(2 * far - 1 >= 512);                 /* the window of the second checkpoint */
        CHECK(fkc_decoder_open(a, la, &d3) == FKC_OK);
        CHECK(fkc_decoder_decode_frame(d3, fr) == FKC_OK);
        CHECK(fkc_decoder_seek(d3, far) == FKC_OK);
        CHECK(frame_diff(d3, ref, far) < SEEK_TOL);
        fkc_decoder_close(d3);
    }
    /* invalid arguments */
    {
        fkc_decoder *d3;
        float fr[FKC_FRAME_SAMPLES], *y3;
        size_t n3;
        CHECK(fkc_decoder_open(NULL, la, &d3) == FKC_E_ARG);
        CHECK(fkc_decoder_open(a, la, NULL) == FKC_E_ARG);
        CHECK(fkc_decoder_decode_frame(NULL, fr) == FKC_E_ARG);
        CHECK(fkc_decoder_decode_frame(d, NULL) == FKC_E_ARG);
        CHECK(fkc_decoder_seek(NULL, 0) == FKC_E_ARG);
        CHECK(fkc_decode_all(a, la, NULL, &n3) == FKC_E_ARG);
        CHECK(fkc_decode_all(a, la, &y3, NULL) == FKC_E_ARG);
        fkc_decoder_close(NULL);
    }
    CHECK(fkc_decoder_seek(d, 0) == FKC_OK);
    decode_rest(d, pcm);
    CHECK(memcmp(pcm, ref, n * sizeof *pcm) == 0);   /* seek to 0 is a fresh start */
    noise_gain(a, la, ref, n);

    /* bytes after the stream are ignored */
    fkc_decoder *d2;
    uint8_t *ext = malloc(la + 100);
    memcpy(ext, a, la);
    memset(ext + la, 0xA5, 100);
    float *y;
    size_t ny;
    CHECK(fkc_decode_all(ext, la + 100, &y, &ny) == FKC_OK);
    CHECK(ny == n && memcmp(y, ref, n * sizeof *y) == 0);
    fkc_free(y);

    /* another version byte (here an ASCII digit) is an unsupported version;
     * a short or foreign buffer is not a stream */
    ext[3] = '7';
    CHECK(fkc_decoder_open(ext, la, &d2) == FKC_E_UNSUPPORTED);
    CHECK(fkc_decode_all(ext, la, &y, &ny) == FKC_E_UNSUPPORTED);
    CHECK(fkc_decoder_open(a, FKC_HEADER_BYTES - 1, &d2) == FKC_E_TRUNCATED);
    ext[0] = 'R';
    CHECK(fkc_decoder_open(ext, la, &d2) == FKC_E_FORMAT);
    free(ext);

    free(pcm);
    fkc_decoder_close(d);
    fkc_free(ref);
    fkc_free(a);
    fkc_free(b);
    free(x);
}

int main(void)
{
    run();
    return t_done("decoder");
}
