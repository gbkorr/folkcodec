/* SPDX-License-Identifier: MIT
 *
 * Reading the encoder's input (see audio_in.h). WAV is parsed by wav.c, FLAC
 * and MP3 are decoded by dr_flac and dr_mp3 (third_party/dr_libs, compiled
 * in dr_libs.c).
 */
#include "audio_in.h"
#include "fkc.h"
#include "resample.h"
#include "wav.h"
#include "dr_flac.h"
#include "dr_mp3.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static const char E_OPEN[] = "cannot open file";
static const char E_IO[] = "I/O error";
static const char E_NOMEM[] = "out of memory";
static const char E_FORMAT[] = "unrecognised audio format (fkc reads WAV, FLAC and MP3 files)";
static const char E_FLAC[] = "cannot decode FLAC file";
static const char E_OGG[] = "cannot decode Ogg file (fkc reads FLAC in Ogg, not Vorbis or Opus)";
static const char E_MP3[] = "cannot decode MP3 file";
static const char E_CHANNELS[] = "file has no channels";

static uint8_t *load(const char *path, size_t *len, const char **err)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        *err = E_OPEN;
        return NULL;
    }
    long sz = -1;
    if (fseek(f, 0, SEEK_END) == 0)
        sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        *err = E_IO;
        return NULL;
    }
    uint8_t *buf = malloc(sz > 0 ? (size_t)sz : 1);
    if (!buf) {
        fclose(f);
        *err = E_NOMEM;
        return NULL;
    }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        fclose(f);
        *err = E_IO;
        return NULL;
    }
    fclose(f);
    *len = (size_t)sz;
    return buf;
}

/* ---- format detection ---- */

enum { FMT_UNKNOWN, FMT_WAV, FMT_FLAC, FMT_OGG, FMT_MP3 };

/* An MPEG-1/2/2.5 audio frame header: 11 sync bits, then no reserved
 * version, layer, bit rate or sample rate (this also excludes AAC's ADTS,
 * which has layer 0). */
static int is_mpeg_header(const uint8_t *p)
{
    return p[0] == 0xFF && (p[1] & 0xE0) == 0xE0 && (p[1] & 0x18) != 0x08 &&
           (p[1] & 0x06) != 0 && (p[2] & 0xF0) != 0xF0 && (p[2] & 0x0C) != 0x0C;
}

static int detect(const uint8_t *buf, size_t len, const char *path)
{
    if (len >= 12 && memcmp(buf, "RIFF", 4) == 0 && memcmp(buf + 8, "WAVE", 4) == 0)
        return FMT_WAV;
    if (len >= 4 && memcmp(buf, "fLaC", 4) == 0)
        return FMT_FLAC;
    if (len >= 4 && memcmp(buf, "OggS", 4) == 0)
        return FMT_OGG;                               /* dr_flac reads Ogg FLAC */
    if (len >= 10 && memcmp(buf, "ID3", 3) == 0) {
        /* An ID3v2 tag mostly precedes MP3, but sometimes FLAC: look behind
         * it. Its size is 4 x 7 bits, plus a 10-byte footer if flagged. */
        size_t sz = 10 + ((size_t)(buf[6] & 0x7F) << 21 | (size_t)(buf[7] & 0x7F) << 14 |
                          (size_t)(buf[8] & 0x7F) << 7 | (size_t)(buf[9] & 0x7F));
        if (buf[5] & 0x10)
            sz += 10;
        return sz + 4 <= len && memcmp(buf + sz, "fLaC", 4) == 0 ? FMT_FLAC : FMT_MP3;
    }
    if (len >= 4 && is_mpeg_header(buf))
        return FMT_MP3;
    /* MP3 files may start with junk before the first frame */
    size_t pl = strlen(path);
    if (pl >= 4 && strcasecmp(path + pl - 4, ".mp3") == 0)
        return FMT_MP3;
    return FMT_UNKNOWN;
}

/* ---- decoding to interleaved float ---- */

/* dr_libs allocate through these, so that the buffers they return are
 * released with free() like the others. */
static void *cb_malloc(size_t sz, void *u) { (void)u; return malloc(sz); }
static void *cb_realloc(void *p, size_t sz, void *u) { (void)u; return realloc(p, sz); }
static void cb_free(void *p, void *u) { (void)u; free(p); }

static const char *decode(const uint8_t *buf, size_t len, int fmt, float **x, size_t *frames,
                          audio_info *info)
{
    if (fmt == FMT_WAV) {
        wav_info wi;
        const char *err = wav_parse(buf, len, x, frames, &wi);
        if (err)
            return err;
        info->format = "WAV";
        info->sample_rate = wi.sample_rate;
        info->channels = wi.channels;
        return NULL;
    }
    if (fmt == FMT_FLAC || fmt == FMT_OGG) {
        const drflac_allocation_callbacks cb = { NULL, cb_malloc, cb_realloc, cb_free };
        unsigned int channels, rate;
        drflac_uint64 nf;
        *x = drflac_open_memory_and_read_pcm_frames_f32(buf, len, &channels, &rate, &nf, &cb);
        if (!*x)
            return fmt == FMT_OGG ? E_OGG : E_FLAC;
        info->format = "FLAC";
        info->sample_rate = (int)rate;
        info->channels = (int)channels;
        *frames = (size_t)nf;
        return NULL;
    }
    const drmp3_allocation_callbacks cb = { NULL, cb_malloc, cb_realloc, cb_free };
    drmp3_config cfg;
    drmp3_uint64 nf;
    *x = drmp3_open_memory_and_read_pcm_frames_f32(buf, len, &cfg, &nf, &cb);
    if (!*x)
        return E_MP3;
    info->format = "MP3";
    info->sample_rate = (int)cfg.sampleRate;
    info->channels = (int)cfg.channels;
    *frames = (size_t)nf;
    return NULL;
}

/* Mixes frames of interleaved samples to mono, in place: x[0..frames)
 * receives the mono signal. */
static const char *to_mono(float *x, size_t frames, int channels)
{
    if (channels < 1)
        return E_CHANNELS;
    if (channels == 2) {
        if (fkc_downmix_stereo(x, frames, x, NULL) != FKC_OK)
            return E_NOMEM;     /* not reached: the arguments are valid */
    } else if (channels > 2) {
        for (size_t i = 0; i < frames; i++) {
            const float *f = x + i * (size_t)channels;
            double s = 0.0;
            for (int c = 0; c < channels; c++)
                s += f[c];
            x[i] = (float)(s / channels);
        }
    }
    return NULL;
}

const char *audio_read(const char *path, float **pcm, size_t *n, audio_info *info)
{
    *pcm = NULL;
    *n = 0;
    memset(info, 0, sizeof *info);

    const char *err = NULL;
    size_t len = 0;
    uint8_t *buf = load(path, &len, &err);
    if (!buf)
        return err;
    int fmt = detect(buf, len, path);
    float *x = NULL;
    size_t frames = 0;
    err = fmt == FMT_UNKNOWN ? E_FORMAT : decode(buf, len, fmt, &x, &frames, info);
    free(buf);
    if (!err)
        err = to_mono(x, frames, info->channels);
    if (!err && info->sample_rate != FKC_SAMPLE_RATE) {
        float *y;
        err = resample(x, frames, info->sample_rate, FKC_SAMPLE_RATE, &y, &frames);
        free(x);
        x = err ? NULL : y;
    }
    if (err) {
        free(x);
        return err;
    }
    *pcm = x;
    *n = frames;
    return NULL;
}
