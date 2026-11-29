# linux specific target definitions

# Keep the inherited target name stable while exposing the Phase Desk Host product
# name to Linux users and package managers.
set_target_properties(sunshine PROPERTIES OUTPUT_NAME vibepollo)

# Using newer c++ compilers / features on older distros causes runtime dyn link errors.
# CUDA can require an older host compiler than the system C++ compiler (for
# example, GCC 15 for CUDA with GCC 16 on Arch). In that configuration CUDA's
# library search path can make -static-libstdc++ select the older archive and
# leave symbols from system-compiler objects unresolved. Keep libstdc++ dynamic
# whenever CUDA is part of the target so the final link uses the system ABI.
#
# Phase Desk Host: libgcc (the C++ exception unwinder) is static only together with
# libstdc++. A dynamic libstdc++ throws through the system's libgcc_s, which then calls
# the static copy's C personality (__gcc_personality_v0, for C frames built with
# -fexceptions) and that copy's _Unwind_GetGR/SetGR, whose register table was never set
# up; it aborts. The host crashed that way at start-up, in a loop, on 28/11/2026 (CachyOS,
# CUDA build, twice). libstdc++.so already depends on libgcc_s, so linking it statically
# gained nothing.
if(NOT CUDA_FOUND)
    list(APPEND SUNSHINE_EXTERNAL_LIBRARIES -static-libgcc -static-libstdc++)
endif()
