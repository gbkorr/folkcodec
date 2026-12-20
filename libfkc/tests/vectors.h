/* SPDX-License-Identifier: MIT
 *
 * The conformance vectors (tests/vectors/, described in its README.md):
 * which excerpt of the synthetic signal (synth_signal.h) each encoder-made
 * vector encodes at which rate, which integer parameter set (param_sets.h)
 * each parameter-made vector writes, and what the generator (gen_vectors.c)
 * and the tests share: the parameter digest, the libm fingerprint, the
 * manifest and the WAV format of the reference PCM.
 */
#ifndef FKC_TEST_VECTORS_H
#define FKC_TEST_VECTORS_H

#include "fkc.h"
#include "synth_signal.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* One vector. Encoder-made (bitrate > 0): the reference encoder's stream of
 * an excerpt of the signal. Parameter-made (bitrate 0): the stream writer's
 * stream (no encoder choices, integer code only) of gen_params(K, nframes,
 * seed) with the header fields given here. */
typedef struct {
    const char *name;      /* files <name>.fkc and <name>.wav */
    int quiet;             /* the signal variant 30 dB down */
    int32_t start, length; /* the excerpt, in samples */
    double bitrate;        /* the encoder's target, bit/s; 0: parameter-made */
    int K, slow_age, gain_q;
    uint32_t nframes, seed;
} vec_def;

static const vec_def vec_defs[] = {
    /* encoder-made: 4 s (201 frames) of the signal */
    { .name = "voice_pluck_1000", .start = 0,          .length = 4 * SYN_SR,
      .bitrate = 1000 },                                        /* slow_age 1 */
    { .name = "pluck_noise_2000", .start = 2 * SYN_SR, .length = 4 * SYN_SR,
      .bitrate = 2000 },
    { .name = "glide_chord_3000", .start = 5 * SYN_SR, .length = 4 * SYN_SR,
      .bitrate = 3000 },                                        /* the quiet section */
    { .name = "voice_pluck_6000", .start = 0,          .length = 4 * SYN_SR,
      .bitrate = 6000 },                                        /* slow_age 255 */
    { .name = "quiet_2000",       .start = 0,          .length = 4 * SYN_SR,
      .bitrate = 2000, .quiet = 1 },                            /* gain_q > 0 */
    /* parameter-made: 1 s (51 frames) unless noted */
    { .name = "params_k1_age0",  .K = 1,  .slow_age = 0, .gain_q = 12, .nframes = 51,  .seed = 5001 },
    { .name = "params_k80_age2", .K = 80, .slow_age = 2, .gain_q = 60, .nframes = 51,  .seed = 5002 },
    /* 2 s: the mass deaths of frame 100 overflow the re-birth ring */
    { .name = "params_k80_age0", .K = 80, .slow_age = 0, .gain_q = 60, .nframes = 101, .seed = 5003 },
    /* the shortest stream with audio: one output frame */
    { .name = "params_nframes2", .K = 14, .slow_age = 1, .gain_q = 0,  .nframes = 2,   .seed = 5004 },
};
#define VEC_COUNT ((int)(sizeof vec_defs / sizeof vec_defs[0]))

#define VEC_MANIFEST "vectors.txt"

/* ---- digests ---- */

/* FNV-1a, 64 bits */
#define VEC_FNV_OFFSET 0xcbf29ce484222325ull
static inline uint64_t vec_fnv(uint64_t h, const void *p, size_t n)
{
    const uint8_t *b = p;
    for (size_t i = 0; i < n; i++) {
        h ^= b[i];
        h *= 0x100000001b3ull;
    }
    return h;
}

static inline uint64_t vec_fnv_i16(uint64_t h, const int16_t *v, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        uint8_t b[2] = { (uint8_t)((uint16_t)v[i] & 0xFF), (uint8_t)((uint16_t)v[i] >> 8) };
        h = vec_fnv(h, b, 2);
    }
    return h;
}

/* The parameter digest: FNV-1a 64 over QF (nframes x K, frame-major), then
 * QA, then BORN, then QN (nframes x 11), the int16 values as two bytes
 * little-endian (two's complement), BORN as one byte each. */
static inline uint64_t vec_params_digest(const int16_t *qf, const int16_t *qa,
                                         const uint8_t *born, const int16_t *qn,
                                         uint32_t nframes, int K)
{
    size_t cells = (size_t)nframes * K;
    uint64_t h = VEC_FNV_OFFSET;
    h = vec_fnv_i16(h, qf, cells);
    h = vec_fnv_i16(h, qa, cells);
    h = vec_fnv(h, born, cells);
    return vec_fnv_i16(h, qn, (size_t)nframes * FKC_NOISE_BANDS);
}

/* The libm fingerprint: FNV-1a 64 over the bit patterns of the math
 * functions the encoder uses, at fixed arguments (volatile, so that the
 * compiler cannot fold them). Where it matches the one recorded with the
 * vectors, the encoder reproduces the shipped streams byte for byte. */
static inline uint64_t vec_libm_fingerprint(void)
{
    volatile double a[8] = { 0.37, 1.234, 2.5, 5.678, -1.3, 0.123, 3.1, 4.7 };
    double r[40];
    int k = 0;
    for (int i = 0; i < 4; i++) {
        double x = a[i], y = a[i + 4];
        r[k++] = pow(10.0, y / 7.0);
        r[k++] = pow(x, 1.0 / 72.0);
        r[k++] = log2(x * 3.0);
        r[k++] = log10(x + 0.01);
        r[k++] = log(x * 1.7);
        r[k++] = exp(y);
        r[k++] = cos(x * 9.0);
        r[k++] = sin(y * 3.0);
        r[k++] = tanh(x - 1.0) + sqrt(x * 5.0);
        r[k++] = hypot(x, y);
    }
    uint64_t h = VEC_FNV_OFFSET;
    for (int i = 0; i < k; i++) {
        uint64_t bits;
        memcpy(&bits, &r[i], sizeof bits);
        for (int j = 0; j < 8; j++) {
            uint8_t b = (uint8_t)(bits >> (8 * j));
            h = vec_fnv(h, &b, 1);
        }
    }
    return h;
}

/* ---- the excerpt ---- */

/* The float input of vector v (malloc'd, v->length samples). */
static inline float *vec_input(const vec_def *v)
{
    int16_t *sig = malloc(SYN_SAMPLES * sizeof *sig);
    float *x = malloc((size_t)v->length * sizeof *x);
    if (!sig || !x) {
        free(sig);
        free(x);
        return NULL;
    }
    synth_signal(sig, v->quiet);
    synth_to_float(sig + v->start, x, (size_t)v->length);
    free(sig);
    return x;
}

/* ---- the manifest ----
 *
 *   # comment
 *   libm <16 hex digits>
 *   vector <name> <nframes> <K> <slow_age> <gain_q> <stream bytes>
 *          <params digest, 16 hex digits> <PCM samples>     (one line)
 */
typedef struct {
    char name[64];
    uint32_t nframes;
    int K, slow_age, gain_q;
    size_t bytes;
    uint64_t digest;
    size_t samples;
} vec_entry;

typedef struct {
    uint64_t libm;
    int have_libm;
    int n;
    vec_entry e[32];
} vec_manifest;

static inline FILE *vec_open(const char *dir, const char *name, const char *ext, const char *mode)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/%s%s", dir, name, ext);
    return fopen(path, mode);
}

/* Reads dir/vectors.txt; returns 0 on a malformed or missing file. */
static inline int vec_read_manifest(const char *dir, vec_manifest *m)
{
    memset(m, 0, sizeof *m);
    FILE *f = vec_open(dir, VEC_MANIFEST, "", "r");
    if (!f)
        return 0;
    char line[512];
    int ok = 1;
    while (ok && fgets(line, sizeof line, f)) {
        unsigned long long d;
        if (line[0] == '#' || line[0] == '\n')
            continue;
        if (strncmp(line, "libm ", 5) == 0) {
            ok = sscanf(line + 5, "%llx", &d) == 1;
            m->libm = d;
            m->have_libm = 1;
        } else if (strncmp(line, "vector ", 7) == 0 && m->n < 32) {
            vec_entry *e = &m->e[m->n++];
            unsigned long nf;
            ok = sscanf(line + 7, "%63s %lu %d %d %d %zu %llx %zu", e->name, &nf, &e->K,
                        &e->slow_age, &e->gain_q, &e->bytes, &d, &e->samples) == 8;
            e->nframes = (uint32_t)nf;
            e->digest = d;
        } else {
            ok = 0;
        }
    }
    fclose(f);
    return ok && m->have_libm;
}

/* ---- the reference PCM: 16-bit mono 16 kHz WAV, s = round(32767 y) ---- */

static inline int16_t vec_s16(float y)
{
    double s = rint(32767.0 * (double)y);
    return (int16_t)(s > 32767.0 ? 32767 : s < -32767.0 ? -32767 : s);
}

static inline void vec_put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}

static inline int vec_write_wav(FILE *f, const int16_t *s, size_t n)
{
    uint8_t h[44] = { 'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E',
                      'f', 'm', 't', ' ', 16, 0, 0, 0, 1, 0, 1, 0,
                      0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 16, 0,
                      'd', 'a', 't', 'a', 0, 0, 0, 0 };
    vec_put32(h + 4, (uint32_t)(36 + 2 * n));
    vec_put32(h + 24, SYN_SR);
    vec_put32(h + 28, 2 * SYN_SR);
    vec_put32(h + 40, (uint32_t)(2 * n));
    if (fwrite(h, 1, 44, f) != 44)
        return 0;
    for (size_t i = 0; i < n; i++) {
        uint8_t b[2] = { (uint8_t)((uint16_t)s[i] & 0xFF), (uint8_t)((uint16_t)s[i] >> 8) };
        if (fwrite(b, 1, 2, f) != 2)
            return 0;
    }
    return 1;
}

/* Reads a WAV written by vec_write_wav (exactly that 44-byte header);
 * returns the malloc'd samples and their count in *n, or NULL. */
static inline int16_t *vec_read_wav(FILE *f, size_t *n)
{
    uint8_t h[44];
    if (fread(h, 1, 44, f) != 44 || memcmp(h, "RIFF", 4) || memcmp(h + 8, "WAVEfmt ", 8) ||
        memcmp(h + 36, "data", 4))
        return NULL;
    uint32_t fmt = h[20] | h[21] << 8, ch = h[22] | h[23] << 8, bits = h[34] | h[35] << 8;
    uint32_t sr = h[24] | h[25] << 8 | (uint32_t)h[26] << 16 | (uint32_t)h[27] << 24;
    uint32_t bytes = h[40] | h[41] << 8 | (uint32_t)h[42] << 16 | (uint32_t)h[43] << 24;
    if (fmt != 1 || ch != 1 || bits != 16 || sr != SYN_SR || bytes % 2)
        return NULL;
    *n = bytes / 2;
    int16_t *s = malloc(bytes + 2);
    uint8_t *b = malloc(bytes + 2);
    if (!s || !b || fread(b, 1, bytes, f) != bytes || fgetc(f) != EOF) {
        free(s);
        free(b);
        return NULL;
    }
    for (size_t i = 0; i < *n; i++)
        s[i] = (int16_t)(uint16_t)(b[2 * i] | b[2 * i + 1] << 8);
    free(b);
    return s;
}

/* Reads a whole file (malloc'd) into *len, or NULL. */
static inline uint8_t *vec_slurp(FILE *f, size_t *len)
{
    size_t cap = 4096, n = 0;
    uint8_t *b = malloc(cap);
    while (b) {
        n += fread(b + n, 1, cap - n, f);
        if (n < cap)
            break;
        uint8_t *p = realloc(b, cap *= 2);
        if (!p)
            free(b);
        b = p;
    }
    *len = n;
    return b;
}

#endif
