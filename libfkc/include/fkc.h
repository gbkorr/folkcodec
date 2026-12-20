/* SPDX-License-Identifier: MIT
 *
 * fkc: a deterministic parametric audio codec for folk music; it accepts
 * targets of 1-8 kbit/s, is meant for 1.5-4 kbit/s and defaults to 2.
 *
 * libfkc public C API. The library encodes mono 16 kHz audio into .fkc
 * streams and decodes them back. Its decoder is the reference decoder of the
 * .fkc format (SPEC.md). It needs a POSIX system (pthreads) and GCC or Clang.
 *
 * Determinism: the decoded integer parameters of a stream are identical on
 * every build and platform. The decoded samples are identical for a given
 * build of the library and agree across builds and platforms to within
 * rounding (the tolerance of SPEC §6.9). Encoding the same input with
 * the same build gives the same bytes, whatever the thread count.
 *
 * Threading: every function is safe to call from several threads at once as
 * long as each fkc_decoder is used by one thread at a time. The library has
 * no global mutable state.
 *
 * Memory: buffers the library returns (fkc_encode, fkc_decode_all) are
 * released with fkc_free().
 *
 * ABI: the structs the caller allocates (fkc_enc_params, fkc_enc_stats,
 * fkc_stream_info) are part of the ABI. fkc_enc_params and fkc_enc_stats end
 * in reserved space, so that a later version can add a field there without
 * changing their size or layout; such an addition keeps the SONAME of the
 * shared library. Any other change to their size or layout, or to a
 * function's signature, changes the SONAME (FKC_SOVERSION in CMakeLists.txt).
 * The SONAME is independent of the fkc version, whose major number marks a
 * new bitstream format (SPEC §4.1).
 */
#ifndef FKC_H
#define FKC_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* FKC_API marks the exported functions and data of the shared library
 * (the library is built with hidden visibility otherwise). */
#if defined(__GNUC__) && __GNUC__ >= 4
#  define FKC_API __attribute__((visibility("default")))
#else
#  define FKC_API
#endif

#define FKC_VERSION_MAJOR 1
#define FKC_VERSION_MINOR 2
#define FKC_VERSION_PATCH 1

#define FKC_SAMPLE_RATE   16000          /* Hz, mono, for input and output */
#define FKC_FRAME_SAMPLES 320            /* one decoded frame: 20 ms */
#define FKC_HEADER_BYTES  11             /* size of the stream header */
#define FKC_NOISE_BANDS   11             /* noise bands per parameter frame */
#define FKC_MIN_INPUT_SAMPLES 640        /* shortest input fkc_encode accepts */
/* Longest input fkc_encode accepts: one parameter frame per 320 samples
 * (the last n mod 320 samples are not represented) and at most 2^22 frames
 * in a stream, so 320 * 2^22 - 1 samples (about 23.3 hours). */
#define FKC_MAX_INPUT_SAMPLES ((size_t)FKC_FRAME_SAMPLES * 4194304u - 1u)
#define FKC_BITRATE_MIN   1000           /* target rates fkc_encode accepts, bit/s */
#define FKC_BITRATE_MAX   8000
#define FKC_K_MAX         80             /* largest slot cap K (header field and
                                            fkc_enc_params.max_partials) */
#define FKC_QA_INACTIVE   (-23)          /* amplitude index of an inactive slot
                                            (fkc_decoder_params) */

/* Status codes. Every fallible function returns one; FKC_OK is 0, errors
 * are negative. */
typedef enum {
    FKC_OK            = 0,
    FKC_E_ARG         = -1,  /* invalid argument */
    FKC_E_FORMAT      = -2,  /* not a valid fkc stream: not an fkc stream,
                                or a corrupt header */
    FKC_E_TRUNCATED   = -3,  /* the data ends inside the header, or the body
                                before its second frame is complete */
    FKC_E_NOMEM       = -4,  /* allocation failure */
    FKC_E_RANGE       = -5,  /* position outside the stream (seek or decode past the end) */
    FKC_E_UNSUPPORTED = -6   /* an fkc stream of a format version this library does not read */
} fkc_status;

/* A short English description of a status code (a static string). */
FKC_API const char *fkc_strerror(fkc_status s);

/* The library version, "MAJOR.MINOR.PATCH" (a static string). */
FKC_API const char *fkc_version(void);

/* Frees a buffer returned by the library. NULL is ignored. */
FKC_API void fkc_free(void *p);

/* ---- stream header ----
 *
 * A stream is an 11-byte header followed by the entropy-coded body:
 *
 *   offset  size  field
 *   0       3     "FKC"
 *   3       1     version, 1
 *   4       4     nframes, unsigned little-endian, 1 .. 2^22
 *   8       1     K, 1 .. 80
 *   9       1     slow_age
 *   10      1     gain_q, 0 .. 127
 *
 * Bytes after the end of the body are ignored. */
typedef struct {
    uint8_t  version;    /* format version: 1 */
    uint8_t  K;          /* partial slots per frame (1 .. 80) */
    uint8_t  slow_age;   /* tracks older than this many frames update every
                            other frame; 255: every track updates in every
                            frame */
    uint8_t  gain_q;     /* level boost the encoder applied, in 0.5 dB steps
                            (0 .. 127); the decoder undoes it */
    uint32_t nframes;    /* 20 ms parameter frames (1 .. 2^22); the stream
                            decodes to nframes - 1 output frames */
} fkc_stream_info;

/* Reads the header at the start of data[0 .. len). Returns FKC_E_TRUNCATED
 * when len < FKC_HEADER_BYTES, FKC_E_FORMAT when the magic is not "FKC" or a
 * field is out of range, FKC_E_UNSUPPORTED for another format version. */
FKC_API fkc_status fkc_parse_header(const uint8_t *data, size_t len, fkc_stream_info *info);

/* ---- decoder ----
 *
 * fkc_decoder_open() parses the header and entropy-decodes all frame
 * parameters up front (a few bytes per frame; the stream has no packet
 * boundaries). Synthesis streams: each fkc_decoder_decode_frame() call
 * renders the next FKC_FRAME_SAMPLES samples. The input buffer is not needed
 * after open returns.
 *
 * Memory and time: an open decoder holds nframes * (5 * K + 22) bytes of
 * parameters (5.1 kB per second of audio at K = 16, about 18 MB per hour;
 * at most about 1.8 GB, for nframes = 2^22 at K = 80), plus about 40 kB of
 * synthesis state and RNG checkpoints of about 2.5 kB per 5.12 s decoded.
 * The parameter arrays grow as the frames are decoded, so this is reached
 * only for the frames actually decoded, and open takes time in proportion
 * to them. The file size does not bound either: a body can be extremely
 * compressible (about 20 kB of zero bytes decodes to all 2^22 frames at
 * K = 80). What bounds them is the header's nframes * K. An application that
 * opens untrusted input should call fkc_parse_header() first and refuse
 * streams whose nframes * (5 * K + 22) bytes exceed what it is willing to
 * spend.
 *
 * Truncated streams: when the body ends before the header's nframes frames
 * are complete, open keeps the complete frames (those decoded before the
 * first read beyond the end of the data; their parameters are those of the
 * whole stream) and fkc_decoder_truncated() returns 1; info, total_frames,
 * total_samples and params then describe the frames kept. Open returns
 * FKC_E_TRUNCATED when fewer than 2 frames are complete (no audio). Open
 * stops decoding at the cut, so a buffer cut short of its header's frame
 * count costs time and memory for the frames it holds only. */
typedef struct fkc_decoder fkc_decoder;

/* The getters fkc_decoder_info, _truncated, _total_frames, _total_samples,
 * _tell and _params require a non-NULL decoder (an open one). */

FKC_API fkc_status fkc_decoder_open(const uint8_t *data, size_t len, fkc_decoder **out);
/* Releases the decoder. NULL is ignored. */
FKC_API void       fkc_decoder_close(fkc_decoder *d);
/* The parsed header, with nframes the number of parameter frames available
 * (the header's value unless the stream is truncated). Valid until close. */
FKC_API const fkc_stream_info *fkc_decoder_info(const fkc_decoder *d);
/* 1 if the stream ended before its header's nframes; the decoder then holds
 * the frames that were complete. 0 for a complete stream. */
FKC_API int        fkc_decoder_truncated(const fkc_decoder *d);
/* Number of output frames: nframes - 1 (the last parameter frame only closes
 * the final interpolation interval), with nframes as fkc_decoder_info()
 * reports it. */
FKC_API uint32_t   fkc_decoder_total_frames(const fkc_decoder *d);
/* Number of output samples: total_frames * FKC_FRAME_SAMPLES. */
FKC_API uint64_t   fkc_decoder_total_samples(const fkc_decoder *d);
/* Index of the frame the next decode_frame() call renders (0-based). */
FKC_API uint32_t   fkc_decoder_tell(const fkc_decoder *d);
/* Renders the next output frame into out (float samples, within [-1, 1]).
 * Returns FKC_E_RANGE past the end. */
FKC_API fkc_status fkc_decoder_decode_frame(fkc_decoder *d, float out[FKC_FRAME_SAMPLES]);
/* Repositions so that the next decode_frame() returns frame frame_index
 * (0 .. total_frames; FKC_E_RANGE beyond). The synthesis state is
 * fast-forwarded, not re-rendered; the oscillator phases then differ from a
 * straight-through decode at the level of rounding. Seeking to 0 is a fresh
 * start. */
FKC_API fkc_status fkc_decoder_seek(fkc_decoder *d, uint32_t frame_index);
/* Playback preference: gain of the synthesised noise layer, in dB. 0 (the
 * default) is the reference output; -INFINITY renders the partials only.
 * The noise is synthesised either way, so neither the partials nor the
 * noise depend on it. Takes effect from the next decoded frame; the position
 * is kept. FKC_E_ARG for NaN, +INFINITY or a gain too large to represent
 * (the previous gain stays). */
FKC_API fkc_status fkc_decoder_set_noise_gain(fkc_decoder *d, double db);
/* Introspection: the decoded quantised parameters, row-major per parameter
 * frame: qf, qa and born hold nframes * K entries (frequency index on the
 * 1/6-semitone grid from 50 Hz, amplitude index in 3 dB steps with
 * FKC_QA_INACTIVE (-23) marking an inactive slot, 1 where a partial starts),
 * qn holds nframes * FKC_NOISE_BANDS noise levels in 3 dB steps. Valid until
 * close. */
FKC_API void       fkc_decoder_params(const fkc_decoder *d, const int16_t **qf,
                                      const int16_t **qa, const uint8_t **born,
                                      const int16_t **qn);

/* Decodes a whole stream into a buffer of *nsamples float samples, released
 * with fkc_free(). A truncated stream decodes to the samples of its complete
 * frames, as fkc_decoder_open() keeps them (use the decoder API to detect
 * the truncation). */
FKC_API fkc_status fkc_decode_all(const uint8_t *data, size_t len,
                                  float **pcm_out, size_t *nsamples);

/* ---- encoder ---- */

/* Bit accounting per symbol class (fkc_enc_stats.bits / .syms). Each class
 * is the symbols of the models of SPEC §5.5 named in brackets; SPEC §7.14
 * shows how the bits typically divide. */
enum {
    FKC_ST_ALIVE,      /* alive flags (ALIVE) */
    FKC_ST_DF,         /* single-frame frequency deltas (DF1) */
    FKC_ST_DA,         /* single-frame amplitude deltas (DA1) */
    FKC_ST_DF_SLOW,    /* two-frame frequency deltas (DF2) */
    FKC_ST_DA_SLOW,    /* two-frame amplitude deltas (DA2) */
    FKC_ST_NBIRTH,     /* birth counts, one per frame (NB) */
    FKC_ST_REBIRTH,    /* per birth: fresh, or the ring entry re-born (REBIRTH) */
    FKC_ST_RB_DA,      /* amplitude changes of re-births (RBDA) */
    FKC_ST_B_COARSE,   /* semitones of fresh births (BCOARSE) */
    FKC_ST_B_FINE,     /* fine frequency steps of fresh births (BFINE) */
    FKC_ST_B_AMP,      /* amplitudes of fresh births (BAMP) */
    FKC_ST_NOISE,      /* noise band deltas (N0, NP) */
    FKC_ST_NUPD,       /* noise update flags (NUPD) */
    FKC_ST_COUNT
};
/* Names of the FKC_ST_* classes, e.g. "alive". */
FKC_API extern const char *const fkc_stat_names[FKC_ST_COUNT];

/* Why a track of the linking ended (fkc_enc_stats.deaths):
 *   gone   no candidate within the link tolerance
 *   taken  the candidates within the tolerance were claimed by other tracks
 *   weak   its candidates were below the continuation SNR */
enum { FKC_DEATH_GONE, FKC_DEATH_TAKEN, FKC_DEATH_WEAK, FKC_DEATH_COUNT };
/* Names of the FKC_DEATH_* causes, e.g. "gone". */
FKC_API extern const char *const fkc_death_names[FKC_DEATH_COUNT];

/* Encoder statistics of the stream fkc_encode returns: the estimated bits
 * (-log2 p under the adaptive models) and symbol counts per class, the
 * track diagnostics and the chosen coding parameters. */
typedef struct {
    double bits[FKC_ST_COUNT];
    uint32_t syms[FKC_ST_COUNT];       /* symbols coded per class */
    uint32_t births, rebirths;
    uint32_t ncap_bands;               /* noise band values the band cap cut by > 1 dB */
    /* Track diagnostics: the deaths by cause of the linking into
     * proto-tracks, and the coded tracks (segments) and partial-frames. */
    uint32_t deaths[FKC_DEATH_COUNT];
    uint32_t tracks, track_frames;
    int K, slow_age, probes;           /* slot cap, header slow_age, rate-control probes */
    double depth_db;                   /* the chosen level depth D */
    uint64_t reserved[8];              /* 0: room for later statistics */
} fkc_enc_stats;

/* Encoder parameters; fkc_enc_params_default() fills them in. */
typedef struct {
    double bitrate_bps;      /* target average bit rate of the file,
                                FKC_BITRATE_MIN .. FKC_BITRATE_MAX (1000 ..
                                8000, default 2000). Rate control picks one
                                level depth for the whole file; sparse
                                material that cannot spend the rate under the
                                slot cap lands below it */
    int    max_partials;     /* the slot cap K: partials that sound at once,
                                1 .. FKC_K_MAX = 80; 0 (the default) or a
                                negative value = by the rate, as
                                fkc_default_partials() gives it */
    int    nthreads;         /* worker threads; <= 0 = the number of online
                                CPUs (the default is 0). The library uses at
                                most 64 threads. The output does not depend on
                                it */
    fkc_enc_stats *stats;    /* optional output (default NULL) */
    uint32_t reserved[8];    /* must be 0, as fkc_enc_params_default() leaves
                                it: room for later parameters, each of which
                                will take 0 as its default. fkc_encode()
                                rejects a non-zero value, so a program that
                                sets a parameter of a later version fails
                                clearly with an older library instead of
                                having the setting ignored */
} fkc_enc_params;

/* Fills in the defaults: 2000 bit/s, the slot cap by the rate, all cores, no
 * statistics, reserved space zeroed. */
FKC_API void fkc_enc_params_default(fkc_enc_params *p);

/* The slot cap the encoder uses when max_partials is 0: 8 per kbit/s of the
 * target, rounded (12 at 1500 bit/s, 16 at 2000, 24 at 3000, 32 at 4000).
 * Rates outside [FKC_BITRATE_MIN, FKC_BITRATE_MAX] are clamped to it. */
FKC_API int  fkc_default_partials(double bitrate_bps);

/* Encodes n samples of mono 16 kHz float PCM into a stream returned in *out
 * (*outlen bytes, released with fkc_free()). p == NULL uses the defaults.
 * Samples are nominally within [-1, 1] (full scale = 1); values beyond are
 * accepted and in effect clip (partial amplitudes and noise levels saturate
 * at the top of their ranges); non-finite samples are rejected. The encoder
 * applies its own preprocessing (a 30 Hz zero-phase high-pass and a
 * boost-only level normalisation that the decoder undoes) to a copy; pcm is
 * not modified. For a given build of the library the output depends only on
 * the samples, the bit rate and the slot cap, not on the thread count or the
 * statistics request; other builds and platforms may differ in the last bits
 * of their math library and then choose slightly different streams.
 * FKC_E_ARG for a NULL pcm, out or outlen, n outside [FKC_MIN_INPUT_SAMPLES,
 * FKC_MAX_INPUT_SAMPLES], a non-finite sample, a bit rate outside
 * [FKC_BITRATE_MIN, FKC_BITRATE_MAX], max_partials above FKC_K_MAX or a
 * non-zero reserved field.
 * Time and memory (SPEC §7.13): at 2 kbit/s the encoder runs a few dozen
 * times faster than real time. It analyses the whole input before it writes
 * anything and needs about 50 MB per minute of input at the default slot cap
 * (more at a higher one), whatever the bit rate and thread count. */
FKC_API fkc_status fkc_encode(const float *pcm, size_t n, const fkc_enc_params *p,
                              uint8_t **out, size_t *outlen);

/* Correlation-gated stereo downmix for preparing encoder input: the mid
 * signal (L + R) / 2 when the channel correlation exceeds 0.5, otherwise the
 * equal-power sum (L + R) / sqrt(2), or (L - R) / sqrt(2) for a negative
 * correlation. interleaved holds nframes L/R pairs; mono_out receives
 * nframes samples; corr_out (may be NULL) receives the correlation. The
 * downmix may run in place (mono_out == interleaved: the mono signal then
 * fills the first nframes floats); other overlaps are not allowed. */
FKC_API fkc_status fkc_downmix_stereo(const float *interleaved, size_t nframes,
                                      float *mono_out, double *corr_out);

#ifdef __cplusplus
}
#endif

#endif /* FKC_H */
