/* SPDX-License-Identifier: MIT
 *
 * The MT19937 generator of the synthesis (SPEC §6.5, §6.6.1): init_genrand
 * seeding, the 53-bit double (a >> 5, b >> 6) and the Marsaglia polar
 * Gaussian with a cached second variate. (These are the definitions of
 * numpy.random.RandomState, which produces the same sequences for a 32-bit
 * seed.)
 */
#ifndef FKC_MT19937_H
#define FKC_MT19937_H

#include <stdint.h>
#include <stdbool.h>

#define FKC_MT_N 624

typedef struct {
    uint32_t mt[FKC_MT_N];
    int idx;
    /* the cached second Gaussian of a polar pair */
    bool   has_gauss;
    double gauss;
} fkc_mt;

void     fkc_mt_seed(fkc_mt *s, uint32_t seed);
uint32_t fkc_mt_u32(fkc_mt *s);
double   fkc_mt_double(fkc_mt *s);      /* uniform [0, 1), 53-bit */
double   fkc_mt_gauss(fkc_mt *s);       /* standard normal, polar method */

#endif
