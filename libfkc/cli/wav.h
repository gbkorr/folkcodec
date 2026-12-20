/* SPDX-License-Identifier: MIT
 *
 * Minimal RIFF/WAVE reader and writer for the fkc command-line tool.
 *
 * Reader: integer PCM of 1 to 32 bits (8 bits and fewer unsigned, more
 * signed) and IEEE float of 32 or 64 bits, plain or WAVE_FORMAT_EXTENSIBLE,
 * any sample rate and channel count. Unknown chunks are skipped; a data chunk
 * that overruns the file is clamped. Integer samples are scaled by
 * 1 / 2^(container bits - 1).
 * Writer: 16-bit PCM (clip to [-1, 1], scale by 32767, truncate toward zero).
 *
 * Both functions return NULL on success and a static error message
 * otherwise.
 */
#ifndef FKC_CLI_WAV_H
#define FKC_CLI_WAV_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int sample_rate;
    int channels;
    int bits;                /* bits per sample: the container size */
    int is_float;
} wav_info;

/* Parses the WAV file in buf[0..len) into *samples (malloc'd, the caller
 * frees): *frames frames of info->channels interleaved samples. */
const char *wav_parse(const uint8_t *buf, size_t len, float **samples, size_t *frames,
                      wav_info *info);

/* Writes n mono samples as a 16-bit PCM WAV file. */
const char *wav_write_pcm16(const char *path, const float *pcm, size_t n, int sample_rate);

#endif
