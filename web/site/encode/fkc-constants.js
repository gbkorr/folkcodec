// SPDX-License-Identifier: MIT
//
// Constants and grids of the fkc format (fkc.h, SPEC.md), without the
// WebAssembly module: the page imports these, the worker loads libfkc.

export const SAMPLE_RATE = 16000;     // FKC_SAMPLE_RATE
export const FRAME_SAMPLES = 320;     // FKC_FRAME_SAMPLES: one frame, 20 ms
export const MIN_INPUT_SAMPLES = 640; // FKC_MIN_INPUT_SAMPLES
export const NOISE_BANDS = 11;        // FKC_NOISE_BANDS
export const QA_INACTIVE = -23;       // amplitude index of an empty slot (SPEC §5.1)

/** Frequency in Hz of a frequency index: 1/6-semitone grid from 50 Hz (SPEC §6.1). */
export const freqOfIndex = qf => 50 * Math.pow(2, qf / 72);
/** Linear amplitude of an amplitude index: 3 dB steps, 0 = full scale (SPEC §6.1). */
export const ampOfIndex = qa => Math.pow(10, 3 * qa / 20);
