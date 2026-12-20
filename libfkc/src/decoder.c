/* SPDX-License-Identifier: MIT
 *
 * The decoder (SPEC §6.2, §6.7, §6.8). fkc_decoder_open() decodes all frame
 * parameters (the stream has no packet boundaries and the parameters are a
 * few bytes per frame); synthesis then renders one 320-sample output frame
 * at a time: hop rows (upsample.c), the oscillator bank and the shaped noise
 * (synth.c), the 160-sample fade-in at the start, the output gain and the
 * soft limiter.
 *
 * Dequantisation (get_frame) first clamps the indices to the ranges of SPEC
 * §5.1, so that a non-conforming stream cannot make synthesis non-finite
 * (§5.9, §6.1); the stored parameters keep the decoded integers. A truncated body
 * leaves the decoder with the frames decoded before the cut (bs_decode.c).
 * The parameter arrays grow with the frames decoded (doubling), so their
 * size never depends on the header's frame count alone.
 *
 * Seeking fast-forwards the synthesis state instead of rendering:
 *  - the oscillator phases and the harmonic locking state replay hop by
 *    hop, free partials with the closed-form per-hop increment (it differs
 *    from the rendered running sum at the level of rounding);
 *  - the noise generator draws exactly 512 Gaussians per hop, so its state
 *    depends only on the hop index: it is skipped forward, with MT19937
 *    checkpoints every CKPT_WINS hops to make later seeks cheap.
 */
#include "fkc.h"
#include "fkc_internal.h"
#include "bitstream.h"
#include "quant.h"
#include "upsample.h"
#include "synth.h"
#include "harmonic.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

#define CKPT_WINS 512                  /* a checkpoint every 5.12 s */

struct fkc_decoder {
    fkc_stream_info h;                 /* nframes: the frames available */
    int truncated;                     /* the body ends before the header's nframes */
    int K;
    uint32_t nf;                       /* parameter frames */
    uint32_t nhops;                    /* hop-rate rows: (nf-1)*2 + 1 */
    uint32_t nout;                     /* 320-sample output frames: nf-1 */
    int16_t *qf, *qa, *qn;
    uint8_t *bn;

    double tab[FKC_MAX_HARM];
    double ph[FKC_MAX_HARM];
    double out_gain;                   /* undoes the encoder's level boost */
    fkc_noise_synth noise;
    uint32_t next_frame;

    /* two-entry dequantised frame cache */
    fkc_frame_params fp[2];
    uint32_t fp_idx[2];

    /* noise RNG checkpoints: state before window k*CKPT_WINS */
    fkc_mt *ckpt;
    uint32_t ckpt_count, ckpt_cap;

    fkc_coh coh;                       /* harmonic locking state */
    double noise_g;                    /* linear noise-layer gain; 1 = reference */
};

const fkc_stream_info *fkc_decoder_info(const fkc_decoder *d) { return &d->h; }
uint32_t fkc_decoder_total_frames(const fkc_decoder *d)    { return d->nout; }
uint64_t fkc_decoder_total_samples(const fkc_decoder *d)
{ return (uint64_t)d->nout * FKC_FRAME_SAMPLES; }
uint32_t fkc_decoder_tell(const fkc_decoder *d)            { return d->next_frame; }
int fkc_decoder_truncated(const fkc_decoder *d)            { return d->truncated; }

void fkc_decoder_params(const fkc_decoder *d, const int16_t **qf,
                        const int16_t **qa, const uint8_t **born,
                        const int16_t **qn)
{
    *qf = d->qf;
    *qa = d->qa;
    *born = d->bn;
    *qn = d->qn;
}

static const fkc_frame_params *get_frame(fkc_decoder *d, uint32_t t)
{
    if (t >= d->nf)
        t = d->nf - 1;
    int slot = t & 1;
    if (d->fp_idx[slot] == t)
        return &d->fp[slot];
    fkc_frame_params *fp = &d->fp[slot];
    const int16_t *QF = d->qf + (size_t)t * d->K;
    const int16_t *QA = d->qa + (size_t)t * d->K;
    const uint8_t *B = d->bn + (size_t)t * d->K;
    const int16_t *QN = d->qn + (size_t)t * FKC_N_NOISE;
    /* the clamps change nothing in a conforming stream */
    int16_t qf[FKC_K_MAX], qa[FKC_K_MAX];
    for (int s = 0; s < d->K; s++) {
        qf[s] = (int16_t)fkc_iclip(QF[s], 0, FKC_F_QMAX);
        qa[s] = (int16_t)fkc_iclip(QA[s], FKC_AMP_QMIN - 1, 0);
        int on = qa[s] > FKC_AMP_QMIN - 1;
        fp->f[s] = on ? fkc_dq_freq(qf[s]) : 0.0;
        fp->a[s] = on ? fkc_dq_amp(qa[s]) : 0.0;
        fp->born[s] = B[s];
    }
    for (int b = 0; b < FKC_N_NOISE; b++)
        fp->nlog[b] = fkc_dq_noise(fkc_iclip(QN[b], FKC_NOISE_QMIN, FKC_NOISE_QMAX));
    fp->f0 = fkc_harm_f0(qf, qa, d->K);
    d->fp_idx[slot] = t;
    return fp;
}

static void hop_row(fkc_decoder *d, uint32_t hop, fkc_hop_row *out)
{
    const fkc_frame_params *c0 = get_frame(d, hop / FKC_HOPS_PER_FRAME);
    const fkc_frame_params *c1 = get_frame(d, hop / FKC_HOPS_PER_FRAME + 1);
    fkc_upsample_tracks_row(c0, c1, hop, d->nhops - 1, d->K, out);
}

/* Record an RNG checkpoint if window win_done sits on a boundary we have not
 * stored yet, then add (or skip) that window. */
static int noise_step(fkc_decoder *d, int render)
{
    uint32_t w = d->noise.win_done;
    if (w % CKPT_WINS == 0 && w / CKPT_WINS == d->ckpt_count) {
        if (d->ckpt_count == d->ckpt_cap) {
            uint32_t cap = d->ckpt_cap ? d->ckpt_cap * 2 : 16;
            fkc_mt *p = realloc(d->ckpt, cap * sizeof *p);
            if (!p)
                return 0;               /* checkpoints are an optimisation only */
            d->ckpt = p;
            d->ckpt_cap = cap;
        }
        d->ckpt[d->ckpt_count++] = d->noise.rng;
    }
    if (render) {
        const fkc_frame_params *c0 = get_frame(d, w / FKC_HOPS_PER_FRAME);
        const fkc_frame_params *c1 = get_frame(d, w / FKC_HOPS_PER_FRAME + 1);
        double nlog[FKC_N_NOISE];
        fkc_upsample_noise_row(c0, c1, w, d->nhops - 1, nlog);
        fkc_noise_add_window(&d->noise, nlog);
    } else {
        fkc_noise_skip_window(&d->noise);
    }
    return 1;
}

/* Shrinks the buffer *p to n bytes; it stays as it is if realloc fails. */
static void shrink(void **p, size_t n)
{
    void *q = realloc(*p, n);
    if (q)
        *p = q;
}

fkc_status fkc_decoder_open(const uint8_t *data, size_t len, fkc_decoder **out)
{
    if (!data || !out)
        return FKC_E_ARG;
    *out = NULL;

    fkc_stream_info h;
    fkc_status st = fkc_parse_header(data, len, &h);
    if (st != FKC_OK)
        return st;

    fkc_decoder *d = calloc(1, sizeof *d);
    if (!d)
        return FKC_E_NOMEM;
    d->h = h;
    d->K = h.K;
    d->out_gain = pow(10.0, -(double)h.gain_q / 40.0);
    d->noise_g = 1.0;
    d->fp_idx[0] = d->fp_idx[1] = UINT32_MAX;

    /* The parameter arrays grow as the body is decoded (bs_decode.c), so
     * their size follows the frames decoded, not the header's claim; they
     * are then shrunk to the frames kept. */
    fkc_bs_params p = {0};
    fkc_bs_result res;
    st = fkc_bs_decode(data, len, &h, &p, &res);
    d->qf = p.qf;
    d->qa = p.qa;
    d->bn = p.born;
    d->qn = p.qn;
    if (st != FKC_OK) {
        fkc_decoder_close(d);
        return st;
    }
    if (res.nvalid < h.nframes) {
        /* a truncated body: keep the complete frames, if there is audio */
        if (res.nvalid < 2) {
            fkc_decoder_close(d);
            return FKC_E_TRUNCATED;
        }
        d->truncated = 1;
        d->h.nframes = res.nvalid;
    }
    if (p.cap > d->h.nframes) {
        size_t cells = (size_t)d->h.nframes * d->K;
        shrink((void **)&d->qf, cells * sizeof(int16_t));
        shrink((void **)&d->qa, cells * sizeof(int16_t));
        shrink((void **)&d->bn, cells);
        shrink((void **)&d->qn, (size_t)d->h.nframes * FKC_N_NOISE * sizeof(int16_t));
    }
    d->nf = d->h.nframes;
    d->nhops = (d->nf - 1) * FKC_HOPS_PER_FRAME + 1;
    d->nout = d->nf - 1;

    if (!fkc_noise_init(&d->noise)) {
        fkc_decoder_close(d);
        return FKC_E_NOMEM;
    }
    fkc_phase_table(d->tab, FKC_MAX_HARM);
    memcpy(d->ph, d->tab, sizeof d->ph);
    d->next_frame = 0;
    fkc_coh_reset(&d->coh, d->tab);
    /* the first 256 OLA samples precede the output and are never read */
    fkc_noise_set_prefix(&d->noise, 0, FKC_NOISE_NFFT / 2);
    *out = d;
    return FKC_OK;
}

void fkc_decoder_close(fkc_decoder *d)
{
    if (!d)
        return;
    free(d->qf);
    free(d->qa);
    free(d->bn);
    free(d->qn);
    free(d->ckpt);
    fkc_noise_destroy(&d->noise);
    free(d);
}

fkc_status fkc_decoder_decode_frame(fkc_decoder *d, float out[FKC_FRAME_SAMPLES])
{
    if (!d || !out)
        return FKC_E_ARG;
    uint32_t f = d->next_frame;
    if (f >= d->nout)
        return FKC_E_RANGE;

    /* noise windows up to hop 2f+3 must be in the ring before reading */
    uint32_t need = 2 * f + 4;
    if (need > d->nhops)
        need = d->nhops;
    while (d->noise.win_done < need)
        noise_step(d, 1);
    fkc_noise_clear_prefix(&d->noise);   /* no-op except right after open/seek */

    double buf[FKC_FRAME_SAMPLES];
    memset(buf, 0, sizeof buf);
    fkc_hop_row r0, r1;
    for (int k = 0; k < 2; k++) {
        uint32_t hop = 2 * f + (uint32_t)k;
        hop_row(d, hop, &r0);
        hop_row(d, hop + 1, &r1);
        fkc_osc_hop(&r0, &r1, d->K, d->tab, d->ph, &d->coh, hop, buf + (size_t)k * FKC_HOP);
    }
    uint64_t base = (uint64_t)f * FKC_FRAME_SAMPLES;
    const double g = d->noise_g;
    for (int i = 0; i < FKC_FRAME_SAMPLES; i++) {
        double v = fkc_noise_read(&d->noise, base + i);   /* always: recycles the ring */
        if (g != 0.0)
            buf[i] += g * v;                              /* 1.0 * v is exact */
    }
    if (f == 0)
        for (int i = 0; i < FKC_HOP; i++)
            buf[i] *= (double)i / FKC_HOP;      /* click-free start */
    for (int i = 0; i < FKC_FRAME_SAMPLES; i++)
        out[i] = (float)fkc_soft_limit(buf[i] * d->out_gain);

    d->next_frame = f + 1;
    return FKC_OK;
}

fkc_status fkc_decoder_seek(fkc_decoder *d, uint32_t frame_index)
{
    if (!d)
        return FKC_E_ARG;
    if (frame_index > d->nout)
        return FKC_E_RANGE;

    /* noise: earliest window overlapping the read region is 2g-1 */
    uint32_t start_win = frame_index >= 1 ? 2 * frame_index - 1 : 0;
    fkc_noise_reset(&d->noise);
    if (d->ckpt_count) {
        uint32_t k = start_win / CKPT_WINS;
        if (k >= d->ckpt_count)
            k = d->ckpt_count - 1;
        d->noise.rng = d->ckpt[k];
        d->noise.win_done = k * CKPT_WINS;
    }
    while (d->noise.win_done < start_win)
        noise_step(d, 0);
    /* window start_win writes from coord start_win*160 but reads begin at
     * frame_index*320 + 256: the gap is written-yet-unread and must be wiped
     * before the ring wraps onto it */
    fkc_noise_set_prefix(&d->noise, (uint64_t)start_win * FKC_HOP,
                         (uint64_t)frame_index * FKC_FRAME_SAMPLES + FKC_NOISE_NFFT / 2);

    /* oscillator phases: replay the per-hop phase advance from the start */
    memcpy(d->ph, d->tab, sizeof d->ph);
    fkc_coh_reset(&d->coh, d->tab);
    fkc_hop_row r0, r1;
    for (uint32_t hop = 0; hop < 2 * frame_index; hop++) {
        hop_row(d, hop, &r0);
        hop_row(d, hop + 1, &r1);
        fkc_osc_hop(&r0, &r1, d->K, d->tab, d->ph, &d->coh, hop, NULL);
    }
    d->next_frame = frame_index;
    return FKC_OK;
}

fkc_status fkc_decoder_set_noise_gain(fkc_decoder *d, double db)
{
    if (!d || isnan(db) || db == INFINITY)
        return FKC_E_ARG;
    double g = db == 0.0 ? 1.0 : db == -INFINITY ? 0.0 : pow(10.0, db / 20.0);
    if (!isfinite(g))
        return FKC_E_ARG;
    d->noise_g = g;
    return FKC_OK;
}

fkc_status fkc_decode_all(const uint8_t *data, size_t len,
                          float **pcm_out, size_t *nsamples)
{
    if (!pcm_out || !nsamples)
        return FKC_E_ARG;
    *pcm_out = NULL;
    *nsamples = 0;

    fkc_decoder *d;
    fkc_status st = fkc_decoder_open(data, len, &d);
    if (st != FKC_OK)
        return st;
    size_t total = (size_t)fkc_decoder_total_samples(d);
    float *pcm = malloc((total ? total : 1) * sizeof(float));
    if (!pcm) {
        fkc_decoder_close(d);
        return FKC_E_NOMEM;
    }
    for (uint32_t f = 0; f < fkc_decoder_total_frames(d); f++) {
        st = fkc_decoder_decode_frame(d, pcm + (size_t)f * FKC_FRAME_SAMPLES);
        if (st != FKC_OK) {
            free(pcm);
            fkc_decoder_close(d);
            return st;
        }
    }
    fkc_decoder_close(d);
    *pcm_out = pcm;
    *nsamples = total;
    return FKC_OK;
}
