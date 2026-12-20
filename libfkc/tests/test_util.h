/* SPDX-License-Identifier: MIT
 *
 * Tiny test harness shared by the unit tests.
 */
#ifndef FKC_TEST_UTIL_H
#define FKC_TEST_UTIL_H

#include <stdio.h>
#include <stdlib.h>
#include <math.h>

static int t_fails;

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        t_fails++; \
    } \
} while (0)

#define CHECK_EQD(a, b) do { \
    double _a = (a), _b = (b); \
    if (_a != _b) { \
        fprintf(stderr, "FAIL %s:%d: %s == %.17g, expected %.17g\n", \
                __FILE__, __LINE__, #a, _a, _b); \
        t_fails++; \
    } \
} while (0)

#define CHECK_NEAR(a, b, tol) do { \
    double _a = (a), _b = (b); \
    if (fabs(_a - _b) > (tol)) { \
        fprintf(stderr, "FAIL %s:%d: %s == %.17g, expected %.17g (tol %g)\n", \
                __FILE__, __LINE__, #a, _a, _b, (double)(tol)); \
        t_fails++; \
    } \
} while (0)

static int t_done(const char *name)
{
    if (t_fails) {
        fprintf(stderr, "%s: %d FAILURES\n", name, t_fails);
        return 1;
    }
    printf("%s: ok\n", name);
    return 0;
}

#endif
