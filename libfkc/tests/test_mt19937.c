/* SPDX-License-Identifier: MIT
 *
 * MT19937: the uniform doubles and the polar Gaussians against reference
 * sequences (those of numpy.random.RandomState with the same seeds).
 */
#include "mt19937.h"
#include "fkc_internal.h"
#include "golden.h"
#include "test_util.h"

int main(void)
{
    fkc_mt s;

    /* uniform(0, 2pi) stream, seed 12345 (the synthesis phase table) */
    fkc_mt_seed(&s, 12345);
    for (int i = 0; i < 100000; i++) {
        double v = 2.0 * M_PI * fkc_mt_double(&s);
        if (i < 4)
            CHECK_EQD(v, G_UNIF_2PI_12345[i]);
        if (i == 99999)
            CHECK_EQD(v, G_UNIF_2PI_12345_99999);
    }

    /* standard_normal stream, seed 20260829 (the noise generator) */
    fkc_mt_seed(&s, FKC_NOISE_SEED);
    for (int i = 0; i < 100000; i++) {
        double v = fkc_mt_gauss(&s);
        if (i < 4)
            CHECK_EQD(v, G_GAUSS_20260829[i]);
        if (i == 99999)
            CHECK_EQD(v, G_GAUSS_20260829_99999);
    }

    return t_done("mt19937");
}
