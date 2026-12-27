# Preface
This project was coded and documented entirely by Claude, as a bit of an experiment. I'll be writing an article soon on the development process. As far as I can tell, this is by far the best non-neural codec available at this bitrate (2k and 4k).

- gbkorr, 26 Dec '26

# fkc

**A parametric audio codec for folk music, at about 2 kbit/s.**

fkc does not store a waveform. Fifty times a second it writes down which pure tones are sounding and how much
noise lies between them, and the decoder plays that description back with oscillators and shaped noise. A
minute of music takes about 15 kB, a 64th of a 128 kbit/s MP3. The result is lo-fi on purpose, closer to music
on an old radio than to a CD: it keeps the melody, the words, the timbre and the expression of a performance,
and gives up the fine detail.

- **Listen** to fkc next to the original and Opus, with the size of each file: [the demo](https://gbkorr.github.io/folkcodec/demo/)
- **Try it** in your browser, nothing uploaded: [encode or play a file](https://gbkorr.github.io/folkcodec/encode/)
- **Read** how it works, down to the last bit: [the specification](SPEC.md)
  ([as a web page](https://gbkorr.github.io/folkcodec/spec/))

[![The fkc poster: what a file holds, how the encoder and the decoder work](fkc-poster.png)](fkc-poster.png)

## Which rate

2 kbit/s is the default and the rate for most uses. 4 kbit/s is the high-quality variant, and 3 kbit/s lies
between the two. 1.5 kbit/s is about the lowest rate that stays pleasant to listen to. At 1 kbit/s some
recordings are still intelligible, which shows how far the description carries, but that rate is not
recommended.

fkc is mono at 16 kHz and works on whole files, so it suits archives and very small downloads, not live
streaming. It was tuned by ear on solo voices and instruments, small ensembles and choirs. It excels at
instruments whose sound is close to pure tones, such as flutes and whistles, and struggles with very fast
music and with heavy accompaniment, especially percussion.

## Install

**Prebuilt.** Each [release](https://github.com/gbkorr/folkcodec/releases) has the `fkc` tool, the static
library and its header for Linux (x86_64 and aarch64, statically linked: any distribution) and macOS (one
binary for Apple silicon and Intel, macOS 11 or later). Unpack it and put `bin/fkc` on your `PATH`:

```sh
tar -xzf fkc-*-linux-x86_64.tar.gz
sudo cp fkc-*-linux-x86_64/bin/fkc /usr/local/bin/      # or ~/.local/bin/
```

The macOS binary is not signed. If macOS refuses to open it, clear the quarantine flag once:
`xattr -d com.apple.quarantine bin/fkc`.

**From source.** You need CMake 3.16 or newer and a C11 compiler (GCC or Clang) on Linux or macOS; there are
no other dependencies.

```sh
cmake -S libfkc -B build
cmake --build build -j
ctest --test-dir build                       # optional
sudo cmake --install build                   # the tool, the library, fkc.h and fkc.pc
```

## Use

```sh
fkc encode song.mp3 song.fkc                 # 2 kbit/s
fkc encode -b 4000 song.flac song.fkc        # the high-quality variant
fkc decode song.fkc song.wav                 # 16 kHz mono WAV
fkc info song.fkc                            # header and actual bit rate
```

`encode` reads WAV, FLAC and MP3 at any sample rate and with any number of channels; it mixes to mono and
resamples to 16 kHz itself. For other formats, convert first (`ffmpeg -i in.m4a in.flac`). The
[libfkc README](libfkc/README.md#the-command-line-tool) has every option.

**In VLC.** The [VLC plugin](vlc/) plays `.fkc` files in VLC 3.0, with seeking. Build it from source (it
needs VLC's plugin development files); its README explains how to install it for one user or for everyone.

**In your program.** libfkc is a C11 library with one header, [`fkc.h`](libfkc/include/fkc.h): encode float
samples to a stream, open a stream and decode it frame by frame, seek. See the
[libfkc README](libfkc/README.md#the-library).

## Repository

| | |
|---|---|
| [`SPEC.md`](SPEC.md) | the specification: bitstream, decoder and encoder, with the reasons for every rule |
| [`libfkc/`](libfkc/) | the reference implementation: the library, the `fkc` tool, tests and conformance vectors |
| [`vlc/`](vlc/) | the VLC 3.0 plugin |
| [`web/`](web/) | the web site: the specification, the listening demo, and the in-browser encoder (libfkc compiled to WebAssembly) |
| [`fkc-poster.png`](fkc-poster.png) | the poster above |
| [`CHANGELOG.md`](CHANGELOG.md) | what changed in each version |
| `.github/workflows/` | CI (Linux, macOS; GCC, Clang, musl), release binaries, the web site |

The demo's audio lives on a separate `demo-media` branch, so that cloning `main` stays small. The site is
built from `web/`, `SPEC.md`, `libfkc/` and that branch, and published by `.github/workflows/pages.yml`.

## Contributing

The specification and the code describe the same codec, and Appendix C of `SPEC.md` maps one to the other. A
change to the decoder or the bitstream changes the conformance vectors (`libfkc/tests/vectors/`, see their
README); a change to the encoder changes its output, and the encoder test says so where the platform matches
the vectors'. fkc was tuned by ear: a change that sounds better is worth more than one that measures better,
and the reasons for the existing rules are in SPEC §7 and §8.

## To do

- Windows: build the tool and the VLC plugin (MinGW-w64 with winpthreads should work) and test them on a real
  machine before shipping binaries. The non-portable spots: pthreads and `sysconf` (`libfkc/src/threadpool.c`),
  `getopt_long`, `clock_gettime` and a `long` file size from `ftell` (`libfkc/cli/fkc.c`), `strcasecmp`
  (`libfkc/cli/audio_in.c`), and `FKC_API`, which needs `__declspec(dllexport)` for a DLL.
- Prebuilt VLC plugin for macOS (and Windows), whose VLC builds load outside plugins.
- A MIME type and desktop entry for `.fkc`, so that file managers open it in VLC.

## Licence

fkc (the specification, libfkc, the tool and the VLC plugin) is MIT-licensed, see
[`LICENSE`](LICENSE). Bundled third-party code: kissfft (BSD-3-Clause) and dr_libs (public
domain or MIT-0), see [`libfkc/THIRD_PARTY.md`](libfkc/THIRD_PARTY.md). The web site's fonts are URW's C059
and Nimbus Mono PS (AGPL-3.0 with the font exception), and its MP3 export uses lamejs (LGPL); see
[`web/README.md`](web/README.md). The demo recordings are credited on the `demo-media` branch.
