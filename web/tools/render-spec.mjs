// SPDX-License-Identifier: MIT
//
// Renders SPEC.md into the site's /spec/ page.
//
//   node tools/render-spec.mjs <SPEC.md> <template.html> <out.html>
//
// - Headings get GitHub's anchors, so the links of SPEC.md's own Contents
//   section (written for GitHub) work unchanged.
// - Section references in the text ("§5.7", "§6") become links to their
//   sections.
// - Tables are wrapped so that wide ones scroll on small screens.
// - The template's {{TOC}} becomes a table of contents of the h2 and h3
//   headings (shown beside the text on wide screens), {{SPEC}} the document,
//   {{TITLE}} its first heading.

import { readFileSync, writeFileSync } from "node:fs";
import { Marked } from "marked";
import { esc, makeSlugger, textOf } from "./site-lib.mjs";

const [specPath, templatePath, outPath] = process.argv.slice(2);
if (!outPath) {
  console.error("usage: node tools/render-spec.mjs <SPEC.md> <template.html> <out.html>");
  process.exit(2);
}
const md = readFileSync(specPath, "utf8");

// Pass 1: the headings, their anchors and their section numbers ("5.7", "A").
const slug = makeSlugger();
const headings = [];           // { depth, text, id, num }
const lexer = new Marked({ gfm: true });
for (const tok of lexer.lexer(md)) {
  if (tok.type !== "heading") continue;
  const text = textOf(lexer.parseInline(tok.text));
  const m = /^(\d+(?:\.\d+)*)\.?\s/.exec(text) || /^Appendix ([A-Z])\./.exec(text);
  headings.push({ depth: tok.depth, text, id: slug(text), num: m ? m[1] : null });
}
const sectionId = new Map(headings.filter(h => h.num).map(h => [h.num, h.id]));

// Pass 2: render, with the same anchors in the same order.
let hi = 0;
const marked = new Marked({ gfm: true });
marked.use({
  renderer: {
    heading({ tokens, depth }) {
      const h = headings[hi++];
      const inner = this.parser.parseInline(tokens);
      // the anchor link after the text: visible on hover, for copying a section's address
      return `<h${depth} id="${h.id}">${inner} <a class="anchor" href="#${h.id}" aria-label="Link to this section">¶</a></h${depth}>\n`;
    },
  },
  extensions: [{
    // "§5.7" -> a link to section 5.7, if there is one; "§§" and unknown numbers stay text
    name: "sectionRef",
    level: "inline",
    start: src => src.indexOf("§"),
    tokenizer(src) {
      const m = /^§(\d+(?:\.\d+)*)/.exec(src);
      if (m && sectionId.has(m[1])) return { type: "sectionRef", raw: m[0], num: m[1] };
    },
    renderer: tok => `<a class="secref" href="#${sectionId.get(tok.num)}">§${tok.num}</a>`,
  }],
});
let body = marked.parse(md);
if (hi !== headings.length) throw new Error("heading count mismatch between passes");
body = body.replace(/<table>/g, '<div class="table-wrap"><table>').replace(/<\/table>/g, "</table></div>");

// The table of contents: h2 and h3, without the document's own "Contents" heading.
const toc = [];
let open = false;
for (const h of headings) {
  if (h.depth === 1 || h.text === "Contents") continue;
  if (h.depth === 2) {
    if (open) toc.push("</ol></li>");
    toc.push(`<li><a href="#${h.id}">${esc(h.text)}</a><ol>`);
    open = true;
  } else if (h.depth === 3) {
    toc.push(`<li><a href="#${h.id}">${esc(h.text)}</a></li>`);
  }
}
if (open) toc.push("</ol></li>");
const tocHtml = `<ol>${toc.join("\n")}</ol>`.replace(/<ol><\/ol>/g, "");

const title = headings.find(h => h.depth === 1)?.text || "Specification";
const out = readFileSync(templatePath, "utf8")
  .replace("{{TITLE}}", () => esc(title))
  .replace("{{TOC}}", () => tocHtml)
  .replace("{{SPEC}}", () => body);
writeFileSync(outPath, out);
console.log(`spec: ${headings.length} headings, ${sectionId.size} numbered sections -> ${outPath}`);
