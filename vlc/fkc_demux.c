/* SPDX-License-Identifier: MIT
 *
 * VLC 3.0 module that plays .fkc streams.
 *
 * An fkc stream has no packets: the decoder entropy-decodes all frame
 * parameters when it opens and then synthesises the audio one 20 ms frame at
 * a time (see ../libfkc/include/fkc.h). It therefore fits VLC as a demuxer,
 * not as a demuxer/decoder pair: this module reads the whole stream into
 * memory, opens an fkc_decoder on it and sends the decoded audio to VLC as one
 * elementary stream of raw 32-bit float PCM (16 kHz mono), which VLC's own
 * "araw" decoder passes on unchanged. Seeking repositions the fkc decoder; the
 * position and duration come from the decoder's sample count.
 *
 * Streams are small (about 15 kB per minute at 2 kbit/s), but the decoder's
 * memory is set by the header, not by the file size (fkc.h, "Memory and
 * time"), so the header is checked against a limit before anything is read.
 */

#ifdef HAVE_CONFIG_H
# include "config.h"
#endif

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* The plugin's licence, exported as metadata by vlc_module_end(); it must be
 * defined before vlc_plugin.h. VLC 3 does not check it. */
#define VLC_MODULE_LICENSE "MIT"

#include <vlc_common.h>
#include <vlc_plugin.h>
#include <vlc_demux.h>

#include <fkc.h>

/* ---- limits ---- */

/* Largest file read into memory. The reference encoder writes at most
 * 8 kbit/s, so even a stream of the format's maximum length (about 23 hours)
 * is about 85 MB. */
#define FKC_MAX_FILE_BYTES (128u << 20)

/* Largest decoder accepted, in bytes of decoded parameters:
 * nframes * (5 * K + 22) (fkc.h). 512 MiB admits every stream of the
 * encoder's default 2 kbit/s, K = 16 (18 MB per hour, at most about 428 MB
 * for the longest stream the format allows), 4 kbit/s streams (K = 32) of up
 * to about 16 hours, and refuses hostile headers that would make the decoder
 * allocate up to 1.8 GB. */
#define FKC_MAX_DECODER_BYTES (UINT64_C(512) << 20)

/* Audio frames (of FKC_FRAME_SAMPLES samples, 20 ms) sent per block: 80 ms. */
#define FKC_FRAMES_PER_BLOCK 4

/* The noise-gain option's lower end, which turns the noise layer off. */
#define FKC_NOISE_GAIN_OFF (-60.f)

/* ---- module declaration ---- */

static int  Open(vlc_object_t *);
static void Close(vlc_object_t *);

#define NOISE_GAIN_TEXT "Noise gain (dB)"
#define NOISE_GAIN_LONGTEXT \
    "Gain of the decoder's synthesised noise layer, in dB. 0 is the " \
    "reference output; -60 turns the noise off and plays the partials only."

vlc_module_begin()
    set_shortname("fkc")
    set_description("fkc parametric audio demuxer and decoder")
    set_category(CAT_INPUT)
    set_subcategory(SUBCAT_INPUT_DEMUX)
    /* The probe is a strict 11-byte header check (magic "FKC", version and
     * field ranges), so it runs before the generic probes that could take
     * the arbitrary bytes of an fkc body for, e.g., MPEG audio frames
     * (es: 155, wav: 142, flac: 155; mp4 and avi are higher and check their
     * own magic). */
    set_capability("demux", 160)
    set_callbacks(Open, Close)
    add_shortcut("fkc")
    add_float_with_range("fkc-noise-gain", 0.f, FKC_NOISE_GAIN_OFF, 12.f,
                         NOISE_GAIN_TEXT, NOISE_GAIN_LONGTEXT, false)
vlc_module_end()

/* ---- state ---- */

struct demux_sys_t
{
    fkc_decoder *dec;
    es_out_id_t *es;
    uint64_t     total_samples;  /* decoded length of the stream */
    uint64_t     next_sample;    /* index of the next sample sent to VLC */
};

/* Sample index <-> VLC time (microseconds, relative to the stream start). */
static mtime_t SampleToTime(uint64_t sample)
{
    return (mtime_t)(sample * CLOCK_FREQ / FKC_SAMPLE_RATE);
}

static uint64_t TimeToSample(mtime_t time)
{
    return time <= 0 ? 0 : (uint64_t)time * FKC_SAMPLE_RATE / CLOCK_FREQ;
}

/* ---- seeking ---- */

/* Positions the decoder so that the next sample sent is `sample` (clamped to
 * the stream). fkc decodes whole 20 ms frames, so this seeks to the frame
 * that holds the sample; Demux() drops the samples before it. */
static int SeekToSample(demux_t *demux, uint64_t sample)
{
    demux_sys_t *sys = demux->p_sys;

    if (sample > sys->total_samples)
        sample = sys->total_samples;
    fkc_status st = fkc_decoder_seek(sys->dec,
                                     (uint32_t)(sample / FKC_FRAME_SAMPLES));
    if (st != FKC_OK) {
        msg_Err(demux, "seek failed: %s", fkc_strerror(st));
        return VLC_EGENERIC;
    }
    sys->next_sample = sample;
    return VLC_SUCCESS;
}

/* ---- demuxing ---- */

/* Sends the next block of audio: up to FKC_FRAMES_PER_BLOCK frames, less the
 * leading samples of a frame that a seek landed inside. */
static int Demux(demux_t *demux)
{
    demux_sys_t *sys = demux->p_sys;

    if (sys->next_sample >= sys->total_samples)
        return VLC_DEMUXER_EOF;

    /* The decoder sits at the frame that holds next_sample. */
    uint64_t frame_start = (uint64_t)fkc_decoder_tell(sys->dec) * FKC_FRAME_SAMPLES;
    unsigned skip = (unsigned)(sys->next_sample - frame_start);
    uint64_t left = sys->total_samples - frame_start;
    unsigned frames = FKC_FRAMES_PER_BLOCK;
    if (left < (uint64_t)frames * FKC_FRAME_SAMPLES)
        frames = (unsigned)(left / FKC_FRAME_SAMPLES);  /* total is whole frames */

    size_t nsamples = (size_t)frames * FKC_FRAME_SAMPLES - skip;
    block_t *block = block_Alloc(nsamples * sizeof(float));
    if (block == NULL)
        return VLC_DEMUXER_EGENERIC;

    float *out = (float *)block->p_buffer;
    float frame[FKC_FRAME_SAMPLES];
    for (unsigned f = 0; f < frames; f++) {
        fkc_status st = fkc_decoder_decode_frame(sys->dec, frame);
        if (st != FKC_OK) {
            msg_Err(demux, "decoding failed: %s", fkc_strerror(st));
            block_Release(block);
            return VLC_DEMUXER_EGENERIC;
        }
        unsigned from = f == 0 ? skip : 0;
        memcpy(out, frame + from, (FKC_FRAME_SAMPLES - from) * sizeof(float));
        out += FKC_FRAME_SAMPLES - from;
    }

    /* VLC timestamps start at VLC_TS_0, not 0. */
    mtime_t pts = VLC_TS_0 + SampleToTime(sys->next_sample);
    block->i_pts = block->i_dts = pts;
    block->i_nb_samples = (unsigned)nsamples;
    block->i_length = SampleToTime(sys->next_sample + nsamples)
                    - SampleToTime(sys->next_sample);
    sys->next_sample += nsamples;

    es_out_SetPCR(demux->out, pts);
    es_out_Send(demux->out, sys->es, block);
    return VLC_DEMUXER_SUCCESS;
}

/* ---- control ---- */

static int Control(demux_t *demux, int query, va_list args)
{
    demux_sys_t *sys = demux->p_sys;

    switch (query) {
    /* The whole stream is in memory: seeking, pausing and pacing are ours. */
    case DEMUX_CAN_SEEK:
    case DEMUX_CAN_PAUSE:
    case DEMUX_CAN_CONTROL_PACE:
        *va_arg(args, bool *) = true;
        return VLC_SUCCESS;

    case DEMUX_SET_PAUSE_STATE:
        return VLC_SUCCESS;

    case DEMUX_GET_LENGTH:
        *va_arg(args, int64_t *) = SampleToTime(sys->total_samples);
        return VLC_SUCCESS;

    case DEMUX_GET_TIME:
        *va_arg(args, int64_t *) = SampleToTime(sys->next_sample);
        return VLC_SUCCESS;

    case DEMUX_SET_TIME:
        return SeekToSample(demux, TimeToSample(va_arg(args, int64_t)));

    case DEMUX_GET_POSITION:
        *va_arg(args, double *) = (double)sys->next_sample
                                / (double)sys->total_samples;
        return VLC_SUCCESS;

    case DEMUX_SET_POSITION: {
        double pos = va_arg(args, double);
        if (!(pos >= 0.0))      /* also catches NaN */
            pos = 0.0;
        if (pos > 1.0)
            pos = 1.0;
        return SeekToSample(demux, (uint64_t)(pos * (double)sys->total_samples));
    }

    /* The caching delay is the access's (e.g. --file-caching). */
    case DEMUX_GET_PTS_DELAY:
        return demux_vaControlHelper(demux->s, 0, -1, 0, 1, query, args);

    default:
        return VLC_EGENERIC;
    }
}

/* ---- opening ---- */

/* Reads the rest of the stream into a malloc'd buffer of at most max bytes.
 * Returns NULL (and logs why) if it is longer, unreadable or out of memory.
 * The size hint, when the access knows it, avoids repeated reallocations. */
static uint8_t *ReadAll(demux_t *demux, size_t max, size_t *len_out)
{
    size_t cap = 64 * 1024;
    uint64_t hint;
    if (vlc_stream_GetSize(demux->s, &hint) == VLC_SUCCESS && hint > 0) {
        if (hint > max) {
            msg_Err(demux, "file too large for an fkc stream (%" PRIu64
                    " bytes, the limit is %zu)", hint, max);
            return NULL;
        }
        cap = (size_t)hint + 1;  /* + 1: the end is seen without growing */
    }

    uint8_t *buf = malloc(cap);
    size_t len = 0;
    if (buf == NULL)
        return NULL;
    for (;;) {
        if (len == cap) {        /* full: grow, up to max + 1 bytes */
            if (cap > max) {
                msg_Err(demux, "file too large for an fkc stream "
                        "(the limit is %zu bytes)", max);
                goto error;
            }
            cap = cap > max / 2 ? max + 1 : cap * 2;
            uint8_t *grown = realloc(buf, cap);
            if (grown == NULL)
                goto error;
            buf = grown;
        }
        ssize_t got = vlc_stream_Read(demux->s, buf + len, cap - len);
        if (got < 0) {
            msg_Err(demux, "read error");
            goto error;
        }
        if (got == 0)
            break;
        len += (size_t)got;
    }
    *len_out = len;
    return buf;

error:
    free(buf);
    return NULL;
}

static int Open(vlc_object_t *obj)
{
    demux_t *demux = (demux_t *)obj;

    /* Probe: the 11-byte header, with its field ranges (SPEC section 5.2). */
    const uint8_t *peek;
    fkc_stream_info info;
    if (vlc_stream_Peek(demux->s, &peek, FKC_HEADER_BYTES) < FKC_HEADER_BYTES)
        return VLC_EGENERIC;
    fkc_status st = fkc_parse_header(peek, FKC_HEADER_BYTES, &info);
    if (st == FKC_E_UNSUPPORTED) {
        msg_Err(demux, "fkc stream of format version %u, which this plugin "
                "(libfkc %s) does not read", peek[3], fkc_version());
        return VLC_EGENERIC;
    }
    if (st != FKC_OK)
        return VLC_EGENERIC;

    uint64_t param_bytes = (uint64_t)info.nframes * (5u * info.K + 22u);
    if (param_bytes > FKC_MAX_DECODER_BYTES) {
        msg_Err(demux, "fkc stream refused: its header (%" PRIu32 " frames, "
                "K = %u) asks for %" PRIu64 " MiB of decoder memory, the "
                "limit is %" PRIu64 " MiB", info.nframes, info.K,
                param_bytes >> 20, FKC_MAX_DECODER_BYTES >> 20);
        return VLC_EGENERIC;
    }

    /* The decoder needs the whole stream. */
    size_t len;
    uint8_t *data = ReadAll(demux, FKC_MAX_FILE_BYTES, &len);
    if (data == NULL)
        return VLC_EGENERIC;

    fkc_decoder *dec;
    st = fkc_decoder_open(data, len, &dec);
    free(data);  /* the decoder keeps what it needs */
    if (st != FKC_OK) {
        msg_Err(demux, "cannot open fkc stream: %s", fkc_strerror(st));
        return VLC_EGENERIC;
    }
    if (fkc_decoder_truncated(dec))
        msg_Warn(demux, "fkc stream is truncated: playing its %" PRIu32
                 " complete frames of %" PRIu32, fkc_decoder_info(dec)->nframes,
                 info.nframes);

    float gain = var_InheritFloat(demux, "fkc-noise-gain");
    if (gain != 0.f) {
        double db = gain <= FKC_NOISE_GAIN_OFF ? -INFINITY : (double)gain;
        if (fkc_decoder_set_noise_gain(dec, db) != FKC_OK)
            msg_Warn(demux, "invalid noise gain %f dB, ignored", gain);
    }

    demux_sys_t *sys = calloc(1, sizeof(*sys));
    if (sys == NULL) {
        fkc_decoder_close(dec);
        return VLC_ENOMEM;
    }
    sys->dec = dec;
    sys->total_samples = fkc_decoder_total_samples(dec);

    /* One elementary stream: 16 kHz mono native-endian float. */
    es_format_t fmt;
    es_format_Init(&fmt, AUDIO_ES, VLC_CODEC_FL32);
    fmt.audio.i_format = VLC_CODEC_FL32;
    fmt.audio.i_rate = FKC_SAMPLE_RATE;
    fmt.audio.i_channels = 1;
    fmt.audio.i_physical_channels = AOUT_CHAN_CENTER;
    fmt.audio.i_bitspersample = 32;
    fmt.audio.i_blockalign = sizeof(float);
    fmt.audio.i_bytes_per_frame = sizeof(float);
    fmt.audio.i_frame_length = 1;
    /* The stream's own bit rate, shown in VLC's codec information (an open
     * decoder has at least one output frame, so total_samples > 0). */
    unsigned bitrate = (unsigned)((uint64_t)len * 8 * FKC_SAMPLE_RATE
                                  / sys->total_samples);
    fmt.i_bitrate = bitrate;
    /* Shown as the track's description; the codec itself reads as PCM. */
    fmt.psz_description = strdup("fkc");
    sys->es = es_out_Add(demux->out, &fmt);
    es_format_Clean(&fmt);  /* es_out_Add copies it */
    if (sys->es == NULL) {
        fkc_decoder_close(dec);
        free(sys);
        return VLC_EGENERIC;
    }

    msg_Dbg(demux, "fkc stream: K = %u, %" PRIu32 " frames, %.1f s, "
            "%.2f kbit/s (libfkc %s)", info.K, fkc_decoder_info(dec)->nframes,
            (double)sys->total_samples / FKC_SAMPLE_RATE,
            bitrate / 1000., fkc_version());

    demux->p_sys = sys;
    demux->pf_demux = Demux;
    demux->pf_control = Control;
    return VLC_SUCCESS;
}

static void Close(vlc_object_t *obj)
{
    demux_t *demux = (demux_t *)obj;
    demux_sys_t *sys = demux->p_sys;

    fkc_decoder_close(sys->dec);
    free(sys);
}
