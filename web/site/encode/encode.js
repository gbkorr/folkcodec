// SPDX-License-Identifier: MIT
//
// The transcoder page.
//
// - An audio file is decoded by the browser (audio-in.js) to 16 kHz, then
//   encoded with libfkc in a worker (worker.js) at the chosen rate; the page
//   plays the input and the decoded result, offers the .fkc file and shows
//   statistics.
// - An .fkc file is decoded in the worker; the page plays it and converts it
//   to MP3 (lamejs, mp3-worker.js) or WAV (wav.js).

import { ABPlayer, formatTime } from "../assets/player.js";
import { decodeAudioFile } from "./audio-in.js";
import { encodeWav16 } from "./wav.js";
import { MIN_INPUT_SAMPLES } from "./fkc-constants.js";

// ---- settings ----

// The rates offered: the one table that maps a choice to the encoder's
// settings (bit rate, slot cap K; K 0 lets the library choose it from the
// rate, 8 per kbit/s). Guidance from SPEC §1.1 and §2: 2 kbit/s is the
// default and the rate for most uses, 4 kbit/s the high-quality variant.
// note: shown after the rate in the menu. speed: a rough encoding speed
// (times real time) in a desktop browser, for the progress dial only.
const RATES = [
  { bps: 1500, K: 0, speed: 11, note: "lowest" },
  { bps: 2000, K: 0, speed: 10, note: "default", default: true },
  { bps: 3000, K: 0, speed: 9 },
  { bps: 4000, K: 0, speed: 9, note: "high quality" },
];
const MAX_MINUTES = 20;          // the encoder needs about 50 MB of memory per minute (SPEC §7.13)
const MAX_FILE_BYTES = 1 << 30;  // refuse to read larger files at all
const MP3_KBPS = 48;             // 16 kHz mono

// ---- elements ----
const $ = id => document.getElementById(id);
const fileInput = $("file"), fileinfo = $("fileinfo");
const encodePanel = $("encode-panel"), encodeBtn = $("encode"), rateSelect = $("rate");
const statusEl = $("status"), statusText = $("status-text"), needle = $("needle");
const resultEl = $("result"), versionsEl = $("versions"), downloadsEl = $("downloads");
const statsEl = $("stats"), bitsEl = $("bits");
const player = new ABPlayer(resultEl.querySelector(".transport"));

// the dial's scale marks
for (let i = 0; i <= 8; i++) {
  const a = (-68 + 17 * i) * Math.PI / 180, r1 = 26, r2 = i % 4 ? 23 : 21;
  const l = document.createElementNS("http://www.w3.org/2000/svg", "line");
  l.setAttribute("x1", 32 + r1 * Math.sin(a)); l.setAttribute("y1", 34 - r1 * Math.cos(a));
  l.setAttribute("x2", 32 + r2 * Math.sin(a)); l.setAttribute("y2", 34 - r2 * Math.cos(a));
  document.querySelector("#gauge .ticks").append(l);
}

// ---- state ----
let source = null;     // { file, kind: "audio" | "fkc", baseName, audio?: { channels, duration } }
let result = null;     // what the worker returned, plus the page's blob URLs
let busy = false;
let urls = [];         // blob URLs of the current result (revoked on the next one)

// ---- the worker ----
let worker = null;
function getWorker() {
  if (!worker) {
    worker = new Worker(new URL("./worker.js", import.meta.url), { type: "module" });
    worker.onerror = e => {
      e.preventDefault?.();
      finishJob();
      showError("The encoder could not start in this browser (" + (e.message || "worker error") + "). " +
                "It needs a recent browser with WebAssembly and module workers.");
      worker = null;
    };
  }
  return worker;
}
function runJob(msg, transfer = []) {
  return new Promise((resolve, reject) => {
    const w = getWorker();
    w.onmessage = e => {
      const m = e.data;
      if (m.type === "stage") showStage(m.stage);
      else if (m.type === "error") reject(new Error(m.message));
      else resolve(m);
    };
    w.postMessage(msg, transfer);
  });
}

// ---- the rate menu ----
for (const r of RATES)
  rateSelect.add(new Option(`${r.bps / 1000} kbit/s` + (r.note ? ` (${r.note})` : ""), r.bps, r.default, r.default));
const chosenRate = () => RATES.find(r => r.bps === +rateSelect.value);
rateSelect.addEventListener("change", updateEncodeButton);

function updateEncodeButton() {
  encodeBtn.disabled = busy || !source || source.kind !== "audio" || !source.audio;
  const r = chosenRate();
  const same = result && result.kind === "encoded" && result.rate.bps === r.bps && result.source === source;
  encodeBtn.textContent = same ? "Encoded" : result?.kind === "encoded" && result.source === source ? "Encode again" : "Encode";
  if (same) encodeBtn.disabled = true;
}

// ---- status line and the dial ----
let timer = null;
function startJob(label, estimateSec) {
  busy = true;
  updateEncodeButton();
  statusEl.hidden = false;
  statusEl.classList.remove("error");
  statusEl.classList.add("working");
  const t0 = performance.now();
  const tick = () => {
    const s = (performance.now() - t0) / 1000;
    statusText.textContent = `${stageLabel || label}… ${formatTime(s)}` +
      (estimateSec ? ` (about ${formatTime(Math.max(estimateSec, 1))} on a typical computer)` : "");
    // the needle follows the estimate and waits near the end of the scale
    const f = estimateSec ? Math.min(0.95, s / estimateSec) : (s % 4) / 4;
    needle.style.transform = `rotate(${-68 + 136 * f}deg)`;
  };
  stageLabel = "";
  tick();
  timer = setInterval(tick, 250);
}
let stageLabel = "";
function showStage(stage) {
  stageLabel = { encoding: "Encoding", decoding: "Decoding" }[stage] || "";
}
function finishJob() {
  busy = false;
  clearInterval(timer);
  statusEl.classList.remove("working");
  statusEl.hidden = true;
  updateEncodeButton();
}
function showError(message) {
  statusEl.hidden = false;
  statusEl.classList.add("error");
  statusText.textContent = message;
}

// ---- choosing a file: the button, or a file dropped anywhere on the page ----
fileInput.addEventListener("change", () => fileInput.files[0] && openFile(fileInput.files[0]));
const draggingFiles = e => [...(e.dataTransfer?.types || [])].includes("Files");
let dragDepth = 0;     // dragenter and dragleave fire for every element crossed
document.addEventListener("dragenter", e => {
  if (!draggingFiles(e)) return;
  e.preventDefault();
  if (dragDepth++ === 0) document.body.classList.add("dragging");
});
document.addEventListener("dragover", e => {
  if (!draggingFiles(e)) return;
  e.preventDefault();
  e.dataTransfer.dropEffect = "copy";
});
document.addEventListener("dragleave", e => {
  if (draggingFiles(e) && --dragDepth <= 0) { dragDepth = 0; document.body.classList.remove("dragging"); }
});
document.addEventListener("drop", e => {
  if (!draggingFiles(e)) return;
  e.preventDefault();
  dragDepth = 0;
  document.body.classList.remove("dragging");
  const f = e.dataTransfer.files[0];
  if (f) openFile(f);
});

const sizeText = b => b < 1024 ? b + " bytes" : b < 1048576 ? (b / 1024).toFixed(b < 10240 ? 1 : 0) + " kB"
  : (b / 1048576).toFixed(1) + " MB";

async function openFile(file) {
  if (busy) return;
  clearResult();
  statusEl.hidden = true;
  const baseName = file.name.replace(/\.[^.]*$/, "") || "audio";
  if (file.size > MAX_FILE_BYTES) return showError(`This file is ${sizeText(file.size)}; the page reads files up to 1 GB.`);
  const data = await file.arrayBuffer();
  const head = new Uint8Array(data, 0, Math.min(3, data.byteLength));
  const isFkc = head.length === 3 && head[0] === 0x46 && head[1] === 0x4B && head[2] === 0x43;   // "FKC"
  source = { file, baseName, kind: isFkc ? "fkc" : "audio" };
  const mine = source;
  encodePanel.hidden = isFkc;
  fileinfo.hidden = false;
  fileinfo.textContent = `${file.name} · ${sizeText(file.size)}`;
  if (isFkc) return decodeFkc(mine, new Uint8Array(data));

  startJob("Reading the file");
  try {
    const audio = await decodeAudioFile(data);
    if (source !== mine) return;
    const n = audio.channels[0].length;
    if (n < MIN_INPUT_SAMPLES) throw new Error("This file is too short to encode (fkc needs at least 40 ms).");
    if (audio.duration > MAX_MINUTES * 60)
      throw new Error(`This recording is ${formatTime(audio.duration)} long; the page encodes up to ${MAX_MINUTES} minutes ` +
                      "(the encoder holds the whole file in memory). Use the fkc command-line tool for longer files.");
    mine.audio = audio;
    const ch = audio.channels.length;
    fileinfo.textContent = `${file.name} · ${sizeText(file.size)} · ${formatTime(audio.duration)} · ` +
      `${ch === 1 ? "mono" : ch === 2 ? "stereo" : ch + " channels"}, encoded as 16 kHz mono`;
    finishJob();
    encodeBtn.focus();
  } catch (e) {
    finishJob();
    if (source === mine) showError(e.message);
  }
}

// ---- encoding ----
encodeBtn.addEventListener("click", async () => {
  const src = source, rate = chosenRate();
  if (!src?.audio || busy) return;
  clearResult();
  startJob("Encoding", src.audio.duration / rate.speed * 1.15);
  try {
    // the channels are copied to the worker (not transferred): a later re-encode needs them
    const r = await runJob({ type: "encode", channels: src.audio.channels, bitrate: rate.bps, K: rate.K });
    finishJob();
    if (source !== src) return;
    showEncoded(src, rate, r);
  } catch (e) {
    finishJob();
    showError(e.message);
  }
});

async function decodeFkc(src, bytes) {
  startJob("Decoding");
  try {
    const r = await runJob({ type: "decode", bytes }, [bytes.buffer]);
    finishJob();
    if (source !== src) return;
    showDecoded(src, r);
  } catch (e) {
    finishJob();
    showError(e.message);
  }
}

// ---- results ----
function blobUrl(parts, type) {
  const u = URL.createObjectURL(new Blob(parts, { type }));
  urls.push(u);
  return u;
}
function clearResult() {
  player.pause();
  for (const u of urls) { player.forget(u); URL.revokeObjectURL(u); }
  urls = [];
  result = null;
  resultEl.hidden = true;
  updateEncodeButton();
}

function versionButtons(list) {
  versionsEl.replaceChildren();
  for (const v of list) {
    const b = document.createElement("button");
    b.type = "button";
    b.className = "v";
    b.dataset.key = v.key;
    b.setAttribute("aria-pressed", "false");
    b.innerHTML = `<span class="label"></span><span class="sub"></span>`;
    b.querySelector(".label").textContent = v.label;
    b.querySelector(".sub").textContent = v.sub;
    b.addEventListener("click", () => player.select({ group: result.id, key: v.key, url: v.url, title: v.title, subtitle: v.label + " " + v.sub }));
    versionsEl.append(b);
  }
}
player.onselect = (group, key) => {
  for (const b of versionsEl.querySelectorAll("button.v"))
    b.setAttribute("aria-pressed", String(b.dataset.key === key));
};

function download(url, name) {
  const a = document.createElement("a");
  a.href = url;
  a.download = name;
  document.body.append(a);
  a.click();
  a.remove();
}

/** Download buttons for decoded audio: MP3 (made on demand) and WAV. */
function audioDownloads(pcm, baseName, primary) {
  const mp3 = document.createElement("button");
  mp3.type = "button";
  mp3.className = primary ? "primary" : "";
  mp3.textContent = primary ? "Download as MP3" : "MP3";
  let mp3Url = null;
  mp3.addEventListener("click", () => {
    if (mp3Url) return download(mp3Url, baseName + ".mp3");
    mp3.disabled = true;
    const label = mp3.textContent;
    const w = new Worker(new URL("./mp3-worker.js", import.meta.url));
    w.onmessage = e => {
      const m = e.data;
      if (m.type === "progress") { mp3.textContent = `MP3… ${Math.round(100 * m.done)} %`; return; }
      w.terminate();
      mp3.disabled = false;
      mp3.textContent = label;
      if (m.type === "error") return showError(m.message);
      mp3Url = URL.createObjectURL(m.blob);
      urls.push(mp3Url);
      download(mp3Url, baseName + ".mp3");
    };
    w.onerror = () => { mp3.disabled = false; mp3.textContent = label; showError("The MP3 encoder could not be loaded."); };
    w.postMessage({ pcm, sampleRate: 16000, kbps: MP3_KBPS });
  });
  const wav = document.createElement("button");
  wav.type = "button";
  wav.textContent = "WAV";
  wav.addEventListener("click", () => download(result.wavOut, baseName + ".wav"));
  return [mp3, wav];
}

function showEncoded(src, rate, r) {
  const dur = r.input.length / 16000;
  result = { kind: "encoded", id: "enc" + Date.now(), source: src, rate, ...r, duration: dur };
  const wavIn = blobUrl([encodeWav16(r.input, 16000)], "audio/wav");
  result.wavOut = blobUrl([encodeWav16(r.decoded, 16000)], "audio/wav");
  const fkcUrl = blobUrl([r.bytes], "application/octet-stream");
  const title = src.file.name;
  versionButtons([
    { key: "in", label: "Original", sub: "16 kHz mono", url: wavIn, title },
    { key: "fkc", label: "fkc", sub: `${rate.bps / 1000} kbit/s`, url: result.wavOut, title },
  ]);
  player.prepare([wavIn, result.wavOut], result.id);
  player.select({ group: result.id, key: "fkc", url: result.wavOut, title, subtitle: `fkc ${rate.bps / 1000} kbit/s`, autoplay: false });

  const dl = document.createElement("button");
  dl.type = "button";
  dl.className = "primary";
  dl.textContent = `Download ${src.baseName}.fkc · ${sizeText(r.bytes.length)}`;
  dl.addEventListener("click", () => download(fkcUrl, src.baseName + ".fkc"));
  const more = document.createElement("span");
  more.className = "more";
  more.append("the decoded audio as ", ...audioDownloads(r.decoded, src.baseName + "-fkc", false));
  more.querySelectorAll("button").forEach(b => b.classList.add("link"));
  more.insertBefore(document.createTextNode(" or "), more.lastChild);
  downloadsEl.replaceChildren(dl, more);

  // statistics
  const bits = r.bytes.length * 8;
  const s = r.summary;
  statsEl.replaceChildren();
  stat("Bit rate", `${Math.round(bits / dur)} bit/s`, `target ${rate.bps}`);
  stat("Size", sizeText(r.bytes.length), `1 : ${Math.round(src.file.size / r.bytes.length)} of the input file (${sizeText(src.file.size)})`);
  stat("Duration", formatTime(dur), `${Math.round(dur * 50)} frames of 20 ms`);
  stat("Encoding time", `${(r.encodeMs / 1000).toFixed(1)} s`, `${(dur / (r.encodeMs / 1000)).toFixed(1)} × real time, in this browser`);
  stat("Partial tracks", String(s.tracks), `${(s.tracks / dur).toFixed(1)} per second`);
  stat("Partials at once", `${s.mean.toFixed(1)} on average`, `at most ${s.peak} of ${r.stats.K}`);
  showBits(r.groups, bits);
  resultEl.hidden = false;
  updateEncodeButton();
  resultEl.scrollIntoView({ behavior: "smooth", block: "start" });
}

function showDecoded(src, r) {
  const dur = r.pcm.length / 16000;
  result = { kind: "decoded", id: "dec" + Date.now(), source: src, ...r, duration: dur };
  result.wavOut = blobUrl([encodeWav16(r.pcm, 16000)], "audio/wav");
  const title = src.file.name;
  versionButtons([{ key: "fkc", label: "fkc", sub: "decoded", url: result.wavOut, title }]);
  player.select({ group: result.id, key: "fkc", url: result.wavOut, title, subtitle: "fkc, decoded", autoplay: false });
  const [mp3, wav] = audioDownloads(r.pcm, src.baseName, true);
  const more = document.createElement("span");
  more.className = "more";
  wav.classList.add("link");
  more.append("or as ", wav, " (16-bit, 16 kHz mono)");
  downloadsEl.replaceChildren(mp3, more);

  const bits = src.file.size * 8, i = r.info, s = r.summary;
  statsEl.replaceChildren();
  stat("Bit rate", `${Math.round(bits / (i.nframes / 50))} bit/s`, `${sizeText(src.file.size)}`);
  stat("Duration", formatTime(dur), `${i.nframes} frames of 20 ms` + (i.truncated ? ", truncated" : ""));
  stat("Partial tracks", String(s.tracks), `${(s.tracks / Math.max(dur, 0.02)).toFixed(1)} per second`);
  stat("Partials at once", `${s.mean.toFixed(1)} on average`, `at most ${s.peak} of ${i.K} slots`);
  stat("Stream", `format version ${i.version}`, `slot cap K = ${i.K}; decoded by libfkc ${i.lib}`);
  bitsEl.hidden = true;
  if (i.truncated) showError("This file is truncated: it ends before the frame count its header gives. The complete frames are decoded.");
  resultEl.hidden = false;
}

function stat(term, value, note) {
  const dt = document.createElement("dt"), dd = document.createElement("dd");
  dt.textContent = term;
  dd.textContent = value;
  if (note) {
    const s = document.createElement("span");
    s.textContent = note;
    dd.append(s);
  }
  statsEl.append(dt, dd);
}

// where the bits went (SPEC §7.14), as one thin bar
function showBits(groups, total) {
  const parts = [
    ["deltas", "track updates", groups.deltas],
    ["births", "track births", groups.births],
    ["alive", "alive flags", groups.alive],
    ["noise", "noise bands", groups.noise],
  ];
  const sum = parts.reduce((a, p) => a + p[2], 0);
  parts.push(["other", "header and coder", Math.max(0, total - sum)]);
  const all = Math.max(total, sum);
  const bar = $("bitbar"), legend = $("bitlegend");
  bar.replaceChildren();
  legend.replaceChildren();
  for (const [cls, label, v] of parts) {
    const pct = 100 * v / all;
    const seg = document.createElement("span");
    seg.className = cls;
    seg.style.width = pct + "%";
    bar.append(seg);
    const li = document.createElement("li");
    li.innerHTML = `<i class="${cls}"></i>`;
    li.append(`${label} ${pct < 1 ? pct.toFixed(1) : Math.round(pct)} %`);
    legend.append(li);
  }
  bitsEl.hidden = false;
}

// Space plays or pauses when the focus is not on a control
document.addEventListener("keydown", e => {
  if (e.key !== " " || e.ctrlKey || e.metaKey || e.altKey || !result) return;
  if (/^(INPUT|BUTTON|A|SELECT|TEXTAREA|LABEL)$/.test(e.target.tagName)) return;
  e.preventDefault();
  player.toggle();
});
