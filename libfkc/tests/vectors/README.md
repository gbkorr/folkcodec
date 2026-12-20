# fkc conformance vectors

These files are the test vectors of SPEC.md §6.9: conforming fkc streams with the digest of their decoded integer parameters and the reference rendering of their audio. A decoder conforms on them if it reproduces the parameters exactly and every output sample within the tolerance below. Nothing else is needed to use them: this file defines every format and rule.

No recorded audio is involved, and every input is generated with integer arithmetic only, so it is the same on every platform. There are two kinds of vectors:

- **encoder-made**: the reference encoder's output for an excerpt of a synthetic signal (`libfkc/tests/synth_signal.h`);
- **parameter-made**: the reference stream writer's output (without the encoder's rate-distortion choices, so integer code only) for an integer parameter set from a pseudo-random generator (`gen_params` in `libfkc/tests/param_sets.h`). These reach header settings and decoder paths that the encoder does not produce at its usual settings: K = 1 and K = 80, slow_age 0 and 2, the shortest stream with audio, many re-births and more deaths in a frame than the re-birth ring holds. They are short (2 s at most), so their reference PCM stays small.

## Files

| file | contents |
|---|---|
| `vectors.txt` | the manifest: one line per vector (below) and the libm fingerprint |
| `<name>.fkc` | the stream: 11-byte header and body, nothing after the body |
| `<name>.wav` | the reference PCM of the stream's full decode |
| `README.md` | this description |

The vectors:

| name | excerpt of the signal | encoder target | what it covers |
|---|---|---|---|
| `voice_pluck_1000` | 0–4 s | 1000 bit/s | slow_age 1; the harmonic voice with vibrato and pauses (harmonic locking, lock entry and exit, re-births), the plucks (onsets, evictions) |
| `pluck_noise_2000` | 2–6 s | 2000 bit/s | slow_age 1; plucks, noise bursts with level steps and fades (noise update schedule, clipped noise deltas), inharmonic partials and a fast glide |
| `glide_chord_3000` | 5–9 s | 3000 bit/s | slow_age 1; the glides (free tracks, frequency deltas at their limits), the 30-partial chord (slot cap), the quiet section at about −50 dBFS |
| `voice_pluck_6000` | 0–4 s | 6000 bit/s | slow_age 255 (single-frame deltas for every track, no holds) |
| `quiet_2000` | 0–4 s of the variant 30 dB down | 2000 bit/s | gain_q > 0 (the decoder's output gain) |

The parameter-made vectors (`gen_params(K, nframes, seed)`, header fields as listed):

| name | K | slow_age | gain_q | nframes | what it covers |
|---|---|---|---|---|---|
| `params_k1_age0` | 1 | 0 | 12 | 51 (1 s) | a single slot; slow_age 0 (every track older than 0 frames is held in odd frames, two-frame deltas in even frames), frequency and amplitude ramps beyond the single-frame delta limits (clipped two-frame deltas); loud noise that drives the limiter |
| `params_k80_age2` | 80 | 2 | 60 | 51 (1 s) | the largest K; slow_age 2; short tracks separated by gaps of 0–7 frames (33 re-births, with their amplitude deltas) or by long gaps (fresh births) |
| `params_k80_age0` | 80 | 0 | 60 | 101 (2 s) | K = 80 with slow_age 0; at frame 100 the tracks of slots 2–79 all end and restart (more deaths in one frame than the 16-entry ring holds: ring overflow), 89 re-births; the limiter |
| `params_nframes2` | 14 | 1 | 0 | 2 | the shortest stream with audio: one 320-sample output frame |

In all four the noise alternates between constant stretches (frames without a noise update, back-filled, and the forced update after 4 frames), ramps, random steps, jumps clipped to the ±10 delta limit and slopes of ¾ step per frame (back-fill rounding of negative values).
The signal (`synth_signal.h`) is 9 s long: a voice (0–2.4 s), plucks (2.4–3.8 s), noise bursts (3.8–5.2 s), inharmonic partials and glides (5.2–6.6 s), a chord (6.6–7.6 s) and a quiet voice (7.6–9 s), over a 97 Hz drone (0–7.6 s) and a faint noise floor. The excerpts are sparse enough that the encoder lands below the higher targets (the slot cap binds; an encoder may undershoot its target), which does not matter here: the vectors test the decoder.

## The manifest, `vectors.txt`

Lines starting with `#` are comments. The other lines are

```
libm <16 hex digits>
vector <name> <nframes> <K> <slow_age> <gain_q> <stream bytes> <parameter digest> <PCM samples>
```

- `nframes`, `K`, `slow_age`, `gain_q`: the stream's header fields (SPEC.md §5.2);
- `stream bytes`: the size of `<name>.fkc`; a decoder that follows §5 reads exactly these bytes;
- `parameter digest`: 16 hex digits, defined below;
- `PCM samples`: the number of samples of the decoded signal, 320·(nframes − 1);
- `libm`: a fingerprint of the math library of the machine that generated the vectors. It concerns only the reference encoder's regression test (below), not decoders.

## Parameter digest

The decoded parameters are the integer arrays of SPEC.md §5.6: QF, QA, BORN (nframes × K) and QN (nframes × 11). The digest is FNV-1a with 64 bits over the bytes of, in this order:

1. QF[0][0], QF[0][1], …, QF[0][K−1], QF[1][0], …, QF[nframes−1][K−1]: each value as a 16-bit two's complement integer, little-endian (low byte first);
2. QA in the same order and encoding;
3. BORN in the same order, one byte per value (0 or 1);
4. QN[0][0], …, QN[0][10], QN[1][0], …, QN[nframes−1][10]: 16-bit two's complement, little-endian.

FNV-1a 64: start with h = 0xcbf29ce484222325; for each byte b, h = (h XOR b) · 0x100000001b3 mod 2^64. The digest is h, printed as 16 lower-case hex digits.

Inactive slots are part of the arrays (QA = −23, QF = 0, BORN = 0), so the digest also checks activity.

## Reference PCM and the comparison rule

`<name>.wav` is a canonical 44-byte-header RIFF/WAVE file: PCM format 1, one channel, 16000 Hz, 16 bits, followed by the samples as little-endian 16-bit integers and nothing else. Sample n is s[n] = round(32767·y[n]) (round half to even), where y[n] is the reference decoder's output (IEEE 754 single precision, §6.7) of a decode from the start, with the default noise gain.

A decoder's output z[n] conforms if it has exactly the same number of samples, 320·(nframes − 1), and for every n

  |z[n] − s[n] / 32767| ≤ 2^−13 + 0.5 / 32767,

that is, the output tolerance of SPEC.md §6.9 plus half a step of the 16-bit storage.

## Tests and regeneration

The reference implementation's tests (run by `ctest` in the libfkc build) use these files:

- `conformance` (`test_conformance.c`): for every vector the checks above, plus that the stream is conforming (its header as listed, the body read to its last byte and no further, the parameters in the ranges of §5.1), and that the directory holds exactly the files the manifest lists. This test is platform-independent.
- `encoder_vectors` (`test_encoder_vectors.c`): encodes the excerpts of the encoder-made vectors again. The reference encoder's output depends on the last bits of math-library results, so the streams must be byte-identical only where the libm fingerprint matches the manifest's; elsewhere the test checks that the streams are complete, decodable, of the expected header and within 3 % of the target rate or below it, and says that the byte comparison was skipped. The shipped vectors were generated on x86_64 Linux with glibc.

After any deliberate change to the encoder's output or the decoder's rendering, regenerate every file of this directory with one command from the repository root:

```
cmake --build libfkc/build --target fkc_vectors
```

(this builds `gen_vectors` from `libfkc/tests/gen_vectors.c` and runs it on this directory), then review and commit the changed files. The vectors themselves (names, excerpts and targets, or parameter sets and header fields) are listed in `libfkc/tests/vectors.h`.
