# console/linux/sdl2-sysroot/sdl2-config.cmake - SDL2 for toolchain-aarch64-rk3326-oldglibc.cmake.
# The Debian libsdl2-dev 2.0.9 config hard-codes prefix=/usr (the BUILD machine's x86 headers). This one points at the sysroot
# (EMBER_AARCH64_SYSROOT). It defines the imported target SDL2::SDL2 against the sysroot's libSDL2-2.0.so.0 (soname libSDL2-2.0.so.0).
if(NOT EMBER_AARCH64_SYSROOT)
    set(SDL2_FOUND FALSE)
    return()
endif()
set(_sdl2_lib "${EMBER_AARCH64_SYSROOT}/usr/lib/aarch64-linux-gnu/libSDL2-2.0.so.0")
set(_sdl2_inc "${EMBER_AARCH64_SYSROOT}/usr/include/SDL2")
if(NOT EXISTS "${_sdl2_lib}" OR NOT EXISTS "${_sdl2_inc}/SDL.h")
    set(SDL2_FOUND FALSE)
    return()
endif()
set(SDL2_VERSION "2.0.9")
set(SDL2_INCLUDE_DIRS "${_sdl2_inc}")
set(SDL2_LIBRARIES "${_sdl2_lib}")
if(NOT TARGET SDL2::SDL2)
    add_library(SDL2::SDL2 SHARED IMPORTED)
    set_target_properties(SDL2::SDL2 PROPERTIES
        IMPORTED_LOCATION "${_sdl2_lib}"
        IMPORTED_SONAME "libSDL2-2.0.so.0"
        INTERFACE_INCLUDE_DIRECTORIES "${_sdl2_inc}")
endif()
set(SDL2_FOUND TRUE)
