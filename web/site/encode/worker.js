// SPDX-License-Identifier: MIT
//
// The transcoder's worker: runs libfkc (WebAssembly) and the spectrograms off
// the page's thread. One job at a time; the page waits for the answer.
//
// Messages in:
//   { type: "encode", channels: [Float32Array, ...], bitrate, K }
//        16 kHz samples per channel; stereo is downmixed by libfkc's
//        correlation-gated downmix, more channels are averaged
//   { type: "decode", bytes: Uint8Array }      an .fkc file
// Messages out:
//   { type: "stage", stage }                   what it is doing now
//   { type: "encoded", ... }  /  { type: "decoded", ... }   (see below)
//   { type: "error", message }

import { loadFkc, FkcError, bitGroups, partialSummary } from "./fkc-api.js";
import { computeSpectrogram, hopFor, referenceLevel, toLevels } from "./spectrogram.js";

// The longest .fkc file the page decodes: the decoded samples and the
// parameters are held in memory (about 4 MB per minute).
const MAX_DECODE_MINUTES = 90;

let fkcPromise = loadFkc();

const stage = s => self.postMessage({ type: "stage", stage: s });

/** Spectrograms of the input and the decoded audio on the same scale and columns. */
function spectrograms(input, decoded) {
  const n = input ? input.length : decoded.length, hop = hopFor(n);
  const a = input ? computeSpectrogram(input, hop) : null;
  const b = computeSpectrogram(decoded, hop, n);
  const ref = referenceLevel(a || b);
  return { specIn: a && toLevels(a, ref), specOut: toLevels(b, ref) };
}

function mono(fkc, channels) {
  if (channels.length === 1) return channels[0];
  if (channels.length === 2) return fkc.downmixStereo(channels[0], channels[1]);
  const n = channels[0].length, out = new Float32Array(n);
  for (const ch of channels) for (let i = 0; i < n; i++) out[i] += ch[i];
  for (let i = 0; i < n; i++) out[i] /= channels.length;
  return out;
}

async function encode({ channels, bitrate, K }) {
  const fkc = await fkcPromise;
  const input = mono(fkc, channels);
  stage("encoding");
  const t0 = performance.now();
  const { bytes, stats } = fkc.encode(input, { bitrate, K });
  const encodeMs = performance.now() - t0;
  stage("decoding");
  const dec = fkc.decode(bytes);
  stage("analysing");
  const { specIn, specOut } = spectrograms(input, dec.pcm);
  const msg = {
    type: "encoded", bytes, stats, groups: bitGroups(stats), encodeMs,
    input, decoded: dec.pcm, specIn, specOut,
    tracks: { ...dec.params, K: dec.K, nframes: dec.nframes },
    summary: partialSummary(dec.params, dec.K, dec.nframes),
  };
  self.postMessage(msg, [bytes.buffer, input.buffer, dec.pcm.buffer, specIn.levels.buffer, specOut.levels.buffer]);
}

async function decode({ bytes }) {
  const fkc = await fkcPromise;
  const head = fkc.parseHeader(bytes);
  const minutes = head.nframes / 50 / 60;
  if (minutes > MAX_DECODE_MINUTES)
    throw new Error(`This stream is ${Math.round(minutes)} minutes long; the page decodes up to ${MAX_DECODE_MINUTES} minutes. ` +
                    "Use the fkc command-line tool for longer files.");
  stage("decoding");
  const dec = fkc.decode(bytes);
  stage("analysing");
  const { specOut } = spectrograms(null, dec.pcm);
  self.postMessage({
    type: "decoded", pcm: dec.pcm, specOut,
    info: { ...head, K: dec.K, nframes: dec.nframes, truncated: dec.truncated, lib: fkc.version() },
    tracks: { ...dec.params, K: dec.K, nframes: dec.nframes },
    summary: partialSummary(dec.params, dec.K, dec.nframes),
  }, [dec.pcm.buffer, specOut.levels.buffer]);
}

self.onmessage = async e => {
  const job = e.data;
  try {
    if (job.type === "encode") await encode(job);
    else if (job.type === "decode") await decode(job);
    else throw new Error("unknown job " + job.type);
  } catch (err) {
    let message = err?.message || String(err);
    if (err instanceof FkcError) {
      if (err.code === -4) message = "The browser ran out of memory for this file. Try a shorter file, or the fkc command-line tool.";
      else if (err.code === -2 || err.code === -6) message = "This is not an fkc file this version can read (" + err.message + ").";
    } else {
      // an abort inside the module (e.g. memory) leaves it unusable: start afresh
      fkcPromise = loadFkc();
      if (/memory|alloc/i.test(message)) message = "The browser ran out of memory for this file. Try a shorter file, or the fkc command-line tool.";
    }
    self.postMessage({ type: "error", message });
  }
};
