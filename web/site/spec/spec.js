// SPDX-License-Identifier: MIT
// The specification page: marks the section being read in the side table of contents.

const links = new Map();
for (const a of document.querySelectorAll(".spec-toc a"))
  links.set(decodeURIComponent(a.hash.slice(1)), a);
const headings = [...document.querySelectorAll(".spec h2[id], .spec h3[id]")]
  .filter(h => links.has(h.id));

let current = null;
function update() {
  // the last heading above the upper third of the window
  const line = window.innerHeight / 3;
  let h = headings[0];
  for (const x of headings) {
    if (x.getBoundingClientRect().top > line) break;
    h = x;
  }
  const a = h && links.get(h.id);
  if (a === current) return;
  current?.classList.remove("current");
  current = a;
  if (!a) return;
  a.classList.add("current");
  // keep the marked entry visible in the (scrollable) table of contents
  const toc = a.closest(".spec-toc"), r = a.getBoundingClientRect(), t = toc.getBoundingClientRect();
  if (r.top < t.top || r.bottom > t.bottom) toc.scrollTop += r.top - t.top - t.height / 3;
}

let pending = false;
addEventListener("scroll", () => {
  if (pending) return;
  pending = true;
  requestAnimationFrame(() => { pending = false; update(); });
}, { passive: true });
update();
