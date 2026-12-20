/* SPDX-License-Identifier: MIT
 *
 * Encoder constants (SPEC §7). Everything here is a fixed choice of the
 * reference encoder, not of the format: the decoder reads whatever these
 * produce.
 */
#ifndef FKC_ENC_CONFIG_H
#define FKC_ENC_CONFIG_H

#include "fkc_internal.h"

/* ---- input (§7.2) ---- */
/* accepted target rates: FKC_BITRATE_MIN .. FKC_BITRATE_MAX (fkc.h) */
#define ENC_LEVEL_RMS_DB (-20.0)     /* level normalisation lifts toward this RMS ... */
#define ENC_LEVEL_PEAK_DB (-1.0)     /* ... but never past this peak (dBFS) */

/* ---- analysis (§7.3) ---- */
#define ENC_WIN 1024                 /* regular analysis window: 64 ms periodic Hann */
#define ENC_WIN_SUM 512.0            /* its sum, exact */
#define ENC_NFFT 2048                /* zero-padded transform */
#define ENC_NBINS (ENC_NFFT / 2 + 1) /* 1025 */
#define ENC_BIN_HZ ((double)FKC_SR / ENC_NFFT)   /* bin spacing, 7.8125 Hz */
#define ENC_PEAK_FMIN 60.0           /* peak search range, Hz (bins 8 .. 766) */
#define ENC_PEAK_FMAX 6000.0
#define ENC_PEAK_REL_DB 50.0         /* peaks within this of the frame's largest bin */
#define ENC_MAX_CAND 160             /* candidates kept per frame, loudest first */
#define ENC_FLOOR_HZ 300.0           /* a peak's local floor: the power within
                                        +-this many Hz ... */
#define ENC_FLOOR_GAP_HZ 40.0        /* ... without the central +-this many Hz ... */
#define ENC_FLOOR_Q 0.35             /* ... at this quantile (a median would sit on
                                        the skirts of neighbouring harmonics) */

/* ---- onsets (§7.4) ---- */
#define ENC_ONSET_BLOCK 80           /* level envelope: 5 ms blocks */
#define ENC_ONSET_SPAN 4             /* an onset: the envelope rises by more than */
#define ENC_ONSET_RISE_DB 6.0        /* ENC_ONSET_RISE_DB within this many blocks, */
#define ENC_ONSET_RANGE_DB 30.0      /* to within this of the file's loudest block, */
#define ENC_ONSET_GAP 10             /* more than this many blocks after the last */
#define ENC_ONSET_MIN_WIN 384        /* shortest switched analysis window, samples (24 ms) */
#define ENC_SPLIT_RISE_DB 3.0        /* a track that rises by at least this at an
                                        onset is cut there (§7.7) */
#define ENC_CHIRP_MIN 0.1            /* frames whose comb moves by at least this
                                        (relative, per second) are analysed again
                                        de-chirped (fkc_analysis_chirp) */

/* ---- scores, linking and selection (§7.5, §7.7, §7.8) ---- */
#define ENC_K_PER_KBPS 8             /* the default slot cap K: this many slots per
                                        kbit/s of the target, rounded (16 at 2000
                                        bit/s, 32 at 4000): a higher rate needs
                                        more slots to spend its bits (§7.8) */
#define ENC_SNR_WEIGHT 0.5           /* level score: level + this x (clip(SNR, 0, */
#define ENC_SNR_CLIP 40.0            /* this) - ENC_SNR_CENTRE) dB, so that a tonal */
#define ENC_SNR_CENTRE 20.0          /* peak ranks above a noisy one */
#define ENC_DEPTH_WIN 2              /* the frame reference: the loudest candidate
                                        over +-this many frames */
#define ENC_BIRTH_SNR_DB 8.0         /* births: SNR over the local floor */
#define ENC_CONT_MIN_SNR_DB 6.0      /* continuations need this SNR (they have no
                                        level bar): a track would otherwise run on
                                        through noise peaks */
#define ENC_LINK_TOL 0.03            /* link tolerance: relative frequency deviation */
#define ENC_SHIFT_DEV 0.06           /* common pitch shift: votes from the nearest
                                        candidates within this deviation ... */
#define ENC_SHIFT_VOTES 3            /* ... and at least this many votes */
#define ENC_CONT_PICK_DB 3.0         /* continuations maximise level - this dB per
                                        1 % of frequency deviation */
#define ENC_MIN_TRACK 2              /* shorter proto-tracks are refused */
#define ENC_COMB_NOTE 0.08           /* the comb stays on one note while it moves
                                        less than this per frame */

/* ---- whole-track selection (§7.8, select.h) ---- */
#define ENC_TRACK_DEPTH 70.0         /* the linker's depth: no effective level bar */
#define ENC_TRACK_LEN_DB 6.0         /* importance bonus per doubling of the length */
#define ENC_TRACK_LEN0 10.0          /* ... relative to this many frames, */
#define ENC_TRACK_LEN_CAP 100.0      /* ... counted up to this many */

/* ---- noise level policy (§7.9) ---- */
#define ENC_MASK_HZ 40.0             /* the noise bands exclude +-this many Hz
                                        around every active partial */
#define ENC_NOISE_CEIL_PCT 0.9       /* the ceiling sits ENC_NOISE_CEIL_DB below */
#define ENC_NOISE_CEIL_DB (-12.0)    /* the file's 90th-percentile frame power */
#define ENC_COMP_MAX 4.0             /* the removed power goes to the frame's
                                        partials, at most this power ratio (+6 dB) */
#define ENC_NOISE_CAP_DB 0.0         /* band-wise cap on the noise vs the partials'
                                        power ... */
#define ENC_CAP_SLOPE_DB 12.0        /* ... spread at this many dB per octave, */
#define ENC_CAP_RAMP_LO 0.1          /* ramping in from this share of the frame */
#define ENC_CAP_RAMP_SPAN 0.2        /* power in partials over this much more */
#define ENC_NOISE_HI_HZ 2600.0       /* noise bands from this edge up skip the
                                        ceiling and the cap ... */
#define ENC_NOISE_HI_GAIN_DB (-2.0)  /* ... and take this offset ... */
#define ENC_NOISE_GAIN_DB (-4.0)     /* ... instead of this one (the measured floor
                                        includes leakage skirts and overstates the
                                        audible hiss) */

/* ---- noise coding (§7.10) ---- */
#define ENC_NOISE_THR 1              /* the update planner: the back-fill must
                                        reproduce the targets within this many
                                        steps */

/* ---- frequency trajectory choice (§7.10) ---- */
#define ENC_TR_W 1.0                 /* error weight vs delta bits */
#define ENC_TR_TOL 1.5               /* every decoded frame stays within this many
                                        steps of the target (or plain rounding's
                                        error, if larger) */
#define ENC_TR_RANGE 2               /* candidates within this of round(v) */
#define ENC_TR_PASSES 3              /* choose-and-write passes after pass 0 */

/* ---- bitstream writing (§7.11) ---- */
#define ENC_SLOW_KBPS 5.0            /* slow_age 1 below this rate, 255 from it */
#define ENC_REBIRTH_DF 2             /* a birth is sent as a re-birth of a ring
                                        entry within this many frequency steps
                                        (and FKC_DA_MAX amplitude steps) */

/* ---- high-frequency tilt (§7.8, §7.10) ---- */
#define ENC_HF_CORNER_HZ 2000.0      /* partials above this are coded ... */
#define ENC_HF_TILT_DB 12.0          /* ... this many dB per octave quieter */
#define ENC_HF_AUDIBLE_DB (-6.0)     /* a track is refused when, after the tilt, its
                                        power stays this far under the coded noise
                                        power in one ERB around it in every frame of
                                        its life (a tone in noise is heard from about
                                        -4 dB) */

/* ---- rate control (§7.12) ---- */
#define ENC_DEPTH_LO (-40.0)         /* bisection bracket of the depth D, dB */
#define ENC_DEPTH_HI 90.0
#define ENC_DEPTH_START 20.0         /* first probe */
#define ENC_DEPTH_EPS 1e-3           /* the search stops on a narrower bracket */
#define ENC_RATE_TOL 0.005           /* relative tolerance on the file average */
#define ENC_RATE_ITERS 24            /* at most this many probes */

#endif
