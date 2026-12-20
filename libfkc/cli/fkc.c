/* SPDX-License-Identifier: MIT
 *
 * fkc: the command-line encoder/decoder of libfkc.
 *
 *   fkc encode [-b BITS_PER_SEC] [-k PARTIALS] [-j THREADS] [--stats] input out.fkc
 *   fkc decode [--noise-gain DB] in.fkc out.wav
 *   fkc info   in.fkc
 *   fkc dump   in.fkc
 *   fkc --version
 */
#define _POSIX_C_SOURCE 200809L    /* clock_gettime */
#include "fkc.h"
#include "audio_in.h"
#include "wav.h"
#include <getopt.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DEFAULT_BITRATE 2000.0

static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + ts.tv_nsec * 1e-9;
}

static uint8_t *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    long sz = ftell(f);
    if (sz < 0) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    uint8_t *buf = malloc(sz > 0 ? (size_t)sz : 1);
    if (buf && fread(buf, 1, (size_t)sz, f) != (size_t)sz) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    *len = (size_t)sz;
    return buf;
}

static int write_file(const char *path, const uint8_t *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return -1;
    if (fwrite(data, 1, len, f) != len) {
        fclose(f);
        return -1;
    }
    return fclose(f) == 0 ? 0 : -1;
}

/* The one-line warning for a truncated stream (path: the input file; d: its
 * open decoder; data, len: the file, for the header's frame count). */
static void warn_truncated(const char *path, const fkc_decoder *d, const uint8_t *data,
                           size_t len)
{
    fkc_stream_info h;
    if (!fkc_decoder_truncated(d) || fkc_parse_header(data, len, &h) != FKC_OK)
        return;
    uint32_t kept = fkc_decoder_info(d)->nframes;
    fprintf(stderr, "fkc: warning: %s is truncated: %u of %u frames are complete, "
            "%.2f of %.2f s decoded\n", path, kept, h.nframes,
            (double)(kept - 1) * FKC_FRAME_SAMPLES / FKC_SAMPLE_RATE,
            (double)(h.nframes - 1) * FKC_FRAME_SAMPLES / FKC_SAMPLE_RATE);
}

static void usage(FILE *to)
{
    fprintf(to,
        "usage: fkc encode [-b BITS_PER_SEC] [-k PARTIALS] [-j THREADS] [--stats] input out.fkc\n"
        "       fkc decode [--noise-gain DB] in.fkc out.wav\n"
        "       fkc info   in.fkc\n"
        "       fkc dump   in.fkc\n"
        "       fkc -h | --help\n"
        "       fkc -V | --version\n"
        "\n"
        "encode reads WAV, FLAC and MP3 files with any sample rate and number of\n"
        "channels, and converts them to 16000 Hz mono. decode writes 16000 Hz mono WAV.\n"
        "\n"
        "encode options:\n"
        "  -b, --bitrate BPS   target average bit rate of the file, %d-%d bit/s\n"
        "                      (default 2000); quiet or sparse material may land below\n"
        "  -k, --partials N    partials that may sound at once, 1-%d (default: 8 per\n"
        "                      kbit/s of the bit rate, e.g. 16 at 2000 bit/s)\n"
        "  -j, --threads N     encoder worker threads (default 0: all cores)\n"
        "      --stats         print per-class bit accounting\n"
        "\n"
        "decode options:\n"
        "      --noise-gain DB gain of the noise layer in dB (default 0); -inf renders\n"
        "                      the partials only\n"
        "\n"
        "info prints the stream header; dump prints the decoded parameters, one line\n"
        "per frame. A truncated stream decodes to its complete frames, with a warning.\n",
        FKC_BITRATE_MIN, FKC_BITRATE_MAX, FKC_K_MAX);
}

static void print_stats(const fkc_enc_stats *st)
{
    double tot = 0.0;
    for (int i = 0; i < FKC_ST_COUNT; i++)
        tot += st->bits[i];
    printf("K=%d depth=%.2f dB slow_age=%d probes=%d births=%u (rebirths %u) capped bands=%u\n",
           st->K, st->depth_db, st->slow_age, st->probes, st->births, st->rebirths, st->ncap_bands);
    uint32_t nd = 0;
    for (int i = 0; i < FKC_DEATH_COUNT; i++)
        nd += st->deaths[i];
    printf("tracks=%u mean life %.2f frames; deaths=%u:", st->tracks,
           st->tracks ? (double)st->track_frames / st->tracks : 0.0, nd);
    for (int i = 0; i < FKC_DEATH_COUNT; i++)
        printf(" %s %.1f%%", fkc_death_names[i], nd ? 100.0 * st->deaths[i] / nd : 0.0);
    printf("\n");
    for (int i = 0; i < FKC_ST_COUNT; i++)
        printf("  %-9s %10.0f bits %5.1f%% %8u syms %6.3f b/sym\n",
               fkc_stat_names[i], st->bits[i],
               tot > 0 ? 100.0 * st->bits[i] / tot : 0.0, st->syms[i],
               st->syms[i] ? st->bits[i] / st->syms[i] : 0.0);
}

static int cmd_encode(int argc, char **argv)
{
    double bitrate = DEFAULT_BITRATE;
    int threads = 0, partials = 0, want_stats = 0;   /* partials 0: by the rate */
    enum { O_STATS = 256 };
    static const struct option opts[] = {
        { "bitrate", required_argument, NULL, 'b' },
        { "partials", required_argument, NULL, 'k' },
        { "threads", required_argument, NULL, 'j' },
        { "stats", no_argument, NULL, O_STATS },
        { 0 },
    };
    int ch;
    while ((ch = getopt_long(argc, argv, "b:k:j:", opts, NULL)) != -1) {
        char *end;
        switch (ch) {
        case 'b':
            bitrate = strtod(optarg, &end);
            if (end == optarg || *end) {
                fprintf(stderr, "fkc: bad bitrate '%s'\n", optarg);
                return 2;
            }
            break;
        case 'k': {
            long v = strtol(optarg, &end, 10);
            if (end == optarg || *end || v < 1 || v > FKC_K_MAX) {
                fprintf(stderr, "fkc: bad partial count '%s' (1-%d)\n", optarg, FKC_K_MAX);
                return 2;
            }
            partials = (int)v;
            break;
        }
        case 'j': {
            long v = strtol(optarg, &end, 10);
            if (end == optarg || *end || v < 0 || v > 1024) {
                fprintf(stderr, "fkc: bad thread count '%s'\n", optarg);
                return 2;
            }
            threads = (int)v;
            break;
        }
        case O_STATS: want_stats = 1; break;
        default: usage(stderr); return 2;
        }
    }
    if (argc - optind != 2) {
        usage(stderr);
        return 2;
    }
    const char *in = argv[optind], *outp = argv[optind + 1];
    if (!(bitrate >= FKC_BITRATE_MIN && bitrate <= FKC_BITRATE_MAX)) {
        fprintf(stderr, "fkc: bitrate %.0f is outside the supported %d-%d bit/s range\n",
                bitrate, FKC_BITRATE_MIN, FKC_BITRATE_MAX);
        return 2;
    }

    float *pcm;
    size_t n;
    audio_info info;
    const char *rerr = audio_read(in, &pcm, &n, &info);
    if (rerr) {
        fprintf(stderr, "fkc: %s: %s\n", in, rerr);
        return 1;
    }
    /* say so when the input was converted by more than a stereo downmix */
    if (info.channels > 2)
        fprintf(stderr, "fkc: %s: mixed %d channels to mono\n", in, info.channels);
    if (info.sample_rate != FKC_SAMPLE_RATE)
        fprintf(stderr, "fkc: %s: resampled from %d Hz to %d Hz\n", in, info.sample_rate,
                FKC_SAMPLE_RATE);
    if (n < FKC_MIN_INPUT_SAMPLES) {
        fprintf(stderr, "fkc: %s: input too short to encode (%zu samples; at least %d, %d ms)\n",
                in, n, FKC_MIN_INPUT_SAMPLES, FKC_MIN_INPUT_SAMPLES * 1000 / FKC_SAMPLE_RATE);
        free(pcm);
        return 1;
    }

    fkc_enc_params p;
    fkc_enc_params_default(&p);
    fkc_enc_stats stats = {0};
    p.bitrate_bps = bitrate;
    p.max_partials = partials;
    p.nthreads = threads;
    if (want_stats)
        p.stats = &stats;

    double t0 = now_s();
    uint8_t *data;
    size_t len;
    fkc_status st = fkc_encode(pcm, n, &p, &data, &len);
    double dt = now_s() - t0;
    if (st != FKC_OK) {
        fprintf(stderr, "fkc: encode: %s\n", fkc_strerror(st));
        free(pcm);
        return 1;
    }
    if (write_file(outp, data, len) != 0) {
        perror(outp);
        fkc_free(data);
        free(pcm);
        return 1;
    }
    double secs = (double)n / FKC_SAMPLE_RATE;
    printf("%zu bytes, %.0f bit/s, encode %.1fx realtime\n",
           len, 8.0 * (double)len / secs, secs / dt);
    if (want_stats) {
        print_stats(&stats);
    }
    fkc_free(data);
    free(pcm);
    return 0;
}

static int cmd_decode(int argc, char **argv)
{
    double noise_db = 0.0;
    static const struct option opts[] = {
        { "noise-gain", required_argument, NULL, 'g' },
        { 0 },
    };
    int ch;
    while ((ch = getopt_long(argc, argv, "", opts, NULL)) != -1) {
        if (ch != 'g') {
            usage(stderr);
            return 2;
        }
        char *end;
        noise_db = strtod(optarg, &end);
        if (end == optarg || *end || isnan(noise_db) || noise_db == INFINITY) {
            fprintf(stderr, "fkc: bad noise gain '%s' (a number of dB, or -inf)\n", optarg);
            return 2;
        }
    }
    if (argc - optind != 2) {
        usage(stderr);
        return 2;
    }
    const char *in = argv[optind], *outp = argv[optind + 1];

    size_t len;
    uint8_t *data = read_file(in, &len);
    if (!data) {
        perror(in);
        return 1;
    }
    double t0 = now_s();
    float *pcm = NULL;
    size_t n = 0;
    fkc_decoder *d;
    fkc_status st = fkc_decoder_open(data, len, &d);
    if (st == FKC_OK)
        warn_truncated(in, d, data, len);
    free(data);
    if (st == FKC_OK) {
        if (fkc_decoder_set_noise_gain(d, noise_db) != FKC_OK) {
            fprintf(stderr, "fkc: noise gain %g dB is out of range\n", noise_db);
            fkc_decoder_close(d);
            return 2;
        }
        n = (size_t)fkc_decoder_total_samples(d);
        pcm = malloc((n ? n : 1) * sizeof(float));
        if (!pcm)
            st = FKC_E_NOMEM;
        for (uint32_t f = 0; st == FKC_OK && f < fkc_decoder_total_frames(d); f++)
            st = fkc_decoder_decode_frame(d, pcm + (size_t)f * FKC_FRAME_SAMPLES);
        fkc_decoder_close(d);
        if (st != FKC_OK) {
            free(pcm);
            pcm = NULL;
        }
    }
    double dt = now_s() - t0;
    if (st != FKC_OK) {
        fprintf(stderr, "fkc: decode: %s\n", fkc_strerror(st));
        return 1;
    }
    const char *werr = wav_write_pcm16(outp, pcm, n, FKC_SAMPLE_RATE);
    free(pcm);
    if (werr) {
        fprintf(stderr, "fkc: %s: %s\n", outp, werr);
        return 1;
    }
    double secs = (double)n / FKC_SAMPLE_RATE;
    printf("decoded %.1fs in %.2fs (%.0fx realtime)\n", secs, dt,
           dt > 0 ? secs / dt : 0.0);
    return 0;
}

static int cmd_info(int argc, char **argv)
{
    if (argc - optind != 1) {
        usage(stderr);
        return 2;
    }
    size_t len;
    uint8_t *data = read_file(argv[optind], &len);
    if (!data) {
        perror(argv[optind]);
        return 1;
    }
    fkc_stream_info h;
    fkc_status st = fkc_parse_header(data, len, &h);
    if (st != FKC_OK) {
        fprintf(stderr, "fkc: %s\n", fkc_strerror(st));
        free(data);
        return 1;
    }
    double secs = (double)(h.nframes - 1) * FKC_FRAME_SAMPLES / FKC_SAMPLE_RATE;
    printf("fkc stream, format version %d\n", h.version);
    printf("  slots (K)     %d\n", h.K);
    printf("  frames        %u (%.1f s at %d Hz mono)\n", h.nframes, secs,
           FKC_SAMPLE_RATE);
    printf("  bit rate      %.2f kbit/s\n",
           secs > 0 ? 8.0 * (double)len / secs / 1000.0 : 0.0);
    printf("  slow age      %d\n", h.slow_age);
    printf("  level boost   %.1f dB\n", h.gain_q / 2.0);
    /* the body is decoded to find a truncation */
    fkc_decoder *d;
    st = fkc_decoder_open(data, len, &d);
    if (st == FKC_OK) {
        warn_truncated(argv[optind], d, data, len);
        fkc_decoder_close(d);
    } else if (st == FKC_E_TRUNCATED) {
        fprintf(stderr, "fkc: warning: %s is truncated: fewer than 2 of %u frames are "
                "complete, nothing to decode\n", argv[optind], h.nframes);
    } else {
        fprintf(stderr, "fkc: %s\n", fkc_strerror(st));
    }
    free(data);
    return st == FKC_OK ? 0 : 1;
}

/* One line per parameter frame:
 *   t  n0..n10  then (slot qf qa born) for every active slot */
static int cmd_dump(int argc, char **argv)
{
    if (argc - optind != 1) {
        usage(stderr);
        return 2;
    }
    size_t len;
    uint8_t *data = read_file(argv[optind], &len);
    if (!data) {
        perror(argv[optind]);
        return 1;
    }
    fkc_decoder *d;
    fkc_status st = fkc_decoder_open(data, len, &d);
    if (st == FKC_OK)
        warn_truncated(argv[optind], d, data, len);
    free(data);
    if (st != FKC_OK) {
        fprintf(stderr, "fkc: %s\n", fkc_strerror(st));
        return 1;
    }
    const fkc_stream_info *h = fkc_decoder_info(d);
    const int16_t *qf, *qa, *qn;
    const uint8_t *bn;
    fkc_decoder_params(d, &qf, &qa, &bn, &qn);
    printf("# K=%d nframes=%u gain_q=%d\n", h->K, h->nframes, h->gain_q);
    for (uint32_t t = 0; t < h->nframes; t++) {
        printf("%u", t);
        for (int b = 0; b < FKC_NOISE_BANDS; b++)
            printf(" %d", qn[(size_t)t * FKC_NOISE_BANDS + b]);
        for (int s = 0; s < h->K; s++) {
            size_t i = (size_t)t * h->K + s;
            if (qa[i] > FKC_QA_INACTIVE)
                printf(" %d %d %d %d", s, qf[i], qa[i], bn[i]);
        }
        putchar('\n');
    }
    fkc_decoder_close(d);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        usage(stderr);
        return 2;
    }
    const char *cmd = argv[1];
    /* getopt scans argv[1:]; shift the subcommand out */
    optind = 2;
    int rc = -1;
    if (strcmp(cmd, "encode") == 0)
        rc = cmd_encode(argc, argv);
    else if (strcmp(cmd, "decode") == 0)
        rc = cmd_decode(argc, argv);
    else if (strcmp(cmd, "info") == 0)
        rc = cmd_info(argc, argv);
    else if (strcmp(cmd, "dump") == 0)
        rc = cmd_dump(argc, argv);
    if (rc >= 0)
        return rc;
    if (strcmp(cmd, "--help") == 0 || strcmp(cmd, "-h") == 0) {
        usage(stdout);
        return 0;
    }
    if (strcmp(cmd, "--version") == 0 || strcmp(cmd, "-V") == 0) {
        printf("fkc %s\n", fkc_version());
        return 0;
    }
    fprintf(stderr, "fkc: unknown command '%s'\n", cmd);
    usage(stderr);
    return 2;
}
