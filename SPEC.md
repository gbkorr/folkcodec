# fkc codec specification, version 1.2.1

fkc is a low-bitrate parametric codec for folk music: it describes a recording as a few sinusoidal partials plus shaped noise, at about 2 kbit/s. This document specifies fkc version 1.2.1 in three parts: the **bitstream** (format version 1, §5), the **decoder** that turns a stream into audio (§6) and the **encoder** that produces streams (§7). The decoder and the encoder are specified with equal care: both shape the sound, and either can be improved without changing the format (§4.1).

Before that, §1 explains why fkc exists, §2 how it works in plain words, and §3 how it compares to HILN, its closest relative; §4 sets out versioning, notation and terms. §8 collects every small rule with its reason, §9 lists known weaknesses, and Appendix C maps the specification to the reference implementation, libfkc.

## Contents

1. [Why fkc](#1-why-fkc)
   - 1.1 [What fkc is](#11-what-fkc-is)
   - 1.2 [Low fidelity on purpose](#12-low-fidelity-on-purpose)
   - 1.3 [Where fkc fits](#13-where-fkc-fits)
   - 1.4 [Tuned by ear](#14-tuned-by-ear)
2. [How it works (TL;DR)](#2-how-it-works-tldr)
3. [fkc and HILN](#3-fkc-and-hiln)
   - 3.1 [HILN](#31-hiln)
   - 3.2 [Why fkc can sound better at a fraction of the rate](#32-why-fkc-can-sound-better-at-a-fraction-of-the-rate)
4. [Conventions](#4-conventions)
   - 4.1 [Scope and versioning](#41-scope-and-versioning)
   - 4.2 [Requirement language and notation](#42-requirement-language-and-notation)
   - 4.3 [Terms and symbols](#43-terms-and-symbols)
5. [Bitstream](#5-bitstream)
   - 5.1 [Signal model and constants](#51-signal-model-and-constants)
   - 5.2 [Header](#52-header)
   - 5.3 [Range decoder](#53-range-decoder)
   - 5.4 [Adaptive frequency models](#54-adaptive-frequency-models)
   - 5.5 [Model bank and contexts](#55-model-bank-and-contexts)
   - 5.6 [Decoder state](#56-decoder-state)
   - 5.7 [Per-frame decoding procedure](#57-per-frame-decoding-procedure)
   - 5.8 [Re-birth ring](#58-re-birth-ring)
   - 5.9 [Robustness](#59-robustness)
   - 5.10 [Conformance](#510-conformance)
6. [Decoder](#6-decoder)
   - 6.1 [Dequantisation](#61-dequantisation)
   - 6.2 [Timeline](#62-timeline)
   - 6.3 [Hop rows](#63-hop-rows)
   - 6.4 [Fundamental frequency per frame](#64-fundamental-frequency-per-frame)
   - 6.5 [Oscillator bank](#65-oscillator-bank)
   - 6.6 [Noise synthesis](#66-noise-synthesis)
   - 6.7 [Output stage](#67-output-stage)
   - 6.8 [Seeking and playback options](#68-seeking-and-playback-options)
   - 6.9 [Output conformance](#69-output-conformance)
7. [Encoder](#7-encoder)
   - 7.1 [Overview](#71-overview)
   - 7.2 [Front end](#72-front-end)
   - 7.3 [Analysis](#73-analysis)
   - 7.4 [Onsets and window switching](#74-onsets-and-window-switching)
   - 7.5 [Candidate scores and the comb](#75-candidate-scores-and-the-comb)
   - 7.6 [De-chirped analysis](#76-de-chirped-analysis)
   - 7.7 [Linking into proto-tracks](#77-linking-into-proto-tracks)
   - 7.8 [Whole-track selection and amplitude smoothing](#78-whole-track-selection-and-amplitude-smoothing)
   - 7.9 [Noise measurement and level policy](#79-noise-measurement-and-level-policy)
   - 7.10 [Quantisation, noise updates and frequency trajectories](#710-quantisation-noise-updates-and-frequency-trajectories)
   - 7.11 [Bitstream writing choices](#711-bitstream-writing-choices)
   - 7.12 [Rate control](#712-rate-control)
   - 7.13 [Complexity, threads and determinism](#713-complexity-threads-and-determinism)
   - 7.14 [Where the bits go](#714-where-the-bits-go)
8. [Small rules](#8-small-rules)
9. [Future work](#9-future-work)
- [Appendix A. Trained noise prior](#appendix-a-trained-noise-prior)
- [Appendix B. Worked example](#appendix-b-worked-example)
- [Appendix C. Sections and source files](#appendix-c-sections-and-source-files)

---

## 1. Why fkc

### 1.1 What fkc is

fkc is a parametric audio codec for mono audio sampled at 16 kHz. The format allows rates of about 1 to 8 kbit/s; the reference encoder is meant for 1.5 to 4 kbit/s, and its default is 2 kbit/s (§2 says which rate to choose). It does not transmit a waveform. It transmits a description of the signal every 20 ms:

- up to K **partial tracks**: sinusoids, each with a frequency on a logarithmic grid and an amplitude in 3 dB steps, that are born, continue from frame to frame and die;
- the levels of 11 **noise bands**: a coarse spectral envelope of everything that is not a partial.

The decoder resynthesises audio from this description with a bank of oscillators and spectrally shaped noise. The result is low-fidelity by design (§1.2).

A stream is a whole file: an 11-byte header followed by one range-coded body without packet boundaries. The reference decoder entropy-decodes all parameters of the stream before it synthesises any audio, and the format relies on decoding ahead: it updates stable partials every second frame and fills the held frame afterwards (§5.7). A decoder that streams needs only about 100 ms of look-ahead (§6.8). Decoding is deterministic: parameter reconstruction is exact integer arithmetic, and synthesis uses fixed pseudo-random sequences with fixed seeds, so every conforming decoder produces the same output up to floating-point rounding (§6.9).

The reference implementation is libfkc: a C11 library and command-line tool with the encoder, the decoder and the conformance tests (Appendix C).

### 1.2 Low fidelity on purpose

fkc is a low-fidelity codec, and it is meant to be. At 2 kbit/s no codec can reproduce a recording; the question is what survives. fkc keeps what a listener follows: the melody, the words, the rhythm, the timbre of a voice or an instrument, the expression of the performance. It gives up what a listener can do without: the fine detail of the waveform, the exact texture of noise, the room, everything above 8 kHz. Sparse music keeps more than dense music.

The closest everyday comparison is music on a poor radio: a distant AM or shortwave station, a telephone line, a worn cassette. For much of the twentieth century a large part of the world heard most of its music that way, and people listened all the same, because the performance came through the hiss and the narrow band. fkc's losses are of a different kind: it re-synthesises instead of adding noise and cutting the band, so its flaws are a slightly synthetic timbre and thinness in dense passages, not hiss and muffling. But the bargain is the same: a recognisable performance, for a small fraction of the bits a faithful copy would need.

### 1.3 Where fkc fits

At rates of a few kbit/s, existing codecs fall into two groups, and neither carries music well.

- **Speech codecs.** Vocoders such as Codec 2, and the speech mode that general codecs such as Opus switch to at their lowest rates, describe one talking voice through a model of the vocal tract: a pitch, a spectral envelope, voicing. They do that remarkably well, but the model has no place for a guitar, a second voice or a chord, and music comes out as a buzzing, garbled voice. (Opus itself does not go down to fkc's usual rates.)
- **Waveform codecs.** Transform codecs (MP3, AAC, Vorbis, Opus in its music mode) code the waveform itself through quantised spectra. They are general and, given enough bits, transparent, but they are non-parametric: they need many times fkc's rate before music sounds like music, and starved below that they collapse into band-limited, warbling mush.

fkc belongs to a third group: parametric codecs for general audio, which describe sound as a set of tones plus noise. MPEG-4 HILN is the standard example (§3). (Neural codecs, whose encoder and decoder are learned from data, also reach these rates for general audio; they need a large trained model in the decoder, where fkc's decoder is a few hundred lines of plain arithmetic.)

**SMS** (Spectral Modeling Synthesis, Serra and Smith) is the model fkc is built on. SMS splits a sound into a *deterministic* part, sinusoids found as spectral peaks and joined into tracks by peak continuation, and a *stochastic* part, the residual, modelled as noise shaped by a spectral envelope. It is an analysis/synthesis system for transforming sounds, not a codec: its parameters are kept at full precision, with as many tracks as the sound needs. fkc is SMS cut down to a bitstream: the same two layers, with a few partials (16 at once at the default 2 kbit/s), frequencies on a sixth-of-a-semitone grid, amplitudes in 3 dB steps and the residual as 11 band levels.

### 1.4 Tuned by ear

fkc was not derived from a model of hearing. It was tuned by ear, over a very large number of iterations: encode a set of recordings, listen, change one thing, listen again. Most rules in this specification are the outcome of such a round. Each one answered an audible problem: hiss rising under a sung phrase, partials flickering on and off, a voice falling apart into separate whistles, an attack smeared into the silence before it, treble that sounded dull. Each constant is the value that sounded best on the test material when it was set.

That is why this document is full of small rules and numbers that look arbitrary: a 0.35 quantile for a peak's local floor, 8 dB of SNR for a birth but 6 dB for a continuation, a noise offset of −4 dB that becomes −2 dB above 2600 Hz, 8 partials at once per kbit/s. They are not independent. Many rules compensate for each other, and changing one of them in isolation usually makes things worse before a new balance is found. Rules that stopped earning their place were removed again, judged by listening or by objective measurements; what remains made an audible or a measurable difference. §8 lists every such rule with its reason.

---

## 2. How it works (TL;DR)

fkc does not store a waveform. It stores a description of the sound and the decoder re-creates audio from that description. A typical file is 2 kbit/s, about 15 kB per minute; a 128 kbit/s MP3 is 64 times larger.

**What is stored.** Fifty times a second the encoder writes down two things:

- a short list of *partials*: pure tones, each with a pitch and a loudness. At 2 kbit/s up to 16 sound at once. A sung or bowed note is a stack of such tones (its harmonics), so a handful of them carries most of what the ear follows in a voice or an instrument;
- a rough *noise profile*: how much hiss-like sound there is in each of 11 frequency regions. This covers breath, bow noise, consonants, room and tape hiss, and everything else that is not a clear tone.

**Why it is so small.** A partial usually lasts for many frames and barely moves from one frame to the next. The file says where a partial starts, and from then on only how much its pitch and loudness changed. "No change" is by far the most common answer, and the entropy coder spends a fraction of a bit on it. Pitches are stored to a sixth of a semitone and loudness in 3 dB steps.

**What the encoder does.** It looks at the spectrum of the recording and finds the peaks that stand clear of the background. It follows the pitch of the main voice, so that it can treat that voice's harmonics as one family: it sharpens them where vibrato smears them, and keeps each harmonic on its own track as the pitch moves. It links the peaks into tracks and then keeps whole tracks, the loudest and longest ones, up to the number of partials that may sound at once. How important a track must be to stay is one threshold for the whole file, and the encoder moves it until the file comes out at the bitrate asked for; busy passages therefore get more bits than sparse ones. Whatever the kept tracks do not explain is measured as the noise profile. Partials above 2 kHz are written down quieter, more so the higher they lie, and those that would then vanish under the noise are not written at all: a few steady tones up there stand out far more than the real sound did, and make a voice sound robotic. Around the start of a note the encoder looks at shorter stretches of sound so that attacks stay sharp, and a note struck again on a pitch that is still sounding starts its partials afresh, so that repeated notes and tremolo keep their articulation.

**What the decoder does.** It reads the whole description (it is tiny), then runs one oscillator per partial, gliding smoothly between the stored pitches and loudnesses, and adds random noise shaped to the stored profile. Partials that form the harmonics of one note are tied to exact multiples of a common fundamental, so a voice sounds like one source and not like a loose bundle of whistles. The decoder is deterministic: the same file always gives the same audio.

**What to expect.** The result is lo-fi on purpose (§1.2), closer to music on an old radio than to a CD. It keeps melody, words, timbre and expression, and is recognisably the same performance, but it is a re-synthesis: it will not match the original sample for sample, and dense or heavily produced music loses detail. fkc is mono at 16 kHz and works on whole files (the encoder reads the entire recording before it writes anything), so it suits archives and very small downloads, not live streaming. It was tuned by ear on folk recordings: solo voices and instruments, small ensembles, choirs.

**What suits it.** fkc excels at instruments whose sound is close to pure tones, such as flutes and whistles: a few partials describe them almost completely. It struggles with very fast music, where every new note needs new partials and a birth is the most expensive thing in the stream (§7.14), and with heavy accompaniment, especially percussion: a drum stroke is noise, which fkc describes only coarsely (§9), and a dense backing takes slots and bits from the melody.

**Which rate.** 2 kbit/s is the default and the rate for most uses. 4 kbit/s, with up to 32 partials at once, is the high-quality variant, and 3 kbit/s lies between the two. 1.5 kbit/s is about the lowest rate that stays pleasant to listen to. At 1 kbit/s some recordings are still intelligible, which shows how far the description carries, but that rate is not recommended.

---

## 3. fkc and HILN

HILN is the standard codec closest to fkc in design. This section compares the two in concept, not in numbers. It uses the plain terms of §2, and the references point ahead to where each mechanism is specified.

### 3.1 HILN

**HILN** (Harmonic and Individual Lines plus Noise, part of MPEG-4 Audio) turned the SMS model (§1.3) into a standard codec, for about 6 to 16 kbit/s. Its parameters form three kinds of object: a harmonic tone (a fundamental and its partials, whose amplitudes are coded as a spectral envelope), individual lines (sinusoids outside the harmonic tone) and noise (a spectral envelope, with a temporal envelope for transients). It is built for streaming: the decoder works frame by frame, and the format supports bitrate scalability and changes of speed and pitch in the decoder.

Conceptually, fkc differs from HILN in four ways:

- **Harmonicity without a fundamental in the stream.** HILN transmits the harmonic structure: a fundamental and an envelope. fkc transmits only individual partials, and exploits harmonicity on both sides without spending bits on it: the encoder tracks the main voice's pitch to analyse and link its harmonics (§7.5–§7.7), and the decoder finds a fundamental in the partials and locks their phases to it (§6.4, §6.5). Every partial keeps its own frequency and amplitude, so inharmonic or detuned partials, a second voice or a drone need no mechanism of their own.
- **Whole files instead of frames.** fkc is designed for files. The encoder reads the whole recording before it writes anything, and the decoder may decode all parameters before synthesis. That allows what a streaming codec cannot have: one entropy-coded body with no frame headers and with models that learn over the whole file (§5); two-frame updates whose held frame is filled afterwards (§5.7); one rate threshold for the whole file, so the local rate follows the content (§7.12); and the selection of tracks with their whole life known (§7.8).
- **A narrow target.** HILN is general purpose. fkc was tuned by ear (§1.4) on one kind of material, folk music: voices and acoustic instruments, alone or in small groups. It does not try to be good at anything else.
- **Transients.** HILN transmits temporal envelopes. fkc transmits nothing for attacks: its encoder shortens the analysis window around onsets instead (§7.4), and its time resolution is set by the decoder's 20 ms fades and noise windows.

### 3.2 Why fkc can sound better at a fraction of the rate

fkc runs at a fraction of HILN's rates: 2 kbit/s against 6 kbit/s at HILN's low end. Yet to the ears that tuned it, fkc tends to sound better than HILN does at the low end of its range. No formal listening test has compared them, so the reasons can only be guessed. Likely contributors:

- **Stability over detail.** The most objectionable artifact of a starved sinusoidal coder is partials that flicker on and off and warble from frame to frame. fkc's encoder is biased hard toward few, long, steady tracks: it keeps or drops whole tracks, rewards length, keeps harmonics on their tracks through vibrato and smooths amplitudes. An encoder that decides each frame anew which lines to send breaks its tracks wherever the decision changes.
- **No bits for structure.** fkc spends nothing on frame headers or on a transmitted harmonic structure, and its context models learn the statistics of each file. Most of its bits go to the few things that actually change, and "no change" costs a fraction of a bit (§7.14).
- **Tuned by ear for one kind of music.** Every small rule (§8) was set by listening to the material fkc is for. A standard has to serve speech and every kind of music, and its reference encoder was never meant to be tuned to one genre.
- **Computation.** The encoder encodes the file up to 24 times to hit its rate, writes the bitstream four times per probe to choose the frequency trajectories, and runs Viterbi searches over the whole file. That is far more work than was practical when HILN was designed.

---

## 4. Conventions

### 4.1 Scope and versioning

This specification has three technical parts, and each matches one kind of version change:

- the **bitstream** (§5, Appendix A): the signal model, the header, the entropy coding, the model bank, the procedure that turns the body into integer parameters, and which streams conform;
- the **decoder** (§6): dequantisation and synthesis of PCM samples from the integer parameters, and how closely a decoder must match the reference output;
- the **encoder** (§7): how the reference encoder turns a recording into a stream.

The bitstream is fixed within a major version. The decoder and the encoder are not: both can be improved for the same format, and both are specified in full because both shape the sound. The encoder decides what is described, and the decoder decides how a description becomes sound. Another encoder is free to make other choices: every conforming stream (§5.10) is decoded by every conforming decoder.

**Versions.** fkc versions are numbered MAJOR.MINOR.PATCH.

- A change to the **bitstream** (anything in §5 or Appendix A: the header, the entropy coding, the model bank, the decoding procedure) is a new **major** version, 2.0.0, and a new value of the header's version byte. This is format version 1: every fkc 1.x stream starts with `"FKC"` and the byte 0x01, and every 1.x decoder reads every 1.x stream.
- A larger change to the **decoder** (§6) or the **encoder** (§7) that keeps the bitstream, such as a new stage, a different method or a retuning of many rules, is a new **minor** version (after 1.2.0, 1.3.0).
- A new or changed **small rule** (§8) of the decoder or the encoder is a new **patch** version (after 1.2.0, 1.2.1), and so is a correction of the text or the implementation.

Minor and patch versions keep the format: streams stay readable in both directions. Either may change the streams the reference encoder writes for the same input, or the way the reference decoder renders the same stream. Output conformance (§6.9) always refers to the decoder of the exact version at hand, patch included.

**Editing this specification.** The text describes the current version of fkc only. A new version updates the text in place to say what fkc now does: it does not say what an earlier version did, how the current one differs from it, or in which version a rule arrived. Earlier versions are not mentioned at all; their history belongs in the repository and its release notes.

### 4.2 Requirement language and notation

The key words MUST, MUST NOT, SHOULD, SHOULD NOT and MAY are to be interpreted as described in RFC 2119.

**Arithmetic.** The entropy decoder (§5) and all parameter reconstruction are integer-exact: they use mathematical integers (32-bit signed integers suffice for every conforming stream) and the unsigned 32-bit operations stated explicitly. Synthesis (§6.2–§6.7) is specified in real arithmetic; the reference decoder evaluates it in IEEE 754 double precision in the order of operations written here, with sums accumulated sequentially.

| notation | meaning |
|---|---|
| ⌊a / b⌋ | integer division rounding toward −∞ (floor division): ⌊−3 / 2⌋ = −2, ⌊−1 / 6⌋ = −1 |
| round(x) | the nearest integer to x; a value exactly halfway between two integers rounds to the even one |
| clip(x, lo, hi) | min(max(x, lo), hi) |
| log2, ln, exp | base-2 logarithm, natural logarithm, natural exponential |
| a … b | the integers (or the range of reals) from a to b inclusive |
| x mod 2^32 | the representative in 0 … 2^32 − 1 |
| XOR, >> | bitwise exclusive or; logical right shift of an unsigned integer |
| [P] | 1 if the condition P holds, else 0 |
| phase values | radians, defined modulo 2π |

All indices are zero-based: frames t = 0 … nframes − 1, slots s = 0 … K − 1, noise bands b = 0 … 10, hops h, samples n, j. "Odd frame" and "even frame" refer to the parity of t. Multi-byte header fields are little-endian. The range decoder reads body bytes in order, each new byte becoming the least significant byte of its 32-bit code register (big-endian accumulation).

### 4.3 Terms and symbols

The terms used throughout, with their symbols and the section that defines each. Capitals name the decoded parameter arrays, which hold a value for every frame (QF[t][s]); lower case names the decoder's running state (qf[s]).

| term | symbol | meaning | § |
|---|---|---|---|
| hop | h | 160 samples (10 ms), the step of synthesis; the hop rows h = 0 … H interpolate between the frames | §5.1, §6.2 |
| frame | t, nframes | a parameter frame: 2 hops, 320 samples (20 ms); the stream holds one set of parameters per frame | §5.1 |
| partial | | a sinusoid whose frequency and amplitude change slowly | §5.1 |
| track | | one partial over its life in the stream: born in some frame, kept in one slot and continued from frame to frame until it dies | §5.1 |
| slot | s, K | one of the K places per frame that can carry a track; K is in the header, and the reference encoder writes its slot cap there | §5.1, §5.2 |
| active slot | QA ≥ −22 | a slot that carries a track in the frame; an inactive slot has the sentinel QA = −23 | §5.1 |
| frequency index | QF, qf | a step on the grid of 72 steps per octave above 50 Hz: q denotes 50·2^(q/72) Hz | §5.1 |
| amplitude index | QA, qa | a 3 dB step: q denotes the amplitude 10^(3q/20), full scale = 1 | §5.1 |
| noise band, noise index | b, QN, qn | one of 11 frequency bands from 50 to 8000 Hz, and its noise level in 3 dB steps | §5.1 |
| birth | nb, BORN | the start of a track. A **fresh birth** codes a semitone, a fine step and an amplitude; a **re-birth** restores a recently dead track from the re-birth ring and codes only an index and an amplitude change | §5.7 |
| death, alive flag | | in every frame each track sends one flag that says whether it survives; a track that dies enters the re-birth ring | §5.7 |
| re-birth ring | | the 16 most recent deaths, each available for 50 frames | §5.8 |
| age | age | the frames a track has been alive: 1 in its birth frame | §5.6 |
| delta | Δf, Δa, Δn | the coded change of a frequency, amplitude or noise index since its last coded value | §5.5, §5.7 |
| held frame, two-frame update | slow_age | a track older than slow_age frames sends nothing in odd frames (it is held) and one delta over two frames in the next even frame; the held frame gets the midpoint | §5.7 |
| noise update | g, tu | a frame that sends new noise levels; the frames between two updates are back-filled by interpolation. g is the number of frames since the last update, tu its frame | §5.7 |
| model, context | e.g. DF1[i] | an adaptive frequency model gives the probabilities of one kind of symbol; the context i chooses the model from what was decoded before | §5.4, §5.5 |
| dequantised parameters | F, A, L | a track's frequency in Hz and linear amplitude; a band's noise level as the natural logarithm of a power density | §6.1 |
| fundamental | F0 | the fundamental frequency the decoder finds in each frame's partials (the harmonic sieve); it is not transmitted | §6.4 |
| voiced hop | | a hop whose two rows both have a fundamental, and the fundamental glides less than the glide limit | §6.5 |
| locked and free partials | n, θ[n] | in a voiced hop a partial close to harmonic n of the fundamental is **locked**: it is rendered at n times the fundamental's phase plus the offset θ[n]. Otherwise it is **free** and follows its own frequency | §6.5 |
| candidate | | a spectral peak that the encoder's analysis of a frame found | §7.3 |
| SNR | | a candidate's power over its local noise floor, in dB | §7.3, §7.5 |
| switched frame | | a frame analysed with a shorter window because an onset lies inside the regular one | §7.4 |
| comb, tooth | g, k | the encoder's pitch track of the main voice, one fundamental g per frame (not the noise gap g of §5), and its harmonics k·g; it is not transmitted | §7.5 |
| proto-track | | a track as the encoder's linker forms it, before the rate decides whether to keep it | §7.7 |
| importance, depth | D | a proto-track's importance is its mean level score plus a bonus for length; the tracks with importance ≥ −D are kept, and rate control searches the depth D that gives the target rate | §7.8, §7.12 |
| slot cap | K | the most partials the encoder lets sound at once, by default 8 per kbit/s of the target (16 at 2 kbit/s); it is written to the header as K | §7.8 |

---

## 5. Bitstream

This part defines the format: what the bytes of a stream mean, down to the integer parameters of every frame. §5.1 defines the parameters, §5.2–§5.9 how a stream encodes them and how a decoder reads them back, and §5.10 which streams conform. Turning the parameters into sound is the decoder's part (§6). A change to anything in this part or in Appendix A is a new major version (§4.1).

A stream is the 11-byte header (§5.2) followed by the **body**: one range-coded symbol sequence (§5.3) that encodes all nframes frames in order (§5.7). The body starts at byte offset 11. Its end is the position after the last byte the range decoder reads while decoding the last frame.

### 5.1 Signal model and constants

**Time.** The sample rate is 16 000 Hz. A **hop** is 160 samples (10 ms). A **parameter frame** (frame) is 2 hops: 320 samples, 20 ms. Frame t describes the signal at output sample 320·t (§6.2).

**Slots and tracks.** Each frame has K slots (1 ≤ K ≤ 80). A slot is either inactive or carries one **track**: a partial that was born in some frame and stays in the same slot until it dies. In each frame t a slot s has the integer parameters

- QF[t][s], the frequency index,
- QA[t][s], the amplitude index,
- BORN[t][s], 1 if the track in the slot was born (or re-born) in frame t, else 0.

An inactive slot has QA = −23, QF = 0, BORN = 0. A slot is **active** if QA ≥ −22.

**Frequency grid.** 72 steps per octave (1/6 semitone) above 50 Hz: index q denotes 50·2^(q/72) Hz. Track frequencies use q = 0 … 504 (50 Hz … 6400 Hz). A fresh birth codes q as a semitone c = ⌊q / 6⌋ (0 … 87) and a fine step q − 6c (0 … 5).

**Amplitude grid.** 3 dB steps: index q denotes the linear amplitude 10^(3q/20), full scale = 1. Active tracks use q = −22 … 0 (−66 … 0 dB). The value −23 is the inactive sentinel.

**Noise bands.** 11 bands with the edges (Hz)

| b | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 |
|---|---|---|---|---|---|---|---|---|---|---|---|
| lower edge | 50 | 150 | 300 | 500 | 800 | 1200 | 1800 | 2600 | 3400 | 4200 | 5200 |
| upper edge | 150 | 300 | 500 | 800 | 1200 | 1800 | 2600 | 3400 | 4200 | 5200 | 8000 |

In each frame t band b has the noise index QN[t][b] in 3 dB steps, −34 … 6. It is dequantised to the natural logarithm of a power density (§6.1); its absolute scale is defined by the noise synthesis (§6.6).

**Format constants.**

| constant | value | used in |
|---|---|---|
| sample rate | 16 000 Hz | §6 |
| hop | 160 samples (10 ms) | §6 |
| parameter frame | 2 hops = 320 samples (20 ms) | §5, §6 |
| slots K | 1 … 80 | §5.2 |
| frames nframes | 1 … 2^22 (4 194 304; about 23.3 h) | §5.2 |
| frequency grid | 50 Hz · 2^(q/72), q = 0 … 504 | §6.1 |
| fine steps per semitone | 6 | §5.7 |
| largest birth semitone | 87 | §5.7 |
| amplitude grid | 10^(3q/20), q = −22 … 0; −23 = inactive | §6.1 |
| noise grid | 3 dB steps, q = −34 … 6 | §6.1 |
| noise bands | 11, edges above | §6.6 |
| delta range, frequency | ±8 steps (±16 in two-frame updates) | §5.5 |
| delta range, amplitude | ±6 steps (±12 in two-frame updates; ±6 in re-births) | §5.5 |
| delta range, noise | ±10 steps | §5.5 |
| maximum noise update gap | 4 frames | §5.7 |
| re-birth ring | 16 entries, lifetime 50 frames | §5.8 |
| model increment / halving limit | 32 / 8192 | §5.4 |
| range coder thresholds | 2^24, 2^16 | §5.3 |
| phase table | 80 entries, MT19937 seed 12345 | §6.5 |
| birth phase step | 0.37 rad per hop | §6.5 |
| harmonic lock | enter ≤ 1.5 steps, stay ≤ 3 steps, harmonic numbers 1 … 64 | §6.5 |
| tie margin | 10^−6 grid steps | §6.4, §6.5 |
| f0 glide limit | \|ln(ratio)\| < 0.058 | §6.3, §6.5 |
| harmonic sieve | ≥ 3 tracks; 6 strongest × harmonics 1 … 10; q0 = 19 … 330 (60 … 1200 Hz); 32 harmonics; accept at 60 %, choose within 90 %; refine within 1 step | §6.4 |
| noise generator | MT19937 seed 20260829; 512 Gaussians per hop | §6.6 |
| noise transform | 512-point periodic Hann, DFT size 512 | §6.6 |
| noise calibration | 30.483884367790157, divided by 1.5 | §6.6 |
| fade-in | 160 samples | §6.7 |
| output gain | 10^(−gain_q/40) | §6.7 |
| limiter knee | 0.8 | §6.7 |

### 5.2 Header

| offset | field | meaning |
|---|---|---|
| 0–2 | magic | ASCII `"FKC"` (0x46 0x4B 0x43) |
| 3 | version | 0x01 |
| 4–7 | nframes | u32 little-endian: number of parameter frames, 1 … 2^22 |
| 8 | K | number of slots, 1 … 80 (the reference encoder writes its slot cap, 16 at its default rate) |
| 9 | slow_age | age threshold for two-frame updates, 0 … 255 (§5.7); 255 disables two-frame updates: no track is held |
| 10 | gain_q | encoder level boost in 0.5 dB steps, 0 … 127; the decoder divides it out (§6.7) |

A decoder MUST reject a stream (and produce no output) if

- it is shorter than 11 bytes;
- bytes 0–2 are not `"FKC"`;
- the version is not 0x01;
- nframes is 0 or greater than 2^22;
- K is 0 or greater than 80;
- gain_q is greater than 127.

Every value of slow_age is valid. There are no other header checks.

Bytes after the end of the body are reserved: encoders MUST NOT write any, and decoders MUST ignore them. (A decoder that follows §5.7 never reads them.)

### 5.3 Range decoder

The body is decoded by a 32-bit carry-less range decoder with three unsigned 32-bit registers: `low`, `range` and `code`. Input bytes are read in order starting at offset 11. A read beyond the end of the input means that the stream is truncated (§5.9).

**Initialisation** (once, before frame 0):

```
low   = 0
range = 2^32 − 1
code  = 0
repeat 4 times: code = (code · 256 + next byte) mod 2^32
```

**Decoding one symbol** with an adaptive model (§5.4) whose counts are c[0 … n−1] with total T:

```
r = ⌊range / T⌋
v = ⌊((code − low) mod 2^32) / r⌋
if v > T − 1: v = T − 1
s = the smallest symbol with C(s + 1) > v,  where C(k) = c[0] + … + c[k−1]
low   = (low + r · C(s)) mod 2^32
range = r · c[s]
normalise
update the model with s (§5.4)
return s
```

**Normalisation:**

```
loop:
    if (low XOR (low + range)) < 2^24:      -- low + range computed exactly (up to 33 bits)
        (shift)
    else if range < 2^16:
        range = (2^32 − low) mod 2^16
        (shift)
    else:
        exit loop
    shift: code  = (code · 256 + next byte) mod 2^32
           low   = (low · 256) mod 2^32
           range = range · 256
```

The first test holds when `low` and `low + range` agree in their top 8 bits and `low + range` does not exceed 2^32 − 1; a carry out of bit 31 counts as a difference. In both shifting branches `range` is below 2^24, so `range · 256` fits in 32 bits.

Every symbol of the format is decoded this way; the format has no raw bits.

*Encoder side.* The encoder keeps `low` and `range` with the same initial values. To code symbol s it computes `r = ⌊range / T⌋`, `low = (low + r·C(s)) mod 2^32`, `range = r·c[s]`, then runs the same normalisation, writing the top byte of `low` (`low >> 24`) before each shift instead of reading a byte, and then updates the model. After the last symbol it writes the four bytes of `low`, most significant first. A decoder that follows this section reads exactly the bytes the encoder wrote: 4 at initialisation and one per shift.

### 5.4 Adaptive frequency models

A model over an alphabet of n symbols (0 … n−1) holds positive integer counts c[0 … n−1] and their total T. Unless stated otherwise (the trained noise models, §5.5), a model starts with every count at 1 (T = n).

After a symbol s is decoded (and after normalisation), the model is updated:

```
c[s] = c[s] + 32
T    = T + 32
if T > 8192:
    for every symbol i: c[i] = ⌊(c[i] + 1) / 2⌋
    T = sum of all c[i]
```

All models are created once, before frame 0, and adapt for the whole stream; nothing resets them.

### 5.5 Model bank and contexts

**Context functions.**

| function | definition |
|---|---|
| agecls(a) | 0 if a ≤ 1; 1 if 2 ≤ a ≤ 4; 2 if a ≥ 5 |
| dcls(d) | 0 if d = 0; 1 if \|d\| ≤ 2; 2 otherwise |
| sgn3(d) | 0 if d = 0; 1 if d > 0; 2 if d < 0 |
| ncls(d) | clip(d, −2, 2) + 2: 0 if d ≤ −2; 1, 2, 3 for d = −1, 0, +1; 4 if d ≥ 2 |
| grp(b) | 0 for band 0; 1 for bands 1–2; 2 for bands 3–5; 3 for bands 6–10 |

**The model bank.** 193 models in total. "Value" is how the decoded symbol is interpreted.

| model | count | alphabet | value of symbol x | context index |
|---|---|---|---|---|
| ALIVE[i] | 3 | 2 | 0 = the track dies, 1 = it survives | i = agecls(age) |
| DF1[i] | 12 | 17 | Δf = x − 8 | regular update: i = 3·dcls(pΔf) + sgn3(lastΔf) (0 … 8); first update after birth: i = 9 + sgn3(lastΔf) |
| DA1[i] | 9 | 13 | Δa = x − 6 | regular update: i = 3·[pΔa = 0] + sgn3(lastΔa) (0 … 5); first update after birth: i = 6 + sgn3(lastΔa) |
| DF2[i] | 9 | 33 | Δf = x − 16 | i = 3·dcls(pΔf) + sgn3(lastΔf) |
| DA2[i] | 6 | 25 | Δa = x − 12 | i = 3·[pΔa = 0] + sgn3(lastΔa) |
| NB[i] | 3 | K + 1 | number of births in the frame, 0 … K | i = min(nb_prev, 2) |
| REBIRTH | 1 | 17 | 0 = fresh birth; x ≥ 1 = re-birth of ring entry x − 1 | — |
| RBDA | 1 | 13 | amplitude change of a re-birth, x − 6 | — |
| BCOARSE[i] | 2 | 88 | semitone (i = 0) or semitones above the previous fresh birth (i = 1) | i = 0 for the first fresh birth of the frame, 1 for later ones |
| BFINE | 1 | 6 | fine step 0 … 5 | — |
| BAMP[i] | 8 | 23 | amplitude index x − 22 | i = ⌊c / 12⌋, c = the birth's semitone (0 … 87) |
| NUPD[i] | 3 | 2 | 1 = the noise is updated in this frame | i = g − 1, g = frames since the last noise update (1 … 3) |
| N0[i] | 55 | 21 | Δn = x − 10 | frame 0 only: i = 5·b + ncls(prevΔn) |
| NP[i] | 80 | 21 | Δn = x − 10 | frames t ≥ 1: i = (5·grp(b) + ncls(prevΔn))·4 + (g − 1), g = 1 … 4 |

The inputs of the contexts:

- **age**: the track's age before this frame's increment (§5.6).
- **pΔf, pΔa**: the slot's previous frequency and amplitude deltas (§5.6).
- **lastΔf, lastΔa**: the Δf and Δa most recently decoded in the current frame for a lower-numbered slot, as decoded (two-frame deltas are not halved here); 0 for the first update of the frame. Slots that die or are held do not change them.
- **first update after birth**: a single-frame update of a track whose age has just become 2. Its own previous delta is only the birth's placeholder 0, so it has separate contexts.
- **nb_prev**: the birth count decoded in the previous frame (0 before frame 0).
- **prevΔn**: the noise delta just decoded for band b − 1 in this frame; 0 for band 0.
- **g**: t − tu, the number of frames since the last noise update (§5.6).

**Trained noise models.** The 80 models NP do not start flat: model NP[i] starts with the counts of row i of Appendix A (T = their sum, 1023 … 1040), and then adapts like every other model. All other models, including N0, start flat.

### 5.6 Decoder state

Per slot s (initial values in brackets):

| state | meaning |
|---|---|
| on[s] [0] | 1 if the slot carries a track |
| age[s] [0] | frames the track has been alive: 1 in its birth frame, +1 in each frame it survives |
| qf[s], qa[s] [0, 0] | the track's current frequency and amplitude indices |
| pΔf[s], pΔa[s] [0, 0] | the previous delta of the track (frequency, amplitude): after a single-frame update the delta itself, after a two-frame update ⌊delta / 2⌋, after a birth 0 |
| pending[s] [0] | 1 if the track was held in the previous (odd) frame and that frame still has to be filled |

Per stream:

| state | meaning |
|---|---|
| nb_prev [0] | the previous frame's birth count |
| ring [empty] | the re-birth ring (§5.8) |
| qn[b] [−34 for every b] | the current noise index of each band |
| tu [0] | the frame of the last noise update |

The output of decoding is the arrays QF, QA, BORN (nframes × K) and QN (nframes × 11).

### 5.7 Per-frame decoding procedure

For t = 0, 1, …, nframes − 1, in this order:

**Step 1. Clear the row.** For every slot s: QF[t][s] = 0, QA[t][s] = −23, BORN[t][s] = 0.

**Step 2. Age the ring** (§5.8).

**Step 3. Survivors.** Set lastΔf = 0, lastΔa = 0. For s = 0 … K − 1 in ascending order, if on[s] = 1:

1. Decode the alive flag with ALIVE[agecls(age[s])]. If it is 0, the track dies: on[s] = 0, age[s] = 0, pending[s] = 0, insert (qf[s], qa[s]) into the ring (§5.8), and continue with the next slot. The slot stays inactive in frame t. If the track was pending, frame t − 1 keeps the held value written there.
2. age[s] = age[s] + 1.
3. **Hold.** If age[s] > slow_age and t is odd and slow_age ≠ 255: QF[t][s] = qf[s], QA[t][s] = qa[s], pending[s] = 1, and continue with the next slot. No symbols are decoded for this slot in this frame.
4. **Choose the delta models.** two = [age[s] > slow_age + 1 and t is even and slow_age ≠ 255]; m = 2 if two, else 1. If two, use DF2 and DA2. Otherwise use DF1 and DA1, with the first-update-after-birth contexts if age[s] = 2 and the regular contexts otherwise.
5. Decode Δf (value range ±8m), then set lastΔf = Δf. Decode Δa (±6m), then set lastΔa = Δa.
6. **Fill the held frame.** If pending[s] = 1: QF[t−1][s] = qf[s] + ⌊Δf / 2⌋, QA[t−1][s] = qa[s] + ⌊Δa / 2⌋, pending[s] = 0.
7. qf[s] = qf[s] + Δf, qa[s] = qa[s] + Δa. If two: pΔf[s] = ⌊Δf / 2⌋, pΔa[s] = ⌊Δa / 2⌋; else pΔf[s] = Δf, pΔa[s] = Δa.
8. QF[t][s] = qf[s], QA[t][s] = qa[s].

Consequences of these rules, stated for clarity:

- With slow_age < 255, a track older than slow_age frames is held in every odd frame and sends one two-frame delta in the following even frame; the held frame gets the floor midpoint.
- With slow_age = 255 no track is held and the two-frame models are never used: every surviving track sends a single-frame delta (±8, ±6) in every frame.
- With slow_age = 0, a track born in an odd frame uses the two-frame models for its first update in the next (even) frame although no frame was held; the delta then covers one frame.

**Step 4. Births.** Decode nb with NB[min(nb_prev, 2)]; set nb_prev = nb. The births go into the free slots (on[s] = 0, including slots whose track died in step 3 of this frame) in ascending slot order, one per slot, until nb births have been placed. The semitone of the previous fresh birth in this frame, prev_c, is initially undefined. For each birth into slot s:

1. Decode x with REBIRTH; r = x − 1.
2. If r = −1 (**fresh birth**):
   - decode y with BCOARSE[0] if prev_c is undefined, else with BCOARSE[1];
   - c = y if prev_c is undefined, else min(87, prev_c + y); prev_c = c;
   - decode z with BFINE; qf_b = 6·c + z;
   - decode u with BAMP[⌊c / 12⌋]; qa_b = u − 22.
3. If 0 ≤ r < (number of ring entries) (**re-birth**): remove entry r from the ring (§5.8); qf_b = its frequency index; decode d with RBDA; qa_b = its amplitude index + d − 6.
4. If r ≥ (number of ring entries) (only in non-conforming streams): decode one symbol with RBDA and discard it; qf_b = 0, qa_b = −22.
5. on[s] = 1, age[s] = 1, qf[s] = qf_b, qa[s] = qa_b, pΔf[s] = 0, pΔa[s] = 0, pending[s] = 0; QF[t][s] = qf_b, QA[t][s] = qa_b, BORN[t][s] = 1.

prev_c is changed only by fresh births. If nb exceeds the number of free slots (only in non-conforming streams), the excess births are ignored and no symbols are decoded for them.

**Step 5. Noise.** Let g = t − tu.

1. **Update flag.** If t = 0 or g ≥ 4, the frame updates the noise and no flag is decoded. Otherwise decode the flag with NUPD[g − 1]; the frame updates the noise if it is 1.
2. **If the frame updates the noise:**
   - Let A[b] = qn[b] for every band (the values of the previous update).
   - For b = 0 … 10 in order: decode Δn with N0[5·b + ncls(prevΔn)] if t = 0, else with NP[(5·grp(b) + ncls(prevΔn))·4 + (g − 1)]; qn[b] = qn[b] + Δn; prevΔn = Δn (prevΔn = 0 before band 0).
   - **Back-fill.** For k = 1 … g − 1 and every band b, with Z = qn[b]:
     QN[tu + k][b] = A[b] + ⌊(2·(Z − A[b])·k + g) / (2·g)⌋.
     This is A + (Z − A)·k / g rounded to the nearest integer, halves upward.
   - tu = t.
3. QN[t][b] = qn[b] for every band b.

A frame that does not update the noise first receives the values of the last update (step 5.3); the next update overwrites them by the back-fill. Frames after the last update of the stream keep the last update's values. For t ≥ 1, g is always 1 … 4, so the noise is updated at least every 4 frames. The noise indices are not clipped: a conforming encoder keeps them in −34 … 6 (§5.10).

The frame's symbols therefore appear in the body in this order: alive flags and deltas in slot order (step 3), the birth count and the births (step 4), the noise update flag if present, and the 11 noise deltas if the noise is updated (step 5).

### 5.8 Re-birth ring

The ring holds up to 16 recently dead tracks as entries (frequency index, amplitude index, age), ordered from index 0 (most recent) upward. It starts empty.

- **Ageing** (step 2 of every frame, frame 0 included): every entry's age increases by 1; entries whose age is then greater than 50 are removed. The remaining entries keep their order.
- **Insertion** (a death in step 3): if the ring holds 16 entries, the entry at index 15 is dropped. The new entry (qf, qa, age 0) is placed at index 0 and every other entry moves up by one index.
- **Removal** (a re-birth of entry r in step 4): entry r is removed and the entries above it move down by one index.

Deaths within a frame are inserted in ascending slot order, so after step 3 the highest-numbered slot that died is at index 0. A track that dies in frame t can be re-born in frames t … t + 50, including by a birth in frame t itself. A re-birth restores the frequency index exactly and changes the amplitude index by −6 … +6.

### 5.9 Robustness

A decoder MUST NOT exhibit undefined behaviour (out-of-bounds access, uncontrolled resource use, non-termination) on any input, and SHOULD produce finite output samples for any input that passes the header checks of §5.2.

- **Truncated input.** A read beyond the end of the input (§5.3, including one during the initialisation) means that the stream is truncated; a conforming stream never causes one (§5.10). A symbol's value depends only on the bytes read before it is decoded, so every symbol decoded before the first such read (a **valid** symbol) is the symbol of the complete stream; symbols decoded after it are arbitrary. If every symbol of the body is valid, every frame is complete. Otherwise frame t is **complete** if all of the following symbols are valid:
  1. every symbol of frames 0 … t;
  2. if a track is held in frame t (§5.7 step 3.3), every symbol of step 3 of frame t + 1 (all slots, not only the held ones);
  3. if frame t does not update the noise, every symbol of step 5 of the next frame that updates it (which back-fills frame t); if no later frame updates the noise, frame t is not complete.

  The complete frames are a prefix, frames 0 … n − 1. A decoder SHOULD keep exactly these frames, render them as a stream of nframes = n frames (§6) and report the truncation when n is less than the header's nframes; it MUST NOT present later frames as valid. The reference decoder stops decoding at the first symbol that is not valid, keeps the n complete frames, and rejects the stream (no output) if n < 2.
- **Re-birth index beyond the ring.** Handled by §5.7 step 4.4: the slot gets a track at frequency index 0 (50 Hz) and amplitude index −22 (−66 dB).
- **Excess births.** Ignored by §5.7 step 4.
- **Values outside the ranges of §5.1.** They can only come from non-conforming streams. §5.7 still defines them as integers; the reference decoder keeps the state in 32-bit integers and stores the parameters saturated to −32768 … 32767. How such values are rendered is not specified; a decoder SHOULD clamp them at dequantisation so that synthesis stays finite. The reference decoder clamps the frequency index to 0 … 504, the amplitude index to −23 … 0 (so anything below −22 is inactive) and the noise index to −34 … 6 before applying §6.1.
- **Trailing bytes** are ignored (§5.2).
- **Limits.** The frame-count limit 2^22 bounds the decoder's memory: the reference decoder stores 5 bytes per frame and slot plus 22 bytes per frame, nframes·(5·K + 22) bytes (at most about 1.8 GB, for nframes = 2^22 at K = 80). Its parameter arrays grow as the frames are decoded and are shrunk to the frames kept, so a truncated input costs memory and time only for the frames it holds. The size of the input does not bound the frames it holds: the adaptive models (§5.4) make a body of near-certain symbols very compact (a body of about 20 kB of zero bytes holds all 2^22 frames at K = 80), so memory and decoding time are bounded by the header's nframes·K, not by the input size. An application that decodes untrusted input should therefore read the header first (§5.2) and refuse a stream whose nframes·(5·K + 22) exceeds what it is willing to spend.

### 5.10 Conformance

**Conforming stream.** A stream conforms if

1. its header passes the checks of §5.2;
2. its body contains every byte that §5.7 reads while decoding all nframes frames (a decoder never reads beyond its end, §5.9), and no bytes follow the body;
3. in every frame, nb is at most the number of free slots, and every re-birth refers to an existing ring entry;
4. the decoded parameters stay in the ranges of §5.1: for every active slot 0 ≤ QF ≤ 504 and −22 ≤ QA ≤ 0, and every noise index is in −34 … 6 (the ranges apply to the parameters QF, QA, QN of every frame, including held and back-filled frames).

An encoder MUST produce conforming streams.

**Parameter conformance.** For every conforming stream a decoder MUST reconstruct the integer parameters exactly: for every frame t and slot s the active flag (QA ≥ −22), QF[t][s], QA[t][s] and BORN[t][s], and for every frame t and band b QN[t][b]. Unlike the audio output (§6.9), the parameters have no tolerance: they are fixed by the format and are the same for every version 1.x decoder. The test vectors of §6.9 check them.

---

## 6. Decoder

The decoder turns the integer parameters of §5 into PCM samples. It dequantises them (§6.1), lays them out on the output timeline (§6.2) as rows every 10 ms (§6.3), finds a fundamental in each frame (§6.4), renders the partials with a bank of oscillators (§6.5) and the noise bands with shaped noise (§6.6), and passes the sum through the output stage (§6.7). §6.8 covers seeking, and §6.9 how closely a decoder must match the reference output. A change to this part is a minor version, or a patch version for a single small rule (§4.1): the same stream may then sound different, and better.

### 6.1 Dequantisation

For an active slot (QA[t][s] ≥ −22):

- frequency F[t][s] = 50 · 2^(QF[t][s] / 72) Hz;
- amplitude A[t][s] = 10^(3·QA[t][s] / 20) (linear; full scale = 1).

For an inactive slot F[t][s] = 0 and A[t][s] = 0.

For every band b, the noise level is the natural logarithm of a power density:

- L[t][b] = 3·QN[t][b]·ln(10) / 10.

In a conforming stream every index lies in the ranges of §5.1. For other streams the reference decoder first clamps QF to 0 … 504, QA to −23 … 0 and QN to −34 … 6, and uses the clamped indices for this section and for the sieve (§6.4), so a corrupt stream cannot produce non-finite samples (§5.9); this does not affect conforming streams.

### 6.2 Timeline

Synthesis works on **hop rows** h = 0 … H, with H = 2·(nframes − 1). Row h belongs to output sample 160·h. Row 2t is parameter frame t; row 2t + 1 lies halfway between frames t and t + 1.

The decoded signal has 160·H = 320·(nframes − 1) samples; sample n is at time n / 16000 s. **Hop** h (h = 0 … H − 1) is the samples 160·h … 160·h + 159; the oscillators interpolate it between rows h and h + 1 (§6.5). Row H, the last frame, is only the end point of the last hop. A stream with nframes = 1 decodes to no samples. For a truncated stream, nframes here is the number of complete frames (§5.9).

Frame t's parameters are rendered at sample 320·t, and noise window w is centred on sample 160·w (§6.6): the decoder adds no delay. The reference decoder delivers the signal in blocks of 320 samples (one per parameter frame interval, nframes − 1 blocks); block i covers hops 2i and 2i + 1.

### 6.3 Hop rows

Each row h holds a fundamental frequency f0_h (Hz; 0 = none), and for every slot s a frequency f_h[s] (Hz), an amplitude a_h[s] and a birth mark b_h[s]. Let F0[t] be the fundamental of frame t (§6.4).

**Last row** (h = H): f0_H = F0[nframes − 1]; f_H[s] = F[nframes − 1][s], a_H[s] = A[nframes − 1][s], b_H[s] = 0.

**Even rows** (h = 2t < H): the frame itself. f0_h = F0[t]; f_h[s] = F[t][s], a_h[s] = A[t][s], b_h[s] = 0.

**Odd rows** (h = 2t + 1). For each slot s let on0 = [A[t][s] > 0], on1 = [A[t+1][s] > 0] and cont = [on0 and on1 and BORN[t+1][s] = 0]:

| case | a_h[s] | f_h[s] | b_h[s] |
|---|---|---|---|
| cont (the track continues) | ½·A[t][s] + ½·A[t+1][s] | ½·F[t][s] + ½·F[t+1][s] | 0 |
| on1 and not cont (a track starts at t + 1) | ½·A[t+1][s] | F[t+1][s] | 1 |
| on0 and not on1 (the track dies at t + 1) | ½·A[t][s] | F[t][s] | 0 |
| neither | 0 | 0 | 0 |

and

- f0_h = F0[t]·(F0[t+1] / F0[t])^½ if F0[t] > 0, F0[t+1] > 0 and |ln(F0[t+1] / F0[t])| < 0.058 (a glide of less than about one semitone);
- otherwise f0_h = F0[t+1] if F0[t] = 0, else F0[t].

**Noise rows**, for every band b: Λ_h[b] = L[t][b] if h = 2t ≤ H, and Λ_h[b] = ½·L[t][b] + ½·L[t+1][b] if h = 2t + 1.

What these rows produce (with §6.5), stated for clarity:

- A continuing track moves linearly in frequency (Hz) and amplitude across the two hops of a frame interval.
- A track that dies at frame t + 1 fades out linearly over hops 2t and 2t + 1 at constant frequency F[t].
- A track born at frame t + 1 into a slot that was inactive at frame t fades in linearly over hops 2t and 2t + 1 at constant frequency F[t+1]: it starts 20 ms before its frame.
- If the slot was active at frame t (the old track died at t + 1 and the new one took its slot), the old partial fades out over hop 2t alone and the new one fades in over hops 2t and 2t + 1 (§6.5).
- Tracks born in frame 0 sound at full amplitude from sample 0; the output fade-in (§6.7) covers the start.

### 6.4 Fundamental frequency per frame

Each frame t gets a fundamental F0[t] (Hz; 0 = none) from a harmonic sieve over its integer parameters. Steps 1–6 are integer-exact.

**Tables.** The harmonic offsets Hn(n) = round(72·log2 n) for n = 1 … 32:

```
n      1   2   3   4   5   6   7   8   9  10  11  12  13  14  15  16
Hn     0  72 114 144 167 186 202 216 228 239 249 258 266 274 281 288
n     17  18  19  20  21  22  23  24  25  26  27  28  29  30  31  32
Hn   294 300 306 311 316 321 326 330 334 338 342 346 350 353 357 360
```

The amplitude weights W(q) = round(1024·10^(3q/20)) for q = −22 … 0:

```
q    -22 -21 -20 -19 -18 -17 -16 -15 -14 -13 -12 -11 -10  -9  -8  -7  -6  -5  -4  -3  -2  -1   0
W      1   1   1   1   2   3   4   6   8  11  16  23  32  46  65  91 129 182 257 363 513 725 1024
```

**Procedure.**

1. Collect the active slots of frame t in ascending slot order as tracks i with q_i = QF[t][s] and w_i = W(clip(QA[t][s], −22, 0)). If there are fewer than 3, F0[t] = 0. Let total = Σ w_i.
2. **Strong tracks:** the 6 tracks with the largest weights (all tracks if there are fewer than 6); among equal weights the lower slot comes first.
3. **Candidates:** every c = q_i − Hn(h) for a strong track i and h = 1 … 10 with 19 ≤ c ≤ 330 (about 60 … 1200 Hz). Each value counts once.
4. **Score:** S(c) = the sum of w_i over all tracks i for which |q_i − c − Hn(n)| ≤ 1 for some n = 1 … 32.
5. Let best = the largest score (0 if there is no candidate). If 10·best < 6·total, F0[t] = 0: less than 60 % of the weight lies on any series.
6. q0 = the largest candidate c with 10·S(c) ≥ 9·best. Choosing the highest candidate within 90 % of the best rejects sub-harmonics, which score as well as the true fundamental.
7. **Refinement.** Let F = 50·2^(q0/72). For every track i let f_i = 50·2^(q_i/72) and n_i = round(f_i / F). Track i is on the series if n_i ≥ 1 and |72·log2(f_i / (n_i·F))| ≤ 1 + 10^−6. F0[t] = exp(Σ w_i·ln(f_i / n_i) / Σ w_i) over the tracks on the series, or F if there is none. (The grid step alone is about 0.5 % of frequency.)

**Tie margin.** Wherever this specification compares a distance x = 72·log2(f / (n·f0)) in grid steps with a tolerance T (step 7 here, and the lock tests of §6.5), the test is |x| ≤ T + 10^−6. Exact ties are common because frequencies sit on a grid (for n a power of two, x in step 7 is an integer in exact arithmetic), and the margin makes the outcome independent of floating-point rounding.

### 6.5 Oscillator bank

Let ω0 = 2π / 16000. Every slot renders at most two partials per hop: its **main partial** and, when a new track takes over a sounding slot, a **new partial**. A partial is either **free** (it follows its own frequency) or **locked** to harmonic n of the fundamental (it is rendered at n times the fundamental's phase).

**Phase table.** tab[i] = 2π·U_i for i = 0 … 79, where U_0, U_1, … are successive uniform values (§6.6.1) of an MT19937 generator seeded with 12345. This generator is used for nothing else.

**State**, initialised at the start of the stream:

| state | initial value | meaning |
|---|---|---|
| p[s] | tab[s] | the phase of slot s at the end of the previous hop |
| Lk[s] | 0 | the harmonic slot s was locked to in the previous hop; 0 = free |
| θ[n], n = 0 … 64 | tab[n] | the phase offset of harmonic n |
| Φ | 0 | the fundamental's phase at the end of the previous hop |

**Lock test.** LOCK(f, F, T) for frequencies f, F in Hz and a tolerance T in grid steps: if f ≤ 0 or F ≤ 0, it is 0. Otherwise let n = round(f / F); it is 0 if n < 1 or n > 64, and otherwise n if |72·log2(f / (n·F))| ≤ T + 10^−6, else 0.

**Hop h** (h = 0 … H − 1) adds 160 samples y[160h + j], j = 0 … 159, from row R0 = row h and row R1 = row h + 1:

```
Fa = R0.f0;  Fb = R1.f0
voiced = (Fa > 0 and Fb > 0 and |ln(Fb / Fa)| < 0.058)
if Fa > 0 and not voiced: Fb = Fa
ψ[j] = Σ_{i=0..j} ω0·(Fa + (Fb − Fa)·i/160)          for j = 0 … 159
φ[j] = Φ + ψ[j]                                      -- fundamental phase at sample j

for s = 0 … K−1, in ascending order:
    as = R0.a[s];  ae = R1.a[s];  fs = R0.f[s];  fe = R1.f[s]
    if as = 0 and ae = 0:  Lk[s] = 0;  next slot              -- p[s] is kept
    switch = (R1.born[s] = 1 and as > 0)
    if switch:  anew = ae;  fnew = fe;  ae = 0;  fe = fs     -- the main partial fades out
    if as = 0:  fs = fe
    if ae = 0:  fe = fs

    -- main partial
    held = Lk[s];  n = 0
    if voiced:
        if held ≠ 0 and LOCK(fs, Fa, 3) = held:  n = held     -- stays locked
        else:                                    n = LOCK(fs, Fa, 1.5)
    if n ≠ 0 and ae > 0 and LOCK(fe, Fb, 3) ≠ n:  n = 0        -- end-of-hop check
    if n ≠ 0 and n ≠ held and as > 0:  θ[n] = p[s] − n·Φ       -- entering: adopt own phase
    for j = 0 … 159:
        amp = as·(1 − j/160) + ae·j/160
        if n ≠ 0:  y[160h + j] += amp·cos(n·φ[j] + θ[n])
        else:      y[160h + j] += amp·cos(p[s] + Σ_{i=0..j} ω0·(fs + (fe − fs)·i/160))
    p[s] = n·φ[159] + θ[n]                              if n ≠ 0
           p[s] + Σ_{i=0..159} ω0·(fs + (fe − fs)·i/160) otherwise
    Lk[s] = n

    -- new partial (slot switch only)
    if switch:
        m  = LOCK(fnew, Fb, 1.5) if voiced, else 0
        pb = tab[s] + 0.37·(h + 1)
        for j = 0 … 159:
            amp = anew·j/160
            if m ≠ 0:  y[160h + j] += amp·cos(m·φ[j] + θ[m])
            else:      y[160h + j] += amp·cos(pb + (j + 1)·ω0·fnew)
        p[s]  = m·φ[159] + θ[m]  if m ≠ 0,  else pb + 160·ω0·fnew
        Lk[s] = m

Φ = Φ + ψ[159]
```

In words:

- **Free partials.** Amplitude and frequency move linearly across the hop. The phase accumulates inclusively: the first sample of a hop is already advanced by one increment.
- **Locking.** In a voiced hop, a partial within 1.5 grid steps of harmonic n = round(fs / Fa) of the fundamental locks to it: it is rendered at exactly n times the fundamental's phase, plus θ[n]. A partial locked in the previous hop stays locked to the same harmonic while it is within 3 steps; otherwise it may lock to another harmonic under the 1.5-step rule or become free. In every case the lock is dropped if at the end of the hop (with ae > 0) the partial is not within 3 steps of the same harmonic of Fb. Precisely: it locks if |x| ≤ 1.5 + 10^−6, stays locked if |x| ≤ 3 + 10^−6, and releases if |x| > 3 + 10^−6 at the start or at the end of the hop. Harmonic numbers above 64 never lock.
- **Entering a lock.** A sounding partial (as > 0) that enters harmonic n sets θ[n] so that its phase continues without a jump. A partial fading in from silence (as = 0) or a new partial in a switched slot does not change θ[n]: it inherits the phase offset of harmonic n, so the waveform shape survives deaths and re-births. θ is shared by all slots and is updated immediately, so a slot processed later in the same hop sees the new value.
- **New partials.** A track that starts in a silent slot is the main partial of that slot and continues from the slot's stored phase p[s]. A new track that takes over a sounding slot (switch) starts free at tab[s] + 0.37·(h + 1), which differs between slots and hops so that simultaneous births do not start in phase.
- **The fundamental's phase Φ** advances in every hop, voiced or not: with the ramp Fa → Fb in a voiced hop, at constant Fa when Fa > 0 and the hop is not voiced, and with the ramp 0 → Fb when Fa = 0.

The sum of all slots' contributions is the oscillator signal y[n].

Phases are defined modulo 2π. The reference decoder reduces p[s], θ[n] and Φ with the truncated remainder (the C function `fmod`, 2π) whenever it stores them; this changes them only by multiples of 2π.

### 6.6 Noise synthesis


#### 6.6.1 Pseudo-random generator

The noise uses one MT19937 generator for the whole stream, seeded with 20260829 at the start of the stream and never reseeded. The generator, its uniform values and its Gaussian values are defined as follows (all integer operations on unsigned 32-bit values):

```
seed(x):  mt[0] = x
          for i = 1 … 623: mt[i] = (1812433253·(mt[i−1] XOR (mt[i−1] >> 30)) + i) mod 2^32
          idx = 624;  cache = empty

next32(): if idx ≥ 624:
              for i = 0 … 623 (in place, in this order):
                  y = (mt[i] AND 0x80000000) OR (mt[(i + 1) mod 624] AND 0x7FFFFFFF)
                  mt[i] = mt[(i + 397) mod 624] XOR (y >> 1) XOR (0x9908B0DF if y is odd, else 0)
              idx = 0
          y = mt[idx];  idx = idx + 1
          y = y XOR (y >> 11)
          y = y XOR ((y · 2^7  mod 2^32) AND 0x9D2C5680)
          y = y XOR ((y · 2^15 mod 2^32) AND 0xEFC60000)
          y = y XOR (y >> 18)
          return y

uniform(): a = next32() >> 5;  b = next32() >> 6
           return (a·67108864 + b) / 9007199254740992        -- in [0, 1), exact in double

gauss():  if cache is not empty: return cache and make it empty
          repeat:
              x1 = 2·uniform() − 1;  x2 = 2·uniform() − 1;  r = x1² + x2²
          until 0 < r < 1
          k = sqrt(−2·ln(r) / r)
          cache = k·x1
          return k·x2
```

This is the standard MT19937 with `init_genrand` seeding, a 53-bit uniform double and the polar (Marsaglia) method that returns the second value of each pair on the next call.

#### 6.6.2 One noise window

There is one noise window per hop row: w = 0 … H. Window w draws exactly 512 Gaussian values g_0 … g_511 from the generator (in order; because 512 is even, no cached value crosses a window boundary) and uses the noise row Λ_w (§6.3).

1. **Window:** v[i] = 0.5 − 0.5·cos(2π·i / 512), i = 0 … 511 (periodic Hann). x[i] = g_i·v[i].
2. **Transform:** X[k] = Σ_{i=0..511} x[i]·e^(−2π√−1·i·k/512), k = 0 … 256.
3. **Band envelope.** Band centres (Hz): C_0 = 75; C_b = sqrt(e_b·e_{b+1}) for b = 1 … 10, where e_b, e_{b+1} are the band's edges (§5.1):

   | b | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 |
   |---|---|---|---|---|---|---|---|---|---|---|---|
   | C_b (Hz) | 75 | 212.13 | 387.30 | 632.46 | 979.80 | 1469.69 | 2163.33 | 2973.21 | 3778.89 | 4673.33 | 6449.81 |

   (C_1 … C_10 are exact square roots; the two decimals are for reading only.) For the bin frequency ν_k = 31.25·k Hz, the log-power gain Γ_k is
   - Λ_w[0] if ν_k ≤ C_0 (flat below the first centre);
   - Λ_w[b]·(1 − λ) + Λ_w[b+1]·λ with λ = (ν_k − C_b) / (C_{b+1} − C_b), for the b with C_b < ν_k ≤ C_{b+1};
   - Λ_w[10] + σ·(ν_k − C_10) if ν_k ≥ C_10, with σ = min(0, (Λ_w[10] − Λ_w[9]) / (C_10 − C_9)): the slope of the top two bands is extrapolated, but never rising.
4. **Shape:** Y[k] = exp(0.5·Γ_k)·X[k].
5. **Inverse transform:** z[i] = (1/512)·Σ_{k=0..511} Y[k]·e^(+2π√−1·i·k/512), i = 0 … 511, with Y[512 − k] = conj(Y[k]) for k = 1 … 255 (the result is real; the imaginary parts of Y[0] and Y[256] are zero).
6. **Second window:** z'[i] = z[i]·v[i].

#### 6.6.3 Overlap-add and alignment

The windows are overlap-added at hop spacing: OLA[160·w + i] += z'[i] for every window w = 0 … H and i = 0 … 511, starting from OLA = 0. The noise signal is

N[n] = OLA[n + 256] · 30.483884367790157 / 1.5, for n = 0 … 160·H − 1.

So window w is centred on output sample 160·w, the position of its row. The first 256 OLA positions (the first half of window 0) precede the output and are discarded; near the end, the windows are cut at the last sample, and there are no windows after w = H.

### 6.7 Output stage

With gain = 10^(−gain_q / 40) (gain_q in 0.5 dB steps):

1. x[n] = y[n] + N[n].
2. Fade-in: x[n] = x[n]·n / 160 for n = 0 … 159. No other fade is applied.
3. out[n] = limit(gain·x[n]), where limit(u) = u if |u| ≤ 0.8, else sign(u)·(0.8 + 0.2·tanh((|u| − 0.8) / 0.2)).

Full scale is ±1, and in exact arithmetic the output lies in (−1, 1). The reference decoder delivers it as IEEE 754 single-precision values (rounded to nearest); after this conversion the samples lie in [−1, 1]: a value close to ±1 can round to ±1.0.

### 6.8 Seeking and playback options

- **Seeking.** The synthesis state at any hop is a function of the stream and the hop index, so a decoder can seek without rendering the skipped audio. The noise generator consumes exactly 512 Gaussians per hop (window), so its state at window w can be reached by drawing and discarding 512·w values (the reference decoder also stores generator checkpoints every 512 windows). The oscillator state is replayed hop by hop without rendering; for a free partial the phase advance of a hop has the closed form ω0·(160·fs + 79.5·(fe − fs)). The phase table, θ and the lock decisions are replayed exactly. The fade-in applies only to a decode from the start. The reference decoder's output after a seek is within 10^−4 of a straight decode.
- **Streaming.** The reference decoder entropy-decodes the whole body when it opens a stream, but the format does not require it. The body is one symbol sequence in frame order, and a frame's parameters are final a few frames after its own symbols: a held frame is filled by the next frame, and the noise of a frame between two updates by the next update, at most 3 frames later (§5.7). Block i (hops 2i and 2i + 1) needs the rows up to 2i + 2 for its oscillators and the noise windows up to 2i + 3, the last that overlaps it, so its parameters reach frame i + 2. A decoder can therefore read the body as it arrives and render block i once it has decoded frame i + 5, about 100 ms ahead. It keeps a few frames of parameters and its state: the model bank (about 4000 counts), the re-birth ring and the synthesis state, a few tens of kilobytes in all instead of nframes·(5·K + 22) bytes. It cannot seek without parsing the body up to the target, because the models adapt from the start. Such a decoder suits devices with little memory, such as microcontrollers, and playback that starts while a file is still arriving over a link not much faster than its rate, such as a slow radio link. The encoder cannot stream: it needs the whole recording (§7.1).
- **Noise gain.** The reference decoder offers a playback preference that scales the noise signal N before the output stage (for example to listen to the partials alone). It is not part of the format; the reference output defined here uses gain 1.

### 6.9 Output conformance

A conforming decoder first reconstructs the parameters exactly (§5.10). Its output is then held to the reference rendering of the same version: a minor or patch version that changes the decoder changes the reference rendering (§4.1).

**Output conformance.** For every conforming stream the decoder's output MUST have exactly 320·(nframes − 1) samples. Each sample is compared with the reference rendering, the output of the reference decoder, which evaluates §6 in IEEE 754 double precision; the tolerance is 2^−13 (about 1.22·10^−4) of full scale, about half a least significant bit at 14-bit resolution.

- For the test vectors that accompany the reference implementation, a decoder MUST reproduce the parameters exactly and every sample MUST lie within the tolerance. The vectors are in `libfkc/tests/vectors/`: conforming streams, a manifest with each stream's header fields, length and a digest of its integer parameters, and the reference output of each stream as a 16-bit WAV file; their `README.md` defines the digest and the comparison rule, which adds half a step of the 16-bit storage to the tolerance.
- For any other conforming stream, every sample SHOULD lie within the tolerance.

The tolerance exists because synthesis uses transcendental functions (exp, log, pow, cos, sqrt, tanh) whose last-bit rounding differs between math libraries; phases are accumulated in double precision and reduced modulo 2π after every hop, so such differences stay at rounding level instead of growing with the stream length. The requirement for arbitrary streams is a SHOULD because the threshold decisions of §6 (sieve refinement, f0 glide, lock tests, limiter) are taken on computed real values: the tie margin of §6.4 covers the common exact ties, but a value that lies within rounding error of its threshold can still be decided differently, and the outputs then differ by more than the tolerance. The test vectors contain no such case: the reference decoder takes the same decisions on them with and without compiler optimisation and with fused multiply-add contraction, and its outputs then agree to within 10^−8.

---

## 7. Encoder

The encoder turns a recording into a stream. Any encoder that writes conforming streams (§5.10) is an fkc encoder; this part describes the reference encoder, whose choices decide what the format is used to describe and so shape the sound as much as the decoder does. A change to it is a minor version, or a patch version for a single small rule (§4.1). Δ denotes the analysis bin spacing, 7.8125 Hz. Rounding is round half to even (§4.2) unless stated otherwise.

### 7.1 Overview

```
16 kHz WAV, mono or stereo
  -> stereo downmix, 30 Hz zero-phase high-pass                 7.2
  -> boost-only level normalisation (header gain_q)             7.2
  -> onset detection, window switching                          7.4
  -> analysis: spectrum per frame, peak candidates, floors      7.3
  -> candidate scores; the comb (pitch track of the main voice) 7.5
  -> de-chirped analysis along the comb; scores and comb again  7.6
  -> linking into proto-tracks; cuts at onsets                  7.7
  -> rate control: for each probe depth D                       7.12
       whole-track selection into K slots                       7.8
       noise bands: mask, ceiling, band cap                     7.9
       noise smoothing, offsets, quantisation                   7.9
       the tracks the tilt makes inaudible refused; selection
         and noise bands again without them                     7.8, 7.9
       amplitude median, high-frequency tilt, quantisation      7.8, 7.10
       bitstream writing, with the noise update planning and    7.10, 7.11
       the frequency trajectory choice
  -> the probe closest to the target rate is the output
```

Everything up to the proto-tracks depends only on the input, so it is computed once; each rate-control probe repeats only the selection and what follows it.

Frame t of the stream describes the input around sample 320·t. For n input samples the encoder writes nframes = ⌈(⌊n / 160⌋ + 1) / 2⌉ frames, so the stream decodes to 320·⌊n / 320⌋ samples: the last n mod 320 samples (less than 20 ms) are not represented. The header carries K, the slot cap (8 per kbit/s of the target unless the caller sets another value, §7.8), slow_age (§7.11) and gain_q (§7.2).

### 7.2 Front end

The encoder takes mono 16 kHz samples, a target rate of 1000 … 8000 bit/s and a slot cap K of 1 … 80 (by default round(8 · rate / 1000): 8 per kbit/s of the target, 16 at 2000 bit/s). It rejects inputs shorter than 640 samples (they would decode to at most one 320-sample block), longer than 320·2^22 − 1 samples (the stream would exceed the frame-count limit) and inputs with a non-finite sample. The command-line tool reads WAV, FLAC and MP3 files of any sample rate and channel count; it downmixes stereo with the library's stereo downmix and averages more channels, and resamples other rates to 16 000 Hz (a Kaiser-windowed sinc that passes up to 7.2 kHz and stops from 8 kHz, ≥ 100 dB down). That conversion is the tool's, not the encoder's: 16 kHz input reaches the encoder unchanged. The high-pass and the level normalisation below are part of the encoder and work on a copy of the input.

**Stereo downmix.** Over the whole file, the channel correlation is ρ = mean(L·R) / sqrt((mean(L²) + 10^−12)·(mean(R²) + 10^−12)). If ρ > 0.5 the mono signal is (L + R) / 2. Otherwise it is (L + R) / √2 when ρ ≥ 0 and (L − R) / √2 when ρ < 0. Plain averaging would cancel decorrelated or anti-phase content.

**High-pass.** A second-order Butterworth high-pass at 30 Hz is applied forward and then backward (zero phase), with an odd-symmetric extension of 9 samples at each end and steady-state initial conditions. Recordings carry DC and rumble that would otherwise take bits and distort the level decisions.

**Level normalisation.** From the RMS level and the peak level of the whole high-passed signal (dBFS), the boost is gain_dB = max(0, min(−20 − RMS, −1 − peak)): quiet sources are lifted toward −20 dBFS RMS, never so far that the peak exceeds −1 dBFS, and loud sources are left alone. gain_q = clip(round(2·gain_dB), 0, 127) is written to the header and the signal is multiplied by 10^(gain_q / 40). Everything after this step sees the boosted signal; the decoder divides the gain out (§6.7). Without the boost, quiet material falls below the −66 dB amplitude floor of the format.

### 7.3 Analysis

| constant | value |
|---|---|
| analysis window | periodic Hann, 1024 samples (64 ms), centred on sample 320·t; samples outside the input count as 0 |
| transform | 2048-point DFT (zero-padded), Δ = 7.8125 Hz |
| peak search range | bins 8 … 766 (62.5 … 5984 Hz) |
| peak threshold | 50 dB below the frame's largest bin magnitude (all 1025 bins) |
| candidates per frame | at most 160, largest magnitude first (ties: lower bin) |
| amplitude floor for peaks | 10^(−67.5/20) (−67.5 dB) |
| floor region | ±300 Hz around the peak, without the central ±40 Hz |
| floor quantile | 0.35 |

For each frame:

1. **Spectrum.** With W the window sum (512 for the 64 ms window), the power row is P[k] = (2·|X[k]| / W)² / 2, so a sinusoid of amplitude a reads a²/2 at its peak bin.
2. **Peaks.** Bins k with |X[k]| > |X[k−1]|, |X[k]| ≥ |X[k+1]| and |X[k]| above the threshold.
3. **Interpolation (QIFFT).** With α, β, γ the natural logarithms of |X| at bins k − 1, k, k + 1: p = ½·(α − γ) / (α − 2β + γ), clipped to ±½; frequency (k + p)·Δ; amplitude exp(β − ¼·(α − γ)·p)·2 / W.
4. **Sub-floor peaks are dropped.** A peak below 10^(−67.5/20) would round below amplitude index −22 and be clipped up to −66 dB, turning near-silence into audible partials.
5. **Local floor.** The 0.35 quantile (linear interpolation between order statistics) of P over the bins ⌊(f − 300)/Δ⌋ … ⌊(f + 300)/Δ⌋ − 1, without the bins ⌊(f − 40)/Δ⌋ … ⌊(f + 40)/Δ⌋ − 1 (within the spectrum). For a voice at 100–250 Hz the ±300 Hz region contains neighbouring harmonics whose skirts inflate a median; the lower quantile sits closer to the true floor between the harmonics, so low and faint harmonics still pass the SNR tests.

None of this depends on the depth D, so it is computed once (in parallel over frames) and every rate-control probe reuses it.

### 7.4 Onsets and window switching

| constant | value |
|---|---|
| level envelope | 80-sample (5 ms) blocks, e_b = 10·log10(mean square + 10^−10) dB |
| rise | more than 6 dB within 4 blocks (20 ms) |
| relevance | e_b above the file's loudest block − 30 dB |
| spacing | more than 10 blocks (50 ms) after the previous onset |
| shortest switched window | 384 samples (24 ms) |

**Detector.** An onset is detected at block b when e_b − e_{b−4} > 6 dB and the relevance and spacing conditions hold. It is placed at the first block a in b − 3 … b where e_a − e_{b−4} ≥ max(3 dB, half the rise), at sample 80·a.

**Window switching.** For frame t with centre c = 320·t, let o be the onset nearest to c. If |o − c| < 512 (the onset lies inside the regular window), the frame is analysed with a periodic Hann of L = clip(2·|o − c|, 384, 1024) samples (made even) on the frame's own side of the onset: for o ≤ c the window starts at max(o, c − L/2), for o > c it ends at min(o, c + L/2). The frames next to an attack then describe only the signal before it or only the signal after it, which keeps attacks sharp and reduces pre-echo. Amplitudes use the short window's sum (L/2), and its power row is scaled by L / 1024 so that noise densities and floors match the regular window. A frame whose window differs from the regular, centred one is **switched**; the de-chirped analysis (§7.6) leaves switched frames alone. The shortest window, 24 ms, lets each note of a fast tremolo (up to about 15 notes per second, 66 ms apart) be described on its own; the price is a coarser frequency resolution in the frames next to an onset.

**Onset frames.** The onset frame of an onset o is frame t = ⌈o / 320⌉, if 1 ≤ t < nframes: the first frame whose centre lies at or after the onset. Its window always starts at the onset. The onset frames cut tracks (§7.7), stop the amplitude median (§7.8) and stop the noise smoothing (§7.9).

### 7.5 Candidate scores and the comb

**Per-candidate quantities.**

- the SNR: 10·log10((a²/2) / floor) dB, with the floor of §7.3 (at least 10^−20);
- the level score ℓ = 20·log10 a + 0.5·(clip(SNR, 0, 40) − 20) dB, so that at equal level a tonal peak ranks above a noisy one;
- the frame reference ref_t = the largest 20·log10 a of the loudest candidate over frames t − 2 … t + 2, so that one quiet frame does not lower the bar;
- the relative level r = ℓ − ref_t.

**The comb** is the pitch track of the main voice over the whole file: one fundamental g per frame, or none. Its teeth are the harmonics k·g. The encoder uses it to treat that voice's harmonics as one family: it re-analyses them where they move (§7.6), lets each follow its own harmonic through vibrato and lets each harmonic be born only once (§7.7). It exists only inside the encoder; the stream carries no fundamental, and the decoder finds its own (§6.4).

| constant | value |
|---|---|
| hypotheses | each of the 12 loudest candidates with SNR ≥ 8 dB, taken as harmonic 1 … 10; fundamentals 60 … 1300 Hz |
| teeth | k = 1 … min(20, ⌊5000 / g⌋), weight 0.9^(k−1) |
| tooth width | a frequency f is on tooth k = ⌊f/g + ½⌋ ≥ 1 if \|f − k·g\| < min(0.03·k·g, 0.2·g) |
| strength | clip(SNR − 6 dB, 0, 30 dB) |
| gap penalty | 0.5 × the strongest candidate between two teeth |
| kept hypotheses | 6 per frame, each more than 1.5 % from those kept before it |
| Viterbi costs | 0.5 dB per 1 % of pitch movement, at most 6 dB; 3 dB to enter or leave the unvoiced state; an unvoiced frame scores like a comb of salience 5 dB |

1. **Hypotheses.** In each frame, the 12 loudest candidates with SNR ≥ 8 dB each propose g = f / h for h = 1 … 10, where 60 ≤ g ≤ 1300 Hz.
2. **Salience** of a hypothesis g, over all candidates of the frame with a positive strength: P_k is the strongest strength on tooth k, and G_k the strongest strength of a candidate between teeth k − 1 and k that is on no tooth and at least 0.2 harmonic from the nearest one (it counts for tooth ⌈f/g⌉). The salience is Σ_k 0.9^(k−1)·(P_k − 0.5·G_k) / Σ_k 0.9^(k−1). The octave below the true fundamental has every other tooth empty, and a multiple of it has the skipped harmonics between its teeth, so both score lower than the true fundamental.
3. **Kept hypotheses.** In descending salience (ties: larger g first), a hypothesis is kept if it lies more than 1.5 % from every hypothesis kept so far, up to 6 per frame.
4. **Viterbi.** Over the whole file, each frame takes one of its kept hypotheses or the unvoiced state, so as to maximise the summed salience (5 dB for an unvoiced frame) minus the transition costs: 0.5 dB per 1 % of movement between consecutive hypotheses, at most 6 dB, and 3 dB to enter or leave the unvoiced state. The movement cost keeps the track on one voice through its vibrato and glides; its cap lets it jump to a new note.

Each candidate of a frame with a comb is then marked with its tooth number k (tooth width as above), or as lying between the teeth.

### 7.6 De-chirped analysis

A harmonic whose pitch moves during the 64 ms window is smeared over several bins: it reads low, sometimes as two or three peaks, at the window's mean frequency. Vibrato does this to every upper harmonic of a voice. For frames where the comb moves, the encoder analyses the frame again on a time-warped copy of the input in which the comb's pitch stands still (a fan-chirp analysis), and the sharp peaks of that spectrum replace the candidates on the teeth.

| constant | value |
|---|---|
| slope threshold | the comb moves by at least 0.1 per second (relative) |
| neighbour comb | within 8 % of the frame's comb |
| interpolation | Hann-windowed sinc, taps at offsets −7 … +8 |

For each frame t with a comb g that is not switched (§7.4):

1. **Slope.** For each neighbour frame t ± 1 whose comb g' lies within 8 % of g, its log ratio ln(g / g') (before) or ln(g' / g) (after). The slope α is their mean (or the one available) divided by 0.02 s, a relative pitch change per second. Without a neighbour, or with |α| < 0.1, the frame keeps its candidates.
2. **Warp.** With a = α / 16000 and the frame's centre c = 320·t, window sample i (n = i − 512) is read from the input at c + p, where p = (sqrt(1 + 2·a·n) − 1) / a solves p + a·p²/2 = n: in the warped time the comb's pitch is constant at its value in the frame's centre. A sample at a fractional position i0 + φ (i0 integer, 0 ≤ φ < 1) is Σ_{j=−7..8} x[i0 + j]·sinc(j − φ)·(½ + ½·cos(π·(j − φ) / 8)), with samples outside the input counted as 0. The warped frame is weighted with the 64 ms Hann window and transformed as in §7.3.
3. **Teeth.** The peaks of the warped spectrum (§7.3: threshold relative to its own largest bin, the same search range), with their QIFFT frequencies and amplitudes, are visited in descending magnitude. A peak is accepted when its amplitude is at least the floor of §7.3, it lies on a tooth k of g (1 ≤ k ≤ 255, tooth width of §7.5) and no stronger peak has taken tooth k. Its local floor is the §7.3 quantile of the warped power row.
4. **Merge.** If any peak was accepted, the frame's own candidates on the teeth that received one are dropped and the accepted peaks are added; the list is sorted by descending amplitude (ties: the de-chirped peak first) and cut to 160. Everything that does not move with the comb is smeared by the warp, so the frame's other candidates stay as they were. The power rows are not changed: the noise measurement (§7.9) uses the regular analysis.

Switched frames are skipped because re-analysing them with the 64 ms window would undo the window switching. After this step the scores and the comb (§7.5) are computed again on the new candidates; everything that follows uses them.

### 7.7 Linking into proto-tracks

The linker follows the candidates from frame to frame into tracks. It runs once per file, with 80 slots and at a depth of 70 dB, which in practice sets no level bar: it forms every track the candidates allow, the **proto-tracks**. The rate then decides among whole proto-tracks (§7.8).

| rule | value |
|---|---|
| birth | unclaimed, SNR ≥ 8 dB, r ≥ −70 dB; at most one per tooth of the comb |
| continuation | unclaimed, SNR ≥ 6 dB; within the link tolerance, or on the track's own tooth |
| link tolerance | relative frequency deviation below 3 % (about half a semitone) |
| common pitch shift | votes from candidates within 6 %; at least 3 votes |
| continuation pick | maximise r − 3 dB per 1 % of deviation |
| following a tooth | while the comb moves less than 8 % per frame |
| slots | 80 |
| cut at an onset | a rise of 3 dB or more; both pieces at least 2 frames |

**Procedure**, strictly in frame order; within frame t:

1. **Common pitch shift σ.** Every track active in frame t − 1 votes with ln(f_c / f_prev), where f_c is the candidate of frame t nearest to its frequency f_prev, if that candidate lies within 6 %; the vote's weight is the track's previous amplitude. σ is the weighted median (the smallest vote at which the cumulative weight reaches half the total), or 0 with fewer than 3 votes. Vibrato and glides move every harmonic of a source by the same log ratio, often by more than the 3 % tolerance per 20 ms.
2. **Continuations**, tracks of frame t − 1 in descending previous amplitude (ties: lower slot).
   - **On a tooth.** A track whose last candidate lay on tooth k of a comb g_prev follows its tooth if frame t has a comb g within 8 % of g_prev (the same note). It considers only the candidates of frame t on tooth k, however far the tooth moved, with the deviation d = |f / (f_prev·g / g_prev) − 1| from where the comb moved it. If another track of this frame has already taken tooth k, the track ends.
   - **Otherwise** it considers the candidates with d = min(|f / f_prev − 1|, |f / (f_prev·e^σ) − 1|) below 3 %. The tolerance is tight enough to stop jumps between neighbouring harmonics.
   - Among these candidates, claimed ones are skipped and those with SNR below 6 dB cannot continue the track. The track takes the one with the largest r − 300·d dB, which trades level against deviation; with none it ends. A track that takes a candidate on tooth k claims that tooth for this frame.

   Continuations have no level bar, only the SNR test: a track that sinks into the noise ends instead of running on through noise peaks. Following the tooth keeps each harmonic of the main voice on its own track through vibrato wider than the link tolerance, and the tooth claim stops two tracks from sharing one harmonic.
3. **Births.** The unclaimed candidates with SNR ≥ 8 dB and r ≥ −70 dB are visited in candidate order (descending amplitude). A candidate on tooth k is skipped if a track of this frame holds tooth k or a louder birth candidate has already taken it. The remaining birth candidates, sorted by descending r (stable), take the free slots in ascending order; the rest are dropped. A harmonic that sweeps during the analysis window can show as two or three peaks on its tooth, and only one of them may start a track.

**Cuts at onsets.** When the linking is done, every slot is scanned in frame order. A track that is active in frames t − 1 and t, where t is an onset frame (§7.4) and not a birth, and that rises there, A[t] ≥ 10^(3/20)·A[t − 1] (3 dB or more), is **cut**: frame t becomes a birth. The cut is made only if both pieces keep at least 2 frames: the piece before it counted from the track's birth or its previous cut, the piece after it up to the next birth or the slot's next inactive frame. The pieces of one linked track form a **chain**.

A note struck again while the previous note's tail still sounds would otherwise continue the old track: its rise would be coded as deltas, clipped to ±6 steps per frame (§7.11) and, below 5000 bit/s, held every second frame, so the lower harmonics would climb to the new level over several frames while the harmonics born at the onset start at once, and a tremolo would lose its articulation. A birth codes the new level at once, and a re-birth (§7.11) costs little more than a delta.

A **proto-track** is a run of one slot from its first active frame or a birth (a cut included) to the last frame before the slot becomes inactive or carries a new birth.

### 7.8 Whole-track selection and amplitude smoothing

The encoder keeps or drops whole proto-tracks, never single frames, and the pieces of a chain together, so the rate never cuts a kept partial short or punches holes in it.

| constant | value |
|---|---|
| file reference | the 90th percentile over the frames of the level of the frame's loudest candidate |
| length bonus | 6 dB per doubling of the length, relative to 10 frames, counted up to 100 frames |
| shortest track | 2 frames |
| slots | K (default round(8 · rate / 1000)) |
| audibility margin | −6 dB against the coded noise power in one ERB |

1. **Cell level.** Each frame of a proto-track has the level λ = 20·log10 a − L_ref + 0.5·(clip(SNR, 0, 40) − 20) dB of the candidate it took, where L_ref is the file reference: the level 20·log10 a of each frame's loudest candidate (−400 dB for a frame without candidates), sorted ascending, at index ⌊0.9·(nframes − 1)⌋.
2. **Importance** of a chain (§7.7) of len frames: the mean of λ over its frames plus 6·log2(min(len, 100) / 10) dB. Every proto-track of the chain has the chain's importance, so a depth keeps all of them or none (each still takes its own slot in step 3 and is judged on its own in step 4); an uncut proto-track is a chain of one. A chain shorter than 2 frames is refused at every depth: a one-frame partial is almost always noise, and the noise bands represent its energy more cheaply.
3. **Selection** at depth D: the proto-tracks with importance ≥ −D, in descending importance (ties: in the order of the proto-tracks by proto slot and then by time). Each takes the lowest of the K slots that is free in every frame of its life; a track that finds none is dropped. Its first frame is a birth.
4. **Tracks the tilt makes inaudible.** The noise bands are measured for this selection and turned into noise targets (§7.9). Then every proto-track with importance ≥ −D is judged frame by frame, at its amplitude a after the high-frequency tilt (a = the proto-track's amplitude × g(f), §7.10, f its frequency). It is audible in frame t if 1.5·a² ≥ 10^(−6/10)·exp(QN·3·ln 10 / 10)·ERB(f) / Δ, where QN is frame t's noise target of the band that contains f (the band b with e_b ≤ f < e_{b+1}; the bottom band below 150 Hz, the top band from 5200 Hz) and ERB(f) = 24.7·(4.37·f / 1000 + 1) Hz. Both sides are powers in the units of P (§7.9): the partial's, and that of the coded noise within one equivalent rectangular bandwidth around it. A track that is audible in no frame of its life is refused. If any track was refused, step 3 runs again without the refused tracks, and the noise measurement (§7.9) starts afresh with the new selection.

A tone in noise is heard from about 4 dB under the noise power within its critical band, so a partial 6 dB under it is masked by the noise layer: its bits and its slot go to tracks that can be heard.

The length bonus favours long tracks because they are cheap per frame and a fresh birth is expensive (§7.14), and because the ear notices a partial that flickers on and off far more than a weak one that is missing. The slot cap K limits how many partials sound at once. By default it is 8 per kbit/s of the target, rounded: 12 at 1.5 kbit/s, 16 at 2, 24 at 3 and 32 at 4. A higher rate needs more slots to spend its bits; at a lower rate fewer slots keep its few bits on the strongest partials. At 2 kbit/s the cap binds in about 4 % of frames, mostly in dense ensembles. A higher cap lets dense passages keep more partials, which raises the importance a track needs everywhere else; at 16 that costs sparse passages only weak partials, about as much as a 2 % lower rate would. With the high-frequency tilt (§7.10), the extra slots do not make a voice sound robotic.

**Amplitude smoothing**, after the noise measurement (§7.9): the amplitude of every active frame t of a slot becomes the median of the active frames of that slot among t − 1, t, t + 1 (the mean of the two values if only two are active, unchanged if alone). The window stops at births and onset frames (§7.4): a frame that is a birth or an onset frame keeps its own amplitude, and if frame t + 1 is one, frame t + 1 is left out of frame t's window. Frequencies are not smoothed. Smoothing exists to save delta bits; stopping it keeps the level of an attack as measured, and keeps the dip between two notes of a tremolo. The noise bands use the activity before smoothing, so smoothing cannot move the noise mask.

### 7.9 Noise measurement and level policy

| constant | value |
|---|---|
| partial mask | ±40 Hz around every active partial |
| band bins | ⌊e_b / Δ⌋ … ⌊e_{b+1} / Δ⌋ − 1 (13, 19, 26, 38, 51, 77, 102, 103, 102, 128, 359 bins) |
| frame input power | Σ P[k] over bins 6 … 1023 |
| ceiling | 12 dB below the file's 90th-percentile frame input power |
| compensation | at most +6 dB on the frame's partials |
| band cap | 0 dB relative to the partials' power, spread at 12 dB per octave |
| cap ramp | partials' share of the frame input power 10 % → 30 % |
| policy bands | the 7 bands below 2600 Hz |
| offset | −4 dB below 2600 Hz, −2 dB from 2600 Hz |
| smoothing | mean over 3 frames of the natural-log level, not across an onset |

The power of a partial of amplitude a is taken as 1.5·a², its sum over the Hann main lobe in the units of P. The partials enter at their level before the high-frequency tilt (§7.10). For each frame, with the tracks the selection kept:

1. **Mask.** The bins ⌊(f − 40)/Δ⌋ … ⌊(f + 40)/Δ⌋ around every active partial of the frame are excluded: the noise envelope describes what lies between the partials.
2. **Band level** λ_b = ln(mean P over the band's unmasked bins + 10^−12). A band that is completely masked gets ln(10^−12), which quantises to the floor −34.
3. **File-level ceiling.** C = P90·10^(−12/10), where P90 is the frame input power at index ⌊0.9·(nframes − 1)⌋ of the frames sorted in ascending order. A frame's coded noise power is N = 10^(−4/10)·Σ_b n_b·exp(λ_b), with n_b the band's bin count. If N > C, the bands below 2600 Hz are all lowered by the factor C / N; the bands from 2600 Hz up keep their level (so the frame stays above C by the share of those bands). The removed power R (the lowered bands' coded power times 1 − C/N) goes to the frame's partials as one common amplitude gain sqrt(min(4, (P_p + R) / P_p)), with P_p the partials' total power. At low rates many partials are not kept and their energy lands in the noise bands, so a sung phrase can turn into loud hiss; a ceiling relative to the whole file catches exactly those frames and leaves the noise colour elsewhere alone. The compensation keeps capped passages at their loudness.
4. **Band cap** (bands below 2600 Hz). P_j is the power of the frame's partials in band j, after the compensation. The reference of band b is R_b = max_j P_j·10^(−12·|o_b − o_j| / 10), with o the log2 of the band's geometric centre (octaves). If the band's coded power exceeds R_b by x dB, the band is lowered by w·x dB, with w = clip((P_p / E − 0.1) / 0.2, 0, 1) and E the frame input power. The noise in a harmonic region is thus held to the level of the partials around it; the ramp keeps the noise of unvoiced sounds and of frames with little tonal energy. Listening preferred the cap.
5. **Smoothing, offsets, targets.** Each band's λ is averaged over frames t − 1, t, t + 1. Frame t itself takes the place of t − 1 if t is the first frame or an onset frame (§7.4), and of t + 1 if t is the last frame or t + 1 is an onset frame: an onset is an edge, so the noise of an attack does not start a frame early. The level in 3 dB steps is v = (mean + offset)·10 / (3·ln 10), with the offset −4 dB below 2600 Hz and −2 dB from 2600 Hz up. The noise target is clip(round(v), −34, 6). The measured floor overstates the audible hiss (it includes the window's leakage skirts), hence the offset. Few partials are coded above 2.6 kHz, and there the ceiling, the cap and the −4 dB offset together left the treble 4–6 dB under the original; listening found the full measured level too hissy and 2 dB under it right, which restores much of the crispness.

### 7.10 Quantisation, noise updates and frequency trajectories

**High-frequency tilt.** After the amplitude median (§7.8), the amplitude of every active partial is multiplied by g(f) = (f / 2000)^(−12 / (20·log10 2)) if its frequency f is above 2000 Hz: 12 dB per octave above 2000 Hz, so 12 dB at 4000 Hz and about 19 dB at 6000 Hz. Partials at or below 2000 Hz keep their amplitude. The noise bands keep the levels measured with the partials at full level (§7.9).

At their measured level the upper partials of a voice made it sound robotic, and more so with more slots, when nearly all its harmonics were coded. In the original, the region above about 2 kHz is a dense mass of harmonics that is partly aperiodic and keeps moving. The decoder renders a few of them as steady sines over the noise, and at the same power these stand out far more. Listening found 6 dB per octave from 1500 or 2500 Hz and 12 dB per octave from 1500 Hz all relieve it significantly, with 12 dB best. 2000 Hz keeps more of the upper partials for instruments, whose timbre loses a little richness; for voices the gain far outweighs that. A made-up drift of the partials' phases in the decoder did not help at all. Measured on the encoder's power, the partials up there were not louder than the original.

**Quantisation.** Frequency index round(72·log2(max(f, 0.001) / 50)) clipped to 0 … 504; amplitude index round(20·log10(max(a, 10^−9)) / 3) clipped to −22 … 0, after the tilt; noise targets as in §7.9.

**Noise updates.** The noise targets are sent as they are; the encoder chooses only which frames update them. Frame 0 is an update. After an update at frame t that leaves the decoder at the values A[b], the next update is at t + g, where g is the largest gap 2 … 4 (with t + g ≤ nframes − 1) for which, with Z[b] = A[b] + clip(target_{t+g}[b] − A[b], −10, 10), the decoder's back-fill (§5.7) reproduces every band's target in every frame between within 1 step; g grows while this holds and stops at the first failure; otherwise g = 1. The last frame is therefore always an update. The flags of §5.7 follow this plan, and each update sends the targets, as far as the ±10 delta limit reaches.

**Frequency trajectories.** Amplitudes are sent as rounded; frequencies are chosen. The bitstream is written four times:

- pass 0 sends the rounded values and records, for every track, which frames carry a delta (single- or two-frame), which are held, and the state of the delta models at each coded frame (for each class of the track's own previous delta, with the cross-track context as in that pass);
- each of the next three passes chooses, per track, by a Viterbi search over its coded frames, a value z among round(v) − 2 … round(v) + 2 (within 0 … 504), with v = 72·log2(f / 50) the unrounded frequency in steps, and then writes the stream again; the third choice is the output.

The bounds and the cost:

- a value other than round(v) must lie within λ = max(1.5, |z0 − v|) of v, where z0 is pass 0's decoded value in that frame; the held frame before a two-frame update must decode (as the midpoint, §5.7) within its own λ, and a held frame at the end of a track, which keeps the last value, is heavily penalised if it leaves its λ;
- the deltas stay within the alphabet; birth values stay as they are;
- the cost is the delta's bits under the previous pass's model state plus (z − v)², and for a held frame before a two-frame update also the squared error of its midpoint.

Every decoded frequency, coded or held, therefore stays within max(1.5 steps, the plain rounding's own error) of the unquantised frequency (1.5 steps is a quarter of a semitone). About a fifth of the non-zero frequency deltas of plain rounding are rounding flips that carry no movement; the search removes most of them.

### 7.11 Bitstream writing choices

- **Header.** K = the slot cap. slow_age = 1 for targets below 5000 bit/s, so mature tracks are updated every second frame, and 255 from 5000 bit/s, where every-frame deltas are affordable.
- **Slots.** The encoder replays the decoder (§5) exactly: same models, ring, holds, midpoints and back-fill. Continuing tracks keep their stream slot; births go where §5.7 puts them, so the selection's own slot numbers never matter. After writing, the encoder's parameters are replaced by the decoder's reconstruction.
- **Birth order.** The births of a frame are sent in ascending frequency index (ties: the selection's slot order), so later fresh births code small upward semitone offsets.
- **Re-birth matching.** A birth is sent as a re-birth of the most recent ring entry within ±2 frequency steps and ±6 amplitude steps of its target. It then takes the entry's frequency (up to 2 steps, a third of a semitone, off) and its exact amplitude. Otherwise it is a fresh birth with semitone min(87, ⌊q / 6⌋) and fine step q − 6·semitone (at most 5).
- **Delta clipping.** Every delta is clipped to its alphabet (±8 and ±6 per frame, ±16 and ±12 in two-frame updates, ±10 for noise). A track that moves faster lags and catches up over the following frames instead of ending and being born again, which would cost far more. In a two-frame update the held frame's own target is not sent; it gets the decoder's midpoint.

### 7.12 Rate control

| constant | value |
|---|---|
| depth bracket | −40 … 90 dB |
| first probe | D = 20 dB |
| tolerance | 0.5 % of the target |
| probes | at most 24 |

Each probe runs §7.8–§7.11 completely at one depth D for the whole file. Its rate is 8 × (length of the stream in bytes, including the 11-byte header) / (input duration in seconds). The probe closest to the target is kept. The search stops when a probe lies within 0.5 % of the target; otherwise the bracket's upper end moves to D if the rate is too high and its lower end otherwise, the next probe is the middle of the bracket, and the search also stops when the bracket is narrower than 0.001 dB or after 24 probes.

A larger D keeps more tracks, so the rate grows with D. At the bottom of the bracket hardly any track is important enough and the stream is little more than the noise layer; at the top nearly every proto-track of at least 2 frames qualifies and the slot cap is the limit. Because one D holds for the whole file, the local rate follows the content: dense passages take more bits than sparse ones. A file that cannot spend the target under its slot cap lands below it; the closest probe is then used.

### 7.13 Complexity, threads and determinism

The analysis and the per-frame noise measurement run in parallel over frames. The comb, the de-chirped analysis, the linking, the selection and the bitstream writing run serially. A probe writes the bitstream four times (§7.10), and rate control runs up to 24 probes. At 2 kbit/s the reference encoder runs about 30 to 45 times faster than real time on a desktop CPU; the serial parts dominate, so the thread count changes little. It analyses the whole input before it writes anything and needs about 50 MB of memory per minute of input at 2 kbit/s (a little more at higher rates, whose slot cap is larger), whatever the thread count. The output is a function of the input, the target rate and the slot cap only: it does not depend on the number of threads.

### 7.14 Where the bits go

Measured with the reference encoder on ten test recordings (36 minutes in total), summed over the files, with the default slot caps: 8 at 1000 bit/s, 16 at 2000 and 32 at 4000. The shares are of the range-coded body.

| | 1000 bit/s | 2000 bit/s | 4000 bit/s |
|---|---|---|---|
| track deltas (Δf and Δa, single-frame and two-frame) | 35 % | 45 % | 43 % |
| noise bands (update flags and deltas) | 48 % | 27 % | 18 % |
| births (count, re-birth or fresh, frequency, amplitude) | 12 % | 20 % | 28 % |
| alive flags | 5 % | 8 % | 10 % |
| mean rate reached (bit/s) | 1000 | 2000 | 3949 |
| mean length of a track (frames) | 20.1 | 14.8 | 9.6 |

At 2000 bit/s a frame has 40 bits. On average it holds about 9 sounding tracks and spends:

| symbols | per frame | bits each |
|---|---|---|
| alive flags | 9.3 | 0.34 |
| two-frame Δf / Δa (one pair per track every second frame) | 4.0 pairs | 1.6 / 2.4 |
| single-frame Δf / Δa (the first update after a birth) | 0.3 pairs | 2.6 / 2.3 |
| birth count | 1 | 1.5 |
| births | 0.63, of which 51 % re-births | 14.5 for a fresh birth, 6.0 for a re-birth |
| noise update flag | 0.9 | 0.85 |
| noise deltas (11 per update, an update every 2.5 frames on average) | 4.3 | 2.4 |

Two things follow from these numbers. Continuing a track is cheap and starting one is expensive: a fresh birth costs as much as about six frames of an existing track (2.4 bits per frame: its alive flag and half a delta pair), which is why the selection rewards long tracks (§7.8). And at the lowest rates the noise layer is as large as the tracks.

At a 4000 bit/s target the mean falls short of the target because one recording cannot spend it under the cap of 32 partials (§7.12).

---

## 8. Small rules

Every special-case rule in one place: bitstream, decoder and encoder. Most of them are the result of tuning by ear (§1.4). Each is specified in the referenced section; this table adds the reason.

| rule | side | what exactly | why | § |
|---|---|---|---|---|
| inactive sentinel | bitstream | an inactive slot has QA = −23 (one below the amplitude floor), QF = 0; "active" means QA ≥ −22 | activity needs no separate array; the sentinel dequantises to amplitude 0 | §5.1, §6.1 |
| models never reset | bitstream | all models are created before frame 0 and adapt over the whole stream | the body is one symbol sequence; resets would repeat the learning cost | §5.4 |
| halving | bitstream | after an update, if the total exceeds 8192 every count becomes ⌊(c + 1) / 2⌋ | keeps the models adaptive and the totals small enough for 32-bit range coding | §5.4 |
| alive context | bitstream | the alive flag's context is the track's age before the increment: ≤ 1, 2 … 4, ≥ 5 | a track's chance to survive the next frame depends strongly on its age | §5.5 |
| cross-track sign context | bitstream | the delta contexts include the sign of the last delta coded in the same frame for a lower slot | harmonics of one source tend to move together | §5.5 |
| first update after birth | bitstream | a single-frame update at age 2 uses separate contexts (DF1 9 … 11, DA1 6 … 8) | its previous delta is only the birth's placeholder 0 | §5.5, §5.7 |
| delta ranges | bitstream | Δf ±8, Δa ±6 per frame; ±16, ±12 in two-frame updates; Δn ±10; re-birth amplitude ±6 | small alphabets learn quickly; larger changes are a new track (frequency) or take several frames (encoder clips) | §5.5 |
| two-frame updates | bitstream | with slow_age < 255, a track older than slow_age frames is held in odd frames and sends one two-frame delta in the next even frame | stable partials cost half the delta symbols; possible because all parameters are decoded before synthesis | §5.7 |
| midpoint fill | bitstream | the held frame gets qf + ⌊Δf / 2⌋, qa + ⌊Δa / 2⌋ (floor division) | integer midpoint of the two coded values, identical in encoder and decoder | §5.7 |
| previous delta after a two-frame update | bitstream | pΔf, pΔa store ⌊Δ / 2⌋ | keeps the context on a per-frame scale | §5.6, §5.7 |
| dying after a held frame | bitstream | a track that dies in the frame after a held frame keeps the held value in the held frame | no delta arrives to fill it | §5.7 |
| slow_age 255 | bitstream | 255 disables two-frame updates: no track is held, and every surviving track sends a single-frame delta (±8, ±6) in every frame | one header value switches every-second-frame updates off for the whole stream, whatever the tracks' ages | §5.7 |
| slow_age 0 | bitstream | a track born in an odd frame uses the two-frame models for its one-frame first update | the model choice depends only on age and parity | §5.7 |
| birth order | bitstream | births fill the lowest free slots in ascending slot order; the encoder sends them in ascending frequency | slot numbers are never coded; ascending order lets later births code a small non-negative semitone offset | §5.7 |
| freed slots reused at once | bitstream | slots whose track died in step 3 are free for the births of the same frame | a new note can replace a dying one without waiting a frame | §5.7 |
| relative coarse semitone | bitstream | the first fresh birth of a frame codes its semitone absolutely (BCOARSE[0]), later ones relative to the previous fresh birth (BCOARSE[1]); re-births do not change the reference | the fresh births of a frame come in ascending frequency, so the offsets are small and cheaper to code than absolute semitones | §5.7 |
| coarse clamp | bitstream | a relative semitone is clamped: c = min(87, prev_c + y) | keeps c in 0 … 87, so the BAMP context ⌊c / 12⌋ stays in 0 … 7 | §5.7 |
| birth amplitude context | bitstream | BAMP is chosen by the birth's octave ⌊c / 12⌋ | level statistics depend strongly on frequency | §5.5 |
| birth count context | bitstream | NB is chosen by the previous frame's birth count: 0, 1, ≥ 2 | births cluster at onsets | §5.5 |
| excess births | bitstream | births beyond the free slots are ignored, no symbols read | robustness | §5.7, §5.9 |
| re-birth ring | bitstream | 16 entries, most recent at index 0; an entry lives 50 frames (1 s); deaths enter in ascending slot order | tremolo-gated and briefly masked partials come back cheaply: an index and an amplitude change instead of a fresh birth | §5.8 |
| re-birth restores frequency | bitstream | a re-birth copies the frequency index exactly and codes only an amplitude change | the encoder only refers to entries close in frequency | §5.7 |
| corrupt re-birth index | bitstream | an index beyond the ring gives a track at QF = 0, QA = −22; the RBDA symbol is still decoded | robustness; keeps the symbol sequence aligned with a conforming one as far as possible | §5.7, §5.9 |
| noise starts at the floor | bitstream | the noise state starts at −34 in every band | a start at 0 dB would need about three updates of clipped deltas to come down: a loud noise burst at every stream start | §5.6 |
| frame 0 updates the noise | bitstream | frame 0 always updates the noise, without a flag | there is no earlier value to hold | §5.7 |
| frame-0 noise contexts | bitstream | frame 0 uses N0[5·b + ncls(prevΔn)], flat-start; NP is used from frame 1 | the first update steps up from the floor with large deltas, unlike the trained statistics | §5.5 |
| signalled noise updates | bitstream | one flag per frame (context: gap 1, 2, 3) says whether all 11 bands are updated | sparse updates with interpolation code a slowly changing envelope with few symbols | §5.7 |
| forced noise update | bitstream | when 4 frames have passed since the last update, the frame updates without a flag | bounds the interpolation span; saves the flag | §5.7 |
| trained noise prior | bitstream | NP: context (band group, previous band's delta class, gap); counts start from Appendix A | on short files the learning cost of the adaptive models dominates the noise bits; a trained start removes most of it, and adaptation keeps the gain for long files | §5.5, App. A |
| integer noise back-fill | bitstream | frames between updates get A + ⌊(2(Z − A)k + g) / (2g)⌋ (round half up) | exact integers on both sides, so the encoder plans its updates against the decoder's values | §5.7 |
| noise after the last update | bitstream | frames after the last update keep its values | nothing follows to interpolate to | §5.7 |
| truncated input | bitstream | a read beyond the end of the input means the stream is truncated: only the complete frames (a prefix, §5.9) are kept, and the truncation is reported | the symbols after the cut are arbitrary; a cut file plays up to the cut instead of rendering garbage | §5.3, §5.9 |
| trailing bytes | bitstream | ignored; encoders write none | reserved | §5.2 |
| frame-count limit | bitstream | nframes ≤ 2^22 (about 23.3 h) | bounds the decoder's memory | §5.2, §5.9 |
| dequantisation clamps | decoder | QF to 0 … 504, QA to −23 … 0, QN to −34 … 6 before §6.1 and the sieve; nothing changes in a conforming stream | a corrupt stream cannot make synthesis non-finite | §5.9, §6.1 |
| decoded length | decoder | 320·(nframes − 1) samples; the last frame is only an end point | each hop interpolates between two rows | §6.2 |
| upsampling | decoder | continuing tracks interpolate linearly; deaths fade out over 2 hops at constant frequency; births fade in over 2 hops at constant frequency, starting 20 ms before their frame; a slot switch fades the old partial out in 1 hop | smooth onsets and offsets without extra parameters | §6.3, §6.5 |
| f0 glide | decoder | the fundamental glides geometrically between frames only if \|ln ratio\| < 0.058 (about one semitone); otherwise the odd row holds F0[t], or takes F0[t+1] if F0[t] = 0 | a larger jump is a new note, not a glide | §6.3 |
| sieve minimum | decoder | fewer than 3 active tracks: no fundamental | two tracks do not establish a series | §6.4 |
| sieve candidates | decoder | the 6 strongest tracks × harmonics 1 … 10, fundamental 60 … 1200 Hz (q0 19 … 330) | bounds the search to plausible fundamentals | §6.4 |
| sieve acceptance | decoder | the best series must carry ≥ 60 % of the weight; the highest candidate within 90 % of the best wins | against noise-like frames and against sub-harmonics | §6.4 |
| sieve refinement | decoder | f0 = amplitude-weighted geometric mean of f_i / n_i over the tracks within 1 step | the grid step alone (about 0.5 %) is too coarse for high harmonics | §6.4 |
| tie margin | decoder | every \|x\| ≤ T test on 72·log2(f / (n·f0)) uses T + 10^−6 | grid frequencies produce exact ties; the margin makes the decision independent of rounding | §6.4, §6.5 |
| harmonic locking | decoder | in a voiced hop (both rows have a fundamental, within the glide limit), a partial within 1.5 steps of harmonic n is rendered at n times the fundamental's phase plus θ[n] | the harmonics keep fixed phase relations instead of drifting apart | §6.5 |
| lock hysteresis | decoder | enter within 1.5 steps, stay within 3 steps of the same harmonic; end-of-hop check within 3 steps (not for a partial fading out); a slot silent in both rows forgets its lock | avoids toggling between locked and free | §6.5 |
| maximum harmonic | decoder | harmonic numbers above 64 never lock | bounds the θ table | §6.5 |
| lock phase | decoder | a sounding partial entering harmonic n sets θ[n] from its own phase; a partial fading in or a new partial inherits θ[n] | no phase jump on entry; the waveform shape survives deaths and re-births | §6.5 |
| shared θ, slot order | decoder | slots are processed in ascending order and θ updates are visible to later slots at once | defines the result when two slots use the same harmonic | §6.5 |
| fundamental phase always advances | decoder | Φ advances in every hop, also when not voiced | Φ is a function of the stream position only | §6.5 |
| birth phase | decoder | a new partial in a switched slot starts free at tab[s] + 0.37·(h + 1); a partial starting in a silent slot continues from the slot's stored phase | deterministic, but decorrelated across slots and times so that simultaneous births do not start in phase | §6.5 |
| phase table | decoder | tab = 2π × the first 80 uniform values of MT19937 seeded 12345; θ starts as tab[0 … 64] | fixed, deterministic initial phases | §6.5 |
| noise generator | decoder | MT19937 seeded 20260829, 512 Gaussians per window, polar method with cache | deterministic noise; the generator state depends only on the window index, which makes seeking cheap | §6.6.1 |
| band-0 centre | decoder | C_0 = 75 Hz (half the band's upper edge, not the geometric mean of its edges); below it the band-0 level applies unchanged | — | §6.6.2 |
| top-band extrapolation | decoder | above C_10 (6450 Hz) the slope of the top two bands continues, clamped to non-rising | a flat hold overstates the 3–8 kHz noise by about 8 dB on narrowband material | §6.6.2 |
| noise alignment | decoder | window w is centred on output sample 160·w; the first 256 OLA samples are discarded | the noise envelope is in time with the partials | §6.6.3 |
| fade-in | decoder | the first 160 output samples are multiplied by n / 160; nowhere else | click-free start: tracks of frame 0 start at full amplitude | §6.7 |
| output gain | decoder | 10^(−gain_q / 40), applied after the fade-in and before the limiter | undoes the encoder's level boost (0.5 dB steps) | §6.7 |
| soft limiter | decoder | identity up to 0.8; above it 0.8 + 0.2·tanh((\|u\| − 0.8) / 0.2) | transparent at normal levels, never exceeds full scale | §6.7 |
| stereo downmix | encoder | ρ > 0.5: (L + R) / 2; otherwise (L ± R) / √2 with the sign of ρ | the plain mean would cancel decorrelated or anti-phase content | §7.2 |
| high-pass | encoder | 30 Hz, second order, zero phase | DC and rumble would take bits and distort the level decisions | §7.2 |
| input length | encoder | 640 … 320·2^22 − 1 samples | a shorter input would decode to at most one 320-sample block; a longer one would exceed the frame-count limit | §7.2 |
| boost-only normalisation | encoder | lift toward −20 dBFS RMS, peak at most −1 dBFS, never attenuate; gain_q in 0.5 dB steps | quiet material would fall below the −66 dB amplitude floor | §7.2 |
| decoded length | encoder | nframes = ⌈(⌊n / 160⌋ + 1) / 2⌉: the stream decodes to 320·⌊n / 320⌋ samples | frames lie on the 20 ms grid; the last n mod 320 samples are not represented | §7.1 |
| computed once | encoder | the analysis, the scores, the comb and the proto-tracks do not depend on D | every rate-control probe only re-selects | §7.1 |
| sub-floor peaks dropped | encoder | peaks below −67.5 dB are not candidates | they would be clipped up to −66 dB, coding near-silence as audible partials | §7.3 |
| low-quantile floor | encoder | a peak's floor is the 0.35 quantile of the power within ±300 Hz, without the central ±40 Hz | neighbouring harmonics' skirts inflate a median; low, faint harmonics would fail the SNR tests | §7.3 |
| window switching | encoder | a frame whose 64 ms window contains an onset uses a Hann of 2 × its distance to the onset (at least 24 ms) on its own side | the frames next to an attack describe only before or only after it; 24 ms resolves the notes of a fast tremolo | §7.4 |
| onset frame | encoder | frame ⌈o / 320⌉, the first frame at or after onset o | the frame whose window starts at the onset | §7.4 |
| level score | encoder | ℓ = level + 0.5·(clip(SNR, 0, 40) − 20) dB | at equal level a tonal peak ranks above a noisy one | §7.5 |
| depth window | encoder | the frame reference is the loudest candidate over ±2 frames | one quiet frame does not lower the bar | §7.5 |
| the comb | encoder | the main voice's pitch track: per-frame hypotheses from the loudest clear peaks, a Viterbi search over the file with an unvoiced state | the encoder can treat a voice's harmonics as one family | §7.5 |
| comb salience | encoder | strength clip(SNR − 6, 0, 30) dB on the teeth (up to 5000 Hz and harmonic 20, weights 0.9^(k−1)), minus half the strongest candidate between two teeth | the octave below and multiples of the true pitch score lower | §7.5 |
| comb movement cost | encoder | 0.5 dB per 1 % of movement, at most 6 dB; 3 dB to enter or leave unvoiced | the track stays on one voice through vibrato but can jump to a new note | §7.5 |
| de-chirped analysis | encoder | a frame whose comb moves by at least 0.1 per second (relative) is analysed again on a time-warped copy; its peaks replace the candidates on the teeth | vibrato smears moving harmonics over several bins; in the warped time they are sharp peaks again | §7.6 |
| no de-chirping in switched frames | encoder | switched frames keep their candidates | a 64 ms re-analysis would undo the window switching | §7.6 |
| comb computed twice | encoder | the scores and the comb are recomputed on the de-chirped candidates | sharper peaks give a better comb | §7.6 |
| linking without a rate | encoder | the linker runs once, at depth 70 dB with 80 slots | it forms every track the candidates allow; the rate decides among whole tracks | §7.7 |
| birth SNR | encoder | a birth needs SNR ≥ 8 dB | a new track must be clearly tonal | §7.7 |
| continuation SNR | encoder | a continuation needs SNR ≥ 6 dB, at any level | a track that has sunk into the noise ends instead of running on through noise peaks | §7.7 |
| common pitch shift vote | encoder | weighted median of the tracks' log frequency ratios to their nearest candidates within 6 %; at least 3 votes | vibrato and glides move every harmonic by the same ratio, often by more than 3 % per frame | §7.7 |
| link tolerance | encoder | 3 % of frequency, from the previous frequency or that frequency moved by the common shift | stops jumps between neighbouring harmonics | §7.7 |
| continuation pick | encoder | the largest r − 3 dB per 1 % of deviation | trades level against frequency deviation | §7.7 |
| following the tooth | encoder | inside a note (the comb moves less than 8 % per frame) a track on tooth k takes only candidates on tooth k, judged against where the comb moved it | each harmonic stays on its own track through vibrato wider than the link tolerance | §7.7 |
| one track per tooth | encoder | a tooth taken in a frame ends the other tracks following it; births skip teeth that are held or taken by a louder candidate | a harmonic smeared into two or three peaks does not become two tracks | §7.7 |
| cut at an onset | encoder | a track that rises by 3 dB or more at an onset frame becomes a birth there, if both pieces keep at least 2 frames | the attack of a repeated note is coded at once instead of by clipped, held deltas | §7.7 |
| whole-track selection | encoder | proto-tracks are kept or dropped whole, by importance ≥ −D; the pieces of a chain share its importance | the rate never cuts a kept partial short or punches holes in it | §7.8 |
| track importance | encoder | mean level score relative to the file's 90th-percentile loudest candidate | a track is judged by its whole life, not by one frame | §7.8 |
| length bonus | encoder | +6 dB per doubling of the length, relative to 10 frames, counted up to 100 frames | long tracks are cheap per frame; flickering partials are what the ear notices | §7.8 |
| shortest track | encoder | tracks of 1 frame are never kept | almost always noise; the noise bands represent the energy more cheaply | §7.8 |
| slot placement | encoder | most important first, each in the lowest slot free for its whole life; a track that finds none is dropped | the slot cap holds in every frame without cutting tracks | §7.8 |
| inaudible tracks refused | encoder | a track whose power after the tilt stays 6 dB under the coded noise power in one ERB around it in every frame of its life is refused, and the probe selects again | it would be masked by the noise layer; its bits and slot go to tracks that can be heard | §7.8 |
| slot cap | encoder | at most K partials at once, by default 8 per kbit/s of the target, rounded (1 … 80) | a higher rate needs more slots to spend its bits; at a lower rate fewer keep its bits on the strongest partials | §7.8 |
| amplitude median | encoder | 3-frame median over the active frames of a slot, stopping at births and onset frames, which keep their own value; frequencies untouched | saves delta bits without blunting attacks or filling the dips of a tremolo | §7.8 |
| high-frequency tilt | encoder | after the median, partials above 2000 Hz are coded 12 dB per octave quieter; the noise is measured before it | at their measured level, steady upper partials made voices sound robotic; listening preferred 12 dB per octave | §7.10 |
| noise mask | encoder | ±40 Hz around every active partial, measured before the amplitude smoothing; a fully masked band gets the floor | the noise envelope describes what lies between the partials; smoothing cannot move the mask | §7.9 |
| noise ceiling | encoder | a frame's coded noise power stays 12 dB under the file's 90th-percentile frame power (bands below 2600 Hz are lowered) | at low rates the energy of the partials not kept would turn sung phrases into loud hiss | §7.9 |
| compensation | encoder | the removed noise power goes to the frame's partials, at most +6 dB | capped passages keep their loudness | §7.9 |
| band cap | encoder | each band below 2600 Hz at most 0 dB over the partials' power spread at 12 dB per octave; ramps in from 10 % to 30 % partial share | listening preferred noise held to the level of the partials around it; the ramp keeps the noise of unvoiced sounds | §7.9 |
| treble exemption | encoder | bands from 2600 Hz skip the ceiling and the cap and are offset by −2 dB | with few partials up there the policy left the treble 4–6 dB low; −2 dB restores crispness without excess hiss | §7.9 |
| noise offset | encoder | −4 dB on the bands below 2600 Hz | the measured floor includes leakage skirts and overstates the audible hiss | §7.9 |
| noise smoothing | encoder | mean of the natural-log level over 3 frames, not across an onset frame | a steadier envelope, cheaper to code, whose attacks do not start early | §7.9 |
| noise update planning | encoder | the longest gap up to 4 frames whose back-fill stays within 1 step of the targets; the last frame is an update | few updates for a slowly moving envelope | §7.10 |
| frequency choice | encoder | values within ±2 steps of round(v), every decoded frame within max(1.5 steps, the rounding error) of v | removes rounding flips that carry no movement | §7.10 |
| slow_age choice | encoder | 1 below 5000 bit/s, 255 from 5000 bit/s | every-second-frame updates halve the delta symbols where bits are scarce | §7.11 |
| birth order | encoder | births in ascending frequency index | later fresh births code small upward semitone offsets | §7.11 |
| re-birth matching | encoder | the most recent ring entry within ±2 frequency and ±6 amplitude steps; frequency snaps to it | a returning partial costs an index and an amplitude change; a third of a semitone is accepted | §7.11 |
| delta clipping | encoder | deltas are clipped to the alphabets; a faster track lags and catches up | cheaper than ending the track and starting a new one | §7.11 |
| one depth per file | encoder | D bisected in −40 … 90 dB from 20 dB, within 0.5 % of the target, at most 24 probes | the local rate follows the content | §7.12 |
| rate undershoot | encoder | a file that cannot spend the target under its slot cap lands below it | the closest probe is used | §7.12 |
| rate includes the header | encoder | the measured rate counts the whole stream, 11-byte header included | the target is the file size | §7.12 |
| thread independence | encoder | the output does not depend on the thread count | reproducible files | §7.13 |

---

## 9. Future work

fkc has known weaknesses. Each of the items below had real effort put into it, without a result good enough to keep. They remain the likeliest places for audible improvement.

- **Finer noise coding.** The noise layer has 11 bands, updated at most every 20 ms and often interpolated over 40 to 80 ms. That is too coarse in frequency and in time to match percussion and sibilants: a drum stroke or an "s" becomes a soft puff of shaped hiss, and the noise does not always follow the dynamics of the music. The open question is finer resolution in both without taking the bits the partials need.
- **Artifacts in the partials.** Some partials should not be there, or should sound different: high partials tend to sound odd, as if they did not belong to the note, and now and then a partial is generated from static in the original that looked tonal for a few frames. Stricter rules so far removed these only together with partials that were needed.

---

## Appendix A. Trained noise prior

Initial counts of the 80 models NP (§5.5). Row i initialises NP[i], with

i = (5·G + P)·4 + (g − 1),

where G = grp(b) is the band group (0: band 0; 1: bands 1–2; 2: bands 3–5; 3: bands 6–10), P = ncls(prevΔn) is the class of the delta just decoded for the band below (0: ≤ −2; 1: −1; 2: 0; 3: +1; 4: ≥ +2), and g = 1 … 4 is the number of frames since the last noise update. The 21 columns are the counts of Δn = −10 … +10 (symbols 0 … 20).

```
ctx G P g | -10  -9  -8  -7  -6  -5  -4  -3  -2  -1   0   1   2   3   4   5   6   7   8   9  10
  0 0 0 1 |  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49
  1 0 0 2 |  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49
  2 0 0 3 |  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49
  3 0 0 4 |  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49
  4 0 1 1 |  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49
  5 0 1 2 |  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49
  6 0 1 3 |  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49
  7 0 1 4 |  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49
  8 0 2 1 |  12  15  21  18   6   3   7  16  31 166 456 152  30  12   5   3   6  18  21  14  11
  9 0 2 2 |   4   1   1   3   5  10  16  33  70 193 319 184  80  49  21  14   7   4   2   1   7
 10 0 2 3 |   2   2   3   5   7  10  21  47  96 198 285 165  76  40  26  14   9   7   4   3   4
 11 0 2 4 |   1   1   1   1   2   7  15  37  95 219 324 179  77  32  16   9   5   1   1   1   1
 12 0 3 1 |  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49
 13 0 3 2 |  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49
 14 0 3 3 |  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49
 15 0 3 4 |  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49
 16 0 4 1 |  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49
 17 0 4 2 |  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49
 18 0 4 3 |  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49
 19 0 4 4 |  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49  49
 20 1 0 1 |   2  11  17  12   5   2   4  18  65 231 442 143  28   4   1   2   5  11  14   7   1
 21 1 0 2 |   3   1   1   2   6  16  36  82 168 265 257 118  40  14   6   2   1   1   1   1   7
 22 1 0 3 |   1   1   2   5  11  19  43 100 183 251 226 110  42  17   7   3   2   1   1   1   1
 23 1 0 4 |   1   1   1   1   4  14  42  92 189 267 242 111  40  14   5   2   1   1   1   1   1
 24 1 1 1 |   5  40  56  29   8   3   2   8  44 194 353 105  19   4   2   4   9  40  64  33   3
 25 1 1 2 |   5   1   1   1   1   4  10  35 104 261 329 164  61  24   8   4   1   1   1   1  10
 26 1 1 3 |   1   1   1   1   3   6  18  57 131 252 297 147  60  27  13   5   2   1   1   1   1
 27 1 1 4 |   1   1   1   1   1   5  17  45 125 267 327 152  54  19   7   3   1   1   1   1   1
 28 1 2 1 |   4  40  62  38  11   4   3   7  30 143 363 127  26   5   3   4  11  41  64  34   3
 29 1 2 2 |   8   1   1   1   1   4   9  26  76 212 351 193  76  34  11   5   1   1   1   1  14
 30 1 2 3 |   1   1   1   1   3   5  14  42 101 212 326 179  77  34  17   6   3   1   1   1   1
 31 1 2 4 |   1   1   1   1   1   3  11  30  88 224 386 177  65  24  10   4   1   1   1   1   1
 32 1 3 1 |   5  38  67  44  12   4   2   6  24 111 324 186  52   9   3   3   7  31  56  38   4
 33 1 3 2 |   7   1   1   1   1   3   7  21  60 168 316 235 113  54  20   7   2   1   1   1   9
 34 1 3 3 |   1   1   1   1   3   4  12  34  79 174 290 217 109  53  27  10   5   2   1   1   1
 35 1 3 4 |   1   1   1   1   1   3   9  23  75 194 336 224  97  36  16   6   2   1   1   1   1
 36 1 4 1 |   1   7  18  16   6   3   1   3  20 160 420 212  74  21   6   3   6  13  20  13   1
 37 1 4 2 |   5   1   1   1   1   1   3   9  33 103 212 229 187 122  65  31  13   4   1   1   4
 38 1 4 3 |   1   1   1   1   1   2   6  18  44 102 188 198 165 125  83  44  26  13   6   2   1
 39 1 4 4 |   1   1   1   1   1   2   7  18  51 133 237 217 164  95  56  27  13   3   1   1   1
 40 2 0 1 |   1   1   1   1   1   3  11  24  69 275 479 139  16   2   1   1   1   1   1   1   1
 41 2 0 2 |   1   1   1   1   1   6  22  72 183 315 282 102  27   9   2   1   1   1   1   1   1
 42 2 0 3 |   1   1   1   1   4  12  37 101 199 284 239 101  30  10   3   1   1   1   1   1   1
 43 2 0 4 |   1   1   1   1   3  10  36  93 203 293 246 101  29   8   2   1   1   1   1   1   1
 44 2 1 1 |   1   1   1   1   1   1   1   4  43 324 550  92   5   1   1   1   1   1   1   1   1
 45 2 1 2 |   1   1   1   1   1   1   5  25 106 324 378 140  33   8   2   1   1   1   1   1   1
 46 2 1 3 |   1   1   1   1   1   3  12  45 136 297 327 143  42  12   4   1   1   1   1   1   1
 47 2 1 4 |   1   1   1   1   1   2   9  36 128 306 343 147  40  10   3   1   1   1   1   1   1
 48 2 2 1 |   1   1   1   1   1   1   1   1  13 201 623 167  12   1   1   1   1   1   1   1   1
 49 2 2 2 |   1   1   1   1   1   1   2  13  53 240 434 208  55  14   3   1   1   1   1   1   1
 50 2 2 3 |   1   1   1   1   1   2   6  26  83 238 371 202  64  21   7   2   1   1   1   1   1
 51 2 2 4 |   1   1   1   1   1   1   4  18  76 238 424 190  54  14   4   1   1   1   1   1   1
 52 2 3 1 |   1   1   1   1   1   1   1   1   7 100 501 336  68   5   1   1   1   1   1   1   1
 53 2 3 2 |   1   1   1   1   1   1   2   7  33 150 362 294 125  39   9   2   1   1   1   1   1
 54 2 3 3 |   1   1   1   1   1   1   4  18  57 171 330 256 119  45  16   4   1   1   1   1   1
 55 2 3 4 |   1   1   1   1   1   1   4  14  57 190 355 261  99  30   9   3   1   1   1   1   1
 56 2 4 1 |   1   1   1   1   1   1   1   1  11 119 391 300 136  41  13   4   1   2   1   1   1
 57 2 4 2 |   1   1   1   1   1   1   1   5  18  79 205 258 221 141  61  24   7   2   1   1   1
 58 2 4 3 |   1   1   1   1   1   1   3  10  30  90 194 228 191 138  79  36  15   6   2   1   1
 59 2 4 4 |   1   1   1   1   1   1   3  10  38 125 241 245 178  98  52  23   8   2   1   1   1
 60 3 0 1 |   1   1   1   5  14  33  76 189 308 283 103  10   1   1   1   1   1   1   1   1   1
 61 3 0 2 |   1   2   3   7  14  36  78 178 278 256 132  31   6   2   1   1   1   1   1   1   1
 62 3 0 3 |   1   2   3   7  18  36  83 172 256 249 140  43  10   3   1   1   1   1   1   1   1
 63 3 0 4 |   1   1   1   3   9  28  71 148 271 280 154  45  10   2   1   1   1   1   1   1   1
 64 3 1 1 |   1   1   1   1   1   1   1   6  74 402 498  43   1   1   1   1   1   1   1   1   1
 65 3 1 2 |   1   1   1   1   1   1   3  25 128 387 381  84  13   2   1   1   1   1   1   1   1
 66 3 1 3 |   1   1   1   1   1   1   7  34 143 367 345 100  19   4   1   1   1   1   1   1   1
 67 3 1 4 |   1   1   1   1   1   1   5  25 130 373 366 101  18   3   1   1   1   1   1   1   1
 68 3 2 1 |   1   1   1   1   1   1   1   1   7 177 682 152   6   1   1   1   1   1   1   1   1
 69 3 2 2 |   1   1   1   1   1   1   1   5  31 216 534 199  32   5   1   1   1   1   1   1   1
 70 3 2 3 |   1   1   1   1   1   1   2  10  49 230 473 206  42   9   2   1   1   1   1   1   1
 71 3 2 4 |   1   1   1   1   1   1   1   7  42 223 512 195  36   6   1   1   1   1   1   1   1
 72 3 3 1 |   1   1   1   1   1   1   1   1   2  46 475 408  87   6   1   1   1   1   1   1   1
 73 3 3 2 |   1   1   1   1   1   1   1   2  13  90 368 372 141  32   4   1   1   1   1   1   1
 74 3 3 3 |   1   1   1   1   1   1   1   5  24 115 358 341 133  36   9   2   1   1   1   1   1
 75 3 3 4 |   1   1   1   1   1   1   1   4  22 116 376 352 122  25   5   1   1   1   1   1   1
 76 3 4 1 |   1   1   1   1   1   1   1   1   1   6  83 280 340 187  78  30  13   4   1   1   1
 77 3 4 2 |   1   1   1   1   1   1   1   1   5  25 107 220 272 201 102  51  22  10   4   2   1
 78 3 4 3 |   1   1   1   1   1   1   1   3  10  40 128 221 230 170 105  55  29  16   8   4   3
 79 3 4 4 |   1   1   1   1   1   1   1   2  11  51 155 260 255 148  78  38  16   5   3   1   1
```

Band 0 always has prevΔn = 0, so in group 0 only P = 2 occurs; the unused contexts hold a flat 49.

---

## Appendix B. Worked example

The stream is the test vector `libfkc/tests/vectors/voice_pluck_1000.fkc` (§6.9): the reference encoder's output at 1000 bit/s for the first 4 s of the synthetic test signal that accompanies the reference implementation (`cmake --build <build> --target fkc_vectors` regenerates it; the bytes are identical where the math library matches the fingerprint in the vectors' manifest). The signal starts with a harmonic voice at about 198 Hz over a 97 Hz drone. The stream is 499 bytes.

**Header** (offsets 0–10):

```
46 4B 43 01 C9 00 00 00 08 01 00
```

magic `"FKC"`, version 1, nframes = 0xC9 = 201 (output 200 × 320 = 64 000 samples), K = 8 (the default slot cap at 1000 bit/s, §7.8), slow_age = 1, gain_q = 0.

**Body** (offsets 11–498, 488 bytes) begins

```
1C 70 01 26 69 FB 5B A7 19 4B 54 05 C7 7A F3 ED ...
```

so the range decoder starts with code = 0x1C700126. After the last frame its read position is exactly the end of the stream.

**Frame 0.** No slot is active, so there are no alive flags.

| model (context) | symbol | meaning |
|---|---|---|
| NB[0] | 0 | no births |
| N0[2], N0[9], N0[14], N0[19], N0[24], N0[29], N0[34], N0[39], N0[42], N0[47], N0[52] | 20, 20, 18, 15, 13, 12, 12, 10, 10, 10, 10 | frame 0 updates the noise without a flag; Δn = +10, +10, +8, +5, +3, +2, +2, 0, 0, 0, 0 from the floor −34 |

QN[0] = −24 −24 −26 −29 −31 −32 −32 −34 −34 −34 −34. The context of band b is 5·b + ncls(Δn of band b − 1): band 1 follows +10 (class 4), band 8 follows 0 (class 2).

**Frame 1** (odd). The encoder found an onset at sample 80, so frame 1 is an onset frame (§7.4), analysed with a 30 ms window that starts there. The drone is born one frame later.

| model (context) | symbol | meaning |
|---|---|---|
| NB[0] | 5 | five births, into slots 0 … 4 |
| REBIRTH, BCOARSE[0], BFINE, BAMP[1] | 0, 23, 5, 18 | slot 0: fresh, c = 23, QF = 6·23 + 5 = 143 (198.1 Hz), QA = 18 − 22 = −4 |
| REBIRTH, BCOARSE[1], BFINE, BAMP[2] | 0, 12, 5, 16 | slot 1: c = 23 + 12 = 35, QF = 215 (396.2 Hz), QA = −6 |
| REBIRTH, BCOARSE[1], BFINE, BAMP[3] | 0, 7, 5, 15 | slot 2: c = 42, QF = 257 (593.6 Hz), QA = −7 |
| REBIRTH, BCOARSE[1], BFINE, BAMP[3] | 0, 5, 5, 14 | slot 3: c = 47, QF = 287 (792.3 Hz), QA = −8 |
| REBIRTH, BCOARSE[1], BFINE, BAMP[4] | 0, 4, 4, 14 | slot 4: c = 51, QF = 310 (988.7 Hz), QA = −8 |
| NUPD[0] (g = 1) | 1 | the noise is updated |
| NP[8], NP[36], NP[36], NP[56], NP[56], NP[56], NP[76], NP[76], NP[68], NP[68], NP[68] | 17, 19, 18, 19, 20, 20, 20, 10, 10, 10, 10 | Δn = +7, +9, +8, +9, +10, +10, +10, 0, 0, 0, 0 |

The births come in ascending frequency, so after the first one each codes a small semitone offset. QN[1] = −17 −15 −18 −20 −21 −22 −22 −34 −34 −34 −34. The NP context is (5·grp(b) + ncls(Δn of band b − 1))·4 + (g − 1): band 0 gives (0 + 2)·4 = 8, band 1 (5 + 4)·4 = 36, band 3 (10 + 4)·4 = 56, band 6 (15 + 4)·4 = 76, band 8 (15 + 2)·4 = 68.

**Frame 2** (even). The five tracks are 1 frame old, so they are not held; this is their first update after birth, with the contexts DF1[9 + sgn3(lastΔf)] and DA1[6 + sgn3(lastΔa)]. Then the drone is born.

| model (context) | symbol | meaning |
|---|---|---|
| ALIVE[0], DF1[9], DA1[6] | 1, 8, 7 | slot 0 survives; Δf = 0, Δa = +1: QF = 143, QA = −3 |
| ALIVE[0], DF1[9], DA1[7] | 1, 8, 7 | slot 1: the contexts follow the signs of slot 0's deltas; Δf = 0, Δa = +1: QF = 215, QA = −5 |
| ALIVE[0], DF1[9], DA1[7] | 1, 9, 6 | slot 2: Δf = +1, Δa = 0: QF = 258, QA = −7 |
| ALIVE[0], DF1[10], DA1[6] | 1, 8, 6 | slot 3: Δf = 0, Δa = 0 |
| ALIVE[0], DF1[9], DA1[6] | 1, 8, 6 | slot 4: Δf = 0, Δa = 0 |
| NB[2] (nb_prev = 5) | 1 | one birth, into slot 5 |
| REBIRTH, BCOARSE[0], BFINE, BAMP[0] | 0, 11, 3, 14 | slot 5: fresh, the frame's first, so its semitone is absolute: c = 11, QF = 69 (97.2 Hz, the drone), QA = −8 |
| NUPD[0], then 11 deltas | 1, … | the noise is updated: QN[2] = −20 −18 −20 −22 −15 −16 −19 −34 −34 −34 −34 |

**Frame 3** (odd): ALIVE[1] × 5 (age 2) = 1 for slots 0 … 4 and ALIVE[0] (age 1) = 1 for slot 5. All six ages are now greater than slow_age and t is odd, so all six tracks are held, the drone included in its second frame: QF and QA of frame 3 repeat frame 2's values for now. NB[1] (nb_prev = 1) = 0; NUPD[0] (g = 1) = 1, and the noise is updated: QN[3] = −23 −21 −23 −24 −15 −16 −19 −34 −34 −34 −34.

**Frame 4** (even): the two-frame updates. pΔf and pΔa are the deltas of frame 2 (0 for the drone, whose first update after birth is a two-frame one: the separate first-update contexts serve single-frame updates only).

| model (context) | symbol | meaning |
|---|---|---|
| ALIVE[1], DF2[0], DA2[0] | 1, 16, 12 | slot 0: Δf = 16 − 16 = 0, Δa = 12 − 12 = 0. pΔf = 0 gives dcls 0, so DF2[3·0 + 0]; pΔa = +1 gives DA2[3·0 + 0]. Frames 3 and 4 are QF 143, QA −3 |
| ALIVE[1], DF2[0], DA2[0] | 1, 16, 12 | slot 1: Δf = 0, Δa = 0 |
| ALIVE[1], DF2[3], DA2[3] | 1, 14, 12 | slot 2: Δf = −2, Δa = 0; pΔf = +1 gives DF2[3 + 0], pΔa = 0 gives DA2[3 + 0]. Frame 3 becomes QF 258 + ⌊−2 / 2⌋ = 257 (floor division); frame 4 is 256 |
| ALIVE[1], DF2[2], DA2[3] | 1, 16, 12 | slot 3: Δf = 0, Δa = 0; lastΔf = −2 (slot 2's) gives DF2[0 + 2] |
| ALIVE[1], DF2[0], DA2[3] | 1, 16, 12 | slot 4: Δf = 0, Δa = 0; lastΔf is now slot 3's 0 |
| ALIVE[1], DF2[0], DA2[3] | 1, 16, 13 | slot 5: Δf = 0, Δa = +1. Frame 3 becomes QA −8 + ⌊1 / 2⌋ = −8; frame 4 is QA −7 |
| NB[0] | 0 | no births |
| NUPD[0] (g = 1) | 0 | no noise update |

**Frames 5 and 6**: frame 5 holds the six tracks again (ALIVE[1] × 6 = 1), NB[0] = 0 and NUPD[1] (g = 2) = 0; frame 6 sends their two-frame updates (slots 0 … 4 now 5 frames old, ALIVE[2]), NB[0] = 0 and NUPD[2] (g = 3) = 0.

**Frame 7** (odd): the six tracks are held (ALIVE[2] × 6 = 1) and NB[0] = 0. Now g = 4, so the frame updates the noise without a flag: the deltas +1 +1 0 0 0 0 0 0 0 0 0 (contexts NP[11], NP[35] × 2, NP[51] × 3, NP[71] × 5: g − 1 = 3) give QN[7] = −22 −20 −23 −24 −15 −16 −19 −34 −34 −34 −34. The back-fill rewrites frames 4, 5 and 6 between A = QN[3] and Z = QN[7] (g = 4). Band 0: A = −23, Z = −22 gives −23 + ⌊(2·1·k + 4) / 8⌋ = −23, −22, −22 for k = 1, 2, 3; band 1 goes from −21 to −20 the same way, and the other bands keep their values. A change of one step is reached halfway through the gap: the rounding takes the half upward.

**Synthesis.** The sieve (§6.4) finds no fundamental in frame 0 (no tracks). In frame 1 the voice's five tracks lie on harmonics 1 … 5 of q0 = 143 and carry all of the weight, 607, so F0[1] ≈ 198.01 Hz. In frame 2 the drone has joined at q = 69, 2 steps below the octave of the voice's fundamental (q = 71), outside the 1-step tolerance, so no series that holds the voice collects it: the candidates 143 and 144 both score 766 of the total 831, step 6 takes the higher one, and the refinement (step 7) averages the tracks' own estimates of the fundamental: F0[2] ≈ 198.30 Hz. The tracks born in frame 1 fade in over hops 0 and 1 (samples 0–319, from row 0 = frame 0 to row 2 = frame 1), under the 160-sample output fade-in; the drone fades in over hops 2 and 3. Hop 0 has no fundamental at its start, so it is not voiced. Hop 1 has one at both ends (row 1 takes F0[1] because F0[0] = 0), so it is voiced: the five voice partials enter harmonics 1 … 5 there, each setting θ[n] from its own phase. The drone, at about half the fundamental, is on no harmonic and stays free.

---

## Appendix C. Sections and source files

The reference implementation is in `libfkc/src/`; its public interface is `libfkc/include/fkc.h`.

| section | files |
|---|---|
| §5.1 constants | `fkc_internal.h`, `common.c` (band edges) |
| §5.2 header | `bs_decode.c` |
| §5.3 range decoder, §5.4 models | `rangecoder.c` |
| §5.5 model bank and contexts | `bs_model.h`, `bs_decode.c` |
| §5.6–§5.9 state, frame procedure, ring, robustness | `bs_decode.c`; the state, the ring and the back-fill in `bs_model.h`; the read beyond the input in `rangecoder.c` |
| Appendix A | `noise_prior.h` |
| §6.1 dequantisation | `quant.c`; the clamps in `decoder.c` |
| §6.2 timeline, §6.7 output stage, §6.8 seeking | `decoder.c`; the limiter in `synth.c` |
| §6.3 hop rows | `upsample.c` |
| §6.4 fundamental | `harmonic.c` |
| §6.5 oscillator bank, phase table | `synth.c` |
| §6.6 noise synthesis | `synth.c`; generator in `mt19937.c`; FFT and Hann window in `dsp.c` |
| §5.10, §6.9 conformance and test vectors | `libfkc/tests/vectors/` (generator `libfkc/tests/gen_vectors.c`) |
| §7 encoder constants | `enc_config.h`; the comb's constants in `select.c` |
| §7.2 front end (downmix, high-pass, level normalisation) | `preproc.c` |
| §7.3 analysis, §7.4 window switching, §7.6 de-chirped analysis | `analysis.c` |
| §7.4 onset detection | `onset.c` |
| §7.5 scores and the comb, §7.7 linking, §7.8 whole-track selection and amplitude median | `select.c` |
| §7.9 noise measurement and level policy | `enc_noise.c`; the band levels in `analysis.c` |
| §7.10 quantisation | `quant.c` |
| §7.10 noise update planning, frequency trajectory choice | `bs_rdo.c` |
| §7.11 bitstream writing | `bs_encode.c` |
| §7.1 pipeline, §7.4 onset frames, §7.8 refused tracks, §7.10 high-frequency tilt, §7.12 rate control | `encoder.c` |
