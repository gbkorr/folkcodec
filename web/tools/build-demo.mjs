// SPDX-License-Identifier: MIT
//
// Copies the listening demo's media into the site and describes it in
// demo/tracks.json, which demo/demo.js turns into the page.
//
//   node tools/build-demo.mjs <media_dir> <site_demo_dir>
//   node tools/build-demo.mjs --none <site_demo_dir>   (no media: an empty index)
//
// media_dir is the checkout of the demo-media branch: either it or its demo/
// subdirectory holds
//   rates.tsv     name, seconds, then one column per coded version (e.g.
//                 opus-6k, fkc-2k) with the measured bit rate of its stream
//   SOURCES.md    a markdown table: track (`name`), title, artists, year,
//                 source; followed by notes (rendered as the credits)
//   <name>/raw.webm and <name>/<version>.webm   what the page plays
//   <name>/<version>.fkc                        offered for download
// The versions and tracks come from rates.tsv; adding a column or a row
// there (and its files) is all it takes to extend the page.

import { copyFileSync, existsSync, mkdirSync, readFileSync, statSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { Marked } from "marked";

const [mediaArg, outDir] = process.argv.slice(2);
if (!outDir) {
  console.error("usage: node tools/build-demo.mjs <media_dir>|--none <site_demo_dir>");
  process.exit(2);
}
if (mediaArg === "--none") {
  // no recordings yet: the page says so
  mkdirSync(outDir, { recursive: true });
  writeFileSync(join(outDir, "tracks.json"), JSON.stringify({ versions: [], tracks: [], creditsHtml: "" }));
  console.log(`demo: no media -> ${outDir} (the page says its recordings are being chosen)`);
  process.exit(0);
}
const src = existsSync(join(mediaArg, "demo", "rates.tsv")) ? join(mediaArg, "demo") : mediaArg;
if (!existsSync(join(src, "rates.tsv"))) {
  console.error(`build-demo: no rates.tsv in ${mediaArg} or ${mediaArg}/demo`);
  process.exit(1);
}

// ---- rates.tsv ----
const [head, ...rows] = readFileSync(join(src, "rates.tsv"), "utf8").trim().split("\n").map(l => l.split("\t"));
if (head[0] !== "name" || head[1] !== "seconds") throw new Error("rates.tsv: expected name, seconds, versions...");
const coded = head.slice(2);

/** "opus-6k" -> { codec: "Opus", rate: "6 kbit/s" }; raw -> the original. */
function describe(id) {
  if (id === "raw") return { id, label: "Original", note: "16 kHz mono" };
  const m = /^([a-z]+)-(\d+(?:\.\d+)?)k$/.exec(id);
  if (!m) return { id, label: id, note: "" };
  const codec = { opus: "Opus", fkc: "fkc" }[m[1]] || m[1];
  return { id, label: codec, note: `${m[2]} kbit/s` };
}
const versions = ["raw", ...coded].map(describe);

// ---- SOURCES.md: the credits table and the notes ----
const sourcesMd = existsSync(join(src, "SOURCES.md")) ? readFileSync(join(src, "SOURCES.md"), "utf8") : "";
const credits = new Map();
const md = new Marked({ gfm: true });
const tokens = md.lexer(sourcesMd);
for (const tok of tokens) {
  if (tok.type !== "table") continue;
  const cols = tok.header.map(c => c.text.trim().toLowerCase());
  for (const row of tok.rows) {
    const cell = name => {
      const i = cols.indexOf(name);
      const v = i < 0 ? "" : row[i].text.trim();
      return v === "?" ? "" : v;
    };
    const name = cell("track").replace(/`/g, "");
    const source = cell("source");
    const url = (/https?:\/\/\S+/.exec(source) || [""])[0];
    credits.set(name, {
      title: cell("title"), artists: cell("artists"), year: cell("year"),
      url, urlNote: source.replace(url, "").replace(/^\s*\(|\)\s*$/g, "").trim(),
    });
  }
}
// the credits section: everything but the title and the table (shown per track)
const notes = tokens.filter(t => !(t.type === "heading" && t.depth === 1) && t.type !== "table");
notes.links = tokens.links;
const creditsHtml = md.parser(notes);

// ---- copy the media ----
const tracks = [];
for (const [name, seconds, ...rates] of rows) {
  const from = join(src, name), to = join(outDir, "audio", name);
  mkdirSync(to, { recursive: true });
  const files = {}, streams = {};
  for (const v of versions) {
    const webm = `${v.id}.webm`;
    if (!existsSync(join(from, webm))) throw new Error(`missing ${join(from, webm)}`);
    copyFileSync(join(from, webm), join(to, webm));
    files[v.id] = `audio/${name}/${webm}`;
    const fkc = `${v.id}.fkc`;
    if (existsSync(join(from, fkc))) {
      copyFileSync(join(from, fkc), join(to, fkc));
      streams[v.id] = { url: `audio/${name}/${fkc}`, bytes: statSync(join(from, fkc)).size };
    }
  }
  const c = credits.get(name) || {};
  tracks.push({
    id: name, title: c.title || name, artists: c.artists || "", year: c.year || "",
    source: c.url || "", seconds: +seconds,
    rates: Object.fromEntries(coded.map((id, i) => [id, +rates[i]])),
    files, streams,
  });
}

writeFileSync(join(outDir, "tracks.json"), JSON.stringify({ versions, tracks, creditsHtml }, null, 1));
console.log(`demo: ${tracks.length} recordings x ${versions.length} versions -> ${outDir}`);
