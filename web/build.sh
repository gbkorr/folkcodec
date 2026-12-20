#!/bin/sh
# Builds the fkc web site (GitHub Pages) into a directory.
#
#   web/build.sh <out_dir> [media_dir]
#
# out_dir    where the static site goes (emptied first)
# media_dir  a checkout of the demo-media branch: the listening demo's audio
#            (see tools/build-demo.mjs for the layout). Without it the demo
#            page says that its recordings are still being chosen.
#
# Needs Node >= 20 and npm (for the build tools in package.json), Emscripten
# (emcc on PATH, the site is built with 7.0.5) and, optionally, ImageMagick
# (a lighter preview of the poster for the front page).
#
# Settings (environment):
#   FKC_REPO_URL  the GitHub repository's address, used in every page's links
#                 (default below: set it here, or from the CI workflow)
set -eu
REPO_URL_DEFAULT="https://github.com/gbkorr/folkcodec"

[ $# -eq 1 ] || [ $# -eq 2 ] || { echo "usage: $0 <out_dir> [media_dir]" >&2; exit 2; }
here="$(cd "$(dirname "$0")" && pwd)"
root="$here/.."                       # the repository
out="$1"
media=""
if [ $# -eq 2 ]; then media="$(cd "$2" && pwd)"; fi

command -v node >/dev/null || { echo "$0: node not found" >&2; exit 1; }
# the build tools (marked); `npm ci` installs exactly package-lock.json
[ -d "$here/node_modules/marked" ] || (cd "$here" && npm ci --omit=dev --no-audit --no-fund)

FKC_REPO_URL="${FKC_REPO_URL:-$REPO_URL_DEFAULT}"
FKC_VERSION="$(sed -n 's/^#define FKC_VERSION_\(MAJOR\|MINOR\|PATCH\) *\([0-9]*\).*/\2/p' \
  "$root/libfkc/include/fkc.h" | paste -sd.)"
export FKC_REPO_URL FKC_VERSION

# out_dir is emptied: only if it is empty or holds an earlier build (the marker file)
mkdir -p "$out"
out="$(cd "$out" && pwd)"
if [ -n "$(ls -A "$out")" ] && [ ! -f "$out/.fkc-site" ]; then
  echo "$0: $out is not empty and not an earlier site build; refusing to empty it" >&2; exit 1
fi
find "$out" -mindepth 1 -delete
touch "$out/.fkc-site"

# 1. the static pages, styles, scripts, fonts and vendored code
cp -R "$here/site/." "$out/"

# 2. libfkc as WebAssembly, next to the transcoder that loads it
"$here/wasm/build.sh" "$out/encode"

# 3. the specification, rendered from SPEC.md
mkdir -p "$out/spec"
node "$here/tools/render-spec.mjs" "$root/SPEC.md" "$here/templates/spec.html" "$out/spec/index.html"

# 4. the listening demo's media and its index
if [ -n "$media" ]; then
  node "$here/tools/build-demo.mjs" "$media" "$out/demo"
else
  node "$here/tools/build-demo.mjs" --none "$out/demo"
fi

# 5. the poster, and a lighter preview of it for the front page if ImageMagick is there
cp "$root/fkc-poster.png" "$out/fkc-poster.png"
if command -v magick >/dev/null; then im=magick; elif command -v convert >/dev/null; then im=convert; else im=; fi
FKC_POSTER_PREVIEW=fkc-poster.png
if [ -n "$im" ]; then
  $im "$root/fkc-poster.png" -resize '1400x1400>' -strip -quality 85 "$out/fkc-poster-preview.jpg"
  FKC_POSTER_PREVIEW=fkc-poster-preview.jpg
else
  echo "note: ImageMagick not found; the front page shows the full-size poster" >&2
fi
export FKC_POSTER_PREVIEW

# 6. the shared masthead and footer, relative links, settings
node --input-type=module -e "
  import { readFileSync } from 'node:fs';
  import { finishPages, siteVars } from '$here/tools/site-lib.mjs';
  const png = readFileSync('$out/fkc-poster.png');          // width and height from the PNG header
  finishPages('$out', { ...siteVars(), POSTER_W: png.readUInt32BE(16), POSTER_H: png.readUInt32BE(20) });
"
touch "$out/.nojekyll"                 # serve the files as they are
echo "site: $out ($(du -sh "$out" | cut -f1))"
