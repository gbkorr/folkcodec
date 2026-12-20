/* SPDX-License-Identifier: MIT
 *
 * The harmonic sieve fkc_harm_f0 (SPEC §6.4) on hand-built integer parameter
 * sets, against an independent, straightforward implementation of the SPEC
 * §6.4 definition in real arithmetic (ref_f0 below: tables computed from
 * their formulas, plain loops, no shortcuts), compared within 1e-9
 * relative. The cases sit on the rule boundaries, so that a change to any
 * constant of the sieve changes some result:
 *  - fewer than 3 active tracks (inactive slots do not count);
 *  - the fundamental at the lowest and highest admissible grid index (19,
 *    330) and one step outside;
 *  - the 60 % rule exactly at and just below the threshold;
 *  - the 90 % rule exactly at and just below the threshold;
 *  - candidates from harmonic numbers up to 10 only, and from the six
 *    strongest tracks only (equal weights: the lower slot first);
 *  - a track one step below its harmonic (the score's inclusive distance);
 *  - the refinement with a track exactly one grid step off its harmonic
 *    (inclusive) and one two steps off (excluded).
 * Each case also checks that the reference gives the outcome the case is
 * built for, so the cases stay meaningful.
 */
#include "harmonic.h"
#include "test_util.h"
#include <string.h>

enum { KMAX = 16, OFF = FKC_AMP_QMIN - 1 };   /* -23: an inactive slot */

/* ---- reference: SPEC §6.4, literally ---- */

static int Hn(int n) { return (int)floor(72.0 * log2((double)n) + 0.5); }
static int W(int q) { return (int)floor(1024.0 * pow(10.0, 3.0 * q / 20.0) + 0.5); }
static double freq(int q) { return 50.0 * pow(2.0, q / 72.0); }

static double ref_f0(const int16_t *qf, const int16_t *qa, int K)
{
    int q[KMAX], w[KMAX], n = 0;
    long total = 0;
    for (int s = 0; s < K; s++)                         /* step 1 */
        if (qa[s] >= -22) {
            q[n] = qf[s];
            w[n] = W(qa[s] > 0 ? 0 : qa[s]);
            total += w[n];
            n++;
        }
    if (n < 3)
        return 0.0;
    int strong[KMAX], ns = 0, used[KMAX] = {0};         /* step 2 */
    while (ns < 6 && ns < n) {
        int b = -1;
        for (int i = 0; i < n; i++)                     /* first of the largest */
            if (!used[i] && (b < 0 || w[i] > w[b]))
                b = i;
        used[b] = 1;
        strong[ns++] = b;
    }
    int cand[64], nc = 0;                               /* step 3 */
    for (int k = 0; k < ns; k++)
        for (int h = 1; h <= 10; h++) {
            int c = q[strong[k]] - Hn(h), dup = 0;
            for (int j = 0; j < nc; j++)
                dup |= cand[j] == c;
            if (c >= 19 && c <= 330 && !dup)
                cand[nc++] = c;
        }
    long S[64], best = 0;                               /* steps 4, 5 */
    for (int j = 0; j < nc; j++) {
        S[j] = 0;
        for (int i = 0; i < n; i++) {
            int on = 0;
            for (int m = 1; m <= 32; m++)
                on |= abs(q[i] - cand[j] - Hn(m)) <= 1;
            if (on)
                S[j] += w[i];
        }
        if (S[j] > best)
            best = S[j];
    }
    if (10 * best < 6 * total)
        return 0.0;
    int q0 = -1;                                        /* step 6 */
    for (int j = 0; j < nc; j++)
        if (10 * S[j] >= 9 * best && cand[j] > q0)
            q0 = cand[j];
    double F = freq(q0), sl = 0.0, sw = 0.0;            /* step 7 */
    for (int i = 0; i < n; i++) {
        double f = freq(q[i]);
        double ni = rint(f / F);
        if (ni >= 1.0 && fabs(72.0 * log2(f / (ni * F))) <= 1.0 + 1e-6) {
            sl += w[i] * log(f / ni);
            sw += w[i];
        }
    }
    return sw > 0.0 ? exp(sl / sw) : F;
}

/* ---- cases ---- */

typedef struct {
    int16_t qf[KMAX], qa[KMAX];
    int K;
} pset;

/* Adds a track at frequency index qf, amplitude index qa in the next slot. */
static void add(pset *p, int qf, int qa)
{
    p->qf[p->K] = (int16_t)qf;
    p->qa[p->K] = (int16_t)qa;
    p->K++;
}

/* Tracks at harmonics n[0 .. m) of grid index q0, all at amplitude qa. */
static pset series(int q0, const int *n, int m, int qa)
{
    pset p;
    memset(&p, 0, sizeof p);
    for (int i = 0; i < m; i++)
        add(&p, q0 + Hn(n[i]), qa);
    return p;
}

static int g_case;

/* fkc_harm_f0 against the reference; returns the reference value. */
static double check(const pset *p)
{
    g_case++;
    double want = ref_f0(p->qf, p->qa, p->K);
    double got = fkc_harm_f0(p->qf, p->qa, p->K);
    int ok = want == 0.0 ? got == 0.0 : fabs(got - want) <= 1e-9 * want;
    if (!ok)
        fprintf(stderr, "  case %d: fkc_harm_f0 %.12g, SPEC §6.4 %.12g\n", g_case, got, want);
    CHECK(ok);
    return want;
}

/* The grid index nearest to frequency f. */
static double grid(double f) { return 72.0 * log2(f / 50.0); }

int main(void)
{
    /* the tables of SPEC §6.4 are those of the formulas */
    CHECK(Hn(1) == 0 && Hn(2) == 72 && Hn(10) == 239 && Hn(24) == 330 && Hn(32) == 360);
    CHECK(W(-22) == 1 && W(-13) == 11 && W(-7) == 91 && W(0) == 1024);

    static const int n1234[] = { 1, 2, 3, 4 };

    /* fewer than 3 active tracks: none, even on a perfect series */
    {
        pset p = series(100, n1234, 2, 0);
        CHECK(check(&p) == 0.0);
        add(&p, 100 + Hn(3), OFF);          /* an inactive slot does not count */
        add(&p, 100 + Hn(4), OFF - 5);
        CHECK(check(&p) == 0.0);
        p.qa[2] = -22;                      /* the third active track */
        CHECK(check(&p) > 0.0);
    }

    /* the lowest and highest admissible fundamental, and one step outside:
     * outside the range the octave below (330 + 1 = 331) or a higher
     * series (18) wins, or nothing */
    {
        pset p = series(19, n1234, 4, 0);
        CHECK(fabs(grid(check(&p)) - 19.0) < 0.1);      /* refined: 18.97 */
        p = series(18, n1234, 4, 0);
        CHECK(fabs(grid(check(&p)) - 18.0) > 0.5);
        p = series(330, n1234, 4, 0);
        CHECK(fabs(grid(check(&p)) - 330.0) < 0.1);
        p = series(331, n1234, 4, 0);
        CHECK(fabs(grid(check(&p)) - 331.0) > 0.5);
    }

    /* the 60 % rule: a series of weight 3072 among 5120 (exactly 60 %) is
     * found; one more unit of weight off the series (5121) and it is not */
    {
        static const int n123[] = { 1, 2, 3 };
        pset p = series(100, n123, 3, 0);
        add(&p, 40, 0);                     /* off every series that matters */
        add(&p, 55, 0);
        CHECK(fabs(grid(check(&p)) - 100.0) < 0.1);
        add(&p, 47, -22);                   /* weight 1 */
        CHECK(check(&p) == 0.0);
    }

    /* the 90 % rule: harmonics 1, 2, 4, 8 of index 100 with weights 11,
     * 2, 6, 91 put 99 of 110 (exactly 90 %) on the series of the octave
     * above (172), the highest such candidate, so it wins; with weight 1
     * instead of 2 (98 of 109, below 90 %) index 100 wins */
    {
        static const int n1248[] = { 1, 2, 4, 8 };
        pset p = series(100, n1248, 4, 0);
        p.qa[0] = -13;
        p.qa[1] = -18;
        p.qa[2] = -15;
        p.qa[3] = -7;
        CHECK(fabs(grid(check(&p)) - 172.0) < 0.5);
        p.qa[1] = -19;
        CHECK(fabs(grid(check(&p)) - 100.0) < 0.5);
    }

    /* harmonic numbers up to 10: harmonics 10 .. 13 of index 60 yield the
     * candidate 60 only through h = 10 of the first track */
    {
        static const int n10[] = { 10, 11, 12, 13 };
        pset p = series(60, n10, 4, 0);
        CHECK(fabs(grid(check(&p)) - 60.0) < 0.5);
    }

    /* the six strongest tracks, equal weights in slot order: harmonics 10
     * .. 16 of index 60 at equal amplitude. With harmonic 10 in slot 0 it is
     * among the six and gives the candidate 60; in slot 6 it is the seventh
     * and the candidate is missing */
    {
        static const int n10_16[] = { 10, 11, 12, 13, 14, 15, 16 };
        static const int n11_16_10[] = { 11, 12, 13, 14, 15, 16, 10 };
        pset p = series(60, n10_16, 7, -3);
        double a = check(&p);
        CHECK(fabs(grid(a) - 60.0) < 0.5);
        p = series(60, n11_16_10, 7, -3);
        double b = check(&p);
        CHECK(fabs(grid(b) - 60.0) > 0.5 || b == 0.0);
        /* ... and a louder seventh track is among the six again */
        p.qa[6] = 0;
        CHECK(fabs(grid(check(&p)) - 60.0) < 0.5);
        /* harmonic 10 as the sixth of six tracks still counts */
        p = series(60, n11_16_10 + 1, 6, -3);
        p.qf[5] = (int16_t)(60 + Hn(10));
        CHECK(fabs(grid(check(&p)) - 60.0) < 0.5);
    }

    /* a track one step below the fundamental (distance -1 from harmonic 1)
     * is on its series: with harmonic 4 one step high, only the candidate
     * 100 holds all four tracks (99 and 101 hold three), so it wins and the
     * refinement keeps all four */
    {
        pset p = series(100, n1234, 4, 0);
        p.qf[0] = 99;
        p.qf[3] = (int16_t)(100 + Hn(4) + 1);
        CHECK(fabs(grid(check(&p)) - 99.97) < 0.01);  /* (99 + 100 + 99.883 + 101) / 4 */
    }

    /* the refinement around index 100 with harmonic 4 one step low (x = -1
     * exactly) and harmonic 2 one step high (x = +1 exactly: inclusive, on
     * the series) or two steps high (x = 2: off the series). A track one
     * step low keeps the candidates 99 and 101 below the score of 100. */
    {
        pset p = series(100, n1234, 4, 0);
        p.qf[3] = (int16_t)(100 + Hn(4) - 1);
        p.qf[1] = (int16_t)(100 + Hn(2) + 1);
        double one = check(&p);
        p.qf[1] = (int16_t)(100 + Hn(2) + 2);
        double two = check(&p);
        /* the mean of f_i / n_i in grid steps, with 72 log2(3) = 114.117:
         * (100 + 101 + 99.883 + 99) / 4 with harmonic 2, (100 + 99.883 + 99)
         * / 3 without */
        CHECK(fabs(grid(one) - 99.9707) < 0.001);
        CHECK(fabs(grid(two) - 99.6276) < 0.001);
    }

    return t_done("harmonic");
}
