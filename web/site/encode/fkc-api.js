// SPDX-License-Identifier: MIT
//
// A small JavaScript interface to libfkc compiled to WebAssembly (web/wasm/).
// It runs in the transcoder's worker (worker.js) and under Node for the tests
// (web/test/). Everything is synchronous: the caller decides where it runs.
//
//   import { loadFkc } from "./fkc-api.js";
//   const fkc = await loadFkc();
//   const { bytes, stats } = fkc.encode(pcm16k, { bitrate: 2000, K: 14 });
//   const { pcm, params } = fkc.decode(bytes);

import createFkcModule from "./fkc-wasm.js";
import { FRAME_SAMPLES, NOISE_BANDS, QA_INACTIVE } from "./fkc-constants.js";

export * from "./fkc-constants.js";

// The symbol classes of fkc_enc_stats, in the order of fkc_stat_names (fkc.h).
export const STAT_NAMES = ["alive", "df", "da", "df_slow", "da_slow", "nbirth", "rebirth",
  "rb_da", "b_coarse", "b_fine", "b_amp", "noise", "nupd"];
export const DEATH_NAMES = ["gone", "taken", "weak"];

/** An error from libfkc, with its fkc_status code (negative). */
export class FkcError extends Error {
  constructor(code, message) {
    super(message);
    this.name = "FkcError";
    this.code = code;
  }
}

/** Loads the WebAssembly module; options go to the Emscripten factory. */
export async function loadFkc(options = {}) {
  return new Fkc(await createFkcModule(options));
}

export class Fkc {
  constructor(M) {
    this.M = M;
  }

  /** The library version, "MAJOR.MINOR.PATCH". */
  version() {
    return this.M.UTF8ToString(this.M._fkc_version());
  }

  // Throws an FkcError for a negative status.
  check(status) {
    if (status < 0)
      throw new FkcError(status, this.M.UTF8ToString(this.M._fkc_strerror(status)));
    return status;
  }

  // Copies a typed array into a fresh malloc'd block; returns its address.
  // (The HEAP views must be read after every call that may grow the memory.)
  copyIn(arr) {
    const p = this.M._malloc(Math.max(arr.byteLength, 1));
    if (!p) throw new FkcError(-4, "out of memory");
    this.M.HEAPU8.set(new Uint8Array(arr.buffer, arr.byteOffset, arr.byteLength), p);
    return p;
  }

  /**
   * Correlation-gated stereo downmix (fkc_downmix_stereo): the left and right
   * channels in, one mono Float32Array out.
   */
  downmixStereo(left, right) {
    const M = this.M, n = left.length;
    const p = M._malloc(n * 8);
    if (!p) throw new FkcError(-4, "out of memory");
    try {
      const heap = M.HEAPF32, base = p >> 2;
      for (let i = 0; i < n; i++) {          // interleave L/R
        heap[base + 2 * i] = left[i];
        heap[base + 2 * i + 1] = right[i];
      }
      this.check(M._fkc_downmix_stereo(p, n, p, 0));   // in place
      return M.HEAPF32.slice(base, base + n);
    } finally {
      M._free(p);
    }
  }

  /**
   * Encodes mono 16 kHz float samples. bitrate in bit/s (1000 .. 8000), K the
   * slot cap (0: the library default, 14). Returns the stream bytes and the
   * encoder statistics (see statsFromArray).
   */
  encode(pcm, { bitrate = 2000, K = 0 } = {}) {
    const M = this.M;
    const nstats = M._fkcw_nstats();
    const pcmP = this.copyIn(pcm);
    const slots = M._malloc(8 + nstats * 8);   // out pointer, out length, stats
    try {
      if (!slots) throw new FkcError(-4, "out of memory");
      const statsP = slots + 8;                 // 8-aligned for the doubles
      this.check(M._fkcw_encode(pcmP, pcm.length, bitrate, K, slots, slots + 4, statsP));
      const outP = M.HEAPU32[slots >> 2], outLen = M.HEAPU32[(slots >> 2) + 1];
      const bytes = M.HEAPU8.slice(outP, outP + outLen);
      const stats = statsFromArray(M.HEAPF64.slice(statsP >> 3, (statsP >> 3) + nstats));
      M._fkc_free(outP);
      return { bytes, stats };
    } finally {
      M._free(pcmP);
      M._free(slots);
    }
  }

  /**
   * Reads a stream's 11-byte header (fkc_parse_header) without decoding:
   * { version, K, slowAge, gainQ, nframes }. Throws for a non-fkc file.
   */
  parseHeader(bytes) {
    const M = this.M;
    const dataP = this.copyIn(bytes.subarray(0, 16));
    const infoP = M._malloc(5 * 4);
    try {
      this.check(M._fkcw_parse_header(dataP, Math.min(bytes.length, 16), infoP));
      const [version, K, slowAge, gainQ, nframes] = M.HEAPU32.slice(infoP >> 2, (infoP >> 2) + 5);
      return { version, K, slowAge, gainQ, nframes };
    } finally {
      M._free(dataP);
      M._free(infoP);
    }
  }

  /**
   * Decodes a whole stream. Returns
   *   pcm        Float32Array, 16 kHz mono, (nframes - 1) * 320 samples
   *   K, nframes the slot count and the parameter frames kept
   *   truncated  true if the stream ended before its header's frame count
   *   params     { qf, qa, born }: Int16Array, Int16Array, Uint8Array of
   *              nframes * K entries, row-major per frame (fkc_decoder_params);
   *              qn: Int16Array of nframes * 11 noise levels
   */
  decode(bytes) {
    const M = this.M;
    const dataP = this.copyIn(bytes);
    const slots = M._malloc(6 * 4);            // decoder pointer, 4 param pointers, spare
    const infoP = M._malloc(4 * 4);
    let dec = 0, pcmP = 0;
    try {
      this.check(M._fkc_decoder_open(dataP, bytes.length, slots));
      dec = M.HEAPU32[slots >> 2];
      M._free(dataP);                          // not needed after open
      M._fkcw_decoder_info(dec, infoP);
      const [K, nframes, truncated, totalFrames] = M.HEAPU32.slice(infoP >> 2, (infoP >> 2) + 4);

      M._fkc_decoder_params(dec, slots + 4, slots + 8, slots + 12, slots + 16);
      const [qfP, qaP, bornP, qnP] = M.HEAPU32.slice((slots >> 2) + 1, (slots >> 2) + 5);
      const n = nframes * K;
      const params = {
        qf: M.HEAP16.slice(qfP >> 1, (qfP >> 1) + n),
        qa: M.HEAP16.slice(qaP >> 1, (qaP >> 1) + n),
        born: M.HEAPU8.slice(bornP, bornP + n),
        qn: M.HEAP16.slice(qnP >> 1, (qnP >> 1) + nframes * NOISE_BANDS),
      };

      const nsamples = totalFrames * FRAME_SAMPLES;
      pcmP = M._malloc(Math.max(nsamples * 4, 4));
      if (!pcmP) throw new FkcError(-4, "out of memory");
      M._fkcw_decoder_render(dec, pcmP);
      const pcm = M.HEAPF32.slice(pcmP >> 2, (pcmP >> 2) + nsamples);
      return { pcm, K, nframes, truncated: !!truncated, params };
    } finally {
      if (dec) M._fkc_decoder_close(dec); else M._free(dataP);
      M._free(pcmP);
      M._free(slots);
      M._free(infoP);
    }
  }
}

/** Turns the flat array fkcw_encode fills (web/wasm/fkc_web.c) into an object. */
export function statsFromArray(a) {
  const nc = STAT_NAMES.length;
  const bits = {}, syms = {};
  STAT_NAMES.forEach((name, i) => { bits[name] = a[i]; syms[name] = a[nc + i]; });
  let j = 2 * nc;
  const births = a[j++], rebirths = a[j++], ncapBands = a[j++];
  const deaths = {};
  DEATH_NAMES.forEach(name => { deaths[name] = a[j++]; });
  const tracks = a[j++], trackFrames = a[j++];
  const K = a[j++], slowAge = a[j++], probes = a[j++], depthDb = a[j++];
  return { bits, syms, births, rebirths, ncapBands, deaths, tracks, trackFrames,
           K, slowAge, probes, depthDb };
}

/**
 * Groups the estimated bits of the encoder statistics like SPEC §7.14:
 * track deltas, births, alive flags and noise bands.
 */
export function bitGroups(stats) {
  const b = stats.bits;
  return {
    deltas: b.df + b.da + b.df_slow + b.da_slow,
    births: b.nbirth + b.rebirth + b.rb_da + b.b_coarse + b.b_fine + b.b_amp,
    alive: b.alive,
    noise: b.noise + b.nupd,
  };
}

/**
 * Summaries of the decoded partials: per-frame counts of sounding partials,
 * the number of tracks (births) and the peak and mean simultaneous partials.
 */
export function partialSummary({ qa, born }, K, nframes) {
  let tracks = 0, peak = 0, sum = 0;
  for (let t = 0; t < nframes; t++) {
    let on = 0;
    for (let k = 0; k < K; k++) {
      const i = t * K + k;
      if (qa[i] !== QA_INACTIVE) {
        on++;
        if (born[i]) tracks++;
      }
    }
    if (on > peak) peak = on;
    sum += on;
  }
  return { tracks, peak, mean: nframes ? sum / nframes : 0 };
}
