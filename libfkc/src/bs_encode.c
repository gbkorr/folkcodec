/* SPDX-License-Identifier: MIT
 *
 * Stream encoding (SPEC §7.11): the header and the body writer, which replays
 * the decoder of bs_decode.c exactly (same models, ring, holds, midpoints and
 * back-fill), plus the bit accounting for the encoder statistics.
 *
 * The writer takes the selection's tracks in caller slots and maps them
 * onto stream slots: a continuing track keeps its stream slot, a birth goes
 * where the decoder puts it (the lowest free slot). The caller's arrays are
 * overwritten with the decoder's reconstruction, still in caller slots.
 */
#include "bitstream.h"
#include "bs_model.h"
#include "bs_rdo.h"
#include "enc_config.h"
#include "rangecoder.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

void fkc_header_write(uint8_t out[FKC_HEADER_BYTES], const fkc_stream_info *h)
{
    memcpy(out, FKC_MAGIC, 3);
    out[3] = FKC_FORMAT_VERSION;
    out[4] = (uint8_t)h->nframes;
    out[5] = (uint8_t)(h->nframes >> 8);
    out[6] = (uint8_t)(h->nframes >> 16);
    out[7] = (uint8_t)(h->nframes >> 24);
    out[8] = h->K;
    out[9] = h->slow_age;
    out[10] = h->gain_q;
}

/* Re-birth matching: the most recent ring entry within ENC_REBIRTH_DF
 * frequency and FKC_DA_MAX amplitude steps, or -1. */
static int ring_find(const bs_ring *r, int32_t qf, int32_t qa)
{
    for (int i = 0; i < r->count; i++)
        if (abs(r->qf[i] - qf) <= ENC_REBIRTH_DF && abs(r->qa[i] - qa) <= FKC_DA_MAX)
            return i;
    return -1;
}

/* Encode one symbol, charging its ideal cost to a stats class. */
static void put_sym(fkc_rc_enc *e, fkc_model *m, int sym, fkc_enc_stats *st, int cls)
{
    if (st) {
        double b = log2((double)m->total / m->freq[sym]);
        st->bits[cls] += b;
        st->syms[cls]++;
    }
    fkc_rc_encode(e, m, sym);
}

/* ---- one pass of the body writer ---- */

typedef struct {
    int K, slow_age;
    uint32_t nframes;
    bs_models *M;
    bs_state S;
    bs_ring ring;
    fkc_rc_enc enc;
    fkc_enc_stats *st;                /* may be NULL */
    bs_track_rec *R;                  /* records for the trajectory choice; may be NULL */
    int32_t *stream_slot;             /* [K] caller slot -> stream slot, -1 = none */
    int32_t *caller_slot;             /* [K] stream slot -> caller slot, -1 = none */
    uint8_t *on;                      /* [K] caller slot active in this frame */
    uint8_t *cont;                    /* [K] caller slot continues its track */
    uint8_t *alive;                   /* [K] stream slot's track survives */
    int32_t *births;                  /* [K] caller slots born, in coding order */
    int32_t *slot_tid;                /* [K] with R: the track id in each stream slot */
    uint32_t next_upd;                /* the next noise update frame */
} bs_writer;

static void writer_free(bs_writer *w)
{
    bs_state_free(&w->S);
    free(w->M);
    free(w->stream_slot);
    free(w->caller_slot);
    free(w->on);
    free(w->cont);
    free(w->alive);
    free(w->births);
    free(w->slot_tid);
}

static int writer_init(bs_writer *w, const fkc_stream_info *h, fkc_enc_stats *st,
                       bs_track_rec *R)
{
    const int K = h->K;
    memset(w, 0, sizeof *w);
    w->K = K;
    w->slow_age = h->slow_age;
    w->nframes = h->nframes;
    w->st = st;
    w->R = R;
    fkc_rc_enc_init(&w->enc);
    int ok = bs_state_init(&w->S, K);
    w->M = malloc(sizeof *w->M);
    w->stream_slot = malloc((size_t)K * sizeof(int32_t));
    w->caller_slot = malloc((size_t)K * sizeof(int32_t));
    w->on = malloc((size_t)K);
    w->cont = malloc((size_t)K);
    w->alive = malloc((size_t)K);
    w->births = malloc((size_t)K * sizeof(int32_t));
    w->slot_tid = R ? malloc((size_t)K * sizeof(int32_t)) : NULL;
    if (!ok || !w->M || !w->stream_slot || !w->caller_slot || !w->on || !w->cont ||
        !w->alive || !w->births || (R && !w->slot_tid))
        return 0;
    bs_models_init(w->M, K);
    for (int i = 0; i < K; i++) {
        w->stream_slot[i] = -1;
        w->caller_slot[i] = -1;
    }
    return 1;
}

static void snap_model(uint16_t *d, const fkc_model *m)
{
    d[0] = (uint16_t)m->total;
    for (int i = 0; i < m->n; i++)
        d[1 + i] = (uint16_t)m->freq[i];
}

/* Record the frequency models a coded cell could use for each class of the
 * track's own previous delta (0, small, large), the cross-slot context fixed
 * to this pass's. */
static void record_models(bs_track_rec *R, size_t cell, bs_models *M, int two, int first,
                          int32_t last_df)
{
    if (R->npool == R->cap) {
        size_t cap = R->cap ? 2 * R->cap : 1024;
        uint16_t *p = realloc(R->pool, cap * TR_SNAP * sizeof(uint16_t));
        if (!p) {
            R->oom = 1;
            return;
        }
        R->pool = p;
        R->cap = cap;
    }
    uint16_t *d = R->pool + R->npool * TR_SNAP;
    static const int32_t pdf[3] = { 0, 1, 3 };
    for (int k = 0; k < 3; k++)
        snap_model(d + k * TR_FN, df_model(M, two, first, pdf[k], last_df));
    R->snap[cell] = (int32_t)R->npool++;
}

/* SPEC §5.7 step 3: alive flags and deltas, ascending stream slot. The
 * activity of the caller slots is taken before anything is overwritten. */
static void write_survivors(bs_writer *w, uint32_t t, int16_t *qf, int16_t *qa,
                            const uint8_t *born)
{
    const int K = w->K, slow_age = w->slow_age;
    bs_state *S = &w->S;
    bs_models *M = w->M;
    int16_t *QF = qf + (size_t)t * K;
    int16_t *QA = qa + (size_t)t * K;
    const uint8_t *B = born + (size_t)t * K;

    for (int cs = 0; cs < K; cs++) {
        w->on[cs] = QA[cs] > FKC_AMP_QMIN - 1;
        w->cont[cs] = w->on[cs] && !B[cs] && w->stream_slot[cs] >= 0;
    }
    for (int s = 0; s < K; s++)
        w->alive[s] = 0;
    for (int cs = 0; cs < K; cs++)
        if (w->stream_slot[cs] >= 0)
            w->alive[w->stream_slot[cs]] = w->cont[cs];

    int32_t last_df = 0, last_da = 0;
    for (int s = 0; s < K; s++) {
        if (!S->on[s])
            continue;
        put_sym(&w->enc, &M->alive[agecls(S->age[s])], w->alive[s], w->st, FKC_ST_ALIVE);
        if (!w->alive[s]) {
            S->on[s] = 0;
            S->age[s] = 0;
            S->pending[s] = 0;
            w->caller_slot[s] = -1;
            ring_insert(&w->ring, S->qf[s], S->qa[s]);
            continue;
        }
        int cs = w->caller_slot[s];
        S->age[s]++;
        size_t cell = (size_t)t * K + cs;
        if (w->R)
            w->R->tid[cell] = w->slot_tid[s];
        if (S->age[s] > slow_age && (t & 1) && slow_age < 255) {   /* hold */
            QF[cs] = fkc_sat16(S->qf[s]);
            QA[cs] = fkc_sat16(S->qa[s]);
            S->pending[s] = 1;
            if (w->R)
                w->R->role[cell] = TR_HELD;
            continue;
        }
        int two = S->age[s] > slow_age + 1 && (t & 1) == 0 && slow_age < 255;
        int m = two ? 2 : 1;
        int32_t da = fkc_iclip(QA[cs] - S->qa[s], -m * FKC_DA_MAX, m * FKC_DA_MAX);
        int32_t df = fkc_iclip(QF[cs] - S->qf[s], -m * FKC_DF_MAX, m * FKC_DF_MAX);
        int first = S->age[s] == 2;
        if (w->R) {
            w->R->role[cell] = two ? TR_TWO : TR_ONE;
            record_models(w->R, cell, M, two, first, last_df);
        }
        put_sym(&w->enc, df_model(M, two, first, S->pdf[s], last_df), df + m * FKC_DF_MAX,
                w->st, two ? FKC_ST_DF_SLOW : FKC_ST_DF);
        last_df = df;
        put_sym(&w->enc, da_model(M, two, first, S->pda[s], last_da), da + m * FKC_DA_MAX,
                w->st, two ? FKC_ST_DA_SLOW : FKC_ST_DA);
        last_da = da;
        if (S->pending[s]) {                                  /* fill the held frame */
            int16_t *QFp = qf + (size_t)(t - 1) * K;
            int16_t *QAp = qa + (size_t)(t - 1) * K;
            QFp[cs] = fkc_sat16(S->qf[s] + fkc_floordiv2(df));
            QAp[cs] = fkc_sat16(S->qa[s] + fkc_floordiv2(da));
            S->pending[s] = 0;
        }
        S->qf[s] += df;
        S->qa[s] += da;
        S->pdf[s] = two ? fkc_floordiv2(df) : df;
        S->pda[s] = two ? fkc_floordiv2(da) : da;
        QF[cs] = fkc_sat16(S->qf[s]);
        QA[cs] = fkc_sat16(S->qa[s]);
    }

    for (int cs = 0; cs < K; cs++)
        if (!w->cont[cs])
            w->stream_slot[cs] = -1;
}

/* SPEC §5.7 step 4: the birth count and the births. The births are the
 * active caller slots without a stream slot (ascending, at most as many as
 * free stream slots), sent in ascending frequency index (ties: caller slot)
 * so that later fresh births code small upward semitone offsets. */
static void write_births(bs_writer *w, uint32_t t, int16_t *qf, int16_t *qa)
{
    const int K = w->K;
    bs_state *S = &w->S;
    bs_models *M = w->M;
    int16_t *QF = qf + (size_t)t * K;
    int16_t *QA = qa + (size_t)t * K;

    int nfree = 0;
    for (int s = 0; s < K; s++)
        if (!S->on[s])
            nfree++;
    int nbirth = 0;
    for (int cs = 0; cs < K && nbirth < nfree; cs++)
        if (w->on[cs] && w->stream_slot[cs] < 0)
            w->births[nbirth++] = cs;
    for (int i = 1; i < nbirth; i++) {
        int32_t cs = w->births[i];
        int j = i;
        while (j > 0 && QF[w->births[j - 1]] > QF[cs]) {
            w->births[j] = w->births[j - 1];
            j--;
        }
        w->births[j] = cs;
    }
    put_sym(&w->enc, &M->nb[nbcls(S->nb_prev)], nbirth, w->st, FKC_ST_NBIRTH);
    S->nb_prev = nbirth;

    int bi = 0;
    int32_t prev_c = -1;                    /* the previous fresh birth's semitone */
    for (int s = 0; s < K && bi < nbirth; s++) {
        if (S->on[s])
            continue;
        int cs = w->births[bi++];
        int32_t bqf = QF[cs], bqa = QA[cs];
        int r = ring_find(&w->ring, bqf, bqa);
        put_sym(&w->enc, &M->rebirth, r + 1, w->st, FKC_ST_REBIRTH);
        if (w->st) {
            w->st->births++;
            w->st->rebirths += r >= 0;
        }
        if (r >= 0) {                                         /* re-birth */
            int32_t rqf, rqa;
            ring_remove(&w->ring, r, &rqf, &rqa);
            int32_t da = fkc_iclip(bqa - rqa, -FKC_DA_MAX, FKC_DA_MAX);
            put_sym(&w->enc, &M->rbda, da + FKC_DA_MAX, w->st, FKC_ST_RB_DA);
            bqf = rqf;
            bqa = rqa + da;
        } else {                                              /* fresh birth */
            int32_t c = fkc_imin(FKC_BIRTH_CMAX, bqf / FKC_FS);
            put_sym(&w->enc, &M->bcoarse[prev_c >= 0], prev_c >= 0 ? c - prev_c : c,
                    w->st, FKC_ST_B_COARSE);
            prev_c = c;
            bqf = c * FKC_FS + fkc_imin(FKC_FS - 1, bqf - c * FKC_FS);
            put_sym(&w->enc, &M->bfine, bqf - c * FKC_FS, w->st, FKC_ST_B_FINE);
            put_sym(&w->enc, &M->bamp[c / 12], bqa - FKC_AMP_QMIN, w->st, FKC_ST_B_AMP);
        }
        QF[cs] = fkc_sat16(bqf);
        QA[cs] = fkc_sat16(bqa);
        S->on[s] = 1;
        S->age[s] = 1;
        S->qf[s] = bqf;
        S->qa[s] = bqa;
        S->pdf[s] = 0;
        S->pda[s] = 0;
        S->pending[s] = 0;
        w->stream_slot[cs] = s;
        w->caller_slot[s] = cs;
        if (w->R) {
            size_t cell = (size_t)t * K + cs;
            w->R->role[cell] = r >= 0 ? TR_REBIRTH : TR_BIRTH;
            w->R->tid[cell] = w->slot_tid[s] = w->R->ntid++;
        }
    }
}

/* SPEC §5.7 step 5: the update flag and the noise deltas. */
static void write_noise(bs_writer *w, uint32_t t, int16_t *qn)
{
    bs_state *S = &w->S;
    uint32_t g = t - S->tu;
    int upd = t == w->next_upd;
    if (t > 0 && g < FKC_NOISE_IMAX)
        put_sym(&w->enc, nupd_model(w->M, g), upd, w->st, FKC_ST_NUPD);
    else
        upd = 1;
    int16_t *QN = qn + (size_t)t * FKC_N_NOISE;
    int32_t prev = 0;
    for (int b = 0; b < FKC_N_NOISE; b++) {
        if (upd) {
            int32_t dn = fkc_iclip(QN[b] - S->qn[b], -FKC_DN_MAX, FKC_DN_MAX);
            put_sym(&w->enc, noise_model(w->M, t, g, b, prev), dn + FKC_DN_MAX, w->st,
                    FKC_ST_NOISE);
            S->qn[b] += dn;
            prev = dn;
        }
        QN[b] = fkc_sat16(S->qn[b]);
        if (upd && t > 0)
            noise_backfill(qn, S->tu, t, b);
    }
    if (upd) {
        S->tu = t;
        w->next_upd = fkc_bs_noise_next_update(qn, S->qn, t, w->nframes);
    }
}

/* One pass: write the body for the caller-slot parameters (overwritten with
 * the reconstruction); R (may be NULL) receives the records for the
 * trajectory choice. */
static fkc_status write_body(int16_t *qf, int16_t *qa, const uint8_t *born, int16_t *qn,
                             const fkc_stream_info *h, fkc_enc_stats *st, bs_track_rec *R,
                             uint8_t **out, size_t *outlen)
{
    bs_writer w;
    fkc_status ret = FKC_OK;
    if (!writer_init(&w, h, st, R)) {
        ret = FKC_E_NOMEM;
        goto done;
    }
    for (uint32_t t = 0; t < w.nframes; t++) {
        ring_age(&w.ring);
        write_survivors(&w, t, qf, qa, born);
        write_births(&w, t, qf, qa);
        write_noise(&w, t, qn);
    }
    *out = fkc_rc_enc_finish(&w.enc, outlen);
    if (!*out)
        ret = FKC_E_NOMEM;
    w.enc.out = NULL;

done:
    if (ret != FKC_OK)
        fkc_rc_enc_abort(&w.enc);
    writer_free(&w);
    if (R && R->oom && ret == FKC_OK)
        ret = FKC_E_NOMEM;
    return ret;
}

/* ---- the passes ---- */

/* Pass 0 writes the rounded values and records the tracks; each further
 * pass chooses the frequencies against the previous pass's model state and
 * writes again; the last one is the output. */
static fkc_status write_with_freq_choice(int16_t *qf, int16_t *qa, const uint8_t *born,
                                         int16_t *qn, const fkc_stream_info *h, const float *tf,
                                         fkc_enc_stats *st, uint8_t **out, size_t *outlen)
{
    const size_t n = (size_t)h->nframes * h->K, nn = (size_t)h->nframes * FKC_N_NOISE;
    /* o*: the input; w*: a pass's working copy; f0: pass 0's reconstruction;
     * bf: the previous pass's (born is never written) */
    int16_t *of = malloc(n * sizeof(int16_t)), *oa = malloc(n * sizeof(int16_t));
    int16_t *f0 = malloc(n * sizeof(int16_t));
    int16_t *wf = malloc(n * sizeof(int16_t)), *wa = malloc(n * sizeof(int16_t));
    int16_t *on = malloc(nn * sizeof(int16_t)), *wn = malloc(nn * sizeof(int16_t));
    int16_t *bf = malloc(n * sizeof(int16_t));
    bs_track_rec R = {0};
    fkc_status ret = FKC_E_NOMEM;
    if (!of || !oa || !f0 || !wf || !wa || !on || !wn || !bf)
        goto done;
    memcpy(of, qf, n * sizeof(int16_t));
    memcpy(oa, qa, n * sizeof(int16_t));
    memcpy(on, qn, nn * sizeof(int16_t));
    for (int it = 0; it <= ENC_TR_PASSES; it++) {
        int last = it == ENC_TR_PASSES;
        int16_t *xf = last ? qf : wf, *xa = last ? qa : wa, *xn = last ? qn : wn;
        if (it > 0)
            memcpy(bf, wf, n * sizeof(int16_t));
        memcpy(xf, of, n * sizeof(int16_t));
        memcpy(xa, oa, n * sizeof(int16_t));
        memcpy(xn, on, nn * sizeof(int16_t));
        if (it > 0 && !fkc_bs_choose_freqs(&R, bf, f0, tf, xf, h->nframes, h->K))
            goto done;
        fkc_bs_track_rec_free(&R);
        if (last) {
            ret = write_body(xf, xa, born, xn, h, st, NULL, out, outlen);
            break;
        }
        if (!fkc_bs_track_rec_init(&R, n))
            goto done;
        uint8_t *tmp = NULL;
        size_t tl = 0;
        ret = write_body(xf, xa, born, xn, h, NULL, &R, &tmp, &tl);
        free(tmp);
        if (ret != FKC_OK)
            goto done;
        ret = FKC_E_NOMEM;
        if (it == 0)
            memcpy(f0, xf, n * sizeof(int16_t));
    }
done:
    fkc_bs_track_rec_free(&R);
    free(of); free(oa); free(f0); free(wf); free(wa); free(on); free(wn);
    free(bf);
    return ret;
}

fkc_status fkc_bs_encode(int16_t *qf, int16_t *qa, const uint8_t *born, int16_t *qn,
                         const fkc_stream_info *h, const fkc_bs_tune *tune,
                         fkc_enc_stats *st, uint8_t **out, size_t *outlen)
{
    if (!qf || !qa || !born || !qn || !h || !out || !outlen)
        return FKC_E_ARG;
    if (h->K < 1 || h->K > FKC_K_MAX)
        return FKC_E_ARG;
    if (tune && tune->tf)
        return write_with_freq_choice(qf, qa, born, qn, h, tune->tf, st, out, outlen);
    return write_body(qf, qa, born, qn, h, st, NULL, out, outlen);
}
