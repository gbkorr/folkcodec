// SPDX-License-Identifier: MIT
//
// Build-time helpers shared by the site's build scripts (Node, no browser code).

import { readdirSync, readFileSync, writeFileSync, statSync } from "node:fs";
import { join, relative, sep } from "node:path";

/** The settings every page can use as {{NAME}}; build.sh passes them in the environment. */
export function siteVars(env = process.env) {
  return {
    REPO_URL: env.FKC_REPO_URL || "https://github.com/gbkorr/folkcodec",
    FKC_VERSION: env.FKC_VERSION || "",
  };
}

/** HTML-escapes text for element content and attribute values. */
export const esc = s => String(s).replace(/[&<>"']/g,
  c => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);

/**
 * GitHub's heading anchors, so that links written for GitHub's rendering of a
 * markdown file (e.g. SPEC.md's Contents) work on the site too: lower case,
 * every character except letters, digits, marks, connector punctuation,
 * spaces and hyphens removed, spaces turned into hyphens; repeats get -1, -2...
 */
export function makeSlugger() {
  const seen = new Map();
  return text => {
    const base = text.toLowerCase().trim()
      .replace(/[^\p{L}\p{M}\p{N}\p{Pc} -]/gu, "")
      .replace(/ /g, "-");
    const n = seen.get(base) || 0;
    seen.set(base, n + 1);
    return n ? `${base}-${n}` : base;
  };
}

/** Plain text of rendered inline HTML (for anchors and titles). */
export const textOf = html => html.replace(/<[^>]*>/g, "")
  .replace(/&lt;/g, "<").replace(/&gt;/g, ">").replace(/&quot;/g, '"')
  .replace(/&#39;/g, "'").replace(/&amp;/g, "&");

// ---- the shared page frame ----

const NAV = [
  ["demo", "demo/", "Listen"],
  ["encode", "encode/", "Try it"],
  ["spec", "spec/", "Specification"],
];

/** The masthead with the site navigation; root is the relative path to the site root. */
export function masthead(root, page, vars) {
  const links = NAV.map(([id, href, label]) =>
    `<a href="${root}${href}"${id === page ? ' aria-current="page"' : ""}>${label}</a>`).join("\n    ");
  return `<header class="masthead">
  <a class="name" href="${root === "" ? "./" : root}">fkc</a>
  <span class="kicker">a parametric audio codec for folk music</span>
  <nav aria-label="Site">
    ${links}
    <a href="${esc(vars.REPO_URL)}">Source</a>
  </nav>
</header>`;
}

export function colophon(root, vars) {
  const v = vars.FKC_VERSION ? ` ${esc(vars.FKC_VERSION)}` : "";
  return `<footer class="colophon">
  fkc${v} · <a href="${esc(vars.REPO_URL)}">source code and releases</a> ·
  set in C059 and Nimbus Mono PS by URW
  (<a href="${esc(vars.REPO_URL)}/blob/main/web/site/assets/fonts/README.md">AGPL-3.0 with font exception</a>)
</footer>`
    </footer>
<dialog id="welcome" class="welcome">
  <p>Howdy! This is experimental, and all writing and code is by Claude.</p>
  <form method="dialog"><button class="primary">Got it.</button></form>
</dialog>
<script>
  try {
    if (!localStorage.getItem("fkc-welcomed")) {
      localStorage.setItem("fkc-welcomed", "1");
      document.getElementById("welcome").showModal();
    }
  } catch (e) {}
</script>`;
    ;
}

/**
 * Fills in every .html file under dir: <!--#masthead page="id"--> and
 * <!--#colophon--> become the shared frame, {{ROOT}} the relative path to the
 * site root ("" at the top, "../" one level down) and {{NAME}} the site
 * variables.
 */
export function finishPages(dir, vars) {
  for (const file of walk(dir)) {
    if (!file.endsWith(".html")) continue;
    const depth = relative(dir, file).split(sep).length - 1;
    const root = "../".repeat(depth);
    let html = readFileSync(file, "utf8");
    html = html
      .replace(/<!--#masthead page="([^"]*)"-->/g, (_, page) => masthead(root, page, vars))
      .replace(/<!--#colophon-->/g, () => colophon(root, vars))
      .replace(/\{\{ROOT\}\}/g, root)
      .replace(/\{\{([A-Z_]+)\}\}/g, (m, name) => name in vars ? esc(vars[name]) : m);
    const left = html.match(/\{\{[A-Z_]+\}\}|<!--#\w+/);
    if (left) throw new Error(`${file}: unknown template marker ${left[0]}`);
    writeFileSync(file, html);
  }
}

export function* walk(dir) {
  for (const name of readdirSync(dir)) {
    const p = join(dir, name);
    if (statSync(p).isDirectory()) yield* walk(p);
    else yield p;
  }
}
