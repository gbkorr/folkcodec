/* SPDX-License-Identifier: MIT
 *
 * Shared data (the noise band edges), status strings, version, defaults and
 * the names of the statistics classes.
 */
#include "fkc_internal.h"
#include "fkc.h"
#include "enc_config.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

_Static_assert(FKC_N_NOISE == FKC_NOISE_BANDS, "noise band count");
_Static_assert(FKC_HOPS_PER_FRAME * FKC_HOP == FKC_FRAME_SAMPLES, "frame length");
_Static_assert(FKC_AMP_QMIN - 1 == FKC_QA_INACTIVE, "inactive amplitude index");

/* SPEC §5.1 */
const double FKC_NOISE_EDGES[FKC_N_NOISE + 1] = {
    50, 150, 300, 500, 800, 1200, 1800, 2600, 3400, 4200, 5200, 8000
};

const char *fkc_strerror(fkc_status s)
{
    switch (s) {
    case FKC_OK:            return "success";
    case FKC_E_ARG:         return "invalid argument";
    case FKC_E_FORMAT:      return "not a valid fkc stream";
    case FKC_E_TRUNCATED:   return "input truncated";
    case FKC_E_NOMEM:       return "out of memory";
    case FKC_E_RANGE:       return "position outside the stream";
    case FKC_E_UNSUPPORTED: return "unsupported stream version";
    }
    return "unknown error";
}

#define FKC_STR_(x) #x
#define FKC_STR(x) FKC_STR_(x)

const char *fkc_version(void)
{
    return FKC_STR(FKC_VERSION_MAJOR) "." FKC_STR(FKC_VERSION_MINOR) "." FKC_STR(FKC_VERSION_PATCH);
}

void fkc_free(void *p)
{
    free(p);
}

int fkc_default_partials(double bitrate_bps)
{
    if (!(bitrate_bps >= FKC_BITRATE_MIN))
        bitrate_bps = FKC_BITRATE_MIN;
    if (bitrate_bps > FKC_BITRATE_MAX)
        bitrate_bps = FKC_BITRATE_MAX;
    /* 1000 .. 8000 bit/s give 8 .. 64, inside 1 .. FKC_K_MAX */
    return (int)floor(bitrate_bps * ENC_K_PER_KBPS / 1000.0 + 0.5);
}

void fkc_enc_params_default(fkc_enc_params *p)
{
    memset(p, 0, sizeof *p);             /* the reserved space included */
    p->bitrate_bps = 2000.0;
    p->max_partials = 0;                 /* by the rate: fkc_default_partials() */
    p->nthreads = 0;
    p->stats = NULL;
}

const char *const fkc_death_names[FKC_DEATH_COUNT] = { "gone", "taken", "weak" };

const char *const fkc_stat_names[FKC_ST_COUNT] = {
    "alive", "df", "da", "df_slow", "da_slow", "nbirth", "rebirth",
    "rb_da", "b_coarse", "b_fine", "b_amp", "noise", "nupd",
};
