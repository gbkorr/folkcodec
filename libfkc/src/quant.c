/* SPDX-License-Identifier: MIT
 *
 * Quantisation grids (see quant.h).
 */
#include "quant.h"
#include <math.h>

int32_t fkc_q_freq(double f)
{
    if (f < 1e-3)
        f = 1e-3;
    return fkc_rint_clip(FKC_F_STEPS_PER_OCT * log2(f / FKC_F_REF), 0, FKC_F_QMAX);
}

double fkc_dq_freq(int32_t q)
{
    return FKC_F_REF * pow(2.0, (double)q / FKC_F_STEPS_PER_OCT);
}

int32_t fkc_q_amp(double a)
{
    if (a < 1e-9)
        a = 1e-9;
    return fkc_rint_clip(20.0 * log10(a) / FKC_AMP_STEP_DB, FKC_AMP_QMIN, 0);
}

double fkc_dq_amp(int32_t q)
{
    return pow(10.0, (double)q * FKC_AMP_STEP_DB / 20.0);
}

double fkc_dq_noise(int32_t q)
{
    return (double)q * FKC_NOISE_STEP_DB * M_LN10 / 10.0;
}
