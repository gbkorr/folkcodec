#!/bin/sh
# Compiles libfkc to WebAssembly for the web transcoder (web/encode/).
#
#   web/wasm/build.sh <out_dir>
#
# writes <out_dir>/fkc-wasm.js, an ES module exporting the Emscripten module
# factory (named .js, not .mjs, which some servers send with the wrong type),
# and <out_dir>/fkc-wasm.wasm. Needs Emscripten (emcc on PATH; e.g.
# `source ~/emsdk/emsdk_env.sh`). The site is built with Emscripten 7.0.5.
#
# The flags follow libfkc/CMakeLists.txt: -O2, no FMA contraction, no
# fast-math, kissfft in double precision under fkc_ names. The module is
# single-threaded (no -pthread: GitHub Pages cannot send the COOP/COEP
# headers that wasm threads need); the encoder runs with one thread, for
# which libfkc's pool starts no workers, so the pthread calls that remain
# are Emscripten's single-threaded stubs.
set -eu
[ $# -eq 1 ] || { echo "usage: $0 <out_dir>" >&2; exit 2; }
here="$(cd "$(dirname "$0")" && pwd)"
lib="$here/../../libfkc"
out="$1"
mkdir -p "$out"

command -v emcc >/dev/null || { echo "$0: emcc not found (source emsdk_env.sh first)" >&2; exit 1; }

# the library sources, in the order of libfkc/CMakeLists.txt
srcs="common mt19937 rangecoder quant dsp threadpool bs_decode upsample harmonic synth
      decoder preproc onset analysis select enc_noise bs_rdo bs_encode encoder"
files=""
for s in $srcs; do files="$files $lib/src/$s.c"; done
files="$files $lib/third_party/kissfft/kiss_fft.c $lib/third_party/kissfft/kiss_fftr.c"

kissdefs="-Dkiss_fft_scalar=double -Dkiss_fft=fkc_kiss_fft -Dkiss_fft_alloc=fkc_kiss_fft_alloc
  -Dkiss_fft_cleanup=fkc_kiss_fft_cleanup -Dkiss_fft_next_fast_size=fkc_kiss_fft_next_fast_size
  -Dkiss_fft_stride=fkc_kiss_fft_stride -Dkiss_fftr=fkc_kiss_fftr -Dkiss_fftr_alloc=fkc_kiss_fftr_alloc
  -Dkiss_fftri=fkc_kiss_fftri"

exports="_malloc,_free,_fkc_free,_fkc_version,_fkc_strerror,_fkc_downmix_stereo,
_fkc_decoder_open,_fkc_decoder_close,_fkc_decoder_params,
_fkcw_nstats,_fkcw_encode,_fkcw_parse_header,_fkcw_decoder_info,_fkcw_decoder_render"
exports="$(printf %s "$exports" | tr -d ' \n')"

cflags="-std=c11 -O2 -ffp-contract=off -I$lib/include -I$lib/src -I$lib/third_party/kissfft"
obj="$(mktemp -d)"
trap 'rm -rf "$obj"' EXIT
# shellcheck disable=SC2086
for f in $files "$here/fkc_web.c"; do
  case "$f" in
    */third_party/*) warn="-w" ;;            # third-party code: not our warnings
    *) warn="-Wall -Wextra" ;;
  esac
  emcc $cflags $kissdefs $warn -c "$f" -o "$obj/$(basename "$f" .c).o"
done

emcc -O2 "$obj"/*.o -o "$out/fkc-wasm.js" \
  -sMODULARIZE=1 -sEXPORT_ES6=1 -sEXPORT_NAME=createFkcModule \
  -sENVIRONMENT=web,worker,node \
  -sFILESYSTEM=0 \
  -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=32MB -sMAXIMUM_MEMORY=4GB \
  -sSTACK_SIZE=1MB \
  -sEXPORTED_FUNCTIONS="$exports" \
  -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP16,HEAPU32,HEAPF32,HEAPF64,UTF8ToString
echo "wasm: $(wc -c < "$out/fkc-wasm.wasm") bytes in $out/fkc-wasm.wasm"
