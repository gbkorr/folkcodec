// SPDX-License-Identifier: MIT
//
// Reading an audio file into 16 kHz float samples with the browser's own
// decoders (decodeAudioData): whatever formats the browser plays, the
// transcoder accepts (WAV, MP3, FLAC, Ogg, Opus, AAC/M4A in most browsers).
//
// decodeAudioData resamples to the sample rate of the context it belongs to,
// so an OfflineAudioContext at 16 kHz returns 16 kHz samples directly, with
// the browser's resampler (a windowed-sinc one in Chrome and Firefox). A
// browser that refuses a 16 kHz context (old Safari) decodes at 48 kHz and
// the samples are brought down to 16 kHz here with our own low-pass filter.

const RATE = 16000;

function context(rate) {
  const Ctx = globalThis.OfflineAudioContext || globalThis.webkitOfflineAudioContext;
  if (!Ctx) throw new Error("This browser has no Web Audio API, which the page needs to read audio files.");
  return new Ctx(1, 1, rate);
}

// decodeAudioData, with the callback form for old Safari
function decodeWith(ctx, data) {
  return new Promise((resolve, reject) => {
    const p = ctx.decodeAudioData(data, resolve, reject);
    if (p && p.then) p.then(resolve, reject);
  });
}

/**
 * Decodes an encoded audio file (an ArrayBuffer; it is detached afterwards).
 * Returns { channels: [Float32Array, ...] at 16 kHz, duration in seconds,
 * sourceRate: the rate of the decoded data before our own resampling }.
 */
export async function decodeAudioFile(data) {
  let ctx, rate = RATE;
  try {
    ctx = context(RATE);
  } catch (e) {
    if (/no Web Audio/.test(e.message)) throw e;
    rate = 48000;
    ctx = context(rate);
  }
  let buf;
  try {
    buf = await decodeWith(ctx, data);
  } catch {
    throw new Error("The browser could not decode this file as audio. Try WAV, MP3 or FLAC.");
  }
  const channels = [];
  for (let c = 0; c < buf.numberOfChannels; c++) {
    const x = buf.getChannelData(c);
    channels.push(rate === RATE ? x : decimate3(x));
  }
  return { channels, duration: channels[0].length / RATE, sourceRate: rate };
}

/**
 * 48 kHz -> 16 kHz: a 97-tap windowed-sinc low-pass at 7.5 kHz (Blackman
 * window), keeping every third sample.
 */
export function decimate3(x) {
  const TAPS = 97, M = (TAPS - 1) / 2, fc = 7500 / 48000;
  const h = new Float64Array(TAPS);
  let sum = 0;
  for (let i = 0; i < TAPS; i++) {
    const k = i - M;
    const sinc = k === 0 ? 2 * fc : Math.sin(2 * Math.PI * fc * k) / (Math.PI * k);
    const w = 0.42 - 0.5 * Math.cos(2 * Math.PI * i / (TAPS - 1)) + 0.08 * Math.cos(4 * Math.PI * i / (TAPS - 1));
    h[i] = sinc * w;
    sum += h[i];
  }
  for (let i = 0; i < TAPS; i++) h[i] /= sum;
  const n = Math.floor(x.length / 3), y = new Float32Array(n);
  for (let j = 0; j < n; j++) {
    const c = 3 * j;
    let acc = 0;
    for (let i = 0; i < TAPS; i++) {
      const s = c + i - M;
      if (s >= 0 && s < x.length) acc += h[i] * x[s];
    }
    y[j] = acc;
  }
  return y;
}
