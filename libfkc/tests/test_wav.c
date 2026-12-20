/* SPDX-License-Identifier: MIT
 *
 * The command-line tool's WAV reader/writer (cli/wav.c) and its input path
 * (cli/audio_in.c): write->read round trip, the writer's exact little-endian
 * bytes (clipping, non-finite samples), every sample format the reader
 * accepts, the stereo and multichannel downmix, conversion of other sample
 * rates to 16 kHz, and rejection of malformed input.
 */
#include "audio_in.h"
#include "wav.h"
#include "fkc.h"
#include "test_util.h"
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const double PI = 3.14159265358979323846;

/* a path in $TMPDIR; the last 8 results stay valid */
static const char *tmppath(const char *name)
{
    static char buf[8][512];
    static int next;
    char *p = buf[next++ % 8];
    const char *dir = getenv("TMPDIR");
    snprintf(p, sizeof buf[0], "%s/%s", dir ? dir : "/tmp", name);
    return p;
}

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { put16(p, v & 0xFFFF); put16(p + 2, v >> 16); }

/* Writes a WAV file of frames x channels interleaved samples x[] in [-1, 1):
 * integer PCM of `bits` (8, 16, 24, 32) or float (32, 64), with a plain or
 * a WAVE_FORMAT_EXTENSIBLE fmt chunk, and an unknown chunk before the data. */
static void write_wav(const char *path, const double *x, size_t frames, int channels, int rate,
                      int bits, int is_float, int extensible)
{
    int bytes = bits / 8;
    uint32_t data_bytes = (uint32_t)(frames * channels * bytes);
    uint32_t fmt_len = extensible ? 40 : 16;
    uint8_t hdr[80] = { 0 };
    memcpy(hdr, "RIFF", 4);
    put32(hdr + 4, 4 + (8 + fmt_len) + 12 + (8 + data_bytes));
    memcpy(hdr + 8, "WAVEfmt ", 8);
    put32(hdr + 16, fmt_len);
    put16(hdr + 20, extensible ? 0xFFFE : is_float ? 3 : 1);
    put16(hdr + 22, (unsigned)channels);
    put32(hdr + 24, (uint32_t)rate);
    put32(hdr + 28, (uint32_t)(rate * channels * bytes));
    put16(hdr + 32, (unsigned)(channels * bytes));
    put16(hdr + 34, (unsigned)bits);
    size_t pos = 36;
    if (extensible) {
        put16(hdr + 36, 22);
        put16(hdr + 38, (unsigned)bits);                       /* valid bits */
        put32(hdr + 40, 0);                                    /* channel mask */
        put16(hdr + 44, is_float ? 3 : 1);                     /* SubFormat GUID */
        memcpy(hdr + 46, "\x00\x00\x00\x00\x10\x00\x80\x00\x00\xAA\x00\x38\x9B\x71", 14);
        pos = 60;
    }
    memcpy(hdr + pos, "junk", 4);                              /* to be skipped */
    put32(hdr + pos + 4, 3);
    memcpy(hdr + pos + 8, "abc\0", 4);                         /* 3 bytes + pad */
    memcpy(hdr + pos + 12, "data", 4);
    put32(hdr + pos + 16, data_bytes);
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL);
    if (!f)
        return;
    fwrite(hdr, 1, pos + 20, f);
    for (size_t i = 0; i < frames * (size_t)channels; i++) {
        uint8_t b[8];
        if (is_float && bits == 64) {
            uint64_t u;
            memcpy(&u, &x[i], 8);
            put32(b, (uint32_t)u);
            put32(b + 4, (uint32_t)(u >> 32));
        } else if (is_float) {
            float v = (float)x[i];
            uint32_t u;
            memcpy(&u, &v, 4);
            put32(b, u);
        } else {
            int64_t v = (int64_t)floor(x[i] * (double)(1LL << (bits - 1)));
            if (bits == 8)
                v += 128;                                      /* unsigned */
            for (int k = 0; k < bytes; k++)
                b[k] = (uint8_t)((uint64_t)v >> (8 * k));
        }
        fwrite(b, 1, (size_t)bytes, f);
    }
    fclose(f);
}

static uint8_t *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = malloc((size_t)sz);
    *len = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    return buf;
}

/* Writes a FLAC file of frames x channels interleaved 16-bit samples, the
 * simplest valid way: fixed 4096-sample blocks of VERBATIM subframes (no
 * prediction), CRCs included, so that dr_flac's path is tested without
 * shipping or generating files with external tools. */
static uint8_t crc8(const uint8_t *p, size_t n)
{
    uint8_t c = 0;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++)
            c = (uint8_t)(c & 0x80 ? (c << 1) ^ 0x07 : c << 1);
    }
    return c;
}

static uint16_t crc16(const uint8_t *p, size_t n)
{
    uint16_t c = 0;
    while (n--) {
        c ^= (uint16_t)(*p++ << 8);
        for (int k = 0; k < 8; k++)
            c = (uint16_t)(c & 0x8000 ? (c << 1) ^ 0x8005 : c << 1);
    }
    return c;
}

static void write_flac(const char *path, const int16_t *x, size_t frames, int channels, int rate)
{
    enum { BLOCK = 4096 };
    FILE *f = fopen(path, "wb");
    CHECK(f != NULL && frames < 128 * BLOCK);  /* frame numbers fit one byte */
    if (!f)
        return;
    uint8_t si[42] = { 'f', 'L', 'a', 'C', 0x80, 0, 0, 34 };   /* last block, STREAMINFO */
    si[8] = BLOCK >> 8;                                          /* min and max block size */
    si[10] = BLOCK >> 8;
    si[18] = (uint8_t)(rate >> 12);                              /* 20-bit rate, 3-bit */
    si[19] = (uint8_t)(rate >> 4);                               /* channels - 1, 5-bit */
    si[20] = (uint8_t)((rate & 15) << 4 | (channels - 1) << 1);  /* bits - 1, 36-bit */
    si[21] = (uint8_t)(15 << 4);                                 /* sample count; MD5 */
    for (int k = 0; k < 4; k++)                                  /* 0 = not given */
        si[22 + k] = (uint8_t)((uint64_t)frames >> (24 - 8 * k));
    fwrite(si, 1, sizeof si, f);

    static uint8_t buf[16 + BLOCK * 2 * 8 + 2];
    for (size_t start = 0, num = 0; start < frames; start += BLOCK, num++) {
        size_t bs = frames - start < BLOCK ? frames - start : BLOCK;
        size_t p = 0;
        buf[p++] = 0xFF;                       /* sync, fixed block size */
        buf[p++] = 0xF8;
        buf[p++] = 7 << 4;                     /* block size follows; rate from STREAMINFO */
        buf[p++] = (uint8_t)((channels - 1) << 4 | 4 << 1);  /* independent, 16 bits */
        buf[p++] = (uint8_t)num;               /* frame number (UTF-8 coded, < 128) */
        buf[p++] = (uint8_t)((bs - 1) >> 8);
        buf[p++] = (uint8_t)(bs - 1);
        buf[p] = crc8(buf, p);
        p++;
        for (int c = 0; c < channels; c++) {
            buf[p++] = 0x02;                   /* VERBATIM subframe, no wasted bits */
            for (size_t i = 0; i < bs; i++) {
                uint16_t u = (uint16_t)x[(start + i) * channels + c];
                buf[p++] = (uint8_t)(u >> 8);
                buf[p++] = (uint8_t)u;
            }
        }
        uint16_t c16 = crc16(buf, p);
        buf[p++] = (uint8_t)(c16 >> 8);
        buf[p++] = (uint8_t)c16;
        fwrite(buf, 1, p, f);
    }
    fclose(f);
}

int main(void)
{
    enum { N = 1000 };
    float pcm[N], *back;
    size_t n;
    audio_info info;
    for (int i = 0; i < N; i++)
        pcm[i] = (float)(0.5 * (i % 100) / 100.0 - 0.25);

    const char *p16 = tmppath("fkc_test16.wav");
    CHECK(wav_write_pcm16(p16, pcm, N, FKC_SAMPLE_RATE) == NULL);
    CHECK(audio_read(p16, &back, &n, &info) == NULL);
    CHECK(n == N);
    CHECK(info.sample_rate == FKC_SAMPLE_RATE && info.channels == 1);
    CHECK(info.format && strcmp(info.format, "WAV") == 0);
    double worst = 0;
    for (int i = 0; i < N; i++) {
        double d = fabs((double)back[i] - pcm[i]);
        if (d > worst)
            worst = d;
    }
    /* write truncates toward zero (x*32767) and read divides by 32768: up to
     * ~2 LSB of combined error */
    CHECK(worst <= 2.0 / 32767.0 + 1e-9);
    free(back);
    remove(p16);

    /* the writer's exact bytes: little-endian int16 of x * 32767 truncated
     * toward zero, clipped to [-1, 1]; non-finite samples become 0 */
    {
        const float x[] = { 0.5f, -0.5f, 1.5f, -2.0f, NAN, INFINITY, -INFINITY, 1e-6f,
                            -1.0f, 0.25f };
        const int16_t want[] = { 16383, -16383, 32767, -32767, 0, 0, 0, 0, -32767, 8191 };
        enum { M = sizeof want / sizeof want[0] };
        const char *pe = tmppath("fkc_testle.wav");
        CHECK(wav_write_pcm16(pe, x, M, FKC_SAMPLE_RATE) == NULL);
        FILE *f = fopen(pe, "rb");
        CHECK(f != NULL);
        uint8_t raw[44 + 2 * M + 1];
        size_t got = f ? fread(raw, 1, sizeof raw, f) : 0;
        if (f)
            fclose(f);
        CHECK(got == 44 + 2 * M);
        for (int i = 0; i < M && got == 44 + 2 * M; i++) {
            uint16_t u = (uint16_t)want[i];
            CHECK(raw[44 + 2 * i] == (u & 0xFF) && raw[45 + 2 * i] == (u >> 8));
        }
        remove(pe);
    }

    /* float32 stereo (correlated): read must downmix to the mid signal */
    {
        const char *ps = tmppath("fkc_testf32s.wav");
        FILE *f = fopen(ps, "wb");
        CHECK(f != NULL);
        uint32_t data_bytes = N * 2 * 4, byte_rate = FKC_SAMPLE_RATE * 8;
        uint8_t hdr[44];
        memcpy(hdr, "RIFF", 4);
        uint32_t riff = 36 + data_bytes;
        memcpy(hdr + 4, &riff, 4);
        memcpy(hdr + 8, "WAVEfmt ", 8);
        uint32_t sz16 = 16;
        memcpy(hdr + 16, &sz16, 4);
        uint16_t fmt = 3, ch = 2, block = 8, bits = 32;   /* IEEE float */
        memcpy(hdr + 20, &fmt, 2);
        memcpy(hdr + 22, &ch, 2);
        uint32_t sr = FKC_SAMPLE_RATE;
        memcpy(hdr + 24, &sr, 4);
        memcpy(hdr + 28, &byte_rate, 4);
        memcpy(hdr + 32, &block, 2);
        memcpy(hdr + 34, &bits, 2);
        memcpy(hdr + 36, "data", 4);
        memcpy(hdr + 40, &data_bytes, 4);
        fwrite(hdr, 1, 44, f);
        for (int i = 0; i < N; i++) {
            float l = pcm[i], r = pcm[i] * 0.8f;
            fwrite(&l, 4, 1, f);
            fwrite(&r, 4, 1, f);
        }
        fclose(f);
        CHECK(audio_read(ps, &back, &n, &info) == NULL);
        CHECK(n == N && info.channels == 2);
        CHECK_NEAR(back[10], 0.5 * ((double)pcm[10] + pcm[10] * 0.8f), 1e-6);
        /* exactly what fkc_downmix_stereo gives */
        float inter[2 * N], mono[N];
        for (int i = 0; i < N; i++) {
            inter[2 * i] = pcm[i];
            inter[2 * i + 1] = pcm[i] * 0.8f;
        }
        CHECK(fkc_downmix_stereo(inter, N, mono, NULL) == FKC_OK);
        CHECK(memcmp(mono, back, sizeof mono) == 0);
        free(back);
        remove(ps);
    }

    /* every sample format, plain and extensible: wav_parse returns the
     * samples exactly (they are multiples of 2^-7, exact in 8 bits too) */
    {
        enum { F = 64, C = 3 };
        double x[F * C];
        for (int i = 0; i < F * C; i++)
            x[i] = ((i * 37) % 256 - 128) / 128.0;
        static const struct { int bits, is_float; } fmts[] = {
            { 8, 0 }, { 16, 0 }, { 24, 0 }, { 32, 0 }, { 32, 1 }, { 64, 1 },
        };
        const char *pv = tmppath("fkc_testvar.wav");
        for (size_t k = 0; k < sizeof fmts / sizeof fmts[0]; k++) {
            for (int ext = 0; ext < 2; ext++) {
                write_wav(pv, x, F, C, 22050, fmts[k].bits, fmts[k].is_float, ext);
                size_t len, frames;
                uint8_t *buf = slurp(pv, &len);
                float *s;
                wav_info wi;
                CHECK(buf && wav_parse(buf, len, &s, &frames, &wi) == NULL);
                CHECK(frames == F && wi.channels == C && wi.sample_rate == 22050);
                CHECK(wi.bits == fmts[k].bits && wi.is_float == fmts[k].is_float);
                int same = 1;
                for (int i = 0; i < F * C && frames == F; i++)
                    same &= s[i] == (float)x[i];
                CHECK(same);
                free(s);
                free(buf);
            }
        }
        remove(pv);
    }

    /* three or more channels are averaged; 16 kHz input is not filtered */
    {
        enum { F = 1000, C = 6 };
        static double x[F * C];
        for (int i = 0; i < F; i++)
            for (int c = 0; c < C; c++)
                x[i * C + c] = ((i * (c + 3)) % 64 - 32) / 64.0;
        const char *pm = tmppath("fkc_test6ch.wav");
        write_wav(pm, x, F, C, FKC_SAMPLE_RATE, 24, 0, 1);
        CHECK(audio_read(pm, &back, &n, &info) == NULL);
        CHECK(n == F && info.channels == C);
        int same = 1;
        for (int i = 0; i < F && n == F; i++) {
            double s = 0.0;
            for (int c = 0; c < C; c++)
                s += (float)x[i * C + c];
            same &= back[i] == (float)(s / C);
        }
        CHECK(same);
        free(back);
        remove(pm);
    }

    /* other rates are converted to 16 kHz: a 1 kHz sine in 24-bit stereo at
     * 44.1 kHz comes out as the same sine (left = right: the mid signal) */
    {
        enum { F = 44100 };
        static double x[2 * F];
        for (int i = 0; i < F; i++)
            x[2 * i] = x[2 * i + 1] = 0.5 * sin(2.0 * PI * 1000.0 * i / 44100.0);
        const char *pr = tmppath("fkc_test441.wav");
        write_wav(pr, x, F, 2, 44100, 24, 0, 0);
        CHECK(audio_read(pr, &back, &n, &info) == NULL);
        CHECK(n == FKC_SAMPLE_RATE && info.sample_rate == 44100 && info.channels == 2);
        double dev = 0.0;
        for (size_t k = 1600; k + 1600 < n; k++)
            dev = fmax(dev, fabs(back[k] - 0.5 * sin(2.0 * PI * 1000.0 * (double)k /
                                                     FKC_SAMPLE_RATE)));
        CHECK(dev < 1e-4);
        free(back);
        remove(pr);
    }

    /* FLAC, 16 kHz stereo: the same samples as from a WAV file; with an
     * ID3 tag in front; and at 22.05 kHz, resampled */
    {
        enum { F = 10000 };
        static int16_t xi[2 * F];
        static double xd[2 * F];
        for (int i = 0; i < F; i++) {
            xi[2 * i] = (int16_t)(12000.0 * sin(2.0 * PI * 440.0 * i / 16000.0));
            xi[2 * i + 1] = (int16_t)(9000.0 * sin(2.0 * PI * 660.0 * i / 16000.0));
            xd[2 * i] = xi[2 * i] / 32768.0;
            xd[2 * i + 1] = xi[2 * i + 1] / 32768.0;
        }
        const char *pf = tmppath("fkc_test.flac"), *pw = tmppath("fkc_testflac.wav");
        write_flac(pf, xi, F, 2, FKC_SAMPLE_RATE);
        write_wav(pw, xd, F, 2, FKC_SAMPLE_RATE, 16, 0, 0);
        float *a, *b;
        size_t na, nb;
        CHECK(audio_read(pf, &a, &na, &info) == NULL);
        CHECK(info.format && strcmp(info.format, "FLAC") == 0 && info.channels == 2 &&
              info.sample_rate == FKC_SAMPLE_RATE);
        CHECK(audio_read(pw, &b, &nb, &info) == NULL);
        CHECK(na == F && nb == F && memcmp(a, b, F * sizeof *a) == 0);
        free(a);

        /* an ID3v2 tag (10-byte header, 5 bytes of body) before "fLaC" */
        size_t len;
        uint8_t *flac = slurp(pf, &len);
        FILE *f = fopen(pf, "wb");
        fwrite("ID3\4\0\0\0\0\0\5abcde", 1, 15, f);
        fwrite(flac, 1, len, f);
        fclose(f);
        free(flac);
        CHECK(audio_read(pf, &a, &na, &info) == NULL);
        CHECK(info.format && strcmp(info.format, "FLAC") == 0);
        CHECK(na == F && memcmp(a, b, F * sizeof *a) == 0);
        free(a);
        free(b);

        write_flac(pf, xi, F, 2, 22050);
        CHECK(audio_read(pf, &a, &na, &info) == NULL);
        CHECK(info.sample_rate == 22050 && na == (F * 16000 + 22049) / 22050);
        free(a);
        remove(pf);
        remove(pw);
    }

    /* not a WAV */
    {
        const char *pb = tmppath("fkc_testbad.wav");
        FILE *f = fopen(pb, "wb");
        fwrite("not a riff file at all........", 1, 30, f);
        fclose(f);
        CHECK(audio_read(pb, &back, &n, &info) != NULL);
        CHECK(audio_read(tmppath("fkc_test_missing.wav"), &back, &n, &info) != NULL);
        remove(pb);
        /* a RIFF/WAVE header with no fmt or data chunk */
        f = fopen(pb, "wb");
        fwrite("RIFF\x24\0\0\0WAVEjunk\x18\0\0\0........................", 1, 44, f);
        fclose(f);
        CHECK(audio_read(pb, &back, &n, &info) != NULL);
        remove(pb);
        /* unrecognised content is tried as MP3 only when named so */
        const char *pm = tmppath("fkc_testbad.mp3");
        f = fopen(pm, "wb");
        fwrite("no frame sync anywhere in here", 1, 30, f);
        fclose(f);
        const char *e1 = audio_read(pm, &back, &n, &info);
        CHECK(e1 && strstr(e1, "MP3"));
        remove(pm);
    }

    return t_done("wav");
}
