// SPDX-License-Identifier: MIT
//
// The transcoder page.
//
// - An audio file is decoded by the browser (audio-in.js) to 16 kHz, then
//   encoded with libfkc in a worker (worker.js) at the chosen rate; the page
//   plays the input and the decoded result, offers the .fkc file and shows
//   statistics and spectrograms.
// - An .fkc file is decoded in the worker; the page plays it and converts it
//   to MP3 (lamejs, mp3-worker.js) or WAV (wav.js).

import { ABPlayer, formatTime } from "../assets/player.js";
import { decodeAudioFile } from "./audio-in.js";
import { encodeWav16 } from "./wav.js";
import { paintSpectrogram, freqRow, ROWS } from "./spectrogram.js";
import { freqOfIndex, QA_INACTIVE, MIN_INPUT_SAMPLES } from "./fkc-constants.js";

// ---- settings ----

// The rates offered: the one table that maps a choice to the encoder's
// settings (bit rate, slot cap K; K 0 lets the library choose it from the
// rate, 8 per kbit/s). Guidance from SPEC §1.1 and §2: 2 kbit/s is the
// default and the rate for most uses, 4 kbit/s the high-quality variant. speed: a rough
// encoding speed (times real time) in a desktop browser, for the progress
// dial only.
const RATES = [
  { bps: 1500, K: 0, speed: 11, note: "about the lowest rate that stays pleasant to listen to." },
  { bps: 2000, K: 0, speed: 10, note: "the default, and the rate for most uses.", default: true },
  { bps: 3000, K: 0, speed: 9, note: "between the default and the high-quality rate." },
  { bps: 4000, K: 0, speed: 9, note: "high quality." },
];
const MAX_MINUTES = 20;          // the encoder needs about 50 MB of memory per minute (SPEC §7.13)
const MAX_FILE_BYTES = 1 << 30;  // refuse to read larger files at all
const MP3_KBPS = 48;             // 16 kHz mono

// ---- elements ----
const $ = id => document.getElementById(id);
const fileInput = $("file"), drop = $("drop"), fileinfo = $("fileinfo");
const encodePanel = $("encode-panel"), encodeBtn = $("encode"), rateNote = $("rate-note");
const statusEl = $("status"), statusText = $("status-text"), needle = $("needle");
const resultEl = $("result"), versionsEl = $("versions"), downloadsEl = $("downloads");
const statsEl = $("stats"), bitsEl = $("bits");
const scroller = $("scroller"), lanesEl = $("lanes"), overlayBox = $("overlay");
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
let zoom = 0;          // pixels per second; 0 = the whole file in the width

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

// ---- the rate scale ----
const scale = $("scale");
for (const r of RATES) {
  const id = "rate-" + r.bps;
  const label = document.createElement("label");
  label.className = "stop";
  label.htmlFor = id;
  label.innerHTML = `<input type="radio" name="rate" id="${id}" value="${r.bps}"${r.default ? " checked" : ""}>` +
    `<span class="mark" aria-hidden="true"></span><span class="val">${r.bps / 1000}</span>`;
  scale.append(label);
}
scale.insertAdjacentHTML("beforeend", '<span class="unit">kbit/s</span>');
const chosenRate = () => RATES.find(r => r.bps === +scale.querySelector("input:checked").value);
function showRateNote() {
  const r = chosenRate();
  rateNote.innerHTML = `<b>${r.bps / 1000} kbit/s</b>: ${r.note}`;
}
scale.addEventListener("change", () => { showRateNote(); updateEncodeButton(); });
showRateNote();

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
  stageLabel = { encoding: "Encoding", decoding: "Decoding", analysing: "Drawing the spectrograms" }[stage] || "";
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

// ---- choosing a file ----
fileInput.addEventListener("change", () => fileInput.files[0] && openFile(fileInput.files[0]));
for (const ev of ["dragenter", "dragover"])
  drop.addEventListener(ev, e => { e.preventDefault(); drop.classList.add("over"); });
for (const ev of ["dragleave", "drop"])
  drop.addEventListener(ev, () => drop.classList.remove("over"));
drop.addEventListener("drop", e => {
  e.preventDefault();
  const f = e.dataTransfer?.files?.[0];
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
  result.versions = list;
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
  showSpectrograms([
    { title: "Original, 16 kHz mono", spec: r.specIn, overlay: true },
    { title: `fkc ${rate.bps / 1000} kbit/s, decoded`, spec: r.specOut },
  ], r.tracks, dur, "The coded partials are drawn over the original: each line is one partial track, darker when louder. " +
     "What the lines do not cover, the decoder fills with shaped noise.");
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
  showSpectrograms([{ title: "fkc, decoded", spec: r.specOut, overlay: true }], r.tracks, dur,
    "The coded partials are drawn over the decoded sound: each line is one partial track, darker when louder.");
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

// ---- spectrograms ----
let view = null;     // { lanes: [...], tracks, duration }

function showSpectrograms(lanes, tracks, duration, caption) {
  lanesEl.replaceChildren();
  view = { lanes: [], tracks, duration };
  for (const l of lanes) {
    const lane = document.createElement("div");
    lane.className = "lane";
    lane.innerHTML = `<div class="lane-title"></div><div class="plot"><div class="fticks" aria-hidden="true"></div>` +
      `<canvas class="base"></canvas></div>`;
    lane.querySelector(".lane-title").textContent = l.title;
    const plot = lane.querySelector(".plot"), base = lane.querySelector("canvas.base");
    base.setAttribute("role", "img");
    base.setAttribute("aria-label", "Spectrogram: " + l.title);
    paintSpectrogram(base, l.spec);
    let overlay = null;
    if (l.overlay) {
      overlay = document.createElement("canvas");
      overlay.className = "overlay";
      overlay.setAttribute("aria-hidden", "true");
      plot.append(overlay);
    }
    const ticks = lane.querySelector(".fticks");
    for (const f of [100, 200, 500, 1000, 2000, 4000]) {
      const t = document.createElement("span");
      t.style.top = (100 * freqRow(f) / ROWS) + "%";
      t.textContent = f >= 1000 ? f / 1000 + " kHz" : f + " Hz";
      ticks.append(t);
    }
    lanesEl.append(lane);
    view.lanes.push({ lane, plot, base, overlay, spec: l.spec });
  }
  view.axis = document.createElement("div");
  view.axis.className = "taxis";
  view.axis.setAttribute("aria-hidden", "true");
  view.cursor = document.createElement("div");
  view.cursor.className = "cursor";
  lanesEl.append(view.axis, view.cursor);
  $("spectro-caption").textContent = caption;
  $("overlay-label").hidden = !lanes.some(l => l.overlay);
  layout();
}

function layout() {
  if (!view) return;
  const w = zoom ? Math.max(scroller.clientWidth, Math.round(view.duration * zoom)) : scroller.clientWidth;
  lanesEl.style.width = w + "px";
  for (const l of view.lanes) {
    l.base.classList.toggle("faded", !!l.overlay && overlayBox.checked);
    if (l.overlay) {
      l.overlay.hidden = !overlayBox.checked;
      if (overlayBox.checked) drawTracks(l.overlay, l.spec, w, l.base.clientHeight);
    }
  }
  // time axis: a tick every 1, 2, 5, 10 ... seconds, at least 70 px apart
  const pxPerSec = w / (view.lanes[0].spec.cols * view.lanes[0].spec.hop / 16000);
  const step = [1, 2, 5, 10, 15, 30, 60, 120, 300, 600].find(s => s * pxPerSec >= 70) || 1200;
  view.axis.replaceChildren();
  for (let t = 0; t <= view.duration; t += step) {
    const s = document.createElement("span");
    s.style.left = t * pxPerSec + "px";
    s.textContent = formatTime(t);
    view.axis.append(s);
  }
  view.pxPerSec = pxPerSec;
  moveCursor(player.audio ? player.audio.currentTime : 0);
}

// the partial tracks as lines: slot k continues from frame t to t + 1 when it
// is active in both and does not start a new track at t + 1
function drawTracks(canvas, spec, cssWidth, cssHeight) {
  const dpr = window.devicePixelRatio || 1;
  const W = Math.min(16384, Math.round(cssWidth * dpr)), H = Math.round(cssHeight * dpr);
  canvas.width = W;
  canvas.height = H;
  const ctx = canvas.getContext("2d");
  const { qf, qa, born, K, nframes } = view.tracks;
  const span = spec.cols * spec.hop;                   // samples across the width
  const xOf = t => t * 320 / span * W, yOf = q => freqRow(freqOfIndex(q)) / ROWS * H;
  // four loudness classes, drawn quiet to loud
  const paths = [new Path2D(), new Path2D(), new Path2D(), new Path2D()];
  const cls = a => a >= -4 ? 3 : a >= -9 ? 2 : a >= -15 ? 1 : 0;
  for (let t = 0; t < nframes; t++) {
    for (let k = 0; k < K; k++) {
      const i = t * K + k, a = qa[i];
      if (a === QA_INACTIVE) continue;
      const x0 = xOf(t), y0 = yOf(qf[i]);
      const j = i + K;
      if (t + 1 < nframes && qa[j] !== QA_INACTIVE && !born[j]) {
        const p = paths[cls(Math.max(a, qa[j]))];
        p.moveTo(x0, y0);
        p.lineTo(xOf(t + 1), yOf(qf[j]));
      } else if (born[i]) {
        paths[cls(a)].rect(x0 - dpr / 2, y0 - dpr / 2, dpr, dpr);   // a one-frame track
      }
    }
  }
  ctx.lineWidth = 1.3 * dpr;
  ctx.lineCap = "round";
  const alpha = [0.35, 0.55, 0.8, 1];
  paths.forEach((p, c) => {
    ctx.strokeStyle = `rgba(154, 59, 38, ${alpha[c]})`;
    ctx.stroke(p);
  });
}

function moveCursor(t) {
  if (!view?.cursor) return;
  view.cursor.style.transform = `translateX(${t * view.pxPerSec}px)`;
  // keep the cursor in sight when zoomed in and playing
  if (zoom && player.audio && !player.audio.paused) {
    const x = t * view.pxPerSec;
    if (x < scroller.scrollLeft || x > scroller.scrollLeft + scroller.clientWidth - 40)
      scroller.scrollLeft = x - 40;
  }
}
player.ontime = moveCursor;

// a click on a spectrogram plays from there
lanesEl.addEventListener("click", e => {
  if (!view || !result) return;
  const x = e.clientX - lanesEl.getBoundingClientRect().left;
  const t = Math.max(0, x / view.pxPerSec);
  if (!player.audio) {
    const v = result.versions[result.versions.length - 1];
    player.select({ group: result.id, key: v.key, url: v.url, title: v.title, subtitle: v.label + " " + v.sub, autoplay: false });
  }
  player.seekTo(t);
});

overlayBox.addEventListener("change", layout);
for (const b of document.querySelectorAll("[data-zoom]")) {
  b.addEventListener("click", () => {
    const at = view ? (scroller.scrollLeft + scroller.clientWidth / 2) / view.pxPerSec : 0;
    zoom = +b.dataset.zoom;
    for (const x of document.querySelectorAll("[data-zoom]")) x.setAttribute("aria-pressed", String(x === b));
    layout();
    if (view) scroller.scrollLeft = at * view.pxPerSec - scroller.clientWidth / 2;
  });
}
let lastWidth = 0;
new ResizeObserver(() => {
  if (scroller.clientWidth !== lastWidth) { lastWidth = scroller.clientWidth; layout(); }
}).observe(scroller);

// Space plays or pauses when the focus is not on a control
document.addEventListener("keydown", e => {
  if (e.key !== " " || e.ctrlKey || e.metaKey || e.altKey || !result) return;
  if (/^(INPUT|BUTTON|A|SELECT|TEXTAREA|LABEL)$/.test(e.target.tagName)) return;
  e.preventDefault();
  player.toggle();
});
