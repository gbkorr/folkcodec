// SPDX-License-Identifier: MIT
// WAV output: 16-bit PCM, mono, little-endian.

/**
 * A WAV file of float samples (nominally within [-1, 1]; beyond is clipped),
 * rounded to 16 bits. Returns an ArrayBuffer.
 */
export function encodeWav16(pcm, sampleRate) {
  const n = pcm.length;
  const buf = new ArrayBuffer(44 + 2 * n);
  const v = new DataView(buf);
  const str = (o, s) => { for (let i = 0; i < s.length; i++) v.setUint8(o + i, s.charCodeAt(i)); };
  str(0, "RIFF");
  v.setUint32(4, 36 + 2 * n, true);
  str(8, "WAVE");
  str(12, "fmt ");
  v.setUint32(16, 16, true);          // fmt chunk size
  v.setUint16(20, 1, true);           // PCM
  v.setUint16(22, 1, true);           // mono
  v.setUint32(24, sampleRate, true);
  v.setUint32(28, sampleRate * 2, true);
  v.setUint16(32, 2, true);           // block align
  v.setUint16(34, 16, true);          // bits per sample
  str(36, "data");
  v.setUint32(40, 2 * n, true);
  const out = new Int16Array(buf, 44, n);   // 44 is even: aligned; WAV and all supported hosts are little-endian
  for (let i = 0; i < n; i++) {
    const x = Math.round(pcm[i] * 32767);
    out[i] = x > 32767 ? 32767 : x < -32767 ? -32767 : x || 0;   // NaN -> 0
  }
  return buf;
}
