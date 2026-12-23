// SPDX-License-Identifier: MIT
//
// The listening comparison. tracks.json (written by web/tools/build-demo.mjs
// from the demo media's rates.tsv and SOURCES.md) lists the versions (the
// columns) and the recordings (the rows); this script builds the table and
// wires it to the shared A/B player.

import { ABPlayer } from "../assets/player.js";

const head = document.getElementById("head");
const rows = document.getElementById("rows");
const player = new ABPlayer(document.querySelector(".transport"));

const kbps = bps => (bps / 1000).toFixed(2) + " kbit/s";
const kB = bytes => bytes < 10240 ? (bytes / 1024).toFixed(1) + " kB" : Math.round(bytes / 1024) + " kB";

function el(tag, props = {}, ...children) {
  const e = document.createElement(tag);
  Object.assign(e, props);
  e.append(...children);
  return e;
}

let data;
try {
  const r = await fetch("tracks.json");
  if (!r.ok) throw new Error(r.status + " " + r.statusText);
  data = await r.json();
} catch (e) {
  rows.replaceChildren(el("tr", {}, el("td", { className: "muted", textContent: "Could not load the recordings: " + e.message })));
  throw e;
}
const { versions, tracks } = data;
if (tracks.length) setup();
else {
  // the site was built without the demo-media branch
  rows.replaceChildren(el("tr", {}, el("td", { className: "muted",
    textContent: "The recordings for this comparison are still being chosen. Until then, try fkc on your own music in the transcoder." })));
  document.querySelector(".credits")?.remove();
}

/** The table, the player and the keyboard controls, for the recordings in tracks.json. */
function setup() {
  // ---- the table ----
  for (const v of versions)
    head.append(el("th", { scope: "col" }, v.label, el("small", { textContent: v.note })));

  rows.replaceChildren();
  tracks.forEach((t, ti) => {
    const meta = el("div", { className: "meta", textContent: [t.artists, t.year].filter(Boolean).join(" · ") });
    if (t.source) {
      meta.append(meta.textContent ? " · " : "",
        el("a", { href: t.source, textContent: "source", target: "_blank", rel: "noopener" }));
    }
    const tr = el("tr", {}, el("th", { scope: "row", className: "track" },
      el("div", { className: "title", textContent: t.title }), meta));
    versions.forEach((v, vi) => {
      const b = el("button", { type: "button", className: "v" },
        el("span", { className: "label", textContent: v.label }),
        el("span", { className: "rate", textContent: v.id === "raw" ? "reference" : kbps(t.rates[v.id]) }));
      b.dataset.t = ti;
      b.dataset.v = vi;
      b.setAttribute("aria-label", `${t.title}: ${v.label} ${v.note}`);
      b.setAttribute("aria-pressed", "false");
      b.addEventListener("click", () => pick(ti, vi));
      const td = el("td", {}, b);
      const s = t.streams[v.id];
      if (s && s.url.endsWith(".fkc")) {
        td.append(el("a", { className: "dl", href: s.url, download: `${t.id}-${v.id}.fkc`,
          textContent: `.fkc · ${kB(s.bytes)}`, title: "Download the fkc stream" }));
      }
      tr.append(td);
    });
    rows.append(tr);
  });
  document.getElementById("credits").innerHTML = data.creditsHtml;   // rendered from SOURCES.md at build time

  // ---- playing ----
  function pick(ti, vi) {
    const t = tracks[ti], v = versions[vi];
    // Each version loads only when it is picked. Loading the other versions'
    // headers ahead (player.prepare) left Firefox unable to start a recording
    // after a few: a load that should start would wait forever for a
    // connection, or a version would report "playing" with its clock stuck at 0.
    player.select({ group: t.id, key: v.id, url: t.files[v.id], title: t.title,
                    subtitle: `${v.label} ${v.note}` });
  }

  player.onselect = (group, key) => {
    for (const b of document.querySelectorAll("button.v[aria-pressed=true]")) b.setAttribute("aria-pressed", "false");
    const ti = tracks.findIndex(t => t.id === group), vi = versions.findIndex(v => v.id === key);
    document.querySelector(`button.v[data-t="${ti}"][data-v="${vi}"]`)?.setAttribute("aria-pressed", "true");
    for (const r of rows.querySelectorAll("tr.current")) r.classList.remove("current");
    rows.children[ti]?.classList.add("current");
  };

  // the play button with nothing chosen yet starts the first recording's original
  player.onempty = () => pick(0, 0);
  player.showState();

  document.addEventListener("keydown", e => {
    if (e.ctrlKey || e.metaKey || e.altKey) return;
    const tag = e.target.tagName;
    if (tag === "INPUT" && e.key !== " ") return;                             // the slider's own keys
    if ((tag === "BUTTON" || tag === "A") && (e.key === " " || e.key === "Enter")) return;
    const ti = Math.max(tracks.findIndex(t => t.id === player.group), 0);
    const vi = Math.max(versions.findIndex(v => v.id === player.key), 0);
    const n = +e.key;
    if (n >= 1 && n <= versions.length) pick(ti, n - 1);
    else if (e.key === " ") player.toggle();
    else if (e.key === "ArrowLeft") player.seekBy(-5);
    else if (e.key === "ArrowRight") player.seekBy(5);
    else if (e.key === "ArrowUp") pick((ti + tracks.length - 1) % tracks.length, vi);
    else if (e.key === "ArrowDown") pick(player.group === null ? 0 : (ti + 1) % tracks.length, vi);
    else return;
    e.preventDefault();
  });
}
