/* SPDX-License-Identifier: MIT
 *
 * Onset detection (see onset.h).
 */
#include "onset.h"
#include "fkc_internal.h"
#include "enc_config.h"
#include <math.h>
#include <stdlib.h>

int fkc_detect_onsets(const float *x, size_t n, uint32_t *pos, size_t *count)
{
    const size_t max_pos = fkc_onset_capacity(n);
    size_t npos = 0;
    size_t nb = n / ENC_ONSET_BLOCK;
    *count = 0;
    if (nb <= ENC_ONSET_SPAN)
        return 1;
    double *e = malloc(nb * sizeof(double)), emax = -300.0;
    if (!e)
        return 0;
    for (size_t b = 0; b < nb; b++) {
        double s = 0.0;
        for (int i = 0; i < ENC_ONSET_BLOCK; i++)
            s += (double)x[b * ENC_ONSET_BLOCK + i] * x[b * ENC_ONSET_BLOCK + i];
        e[b] = 10.0 * log10(s / ENC_ONSET_BLOCK + 1e-10);
        emax = fmax(emax, e[b]);
    }
    size_t last = 0;
    int any = 0;
    for (size_t b = ENC_ONSET_SPAN; b < nb; b++) {
        if (e[b] - e[b - ENC_ONSET_SPAN] > ENC_ONSET_RISE_DB && e[b] > emax - ENC_ONSET_RANGE_DB &&
            (!any || b - last > ENC_ONSET_GAP)) {
            /* the attack starts within the 20 ms rise: place it at the
             * block where the level first climbs halfway (in dB, at least
             * 3 dB) from the start to the level the rise reaches */
            double need = fmax(3.0, 0.5 * (e[b] - e[b - ENC_ONSET_SPAN]));
            size_t a = b - ENC_ONSET_SPAN + 1;
            while (a < b && e[a] - e[b - ENC_ONSET_SPAN] < need)
                a++;
            if (npos < max_pos)
                pos[npos++] = (uint32_t)(a * ENC_ONSET_BLOCK);
            last = b;
            any = 1;
        }
    }
    free(e);
    *count = npos;
    return 1;
}
