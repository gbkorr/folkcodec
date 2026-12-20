/* SPDX-License-Identifier: MIT
 *
 * A thin, flat C interface over libfkc for JavaScript (Emscripten).
 *
 * JavaScript can call the libfkc functions with plain arguments directly
 * (fkc_downmix_stereo, fkc_free, fkc_version, fkc_strerror). The functions
 * here cover what involves C structs: the encoder parameters and statistics,
 * and the decoder's header fields, so that the JavaScript side never depends
 * on struct layouts. See web/encode/fkc-api.js for the JavaScript side.
 */
#include <emscripten/emscripten.h>
#include <fkc.h>

/* Number of doubles fkcw_encode writes into stats_out. Layout:
 *   [0,  13)  bits per symbol class (FKC_ST_*, the order of fkc_stat_names)
 *   [13, 26)  symbols per class
 *   26 births, 27 rebirths, 28 ncap_bands,
 *   29..31 deaths (FKC_DEATH_*), 32 tracks, 33 track_frames,
 *   34 K, 35 slow_age, 36 probes, 37 depth_db */
#define FKCW_NSTATS 38

EMSCRIPTEN_KEEPALIVE int fkcw_nstats(void) { return FKCW_NSTATS; }

/* Encodes n mono 16 kHz samples at bitrate bit/s with slot cap K (0: the
 * default) on one thread. On FKC_OK, *out and *outlen hold the stream
 * (release it with fkc_free) and stats_out (FKCW_NSTATS doubles, may be
 * NULL) the encoder statistics. */
EMSCRIPTEN_KEEPALIVE int fkcw_encode(const float *pcm, size_t n, double bitrate, int K,
                                     uint8_t **out, size_t *outlen, double *stats_out)
{
    fkc_enc_stats st = {0};
    fkc_enc_params p;
    fkc_enc_params_default(&p);
    p.bitrate_bps = bitrate;
    p.max_partials = K;
    p.nthreads = 1;           /* one thread: the pool then starts no workers */
    p.stats = &st;
    fkc_status s = fkc_encode(pcm, n, &p, out, outlen);
    if (s == FKC_OK && stats_out) {
        int j = 0;
        for (int i = 0; i < FKC_ST_COUNT; i++) stats_out[j++] = st.bits[i];
        for (int i = 0; i < FKC_ST_COUNT; i++) stats_out[j++] = st.syms[i];
        stats_out[j++] = st.births;
        stats_out[j++] = st.rebirths;
        stats_out[j++] = st.ncap_bands;
        for (int i = 0; i < FKC_DEATH_COUNT; i++) stats_out[j++] = st.deaths[i];
        stats_out[j++] = st.tracks;
        stats_out[j++] = st.track_frames;
        stats_out[j++] = st.K;
        stats_out[j++] = st.slow_age;
        stats_out[j++] = st.probes;
        stats_out[j++] = st.depth_db;
    }
    return s;
}

/* Reads the header of data[0 .. len) into info_out[5]: version, K,
 * slow_age, gain_q, nframes. Returns the status of fkc_parse_header. */
EMSCRIPTEN_KEEPALIVE int fkcw_parse_header(const uint8_t *data, size_t len, uint32_t *info_out)
{
    fkc_stream_info h;
    fkc_status s = fkc_parse_header(data, len, &h);
    if (s == FKC_OK) {
        info_out[0] = h.version;
        info_out[1] = h.K;
        info_out[2] = h.slow_age;
        info_out[3] = h.gain_q;
        info_out[4] = h.nframes;
    }
    return s;
}

/* The open decoder's K, nframes (parameter frames kept), truncated flag and
 * output frame count, into info_out[4]. */
EMSCRIPTEN_KEEPALIVE void fkcw_decoder_info(const fkc_decoder *d, uint32_t *info_out)
{
    const fkc_stream_info *h = fkc_decoder_info(d);
    info_out[0] = h->K;
    info_out[1] = h->nframes;
    info_out[2] = (uint32_t)fkc_decoder_truncated(d);
    info_out[3] = fkc_decoder_total_frames(d);
}

/* Renders every remaining output frame of d into out, which must hold
 * (total_frames - tell) * FKC_FRAME_SAMPLES floats. Returns the number of
 * frames rendered. */
EMSCRIPTEN_KEEPALIVE uint32_t fkcw_decoder_render(fkc_decoder *d, float *out)
{
    uint32_t nf = 0;
    while (fkc_decoder_decode_frame(d, out + (size_t)nf * FKC_FRAME_SAMPLES) == FKC_OK)
        nf++;
    return nf;
}
