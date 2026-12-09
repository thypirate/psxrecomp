# psx_ccache_seed.cmake — build against a compiler cache prepared on another machine.
#
# A title's build kit can ship a ccache directory filled by its CI with every
# object that does not come from the player's disc or BIOS (runtime, launcher,
# shared cores, third-party libraries), compiled with the kit's exact flags.
# Pointing PSXRECOMP_CCACHE_SEED_DIR at it turns those compiles into cache hits,
# so a player's first build compiles little more than the generated game C.
#
# The cache is only reusable if nothing machine-specific reaches the hashed
# compile line, so this mode:
#   - sets CCACHE_BASEDIR to the project root (ccache then rewrites every
#     absolute path below it, the build directory included, to a relative one);
#   - names the compiler by version and toolchain manifest, not by file mtime
#     (a freshly unpacked toolchain has new mtimes);
#   - leaves system headers (the toolchain's) out of the direct-mode manifest,
#     since the toolchain lives in each user's profile;
#   - joins -isystem to its path and ignores that option, for the same reason:
#     the toolchain's deps/include is an -isystem path in each user's profile.
# A lookup that still misses just compiles; it is never wrong, only slower.
#
# Include before any target is created: a target copies the launcher when it
# is added, and the dependency helpers add targets early.

set(PSXRECOMP_CCACHE_SEED_DIR "" CACHE PATH
    "ccache directory shipped with a build kit (relative paths are from the project root); empty = off")
# Statistics stay off unless asked for: on Windows every ccache call locks the
# shared stats files, and 16 parallel cache hits then queue on those locks
# (505 hits: 19.0 s with statistics, 14.8 s without). A kit's own build script
# turns them on to count hits and misses; the setting is not part of any key.
option(PSXRECOMP_CCACHE_SEED_STATS "Keep ccache statistics in seed mode (slow on Windows)" OFF)

if(NOT PSXRECOMP_CCACHE_SEED_DIR)
    return()
endif()

get_filename_component(_psx_seed_dir "${PSXRECOMP_CCACHE_SEED_DIR}" ABSOLUTE
    BASE_DIR "${CMAKE_SOURCE_DIR}")

set(_psx_seed_hints "")
if(DEFINED ENV{RETCOMM_TOOLCHAIN_DIR} AND NOT "$ENV{RETCOMM_TOOLCHAIN_DIR}" STREQUAL "")
    list(APPEND _psx_seed_hints "$ENV{RETCOMM_TOOLCHAIN_DIR}/bin")
endif()
get_filename_component(_psx_seed_cc_dir "${CMAKE_C_COMPILER}" DIRECTORY)
list(APPEND _psx_seed_hints "${_psx_seed_cc_dir}")
find_program(CCACHE_PROGRAM NAMES ccache ccache.exe HINTS ${_psx_seed_hints})
if(NOT CCACHE_PROGRAM)
    message(STATUS "psxrecomp: ccache seed ${_psx_seed_dir} not used: no ccache on PATH")
    return()
endif()

# Compiler identity: compiler versions plus the toolchain pack's manifest, when
# there is one beside bin/. A different pack misses instead of reusing objects
# built against other headers.
set(_psx_seed_id "${CMAKE_C_COMPILER_ID}-${CMAKE_C_COMPILER_VERSION}-${CMAKE_CXX_COMPILER_VERSION}")
get_filename_component(_psx_seed_manifest "${_psx_seed_cc_dir}/../retcomm-toolchain.json" ABSOLUTE)
if(EXISTS "${_psx_seed_manifest}")
    file(SHA256 "${_psx_seed_manifest}" _psx_seed_manifest_sha)
    string(SUBSTRING "${_psx_seed_manifest_sha}" 0 16 _psx_seed_manifest_sha)
    string(APPEND _psx_seed_id "-pack${_psx_seed_manifest_sha}")
endif()

set(_psx_seed_launcher
    "${CMAKE_COMMAND}" -E env
    "CCACHE_DIR=${_psx_seed_dir}"
    "CCACHE_BASEDIR=${CMAKE_SOURCE_DIR}"
    "CCACHE_NOHASHDIR=1"
    "CCACHE_COMPILERCHECK=string:${_psx_seed_id}"
    "CCACHE_SLOPPINESS=system_headers"
    "CCACHE_IGNOREOPTIONS=-isystem*")
if(NOT PSXRECOMP_CCACHE_SEED_STATS)
    list(APPEND _psx_seed_launcher "CCACHE_NOSTATS=1")
endif()
list(APPEND _psx_seed_launcher "${CCACHE_PROGRAM}")
set(CMAKE_C_COMPILER_LAUNCHER   "${_psx_seed_launcher}" CACHE STRING "compiler launcher (ccache seed)" FORCE)
set(CMAKE_CXX_COMPILER_LAUNCHER "${_psx_seed_launcher}" CACHE STRING "compiler launcher (ccache seed)" FORCE)
# "-isystem<path>" as one argument, so CCACHE_IGNOREOPTIONS drops exactly it.
set(CMAKE_INCLUDE_SYSTEM_FLAG_C   "-isystem")
set(CMAKE_INCLUDE_SYSTEM_FLAG_CXX "-isystem")
message(STATUS "psxrecomp: ccache seed ${_psx_seed_dir} (compiler ${_psx_seed_id})")

unset(_psx_seed_hints)
unset(_psx_seed_cc_dir)
unset(_psx_seed_manifest)
unset(_psx_seed_manifest_sha)
unset(_psx_seed_launcher)
