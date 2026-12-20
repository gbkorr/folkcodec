/* SPDX-License-Identifier: MIT
 *
 * gen_vectors DIR: writes the conformance vectors (vectors.h) into DIR with
 * the current library: for every vector the stream <name>.fkc (the
 * reference encoder's stream of its excerpt of the synthetic signal, or the
 * stream writer's stream of its integer parameter set) and the reference
 * PCM <name>.wav of its full decode, and the manifest vectors.txt with the
 * header fields, the parameter digests and this machine's libm fingerprint.
 * Built with the tests, not installed; `cmake --build BUILD --target
 * fkc_vectors` runs it on libfkc/tests/vectors.
 */
#include "vectors.h"
#include "bitstream.h"
#include "param_sets.h"

static int fail(const char *what, const char *name)
{
    fprintf(stderr, "gen_vectors: %s: %s\n", name, what);
    return 1;
}

/* The stream of a parameter-made vector (malloc'd, *len bytes); its symbol
 * counts go to *st. */
static uint8_t *param_stream(const vec_def *v, size_t *len, fkc_enc_stats *st)
{
    size_t cells = (size_t)v->nframes * v->K, nn = (size_t)v->nframes * FKC_NOISE_BANDS;
    int16_t *qf = malloc(cells * 2), *qa = malloc(cells * 2), *qn = malloc(nn * 2);
    uint8_t *bn = malloc(cells), *body = NULL, *s = NULL;
    size_t blen;
    if (qf && qa && qn && bn) {
        gen_params(v->K, v->nframes, v->seed, qf, qa, bn, qn);
        fkc_stream_info h = { .version = 1, .K = (uint8_t)v->K, .slow_age = (uint8_t)v->slow_age,
                              .gain_q = (uint8_t)v->gain_q, .nframes = v->nframes };
        memset(st, 0, sizeof *st);
        if (fkc_bs_encode(qf, qa, bn, qn, &h, NULL, st, &body, &blen) == FKC_OK &&
            (s = malloc(FKC_HEADER_BYTES + blen))) {
            fkc_header_write(s, &h);
            memcpy(s + FKC_HEADER_BYTES, body, blen);
            *len = FKC_HEADER_BYTES + blen;
        }
    }
    free(qf); free(qa); free(qn); free(bn); free(body);
    return s;
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: gen_vectors DIR\n");
        return 2;
    }
    const char *dir = argv[1];
    FILE *man = vec_open(dir, VEC_MANIFEST, "", "w");
    if (!man)
        return fail("cannot write the manifest", dir);
    fprintf(man, "# fkc conformance vectors, written by gen_vectors with libfkc %s; see README.md\n",
            fkc_version());
    fprintf(man, "libm %016llx\n", (unsigned long long)vec_libm_fingerprint());
    fprintf(man, "# vector name nframes K slow_age gain_q stream_bytes params_fnv1a64 pcm_samples\n");

    for (int k = 0; k < VEC_COUNT; k++) {
        const vec_def *v = &vec_defs[k];
        uint8_t *s;
        size_t len;
        fkc_enc_stats es;
        if (v->bitrate > 0) {
            float *x = vec_input(v);
            if (!x)
                return fail("out of memory", v->name);
            fkc_enc_params p;
            fkc_enc_params_default(&p);
            p.bitrate_bps = v->bitrate;
            p.stats = &es;
            fkc_status st = fkc_encode(x, (size_t)v->length, &p, &s, &len);
            free(x);
            if (st != FKC_OK)
                return fail(fkc_strerror(st), v->name);
        } else if (!(s = param_stream(v, &len, &es))) {
            return fail("cannot write the parameter set", v->name);
        }

        fkc_decoder *d;
        if (fkc_decoder_open(s, len, &d) != FKC_OK || fkc_decoder_truncated(d))
            return fail("the stream does not decode", v->name);
        const fkc_stream_info *h = fkc_decoder_info(d);
        const int16_t *qf, *qa, *qn;
        const uint8_t *bn;
        fkc_decoder_params(d, &qf, &qa, &bn, &qn);
        uint64_t dig = vec_params_digest(qf, qa, bn, qn, h->nframes, h->K);
        size_t ns = (size_t)fkc_decoder_total_samples(d);
        int16_t *pcm = malloc((ns + 1) * sizeof *pcm);
        float fr[FKC_FRAME_SAMPLES];
        for (uint32_t f = 0; f < fkc_decoder_total_frames(d); f++) {
            if (fkc_decoder_decode_frame(d, fr) != FKC_OK)
                return fail("decode failed", v->name);
            for (int i = 0; i < FKC_FRAME_SAMPLES; i++)
                pcm[(size_t)f * FKC_FRAME_SAMPLES + i] = vec_s16(fr[i]);
        }

        FILE *f = vec_open(dir, v->name, ".fkc", "wb");
        if (!f || fwrite(s, 1, len, f) != len || fclose(f) != 0)
            return fail("cannot write the stream", v->name);
        f = vec_open(dir, v->name, ".wav", "wb");
        if (!f || !vec_write_wav(f, pcm, ns) || fclose(f) != 0)
            return fail("cannot write the PCM", v->name);
        fprintf(man, "vector %s %u %d %d %d %zu %016llx %zu\n", v->name, h->nframes, h->K,
                h->slow_age, h->gain_q, len, (unsigned long long)dig, ns);
        printf("%-18s %5zu bytes %6.0f bit/s  nframes %u K %d slow_age %d gain_q %d  births %u "
               "re-births %u noise updates %u\n", v->name, len,
               8.0 * (double)len * FKC_SAMPLE_RATE / (double)(FKC_FRAME_SAMPLES * h->nframes),
               h->nframes, h->K, h->slow_age, h->gain_q, es.births, es.rebirths,
               es.syms[FKC_ST_NOISE] / FKC_NOISE_BANDS);
        fkc_decoder_close(d);
        free(pcm);
        fkc_free(s);
    }
    if (fclose(man) != 0)
        return fail("cannot write the manifest", dir);
    return 0;
}
