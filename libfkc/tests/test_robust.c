/* SPDX-License-Identifier: MIT
 *
 * Decoder robustness (SPEC §5.9): non-conforming and damaged streams open or
 * fail cleanly, and an open decoder renders finite samples within [-1, 1].
 *  - parameters far outside the ranges of SPEC §5.1 (the dequantisation
 *    clamps keep the output finite; the stored parameters keep the decoded
 *    integers);
 *  - random bodies behind valid headers, and random byte flips in a stream;
 *  - every truncation length of a short stream: the decoder keeps a prefix
 *    of the complete stream's frames, reports the truncation, and fails
 *    with FKC_E_TRUNCATED below 2 complete frames;
 *  - a short random buffer whose header claims 2^22 frames opens quickly
 *    and without memory for the frames it does not hold;
 *  - a body of zeros (extremely compressible) opens with the frames it
 *    holds, the parameter arrays growing as they are decoded.
 */
#include "fkc.h"
#include "bitstream.h"
#include "mt19937.h"
#include "test_util.h"
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef __linux__
#include <sys/resource.h>
#endif

/* Opens and renders data[0 .. len); every sample must be finite and within
 * [-1, 1]. Returns the open status. */
static fkc_status render_finite(const uint8_t *data, size_t len)
{
    fkc_decoder *d;
    fkc_status st = fkc_decoder_open(data, len, &d);
    if (st != FKC_OK)
        return st;
    float out[FKC_FRAME_SAMPLES];
    int bad = 0;
    for (uint32_t f = 0; f < fkc_decoder_total_frames(d); f++) {
        CHECK(fkc_decoder_decode_frame(d, out) == FKC_OK);
        for (int i = 0; i < FKC_FRAME_SAMPLES; i++)
            bad += !(out[i] >= -1.0f && out[i] <= 1.0f);     /* also NaN */
    }
    CHECK(bad == 0);
    fkc_decoder_close(d);
    return st;
}

/* A stream header followed by body[0 .. n) in a malloc'd buffer. */
static uint8_t *make_stream(const fkc_stream_info *h, const uint8_t *body, size_t n)
{
    uint8_t *s = malloc(FKC_HEADER_BYTES + n + 1);
    fkc_header_write(s, h);
    if (n)
        memcpy(s + FKC_HEADER_BYTES, body, n);
    return s;
}

/* Parameters that run far out of range: one track born at frequency index
 * 527 (semitone 87, fine step 5) and amplitude 0 that rises by the largest
 * deltas in every frame, and noise rising by +10 per update. Without the
 * clamps the amplitudes and noise levels overflow to infinity. */
static void out_of_range(void)
{
    enum { NF = 600, K = 2 };
    int16_t qf[NF * K], qa[NF * K], qn[NF * FKC_N_NOISE];
    uint8_t bn[NF * K] = {0};
    for (int t = 0; t < NF; t++) {
        qf[t * K] = (int16_t)(527 + 8 * t);
        qa[t * K] = (int16_t)(6 * t);
        qf[t * K + 1] = 0;
        qa[t * K + 1] = FKC_AMP_QMIN - 1;
        for (int b = 0; b < FKC_N_NOISE; b++)
            qn[t * FKC_N_NOISE + b] = (int16_t)(FKC_NOISE_QMIN + 10 * t);
    }
    bn[0] = 1;
    for (int slow_age = 1; slow_age <= 255; slow_age += 254) {
        fkc_stream_info h = { .version = 1, .K = K, .slow_age = (uint8_t)slow_age,
                              .gain_q = 0, .nframes = NF };
        int16_t f[NF * K], a[NF * K], n[NF * FKC_N_NOISE];
        memcpy(f, qf, sizeof f);
        memcpy(a, qa, sizeof a);
        memcpy(n, qn, sizeof n);
        uint8_t *body;
        size_t blen;
        CHECK(fkc_bs_encode(f, a, bn, n, &h, NULL, NULL, &body, &blen) == FKC_OK);
        uint8_t *s = make_stream(&h, body, blen);
        free(body);

        fkc_decoder *d;
        CHECK(fkc_decoder_open(s, FKC_HEADER_BYTES + blen, &d) == FKC_OK);
        CHECK(!fkc_decoder_truncated(d));
        const int16_t *pf, *pa, *pn;
        const uint8_t *pb;
        fkc_decoder_params(d, &pf, &pa, &pb, &pn);
        /* the parameters are the decoded integers, not clamped */
        CHECK(pf[(NF - 1) * K] > 3000 && pa[(NF - 1) * K] > 2000);
        CHECK(pn[(NF - 1) * FKC_N_NOISE] > 4000);
        fkc_decoder_close(d);
        CHECK(render_finite(s, FKC_HEADER_BYTES + blen) == FKC_OK);
        free(s);
    }
}

/* Random bodies behind valid headers of every kind, and random byte flips
 * in a valid stream. */
static void random_bodies(const uint8_t *ref, size_t rlen)
{
    fkc_mt rng;
    fkc_mt_seed(&rng, 2024);
    uint8_t body[768];
    int opened = 0;
    for (int k = 0; k < 200; k++) {
        fkc_stream_info h = {
            .version = 1,
            .K = (uint8_t)(1 + fkc_mt_u32(&rng) % 80),
            .slow_age = (uint8_t)fkc_mt_u32(&rng),
            .gain_q = (uint8_t)(fkc_mt_u32(&rng) % 128),
            .nframes = 1 + fkc_mt_u32(&rng) % 150,
        };
        size_t n = fkc_mt_u32(&rng) % sizeof body;
        for (size_t i = 0; i < n; i++)
            body[i] = (uint8_t)fkc_mt_u32(&rng);
        uint8_t *s = make_stream(&h, body, n);
        fkc_status st = render_finite(s, FKC_HEADER_BYTES + n);
        CHECK(st == FKC_OK || st == FKC_E_TRUNCATED);
        opened += st == FKC_OK;
        free(s);
    }
    CHECK(opened > 60);

    uint8_t *s = malloc(rlen);
    for (int k = 0; k < 200; k++) {
        memcpy(s, ref, rlen);
        int nflip = 1 + (int)(fkc_mt_u32(&rng) % 3);
        for (int i = 0; i < nflip; i++)
            s[FKC_HEADER_BYTES + fkc_mt_u32(&rng) % (rlen - FKC_HEADER_BYTES)] ^=
                (uint8_t)(1 + fkc_mt_u32(&rng) % 255);
        fkc_status st = render_finite(s, rlen);
        CHECK(st == FKC_OK || st == FKC_E_TRUNCATED);
    }
    free(s);
}

/* Every truncation length of the stream ref[0 .. rlen). */
static void truncations(const uint8_t *ref, size_t rlen)
{
    fkc_decoder *full;
    CHECK(fkc_decoder_open(ref, rlen, &full) == FKC_OK);
    CHECK(!fkc_decoder_truncated(full));
    const fkc_stream_info hf = *fkc_decoder_info(full);
    const int K = hf.K;
    const int16_t *ff, *fa, *fn;
    const uint8_t *fb;
    fkc_decoder_params(full, &ff, &fa, &fb, &fn);
    float *fpcm;
    size_t fns;
    CHECK(fkc_decode_all(ref, rlen, &fpcm, &fns) == FKC_OK);

    uint32_t prev = 0;
    int ntrunc = 0;
    for (size_t len = 0; len <= rlen; len++) {
        fkc_decoder *d;
        fkc_status st = fkc_decoder_open(ref, len, &d);
        if (st != FKC_OK) {
            CHECK(st == FKC_E_TRUNCATED);
            CHECK(prev < 2);
            continue;
        }
        const fkc_stream_info *h = fkc_decoder_info(d);
        uint32_t nf = h->nframes;
        CHECK(nf >= 2 && nf >= prev && nf <= hf.nframes);
        CHECK(fkc_decoder_truncated(d) == (nf < hf.nframes));
        CHECK(fkc_decoder_total_frames(d) == nf - 1);
        CHECK(fkc_decoder_total_samples(d) == (uint64_t)(nf - 1) * FKC_FRAME_SAMPLES);
        CHECK(h->K == hf.K && h->slow_age == hf.slow_age && h->gain_q == hf.gain_q);
        ntrunc += fkc_decoder_truncated(d);
        prev = nf;
        /* the frames kept are those of the complete stream */
        const int16_t *qf, *qa, *qn;
        const uint8_t *bn;
        fkc_decoder_params(d, &qf, &qa, &bn, &qn);
        size_t cells = (size_t)nf * K;
        CHECK(memcmp(qf, ff, cells * 2) == 0 && memcmp(qa, fa, cells * 2) == 0);
        CHECK(memcmp(bn, fb, cells) == 0);
        CHECK(memcmp(qn, fn, (size_t)nf * FKC_N_NOISE * 2) == 0);
        /* and so is the audio, finite, but for the last output frame: the
         * complete stream's later noise windows overlap it */
        size_t ns = (size_t)(nf - 1) * FKC_FRAME_SAMPLES, bad = 0, diff = 0;
        float out[FKC_FRAME_SAMPLES];
        for (uint32_t f = 0; f + 1 < nf; f++) {
            CHECK(fkc_decoder_decode_frame(d, out) == FKC_OK);
            int last = f + 2 == nf && nf < hf.nframes;
            for (int i = 0; i < FKC_FRAME_SAMPLES; i++) {
                bad += !(out[i] >= -1.0f && out[i] <= 1.0f);
                diff += !last && out[i] != fpcm[(size_t)f * FKC_FRAME_SAMPLES + i];
            }
        }
        CHECK(bad == 0 && diff == 0 && ns <= fns);
        fkc_decoder_close(d);
        /* fkc_decode_all gives the same samples */
        float *pcm;
        size_t n2;
        CHECK(fkc_decode_all(ref, len, &pcm, &n2) == FKC_OK);
        CHECK(n2 == ns);
        fkc_free(pcm);
    }
    CHECK(prev == hf.nframes);
    CHECK(ntrunc > (int)rlen / 2);
    /* the header alone, and less */
    fkc_decoder *d;
    CHECK(fkc_decoder_open(ref, FKC_HEADER_BYTES, &d) == FKC_E_TRUNCATED);
    CHECK(fkc_decoder_open(ref, FKC_HEADER_BYTES - 1, &d) == FKC_E_TRUNCATED);
    float *y;
    size_t ny;
    CHECK(fkc_decode_all(ref, FKC_HEADER_BYTES, &y, &ny) == FKC_E_TRUNCATED);
    CHECK(y == NULL && ny == 0);
    fkc_free(fpcm);
    fkc_decoder_close(full);
}

/* Peak resident set size in kB, or -1 where it is not measured. */
static long peak_rss_kb(void)
{
#ifdef __linux__
    struct rusage ru;
    if (getrusage(RUSAGE_SELF, &ru) == 0)
        return ru.ru_maxrss;
#endif
    return -1;
}

/* A short random buffer that claims the largest frame count at K = 80: a
 * random body is cut after a few frames, open stops at the cut, and its
 * parameter arrays grow only with the frames decoded, so time and memory
 * stay small (the arrays for 2^22 frames at K = 80 would take 1.8 GB). This
 * is a property of random bodies, not a bound by the file size: a very
 * compressible body (zeros, see zero_body) decodes to many frames per byte,
 * and about 20 kB can legitimately hold all 2^22 frames. What bounds the
 * decoder's memory and open time is the header's nframes * K. */
static void huge_claim(void)
{
    fkc_stream_info h = { .version = 1, .K = 80, .slow_age = 1, .gain_q = 0,
                          .nframes = 1u << 22 };
    uint8_t body[64];
    fkc_mt rng;
    fkc_mt_seed(&rng, 7);
    long rss0 = peak_rss_kb();
    clock_t c0 = clock();
    for (int k = 0; k < 20; k++) {
        for (size_t i = 0; i < sizeof body; i++)
            body[i] = (uint8_t)fkc_mt_u32(&rng);
        uint8_t *s = make_stream(&h, body, sizeof body);
        fkc_status st = render_finite(s, FKC_HEADER_BYTES + sizeof body);
        CHECK(st == FKC_OK || st == FKC_E_TRUNCATED);
        free(s);
    }
    double secs = (double)(clock() - c0) / CLOCKS_PER_SEC;
    CHECK(secs < 2.0);
    long rss1 = peak_rss_kb();
    if (rss0 >= 0)
        CHECK(rss1 - rss0 < 64 * 1024);

    /* a complete one-frame stream opens and decodes to no samples */
    int16_t qf[1] = { 0 }, qa[1] = { FKC_AMP_QMIN - 1 }, qn[FKC_N_NOISE] = {0};
    uint8_t bn[1] = { 0 }, *b;
    size_t bl;
    fkc_stream_info h1 = { .version = 1, .K = 1, .slow_age = 1, .gain_q = 0, .nframes = 1 };
    CHECK(fkc_bs_encode(qf, qa, bn, qn, &h1, NULL, NULL, &b, &bl) == FKC_OK);
    uint8_t *s = make_stream(&h1, b, bl);
    fkc_decoder *d;
    CHECK(fkc_decoder_open(s, FKC_HEADER_BYTES + bl, &d) == FKC_OK);
    CHECK(!fkc_decoder_truncated(d) && fkc_decoder_total_frames(d) == 0);
    fkc_decoder_close(d);
    free(s);
    free(b);
}

/* A body of zero bytes is extremely compressible: the adaptive models make
 * the symbols it decodes to ever more certain, so 100 bytes hold several
 * hundred frames at K = 80 (and about 20 kB all 2^22). Open grows the
 * parameter arrays with the frames decoded (from 256 rows, doubling) and
 * keeps exactly the frames the bytes hold. */
static void zero_body(void)
{
    enum { K = 80, NB = 100, NF = 600 };
    uint8_t body[NB] = {0};
    /* the header claims 2^22 frames: truncated, but far more frames than
     * the first allocation */
    fkc_stream_info h = { .version = 1, .K = K, .slow_age = 1, .gain_q = 0,
                          .nframes = 1u << 22 };
    uint8_t *s = make_stream(&h, body, NB);
    fkc_decoder *dt;
    CHECK(fkc_decoder_open(s, FKC_HEADER_BYTES + NB, &dt) == FKC_OK);
    uint32_t kept = fkc_decoder_info(dt)->nframes;
    CHECK(fkc_decoder_truncated(dt));
    CHECK(kept > NF && kept < 20000);
    CHECK(fkc_decoder_total_frames(dt) == kept - 1);
    free(s);

    /* claiming NF frames, fewer than the bytes hold: a complete stream of
     * exactly NF frames (the arrays grew 256 -> 512 -> NF rows) */
    h.nframes = NF;
    s = make_stream(&h, body, NB);
    fkc_decoder *d;
    CHECK(fkc_decoder_open(s, FKC_HEADER_BYTES + NB, &d) == FKC_OK);
    CHECK(!fkc_decoder_truncated(d));
    CHECK(fkc_decoder_info(d)->nframes == NF && fkc_decoder_total_frames(d) == NF - 1);
    /* the same rows as the longer decode, so growth preserved every row
     * (except the last few: at the end of a stream a held track or the
     * noise of the frames after the last update are not filled by a later
     * frame, SPEC §5.7) */
    const int16_t *qf, *qa, *qn, *tf, *ta, *tn;
    const uint8_t *bn, *tb;
    fkc_decoder_params(d, &qf, &qa, &bn, &qn);
    fkc_decoder_params(dt, &tf, &ta, &tb, &tn);
    size_t rows = NF - FKC_NOISE_IMAX, cells = rows * K;
    CHECK(memcmp(qf, tf, cells * sizeof *qf) == 0 && memcmp(qa, ta, cells * sizeof *qa) == 0);
    CHECK(memcmp(bn, tb, cells) == 0);
    CHECK(memcmp(qn, tn, rows * FKC_N_NOISE * sizeof *qn) == 0);
    fkc_decoder_close(d);
    fkc_decoder_close(dt);
    CHECK(render_finite(s, FKC_HEADER_BYTES + NB) == FKC_OK);
    free(s);
}

/* A short voiced tone with a pause, as a reference stream. */
static uint8_t *short_stream(size_t *len)
{
    enum { N = 16000 };
    float *x = malloc(N * sizeof *x);
    uint32_t s = 1;
    for (int i = 0; i < N; i++) {
        double t = (double)i / 16000.0, v = 0.0;
        if (t < 0.4 || t > 0.6)
            for (int k = 1; k <= 5; k++)
                v += 0.12 / k * sin(2 * M_PI * k * (220.0 * t + 0.02 * sin(2 * M_PI * 5 * t)));
        s = s * 1664525u + 1013904223u;
        x[i] = (float)(v + 0.002 * ((double)(s >> 8) / (1 << 24) - 0.5));
    }
    fkc_enc_params p;
    fkc_enc_params_default(&p);
    p.bitrate_bps = 2000;
    p.nthreads = 1;
    uint8_t *out;
    CHECK(fkc_encode(x, N, &p, &out, len) == FKC_OK);
    free(x);
    return out;
}

int main(void)
{
    out_of_range();
    size_t rlen;
    uint8_t *ref = short_stream(&rlen);
    truncations(ref, rlen);
    random_bodies(ref, rlen);
    huge_claim();
    zero_body();
    fkc_free(ref);
    return t_done("robust");
}
