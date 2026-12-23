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

/** A file size in kilobytes (1 kB = 1000 bytes): "8.4 kB", "45 kB", "2,953 kB". */
const kB = bytes => (bytes < 9950 ? (bytes / 1000).toFixed(1) : Math.round(bytes / 1000).toLocaleString("en")) + " kB";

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
  document.getElementById("credits-open").remove();
}

/** The table, the player and the keyboard controls, for the recordings in tracks.json. */
function setup() {
  // ---- the table ----
  for (const v of versions)
    head.append(el("th", { scope: "col" }, v.codec, el("small", { textContent: v.note })));

  // one row per recording, under a heading row per group (the recordings come grouped)
  rows.replaceChildren();
  const trackRows = [];
  tracks.forEach((t, ti) => {
    if (ti === 0 || t.group !== tracks[ti - 1].group) {
      rows.append(el("tr", { className: "group" },
        el("th", { scope: "colgroup", colSpan: versions.length + 1, textContent: t.group || "Other recordings" })));
    }
    // the label: the instruments (the main one first), the title, the artists and the year
    const tr = el("tr", {}, el("th", { scope: "row", className: "track" },
      el("div", { className: "instr", textContent: t.instruments || t.title }),
      t.instruments ? el("div", { className: "title", textContent: t.title }) : "",
      el("div", { className: "meta", textContent: [t.artists, t.year].filter(Boolean).join(", ") })));
    trackRows.push(tr);
    versions.forEach((v, vi) => {
      const size = kB(t.bytes[v.id]);
      const b = el("button", { type: "button", className: "v" },
        el("span", { className: "label", textContent: v.label }),
        el("span", { className: "size", textContent: size }));
      b.dataset.t = ti;
      b.dataset.v = vi;
      b.setAttribute("aria-label", `${t.title}: ${v.codec} ${v.note}, ${size}`);
      b.setAttribute("aria-pressed", "false");
      b.addEventListener("click", () => pick(ti, vi));
      tr.append(el("td", {}, b));
    });
    rows.append(tr);
  });
  // the sources and notes, in a dialog opened from the (?) by the column head
  document.getElementById("credits").innerHTML = data.creditsHtml;   // rendered from SOURCES.md at build time
  const dialog = document.getElementById("credits-dialog");
  document.getElementById("credits-open").addEventListener("click", () => dialog.showModal());
  dialog.addEventListener("click", e => { if (e.target === dialog) dialog.close(); });   // a click outside it

  // ---- playing ----
  function pick(ti, vi) {
    const t = tracks[ti], v = versions[vi];
    // Each version loads only when it is picked. Loading the other versions'
    // headers ahead (player.prepare) left Firefox unable to start a recording
    // after a few: a load that should start would wait forever for a
    // connection, or a version would report "playing" with its clock stuck at 0.
    player.select({ group: t.id, key: v.id, url: t.files[v.id], title: t.title,
                    subtitle: `${v.codec} ${v.note}` });
  }

  player.onselect = (group, key) => {
    for (const b of document.querySelectorAll("button.v[aria-pressed=true]")) b.setAttribute("aria-pressed", "false");
    const ti = tracks.findIndex(t => t.id === group), vi = versions.findIndex(v => v.id === key);
    document.querySelector(`button.v[data-t="${ti}"][data-v="${vi}"]`)?.setAttribute("aria-pressed", "true");
    for (const r of rows.querySelectorAll("tr.current")) r.classList.remove("current");
    trackRows[ti]?.classList.add("current");
  };

  // the play button with nothing chosen yet starts the first recording's original
  player.onempty = () => pick(0, 0);
  player.showState();

  document.addEventListener("keydown", e => {
    if (e.ctrlKey || e.metaKey || e.altKey || dialog.open) return;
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
