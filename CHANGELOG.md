# Changelog

fkc's version numbers follow the reference implementation. The bitstream has its own format version (SPEC §4.1),
which is 1 in every release so far: every stream decodes with every release.

## 1.2.1 (2026-12-24)

The first public release.

- **Slot cap by rate.** By default the encoder lets 8 partials per kbit/s of the target sound at once: 12 at
  1.5 kbit/s, 16 at 2, 24 at 3 and 32 at 4 (it was 14 at every rate). Higher targets now reach their rate
  without `-k`; at 2 kbit/s dense passages keep more partials, at the cost of a few weak ones in sparse
  passages. `fkc_default_partials()` gives the cap for a rate. The encoder's output changes; the format does
  not.
- **API.** `fkc_enc_params` and `fkc_enc_stats` end in reserved space for later fields; the limits
  (`FKC_BITRATE_MIN`, `FKC_BITRATE_MAX`, `FKC_K_MAX`, `FKC_QA_INACTIVE`) are in `fkc.h`; the shared library
  has its own ABI version. `fkc --version`.
- **Input.** `fkc encode` reads WAV (any integer or float sample format), FLAC and MP3, at any sample rate and
  with any number of channels. It mixes to mono and resamples to 16 kHz itself; 16 kHz input reaches the
  encoder unchanged.
- **VLC plugin** (`vlc/`): plays `.fkc` files in VLC 3.0, with seeking.
- **Web site**: the specification, a listening demo, and an encoder and player that run in the browser.
- Prebuilt binaries for Linux (x86_64, aarch64) and macOS.

## 1.2.0 (2026-12-20)

Attacks and repeated notes. Attacks were soft (the strongest partials of a re-struck note arrived 40–60 ms
late) and tremolo lost its articulation.

- A track that rises by 3 dB or more at an onset is cut there, so the attack is coded as a birth, not as
  clipped, held deltas (SPEC §7.7).
- The shortest switched analysis window is 24 ms instead of 48 (§7.4).
- The amplitude median and the noise smoothing stop at onsets (§7.8, §7.9).

## 1.1.1 (2026-12-12)

The encoder codes partials above 2 kHz 12 dB per octave quieter and drops those that this makes inaudible
under the noise (SPEC §7.8, §7.10). It cures the robotic timbre of well-filled voices.

## 1.1.0 (2026-12-12)

The encoder was simplified: its tuning knobs became fixed behaviour, rules that measured neutral or harmful
were removed, and the slot cap (how many partials may sound at once) became a parameter, `-k`. SPEC.md, the
specification, was written for this version.

## 1.0.0

The first version of the format and of the reference encoder and decoder.

## alpha

12 iterations or so figuring out the structure and rules for the codec to use.

