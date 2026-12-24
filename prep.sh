#!/bin/sh
# Prepare a demo input from any audio (or video) file. Both are mono:
#   inputs/<name>.wav       16 kHz, what the codecs are given (fkc's input format), brought to -21 LUFS
#                           by plain gain (no limiting) capped so the true peak stays below -1 dBTP; the
#                           same treatment as the historic tracks' inputs (../demo/make.sh, which made
#                           ../demo/work/)
#   inputs/full/<name>.wav  48 kHz, the source's full bandwidth: the page's "original". Brought to the
#                           loudness of the 16 kHz input (so -21 LUFS, or less where that one's peak cap
#                           held it back), by plain gain where its peaks allow, else with a peak limiter
#                           at -1 dBFS: the clicks of a 78 are far sharper at full bandwidth
#
# usage: prep.sh [--full-only] SOURCE_FILE NAME
#   --full-only  make only the full-bandwidth input (keeps an existing 16 kHz one, and the streams
#                already coded from it)
set -e
here="$(cd "$(dirname "$0")" && pwd)"
full_only=; [ "$1" = --full-only ] && { full_only=1; shift; }
[ $# -eq 2 ] || { echo "usage: $0 [--full-only] SOURCE_FILE NAME" >&2; exit 2; }
src="$1"; n="$2"
TARGET=-21     # LUFS
mkdir -p "$here/inputs/full"
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT

# integrated loudness (LUFS) and true peak (dBTP) of a file
measure() { ffmpeg -nostdin -hide_banner -i "$1" -af ebur128=peak=true -f null - 2>&1 |
            awk '/ I:/ {i=$2} /Peak:/ {p=$2} END {print i, p}'; }

# the codecs' input: plain gain, capped
if [ -z "$full_only" ]; then
  ffmpeg -nostdin -v error -y -i "$src" -map 0:a:0 -ac 1 -ar 16000 -c:a pcm_f32le "$tmp/in.wav"
  g="$(measure "$tmp/in.wav" | awk -v t=$TARGET '{g=t-$1; if (g>-1-$2) g=-1-$2; printf "%.2f", g}')"
  ffmpeg -nostdin -v error -y -i "$tmp/in.wav" -af "volume=${g}dB" -c:a pcm_s16le "$here/inputs/$n.wav"
  echo "$n (16 kHz): gain $g dB"
fi

# the original: as loud as the codecs' input
target="$(measure "$here/inputs/$n.wav" | cut -d' ' -f1)"
ffmpeg -nostdin -v error -y -i "$src" -map 0:a:0 -ac 1 -ar 48000 -c:a pcm_f32le "$tmp/full.wav"
set -- $(measure "$tmp/full.wav")
g="$(awk -v t="$target" -v i="$1" 'BEGIN {printf "%.2f", t-i}')"
af="volume=${g}dB"
if awk -v g="$g" -v p="$2" 'BEGIN {exit !(p+g > -1)}'; then
  af="$af,alimiter=limit=0.891:attack=1:release=50:level=0"; how="with the limiter"
else how="plain gain"; fi
ffmpeg -nostdin -v error -y -i "$tmp/full.wav" -af "$af" -c:a pcm_s16le "$here/inputs/full/$n.wav"
echo "$n (48 kHz): gain $g dB to $target LUFS, $how"
