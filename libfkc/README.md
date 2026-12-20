# libfkc

The reference implementation of the fkc audio codec: a C11 library with the encoder and
the decoder, and the `fkc` command-line tool. fkc is a parametric codec for mono music at
about 2 kbit/s (1.5 to 4). The format is specified in [`../SPEC.md`](../SPEC.md).

## How it works (TL;DR)

<!-- tldr:begin (copied from SPEC §2) -->
fkc does not store a waveform. It stores a description of the sound and the decoder
re-creates audio from that description. A typical file is 2 kbit/s, about 15 kB per minute;
a 128 kbit/s MP3 is 64 times larger.

**What is stored.** Fifty times a second the encoder writes down two things:

- a short list of *partials*: pure tones, each with a pitch and a loudness. At 2 kbit/s up
  to 16 sound at once. A sung or bowed note is a stack of such tones (its harmonics), so a
  handful of them carries most of what the ear follows in a voice or an instrument;
- a rough *noise profile*: how much hiss-like sound there is in each of 11 frequency
  regions. This covers breath, bow noise, consonants, room and tape hiss, and everything
  else that is not a clear tone.

**Why it is so small.** A partial usually lasts for many frames and barely moves from one
frame to the next. The file says where a partial starts, and from then on only how much its
pitch and loudness changed. "No change" is by far the most common answer, and the entropy
coder spends a fraction of a bit on it. Pitches are stored to a sixth of a semitone and
loudness in 3 dB steps.

**What the encoder does.** It looks at the spectrum of the recording and finds the peaks
that stand clear of the background. It follows the pitch of the main voice, so that it can
treat that voice's harmonics as one family: it sharpens them where vibrato smears them, and
keeps each harmonic on its own track as the pitch moves. It links the peaks into tracks and
then keeps whole tracks, the loudest and longest ones, up to the number of partials that may
sound at once. How important a track must be to stay is one threshold for the whole file,
and the encoder moves it until the file comes out at the bitrate asked for; busy passages
therefore get more bits than sparse ones. Whatever the kept tracks do not explain is
measured as the noise profile. Partials above 2 kHz are written down quieter, more so the
higher they lie, and those that would then vanish under the noise are not written at all: a
few steady tones up there stand out far more than the real sound did, and make a voice sound
robotic. Around the start of a note the encoder looks at shorter stretches of sound so that
attacks stay sharp, and a note struck again on a pitch that is still sounding starts its
partials afresh, so that repeated notes and tremolo keep their articulation.

**What the decoder does.** It reads the whole description (it is tiny), then runs one
oscillator per partial, gliding smoothly between the stored pitches and loudnesses, and adds
random noise shaped to the stored profile. Partials that form the harmonics of one note are
tied to exact multiples of a common fundamental, so a voice sounds like one source and not
like a loose bundle of whistles. The decoder is deterministic: the same file always gives
the same audio.

**What to expect.** The result is lo-fi on purpose (SPEC §1.2), closer to music on an old
radio than to a CD. It keeps melody, words, timbre and expression, and is recognisably the
same performance, but it is a re-synthesis: it will not match the original sample for
sample, and dense or heavily produced music loses detail. fkc is mono at 16 kHz and works on
whole files (the encoder reads the entire recording before it writes anything), so it suits
archives and very small downloads, not live streaming. It was tuned by ear on folk
recordings: solo voices and instruments, small ensembles, choirs.

**What suits it.** fkc excels at instruments whose sound is close to pure tones, such as
flutes and whistles: a few partials describe them almost completely. It struggles with very
fast music, where every new note needs new partials and a birth is the most expensive thing
in the stream (SPEC §7.14), and with heavy accompaniment, especially percussion: a drum
stroke is noise, which fkc describes only coarsely (SPEC §9), and a dense backing takes
slots and bits from the melody.

**Which rate.** 2 kbit/s is the default and the rate for most uses. 4 kbit/s, with up to 32
partials at once, is the high-quality variant, and 3 kbit/s lies between the two. 1.5 kbit/s
is about the lowest rate that stays pleasant to listen to. At 1 kbit/s some recordings are
still intelligible, which shows how far the description carries, but that rate is not
recommended.
<!-- tldr:end -->

## Building

Requirements: a POSIX system, CMake 3.16 or newer, a C11 compiler (GCC or Clang), pthreads. The FFT
([kissfft](THIRD_PARTY.md)) and the tool's FLAC and MP3 decoders ([dr_libs](THIRD_PARTY.md))
are included.

```sh
cmake -B build
cmake --build build -j
(cd build && ctest)
cmake --install build --prefix /usr/local     # optional
```

This builds `build/fkc` (the tool, self-contained), `libfkc.a`, and the shared library
(`libfkc.so.1` on Linux, `libfkc.1.dylib` on macOS). The install step adds `include/fkc.h`
and a pkg-config file, `fkc.pc`. Options: `-DFKC_BUILD_SHARED=OFF`, `-DFKC_BUILD_TESTS=OFF`,
`-DFKC_WERROR=ON`.

There is no CMake package for `find_package`: use pkg-config after installing, or build
libfkc inside your own CMake project, where the tool and the tests are off by default
(`FKC_BUILD_CLI`, `FKC_BUILD_TESTS`):

```cmake
add_subdirectory(libfkc)
target_link_libraries(myapp PRIVATE fkc::fkc_static)
```

The build uses `-O2 -ffp-contract=off` and no fast-math options. Keep it that way: decoded
audio is defined to within rounding (SPEC §6.9), and the encoder's output is byte-identical
across thread counts only as long as floating-point evaluation is not rearranged.

## The command-line tool

```
fkc encode [-b BITS_PER_SEC] [-k PARTIALS] [-j THREADS] [--stats] input out.fkc
fkc decode [--noise-gain DB] in.fkc out.wav
fkc info   in.fkc
fkc dump   in.fkc
fkc --version
```

- `encode` reads WAV, FLAC and MP3 files with any sample rate and number of channels
  (see *Input* below).
  - `-b` is the target average bit rate, 1000 to 8000 bit/s, default 2000. 2000 suits most
    uses, 4000 is the high-quality variant and 3000 lies between them; 1500 is about the
    lowest rate that stays pleasant to listen to (SPEC §2, *Which rate*). A recording that
    cannot spend the target under the slot cap comes out smaller.
  - `-k` is the slot cap: how many partials may sound at once, 1 to 80. By default it
    follows the rate, 8 per kbit/s (16 at 2000 bit/s, 32 at 4000), which lets every rate
    spend its bits; you rarely need to set it.
  - `-j` sets the number of worker threads (default: all cores). The output does not depend
    on it.
  - `--stats` prints where the bits went.
- `decode` writes a 16 kHz mono 16-bit WAV. `--noise-gain DB` changes the level of the
  synthesised noise layer for this decode: 0 is the reference rendering, negative values
  give a drier sound, `-inf` plays the partials alone.
- `info` prints the header fields and the actual bit rate; `dump` prints the decoded
  parameters of every frame as text.

### Input

The codec takes 16 kHz mono; `encode` converts what it reads ([`cli/audio_in.c`](cli/audio_in.c)).

- **Formats.** The format is recognised from the first bytes of the file, not from its
  name (a file with none of the known signatures is tried as MP3 if its name ends in
  `.mp3`). WAV may hold integer PCM of 8 to 32 bits or 32/64-bit float, plain or
  `WAVE_FORMAT_EXTENSIBLE`. FLAC may be native or in Ogg. MP3 means MPEG-1/2/2.5 audio,
  layers I to III; the encoder delay and padding recorded by LAME are removed. FLAC and MP3
  are decoded with [dr_libs](THIRD_PARTY.md). For anything else, convert first, e.g.
  `ffmpeg -i in.m4a in.flac`.
- **Channels** are mixed to mono first. Stereo goes through `fkc_downmix_stereo` (see
  *The library*); three or more channels are averaged with equal weights, the LFE channel
  included. For a considered mix of surround material, downmix it with another tool.
- **Sample rate.** Any other rate is then converted to 16 kHz by
  [`cli/resample.c`](cli/resample.c): a Kaiser-windowed sinc filter in double precision,
  flat to within 0.0001 dB up to 7.2 kHz and about 100 dB down from 8 kHz. It has no
  delay (the output starts at the same instant as the input and lasts as long), works
  for any pair of integer rates, and upsamples 8 or 11.025 kHz material the same way.
- Input at 16 kHz is not filtered: a 16 kHz WAV or FLAC file reaches the encoder sample
  for sample (after the downmix, if stereo).

## The library

One header, [`include/fkc.h`](include/fkc.h). Link with `pkg-config --cflags --libs fkc`.
The encoder takes mono 16 kHz samples only. [`cli/resample.c`](cli/resample.c) (with
`resample.h`) is self-contained and can be copied into a program that needs to convert
other sample rates.

```c
#include <fkc.h>

/* encode: mono float PCM at 16 kHz */
fkc_enc_params p;
fkc_enc_params_default(&p);            /* 2000 bit/s, all cores */
p.bitrate_bps = 1500;
uint8_t *stream; size_t stream_len;
if (fkc_encode(pcm, nsamples, &p, &stream, &stream_len) == FKC_OK) {
    /* ... write stream_len bytes ... */
    fkc_free(stream);
}

/* decode: the whole stream must be in memory */
fkc_decoder *d;
if (fkc_decoder_open(data, len, &d) == FKC_OK) {
    float frame[FKC_FRAME_SAMPLES];                     /* 320 samples, 20 ms */
    while (fkc_decoder_decode_frame(d, frame) == FKC_OK)
        /* ... play or store ... */;
    fkc_decoder_seek(d, 250);                           /* frame 250 = 5.0 s */
    fkc_decoder_set_noise_gain(d, -6.0);                /* a listener's preference */
    fkc_decoder_close(d);
}
```

Things to know:

- **Input.** `fkc_encode` takes mono float samples at 16 kHz, at least 640 of them. It
  removes DC and rumble (30 Hz high-pass) and normalises quiet input itself; the decoder
  undoes the level change. For stereo sources call `fkc_downmix_stereo` first: it avoids
  the cancellation a plain average gives on out-of-phase channels.
- **Output.** The decoder produces `nframes - 1` frames of 320 float samples, without
  delay: sample 0 of the output corresponds to sample 0 of the input. Up to 20 ms at the
  end of the input are not represented.
- **Whole files.** A stream is one entropy-coded sequence without packet boundaries. The
  decoder reads all parameters when it opens the stream (they are small) and synthesises
  on demand; the input buffer is not needed after `fkc_decoder_open` returns. Seeking does
  not render the audio in between, but its cost grows with the target position: about a
  second to reach the end of a 10-minute stream the first time, a fraction of that
  afterwards.
- **Untrusted input.** An open decoder needs about `nframes × (5·K + 22)` bytes, and a
  stream can be far smaller than that: a few kilobytes can describe hours of silence. A
  program that opens files from unknown sources should read the header with
  `fkc_parse_header` first and refuse streams that are larger than it is willing to hold
  (at the default 2 kbit/s this encoder writes K = 16: about 18 MB per hour; K = 32 at
  4 kbit/s, about 33 MB per hour).
- **Determinism.** The same stream always decodes to the same samples on the same build.
  Across platforms the decoded parameters are identical and the samples agree to within
  rounding (SPEC §6.9). Encoding the same input twice gives the same bytes, whatever the
  thread count.
- **Speed and memory.** At 2 kbit/s the encoder runs about 30 to 45 times faster than
  real time on a desktop CPU, and more threads help only a little; it needs about 50 MB
  of memory per minute of audio (SPEC §7.13). A 10-minute recording decodes in about
  2.5 s; an open decoder holds about 0.3 MB per minute (`nframes × (5·K + 22)` bytes).
- **Errors.** Every fallible function returns an `fkc_status`; `fkc_strerror` gives the
  text. Corrupt input gives an error or wrong audio, never undefined behaviour. A stream
  that was cut short opens with the frames that are complete, and
  `fkc_decoder_truncated` says so.
- **Threads.** There is no global mutable state. Use each `fkc_decoder` from one thread at
  a time.

## Source layout

| | |
|---|---|
| `include/fkc.h` | the public API |
| `src/fkc_internal.h` | format constants (SPEC §5.1) |
| `src/bs_model.h`, `bs_decode.c` | the bitstream: model bank and contexts, header and body decoding (SPEC §5) |
| `src/rangecoder.c`, `quant.c`, `noise_prior.h` | range coder, quantisation grids, the trained noise prior (SPEC §5, §6.1, Appendix A) |
| `src/decoder.c`, `upsample.c`, `harmonic.c`, `synth.c`, `mt19937.c` | the decoder: frame cache and seeking, 10 ms rows, the harmonic sieve, oscillators and noise (SPEC §6) |
| `src/encoder.c`, `enc_config.h` | the encoder pipeline, rate control, and every encoder constant (SPEC §7) |
| `src/preproc.c`, `analysis.c`, `onset.c` | front end, spectral analysis, onset detection |
| `src/select.c`, `enc_noise.c` | partial selection and linking; the noise level policy |
| `src/bs_encode.c`, `bs_rdo.c` | the stream writer and its rate-distortion choices |
| `src/dsp.c`, `threadpool.c`, `common.c` | FFT wrapper and window, worker pool, shared tables |
| `cli/fkc.c` | the `fkc` tool |
| `cli/audio_in.c`, `wav.c`, `resample.c`, `dr_libs.c` | the tool's input: format detection and downmix, the WAV reader and writer, sample-rate conversion, the FLAC and MP3 decoders |
| `tests/` | unit tests, the conformance vectors (`tests/vectors/`) and the tool that regenerates them |
| `third_party/kissfft/` | the FFT |
| `third_party/dr_libs/` | dr_flac and dr_mp3, compiled into the tool only, not into libfkc |

## Tests

`ctest --test-dir build` runs the unit tests and the conformance vectors in
`tests/vectors/` (SPEC §5.10, §6.9; [`tests/vectors/README.md`](tests/vectors/README.md) describes
them for other implementations). `ctest --test-dir build -R conformance` runs one test by
name, `ctest --test-dir build -L conformance` the two vector tests (`conformance`,
`encoder_vectors`); `--test-dir` needs CMake 3.20, with an older one run `ctest` inside
`build`. The vectors come from a synthetic signal generated by integer
arithmetic, so the repository ships no recordings. After any deliberate change to the
encoder's output or the decoder's rendering, `cmake --build build --target fkc_vectors`
regenerates them.

The encoder-made vectors were generated on x86_64 Linux with glibc. The encoder's output
depends on the last bits of the math library, so `encoder_vectors` compares the streams
byte for byte only where the math library gives the same results; elsewhere it runs only
its tolerant checks (decodable, expected header, rate on target) and says so. `spec_refs`
checks that every section reference (§) in the sources names a section of `../SPEC.md`;
it is skipped when libfkc is used without the specification.

The tests of the tool's input (`test_wav`, `test_resample`) likewise write their WAV and
FLAC files themselves. MP3 input has no automated test.

## Licence

MIT, see [`LICENSE`](LICENSE). kissfft is BSD-3-Clause; dr_flac and dr_mp3 are public domain
or MIT-0, at your choice. See [`THIRD_PARTY.md`](THIRD_PARTY.md).
