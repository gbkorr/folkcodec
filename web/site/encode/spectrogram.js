// SPDX-License-Identifier: MIT
//
// Spectrograms for the transcoder: computed in the worker (computeSpectrogram,
// toLevels) and painted on the page (paintSpectrogram).
//
// Geometry: column c covers the samples [c·hop, (c+1)·hop), so a sample s
// lies at x = s / hop in column units; hop is a whole number of 20 ms fkc
// frames, so the partial tracks line up with the columns. The rows are
// logarithmic in frequency, from FMIN at the bottom to FMAX at the top,
// like the codec's own frequency grid.

export const FMIN = 50, FMAX = 8000;
export const ROWS = 240;
const NFFT = 1024;                  // 64 ms at 16 kHz: 15.6 Hz bins
const MAX_COLS = 12000;             // one column per fkc frame up to 4 minutes
const RANGE_DB = 78;                // the dynamic range shown

/** The hop (in samples) for n samples: a whole number of 320-sample frames. */
export function hopFor(n) {
  return 320 * Math.max(1, Math.ceil(n / (320 * MAX_COLS)));
}

/** Frequency of a row's centre (row 0 = top). */
export const rowFreq = r => FMAX * Math.pow(FMIN / FMAX, (r + 0.5) / ROWS);
/** Row position (fractional, 0 = top edge) of a frequency. */
export const freqRow = f => ROWS * Math.log(FMAX / f) / Math.log(FMAX / FMIN);

// ---- FFT: iterative radix-2, complex, in place ----
const fftCache = new Map();
function fftTables(n) {
  let t = fftCache.get(n);
  if (t) return t;
  const bits = Math.log2(n), rev = new Uint32Array(n);
  for (let i = 0; i < n; i++) {
    let r = 0;
    for (let b = 0; b < bits; b++) r |= ((i >> b) & 1) << (bits - 1 - b);
    rev[i] = r;
  }
  const cos = new Float64Array(n / 2), sin = new Float64Array(n / 2);
  for (let i = 0; i < n / 2; i++) { cos[i] = Math.cos(2 * Math.PI * i / n); sin[i] = -Math.sin(2 * Math.PI * i / n); }
  t = { rev, cos, sin };
  fftCache.set(n, t);
  return t;
}
function fft(re, im) {
  const n = re.length, { rev, cos, sin } = fftTables(n);
  for (let i = 0; i < n; i++) {
    const j = rev[i];
    if (j > i) { let t = re[i]; re[i] = re[j]; re[j] = t; t = im[i]; im[i] = im[j]; im[j] = t; }
  }
  for (let size = 2; size <= n; size <<= 1) {
    const half = size >> 1, step = n / size;
    for (let i = 0; i < n; i += size) {
      for (let j = 0, k = 0; j < half; j++, k += step) {
        const a = i + j, b = a + half;
        const tr = re[b] * cos[k] - im[b] * sin[k], ti = re[b] * sin[k] + im[b] * cos[k];
        re[b] = re[a] - tr; im[b] = im[a] - ti;
        re[a] += tr; im[a] += ti;
      }
    }
  }
}

// For each row, the FFT bins it covers: below about 600 Hz a row is narrower
// than a bin and interpolates between the two nearest; above, it takes the
// strongest bin in its band (so thin partials do not vanish).
function rowBins() {
  const binHz = 16000 / NFFT, out = [];
  for (let r = 0; r < ROWS; r++) {
    const hi = FMAX * Math.pow(FMIN / FMAX, r / ROWS) / binHz;
    const lo = FMAX * Math.pow(FMIN / FMAX, (r + 1) / ROWS) / binHz;
    const c = rowFreq(r) / binHz;
    out.push({ lo: Math.ceil(lo), hi: Math.min(NFFT / 2, Math.floor(hi)), c });
  }
  return out;
}

/**
 * The spectrogram of n = pcm.length samples at 16 kHz, in dB (power, Hann
 * window), as a Float32Array of ROWS x cols values, row-major, top row first.
 * cols = ceil(length / hop); length defaults to pcm.length (pass the
 * input's length to give a decoded file, which is a little shorter, the same
 * columns).
 */
export function computeSpectrogram(pcm, hop, length = pcm.length) {
  const cols = Math.ceil(length / hop);
  const out = new Float32Array(ROWS * cols);
  const win = new Float64Array(NFFT);
  let wsum = 0;
  for (let i = 0; i < NFFT; i++) { win[i] = 0.5 - 0.5 * Math.cos(2 * Math.PI * (i + 0.5) / NFFT); wsum += win[i]; }
  const norm = 4 / (wsum * wsum);      // a full-scale sine reads about 0 dB
  const bins = rowBins();
  const re = new Float64Array(NFFT), im = new Float64Array(NFFT);
  const p1 = new Float64Array(NFFT / 2 + 1), p2 = new Float64Array(NFFT / 2 + 1);

  // two real frames per complex FFT: x in the real part, y in the imaginary
  for (let c = 0; c < cols; c += 2) {
    for (let k = 0; k < 2; k++) {
      const centre = (c + k) * hop + hop / 2, start = Math.round(centre - NFFT / 2);
      const dst = k ? im : re;
      for (let i = 0; i < NFFT; i++) {
        const s = start + i;
        dst[i] = s >= 0 && s < pcm.length ? pcm[s] * win[i] : 0;
      }
    }
    fft(re, im);
    for (let b = 0; b <= NFFT / 2; b++) {
      const nb = (NFFT - b) & (NFFT - 1);
      const xr = (re[b] + re[nb]) / 2, xi = (im[b] - im[nb]) / 2;    // spectrum of the real part
      const yr = (im[b] + im[nb]) / 2, yi = (re[nb] - re[b]) / 2;    // spectrum of the imaginary part
      p1[b] = (xr * xr + xi * xi) * norm;
      p2[b] = (yr * yr + yi * yi) * norm;
    }
    for (let k = 0; k < 2 && c + k < cols; k++) {
      const p = k ? p2 : p1;
      for (let r = 0; r < ROWS; r++) {
        const { lo, hi, c: centre } = bins[r];
        let v;
        if (hi >= lo + 1) {
          v = 0;
          for (let b = lo; b <= hi; b++) if (p[b] > v) v = p[b];
        } else {
          const b0 = Math.floor(centre), f = centre - b0;
          v = p[b0] * (1 - f) + p[Math.min(b0 + 1, NFFT / 2)] * f;
        }
        out[r * cols + c + k] = 10 * Math.log10(v + 1e-12);
      }
    }
  }
  return { cols, rows: ROWS, hop, db: out };
}

/** A level for scaling: the 99.9th percentile of a spectrogram's dB values. */
export function referenceLevel(spec) {
  const a = spec.db, step = Math.max(1, Math.floor(a.length / 200000)), s = [];
  for (let i = 0; i < a.length; i += step) s.push(a[i]);
  s.sort((x, y) => x - y);
  return s[Math.floor(0.999 * (s.length - 1))];
}

/** dB -> 0..255 over [ref - RANGE_DB, ref]; the result replaces db with levels. */
export function toLevels(spec, ref) {
  const lv = new Uint8Array(spec.db.length), lo = ref - RANGE_DB;
  for (let i = 0; i < lv.length; i++) {
    const v = (spec.db[i] - lo) * (255 / RANGE_DB);
    lv[i] = v <= 0 ? 0 : v >= 255 ? 255 : v;
  }
  return { cols: spec.cols, rows: spec.rows, hop: spec.hop, levels: lv };
}

// ---- painting (main thread) ----

// paper -> sepia -> ink, the site's palette
const STOPS = [[0, [0xF4, 0xEE, 0xDF]], [0.35, [0xD9, 0xC6, 0xA0]], [0.65, [0x9C, 0x74, 0x48]], [1, [0x23, 0x1C, 0x15]]];
const LUT = (() => {
  const lut = new Uint32Array(256), u8 = new Uint8Array(lut.buffer);
  for (let i = 0; i < 256; i++) {
    const x = Math.pow(i / 255, 1.15);
    let s = 1;
    while (s < STOPS.length - 1 && x > STOPS[s][0]) s++;
    const [x0, c0] = STOPS[s - 1], [x1, c1] = STOPS[s], f = (x - x0) / (x1 - x0);
    for (let k = 0; k < 3; k++) u8[4 * i + k] = Math.round(c0[k] + (c1[k] - c0[k]) * f);
    u8[4 * i + 3] = 255;
  }
  return lut;
})();

/** Paints levels (from toLevels) into a canvas, one pixel per value. */
export function paintSpectrogram(canvas, spec) {
  canvas.width = spec.cols;
  canvas.height = spec.rows;
  const ctx = canvas.getContext("2d");
  const img = ctx.createImageData(spec.cols, spec.rows);
  const px = new Uint32Array(img.data.buffer), lv = spec.levels;
  for (let i = 0; i < lv.length; i++) px[i] = LUT[lv[i]];
  ctx.putImageData(img, 0, 0);
}
