/* SPDX-License-Identifier: MIT
 *
 * The deterministic synthetic test signal of the conformance vectors: 9 s
 * of mono 16 kHz int16 audio made with integer arithmetic only (32-bit phase
 * accumulators, a quarter-wave sine table given as literals with linear
 * interpolation, a linear congruential generator for noise, integer
 * envelopes; divisions truncate toward zero as C99 defines), so it is the
 * same on every platform. synth_to_float() scales it to float exactly.
 *
 * Sections (s):
 *   0.00-2.40  a harmonic voice (196, 196, 220 Hz; 10 harmonics, 5.5 Hz
 *              vibrato) with pauses of 100, 250 and 400 ms; harmonic 7 is
 *              detuned, drifting out of the harmonic series in the first
 *              phrase (lock entry and exit; re-births after the pauses)
 *   2.40-3.80  eight decaying plucks with pitch changes, 7 harmonics each,
 *              up to three ringing at once (onsets, evictions)
 *   3.80-5.20  noise bursts: a sudden loud burst (clipped noise deltas), a
 *              level step down, high-passed noise, a fade in and out
 *   5.20-6.60  five steady inharmonic partials, a fast upward glide over
 *              three octaves (frequency deltas at their limit) and a slow
 *              downward glide (free tracks)
 *   6.60-7.60  a dense chord: three notes of 10 harmonics, 30 partials
 *              (the slot cap)
 *   7.60-9.00  a quiet voice around -50 dBFS
 * plus a 97 Hz drone from 0 to 7.6 s and a noise floor at about -70 dBFS
 * throughout. The quiet variant is the whole signal 30 dB down (the encoder
 * then boosts it: gain_q > 0).
 */
#ifndef FKC_SYNTH_SIGNAL_H
#define FKC_SYNTH_SIGNAL_H

#include <stddef.h>
#include <stdint.h>

#define SYN_SR      16000
#define SYN_SAMPLES (9 * SYN_SR)
#define SYN_MS(x)   ((int32_t)(x) * (SYN_SR / 1000))    /* milliseconds to samples */

/* round(32767 * sin(2 pi i / 1024)), i = 0 .. 256: a quarter wave */
static const int16_t syn_qsin[257] = {
        0,   201,   402,   603,   804,  1005,  1206,  1407,  1608,  1809,  2009,  2210,
     2410,  2611,  2811,  3012,  3212,  3412,  3612,  3811,  4011,  4210,  4410,  4609,
     4808,  5007,  5205,  5404,  5602,  5800,  5998,  6195,  6393,  6590,  6786,  6983,
     7179,  7375,  7571,  7767,  7962,  8157,  8351,  8545,  8739,  8933,  9126,  9319,
     9512,  9704,  9896, 10087, 10278, 10469, 10659, 10849, 11039, 11228, 11417, 11605,
    11793, 11980, 12167, 12353, 12539, 12725, 12910, 13094, 13279, 13462, 13645, 13828,
    14010, 14191, 14372, 14553, 14732, 14912, 15090, 15269, 15446, 15623, 15800, 15976,
    16151, 16325, 16499, 16673, 16846, 17018, 17189, 17360, 17530, 17700, 17869, 18037,
    18204, 18371, 18537, 18703, 18868, 19032, 19195, 19357, 19519, 19680, 19841, 20000,
    20159, 20317, 20475, 20631, 20787, 20942, 21096, 21250, 21403, 21554, 21705, 21856,
    22005, 22154, 22301, 22448, 22594, 22739, 22884, 23027, 23170, 23311, 23452, 23592,
    23731, 23870, 24007, 24143, 24279, 24413, 24547, 24680, 24811, 24942, 25072, 25201,
    25329, 25456, 25582, 25708, 25832, 25955, 26077, 26198, 26319, 26438, 26556, 26674,
    26790, 26905, 27019, 27133, 27245, 27356, 27466, 27575, 27683, 27790, 27896, 28001,
    28105, 28208, 28310, 28411, 28510, 28609, 28706, 28803, 28898, 28992, 29085, 29177,
    29268, 29358, 29447, 29534, 29621, 29706, 29791, 29874, 29956, 30037, 30117, 30195,
    30273, 30349, 30424, 30498, 30571, 30643, 30714, 30783, 30852, 30919, 30985, 31050,
    31113, 31176, 31237, 31297, 31356, 31414, 31470, 31526, 31580, 31633, 31685, 31736,
    31785, 31833, 31880, 31926, 31971, 32014, 32057, 32098, 32137, 32176, 32213, 32250,
    32285, 32318, 32351, 32382, 32412, 32441, 32469, 32495, 32521, 32545, 32567, 32589,
    32609, 32628, 32646, 32663, 32678, 32692, 32705, 32717, 32728, 32737, 32745, 32752,
    32757, 32761, 32765, 32766, 32767,
};

/* Entry i (0 .. 1023) of the full sine table. */
static inline int32_t syn_tab(uint32_t i)
{
    uint32_t r = i & 255;
    switch (i >> 8) {
    case 0:  return syn_qsin[r];
    case 1:  return syn_qsin[256 - r];
    case 2:  return -syn_qsin[r];
    default: return -syn_qsin[256 - r];
    }
}

/* 32767 sin(2 pi ph / 2^32), interpolated linearly between table entries. */
static inline int32_t syn_sin(uint32_t ph)
{
    uint32_t i = ph >> 22, frac = (ph >> 6) & 0xFFFF;
    int32_t a = syn_tab(i), b = syn_tab((i + 1) & 1023);
    return a + (int32_t)(((int64_t)(b - a) * (int64_t)frac) / 65536);
}

/* The phase increment per sample of a frequency in millihertz. */
static inline uint32_t syn_inc(uint32_t mhz)
{
    return (uint32_t)(((uint64_t)mhz << 32) / ((uint64_t)SYN_SR * 1000u));
}

/* v * g / 32768 for a gain g in 0 .. 32768. */
static inline int32_t syn_gain(int32_t v, int32_t g)
{
    return (int32_t)(((int64_t)v * g) / 32768);
}

/* A partial of amplitude amp (int16 units) at phase ph. */
static inline int32_t syn_part(uint32_t ph, int32_t amp)
{
    return (int32_t)(((int64_t)amp * syn_sin(ph)) / 32767);
}

/* A linear envelope (0 .. 32768) on samples a .. b - 1: a rise over att
 * samples, a fall over rel samples. */
static inline int32_t syn_env(int32_t n, int32_t a, int32_t b, int32_t att, int32_t rel)
{
    if (n < a || n >= b)
        return 0;
    if (n < a + att)
        return (int32_t)((int64_t)(n - a) * 32768 / att);
    if (n >= b - rel)
        return (int32_t)((int64_t)(b - n) * 32768 / rel);
    return 32768;
}

/* The next value of a 32-bit linear congruential generator. */
static inline uint32_t syn_lcg(uint32_t *s)
{
    *s = *s * 1664525u + 1013904223u;
    return *s;
}

/* Fills out[0 .. SYN_SAMPLES) with the signal; quiet = 1 gives the variant
 * 30 dB down (1/32). */
static inline void synth_signal(int16_t *out, int quiet)
{
    /* voice phrases: start, end (samples), f0 (mHz), amplitude of harmonic 1 */
    static const int32_t phr[4][4] = {
        { 0,           SYN_MS(700),  196000, 9830 },
        { SYN_MS(800), SYN_MS(1400), 196000, 9830 },
        { SYN_MS(1650), SYN_MS(2000), 220000, 9830 },
        { SYN_MS(7700), SYN_MS(8800), 175000, 100 },
    };
    static const uint32_t pluck_mhz[8] = { 261626, 329628, 391995, 293665,
                                           440000, 349228, 523251, 246942 };
    static const uint32_t inh_mhz[5] = { 313000, 541000, 937000, 1471000, 2203000 };
    static const uint32_t chord_mhz[3] = { 261626, 329628, 391995 };

    uint32_t lcg = 12345u, floor_lcg = 777u, lfo = 0, drone = 0;
    uint32_t vph[10] = {0};
    uint32_t pph[3][7] = {{0}}, pinc[3] = {0};
    int32_t penv[3] = {0};
    uint32_t iph[5] = {0}, gph = 0, ginc = 0, dph = 0, dinc = 0;
    uint32_t cph[3][10] = {{0}};
    int32_t lp = 0;

    for (int32_t n = 0; n < SYN_SAMPLES; n++) {
        int32_t acc = 0;

        /* drone and noise floor */
        acc += syn_gain(syn_part(drone, 2600), syn_env(n, 0, SYN_MS(7600), 800, 1600));
        drone += syn_inc(97000);
        acc += (int32_t)(syn_lcg(&floor_lcg) >> 28) - 8;

        /* voice, with vibrato: +-1.5 % at 5.5 Hz */
        int32_t lfov = syn_sin(lfo);
        lfo += syn_inc(5500);
        for (int p = 0; p < 4; p++) {
            int32_t e = syn_env(n, phr[p][0], phr[p][1], 240, 400);
            if (!e)
                continue;
            uint32_t inc0 = syn_inc((uint32_t)phr[p][2]);
            uint32_t inc = inc0 + (uint32_t)(((int64_t)inc0 * lfov * 15) / (32768 * 1000));
            /* harmonic 7 is sharp: 7.06 x f0, drifting to 7.24 x f0 over the
             * first phrase (0.9 to 3.5 grid steps off the series) */
            int32_t det = p == 0 ? 60 + (int32_t)((int64_t)180 * n / phr[0][1]) : 60;
            int nh = p == 3 ? 6 : 10;
            for (int h = 1; h <= nh; h++) {
                acc += syn_gain(syn_part(vph[h - 1], phr[p][3] / h), e);
                uint32_t hi = inc * (uint32_t)h;
                if (h == 7)
                    hi += (uint32_t)(((uint64_t)inc * (uint32_t)det) / 1000);
                vph[h - 1] += hi;
            }
        }

        /* plucks every 175 ms from 2.4 s, three voices, decaying */
        if (n >= SYN_MS(2400) && n < SYN_MS(3800)) {
            int32_t k = (n - SYN_MS(2400)) / SYN_MS(175);
            if ((n - SYN_MS(2400)) % SYN_MS(175) == 0) {
                int v = k % 3;
                pinc[v] = syn_inc(pluck_mhz[k]);
                penv[v] = 32768;
            }
            int32_t fade = syn_env(n, SYN_MS(2400), SYN_MS(3800), 1, 800);
            for (int v = 0; v < 3; v++) {
                if (!penv[v])
                    continue;
                for (int h = 1; h <= 7; h++) {
                    acc += syn_gain(syn_gain(syn_part(pph[v][h - 1], 12000 / h), penv[v]), fade);
                    pph[v][h - 1] += pinc[v] * (uint32_t)h;
                }
                penv[v] -= penv[v] * 16 / 65536 + 1;             /* tau about 0.25 s */
                if (penv[v] < 0)
                    penv[v] = 0;
            }
        }

        /* noise bursts */
        int32_t x = (int32_t)(syn_lcg(&lcg) >> 16) - 32768;
        lp += (x - lp) / 4;
        if (n >= SYN_MS(3800) && n < SYN_MS(4100))
            acc += syn_gain(lp, 8000);
        else if (n >= SYN_MS(4100) && n < SYN_MS(4300))
            acc += syn_gain(lp, 1000);
        else if (n >= SYN_MS(4300) && n < SYN_MS(4600))
            acc += syn_gain(x - lp, 2500);
        else if (n >= SYN_MS(4600) && n < SYN_MS(5000))
            acc += syn_gain(syn_gain(lp, 6000), syn_env(n, SYN_MS(4600), SYN_MS(5000), 4000, 2400));

        /* steady inharmonic partials and two glides */
        int32_t ie = syn_env(n, SYN_MS(5200), SYN_MS(6600), 320, 800);
        if (ie)
            for (int i = 0; i < 5; i++) {
                acc += syn_gain(syn_part(iph[i], 2600), ie);
                iph[i] += syn_inc(inh_mhz[i]);
            }
        if (n == SYN_MS(5400))
            ginc = syn_inc(300000);
        int32_t ge = syn_env(n, SYN_MS(5400), SYN_MS(6200), 160, 800);
        if (ge) {
            acc += syn_gain(syn_part(gph, 5000), ge);
            gph += ginc;
            if (n < SYN_MS(5900))                  /* x 8 over 0.5 s */
                ginc += (uint32_t)(((uint64_t)ginc * 4362u) >> 24);
        }
        if (n == SYN_MS(6200))
            dinc = syn_inc(1800000);
        int32_t de = syn_env(n, SYN_MS(6200), SYN_MS(6600), 320, 800);
        if (de) {
            acc += syn_gain(syn_part(dph, 4000), de);
            dph += dinc;
            dinc -= (uint32_t)(((uint64_t)dinc * 1063u) >> 24);   /* x 2/3 over 0.4 s */
        }

        /* the chord */
        int32_t ce = syn_env(n, SYN_MS(6600), SYN_MS(7600), 480, 1600);
        if (ce)
            for (int c = 0; c < 3; c++)
                for (int h = 1; h <= 10; h++) {
                    acc += syn_gain(syn_part(cph[c][h - 1], 1500 / h + 250), ce);
                    cph[c][h - 1] += syn_inc(chord_mhz[c]) * (uint32_t)h;
                }

        if (quiet)
            acc /= 32;
        out[n] = (int16_t)(acc > 32767 ? 32767 : acc < -32768 ? -32768 : acc);
    }
}

/* The int16 signal as float samples, x / 32768 (exact). */
static inline void synth_to_float(const int16_t *x, float *y, size_t n)
{
    for (size_t i = 0; i < n; i++)
        y[i] = (float)x[i] / 32768.0f;
}

#endif
