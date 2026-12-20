#!/bin/sh
# Makes the site's web fonts (site/assets/fonts/*.woff2) from the URW base35
# fonts: C059 (a Century Schoolbook clone) for text and Nimbus Mono PS (a
# Courier clone) for code. They are subset to the characters the site uses
# (Latin, Greek, punctuation and the math signs of SPEC.md) and compressed as
# WOFF2. The outputs are committed; run this only to change the subset.
#
#   tools/make-fonts.sh [font_dir]      (default /usr/share/fonts/gsfonts)
#
# Needs fontTools (pyftsubset) and woff2_compress (google/woff2). The fonts
# come from https://github.com/ArtifexSoftware/urw-base35-fonts (release
# 20200910) and are under the AGPL-3.0 with a font exception: see
# site/assets/fonts/README.md.
set -eu
src="${1:-/usr/share/fonts/gsfonts}"
here="$(cd "$(dirname "$0")" && pwd)"
out="$here/../site/assets/fonts"
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT
mkdir -p "$out"

# Basic Latin, Latin-1, Latin Extended-A, Greek, general punctuation,
# super/subscripts, letterlike (ℓ), arrows, math operators, ceiling/floor
unicodes="U+0020-007E,U+00A0-017F,U+0391-03C9,U+2010-205E,U+2070-209F,U+2113,U+2190-2199,U+2200-22FF,U+2308-230B"

for f in C059-Roman C059-Italic C059-Bold C059-BdIta NimbusMonoPS-Regular NimbusMonoPS-Bold; do
  pyftsubset "$src/$f.otf" --unicodes="$unicodes" --layout-features='kern,liga,smcp,c2sc,onum,lnum,tnum,frac' \
    --name-IDs='*' --notdef-outline --output-file="$tmp/$f.otf"
  woff2_compress "$tmp/$f.otf" >/dev/null 2>&1
  mv "$tmp/$f.woff2" "$out/$f.woff2"
  echo "$f.woff2: $(wc -c < "$out/$f.woff2") bytes"
done
