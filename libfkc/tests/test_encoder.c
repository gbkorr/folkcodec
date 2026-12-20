/* SPDX-License-Identifier: MIT
 *
 * The encoder on a synthetic mix: argument checks (input length limits, non-finite
 * samples, rate range, slot cap, reserved fields; the input buffer stays untouched), huge finite samples
 * (accepted, finite output), and it round-trips
 * (header, length, level),
 * lands within 3 % of its target rate at 1250 / 1500 / 2000 bit/s, is
 * deterministic across thread counts and with or without stats, and spends
 * more at a higher target, with the slot cap the rate gives (fkc_default_partials);
 * at 3000 the file may land below the target (allowed: -b is a target the file may
 * undershoot), never above. Also the parameter defaults and the version.
 */
#include "fkc.h"
#include "test_util.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { SR = 16000, N = SR * 8 };
static const double PI = 3.14159265358979323846;   /* M_PI is not ISO C */

/* Two vibrato voices (14 and 10 harmonics, 1/h rolloff), a plucked
 * accompaniment every 0.5 s, a pause and a faint noise floor. */
static void synth(float *x)
{
    unsigned s = 7;
    double p1 = 0.0, p2 = 0.0;
    for (int i = 0; i < N; i++) {
        double t = (double)i / SR;
        double f1 = 196.0 * pow(2.0, 0.05 * sin(2 * PI * 5.3 * t) + (t > 4.0 ? 2.0 / 12 : 0.0));
        double f2 = 330.0 * pow(2.0, 0.04 * sin(2 * PI * 4.7 * t + 1.0));
        p1 += 2 * PI * f1 / SR;
        p2 += 2 * PI * f2 / SR;
        double v = 0.0;
        if (t < 5.5 || t > 6.2) {
            for (int h = 1; h <= 14; h++)
                v += 0.08 / h * sin(h * p1);
            for (int h = 1; h <= 10; h++)
                v += 0.05 / h * sin(h * p2 + 0.3 * h);
        }
        double tp = fmod(t, 0.5);
        double fp = 110.0 * (1 + ((int)(t / 0.5) % 3));
        for (int h = 1; h <= 6; h++)
            v += 0.06 / h * exp(-6.0 * tp) * sin(2 * PI * h * fp * tp);
        s = s * 1103515245u + 12345u;
        v += 0.01 * ((double)(s >> 8) / (1u << 24) - 0.5);
        x[i] = (float)v;
    }
}

static double rate_of(size_t len)
{
    return 8.0 * (double)len / ((double)N / SR);
}

int main(void)
{
    CHECK(strcmp(fkc_version(), "1.2.1") == 0);
    /* the default slot cap: 8 per kbit/s, rounded, the rate clamped to its range */
    CHECK(fkc_default_partials(1500) == 12 && fkc_default_partials(2000) == 16);
    CHECK(fkc_default_partials(3000) == 24 && fkc_default_partials(4000) == 32);
    CHECK(fkc_default_partials(2500) == 20 && fkc_default_partials(1062) == 8);
    CHECK(fkc_default_partials(500) == 8 && fkc_default_partials(1e6) == 64);
    fkc_enc_params p;
    fkc_enc_params_default(&p);
    CHECK_EQD(p.bitrate_bps, 2000.0);
    CHECK(p.max_partials == 0 && p.nthreads == 0 && p.stats == NULL);
    for (size_t i = 0; i < sizeof p.reserved / sizeof p.reserved[0]; i++)
        CHECK(p.reserved[i] == 0);

    float *x = malloc(N * sizeof *x), *x0 = malloc(N * sizeof *x0);
    synth(x);
    memcpy(x0, x, N * sizeof *x);
    uint8_t *c;
    size_t lc;
    p.bitrate_bps = 999.0;
    CHECK(fkc_encode(x, N, &p, &c, &lc) == FKC_E_ARG);
    p.bitrate_bps = 8001.0;
    CHECK(fkc_encode(x, N, &p, &c, &lc) == FKC_E_ARG);
    p.bitrate_bps = NAN;
    CHECK(fkc_encode(x, N, &p, &c, &lc) == FKC_E_ARG);
    p.bitrate_bps = 2000.0;
    p.max_partials = FKC_K_MAX + 1;
    CHECK(fkc_encode(x, N, &p, &c, &lc) == FKC_E_ARG);
    p.max_partials = 0;
    p.reserved[7] = 1;                          /* a parameter of a later version */
    CHECK(fkc_encode(x, N, &p, &c, &lc) == FKC_E_ARG);
    p.reserved[7] = 0;
    CHECK(fkc_encode(x, FKC_MIN_INPUT_SAMPLES - 1, NULL, &c, &lc) == FKC_E_ARG);
    /* the length is checked before any sample is read */
    CHECK(fkc_encode(x, FKC_MAX_INPUT_SAMPLES + 1, NULL, &c, &lc) == FKC_E_ARG);
    CHECK(FKC_MAX_INPUT_SAMPLES == (size_t)320 * 4194304 - 1);
    CHECK(fkc_encode(NULL, N, NULL, &c, &lc) == FKC_E_ARG);
    x[1234] = NAN;
    CHECK(fkc_encode(x, N, NULL, &c, &lc) == FKC_E_ARG);
    x[1234] = INFINITY;
    CHECK(fkc_encode(x, N, NULL, &c, &lc) == FKC_E_ARG);
    x[1234] = x0[1234];
    /* huge finite samples are accepted (they clip in effect) and decode to
     * finite output; their analysis powers overflow to infinity, so this
     * also exercises the encoder's saturating float-to-int conversions (run
     * it under -fsanitize=float-cast-overflow) */
    {
        enum { NH = SR };
        static const double amp[] = { 1e10, 1e20, 1e30, 3.4e38 };
        float *xh = malloc(NH * sizeof *xh);
        for (int k = 0; k < 4; k++) {
            for (int i = 0; i < NH; i++)
                xh[i] = (float)(amp[k] * (k == 3 ? (i & 1 ? 1.0 : -1.0) : sin(0.1 * i)));
            fkc_enc_params q;
            fkc_enc_params_default(&q);
            q.nthreads = 1;
            uint8_t *ch;
            size_t lh;
            CHECK(fkc_encode(xh, NH, &q, &ch, &lh) == FKC_OK);
            float *yh;
            size_t nh;
            CHECK(fkc_decode_all(ch, lh, &yh, &nh) == FKC_OK);
            int bad = 0;
            for (size_t i = 0; i < nh; i++)
                bad += !(fabsf(yh[i]) <= 1.0f);
            CHECK(bad == 0);
            fkc_free(yh);
            fkc_free(ch);
        }
        free(xh);
    }
    /* the shortest input; p == NULL is the defaults */
    CHECK(fkc_encode(x, FKC_MIN_INPUT_SAMPLES, NULL, &c, &lc) == FKC_OK);
    float *y0;
    size_t n0;
    CHECK(fkc_decode_all(c, lc, &y0, &n0) == FKC_OK && n0 == 2 * FKC_FRAME_SAMPLES);
    fkc_free(y0);
    fkc_free(c);

    static const double targets[] = { 1250.0, 1500.0, 2000.0, 3000.0 };
    double prev = 0.0;
    for (int k = 0; k < 4; k++) {
        fkc_enc_params q;
        fkc_enc_params_default(&q);
        q.bitrate_bps = targets[k];
        q.nthreads = 1;
        uint8_t *a, *b;
        size_t la, lb;
        CHECK(fkc_encode(x, N, &q, &a, &la) == FKC_OK);
        q.nthreads = 4;
        fkc_enc_stats st;
        memset(&st, 0xa5, sizeof st);
        q.stats = &st;
        CHECK(fkc_encode(x, N, &q, &b, &lb) == FKC_OK);
        CHECK(la == lb && memcmp(a, b, la) == 0);
        CHECK(memcmp(x, x0, N * sizeof *x) == 0);        /* input untouched */
        CHECK(st.K == fkc_default_partials(targets[k]) && st.probes >= 1 && st.probes <= 24);
        CHECK(st.slow_age == (targets[k] < 5000.0 ? 1 : 255));
        for (size_t i = 0; i < sizeof st.reserved / sizeof st.reserved[0]; i++)
            CHECK(st.reserved[i] == 0);
        double bits = 0.0;
        for (int i = 0; i < FKC_ST_COUNT; i++)
            bits += st.bits[i];
        CHECK(fabs(bits / 8.0 - (double)(la - FKC_HEADER_BYTES)) < 0.02 * la + 8.0);
        double r = rate_of(la);
        int ok = targets[k] < 3000.0 ? fabs(r / targets[k] - 1.0) <= 0.03
                                     : r <= 1.03 * targets[k];
        if (!ok)
            fprintf(stderr, "target %.0f: %.1f bit/s\n", targets[k], r);
        CHECK(ok);
        CHECK(r > prev);
        prev = r;

        fkc_stream_info h;
        CHECK(fkc_parse_header(a, la, &h) == FKC_OK);
        CHECK(h.K == fkc_default_partials(targets[k]));
        float *y;
        size_t n;
        CHECK(fkc_decode_all(a, la, &y, &n) == FKC_OK);
        CHECK(n % FKC_FRAME_SAMPLES == 0 && labs((long)n - (long)N) <= 2 * FKC_FRAME_SAMPLES);
        double ex = 0.0, ey = 0.0, pk = 0.0;
        for (size_t i = 0; i < n && i < N; i++) {
            ex += (double)x[i] * x[i];
            ey += (double)y[i] * y[i];
            if (fabs(y[i]) > pk)
                pk = fabs(y[i]);
        }
        double ddb = 10.0 * log10((ey + 1e-20) / (ex + 1e-20));
        CHECK(fabs(ddb) < 6.0);
        CHECK(pk < 1.0);
        fkc_free(y);
        fkc_free(a);
        fkc_free(b);
    }
    free(x);
    free(x0);
    return t_done("encoder");
}
