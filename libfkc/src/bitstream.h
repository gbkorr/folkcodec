/* SPDX-License-Identifier: MIT
 *
 * The bitstream layer: header, body decoding (bs_decode.c) and body
 * encoding (bs_encode.c).
 *
 * Parameter arrays are row-major, one row per parameter frame:
 *   qf[t*K + s]  frequency index on the 1/6-semitone grid
 *   qa[t*K + s]  amplitude index in 3 dB steps; FKC_AMP_QMIN-1 (-23) = inactive
 *   born[t*K+s]  1 where the slot starts a new partial in frame t
 *   qn[t*FKC_N_NOISE + b]  noise band index in 3 dB steps
 */
#ifndef FKC_BITSTREAM_H
#define FKC_BITSTREAM_H

#include "fkc_internal.h"
#include "fkc.h"

/* Serialise the header into out[FKC_HEADER_BYTES] (version FKC_FORMAT_VERSION). */
void fkc_header_write(uint8_t out[FKC_HEADER_BYTES], const fkc_stream_info *h);

/* What fkc_bs_decode found in the body. */
typedef struct {
    uint32_t nvalid;    /* leading frames whose parameters are those of the
                           complete stream: nframes unless the body is cut */
    size_t end;         /* offset after the last byte the range decoder read;
                           beyond len when it read past the end of the input */
} fkc_bs_result;

/* The decoded parameter arrays (layout above) and the number of rows they
 * hold. fkc_bs_decode grows them as it decodes, so they must come from
 * malloc (or be NULL with cap 0) unless cap is at least nframes; the caller
 * frees them, also after an error. */
typedef struct {
    int16_t *qf, *qa, *qn;
    uint8_t *born;
    uint32_t cap;       /* rows allocated in each array */
} fkc_bs_params;

/* Decode the frames of the body at data + FKC_HEADER_BYTES; bytes after the
 * body are never read. Rows are written only for the frames decoded; when
 * p->cap is below the row about to be decoded the arrays are reallocated,
 * doubling their capacity up to nframes, so their size follows the frames
 * decoded, not the header's frame count. A truncated body is not an error:
 * decoding stops in the first frame that uses a symbol decoded after a read
 * beyond the end of the input, res->nvalid counts the frames before it whose
 * parameters are final (SPEC §5.9), and the rows from nvalid on are
 * unspecified. FKC_E_NOMEM if growing the arrays fails. */
fkc_status fkc_bs_decode(const uint8_t *data, size_t len, const fkc_stream_info *h,
                         fkc_bs_params *p, fkc_bs_result *res);

/* The encoder's choices (bs_rdo.h, SPEC §7.10). The field may be NULL. */
typedef struct {
    /* [nframes * K] unquantised frequencies in steps (caller slots): the
     * body is written ENC_TR_PASSES + 1 times, each later pass choosing the
     * frequencies of every track against the previous pass's model state.
     * Without them the rounded frequencies are sent. */
    const float *tf;
} fkc_bs_tune;

/* Encode h->nframes frames of caller-slot parameters (K and slow_age from
 * h); returns a malloc'd body (no header) in *out. tune may be NULL. The
 * arrays qf, qa and qn are overwritten with the decoder's reconstruction,
 * still in caller slots (the stream slots are the decoder's). stats (may be
 * NULL) receives the per-class bit accounting. */
fkc_status fkc_bs_encode(int16_t *qf, int16_t *qa, const uint8_t *born, int16_t *qn,
                         const fkc_stream_info *h, const fkc_bs_tune *tune,
                         fkc_enc_stats *stats, uint8_t **out, size_t *outlen);

#endif
