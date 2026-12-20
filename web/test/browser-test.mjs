// SPDX-License-Identifier: MIT
//
// Drives the built site in a real browser (headless Firefox or Chrome through
// puppeteer-core, which uses the browser installed on the machine).
//
//   node test/browser-test.mjs <site_dir> <audio_file> [out_dir]
//
// FKC_TEST_BROWSER=/path/to/firefox-or-chrome (default /usr/bin/firefox). It serves
// site_dir on a local port, opens every page and fails on script errors,
// checks that the specification's in-page links all have targets, plays a
// demo version, encodes audio_file on /encode/ (then decodes the .fkc it got
// and converts it to MP3), and writes screenshots and the downloaded files
// into out_dir (default: a temporary directory).

import { createServer } from "node:http";
import { mkdtempSync, readFileSync, writeFileSync, statSync, existsSync } from "node:fs";
import { tmpdir } from "node:os";
import { extname, join, resolve, normalize } from "node:path";
import puppeteer from "puppeteer-core";

const [siteArg, audioArg, outArg] = process.argv.slice(2);
if (!audioArg) {
  console.error("usage: node test/browser-test.mjs <site_dir> <audio_file> [out_dir]");
  process.exit(2);
}
const site = resolve(siteArg), out = outArg ? resolve(outArg) : mkdtempSync(join(tmpdir(), "fkc-browser-"));
const exe = process.env.FKC_TEST_BROWSER || "/usr/bin/firefox";
const isFirefox = /firefox/i.test(exe);

// ---- a static server, under a sub-path like GitHub Pages' project sites ----
const BASE = "/folkcodec";
const TYPES = { ".html": "text/html", ".js": "text/javascript", ".mjs": "text/javascript", ".css": "text/css",
  ".wasm": "application/wasm", ".json": "application/json", ".svg": "image/svg+xml", ".png": "image/png",
  ".jpg": "image/jpeg", ".woff2": "font/woff2", ".webm": "audio/webm", ".md": "text/markdown" };
const server = createServer((req, res) => {
  let p = decodeURIComponent(new URL(req.url, "http://x").pathname);
  if (!p.startsWith(BASE + "/")) { res.writeHead(404).end(); return; }
  p = normalize(join(site, p.slice(BASE.length)));
  if (!p.startsWith(site)) { res.writeHead(403).end(); return; }
  if (existsSync(p) && statSync(p).isDirectory()) p = join(p, "index.html");
  if (!existsSync(p)) { res.writeHead(404).end(); return; }
  const body = readFileSync(p);
  const range = /bytes=(\d+)-(\d*)/.exec(req.headers.range || "");
  const type = TYPES[extname(p)] || "application/octet-stream";
  if (range) {
    const a = +range[1], b = range[2] ? +range[2] : body.length - 1;
    res.writeHead(206, { "Content-Type": type, "Content-Range": `bytes ${a}-${b}/${body.length}`, "Accept-Ranges": "bytes" });
    res.end(body.subarray(a, b + 1));
  } else {
    res.writeHead(200, { "Content-Type": type, "Accept-Ranges": "bytes" });
    res.end(body);
  }
});
await new Promise(r => server.listen(0, "127.0.0.1", r));
const root = `http://127.0.0.1:${server.address().port}${BASE}/`;

let failures = 0;
const fail = m => { failures++; console.log("  FAIL " + m); };
const browser = await puppeteer.launch({
  browser: isFirefox ? "firefox" : "chrome", executablePath: exe, headless: true,
  args: isFirefox ? [] : ["--autoplay-policy=no-user-gesture-required"],
  extraPrefsFirefox: { "media.autoplay.default": 0, "media.autoplay.blocking_policy": 0 },
});

async function open(path, { width = 1280, height = 900 } = {}) {
  const page = await browser.newPage();
  await page.setViewport({ width, height });
  page.errors = [];
  page.on("pageerror", e => page.errors.push(String(e.message || e)));
  page.on("console", m => { if (m.type() === "error") page.errors.push("console: " + m.text()); });
  page.on("requestfailed", r => page.errors.push("request failed: " + r.url()));
  page.on("response", r => { if (r.status() >= 400) page.errors.push(`HTTP ${r.status()}: ${r.url()}`); });
  await page.goto(root + path, { waitUntil: "load" });
  return page;
}
function checkErrors(page, name) {
  if (page.errors.length) fail(`${name}: ${page.errors.join(" | ")}`);
  else console.log(`${name}: no errors`);
}

// ---- every page, wide and narrow ----
for (const path of ["", "spec/", "demo/", "encode/"]) {
  for (const [w, h, tag] of [[1280, 900, "wide"], [390, 844, "narrow"]]) {
    const page = await open(path, { width: w, height: h });
    await new Promise(r => setTimeout(r, 800));
    const name = (path || "home/").slice(0, -1);
    await page.screenshot({ path: join(out, `${name}-${tag}.png`) });
    const overflow = await page.evaluate(() => document.documentElement.scrollWidth - innerWidth);
    if (overflow > 1) fail(`${name} (${tag}): the page is ${overflow} px wider than the window`);
    if (tag === "wide" && path === "spec/") {
      const missing = await page.evaluate(() => [...document.querySelectorAll('a[href^="#"]')]
        .map(a => decodeURIComponent(a.getAttribute("href").slice(1))).filter(id => !document.getElementById(id)));
      const n = await page.evaluate(() => document.querySelectorAll('a[href^="#"]').length);
      if (missing.length) fail(`spec: ${missing.length} in-page links without a target: ${missing.slice(0, 5)}`);
      else console.log(`spec: all ${n} in-page links have targets`);
      await page.evaluate(() => document.getElementById("57-per-frame-decoding-procedure").scrollIntoView());
      await new Promise(r => setTimeout(r, 300));
      await page.screenshot({ path: join(out, "spec-section.png") });
    }
    if (tag === "wide" && path === "demo/") {
      await page.waitForSelector("button.v");
      const n = await page.$$eval("button.v", b => b.length);
      await page.click('button.v[data-t="0"][data-v="4"]');
      await new Promise(r => setTimeout(r, 1500));
      const st = await page.evaluate(() => {
        const a = [...document.querySelectorAll("button.v[aria-pressed=true]")].map(b => b.getAttribute("aria-label"));
        return { pressed: a, time: document.querySelector(".transport .time").textContent };
      });
      console.log(`demo: ${n} buttons; pressed ${st.pressed}; time ${st.time}`);
      if (st.pressed.length !== 1) fail("demo: no version marked as playing");
      await page.screenshot({ path: join(out, "demo-playing.png") });
    }
    checkErrors(page, `${name} (${tag})`);
    await page.close();
  }
}

// ---- the transcoder ----
{
  const page = await open("encode/");
  // capture downloads: the page clicks a temporary <a download>; read its blob instead
  await page.evaluate(() => {
    window.__downloads = [];
    HTMLAnchorElement.prototype.click = function () {
      if (this.download) window.__downloads.push({ name: this.download, href: this.href });
    };
  });
  const fetchDownload = async i => {
    const d = await page.evaluate(async i => {
      const x = window.__downloads[i];
      const b = new Uint8Array(await (await fetch(x.href)).arrayBuffer());
      let s = "";
      for (let j = 0; j < b.length; j += 32768) s += String.fromCharCode(...b.subarray(j, j + 32768));
      return { name: x.name, b64: btoa(s) };
    }, i);
    const buf = Buffer.from(d.b64, "base64");
    writeFileSync(join(out, d.name), buf);
    return { name: d.name, buf };
  };

  try {
    const input = await page.$("#file");
    await input.uploadFile(resolve(audioArg));
    await page.waitForFunction(() => !document.getElementById("encode").disabled ||
      document.getElementById("status").classList.contains("error"), { timeout: 120000 });
    console.log("encode: " + await page.$eval("#fileinfo", e => e.textContent));
    const t0 = Date.now();
    await page.click("#encode");
    await new Promise(r => setTimeout(r, 1500));
    await page.screenshot({ path: join(out, "encode-working.png") });
    await page.waitForFunction(() => !document.getElementById("result").hidden ||
      document.getElementById("status").classList.contains("error"), { timeout: 600000 });
    const err = await page.$eval("#status", e => e.classList.contains("error") ? e.textContent : "");
    if (err) fail("encode: " + err);
    else {
      const stats = await page.$$eval("#stats dt", dts => dts.map(dt => dt.textContent + ": " + dt.nextElementSibling.textContent));
      console.log(`encode: done in ${((Date.now() - t0) / 1000).toFixed(1)} s (page)\n  ` + stats.join("\n  "));
      await page.click('#versions button[data-key="in"]');
      await new Promise(r => setTimeout(r, 1000));
      await page.click('[data-zoom="25"]');
      await new Promise(r => setTimeout(r, 500));
      await page.evaluate(() => document.getElementById("details").scrollIntoView());
      await page.screenshot({ path: join(out, "encode-result.png"), fullPage: true });
      await page.click("#downloads button.primary");
      const fkc = await fetchDownload(0);
      console.log(`encode: downloaded ${fkc.name}, ${fkc.buf.length} bytes`);

      // now the .fkc file: decode, then MP3
      await input.uploadFile(join(out, fkc.name));
      await page.waitForFunction(() => !document.getElementById("result").hidden ||
        document.getElementById("status").classList.contains("error"), { timeout: 120000 });
      const err2 = await page.$eval("#status", e => e.classList.contains("error") ? e.textContent : "");
      if (err2) fail("decode: " + err2);
      const stats2 = await page.$$eval("#stats dt", dts => dts.map(dt => dt.textContent + ": " + dt.nextElementSibling.textContent));
      console.log("decode:\n  " + stats2.join("\n  "));
      await page.screenshot({ path: join(out, "decode-result.png"), fullPage: true });
      const before = await page.evaluate(() => window.__downloads.length);
      await page.click("#downloads button.primary");
      await page.waitForFunction(n => window.__downloads.length > n, { timeout: 300000 }, before);
      const mp3 = await fetchDownload(before);
      const sync = mp3.buf[0] === 0xFF && (mp3.buf[1] & 0xE0) === 0xE0;
      console.log(`decode: MP3 ${mp3.name}, ${mp3.buf.length} bytes, ${sync ? "starts with an MPEG frame" : "NO MPEG SYNC"}`);
      if (!sync) fail("mp3: no frame sync");
      await page.click("#downloads .more button");
      const wav = await fetchDownload(before + 1);
      console.log(`decode: WAV ${wav.name}, ${wav.buf.length} bytes`);
    }
  } catch (e) {
    fail(`encode: ${e.message}; page errors: ${page.errors.join(" | ") || "none"}`);
    page.errors = [];
  }
  checkErrors(page, "encode");
  await page.close();
}

await browser.close();
server.close();
console.log(`screenshots and downloads in ${out}`);
console.log(failures ? `${failures} FAILED` : "all passed");
process.exit(failures ? 1 : 0);
