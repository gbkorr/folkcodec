# Third-party code

## kissfft

`third_party/kissfft/` contains an unmodified subset of
[kissfft](https://github.com/mborgerding/kissfft) 131.1.0
(`kiss_fft.[ch]`, `kiss_fftr.[ch]`, `_kiss_fft_guts.h`, `kiss_fft_log.h`),
built in double precision (`kiss_fft_scalar=double`).

kissfft is Copyright (c) 2003-2010 Mark Borgerding and licensed under the
BSD-3-Clause licence. Its notice is in `third_party/kissfft/COPYING` and the
licence text in `third_party/kissfft/LICENSES/BSD-3-Clause`.

## dr_libs (dr_flac, dr_mp3)

`third_party/dr_libs/` contains unmodified copies of `dr_flac.h` 0.13.4 and
`dr_mp3.h` 0.7.4 from [dr_libs](https://github.com/mackron/dr_libs), both as
of commit `aec2dd20667f54acfdb66031217df6d240f56c52` (tag `mp3-0.7.4`, which
carries the same `dr_flac.h` as tag `flac-0.13.4`), and the repository's
`LICENSE`. They decode the FLAC and MP3 input of the `fkc` tool
(`cli/dr_libs.c`) and are not part of libfkc.

dr_libs are by David Reid and available, at your choice, as public domain
(the Unlicense) or under the MIT No Attribution licence; the text is in
`third_party/dr_libs/LICENSE` and at the end of each header. dr_mp3 is based
on [minimp3](https://github.com/lieff/minimp3) by Lion (lieff), dedicated to
the public domain under CC0 (notice at the end of `dr_mp3.h`).

## MT19937

`src/mt19937.c` is an independent implementation of the MT19937 generator of
M. Matsumoto and T. Nishimura, with the 53-bit double and polar Gaussian
recipes specified in `SPEC.md` (§6.6.1). It contains no third-party code.
