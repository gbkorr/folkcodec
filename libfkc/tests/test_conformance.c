/* SPDX-License-Identifier: MIT
 *
 * Conformance (SPEC §5.10, §6.9) on the shipped vectors in DIR (argv[1]), the
 * cross-platform test: every vector of the manifest is a conforming stream
 * (header as listed, the body read to its last byte and no further, the
 * parameters in the ranges of §5.1); its decoded parameters match the
 * digest exactly; it decodes to 320 (nframes - 1) samples, each within
 * 2^-13 of the reference PCM plus the half step of its 16-bit storage. The
 * vector set itself is self-consistent: the manifest lists the vectors of
 * vectors.h, each with both files, and the directory holds nothing else.
 */
#include "vectors.h"
#include "bitstream.h"
#include "test_util.h"
#if defined(__unix__) || defined(__APPLE__)
#include <dirent.h>
#endif

#define TOL (1.0 / 8192.0 + 0.5 / 32767.0)

static void check_vector(const char *dir, const vec_entry *e)
{
    FILE *f = vec_open(dir, e->name, ".fkc", "rb");
    CHECK(f != NULL);
    if (!f)
        return;
    size_t len;
    uint8_t *s = vec_slurp(f, &len);
    fclose(f);
    f = vec_open(dir, e->name, ".wav", "rb");
    CHECK(f != NULL);
    size_t nref = 0;
    int16_t *ref = f ? vec_read_wav(f, &nref) : NULL;
    if (f)
        fclose(f);
    CHECK(s != NULL && ref != NULL && len == e->bytes && nref == e->samples);

    /* the header and the body */
    fkc_stream_info h;
    CHECK(fkc_parse_header(s, len, &h) == FKC_OK);
    CHECK(h.nframes == e->nframes && h.K == e->K && h.slow_age == e->slow_age &&
          h.gain_q == e->gain_q);
    size_t cells = (size_t)h.nframes * h.K;
    int16_t *qf = malloc(cells * 2), *qa = malloc(cells * 2);
    uint8_t *bn = malloc(cells);
    int16_t *qn = malloc((size_t)h.nframes * FKC_N_NOISE * 2);
    fkc_bs_result res;
    CHECK(fkc_bs_decode(s, len, &h,
                        &(fkc_bs_params){ .qf = qf, .qa = qa, .born = bn, .qn = qn,
                                          .cap = h.nframes }, &res) == FKC_OK);
    CHECK(res.nvalid == h.nframes && res.end == len);
    int range = 0;
    for (size_t i = 0; i < cells; i++)
        if (qa[i] >= FKC_AMP_QMIN)
            range += qa[i] > 0 || qf[i] < 0 || qf[i] > FKC_F_QMAX;
        else
            range += qa[i] != FKC_AMP_QMIN - 1 || qf[i] != 0 || bn[i];
    for (size_t i = 0; i < (size_t)h.nframes * FKC_N_NOISE; i++)
        range += qn[i] < FKC_NOISE_QMIN || qn[i] > FKC_NOISE_QMAX;
    CHECK(range == 0);

    /* parameter conformance */
    fkc_decoder *d;
    CHECK(fkc_decoder_open(s, len, &d) == FKC_OK);
    CHECK(!fkc_decoder_truncated(d));
    const int16_t *pf, *pa, *pn;
    const uint8_t *pb;
    fkc_decoder_params(d, &pf, &pa, &pb, &pn);
    uint64_t dig = vec_params_digest(pf, pa, pb, pn, h.nframes, h.K);
    if (dig != e->digest)
        fprintf(stderr, "  %s: parameter digest %016llx, expected %016llx\n", e->name,
                (unsigned long long)dig, (unsigned long long)e->digest);
    CHECK(dig == e->digest);
    CHECK(vec_params_digest(qf, qa, bn, qn, h.nframes, h.K) == dig);

    /* output conformance */
    uint64_t ns = fkc_decoder_total_samples(d);
    CHECK(ns == (uint64_t)FKC_FRAME_SAMPLES * (h.nframes - 1) && ns == nref);
    double maxd = 0.0;
    float fr[FKC_FRAME_SAMPLES];
    for (uint32_t t = 0; ref && ns == nref && t < fkc_decoder_total_frames(d); t++) {
        CHECK(fkc_decoder_decode_frame(d, fr) == FKC_OK);
        for (int i = 0; i < FKC_FRAME_SAMPLES; i++) {
            double dd = fabs((double)fr[i] - ref[(size_t)t * FKC_FRAME_SAMPLES + i] / 32767.0);
            if (!(dd <= maxd))
                maxd = isnan(dd) ? INFINITY : dd;
        }
    }
    CHECK(maxd <= TOL);
    printf("  %-18s %5zu bytes, %u frames: parameters exact, max |pcm - ref| %.2e\n", e->name,
           len, h.nframes, maxd);
    fkc_decoder_close(d);
    free(qf); free(qa); free(bn); free(qn);
    free(ref);
    free(s);
}

/* Every file of DIR is README.md, the manifest or a vector's. */
static void check_dir(const char *dir, const vec_manifest *m)
{
#if defined(__unix__) || defined(__APPLE__)
    DIR *dp = opendir(dir);
    CHECK(dp != NULL);
    struct dirent *de;
    while (dp && (de = readdir(dp))) {
        const char *n = de->d_name;
        if (n[0] == '.' || !strcmp(n, "README.md") || !strcmp(n, VEC_MANIFEST))
            continue;
        int known = 0;
        for (int i = 0; i < m->n; i++) {
            size_t l = strlen(m->e[i].name);
            known |= !strncmp(n, m->e[i].name, l) &&
                     (!strcmp(n + l, ".fkc") || !strcmp(n + l, ".wav"));
        }
        if (!known)
            fprintf(stderr, "  %s/%s is not a vector file\n", dir, n);
        CHECK(known);
    }
    if (dp)
        closedir(dp);
#else
    (void)dir;
    (void)m;
#endif
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: test_conformance VECTOR_DIR\n");
        return 2;
    }
    vec_manifest m;
    CHECK(vec_read_manifest(argv[1], &m));
    CHECK(m.n == VEC_COUNT);
    for (int i = 0; i < m.n && i < VEC_COUNT; i++)
        CHECK(strcmp(m.e[i].name, vec_defs[i].name) == 0);
    check_dir(argv[1], &m);
    for (int i = 0; i < m.n; i++)
        check_vector(argv[1], &m.e[i]);
    return t_done("conformance");
}
