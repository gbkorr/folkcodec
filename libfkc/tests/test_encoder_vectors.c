/* SPDX-License-Identifier: MIT
 *
 * Encoder regression on the shipped encoder-made vectors in DIR (argv[1]);
 * informative, pinned to the platform. The encoder's output depends on the last bits of
 * the math library's results, so it must reproduce the shipped streams byte
 * for byte only where the libm fingerprint matches the one recorded with
 * the vectors. Elsewhere the test runs tolerant checks instead: the stream
 * is a complete, decodable stream of the expected frame count, slot count
 * and slow_age, its rate is within 3 % of the target or below it, and its
 * parameters lie in the ranges of SPEC §5.1.
 */
#include "vectors.h"
#include "bitstream.h"
#include "test_util.h"

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: test_encoder_vectors VECTOR_DIR\n");
        return 2;
    }
    vec_manifest m;
    CHECK(vec_read_manifest(argv[1], &m) && m.n == VEC_COUNT);
    uint64_t fp = vec_libm_fingerprint();
    int exact = m.have_libm && m.libm == fp;
    if (!exact)
        printf("libm fingerprint %016llx differs from the vectors' %016llx: byte comparison "
               "skipped, tolerant checks only\n", (unsigned long long)fp,
               (unsigned long long)m.libm);

    for (int k = 0; k < VEC_COUNT && k < m.n; k++) {
        const vec_def *v = &vec_defs[k];
        if (v->bitrate <= 0)
            continue;                   /* parameter-made: not the encoder's */
        float *x = vec_input(v);
        CHECK(x != NULL);
        fkc_enc_params p;
        fkc_enc_params_default(&p);
        p.bitrate_bps = v->bitrate;
        uint8_t *s;
        size_t len;
        CHECK(fkc_encode(x, (size_t)v->length, &p, &s, &len) == FKC_OK);
        free(x);

        if (exact) {
            FILE *f = vec_open(argv[1], v->name, ".fkc", "rb");
            size_t rl = 0;
            uint8_t *r = f ? vec_slurp(f, &rl) : NULL;
            if (f)
                fclose(f);
            int same = r && rl == len && memcmp(r, s, len) == 0;
            if (!same)
                fprintf(stderr, "  %s: %zu bytes, the shipped stream has %zu\n", v->name, len, rl);
            CHECK(same);
            printf("  %-18s %5zu bytes, byte-identical to the shipped stream\n", v->name, len);
            free(r);
        } else {
            fkc_stream_info h;
            CHECK(fkc_parse_header(s, len, &h) == FKC_OK);
            CHECK(h.nframes == ((uint32_t)v->length / 160 + 2) / 2);
            CHECK(h.K == fkc_default_partials(v->bitrate) && h.slow_age == (v->bitrate < 5000 ? 1 : 255));
            CHECK(v->quiet ? h.gain_q > 0 : h.gain_q == m.e[k].gain_q);
            double rate = 8.0 * (double)len * SYN_SR / v->length;
            CHECK(rate <= 1.03 * v->bitrate);
            size_t cells = (size_t)h.nframes * h.K;
            int16_t *qf = malloc(cells * 2), *qa = malloc(cells * 2);
            uint8_t *bn = malloc(cells);
            int16_t *qn = malloc((size_t)h.nframes * FKC_N_NOISE * 2);
            fkc_bs_result res;
            CHECK(fkc_bs_decode(s, len, &h,
                        &(fkc_bs_params){ .qf = qf, .qa = qa, .born = bn, .qn = qn,
                                          .cap = h.nframes }, &res) == FKC_OK);
            CHECK(res.nvalid == h.nframes && res.end == len);
            int bad = 0, active = 0;
            for (size_t i = 0; i < cells; i++)
                if (qa[i] >= FKC_AMP_QMIN) {
                    bad += qa[i] > 0 || qf[i] < 0 || qf[i] > FKC_F_QMAX;
                    active++;
                }
            for (size_t i = 0; i < (size_t)h.nframes * FKC_N_NOISE; i++)
                bad += qn[i] < FKC_NOISE_QMIN || qn[i] > FKC_NOISE_QMAX;
            CHECK(bad == 0 && active > 0);
            printf("  %-18s %5zu bytes, %.0f bit/s (target %.0f): tolerant checks\n", v->name,
                   len, rate, v->bitrate);
            free(qf); free(qa); free(bn); free(qn);
        }
        fkc_free(s);
    }
    return t_done("encoder_vectors");
}
