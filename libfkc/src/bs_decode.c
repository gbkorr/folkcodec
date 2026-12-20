/* SPDX-License-Identifier: MIT
 *
 * Header parsing and body decoding: the normative definition of the
 * bitstream (SPEC §5.2, §5.6–§5.9). The step numbers below are those of
 * §5.7. Halvings use fkc_floordiv2 (floor division, toward -inf).
 *
 * Truncated bodies (SPEC §5.9). The symbols decoded before the first read
 * beyond the end of the input are those of the complete stream
 * (rangecoder.h); the decoder counts the leading frames whose parameters
 * are final before the first symbol decoded after such a read, and stops at
 * that symbol's frame. A frame's parameters are final when
 *  - its own symbols are decoded and, if it holds a track (step 3.3), the
 *    next frame's step 3 has filled the held value or ended the track;
 *  - for the noise, the frame updates the noise or a later update has
 *    back-filled it (step 5).
 * At the end of a complete body every frame is final.
 */
#include "bitstream.h"
#include "bs_model.h"
#include "rangecoder.h"
#include <stdlib.h>
#include <string.h>

fkc_status fkc_parse_header(const uint8_t *data, size_t len, fkc_stream_info *h)
{
    if (!data || !h)
        return FKC_E_ARG;
    if (len < FKC_HEADER_BYTES)
        return FKC_E_TRUNCATED;
    if (memcmp(data, FKC_MAGIC, 3) != 0)
        return FKC_E_FORMAT;
    if (data[3] != FKC_FORMAT_VERSION)
        return FKC_E_UNSUPPORTED;
    h->version = data[3];
    h->nframes = (uint32_t)data[4] | ((uint32_t)data[5] << 8) |
                 ((uint32_t)data[6] << 16) | ((uint32_t)data[7] << 24);
    h->K = data[8];
    h->slow_age = data[9];
    h->gain_q = data[10];
    if (h->nframes < 1 || h->nframes > FKC_MAX_FRAMES)
        return FKC_E_FORMAT;
    if (h->K < 1 || h->K > FKC_K_MAX)
        return FKC_E_FORMAT;
    if (h->gain_q > FKC_GAIN_QMAX)
        return FKC_E_FORMAT;
    return FKC_OK;
}

/* Grows the parameter arrays to hold at least row t (cap doubles, at least
 * FKC_BS_MIN_ROWS, at most nf rows). Returns 0 when out of memory; the
 * arrays reallocated so far stay valid and owned by p. */
#define FKC_BS_MIN_ROWS 256u
static int grow(fkc_bs_params *p, uint32_t t, uint32_t nf, int K)
{
    uint64_t cap = p->cap ? (uint64_t)p->cap * 2 : FKC_BS_MIN_ROWS;
    if (cap <= t)
        cap = (uint64_t)t + 1;
    if (cap > nf)
        cap = nf;
    size_t cells = (size_t)cap * (size_t)K;
    void *q;
    if (!(q = realloc(p->qf, cells * sizeof *p->qf)))
        return 0;
    p->qf = q;
    if (!(q = realloc(p->qa, cells * sizeof *p->qa)))
        return 0;
    p->qa = q;
    if (!(q = realloc(p->born, cells)))
        return 0;
    p->born = q;
    if (!(q = realloc(p->qn, (size_t)cap * FKC_N_NOISE * sizeof *p->qn)))
        return 0;
    p->qn = q;
    p->cap = (uint32_t)cap;
    return 1;
}

fkc_status fkc_bs_decode(const uint8_t *data, size_t len, const fkc_stream_info *h,
                         fkc_bs_params *p, fkc_bs_result *res)
{
    const int K = h->K;
    const int slow_age = h->slow_age;
    const uint32_t nf = h->nframes;

    bs_models *M = malloc(sizeof *M);
    bs_state S = {0};
    if (!M || !bs_state_init(&S, K)) {
        free(M);
        bs_state_free(&S);
        return FKC_E_NOMEM;
    }
    bs_models_init(M, K);
    bs_ring ring = {0};
    fkc_rc_dec dec;
    fkc_rc_dec_init(&dec, data, len, FKC_HEADER_BYTES);
    /* leading frames whose track and noise parameters are final */
    uint32_t trk_final = 0, noise_final = 0;

    fkc_status st = FKC_OK;
    uint32_t t;
    for (t = 0; t < nf; t++) {
        if (t >= p->cap && !grow(p, t, nf, K)) {
            st = FKC_E_NOMEM;
            break;
        }
        /* the arrays may have moved: rows are addressed from the bases */
        int16_t *const qf = p->qf, *const qa = p->qa, *const qn = p->qn;
        uint8_t *const born = p->born;
        int16_t *QF = qf + (size_t)t * K;
        int16_t *QA = qa + (size_t)t * K;
        uint8_t *B = born + (size_t)t * K;
        /* step 1: clear the row */
        for (int s = 0; s < K; s++) {
            QF[s] = 0;
            QA[s] = FKC_AMP_QMIN - 1;
            B[s] = 0;
        }
        /* step 2 */
        ring_age(&ring);

        /* step 3: survivors, ascending slot order */
        int32_t last_df = 0, last_da = 0;
        for (int s = 0; s < K; s++) {
            if (!S.on[s])
                continue;
            if (!fkc_rc_decode(&dec, &M->alive[agecls(S.age[s])])) {
                S.on[s] = 0;
                S.age[s] = 0;
                S.pending[s] = 0;
                ring_insert(&ring, S.qf[s], S.qa[s]);
                continue;
            }
            S.age[s]++;
            if (S.age[s] > slow_age && (t & 1) && slow_age < 255) {     /* hold */
                QF[s] = fkc_sat16(S.qf[s]);
                QA[s] = fkc_sat16(S.qa[s]);
                S.pending[s] = 1;
                continue;
            }
            int two = S.age[s] > slow_age + 1 && (t & 1) == 0 && slow_age < 255;
            int m = two ? 2 : 1;
            int first = S.age[s] == 2;
            int32_t df = fkc_rc_decode(&dec, df_model(M, two, first, S.pdf[s], last_df))
                         - m * FKC_DF_MAX;
            last_df = df;
            int32_t da = fkc_rc_decode(&dec, da_model(M, two, first, S.pda[s], last_da))
                         - m * FKC_DA_MAX;
            last_da = da;
            if (S.pending[s]) {                             /* fill the held frame */
                int16_t *QFp = qf + (size_t)(t - 1) * K;
                int16_t *QAp = qa + (size_t)(t - 1) * K;
                QFp[s] = fkc_sat16(S.qf[s] + fkc_floordiv2(df));
                QAp[s] = fkc_sat16(S.qa[s] + fkc_floordiv2(da));
                S.pending[s] = 0;
            }
            S.qf[s] += df;
            S.qa[s] += da;
            S.pdf[s] = two ? fkc_floordiv2(df) : df;
            S.pda[s] = two ? fkc_floordiv2(da) : da;
            QF[s] = fkc_sat16(S.qf[s]);
            QA[s] = fkc_sat16(S.qa[s]);
        }
        if (dec.tainted)
            break;
        trk_final = t;                          /* frame t-1's held values are settled */

        /* step 4: births into the free slots, ascending */
        int32_t nb = fkc_rc_decode(&dec, &M->nb[nbcls(S.nb_prev)]);
        S.nb_prev = nb;
        int32_t prev_c = -1;                    /* the previous fresh birth's semitone */
        for (int s = 0; s < K && nb > 0; s++) {
            if (S.on[s])
                continue;
            nb--;
            int32_t bqf, bqa;
            int r = fkc_rc_decode(&dec, &M->rebirth) - 1;
            if (r >= 0 && r < ring.count) {                 /* re-birth */
                ring_remove(&ring, r, &bqf, &bqa);
                bqa += fkc_rc_decode(&dec, &M->rbda) - FKC_DA_MAX;
            } else if (r >= 0) {
                /* an index beyond the ring (non-conforming stream, SPEC
                 * §5.7 step 4.4) */
                bqf = 0;
                bqa = FKC_AMP_QMIN;
                fkc_rc_decode(&dec, &M->rbda);
            } else {                                        /* fresh birth */
                int32_t c = fkc_rc_decode(&dec, &M->bcoarse[prev_c >= 0]);
                c = prev_c >= 0 ? fkc_imin(FKC_BIRTH_CMAX, prev_c + c) : c;
                prev_c = c;
                bqf = c * FKC_FS + fkc_rc_decode(&dec, &M->bfine);
                bqa = fkc_rc_decode(&dec, &M->bamp[c / 12]) + FKC_AMP_QMIN;
            }
            S.on[s] = 1;
            S.age[s] = 1;
            S.qf[s] = bqf;
            S.qa[s] = bqa;
            S.pdf[s] = 0;
            S.pda[s] = 0;
            S.pending[s] = 0;
            QF[s] = fkc_sat16(bqf);
            QA[s] = fkc_sat16(bqa);
            B[s] = 1;
        }
        if (dec.tainted)
            break;
        int held = 0;
        for (int s = 0; s < K; s++)
            held |= S.pending[s];
        trk_final = held ? t : t + 1;

        /* step 5: noise */
        uint32_t g = t - S.tu;
        int upd = t == 0 || g >= FKC_NOISE_IMAX ||
                  fkc_rc_decode(&dec, nupd_model(M, g));
        int16_t *QN = qn + (size_t)t * FKC_N_NOISE;
        int32_t prev = 0;
        for (int b = 0; b < FKC_N_NOISE; b++) {
            if (upd) {
                int32_t dn = fkc_rc_decode(&dec, noise_model(M, t, g, b, prev)) - FKC_DN_MAX;
                S.qn[b] += dn;
                prev = dn;
            }
            QN[b] = fkc_sat16(S.qn[b]);
            if (upd && t > 0)
                noise_backfill(qn, S.tu, t, b);
        }
        if (dec.tainted)
            break;
        if (upd) {
            S.tu = t;
            noise_final = t + 1;                /* frames tu+1 .. t-1 are back-filled */
        }
    }
    if (st != FKC_OK) {
        bs_state_free(&S);
        free(M);
        return st;
    }
    if (t == nf)                                /* the whole body: every frame is final */
        trk_final = noise_final = nf;

    res->nvalid = trk_final < noise_final ? trk_final : noise_final;
    res->end = dec.pos;
    bs_state_free(&S);
    free(M);
    return FKC_OK;
}
