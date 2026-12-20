# SPDX-License-Identifier: MIT
#
# The fkc plugin for VLC 3.0: libfkc_plugin.so, with libfkc linked in
# statically. Needs VLC's plugin development files (pkg-config vlc-plugin).
cmake_minimum_required(VERSION 3.16)
project(fkc_vlc VERSION 1.2.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(VLC REQUIRED IMPORTED_TARGET vlc-plugin)
# VLC 4 changed the module API; this plugin is written for 3.0.x.
if(VLC_VERSION VERSION_LESS 3.0 OR NOT VLC_VERSION VERSION_LESS 4.0)
  message(FATAL_ERROR "the fkc plugin needs VLC 3.0.x (found ${VLC_VERSION})")
endif()

# Where `cmake --install` puts the plugin: VLC's own demux directory by
# default (needs root); set it to e.g. ~/.local/lib/vlc/plugins for a
# per-user install (see README.md).
pkg_get_variable(VLC_PLUGINS_DIR vlc-plugin pluginsdir)
set(FKC_VLC_PLUGIN_DIR "${VLC_PLUGINS_DIR}/demux"
    CACHE PATH "Directory the plugin is installed into")

# libfkc: the static library only. EXCLUDE_FROM_ALL keeps its targets out of
# the default build and its install rules (library, header) out of ours.
set(FKC_BUILD_SHARED OFF)
set(FKC_BUILD_CLI OFF)
set(FKC_BUILD_TESTS OFF)
add_subdirectory(../libfkc libfkc EXCLUDE_FROM_ALL)

# VLC loads plugins named lib<module>_plugin.so.
add_library(fkc_plugin MODULE fkc_demux.c)
target_compile_definitions(fkc_plugin PRIVATE MODULE_STRING="fkc")
target_compile_options(fkc_plugin PRIVATE -Wall -Wextra)
target_link_libraries(fkc_plugin PRIVATE PkgConfig::VLC fkc_static)
# Export only VLC's entry points (vlc_entry*), not the fkc_* API of the
# static libfkc, so that the plugin cannot clash with another copy of libfkc.
set_target_properties(fkc_plugin PROPERTIES C_VISIBILITY_PRESET hidden)
if(APPLE)
  target_link_options(fkc_plugin PRIVATE "LINKER:-exported_symbol,_vlc_entry*")
else()
  target_link_options(fkc_plugin PRIVATE "LINKER:--exclude-libs,ALL")
endif()

install(TARGETS fkc_plugin LIBRARY DESTINATION "${FKC_VLC_PLUGIN_DIR}")
