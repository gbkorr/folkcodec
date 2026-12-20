/* SPDX-License-Identifier: MIT
 *
 * Minimal RIFF/WAVE reader and writer (see wav.h). The writer clips to
 * [-1, 1], scales by 32767 and truncates toward zero to int16 (non-finite
 * samples become 0), written little-endian byte by byte.
 */
#include "wav.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char E_OPEN[] = "cannot open file";
static const char E_IO[] = "I/O error";
static const char E_NOTWAV[] = "not a WAV file";
static const char E_NOMEM[] = "out of memory";
static const char E_SAMPLES[] = "unsupported WAV sample format (8/16/24/32-bit PCM "
                                "or 32/64-bit float only)";

#define WAVE_FORMAT_PCM        1
#define WAVE_FORMAT_IEEE_FLOAT 3
#define WAVE_FORMAT_EXTENSIBLE 0xFFFE

static uint32_t rd_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t rd_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

/* One sample of `bytes` bytes. Integer PCM is left-justified in its
 * container (a 20-bit sample sits in the top of 3 bytes), so scaling by the
 * container size is right for any valid-bit count; 8-bit PCM is unsigned. */
static double sample_at(const uint8_t *p, int is_float, int bytes)
{
    if (is_float) {
        if (bytes == 8) {
            uint64_t u = (uint64_t)rd_u32(p) | (uint64_t)rd_u32(p + 4) << 32;
            double d;
            memcpy(&d, &u, 8);
            return d;
        }
        uint32_t u = rd_u32(p);
        float f;
        memcpy(&f, &u, 4);
        return f;
    }
    switch (bytes) {
    case 1:
        return (p[0] - 128) / 128.0;
    case 2: {
        int16_t v = (int16_t)rd_u16(p);
        return v / 32768.0;
    }
    case 3: {
        int32_t v = (int32_t)((uint32_t)p[0] << 8 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 24) >> 8;
        return v / 8388608.0;
    }
    default: {
        int32_t v = (int32_t)rd_u32(p);
        return v / 2147483648.0;
    }
    }
}

const char *wav_parse(const uint8_t *buf, size_t len, float **samples, size_t *frames,
                      wav_info *info)
{
    *samples = NULL;
    *frames = 0;
    if (len < 44 || memcmp(buf, "RIFF", 4) != 0 || memcmp(buf + 8, "WAVE", 4) != 0)
        return E_NOTWAV;

    int fmt = -1, channels = 0, bits = 0;
    uint32_t sample_rate = 0;
    const uint8_t *data = NULL;
    size_t data_len = 0;

    size_t pos = 12;
    while (pos + 8 <= len) {
        const uint8_t *ck = buf + pos;
        uint32_t cksz = rd_u32(ck + 4);
        size_t body = pos + 8;
        size_t avail = len - body;
        size_t use = cksz < avail ? cksz : avail;     /* clamp broken sizes */
        if (memcmp(ck, "fmt ", 4) == 0 && use >= 16) {
            fmt = rd_u16(ck + 8);
            channels = rd_u16(ck + 10);
            sample_rate = rd_u32(ck + 12);
            bits = rd_u16(ck + 22);                   /* the container size */
            if (fmt == WAVE_FORMAT_EXTENSIBLE && use >= 40)
                fmt = rd_u16(ck + 32);                /* first 2 bytes of SubFormat GUID */
        } else if (memcmp(ck, "data", 4) == 0) {
            data = ck + 8;
            data_len = use;
        }
        pos = body + use + (use & 1);                 /* chunks are word-aligned */
    }

    if (fmt < 0 || !data || channels < 1 || sample_rate == 0 || sample_rate > INT32_MAX)
        return E_NOTWAV;
    int is_float = fmt == WAVE_FORMAT_IEEE_FLOAT;
    int bytes = (bits + 7) / 8;
    if (!(is_float && (bits == 32 || bits == 64)) &&
        !(fmt == WAVE_FORMAT_PCM && bits >= 1 && bits <= 32))
        return E_SAMPLES;

    size_t nf = data_len / ((size_t)bytes * channels);
    size_t ns = nf * channels;
    float *out = malloc((ns ? ns : 1) * sizeof(float));
    if (!out)
        return E_NOMEM;
    for (size_t i = 0; i < ns; i++)
        out[i] = (float)sample_at(data + i * bytes, is_float, bytes);

    info->sample_rate = (int)sample_rate;
    info->channels = channels;
    info->bits = bits;
    info->is_float = is_float;
    *samples = out;
    *frames = nf;
    return NULL;
}

const char *wav_write_pcm16(const char *path, const float *pcm, size_t n, int sample_rate)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return E_OPEN;

    uint32_t data_bytes = (uint32_t)(n * 2);
    uint32_t byte_rate = (uint32_t)sample_rate * 2;
    uint8_t hdr[44];
    memcpy(hdr, "RIFF", 4);
    uint32_t riff = 36 + data_bytes;
    hdr[4] = (uint8_t)riff; hdr[5] = (uint8_t)(riff >> 8);
    hdr[6] = (uint8_t)(riff >> 16); hdr[7] = (uint8_t)(riff >> 24);
    memcpy(hdr + 8, "WAVEfmt ", 8);
    hdr[16] = 16; hdr[17] = 0; hdr[18] = 0; hdr[19] = 0;
    hdr[20] = WAVE_FORMAT_PCM; hdr[21] = 0;
    hdr[22] = 1; hdr[23] = 0;                          /* mono */
    hdr[24] = (uint8_t)sample_rate; hdr[25] = (uint8_t)(sample_rate >> 8);
    hdr[26] = (uint8_t)(sample_rate >> 16); hdr[27] = (uint8_t)(sample_rate >> 24);
    hdr[28] = (uint8_t)byte_rate; hdr[29] = (uint8_t)(byte_rate >> 8);
    hdr[30] = (uint8_t)(byte_rate >> 16); hdr[31] = (uint8_t)(byte_rate >> 24);
    hdr[32] = 2; hdr[33] = 0;                          /* block align */
    hdr[34] = 16; hdr[35] = 0;                         /* bits */
    memcpy(hdr + 36, "data", 4);
    hdr[40] = (uint8_t)data_bytes; hdr[41] = (uint8_t)(data_bytes >> 8);
    hdr[42] = (uint8_t)(data_bytes >> 16); hdr[43] = (uint8_t)(data_bytes >> 24);
    if (fwrite(hdr, 1, 44, f) != 44) {
        fclose(f);
        return E_IO;
    }

    /* x * 32767, truncated toward zero, little-endian whatever the host;
     * a non-finite sample is written as 0 */
    enum { CHUNK = 4096 };
    uint8_t tmp[2 * CHUNK];
    size_t done = 0;
    while (done < n) {
        size_t m = n - done < CHUNK ? n - done : CHUNK;
        for (size_t i = 0; i < m; i++) {
            float v = pcm[done + i];
            if (!isfinite(v)) v = 0.0f;
            if (v > 1.0f) v = 1.0f;
            if (v < -1.0f) v = -1.0f;
            uint16_t u = (uint16_t)(int16_t)(v * 32767.0f);
            tmp[2 * i] = (uint8_t)u;
            tmp[2 * i + 1] = (uint8_t)(u >> 8);
        }
        if (fwrite(tmp, 2, m, f) != m) {
            fclose(f);
            return E_IO;
        }
        done += m;
    }
    if (fclose(f) != 0)
        return E_IO;
    return NULL;
}
