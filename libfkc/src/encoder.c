/* SPDX-License-Identifier: MIT
 *
 * The encoder pipeline and its rate control (SPEC §7.1, §7.12).
 *
 * Computed once per file:
 *   30 Hz high-pass and level normalisation      preproc.c
 *   onsets, analysis with window switching       onset.c, analysis.c
 *   candidate scores and the comb (pitch track), select.c, analysis.c
 *     the de-chirped analysis on the comb
 *   the proto-tracks (linking)                    select.c
 *   frame input powers and the noise ceiling      enc_noise.c
 * Per rate-control probe at depth D:
 *   whole-track selection                         select.c
 *   noise measurement and level policy            enc_noise.c
 *   the tracks the tilt makes inaudible refused,  encoder.c
 *     selection and noise measurement again
 *   amplitude median, high-frequency tilt,        select.c, encoder.c,
 *     quantisation                                quant.c
 *   bitstream writing                             bs_encode.c
 *
 * Rate control bisects the one depth D of the file until the stream is
 * within ENC_RATE_TOL of the target; the probe closest to the target is the
 * output. The noise bands are measured with the activity before the
 * amplitude median, so the median cannot move the noise mask.
 */
#include "fkc.h"
#include "fkc_internal.h"
#include "enc_config.h"
#include "preproc.h"
#include "onset.h"
#include "analysis.h"
#include "select.h"
#include "enc_noise.h"
#include "quant.h"
#include "bitstream.h"
#include "threadpool.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* The stream holds (n / FKC_HOP + 2) / 2 frames for n input samples (SPEC
 * §7.1): FKC_MAX_INPUT_SAMPLES is the longest input within FKC_MAX_FRAMES. */
#define ENC_STREAM_FRAMES(n) (((n) / FKC_HOP + 2) / 2)
_Static_assert(ENC_STREAM_FRAMES(FKC_MAX_INPUT_SAMPLES) == FKC_MAX_FRAMES &&
               ENC_STREAM_FRAMES(FKC_MAX_INPUT_SAMPLES + 1) > FKC_MAX_FRAMES,
               "FKC_MAX_INPUT_SAMPLES");

/* Tracks update every other frame (slow_age 1) below 5 kbit/s, every frame
 * from there (255: single-frame updates for every track). */
static int slow_age_for(double kbps)
{
    return kbps < ENC_SLOW_KBPS ? 1 : 255;
}

/* Everything that does not depend on the depth D. */
typedef struct {
    uint32_t nf;
    int K, gain_q, slow_age;
    uint8_t *onf;                      /* [nf] onset frames: the first frame after an onset */
    fkc_analysis an;
    fkc_cand_scores sc;
    double *frame_pow;                 /* [nf] frame input power */
    fkc_noise_file noise;
    fkc_proto proto;
} enc_file;

/* Scratch of one probe, reused by every probe. */
typedef struct {
    double *F, *A;                     /* [nf * K] selected tracks */
    uint8_t *B;
    int16_t *qf, *qa, *qn;             /* quantised parameters */
    double *nlog;                      /* [nf * FKC_N_NOISE] measured band levels */
    float *tf;                         /* [nf * K] unquantised frequencies */
    uint8_t *ncut;                     /* [nf] bands the cap lowered by > 1 dB */
    double *A2;                        /* [nf * K] scratch of the first selection */
    uint8_t *skip;                     /* [proto ntr] tracks the tilt makes inaudible */
} enc_probe;

static fkc_status analyse_file(enc_file *f, const float *x, size_t n, fkc_pool *pool)
{
    uint32_t *onset_pos = malloc(fkc_onset_capacity(n) * sizeof *onset_pos);
    size_t n_onset = 0;
    int ok = onset_pos && fkc_detect_onsets(x, n, onset_pos, &n_onset);
    if (ok && !fkc_analysis_run(&f->an, x, n, pool, onset_pos, n_onset))
        ok = 0;
    const uint32_t nf = ok ? f->an.nf : 0;
    if (ok && !(f->onf = calloc(nf ? nf : 1, 1)))
        ok = 0;
    if (!ok) {
        free(onset_pos);
        return FKC_E_NOMEM;
    }
    /* frame t = ceil(o / 320) is the first whose window lies after onset o */
    for (size_t i = 0; i < n_onset; i++) {
        uint32_t t = (onset_pos[i] + FKC_FRAME_SAMPLES - 1) / FKC_FRAME_SAMPLES;
        if (t >= 1 && t < nf)
            f->onf[t] = 1;
    }
    free(onset_pos);
    f->nf = nf;
    f->frame_pow = malloc((size_t)nf * sizeof(double));
    if (!f->frame_pow)
        return FKC_E_NOMEM;
    for (uint32_t t = 0; t < nf; t++)
        f->frame_pow[t] = fkc_frame_power(f->an.power + (size_t)t * ENC_NBINS);
    f->noise.an = &f->an;
    f->noise.frame_pow = f->frame_pow;
    if (!fkc_noise_ceiling(f->frame_pow, nf, &f->noise.ceiling) ||
        !fkc_score_candidates(&f->sc, &f->an))
        return FKC_E_NOMEM;
    /* de-chirped candidates on the comb's teeth, then the scores and the
     * comb again on the new candidates */
    if (!fkc_analysis_chirp(&f->an, x, n, f->sc.f0))
        return FKC_E_NOMEM;
    fkc_cand_scores_free(&f->sc);
    if (!fkc_score_candidates(&f->sc, &f->an))
        return FKC_E_NOMEM;
    return FKC_OK;
}

static void free_file(enc_file *f)
{
    fkc_proto_free(&f->proto);
    fkc_cand_scores_free(&f->sc);
    fkc_analysis_free(&f->an);
    free(f->frame_pow);
    free(f->onf);
}

static int alloc_probe(enc_probe *p, uint32_t nf, int K)
{
    const size_t cells = (size_t)nf * K, nb = (size_t)nf * FKC_N_NOISE;
    p->F = malloc(cells * sizeof(double));
    p->A = malloc(cells * sizeof(double));
    p->B = malloc(cells);
    p->qf = malloc(cells * sizeof(int16_t));
    p->qa = malloc(cells * sizeof(int16_t));
    p->tf = malloc(cells * sizeof(float));
    p->qn = malloc(nb * sizeof(int16_t));
    p->nlog = malloc(nb * sizeof(double));
    p->ncut = malloc(nf);
    p->A2 = malloc(cells * sizeof(double));
    return p->F && p->A && p->B && p->qf && p->qa && p->tf && p->qn && p->nlog &&
           p->ncut && p->A2;
}

static void free_probe(enc_probe *p)
{
    free(p->F); free(p->A); free(p->B);
    free(p->qf); free(p->qa); free(p->tf);
    free(p->qn); free(p->nlog);
    free(p->ncut);
    free(p->A2); free(p->skip);
}

typedef struct {
    enc_probe *p;
    int K;
} quant_ctx;

static void quant_tracks(void *vctx, size_t begin, size_t end, int tid)
{
    (void)tid;
    const quant_ctx *c = vctx;
    enc_probe *p = c->p;
    for (size_t t = begin; t < end; t++)
        for (int s = 0; s < c->K; s++) {
            size_t i = t * c->K + s;
            if (p->A[i] > 0.0) {
                p->qf[i] = (int16_t)fkc_q_freq(p->F[i]);
                p->qa[i] = (int16_t)fkc_q_amp(p->A[i]);
            } else {
                p->qf[i] = 0;
                p->qa[i] = FKC_AMP_QMIN - 1;
            }
        }
}

/* A track cell's unquantised frequency in index steps (the value fkc_q_freq
 * rounds), as the float the trajectory choice sees. */
static float track_vf(double f)
{
    return (float)(FKC_F_STEPS_PER_OCT * log2(fmax(f, 1e-3) / FKC_F_REF));
}

static void fill_stats(fkc_enc_stats *st, const enc_file *f,
                       const enc_probe *p, double D)
{
    const uint32_t nf = f->nf;
    const int K = f->K;
    const fkc_select_stats *link = &f->proto.st;
    memset(st, 0, sizeof *st);
    for (uint32_t t = 0; t < nf; t++)
        st->ncap_bands += p->ncut[t];
    memcpy(st->deaths, link->deaths, sizeof link->deaths);
    for (uint32_t t = 0; t < nf; t++)
        for (int s = 0; s < K; s++) {
            size_t i = (size_t)t * K + s;
            if (p->A[i] > 0.0) {
                st->track_frames++;
                st->tracks += p->B[i] || t == 0 || p->A[i - K] <= 0.0;
            }
        }
    st->K = K;
    st->depth_db = D;
    st->slow_age = f->slow_age;
}

/* ---- high-frequency tilt (SPEC §7.8, §7.10) ---- */

/* The amplitude factor of a partial at f Hz: ENC_HF_TILT_DB per octave
 * above ENC_HF_CORNER_HZ. */
static double hf_gain(double f)
{
    if (f <= ENC_HF_CORNER_HZ)
        return 1.0;
    return pow(f / ENC_HF_CORNER_HZ, -ENC_HF_TILT_DB / (20.0 * log10(2.0)));
}

/* Refuse (skip[i] = 1) every proto-track the probe at depth D could keep
 * whose power after the tilt stays more than -ENC_HF_AUDIBLE_DB dB under the
 * coded noise power in one ERB around it in every frame of its life. A
 * partial of amplitude a is 3 a^2 / 2 in the power rows' units, and the coded
 * noise (qn) is their density per bin. Returns the number refused. */
static uint32_t hf_inaudible(const fkc_proto *P, const int16_t *qn, double D, uint8_t *skip)
{
    const int PK = P->K;
    const double thr = pow(10.0, ENC_HF_AUDIBLE_DB / 10.0);
    uint32_t n = 0;
    for (uint32_t i = 0; i < P->ntr; i++) {
        skip[i] = 0;
        if (!(P->imp[i] >= -D))
            continue;
        int audible = 0;
        for (uint32_t t = P->t0[i]; t < P->t1[i] && !audible; t++) {
            const size_t c = (size_t)t * PK + P->slot[i];
            const double fr = P->F[c], a = P->A[c] * hf_gain(fr);
            int b = 0;
            while (b < FKC_N_NOISE - 1 && fr >= FKC_NOISE_EDGES[b + 1])
                b++;
            const double dens = exp(qn[(size_t)t * FKC_N_NOISE + b] * FKC_NOISE_STEP_DB * M_LN10 / 10.0);
            const double erb = 24.7 * (4.37 * fr / 1000.0 + 1.0);
            audible = 1.5 * a * a >= thr * dens * erb / ENC_BIN_HZ;
        }
        if (!audible) {
            skip[i] = 1;
            n++;
        }
    }
    return n;
}

/* The tilt on the selected amplitudes. */
static void hf_tilt(const double *F, double *A, size_t cells)
{
    for (size_t i = 0; i < cells; i++)
        if (A[i] > 0.0)
            A[i] *= hf_gain(F[i]);
}

/* One rate-control probe at depth D: the whole stream in *out. */
static fkc_status encode_once(const enc_file *f, enc_probe *p, fkc_pool *pool, double D,
                              fkc_enc_stats *st, uint8_t **out, size_t *outlen)
{
    const uint32_t nf = f->nf;
    const int K = f->K;
    if (!fkc_proto_select(&f->proto, D, K, NULL, p->F, p->A, p->B))
        return FKC_E_NOMEM;
    /* the coded noise of this selection decides which tracks the tilt makes
     * inaudible; select again without them (the measurement scales A, so it
     * runs on a copy) */
    memcpy(p->A2, p->A, (size_t)nf * K * sizeof(double));
    fkc_noise_measure(&f->noise, pool, p->F, p->A2, K, p->nlog, p->ncut);
    fkc_noise_targets(p->nlog, nf, f->onf, p->qn);
    if (hf_inaudible(&f->proto, p->qn, D, p->skip) &&
        !fkc_proto_select(&f->proto, D, K, p->skip, p->F, p->A, p->B))
        return FKC_E_NOMEM;

    fkc_noise_measure(&f->noise, pool, p->F, p->A, K, p->nlog, p->ncut);
    fkc_noise_targets(p->nlog, nf, f->onf, p->qn);

    if (!fkc_amp_median(p->A, p->B, f->onf, nf, K))
        return FKC_E_NOMEM;
    hf_tilt(p->F, p->A, (size_t)nf * K);
    quant_ctx qc = { .p = p, .K = K };
    fkc_pool_for(pool, nf, 16, quant_tracks, &qc);

    if (st)
        fill_stats(st, f, p, D);
    fkc_stream_info h = {
        .version = FKC_FORMAT_VERSION,
        .K = (uint8_t)K,
        .slow_age = (uint8_t)f->slow_age,
        .gain_q = (uint8_t)f->gain_q,
        .nframes = nf,
    };
    for (size_t i = 0; i < (size_t)nf * K; i++)
        p->tf[i] = p->A[i] > 0.0 ? track_vf(p->F[i]) : 0.0f;
    fkc_bs_tune tune = { .tf = p->tf };
    uint8_t *body;
    size_t body_len;
    fkc_status rs = fkc_bs_encode(p->qf, p->qa, p->B, p->qn, &h, &tune, st, &body, &body_len);
    if (rs != FKC_OK)
        return rs;

    uint8_t *buf = malloc(FKC_HEADER_BYTES + body_len);
    if (!buf) {
        free(body);
        return FKC_E_NOMEM;
    }
    fkc_header_write(buf, &h);
    memcpy(buf + FKC_HEADER_BYTES, body, body_len);
    free(body);
    *out = buf;
    *outlen = FKC_HEADER_BYTES + body_len;
    return FKC_OK;
}

/* Rate control: bisect the depth D for the target (see the file comment);
 * the rate grows with D. Leaves the best probe (the one closest to the
 * target) in *out and, with best_st, its accounting in *best_st. */
static fkc_status rate_control(const enc_file *f, enc_probe *p, fkc_pool *pool,
                               double bitrate_bps, size_t n, fkc_enc_stats *best_st,
                               uint8_t **out, size_t *outlen)
{
    const double kbps = bitrate_bps / 1000.0;
    fkc_enc_stats cur;
    double D = ENC_DEPTH_START, lo = ENC_DEPTH_LO, hi = ENC_DEPTH_HI;
    double secs = (double)n / FKC_SR;
    uint8_t *best = NULL;
    size_t best_len = 0;
    double best_err = 0.0;
    fkc_status st = FKC_OK;

    int it;
    for (it = 0; it < ENC_RATE_ITERS; it++) {
        uint8_t *data;
        size_t len;
        st = encode_once(f, p, pool, D, best_st ? &cur : NULL, &data, &len);
        if (st != FKC_OK)
            break;
        double rate = 8.0 * (double)len / secs / 1000.0;   /* the whole stream */
        double err = fabs(rate - kbps);
        if (!best || err < best_err) {
            free(best);
            best = data;
            best_len = len;
            best_err = err;
            if (best_st)
                *best_st = cur;
        } else {
            free(data);
        }
        if (err <= ENC_RATE_TOL * kbps)
            break;
        if (rate > kbps)
            hi = D;
        else
            lo = D;
        if (hi - lo < ENC_DEPTH_EPS)            /* D at a bracket end: the rate's floor or ceiling */
            break;
        D = 0.5 * (lo + hi);
    }
    if (best_st)
        best_st->probes = it < ENC_RATE_ITERS ? it + 1 : ENC_RATE_ITERS;
    if (st == FKC_OK && best) {
        *out = best;
        *outlen = best_len;
        return FKC_OK;
    }
    free(best);
    return st != FKC_OK ? st : FKC_E_NOMEM;
}

fkc_status fkc_encode(const float *pcm, size_t n, const fkc_enc_params *params,
                      uint8_t **out, size_t *outlen)
{
    if (!pcm || !out || !outlen || n < FKC_MIN_INPUT_SAMPLES || n > FKC_MAX_INPUT_SAMPLES)
        return FKC_E_ARG;
    fkc_enc_params p;
    if (params)
        p = *params;
    else
        fkc_enc_params_default(&p);
    if (!(p.bitrate_bps >= FKC_BITRATE_MIN && p.bitrate_bps <= FKC_BITRATE_MAX))
        return FKC_E_ARG;
    if (p.max_partials <= 0)
        p.max_partials = fkc_default_partials(p.bitrate_bps);
    if (p.max_partials > FKC_K_MAX)
        return FKC_E_ARG;
    /* a parameter of a later version: refuse it rather than ignore it */
    for (size_t i = 0; i < sizeof p.reserved / sizeof p.reserved[0]; i++)
        if (p.reserved[i] != 0)
            return FKC_E_ARG;
    for (size_t i = 0; i < n; i++)
        if (!isfinite(pcm[i]))
            return FKC_E_ARG;

    enc_file f = {0};
    enc_probe pr = {0};
    fkc_pool *pool = NULL;
    fkc_status st;
    f.K = p.max_partials;
    /* the front end works on a copy, in float32, which everything below sees */
    float *x = malloc(n * sizeof(float));
    if (!x)
        return FKC_E_NOMEM;
    st = fkc_highpass30(pcm, n, x);
    if (st != FKC_OK)
        goto done;
    f.gain_q = fkc_level_boost(x, n);
    f.slow_age = slow_age_for(p.bitrate_bps / 1000.0);

    pool = fkc_pool_new(p.nthreads);   /* NULL: serial */
    st = analyse_file(&f, x, n, pool);
    if (st != FKC_OK)
        goto done;
    st = FKC_E_NOMEM;
    if (!alloc_probe(&pr, f.nf, f.K) || !fkc_proto_build(&f.proto, &f.sc, f.onf) ||
        !(pr.skip = malloc(f.proto.ntr ? f.proto.ntr : 1)))
        goto done;
    {
        fkc_enc_stats best_st;
        st = rate_control(&f, &pr, pool, p.bitrate_bps, n, p.stats ? &best_st : NULL, out, outlen);
        if (st == FKC_OK && p.stats)
            *p.stats = best_st;
    }

done:
    free_probe(&pr);
    free_file(&f);
    fkc_pool_free(pool);
    free(x);
    return st;
}
