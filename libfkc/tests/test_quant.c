/* SPDX-License-Identifier: MIT
 *
 * Quantisers (round half to even, clipping), dequantisers, and the
 * floor-division helper.
 */
#include "quant.h"
#include "golden.h"
#include "test_util.h"

int main(void)
{
    for (int i = 0; i < 13; i++)
        CHECK(fkc_q_freq(G_QF_IN[i]) == G_QF_OUT[i]);
    for (int i = 0; i < 10; i++)
        CHECK(fkc_q_amp(G_QA_IN[i]) == G_QA_OUT[i]);

    /* dequantisers: exact formulas */
    CHECK_EQD(fkc_dq_freq(0), 50.0);
    CHECK_EQD(fkc_dq_freq(504), 6400.0);
    CHECK_EQD(fkc_dq_amp(0), 1.0);
    CHECK_EQD(fkc_dq_amp(-22), 0.0005011872336272725);
    CHECK_EQD(fkc_dq_noise(0), 0.0);

    /* floor division toward -inf for negatives: -3 / 2 == -2 */
    CHECK(fkc_floordiv2(-3) == -2);
    CHECK(fkc_floordiv2(-1) == -1);
    CHECK(fkc_floordiv2(3) == 1);
    CHECK(fkc_floordiv2(0) == 0);
    CHECK(fkc_floordiv2(-16) == -8);

    return t_done("quant");
}
