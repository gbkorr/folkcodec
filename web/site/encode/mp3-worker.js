// SPDX-License-Identifier: MIT
//
// MP3 encoding with lamejs (vendor/lamejs, LGPL-3.0), in a classic worker of
// its own so that the encoder is fetched only when someone asks for an MP3.
//
//   in:  { pcm: Float32Array (mono), sampleRate, kbps }
//   out: { type: "progress", done: 0..1 } ... then { type: "done", blob } or { type: "error", message }

/* global lamejs */
importScripts("../vendor/lamejs/lame.min.js");

self.onmessage = e => {
  const { pcm, sampleRate, kbps } = e.data;
  try {
    const enc = new lamejs.Mp3Encoder(1, sampleRate, kbps);
    const BLOCK = 1152 * 16, parts = [];
    const buf = new Int16Array(BLOCK);
    let last = 0;
    for (let i = 0; i < pcm.length; i += BLOCK) {
      const n = Math.min(BLOCK, pcm.length - i);
      for (let j = 0; j < n; j++) {
        const x = Math.round(pcm[i + j] * 32767);
        buf[j] = x > 32767 ? 32767 : x < -32767 ? -32767 : x || 0;
      }
      const out = enc.encodeBuffer(n === BLOCK ? buf : buf.subarray(0, n));
      if (out.length) parts.push(new Uint8Array(out));
      const done = i / pcm.length;
      if (done - last > 0.02) { self.postMessage({ type: "progress", done }); last = done; }
    }
    const tail = enc.flush();
    if (tail.length) parts.push(new Uint8Array(tail));
    self.postMessage({ type: "done", blob: new Blob(parts, { type: "audio/mpeg" }) });
  } catch (err) {
    self.postMessage({ type: "error", message: "MP3 encoding failed: " + (err?.message || err) });
  }
};
