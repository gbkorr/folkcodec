/* SPDX-License-Identifier: MIT
 *
 * The implementations of dr_flac and dr_mp3 (third_party/dr_libs, unmodified)
 * for the fkc tool. Their configuration (DR_FLAC_NO_STDIO, DR_MP3_NO_STDIO:
 * decoding from memory only; DR_MP3_FLOAT_OUTPUT: MP3 decodes to float
 * without an intermediate 16-bit rounding) is set in CMakeLists.txt for
 * every file that includes the headers.
 */
#define DR_FLAC_IMPLEMENTATION
#include "dr_flac.h"

#define DR_MP3_IMPLEMENTATION
#include "dr_mp3.h"
