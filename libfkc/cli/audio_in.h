/* SPDX-License-Identifier: MIT
 *
 * The fkc tool's input: reads a WAV, FLAC or MP3 file and turns it into
 * what the encoder takes, mono float samples at FKC_SAMPLE_RATE (16 kHz).
 *
 * - The format is recognised from the first bytes of the file ("RIFF"/"WAVE",
 *   "fLaC" or Ogg FLAC, an ID3 tag or an MPEG audio frame header); a file
 *   that has none of these is tried as MP3 when its name ends in ".mp3".
 * - Channels are mixed to mono first: stereo with fkc_downmix_stereo, which
 *   avoids the cancellation a plain average gives on out-of-phase channels;
 *   three or more channels by averaging them with equal weights (an LFE
 *   channel included).
 * - Then any other sample rate is converted to 16 kHz (resample.h).
 *
 * A 16 kHz mono or stereo WAV file therefore reaches the encoder exactly as
 * it is in the file (after conversion to float), with no filtering.
 */
#ifndef FKC_CLI_AUDIO_IN_H
#define FKC_CLI_AUDIO_IN_H

#include <stddef.h>

typedef struct {
    const char *format;      /* "WAV", "FLAC" or "MP3" */
    int sample_rate;         /* of the file */
    int channels;            /* of the file */
} audio_info;

/* Reads path as mono float PCM at FKC_SAMPLE_RATE into *pcm (malloc'd, the
 * caller frees) of *n samples, and describes the file in *info. Returns NULL
 * on success and a static error message otherwise. */
const char *audio_read(const char *path, float **pcm, size_t *n, audio_info *info);

#endif
