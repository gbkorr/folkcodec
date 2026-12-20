/* SPDX-License-Identifier: MIT
 *
 * Bitstream layer: header round-trip and rejections, and the encode ->
 * decode parameter round-trip on synthetic tracks exercising births, deaths,
 * re-births, two-frame updates and noise updates, across slow_age settings
 * and with and without the encoder's noise value and frequency choices; the
 * decoder reads exactly the bytes written, and a truncated body keeps a
 * prefix of the frames. With slow_age 255 no track is held. Integer-exact
 * coverage with pinned stream bytes: K 1 / 14 / 80, every special slow_age,
 * re-births, ring overflow and expiry, deltas at their limits, the noise
 * update gaps, the shortest streams, and a hand-built non-conforming stream.
 */
#include <math.h>
#include "bitstream.h"
#include "bs_model.h"
#include "mt19937.h"
#include "param_sets.h"
#include "test_util.h"
#include <stdlib.h>
#include <string.h>

static void header_test(void)
{
    fkc_stream_info h = { .version = 1, .K = 14, .slow_age = 2, .gain_q = 6, .nframes = 0x123456 }, h2;
    uint8_t buf[FKC_HEADER_BYTES + 4];
    fkc_header_write(buf, &h);
    static const uint8_t want[FKC_HEADER_BYTES] = { 'F', 'K', 'C', 1, 0x56, 0x34, 0x12, 0, 14, 2, 6 };
    CHECK(memcmp(buf, want, sizeof want) == 0);
    CHECK(fkc_parse_header(buf, FKC_HEADER_BYTES, &h2) == FKC_OK);
    CHECK(h2.version == 1 && h2.K == 14 && h2.nframes == 0x123456);
    CHECK(h2.slow_age == 2 && h2.gain_q == 6);
    memset(buf + FKC_HEADER_BYTES, 0xA5, 4);          /* what follows is the body's */
    CHECK(fkc_parse_header(buf, sizeof buf, &h2) == FKC_OK && h2.nframes == 0x123456);
    CHECK(fkc_parse_header(NULL, sizeof buf, &h2) == FKC_E_ARG);
    CHECK(fkc_parse_header(buf, sizeof buf, NULL) == FKC_E_ARG);

#define PARSE(n) fkc_parse_header(buf, (n), &h2)
    /* too short */
    for (size_t n = 0; n < FKC_HEADER_BYTES; n++)
        CHECK(PARSE(n) == FKC_E_TRUNCATED);
    /* magic */
    for (int k = 0; k < 3; k++) {
        uint8_t m = buf[k];
        buf[k] = 'x';
        CHECK(PARSE(FKC_HEADER_BYTES) == FKC_E_FORMAT);
        buf[k] = m;
    }
    /* version: any other is unsupported, ASCII digits included */
    static const uint8_t vers[] = { 0, 2, '7', 0xFF };
    for (size_t k = 0; k < sizeof vers; k++) {
        buf[3] = vers[k];
        CHECK(PARSE(FKC_HEADER_BYTES) == FKC_E_UNSUPPORTED);
    }
    buf[3] = 1;
    /* nframes: 1 .. 2^22 */
    static const uint32_t nfs[][2] = { { 0, 0 }, { 1, 1 }, { 1u << 22, 1 }, { (1u << 22) + 1, 0 },
                                       { 0xFFFFFFFFu, 0 } };
    for (size_t k = 0; k < sizeof nfs / sizeof nfs[0]; k++) {
        for (int i = 0; i < 4; i++)
            buf[4 + i] = (uint8_t)(nfs[k][0] >> (8 * i));
        CHECK(PARSE(FKC_HEADER_BYTES) == (nfs[k][1] ? FKC_OK : FKC_E_FORMAT));
    }
    buf[4] = 1;
    buf[5] = buf[6] = buf[7] = 0;
    /* K: 1 .. 80 */
    static const int Ks[][2] = { { 0, 0 }, { 1, 1 }, { 80, 1 }, { 81, 0 }, { 255, 0 } };
    for (size_t k = 0; k < sizeof Ks / sizeof Ks[0]; k++) {
        buf[8] = (uint8_t)Ks[k][0];
        CHECK(PARSE(FKC_HEADER_BYTES) == (Ks[k][1] ? FKC_OK : FKC_E_FORMAT));
    }
    buf[8] = 14;
    /* slow_age: any value */
    for (int v = 0; v < 256; v++) {
        buf[9] = (uint8_t)v;
        CHECK(PARSE(FKC_HEADER_BYTES) == FKC_OK && h2.slow_age == v);
    }
    /* gain_q: 0 .. 127 */
    static const int gs[][2] = { { 0, 1 }, { 127, 1 }, { 128, 0 }, { 255, 0 } };
    for (size_t k = 0; k < sizeof gs / sizeof gs[0]; k++) {
        buf[10] = (uint8_t)gs[k][0];
        CHECK(PARSE(FKC_HEADER_BYTES) == (gs[k][1] ? FKC_OK : FKC_E_FORMAT));
    }
#undef PARSE
}

static int g_trdo;                      /* encoder RD choice of the track frequencies */

static void roundtrip_test(int slow_age)
{
    enum { NF = 400, K = 12 };
    size_t cells = (size_t)NF * K;
    int16_t *qf = calloc(cells, 2), *qa = malloc(cells * 2);
    uint8_t *bn = calloc(cells, 1);
    int16_t *qn = calloc((size_t)NF * FKC_N_NOISE, 2);
    for (size_t i = 0; i < cells; i++)
        qa[i] = FKC_AMP_QMIN - 1;

    /* synthetic material: tracks that wander, die, and re-appear */
    fkc_mt rng;
    fkc_mt_seed(&rng, 99);
    for (int s = 0; s < K; s++) {
        int t = (int)(fkc_mt_u32(&rng) % 40);
        while (t < NF) {
            int len = 2 + (int)(fkc_mt_u32(&rng) % 60);
            int f = 60 + (int)(fkc_mt_u32(&rng) % 440);
            int a = -(int)(fkc_mt_u32(&rng) % 20);
            bn[(size_t)t * K + s] = 1;
            for (int i = 0; i < len && t + i < NF; i++) {
                f += (int)(fkc_mt_u32(&rng) % 7) - 3;
                a += (int)(fkc_mt_u32(&rng) % 3) - 1;
                if (f < 0) f = 0;
                if (f > 504) f = 504;
                if (a < FKC_AMP_QMIN) a = FKC_AMP_QMIN;
                if (a > 0) a = 0;
                qf[(size_t)(t + i) * K + s] = (int16_t)f;
                qa[(size_t)(t + i) * K + s] = (int16_t)a;
            }
            t += len + 5 + (int)(fkc_mt_u32(&rng) % 30);
        }
    }
    for (int t = 0; t < NF; t++)
        for (int b = 0; b < FKC_N_NOISE; b++)
            qn[(size_t)t * FKC_N_NOISE + b] = (int16_t)((t / 20) % 2
                ? -20 + (t % 40) / 4 + (int)(fkc_mt_u32(&rng) % 2)   /* smooth */
                : -20 + (int)(fkc_mt_u32(&rng) % 15));

    /* the encoder overwrites its inputs with the decoder's reconstruction */
    uint8_t *body;
    size_t body_len;
    fkc_stream_info h = { .version = 1, .K = K, .slow_age = (uint8_t)slow_age, .gain_q = 0, .nframes = NF };
    float *tv = malloc(cells * sizeof(float));   /* unquantised frequencies near the indices */
    for (size_t i = 0; i < cells; i++)
        tv[i] = (float)(qf[i] + 0.49 * sin(0.21 * i));
    fkc_bs_tune tune = { .tf = g_trdo ? tv : NULL };
    CHECK(fkc_bs_encode(qf, qa, bn, qn, &h, &tune, NULL, &body, &body_len) == FKC_OK);
    free(tv);
    CHECK(body_len > 8);

    /* decoding the stream must reproduce that reconstruction exactly */
    uint8_t stream[FKC_HEADER_BYTES + 65536];
    fkc_header_write(stream, &h);
    CHECK(body_len <= sizeof stream - FKC_HEADER_BYTES);
    memcpy(stream + FKC_HEADER_BYTES, body, body_len);

    int16_t *qf2 = malloc(cells * 2), *qa2 = malloc(cells * 2);
    uint8_t *bn2 = malloc(cells);
    int16_t *qn2 = malloc((size_t)NF * FKC_N_NOISE * 2);
    fkc_bs_result res;
    CHECK(fkc_bs_decode(stream, FKC_HEADER_BYTES + body_len, &h,
                        &(fkc_bs_params){ .qf = qf2, .qa = qa2, .born = bn2, .qn = qn2,
                                          .cap = h.nframes }, &res) == FKC_OK);
    /* the decoder reads exactly the bytes the writer wrote */
    CHECK(res.nvalid == NF && res.end == FKC_HEADER_BYTES + body_len);

    /* The encoder maps caller slots onto the decoder's stream slots, so the
     * reconstruction equals the decode up to a per-track slot permutation:
     * compare each frame's multiset of active (qf, qa, born) triples. */
    int diff = 0;
    for (int t = 0; t < NF; t++) {
        long ha = 0, hb = 0;              /* order-independent frame digest */
        for (int s = 0; s < K; s++) {
            size_t i = (size_t)t * K + s;
            if (qa[i] > FKC_AMP_QMIN - 1)
                ha += (qf[i] * 31L + qa[i]) * (bn[i] ? 7 : 1) +
                      (long)qf[i] * qf[i];
            if (qa2[i] > FKC_AMP_QMIN - 1)
                hb += (qf2[i] * 31L + qa2[i]) * (bn2[i] ? 7 : 1) +
                      (long)qf2[i] * qf2[i];
        }
        if (ha != hb) {
            if (diff < 3)
                fprintf(stderr, "  frame %d digests differ\n", t);
            diff++;
        }
    }
    for (size_t i = 0; i < (size_t)NF * FKC_N_NOISE; i++)
        if (qn[i] != qn2[i])
            diff++;
    CHECK(diff == 0);

    /* bytes after the body are never read: the same parameters */
    {
        int16_t *qf3 = malloc(cells * 2), *qa3 = malloc(cells * 2);
        uint8_t *bn3 = malloc(cells);
        int16_t *qn3 = malloc((size_t)NF * FKC_N_NOISE * 2);
        size_t extra = sizeof stream - FKC_HEADER_BYTES - body_len;
        extra = extra < 64 ? extra : 64;
        memset(stream + FKC_HEADER_BYTES + body_len, 0x5A, extra);
        CHECK(fkc_bs_decode(stream, FKC_HEADER_BYTES + body_len + extra, &h,
                        &(fkc_bs_params){ .qf = qf3, .qa = qa3, .born = bn3, .qn = qn3,
                                          .cap = h.nframes }, &res) == FKC_OK);
        CHECK(res.nvalid == NF && res.end == FKC_HEADER_BYTES + body_len);
        CHECK(memcmp(qf2, qf3, cells * 2) == 0 && memcmp(qa2, qa3, cells * 2) == 0);
        CHECK(memcmp(bn2, bn3, cells) == 0);
        CHECK(memcmp(qn2, qn3, (size_t)NF * FKC_N_NOISE * 2) == 0);
        free(qf3); free(qa3); free(bn3); free(qn3);
    }

    /* a truncated body: the frames kept are those of the whole body */
    {
        int16_t *qf3 = malloc(cells * 2), *qa3 = malloc(cells * 2);
        uint8_t *bn3 = malloc(cells);
        int16_t *qn3 = malloc((size_t)NF * FKC_N_NOISE * 2);
        CHECK(fkc_bs_decode(stream, (FKC_HEADER_BYTES + body_len) / 3, &h,
                        &(fkc_bs_params){ .qf = qf3, .qa = qa3, .born = bn3, .qn = qn3,
                                          .cap = h.nframes }, &res) == FKC_OK);
        size_t kc = (size_t)res.nvalid * K;
        CHECK(res.nvalid > 0 && res.nvalid < NF);
        CHECK(memcmp(qf2, qf3, kc * 2) == 0 && memcmp(qa2, qa3, kc * 2) == 0);
        CHECK(memcmp(bn2, bn3, kc) == 0);
        CHECK(memcmp(qn2, qn3, (size_t)res.nvalid * FKC_N_NOISE * 2) == 0);
        free(qf3); free(qa3); free(bn3); free(qn3);
    }

    free(qf); free(qa); free(bn); free(qn);
    free(qf2); free(qa2); free(bn2); free(qn2);
    free(body);
}

/* ---- integer-exact coverage: pinned streams ----
 *
 * Parameter sets built with integer pseudo-random numbers go through the
 * stream writer (without the encoder's rate-distortion choices, so the
 * writer is integer code) and back through the decoder. The decoder must
 * reproduce the writer's reconstruction and read exactly the bytes written,
 * and the stream bytes (header and body) must match the FNV-1a 64 digests
 * pinned in PINNED below, which lock the format on every platform. After a
 * deliberate format change, `test_bitstream --print-digests` prints the new
 * table. */

static const struct { const char *name; uint64_t digest; } PINNED[] = {
    { "K1_age0", 0xe33cc1bb4e6c654dull },
    { "K1_age1", 0xaeb0abe9054f385cull },
    { "K1_age2", 0x84799cc9d7a70d83ull },
    { "K1_age3", 0xa40de5d34e5762faull },
    { "K1_age254", 0x3d31f0f9cdcc68e2ull },
    { "K1_age255", 0x3019ef0254b01a5cull },
    { "K14_age0", 0xa6ac224cfb602294ull },
    { "K14_age1", 0xb2b5007d2a0cd299ull },
    { "K14_age2", 0x6076917dc7240234ull },
    { "K14_age3", 0x06a71bb9ab82a696ull },
    { "K14_age254", 0x7c59898cb8741fd2ull },
    { "K14_age255", 0xf959b29c85d12d53ull },
    { "K80_age0", 0x09c684a3470610aeull },
    { "K80_age1", 0x90317dcdbe6ec9e8ull },
    { "K80_age2", 0xeba64b00a69d6e28ull },
    { "K80_age3", 0x9f6cc250f5e5a3a4ull },
    { "K80_age254", 0x2ae47f32108b796cull },
    { "K80_age255", 0x633d7101cd58ecfdull },
    { "nframes1", 0xc1feb0df28a4c109ull },
    { "nframes2", 0xcd8d92e1e7629f54ull },
    { "nframes3", 0x3d2d440ad0b8f22dull },
    { "nframes4", 0x021132849dc58ff0ull },
    { "nonconforming", 0x34f3deced070c614ull },
};
#define NPINNED ((int)(sizeof PINNED / sizeof PINNED[0]))

static int g_print;                     /* --print-digests */
static int g_npinned;                   /* cases checked against PINNED */

static uint64_t fnv64(const uint8_t *p, size_t n)
{
    uint64_t h = 0xcbf29ce484222325ull;
    for (size_t i = 0; i < n; i++) {
        h ^= p[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

static void pin(const char *name, const uint8_t *s, size_t n)
{
    uint64_t d = fnv64(s, n);
    if (g_print) {
        printf("    { \"%s\", 0x%016llxull },\n", name, (unsigned long long)d);
        return;
    }
    for (int i = 0; i < NPINNED; i++)
        if (strcmp(PINNED[i].name, name) == 0) {
            if (PINNED[i].digest != d)
                fprintf(stderr, "  %s: stream digest 0x%016llx, pinned 0x%016llx\n", name,
                        (unsigned long long)d, (unsigned long long)PINNED[i].digest);
            CHECK(PINNED[i].digest == d);
            g_npinned++;
            return;
        }
    fprintf(stderr, "  %s: no pinned digest\n", name);
    CHECK(0);
}

/* Per-frame order-independent digest of the active (qf, qa, born) cells. */
static uint64_t frame_set(const int16_t *qf, const int16_t *qa, const uint8_t *bn, int K)
{
    uint64_t h = 0;
    for (int s = 0; s < K; s++)
        if (qa[s] > FKC_AMP_QMIN - 1) {
            uint64_t v = (uint64_t)(uint16_t)qf[s] << 24 | (uint64_t)(uint16_t)qa[s] << 8 | bn[s];
            h += (v + 0x9e3779b97f4a7c15ull) * 0xbf58476d1ce4e5b9ull ^ v;
        }
    return h;
}

/* Writes the parameters, decodes the stream, compares, pins its bytes.
 * Returns the number of two-frame and noise deltas seen at their limits. */
static int cover_case(const char *name, int K, int slow_age, uint32_t NF, uint32_t seed)
{
    size_t cells = (size_t)NF * K, nn = (size_t)NF * FKC_N_NOISE;
    int16_t *qf = malloc(cells * 2), *qa = malloc(cells * 2), *qn = malloc(nn * 2);
    uint8_t *bn = malloc(cells);
    gen_params(K, NF, seed, qf, qa, bn, qn);
    fkc_stream_info h = { .version = 1, .K = (uint8_t)K, .slow_age = (uint8_t)slow_age,
                          .gain_q = 0, .nframes = NF };
    uint8_t *body;
    size_t blen;
    CHECK(fkc_bs_encode(qf, qa, bn, qn, &h, NULL, NULL, &body, &blen) == FKC_OK);
    size_t len = FKC_HEADER_BYTES + blen;
    uint8_t *s = malloc(len);
    fkc_header_write(s, &h);
    memcpy(s + FKC_HEADER_BYTES, body, blen);
    free(body);
    pin(name, s, len);

    int16_t *qf2 = malloc(cells * 2), *qa2 = malloc(cells * 2), *qn2 = malloc(nn * 2);
    uint8_t *bn2 = malloc(cells);
    fkc_bs_result res;
    CHECK(fkc_bs_decode(s, len, &h,
                        &(fkc_bs_params){ .qf = qf2, .qa = qa2, .born = bn2, .qn = qn2,
                                          .cap = h.nframes }, &res) == FKC_OK);
    CHECK(res.nvalid == NF && res.end == len);
    int diff = 0, limits = 0;
    for (uint32_t t = 0; t < NF; t++)
        diff += frame_set(qf + (size_t)t * K, qa + (size_t)t * K, bn + (size_t)t * K, K) !=
                frame_set(qf2 + (size_t)t * K, qa2 + (size_t)t * K, bn2 + (size_t)t * K, K);
    CHECK(diff == 0 && memcmp(qn, qn2, nn * 2) == 0);
    /* slot 0 keeps its stream slot: its two-frame deltas at the limits */
    for (uint32_t t = 2; t < NF; t += 2) {
        int32_t d = qf2[(size_t)t * K] - qf2[(size_t)(t - 2) * K];
        limits += slow_age < 255 && t > (uint32_t)slow_age + 2 && abs(d) == 16;
    }
    for (size_t i = FKC_N_NOISE; i < nn; i++)
        limits += abs(qn2[i] - qn2[i - FKC_N_NOISE]) == 10;
    free(qf); free(qa); free(bn); free(qn);
    free(qf2); free(qa2); free(bn2); free(qn2);
    free(s);
    return limits;
}

static void coverage_test(void)
{
    static const int Ks[] = { 1, 14, 80 };
    static const int ages[] = { 0, 1, 2, 3, 254, 255 };
    char name[64];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 6; j++) {
            snprintf(name, sizeof name, "K%d_age%d", Ks[i], ages[j]);
            CHECK(cover_case(name, Ks[i], ages[j], 320, 1000u * i + j) > 0);
        }
    /* the shortest streams; with slow_age 1 a track held in the last (odd)
     * frame stays pending at the end */
    for (uint32_t nf = 1; nf <= 4; nf++) {
        snprintf(name, sizeof name, "nframes%u", nf);
        cover_case(name, 14, 1, nf, 77u + nf);
    }
}

/* A hand-built non-conforming stream (K = 2, slow_age 1, 3 frames): a
 * re-birth index beyond the (empty) ring, more births than free slots, then
 * a two-frame update that fills a held frame, a death and a re-birth. Its
 * symbols are written with the decoder's own model choices. */
static void nonconforming_test(void)
{
    enum { K = 2, NF = 3 };
    bs_models *M = malloc(sizeof *M);
    bs_models_init(M, K);
    fkc_rc_enc e;
    fkc_rc_enc_init(&e);
    /* frame 0: two births */
    fkc_rc_encode(&e, &M->nb[nbcls(0)], 2);
    fkc_rc_encode(&e, &M->rebirth, 5);                 /* ring entry 4: none */
    fkc_rc_encode(&e, &M->rbda, 9);                    /* decoded and discarded */
    fkc_rc_encode(&e, &M->rebirth, 0);                 /* fresh: 6 * 40 + 2, -10 */
    fkc_rc_encode(&e, &M->bcoarse[0], 40);
    fkc_rc_encode(&e, &M->bfine, 2);
    fkc_rc_encode(&e, &M->bamp[40 / 12], 12);
    for (int b = 0, prev = 0; b < FKC_N_NOISE; b++, prev = 3)
        fkc_rc_encode(&e, noise_model(M, 0, 0, b, prev), FKC_DN_MAX + 3);
    /* frame 1 (odd): both tracks survive and are held; two births, no free
     * slot: ignored, no symbols; no noise update */
    fkc_rc_encode(&e, &M->alive[agecls(1)], 1);
    fkc_rc_encode(&e, &M->alive[agecls(1)], 1);
    fkc_rc_encode(&e, &M->nb[nbcls(2)], 2);
    fkc_rc_encode(&e, nupd_model(M, 1), 0);
    /* frame 2: slot 0 sends a two-frame update (+5, +2), slot 1 dies and is
     * re-born from the ring with +2; the noise updates by -1 */
    fkc_rc_encode(&e, &M->alive[agecls(2)], 1);
    fkc_rc_encode(&e, df_model(M, 1, 0, 0, 0), 2 * FKC_DF_MAX + 5);
    fkc_rc_encode(&e, da_model(M, 1, 0, 0, 5), 2 * FKC_DA_MAX + 2);
    fkc_rc_encode(&e, &M->alive[agecls(2)], 0);
    fkc_rc_encode(&e, &M->nb[nbcls(2)], 1);
    fkc_rc_encode(&e, &M->rebirth, 1);
    fkc_rc_encode(&e, &M->rbda, FKC_DA_MAX + 2);
    fkc_rc_encode(&e, nupd_model(M, 2), 1);
    for (int b = 0, prev = 0; b < FKC_N_NOISE; b++, prev = -1)
        fkc_rc_encode(&e, noise_model(M, 2, 2, b, prev), FKC_DN_MAX - 1);
    size_t blen;
    uint8_t *body = fkc_rc_enc_finish(&e, &blen);
    free(M);

    fkc_stream_info h = { .version = 1, .K = K, .slow_age = 1, .gain_q = 0, .nframes = NF };
    uint8_t s[FKC_HEADER_BYTES + 64];
    CHECK(body && blen <= 64);
    fkc_header_write(s, &h);
    memcpy(s + FKC_HEADER_BYTES, body, blen);
    free(body);
    size_t len = FKC_HEADER_BYTES + blen;
    pin("nonconforming", s, len);

    int16_t qf[NF * K], qa[NF * K], qn[NF * FKC_N_NOISE];
    uint8_t bn[NF * K];
    fkc_bs_result res;
    CHECK(fkc_bs_decode(s, len, &h,
                        &(fkc_bs_params){ .qf = qf, .qa = qa, .born = bn, .qn = qn,
                                          .cap = h.nframes }, &res) == FKC_OK);
    CHECK(res.nvalid == NF && res.end == len);
    static const int16_t wf[NF * K] = { 0, 242, 2, 242, 5, 242 };
    static const int16_t wa[NF * K] = { -22, -10, -21, -10, -20, -8 };
    static const uint8_t wb[NF * K] = { 1, 1, 0, 0, 0, 1 };
    CHECK(memcmp(qf, wf, sizeof wf) == 0 && memcmp(qa, wa, sizeof wa) == 0);
    CHECK(memcmp(bn, wb, sizeof wb) == 0);
    /* frame 0: -34 + 3; frame 2: -32; frame 1 back-filled: -31 + floor(0 / 4) */
    for (int b = 0; b < FKC_N_NOISE; b++)
        CHECK(qn[b] == -31 && qn[FKC_N_NOISE + b] == -31 && qn[2 * FKC_N_NOISE + b] == -32);
}

/* With slow_age 255 no track is held: a track older than 255 frames still
 * sends a single-frame delta in every frame, odd frames included, so a
 * zigzag of +-3 steps per frame survives exactly. */
static void slow_age_255_test(void)
{
    enum { NF = 400, K = 2 };
    int16_t qf[NF * K], qa[NF * K], qn[NF * FKC_N_NOISE];
    uint8_t bn[NF * K] = {0};
    for (int t = 0; t < NF; t++) {
        qf[t * K] = (int16_t)(200 + 3 * (t & 1));
        qa[t * K] = (int16_t)(-5 - 2 * (t & 1));
        qf[t * K + 1] = 0;
        qa[t * K + 1] = FKC_AMP_QMIN - 1;
        for (int b = 0; b < FKC_N_NOISE; b++)
            qn[t * FKC_N_NOISE + b] = -20;
    }
    bn[0] = 1;
    int16_t f[NF * K], a[NF * K];
    memcpy(f, qf, sizeof f);
    memcpy(a, qa, sizeof a);
    fkc_stream_info h = { .version = 1, .K = K, .slow_age = 255, .gain_q = 0, .nframes = NF };
    uint8_t *body;
    size_t blen;
    CHECK(fkc_bs_encode(f, a, bn, qn, &h, NULL, NULL, &body, &blen) == FKC_OK);
    CHECK(memcmp(f, qf, sizeof f) == 0 && memcmp(a, qa, sizeof a) == 0);
    uint8_t *s = malloc(FKC_HEADER_BYTES + blen);
    fkc_header_write(s, &h);
    memcpy(s + FKC_HEADER_BYTES, body, blen);
    int16_t f2[NF * K], a2[NF * K], n2[NF * FKC_N_NOISE];
    uint8_t b2[NF * K];
    fkc_bs_result res;
    CHECK(fkc_bs_decode(s, FKC_HEADER_BYTES + blen, &h,
                        &(fkc_bs_params){ .qf = f2, .qa = a2, .born = b2, .qn = n2,
                                          .cap = h.nframes }, &res) == FKC_OK);
    CHECK(res.nvalid == NF && res.end == FKC_HEADER_BYTES + blen);
    CHECK(memcmp(f2, qf, sizeof f2) == 0 && memcmp(a2, qa, sizeof a2) == 0);
    CHECK(f2[301 * K] == 203 && a2[301 * K] == -7);      /* age 302, odd frame */
    free(s);
    free(body);
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--print-digests") == 0) {
        g_print = 1;
        coverage_test();
        nonconforming_test();
        return 0;
    }
    header_test();
    slow_age_255_test();
    coverage_test();
    nonconforming_test();
    CHECK(g_npinned == NPINNED);
    roundtrip_test(1);
    roundtrip_test(2);
    roundtrip_test(255);
    /* encoder RD choice of the track frequencies (no format change) */
    g_trdo = 1;
    roundtrip_test(1);
    roundtrip_test(2);
    roundtrip_test(255);
    g_trdo = 0;
    return t_done("bitstream");
}
