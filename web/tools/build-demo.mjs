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
//                 fkc-2k, opus-8k) with the measured bit rate of its stream
//   SOURCES.md    a markdown table: group, track (`name`), instruments
//                 (the main one first), title, artists, year, source; with
//                 notes around it. The page lists the recordings in the
//                 table's order, under a heading per group (a group's rows
//                 go together). The notes are the page's "Sources and notes",
//                 with the table turned into a list of the sources and each
//                 `name` shown as its title.
//   <name>/original.webm                        the original, full bandwidth, in Opus at
//                                               about the quality of a 128 kbit/s MP3
//   <name>/<version>.webm                       what the page plays for a coded version
//   <name>/<version>.fkc or <version>.opus      the coded stream, whose size is shown
// (the original's box shows the size of original.webm, the file played).
// The versions and tracks come from rates.tsv; adding a column or a row
// there (and its files) is all it takes to extend the page.

import { copyFileSync, existsSync, mkdirSync, readFileSync, statSync, writeFileSync } from "node:fs";
import { join } from "node:path";
import { Marked } from "marked";
import { esc } from "./site-lib.mjs";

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

/**
 * A version (a column): the column head (codec, note), the button's label,
 * the file the page plays and the coded file whose size it shows.
 * "opus-8k" -> Opus, 8 kbit/s, "8k Opus".
 */
function describe(id) {
  if (id === "original") return { id, codec: "Original", note: "full bandwidth", label: "Original",
                                   play: "original.webm", coded: ["original.webm"] };
  const m = /^([a-z]+)-(\d+(?:\.\d+)?)k$/.exec(id);
  const codec = m ? ({ opus: "Opus", fkc: "fkc" }[m[1]] || m[1]) : id;
  return { id, codec, note: m ? `${m[2]} kbit/s` : "", label: m ? `${m[2]}k ${codec}` : codec,
           play: `${id}.webm`, coded: [`${id}.fkc`, `${id}.opus`] };
}
const versions = ["original", ...coded].map(describe);

// ---- SOURCES.md: the credits table and the notes ----
const sourcesMd = existsSync(join(src, "SOURCES.md")) ? readFileSync(join(src, "SOURCES.md"), "utf8") : "";
const credits = new Map();             // in the table's order: the page's order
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
      group: cell("group"), instruments: cell("instruments"),
      title: cell("title"), artists: cell("artists"), year: cell("year"),
      url, urlNote: source.replace(url, "").replace(/^\s*\(|\)\s*$/g, "").trim(),
    });
  }
}
// the notes: everything but the title, with the table as a list of the sources
const sourceList = `<ul class="sources">${[...credits.values()].map(c => {
  const who = [c.artists, c.year].filter(Boolean).join(", ");
  const link = c.url ? `<a href="${esc(c.url)}" target="_blank" rel="noopener">${esc(new URL(c.url).hostname.replace(/^www\./, ""))}</a>`
                     : "source not given";
  return `<li><i>${esc(c.title)}</i>${who ? ` (${esc(who)})` : ""}: ${link}${c.urlNote ? ` (${esc(c.urlNote)})` : ""}</li>`;
}).join("")}</ul>`;
const parse = list => { list.links = tokens.links; return md.parser(list); };
const body = tokens.filter(t => !(t.type === "heading" && t.depth === 1));
const at = body.findIndex(t => t.type === "table");
const notesHtml = at < 0 ? parse(body) : parse(body.slice(0, at)) + sourceList + parse(body.slice(at + 1));
// a track name in the text (`name`) is shown as the recording's title
const creditsHtml = notesHtml.replace(/<code>([^<]*)<\/code>/g,
  (m, name) => credits.has(name) ? `<i>${esc(credits.get(name).title)}</i>` : m);

// ---- copy the media ----
// the recordings in the credits table's order; any it leaves out follow, in rates.tsv's order
const order = [...credits.keys()];
const rank = name => order.includes(name) ? order.indexOf(name) : order.length;
rows.sort((a, b) => rank(a[0]) - rank(b[0]));
const tracks = [];
for (const [name, seconds, ...rates] of rows) {
  const from = join(src, name), to = join(outDir, "audio", name);
  mkdirSync(to, { recursive: true });
  const files = {}, bytes = {};
  for (const v of versions) {
    if (!existsSync(join(from, v.play))) throw new Error(`missing ${join(from, v.play)}`);
    copyFileSync(join(from, v.play), join(to, v.play));
    files[v.id] = `audio/${name}/${v.play}`;
    const file = v.coded.find(f => existsSync(join(from, f)));
    if (!file) throw new Error(`missing ${join(from, v.coded.join(" or "))}`);
    bytes[v.id] = statSync(join(from, file)).size;
  }
  const c = credits.get(name) || {};
  tracks.push({
    id: name, group: c.group || "", instruments: c.instruments || "",
    title: c.title || name, artists: c.artists || "", year: c.year || "", seconds: +seconds,
    rates: Object.fromEntries(coded.map((id, i) => [id, +rates[i]])),
    files, bytes,
  });
}

writeFileSync(join(outDir, "tracks.json"), JSON.stringify({
  versions: versions.map(({ id, codec, note, label }) => ({ id, codec, note, label })), tracks, creditsHtml }, null, 1));
console.log(`demo: ${tracks.length} recordings x ${versions.length} versions -> ${outDir}`);
