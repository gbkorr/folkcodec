# SPDX-License-Identifier: MIT
#
# libfkc, the fkc command-line tool and the tests. Requires a POSIX system
# (pthreads) and GCC or Clang.
cmake_minimum_required(VERSION 3.16)
project(fkc VERSION 1.2.1 LANGUAGES C)

include(GNUInstallDirs)

# The shared library's ABI version (libfkc.so.N, libfkc.N.dylib), independent
# of the fkc version above, whose major number marks a new bitstream format
# (SPEC §4.1). Bump it for any change that breaks programs linked against the
# previous library: a removed or changed function, or a change to the size or
# layout of a public struct. A new function, or a field added in a struct's
# reserved space, keeps it.
set(FKC_SOVERSION 1)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

# the tests and the tool are built by default only when libfkc is the
# top-level project, not under add_subdirectory()
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
  set(FKC_TOP_LEVEL ON)
else()
  set(FKC_TOP_LEVEL OFF)
endif()
option(FKC_BUILD_SHARED "Build the shared library (libfkc.so) next to the static one" ON)
option(FKC_BUILD_CLI "Build the fkc command-line tool" ${FKC_TOP_LEVEL})
option(FKC_BUILD_TESTS "Build unit tests" ${FKC_TOP_LEVEL})
option(FKC_WERROR "Treat warnings as errors" OFF)

add_compile_options(-Wall -Wextra)
if(FKC_WERROR)
  add_compile_options(-Werror)
endif()
# Floating-point determinism (fkc.h): the decoded integer parameters are
# identical everywhere; the decoded samples are identical for a given build
# and agree across builds and platforms to within rounding (SPEC §6.9);
# a given build encodes the same input to the same bytes whatever the thread
# count. These flags keep a build's results reproducible and close to the
# reference: keep them exactly: -O2 for Release, no FMA contraction
# (-ffp-contract=off), no -ffast-math, no link-time optimisation, no -march.
add_compile_options(-ffp-contract=off)
set(CMAKE_C_FLAGS_RELEASE "-O2")
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION OFF)

find_package(Threads REQUIRED)

# ---- libfkc: one set of objects for the static and the shared library ----
add_library(fkc_objects OBJECT
  src/common.c
  src/mt19937.c
  src/rangecoder.c
  src/quant.c
  src/dsp.c
  src/threadpool.c
  src/bs_decode.c
  src/upsample.c
  src/harmonic.c
  src/synth.c
  src/decoder.c
  src/preproc.c
  src/onset.c
  src/analysis.c
  src/select.c
  src/enc_noise.c
  src/bs_rdo.c
  src/bs_encode.c
  src/encoder.c
  third_party/kissfft/kiss_fft.c
  third_party/kissfft/kiss_fftr.c
)
target_include_directories(fkc_objects
  PUBLIC include
  PRIVATE src third_party/kissfft
)
# kissfft in double precision (the codec's DSP is float64 throughout), under
# private names: every global function it defines is renamed with the fkc_
# prefix, in its sources and in the code that calls it, so that libfkc.a can
# be linked next to an application's own (e.g. single-precision) kissfft.
# third_party/kissfft itself stays unmodified.
set(FKC_KISSFFT_DEFS
  kiss_fft_scalar=double
  kiss_fft=fkc_kiss_fft
  kiss_fft_alloc=fkc_kiss_fft_alloc
  kiss_fft_cleanup=fkc_kiss_fft_cleanup
  kiss_fft_next_fast_size=fkc_kiss_fft_next_fast_size
  kiss_fft_stride=fkc_kiss_fft_stride
  kiss_fftr=fkc_kiss_fftr
  kiss_fftr_alloc=fkc_kiss_fftr_alloc
  kiss_fftri=fkc_kiss_fftri)
target_compile_definitions(fkc_objects PRIVATE ${FKC_KISSFFT_DEFS})
# only the FKC_API symbols of include/fkc.h are exported from the shared library
set_target_properties(fkc_objects PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  C_VISIBILITY_PRESET hidden)
# kissfft is third-party: keep our warning level but not on their code
set_source_files_properties(
  third_party/kissfft/kiss_fft.c third_party/kissfft/kiss_fftr.c
  PROPERTIES COMPILE_OPTIONS "-w")

set(FKC_PUBLIC_INCLUDE
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>)

add_library(fkc_static STATIC $<TARGET_OBJECTS:fkc_objects>)
set_target_properties(fkc_static PROPERTIES
  OUTPUT_NAME fkc
  POSITION_INDEPENDENT_CODE ON)
target_include_directories(fkc_static PUBLIC ${FKC_PUBLIC_INCLUDE})
target_link_libraries(fkc_static PUBLIC m Threads::Threads)
add_library(fkc::fkc_static ALIAS fkc_static)

if(FKC_BUILD_SHARED)
  add_library(fkc_shared SHARED $<TARGET_OBJECTS:fkc_objects>)
  set_target_properties(fkc_shared PROPERTIES
    OUTPUT_NAME fkc
    VERSION ${PROJECT_VERSION}
    SOVERSION ${FKC_SOVERSION})
  target_include_directories(fkc_shared PUBLIC ${FKC_PUBLIC_INCLUDE})
  target_link_libraries(fkc_shared PRIVATE m Threads::Threads)
  add_library(fkc::fkc ALIAS fkc_shared)
else()
  add_library(fkc::fkc ALIAS fkc_static)
endif()

# ---- fkc command-line tool (self-contained: links the static library) ----
# Its input code (WAV, FLAC and MP3 reading, resampling) is shared with the
# tests. dr_flac and dr_mp3 are compiled into the tool only, not into libfkc.
if(FKC_BUILD_CLI OR FKC_BUILD_TESTS)
  add_library(fkc_cli_input STATIC
    cli/audio_in.c cli/resample.c cli/wav.c cli/dr_libs.c)
  target_include_directories(fkc_cli_input PUBLIC cli)
  target_include_directories(fkc_cli_input SYSTEM PRIVATE third_party/dr_libs)
  target_compile_definitions(fkc_cli_input PRIVATE
    DR_FLAC_NO_STDIO DR_MP3_NO_STDIO DR_MP3_FLOAT_OUTPUT)
  target_link_libraries(fkc_cli_input PUBLIC fkc_static)
  # dr_libs are third-party: keep our warning level but not on their code
  set_source_files_properties(cli/dr_libs.c PROPERTIES COMPILE_OPTIONS "-w")
endif()
if(FKC_BUILD_CLI)
  add_executable(fkc_cli cli/fkc.c)
  set_target_properties(fkc_cli PROPERTIES OUTPUT_NAME fkc)
  target_link_libraries(fkc_cli PRIVATE fkc_cli_input)
endif()

# ---- install ----
if(FKC_BUILD_CLI)
  install(TARGETS fkc_cli RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
install(TARGETS fkc_static ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
if(FKC_BUILD_SHARED)
  install(TARGETS fkc_shared LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR})
endif()
install(FILES include/fkc.h DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

# pkg-config file, relocatable: paths relative to its own directory, so it
# stays valid under `cmake --install <build> --prefix <dir>` and DESTDIR.
set(FKC_PC_DIR "${CMAKE_INSTALL_LIBDIR}/pkgconfig")
if(IS_ABSOLUTE "${CMAKE_INSTALL_LIBDIR}" OR IS_ABSOLUTE "${CMAKE_INSTALL_INCLUDEDIR}")
  set(FKC_PC_PREFIX "${CMAKE_INSTALL_PREFIX}")
  set(FKC_PC_LIBDIR "${CMAKE_INSTALL_FULL_LIBDIR}")
  set(FKC_PC_INCLUDEDIR "${CMAKE_INSTALL_FULL_INCLUDEDIR}")
else()
  file(RELATIVE_PATH FKC_PC_UP "/${FKC_PC_DIR}" "/")
  string(REGEX REPLACE "/$" "" FKC_PC_UP "${FKC_PC_UP}")
  set(FKC_PC_PREFIX "\${pcfiledir}/${FKC_PC_UP}")
  set(FKC_PC_LIBDIR "\${prefix}/${CMAKE_INSTALL_LIBDIR}")
  set(FKC_PC_INCLUDEDIR "\${prefix}/${CMAKE_INSTALL_INCLUDEDIR}")
endif()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/fkc.pc"
"prefix=${FKC_PC_PREFIX}
libdir=${FKC_PC_LIBDIR}
includedir=${FKC_PC_INCLUDEDIR}

Name: fkc
Description: deterministic parametric audio codec (libfkc); accepts targets of 1-8 kbit/s, is meant for 1.5-4 kbit/s and defaults to 2
Version: ${PROJECT_VERSION}
Libs: -L\${libdir} -lfkc
Libs.private: -lm -lpthread
Cflags: -I\${includedir}
")
install(FILES "${CMAKE_CURRENT_BINARY_DIR}/fkc.pc" DESTINATION ${FKC_PC_DIR})

# ---- tests (static library; they may use the internals in src/) ----
if(FKC_BUILD_TESTS)
  enable_testing()
  foreach(t rangecoder mt19937 quant harmonic bitstream dsp decoder encoder robust)
    add_executable(test_${t} tests/test_${t}.c)
    target_link_libraries(test_${t} PRIVATE fkc_static)
    target_include_directories(test_${t} PRIVATE src third_party/kissfft)
    target_compile_definitions(test_${t} PRIVATE ${FKC_KISSFFT_DEFS})
    add_test(NAME ${t} COMMAND test_${t})
  endforeach()
  # the tool's input code: WAV reading, resampling
  foreach(t wav resample)
    add_executable(test_${t} tests/test_${t}.c)
    target_link_libraries(test_${t} PRIVATE fkc_cli_input)
    add_test(NAME ${t} COMMAND test_${t})
  endforeach()

  # conformance vectors (tests/vectors, see its README.md): the decoder's
  # conformance and the encoder's platform-pinned regression on them, and
  # their generator. `cmake --build <build> --target fkc_vectors` rewrites
  # them with the current library (after a deliberate format change).
  set(FKC_VECTOR_DIR ${CMAKE_CURRENT_SOURCE_DIR}/tests/vectors)
  foreach(t conformance encoder_vectors)
    add_executable(test_${t} tests/test_${t}.c)
    target_link_libraries(test_${t} PRIVATE fkc_static)
    target_include_directories(test_${t} PRIVATE src)
    add_test(NAME ${t} COMMAND test_${t} ${FKC_VECTOR_DIR})
    set_tests_properties(${t} PROPERTIES LABELS conformance)
  endforeach()
  add_executable(gen_vectors tests/gen_vectors.c)
  target_link_libraries(gen_vectors PRIVATE fkc_static)
  target_include_directories(gen_vectors PRIVATE src)
  add_custom_target(fkc_vectors
    COMMAND gen_vectors ${FKC_VECTOR_DIR}
    DEPENDS gen_vectors
    COMMENT "Writing the conformance vectors into ${FKC_VECTOR_DIR}"
    VERBATIM)

  # every section reference ("§5.7") in the sources and the documentation
  # names a heading of ../SPEC.md; skipped when libfkc stands alone
  add_test(NAME spec_refs
    COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_spec_refs.sh ${CMAKE_CURRENT_SOURCE_DIR})
  set_tests_properties(spec_refs PROPERTIES SKIP_RETURN_CODE 77)
endif()
