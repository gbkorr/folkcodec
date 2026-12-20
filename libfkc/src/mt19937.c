/* SPDX-License-Identifier: MIT
 *
 * MT19937 (see mt19937.h).
 */
#include "mt19937.h"
#include <math.h>

#define M 397
#define MATRIX_A   0x9908b0dfu
#define UPPER_MASK 0x80000000u
#define LOWER_MASK 0x7fffffffu

void fkc_mt_seed(fkc_mt *s, uint32_t seed)
{
    s->mt[0] = seed;
    for (int i = 1; i < FKC_MT_N; i++)
        s->mt[i] = 1812433253u * (s->mt[i - 1] ^ (s->mt[i - 1] >> 30)) + (uint32_t)i;
    s->idx = FKC_MT_N;
    s->has_gauss = false;
    s->gauss = 0.0;
}

uint32_t fkc_mt_u32(fkc_mt *s)
{
    if (s->idx >= FKC_MT_N) {
        uint32_t *mt = s->mt;
        for (int i = 0; i < FKC_MT_N; i++) {
            uint32_t y = (mt[i] & UPPER_MASK) | (mt[(i + 1) % FKC_MT_N] & LOWER_MASK);
            mt[i] = mt[(i + M) % FKC_MT_N] ^ (y >> 1) ^ ((y & 1u) ? MATRIX_A : 0u);
        }
        s->idx = 0;
    }
    uint32_t y = s->mt[s->idx++];
    y ^= y >> 11;
    y ^= (y << 7) & 0x9d2c5680u;
    y ^= (y << 15) & 0xefc60000u;
    y ^= y >> 18;
    return y;
}

double fkc_mt_double(fkc_mt *s)
{
    uint32_t a = fkc_mt_u32(s) >> 5, b = fkc_mt_u32(s) >> 6;
    return (a * 67108864.0 + b) / 9007199254740992.0;
}

double fkc_mt_gauss(fkc_mt *s)
{
    if (s->has_gauss) {
        s->has_gauss = false;
        return s->gauss;
    }
    double x1, x2, r2;
    do {
        x1 = 2.0 * fkc_mt_double(s) - 1.0;
        x2 = 2.0 * fkc_mt_double(s) - 1.0;
        r2 = x1 * x1 + x2 * x2;
    } while (r2 >= 1.0 || r2 == 0.0);
    double f = sqrt(-2.0 * log(r2) / r2);
    s->gauss = f * x1;              /* cached, returned on the next call */
    s->has_gauss = true;
    return f * x2;
}
