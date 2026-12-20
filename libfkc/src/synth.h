/* SPDX-License-Identifier: MIT
 *
 * Synthesis (SPEC §6.5–§6.7): the oscillator bank, the shaped noise and the
 * output soft limiter.
 */
#ifndef FKC_SYNTH_H
#define FKC_SYNTH_H

#include "fkc_internal.h"
#include "upsample.h"
#include "mt19937.h"
#include "dsp.h"

/* Fixed pseudo-random initial phases: 2 pi times the first n uniform doubles
 * of MT19937 seeded with FKC_PHASE_SEED. */
void fkc_phase_table(double *tab, int n);

/* Harmonic locking: a continuing track within FKC_COH_TOL grid steps of a
 * harmonic n of the hop's f0 (2 * FKC_COH_TOL once locked) is rendered at
 * exactly n * f0 with phase n * ph0 + theta[n], so the harmonics keep fixed
 * phase relations instead of drifting apart. A track entering the lock sets
 * theta[n] from its own phase (no jump); a newborn on harmonic n inherits
 * theta[n], so the waveform shape survives track deaths and re-births. */
#define FKC_COH_NMAX 64
#define FKC_COH_TOL 1.5
typedef struct {
    double ph0;                     /* running fundamental phase */
    int lockn[FKC_K_MAX];           /* harmonic each slot was locked to; 0 = free */
    double theta[FKC_COH_NMAX + 1];
} fkc_coh;

/* Start state: ph0 = 0, no locks, theta[n] = tab[n % FKC_MAX_HARM]. */
void fkc_coh_reset(fkc_coh *coh, const double *tab);

/* Render one 160-sample oscillator hop from rows r0 (hop t) and r1 (hop t+1),
 * ADDING into out[FKC_HOP]. `ph` holds per-slot running phases and `coh` the
 * locking state; `tab` is the phase table; `hop` is the hop index t (free
 * birth phases depend on it). Pass out = NULL to advance the state without
 * rendering (seek fast-forward; free tracks use the closed-form increment). */
void fkc_osc_hop(const fkc_hop_row *r0, const fkc_hop_row *r1, int K,
                 const double *tab, double *ph, fkc_coh *coh, uint32_t hop,
                 double *out);

/* Noise generator: one 512-sample analysis/synthesis window per hop,
 * overlap-added at 160-sample steps into an absolute-position ring buffer. */
typedef struct {
    fkc_mt rng;
    fkc_rfft *fft;                  /* 512-point */
    double win[FKC_NOISE_NFFT];     /* periodic Hann */
    double centres[FKC_N_NOISE];    /* band centre frequencies, Hz */
    double dcent;                   /* spacing of the two top centres (HF slope) */
    double ring[2048];              /* indexed by absolute sample & 2047 */
    uint32_t win_done;              /* windows overlap-added so far */
    /* Cells written before the first read position are never consumed (the
     * 256-sample analysis-window delay at the start, plus the pre-roll after a
     * seek); they must be cleared before the ring wraps onto them. */
    uint64_t prefix_from, prefix_to;
} fkc_noise_synth;

/* Declare the dead prefix [from, to) in absolute OLA coordinates; the next
 * fkc_noise_clear_prefix() wipes it. */
void fkc_noise_set_prefix(fkc_noise_synth *ns, uint64_t from, uint64_t to);
void fkc_noise_clear_prefix(fkc_noise_synth *ns);

int  fkc_noise_init(fkc_noise_synth *ns);        /* 1 on success */
void fkc_noise_reset(fkc_noise_synth *ns);       /* rewind RNG + ring */
void fkc_noise_destroy(fkc_noise_synth *ns);
/* Overlap-add window `ns->win_done` shaped by the hop's band densities. */
void fkc_noise_add_window(fkc_noise_synth *ns, const double nlog[FKC_N_NOISE]);
/* Draw and discard one window's worth of Gaussians (seek fast-forward). */
void fkc_noise_skip_window(fkc_noise_synth *ns);
/* Read + clear the ring at absolute output sample `pos` (offset already
 * includes the 256-sample analysis-window delay and the /1.5 * CAL scaling). */
double fkc_noise_read(fkc_noise_synth *ns, uint64_t pos);

/* Output soft limiter: linear below the knee, tanh above. */
double fkc_soft_limit(double y);

#endif
