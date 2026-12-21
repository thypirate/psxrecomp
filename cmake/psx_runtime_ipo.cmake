include_guard(GLOBAL)

option(PSX_RUNTIME_IPO
    "Experimental IPO/LTO for optimized runtime targets (requires supported C/C++ toolchain)"
    OFF)
option(PSX_THINLTO_CACHE
    "With PSX_RUNTIME_IPO on MinGW Clang + LLD: keep a ThinLTO cache in the build tree so relinks reuse unchanged modules"
    ON)

function(psxrecomp_apply_runtime_ipo target)
    # OFF must not alter a parent project's explicit IPO policy or add flags.
    if(NOT PSX_RUNTIME_IPO)
        return()
    endif()
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _psx_ipo_ok OUTPUT _psx_ipo_error LANGUAGES C CXX)
    if(NOT _psx_ipo_ok)
        message(FATAL_ERROR
            "PSX_RUNTIME_IPO=ON was requested, but C/C++ IPO is unsupported.\n"
            "Use a compatible compiler/linker or configure PSX_RUNTIME_IPO=OFF.\n"
            "${_psx_ipo_error}")
    endif()
    # Target/configuration-scoped: do not silently enable IPO in third-party
    # libraries, build helpers, Debug, or custom configurations.
    set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION FALSE)
    set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION_DEBUG FALSE)
    foreach(_psx_ipo_config RELEASE RELWITHDEBINFO MINSIZEREL)
        set_property(TARGET ${target}
            PROPERTY INTERPROCEDURAL_OPTIMIZATION_${_psx_ipo_config} TRUE)
    endforeach()
    message(STATUS "psxrecomp: experimental runtime IPO enabled for ${target} (optimized configurations)")

    # ThinLTO cache: a relink reuses the code generated for modules whose bitcode and
    # options did not change (docs/internal/RUNTIME_IPO_EXPERIMENT.md). Only
    # verified with llvm-mingw's LLD (--thinlto-cache-dir/--thinlto-cache-policy);
    # ELF lld would take the same flags, ld64 and GNU ld spell them differently.
    # CMAKE_<LANG>_COMPILER_LINKER_ID needs CMake 3.29+; older CMake leaves it empty
    # and gets no cache. Same configurations as IPO above. The cache stays in the
    # build tree (never in a kit); LLD prunes it on every link to at most 1 GiB and
    # drops entries unused for a week. Cache misses only cost time.
    if(PSX_THINLTO_CACHE AND MINGW
       AND CMAKE_C_COMPILER_ID STREQUAL "Clang" AND CMAKE_CXX_COMPILER_ID STREQUAL "Clang"
       AND CMAKE_C_COMPILER_LINKER_ID STREQUAL "LLD" AND CMAKE_CXX_COMPILER_LINKER_ID STREQUAL "LLD")
        set(_psx_lto_cache "${CMAKE_BINARY_DIR}/thinlto-cache")
        target_link_options(${target} PRIVATE
            "$<$<CONFIG:Release,RelWithDebInfo,MinSizeRel>:LINKER:--thinlto-cache-dir=${_psx_lto_cache}>"
            "$<$<CONFIG:Release,RelWithDebInfo,MinSizeRel>:LINKER:--thinlto-cache-policy=cache_size_bytes=1g:prune_interval=0s>")
        message(STATUS "psxrecomp: ThinLTO cache for ${target}: ${_psx_lto_cache} (PSX_THINLTO_CACHE=OFF disables)")
    endif()
endfunction()
