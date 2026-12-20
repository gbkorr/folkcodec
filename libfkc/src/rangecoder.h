/* SPDX-License-Identifier: MIT
 *
 * The range coder (SPEC §5.3): 32-bit, carry-less (Subbotin style), with
 * adaptive frequency-count models (SPEC §5.4).
 */
#ifndef FKC_RANGECODER_H
#define FKC_RANGECODER_H

#include <stdint.h>
#include <stddef.h>

/* Largest symbol alphabet in the format: b_coarse (88); nb has K+1 <= 81. */
#define FKC_MODEL_MAX 88

typedef struct {
    uint16_t n;                       /* number of symbols */
    uint32_t total;                   /* sum of freq[0..n) */
    uint32_t freq[FKC_MODEL_MAX];
} fkc_model;

/* A model over n symbols with every count 1. Every model of the format
 * adapts by an increment of 32 and halves when its total exceeds 8192. */
void fkc_model_init(fkc_model *m, int n);

typedef struct {
    uint32_t low, rng;
    uint8_t *out;
    size_t len, cap;
    int oom;                          /* sticky allocation-failure flag */
} fkc_rc_enc;

void fkc_rc_enc_init(fkc_rc_enc *e);
void fkc_rc_encode(fkc_rc_enc *e, fkc_model *m, int sym);
/* Flush (4 tail bytes) and hand over the malloc'd buffer; returns NULL on OOM.
 * The encoder must not be reused afterwards. */
uint8_t *fkc_rc_enc_finish(fkc_rc_enc *e, size_t *len);
void fkc_rc_enc_abort(fkc_rc_enc *e);

typedef struct {
    const uint8_t *data;
    size_t len, pos;                  /* pos: offset after the last byte read */
    uint32_t low, rng, code;
    int overrun;                      /* a byte beyond the end of data was read */
    int tainted;                      /* a symbol was decoded after that read */
} fkc_rc_dec;

/* A read beyond the end of `data` yields the byte 0 and sets `overrun`, so
 * decoding never faults on truncated input. A symbol's value depends only on
 * the bytes read before it is decoded (the code register; the bytes a
 * normalisation reads come after the decision), so every symbol decoded
 * before `tainted` is set is the symbol of the complete input. A decoder
 * that reads exactly the bytes the encoder wrote never sets either flag. */
void fkc_rc_dec_init(fkc_rc_dec *d, const uint8_t *data, size_t len, size_t pos);
int fkc_rc_decode(fkc_rc_dec *d, fkc_model *m);

#endif
