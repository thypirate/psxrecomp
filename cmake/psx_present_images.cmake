include_guard(GLOBAL)
option(PSX_SHARED_PRESENT_IMAGES "Share completed temporal images with hold-last" ON)
# ON on every platform: the CPU path reads all of VRAM back every frame and waits for the GPU, which on macOS
# (M1, SF3 1440p 16:9 Smooth 60) cut 60 fps to 41-57. The GPU path is plain GL (blit into a pooled R16UI image).
option(PSX_GPU_DISPLAY_HISTORY "Retain forensic VRAM history on the GPU until export" ON)

# Presentation-only ownership: this does not alter simulation or peer identity.
function(psxrecomp_present_images target)
    get_target_property(_profile ${target} PSX_EXECUTION_PROFILE)
    set(_selected 0)
    if(PSX_SHARED_PRESENT_IMAGES AND _profile STREQUAL "ENHANCED")
        set(_selected 1)
    endif()
    target_compile_definitions(${target} PRIVATE PSX_SHARED_PRESENT_IMAGES=${_selected})
    if(PSX_GPU_DISPLAY_HISTORY)
        target_compile_definitions(${target} PRIVATE PSX_GPU_DISPLAY_HISTORY=1)
    endif()
    set_property(TARGET ${target} PROPERTY PSX_SHARED_PRESENT_IMAGES ${_selected})
endfunction()
