/* SPDX-License-Identifier: MIT
 *
 * Range coder: a byte-exact golden vector, plus round-trip
 * fuzz and truncated-input behaviour.
 */
#include "rangecoder.h"
#include "mt19937.h"
#include "test_util.h"
#include <string.h>

/* Golden: a fixed symbol sequence through 4 adaptive models must reproduce
 * the recorded bytes exactly (exercising limit rescales in the small
 * models). */
#include "golden.h"

static void golden_test(void)
{
    fkc_model models[4];
    for (int i = 0; i < 4; i++)
        fkc_model_init(&models[i], G_RC_MODEL_N[i]);

    fkc_rc_enc enc;
    fkc_rc_enc_init(&enc);
    for (int i = 0; i < G_RC_NSYM; i++)
        fkc_rc_encode(&enc, &models[G_RC_MI[i]], G_RC_SYM[i]);
    size_t len;
    uint8_t *data = fkc_rc_enc_finish(&enc, &len);
    CHECK(data != NULL);
    CHECK(len == (size_t)G_RC_LEN);
    if (data && len == (size_t)G_RC_LEN)
        CHECK(memcmp(data, G_RC_BYTES, len) == 0);

    /* and the decoder recovers the sequence */
    for (int i = 0; i < 4; i++)
        fkc_model_init(&models[i], G_RC_MODEL_N[i]);
    fkc_rc_dec dec;
    fkc_rc_dec_init(&dec, data, len, 0);
    for (int i = 0; i < G_RC_NSYM; i++)
        CHECK(fkc_rc_decode(&dec, &models[G_RC_MI[i]]) == G_RC_SYM[i]);
    free(data);
}

/* Round-trip fuzz: adversarial runs (long same-symbol stretches force limit
 * rescales; rare symbols stress small ranges). */
static void fuzz_test(void)
{
    enum { NSYM = 200000 };
    static uint8_t mi[NSYM], sym[NSYM];
    fkc_mt rng;
    fkc_mt_seed(&rng, 42);
    const int model_n[5] = { 2, 3, 21, 41, 88 };

    int i = 0;
    while (i < NSYM) {
        int m = (int)(fkc_mt_u32(&rng) % 5);
        int s = (int)(fkc_mt_u32(&rng) % (uint32_t)model_n[m]);
        int run = 1 + (int)(fkc_mt_u32(&rng) % 400);      /* bursts */
        while (run-- && i < NSYM) {
            mi[i] = (uint8_t)m;
            sym[i] = (uint8_t)s;
            i++;
        }
    }

    fkc_model models[5];
    for (int m = 0; m < 5; m++)
        fkc_model_init(&models[m], model_n[m]);
    fkc_rc_enc enc;
    fkc_rc_enc_init(&enc);
    for (i = 0; i < NSYM; i++)
        fkc_rc_encode(&enc, &models[mi[i]], sym[i]);
    size_t len;
    uint8_t *data = fkc_rc_enc_finish(&enc, &len);
    CHECK(data != NULL);

    for (int m = 0; m < 5; m++)
        fkc_model_init(&models[m], model_n[m]);
    fkc_rc_dec dec;
    fkc_rc_dec_init(&dec, data, len, 0);
    int bad = 0;
    for (i = 0; i < NSYM; i++)
        bad += fkc_rc_decode(&dec, &models[mi[i]]) != sym[i];
    CHECK(bad == 0);

    /* Truncated input must not fault: bytes past the end read as zero. */
    for (int m = 0; m < 5; m++)
        fkc_model_init(&models[m], model_n[m]);
    fkc_rc_dec_init(&dec, data, len / 2, 0);
    for (i = 0; i < NSYM; i++) {
        int s = fkc_rc_decode(&dec, &models[mi[i]]);
        CHECK(s >= 0 && s < model_n[mi[i]]);
    }
    free(data);
}

int main(void)
{
    golden_test();
    fuzz_test();
    return t_done("rangecoder");
}
