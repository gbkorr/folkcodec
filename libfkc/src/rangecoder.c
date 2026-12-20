/* SPDX-License-Identifier: MIT
 *
 * The range coder (SPEC §5.3, §5.4). Details the format depends on:
 *  - the normalisation test uses `low + range` exactly (up to 33 bits), so
 *    it runs in 64-bit arithmetic: a carry out of bit 31 counts as a
 *    difference in the top byte;
 *  - `code - low` is modular 32-bit subtraction;
 *  - the range fix-up (range = (2^32 - low) mod 2^16) applies only when the
 *    top bytes differ and range < 2^16, and then a byte is always shifted;
 *  - the model is updated after the normalisation;
 *  - the encoder ends with the 4 bytes of `low`, most significant first,
 *    without a final normalisation.
 */
#include "rangecoder.h"
#include <stdlib.h>
#include <string.h>

#define RC_TOP  (1u << 24)
#define RC_BOT  (1u << 16)

void fkc_model_init(fkc_model *m, int n)
{
    m->n = (uint16_t)n;
    m->total = (uint32_t)n;
    for (int i = 0; i < n; i++)
        m->freq[i] = 1;
}

/* Increment by 32; when the total exceeds 8192 every count becomes
 * (c + 1) >> 1 and the total is summed again. */
static void model_update(fkc_model *m, int s)
{
    m->freq[s] += 32;
    m->total += 32;
    if (m->total > 8192) {
        uint32_t tot = 0;
        for (int i = 0; i < m->n; i++) {
            m->freq[i] = (m->freq[i] + 1) >> 1;
            tot += m->freq[i];
        }
        m->total = tot;
    }
}

/* ---- encoder ---- */

void fkc_rc_enc_init(fkc_rc_enc *e)
{
    e->low = 0;
    e->rng = 0xFFFFFFFFu;
    e->out = NULL;
    e->len = e->cap = 0;
    e->oom = 0;
}

static void enc_put(fkc_rc_enc *e, uint8_t b)
{
    if (e->len == e->cap) {
        size_t cap = e->cap ? e->cap * 2 : 4096;
        uint8_t *p = realloc(e->out, cap);
        if (!p) { e->oom = 1; return; }
        e->out = p;
        e->cap = cap;
    }
    e->out[e->len++] = b;
}

static void enc_normalize(fkc_rc_enc *e)
{
    for (;;) {
        if ((((uint64_t)e->low ^ ((uint64_t)e->low + e->rng)) < RC_TOP)) {
            /* top byte settled */
        } else if (e->rng < RC_BOT) {
            e->rng = (uint32_t)(0u - e->low) & (RC_BOT - 1);   /* the fix-up */
        } else {
            break;
        }
        enc_put(e, (uint8_t)(e->low >> 24));
        e->low <<= 8;
        e->rng <<= 8;
    }
}

void fkc_rc_encode(fkc_rc_enc *e, fkc_model *m, int sym)
{
    uint32_t cum = 0;
    for (int i = 0; i < sym; i++)
        cum += m->freq[i];
    uint32_t r = e->rng / m->total;
    e->low += r * cum;                 /* mod 2^32 */
    e->rng = r * m->freq[sym];
    enc_normalize(e);
    model_update(m, sym);
}

uint8_t *fkc_rc_enc_finish(fkc_rc_enc *e, size_t *len)
{
    for (int i = 0; i < 4; i++) {
        enc_put(e, (uint8_t)(e->low >> 24));
        e->low <<= 8;
    }
    if (e->oom) {
        fkc_rc_enc_abort(e);
        return NULL;
    }
    uint8_t *out = e->out;
    *len = e->len;
    e->out = NULL;
    e->len = e->cap = 0;
    return out;
}

void fkc_rc_enc_abort(fkc_rc_enc *e)
{
    free(e->out);
    e->out = NULL;
    e->len = e->cap = 0;
}

/* ---- decoder ---- */

static uint8_t dec_byte(fkc_rc_dec *d)
{
    if (d->pos >= d->len) {
        d->overrun = 1;
        d->pos++;
        return 0;
    }
    return d->data[d->pos++];
}

void fkc_rc_dec_init(fkc_rc_dec *d, const uint8_t *data, size_t len, size_t pos)
{
    d->data = data;
    d->len = len;
    d->pos = pos;
    d->low = 0;
    d->rng = 0xFFFFFFFFu;
    d->code = 0;
    d->overrun = 0;
    d->tainted = 0;
    for (int i = 0; i < 4; i++)
        d->code = (d->code << 8) | dec_byte(d);
}

static void dec_normalize(fkc_rc_dec *d)
{
    for (;;) {
        if ((((uint64_t)d->low ^ ((uint64_t)d->low + d->rng)) < RC_TOP)) {
            /* top byte settled */
        } else if (d->rng < RC_BOT) {
            d->rng = (uint32_t)(0u - d->low) & (RC_BOT - 1);   /* the fix-up */
        } else {
            break;
        }
        d->code = (d->code << 8) | dec_byte(d);
        d->low <<= 8;
        d->rng <<= 8;
    }
}

int fkc_rc_decode(fkc_rc_dec *d, fkc_model *m)
{
    d->tainted |= d->overrun;
    uint32_t r = d->rng / m->total;
    uint32_t target = (uint32_t)(d->code - d->low) / r;
    if (target > m->total - 1)
        target = m->total - 1;
    int s = 0;
    uint32_t cum = 0;
    while (cum + m->freq[s] <= target) {
        cum += m->freq[s];
        s++;
    }
    d->low += r * cum;
    d->rng = r * m->freq[s];
    dec_normalize(d);
    model_update(m, s);
    return s;
}
