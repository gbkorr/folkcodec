#!/bin/sh
# Render the listening demo (the web site's /demo page) from normalised inputs.
#
# usage: make.sh INPUT_DIR [name ...]
#   INPUT_DIR holds <name>.wav: mono 16 kHz, brought to -21 LUFS by plain gain capped at -1 dBTP
#   (no limiting), the codecs' input; and full/<name>.wav: the same recording mono at 48 kHz with its
#   full bandwidth, at the same loudness. prep.sh makes both from any source file. Without
#   full/<name>.wav the original is the 16 kHz input. Needs ffmpeg with libopus, and the fkc tool
#   ($FKC, default `fkc` on PATH).
#
# Writes, per track, into demo/<name>/ (the page's columns, in this order):
#   original.webm               the original, full bandwidth, as Opus at 48 kbit/s (about the quality
#                               of a 128 kbit/s MP3; the page also gives the size such an MP3 would have)
#   fkc-4k.webm, fkc-2k.webm,   fkc at 4000, 2000 and 1500 bit/s (the  } decoded and brought back to
#   fkc-1.5k.webm               encoder's default slot cap)            } -21 LUFS, then delivered as
#   opus-8k.webm                libopus at 8 kbit/s, CELT (music) only } Opus at 40 kbit/s (transparent
#                                                                      } for 16 kHz mono), so only the
#                                                                      } codec under test is heard
#   fkc-*.fkc, opus-8k.opus     the coded streams themselves (kept if they already exist); the page
#                               shows their sizes
# and demo/rates.tsv, the actual payload rate of each coded stream in bit/s.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
in="$(cd "$1" && pwd)"; shift
FKC="${FKC:-fkc}"
DELIVER="-c:a libopus -b:a 40k -vbr on -application audio"
ORIGINAL="-c:a libopus -b:a 48k -vbr on -application audio"
TARGET=-21     # LUFS
tmp="$(mktemp -d)"; trap 'rm -rf "$tmp"' EXIT

# gain in dB that brings a file to $TARGET LUFS, capped so its true peak stays below -1 dBTP
gain() { ffmpeg -nostdin -hide_banner -i "$1" -af ebur128=peak=true -f null - 2>&1 |
         awk -v t=$TARGET '/ I:/ {i=$2} /Peak:/ {p=$2} END {g=t-i; if (g>-1-p) g=-1-p; printf "%.2f", g}'; }
# payload bit/s of an Ogg Opus file's audio packets
opus_bps() { ffprobe -v error -select_streams a -show_entries packet=size -of csv=p=0 "$1" |
             awk -v d="$2" '{s+=$1} END {printf "%.0f", s*8/d}'; }
# deliver a 16 kHz render at the reference loudness
deliver() { g="$(gain "$1")"; ffmpeg -nostdin -v error -y -i "$1" -af "volume=${g}dB" $DELIVER "$2"; }

if [ $# -gt 0 ]; then names="$*"; else names="$(cd "$in" && ls *.wav | sed 's/\.wav$//')"; fi
mkdir -p "$here/demo"
rates="$here/demo/rates.tsv"
header='name\tseconds\tfkc-4k\tfkc-2k\tfkc-1.5k\topus-8k\n'
# a rates.tsv with other columns (an earlier layout) is started afresh
if [ ! -f "$rates" ] || [ "$(head -1 "$rates")" != "$(printf "$header" | head -1)" ]; then
  printf "$header" > "$rates"
fi

for n in $names; do
  src="$in/$n.wav"; out="$here/demo/$n"; mkdir -p "$out"
  dur="$(ffprobe -v error -show_entries format=duration -of csv=p=0 "$src")"
  full="$in/full/$n.wav"; [ -f "$full" ] || full="$src"
  ffmpeg -nostdin -v error -y -i "$full" -map_metadata -1 $ORIGINAL "$out/original.webm"
  row="$n\t$(printf %.1f "$dur")"
  # rate in bit/s : name (2 kbit/s is fkc's default)
  for v in 4000:4k 2000:2k 1500:1.5k; do
    b="${v%%:*}"; r="${v##*:}"
    s="$out/fkc-$r.fkc"
    [ -f "$s" ] || "$FKC" encode -b $b "$src" "$s" >/dev/null
    "$FKC" decode "$s" "$tmp/dec.wav"
    deliver "$tmp/dec.wav" "$out/fkc-$r.webm"
    row="$row\t$(awk -v b="$(wc -c < "$s")" -v d="$dur" 'BEGIN {printf "%.0f", b*8/d}')"
  done
  s="$out/opus-8k.opus"
  # -application lowdelay forces CELT, Opus's music coder: with "audio" libopus still picks SILK, its
  # speech coder, below about 16 kbit/s mono
  [ -f "$s" ] || ffmpeg -nostdin -v error -y -i "$src" -c:a libopus -b:a 8k -vbr constrained -application lowdelay "$s"
  ffmpeg -nostdin -v error -y -i "$s" -ar 16000 -c:a pcm_s16le "$tmp/dec.wav"
  deliver "$tmp/dec.wav" "$out/opus-8k.webm"
  row="$row\t$(opus_bps "$s" "$dur")"
  # files of an earlier layout
  rm -f "$out/raw.webm" "$out/opus-6k.webm" "$out/opus-6k.opus" "$out/original.mp3" \
        "$out/opus-12k.webm" "$out/opus-12k.opus"
  grep -v "^$n	" "$rates" > "$tmp/rates" || true
  printf "$row\n" >> "$tmp/rates"
  { head -1 "$tmp/rates"; tail -n +2 "$tmp/rates" | sort; } > "$rates"
  echo "$n done"
done
