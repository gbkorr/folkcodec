# The fkc web site

The static site published with GitHub Pages: a front page, the specification (`/spec/`), the
listening comparison (`/demo/`) and a transcoder that runs libfkc in the browser (`/encode/`).
Plain HTML, CSS and JavaScript modules; no framework and no runtime dependencies besides the
vendored MP3 encoder. Every link is relative, so the site works under any sub-path (the project page
lives at `https://gbkorr.github.io/folkcodec/`).

## Building

```sh
source ~/emsdk/emsdk_env.sh                 # Emscripten 7.0.5
web/build.sh /tmp/site media                # <out_dir> [media_dir]
python3 -m http.server -d /tmp/site         # then open http://localhost:8000/
```

Needs Node 20 or newer with npm and Emscripten (the site is built with 7.0.5). `media_dir` is a checkout of the `demo-media` branch, which holds the demo's audio (it
is kept off `main` to keep the repository small), e.g. `git worktree add media demo-media`. Without
it the demo page says that its recordings are still being chosen. `FKC_REPO_URL` sets the repository address used
in the pages' links (default in `build.sh`).

`build.sh` empties `out_dir` (only an empty directory or an earlier build) and then:

1. copies `site/` (the pages, styles, scripts, fonts, vendored code);
2. compiles libfkc to WebAssembly with `wasm/build.sh` into `encode/fkc-wasm.js` and `encode/fkc-wasm.wasm`;
3. renders `../SPEC.md` into `spec/index.html` (`tools/render-spec.mjs`, with `templates/spec.html`);
4. copies the demo media and writes `demo/tracks.json` (`tools/build-demo.mjs`);
5. copies `../fkc-poster.png` (the front page shows it at full size: a smaller copy blurs its text);
6. fills in the shared masthead and footer and the `{{...}}` settings in every page
   (`tools/site-lib.mjs`).

The build tools' npm packages (`marked`) are pinned in `package.json` and `package-lock.json`;
`build.sh` runs `npm ci --omit=dev` when they are missing.

## Layout

```
build.sh               builds the site (above)
site/                  copied as is
  index.html           front page
  assets/              site.css (theme and shared components), player.js (A/B player),
                       favicon.svg, fonts/ (C059 and Nimbus Mono PS as WOFF2, with licence)
  spec/                spec.css, spec.js (side table of contents); index.html is generated
  demo/                index.html, demo.js, demo.css; tracks.json and audio/ are generated
  encode/              the transcoder:
    index.html, encode.js, encode.css   the page
    audio-in.js        reads audio files with the browser's decoders, at 16 kHz
    worker.js          runs libfkc in a worker
    fkc-api.js         JavaScript interface to the WebAssembly build (also used by the tests)
    fkc-constants.js   the format's constants and grids (what the page needs without libfkc)
    wav.js             16-bit WAV writer
    mp3-worker.js      MP3 encoding with lamejs, loaded only when asked for
  vendor/lamejs/       lamejs 1.2.1, unmodified (LGPL-3.0)
templates/spec.html    the frame of the specification page
tools/                 build scripts (Node), make-fonts.sh (regenerates the web fonts)
wasm/                  build.sh and fkc_web.c: libfkc for the browser
test/                  node-test.mjs, browser-test.mjs (below)
```

Pages use two template markers, `<!--#masthead page="id"-->` and `<!--#colophon-->`, and
`{{ROOT}}` for the relative path to the site root; see `tools/site-lib.mjs`.

### The listening demo

`demo/tracks.json` comes from the media's `rates.tsv` (one row per recording, one column per coded
version, with the measured bit rates) and `SOURCES.md` (a table with the credits per recording, in
the order the page lists them, then notes, shown under the table). The first column is always the
original (`<name>/original.webm`: full bandwidth, mono, Opus at about the quality of a 128 kbit/s
MP3), played and sized as it is. Each coded version is played from `<name>/<version>.webm` and sized
from its stream, `<name>/<version>.fkc` or `.opus`. Sizes are in kilobytes (1 kB = 1000 bytes). To add a recording or a version, add its row or column and its files to the media; the
page follows. The media branch's `make.sh` renders them (and `prep.sh` makes its inputs).

### The transcoder

- **Input.** The browser decodes the file (`decodeAudioData` in an `OfflineAudioContext` at
  16 kHz, which resamples; browsers that refuse a 16 kHz context decode at 48 kHz and
  `audio-in.js` decimates). Stereo goes through `fkc_downmix_stereo`, more channels are averaged.
  Input is limited to 20 minutes: the encoder holds the whole file (about 55 MB per minute).
- **Encoding.** libfkc runs single-threaded in a module worker (wasm threads would need
  cross-origin isolation headers, which GitHub Pages cannot send). The encoder has no progress
  callback; the page shows the elapsed time and a dial that follows a rough estimate. The bit rate
  choices and their slot caps are one table, `RATES`, at the top of `encode.js`.
- **Output.** `.fkc` files are decoded in the worker; they can be saved as MP3 (lamejs, 48 kbit/s,
  16 kHz mono) or WAV (16-bit, 16 kHz mono).

The WebAssembly build follows the native build's floating-point discipline (`-O2`,
`-ffp-contract=off`, no fast-math) and produces the same streams as the native encoder on the
recordings tested; its decoded samples agree with the native decoder's to within one 16-bit step.

## Testing

```sh
npm ci                                       # with the dev dependency (puppeteer-core)
FKC=../build/fkc node test/node-test.mjs /tmp/site in16k.wav ...
node test/browser-test.mjs /tmp/site some.mp3 /tmp/shots
```

- `node-test.mjs` runs the WebAssembly build under Node: it encodes and decodes each 16 kHz WAV
  (or a synthetic signal), times it and, given a native `fkc` in `FKC`, compares the stream with
  the native encoder's byte for byte and the decoded samples with the native decoder's. It also
  drives `worker.js` once.
- `browser-test.mjs` serves the site under a sub-path and drives it in a headless browser that is
  already installed (`FKC_TEST_BROWSER`, default `/usr/bin/firefox`; Chrome works too): every page
  at desktop and phone widths, the specification's in-page links, the demo player, and a full
  encode, decode and MP3 conversion on `/encode/`. It saves screenshots and the downloaded files.

## Licences

The site's own code is MIT, like libfkc. The fonts are URW's C059 and Nimbus Mono PS under the
AGPL-3.0 with a font exception (`site/assets/fonts/README.md`); lamejs is LGPL-3.0
(`site/vendor/lamejs/README.md`).
