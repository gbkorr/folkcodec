// SPDX-License-Identifier: MIT
//
// Tests the WebAssembly build of libfkc as the transcoder uses it, under Node.
//
//   node test/node-test.mjs <site_dir> [in.wav ...]
//
// site_dir is a built site (web/build.sh). Without WAV files it encodes a
// synthetic signal. For each input (mono or stereo, 16 kHz, 16-bit) it:
//   - encodes with the wasm build at 2000 bit/s (slot cap 14) and times it;
//   - decodes the result with the wasm build and checks its length;
//   - with FKC=<path to a native fkc tool> in the environment, also compares
//     the stream with the native encoder's (fkc encode -j 1) byte for byte,
//     decodes the wasm stream with the native decoder, and compares that with
//     the wasm decode (they must agree to within one 16-bit step).
// It also runs the transcoder's worker (encode/worker.js) once, through a
// minimal stand-in for the Worker API, to check the messages it sends.

import { execFileSync } from "node:child_process";
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join, resolve, basename } from "node:path";
import { pathToFileURL } from "node:url";

const [siteArg, ...wavs] = process.argv.slice(2);
if (!siteArg) {
  console.error("usage: node test/node-test.mjs <site_dir> [in.wav ...]");
  process.exit(2);
}
const site = resolve(siteArg);
const api = await import(pathToFileURL(join(site, "encode", "fkc-api.js")));
const fkc = await api.loadFkc();
const native = process.env.FKC || "";
const tmp = mkdtempSync(join(tmpdir(), "fkc-web-test-"));
let failures = 0;
const fail = msg => { failures++; console.log("  FAIL " + msg); };

console.log(`libfkc ${fkc.version()} (wasm)` + (native ? `, native: ${native}` : ""));

/** 16-bit PCM WAV -> channels of float samples (v / 32768, as the fkc tool reads them). */
function readWav16(buf) {
  const v = new DataView(buf.buffer, buf.byteOffset, buf.byteLength);
  let p = 12, fmt = null;
  while (p + 8 <= buf.length) {
    const id = buf.toString("latin1", p, p + 4), size = v.getUint32(p + 4, true);
    if (id === "fmt ") fmt = { channels: v.getUint16(p + 10, true), rate: v.getUint32(p + 12, true), bits: v.getUint16(p + 22, true) };
    if (id === "data") {
      if (!fmt || fmt.bits !== 16) throw new Error("only 16-bit PCM WAV");
      const n = Math.floor(Math.min(size, buf.length - p - 8) / (2 * fmt.channels));
      const ch = Array.from({ length: fmt.channels }, () => new Float32Array(n));
      for (let i = 0; i < n; i++)
        for (let c = 0; c < fmt.channels; c++) ch[c][i] = v.getInt16(p + 8 + 2 * (i * fmt.channels + c), true) / 32768;
      return { rate: fmt.rate, channels: ch };
    }
    p += 8 + size + (size & 1);
  }
  throw new Error("no data chunk");
}

function synthetic() {
  // 20 s: a gliding harmonic voice over a drone, with some noise
  const n = 20 * 16000, x = new Float32Array(n);
  let ph = 0, seed = 1;
  for (let i = 0; i < n; i++) {
    const t = i / 16000, f0 = 196 * (1 + 0.03 * Math.sin(2 * Math.PI * 0.3 * t));
    ph += 2 * Math.PI * f0 / 16000;
    let s = 0;
    for (let h = 1; h <= 8; h++) s += Math.sin(h * ph) / h;
    seed = (seed * 1103515245 + 12345) >>> 0;
    x[i] = 0.2 * s + 0.1 * Math.sin(2 * Math.PI * 98 * t) + 0.01 * (seed / 2 ** 32 - 0.5);
  }
  return x;
}

const inputs = wavs.length ? wavs.map(f => ({ name: basename(f), path: f })) : [{ name: "synthetic", path: null }];
for (const inp of inputs) {
  let pcm;
  if (inp.path) {
    const w = readWav16(readFileSync(inp.path));
    if (w.rate !== 16000) { fail(`${inp.name}: ${w.rate} Hz, expected 16000`); continue; }
    pcm = w.channels.length === 2 ? fkc.downmixStereo(w.channels[0], w.channels[1]) : w.channels[0];
  } else {
    pcm = synthetic();
    inp.path = join(tmp, "synthetic.wav");
    // write it as 16-bit so that the native tool reads the same samples
    const q = Int16Array.from(pcm, s => Math.max(-32768, Math.min(32767, Math.round(s * 32768))));
    pcm = Float32Array.from(q, s => s / 32768);
    const h = Buffer.alloc(44);
    h.write("RIFF", 0); h.writeUInt32LE(36 + q.byteLength, 4); h.write("WAVEfmt ", 8);
    h.writeUInt32LE(16, 16); h.writeUInt16LE(1, 20); h.writeUInt16LE(1, 22); h.writeUInt32LE(16000, 24);
    h.writeUInt32LE(32000, 28); h.writeUInt16LE(2, 32); h.writeUInt16LE(16, 34); h.write("data", 36);
    h.writeUInt32LE(q.byteLength, 40);
    writeFileSync(inp.path, Buffer.concat([h, Buffer.from(q.buffer)]));
  }
  const secs = pcm.length / 16000;
  const t0 = performance.now();
  const { bytes, stats } = fkc.encode(pcm, { bitrate: 2000, K: 14 });
  const encMs = performance.now() - t0;
  const t1 = performance.now();
  const dec = fkc.decode(bytes);
  const decMs = performance.now() - t1;
  console.log(`${inp.name}: ${secs.toFixed(1)} s -> ${bytes.length} bytes (${(bytes.length * 8 / secs).toFixed(0)} bit/s), ` +
    `encode ${(encMs / 1000).toFixed(2)} s (${(secs / (encMs / 1000)).toFixed(1)}x real time), ` +
    `decode ${(decMs / 1000).toFixed(2)} s; ${stats.tracks} tracks, ${stats.probes} probes`);
  if (dec.pcm.length !== (dec.nframes - 1) * 320) fail(`${inp.name}: decoded length ${dec.pcm.length}`);
  if (dec.params.qf.length !== dec.nframes * dec.K) fail(`${inp.name}: params length`);

  if (!native) continue;
  // the native encoder on the same samples, one thread
  const nat = join(tmp, "native.fkc"), ours = join(tmp, "wasm.fkc"), natWav = join(tmp, "native.wav");
  writeFileSync(ours, bytes);
  execFileSync(native, ["encode", "-b", "2000", "-k", "14", "-j", "1", inp.path, nat], { stdio: "ignore" });
  const nb = readFileSync(nat);
  if (Buffer.compare(nb, Buffer.from(bytes)) === 0) console.log("  stream: identical to the native encoder's");
  else {
    let i = 0;
    while (i < nb.length && i < bytes.length && nb[i] === bytes[i]) i++;
    console.log(`  stream: DIFFERS from the native encoder's (native ${nb.length} bytes, first difference at byte ${i})`);
  }
  // the native decoder on the wasm stream; then compare the samples
  execFileSync(native, ["decode", ours, natWav], { stdio: "ignore" });
  const nd = readWav16(readFileSync(natWav)).channels[0];
  if (nd.length !== dec.pcm.length) { fail(`${inp.name}: native decode has ${nd.length} samples, wasm ${dec.pcm.length}`); continue; }
  // the tool writes trunc(clamp(x) * 32767); do the same with the wasm samples
  let maxd = 0, ndiff = 0;
  for (let i = 0; i < nd.length; i++) {
    const w = Math.trunc(Math.max(-1, Math.min(1, dec.pcm[i])) * 32767);
    const d = Math.abs(w - Math.round(nd[i] * 32768));
    if (d) ndiff++;
    if (d > maxd) maxd = d;
  }
  console.log(`  decode: wasm vs native, max difference ${maxd} LSB (16-bit), ${ndiff} of ${nd.length} samples differ`);
  if (maxd > 1) fail(`${inp.name}: wasm and native decodes differ by ${maxd} LSB`);
}

// ---- the worker, through a minimal Worker stand-in ----
{
  const sent = [];
  globalThis.self = globalThis;
  globalThis.postMessage = (msg) => sent.push(msg);
  await import(pathToFileURL(join(site, "encode", "worker.js")));
  const pcm = synthetic().subarray(0, 5 * 16000);
  await globalThis.onmessage({ data: { type: "encode", channels: [pcm.slice()], bitrate: 1500, K: 14 } });
  const done = sent.find(m => m.type === "encoded");
  if (!done) fail("worker: no 'encoded' message: " + JSON.stringify(sent.map(m => m.type + (m.message ? ": " + m.message : ""))));
  else {
    console.log(`worker: encoded ${done.bytes.length} bytes; spectrograms ${done.specIn.cols}x${done.specIn.rows} and ` +
      `${done.specOut.cols}x${done.specOut.rows}; ${done.summary.tracks} tracks, peak ${done.summary.peak} partials`);
    sent.length = 0;
    await globalThis.onmessage({ data: { type: "decode", bytes: done.bytes } });
    const d = sent.find(m => m.type === "decoded");
    if (!d || d.pcm.length !== done.decoded.length) fail("worker: decode of its own stream");
    else console.log(`worker: decoded ${d.pcm.length} samples, header K=${d.info.K} nframes=${d.info.nframes}`);
    sent.length = 0;
    await globalThis.onmessage({ data: { type: "decode", bytes: new Uint8Array([1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12]) } });
    const e = sent.find(m => m.type === "error");
    if (!e) fail("worker: no error for a non-fkc file"); else console.log(`worker: a non-fkc file gives "${e.message}"`);
  }
}

rmSync(tmp, { recursive: true, force: true });
console.log(failures ? `${failures} FAILED` : "all passed");
process.exit(failures ? 1 : 0);
