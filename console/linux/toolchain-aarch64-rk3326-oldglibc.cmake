# console/linux/toolchain-aarch64-rk3326-oldglibc.cmake
# CMake cross toolchain for Rockchip RK3326 handhelds whose firmware has an OLD glibc
# (ArkOS / R36S-clone / EmuELEC-style images: Ubuntu 19.10 = glibc 2.30, Debian 10 = 2.28, some older).
#
# Why this exists: the plain toolchain-aarch64-rk3326.cmake links the cross glibc of the build machine
# (glibc 2.36 on Debian bookworm, 2.39 on Ubuntu 24.04). Such a binary asks the device's loader for
# GLIBC_2.34+ symbols (__libc_start_main@GLIBC_2.34, pthread_* ...) and dies at startup with
# "version `GLIBC_2.34' not found" on a 2.28/2.30 firmware. This file builds against a Debian 10 (buster,
# glibc 2.28) arm64 sysroot instead, so the oldest glibc ABI is the one the binary is bound to; every older or equal
# glibc on the device runs it. glibc is backward compatible, never forward.
#
# What it does
#   * compiles and links with --sysroot=<EMBER_AARCH64_SYSROOT>, -mcpu=cortex-a35;
#   * libstdc++ headers are configured for glibc 2.36: console/linux/oldglibc-include/bits/c++config.h switches off the post-2.28 features;
#   * -nostdinc plus an explicit include list: this Debian cross gcc hard-wires /usr/aarch64-linux-gnu/include (the
#     build machine's glibc headers) AHEAD of the sysroot, and the startfiles/-L the same way. The sysroot headers, -L and
#     crt files are forced first so no newer glibc symbol version can leak in;
#   * links libstdc++ and libgcc STATICALLY (the device's libstdc++ is older or absent): no GLIBCXX/CXXABI needs;
#   * defines EMBER_GLIBC_COMPAT=ON: the root CMakeLists compiles console/linux/glibc_compat.c into the Pocket binaries.
#     The build machine's static libstdc++.a (gcc 12) references __libc_single_threaded (glibc 2.32) and arc4random
#     (glibc 2.36), which a 2.28 libc lacks; the shim defines both (see glibc_compat.c);
#   * SDL2 comes from the sysroot's libsdl2-dev (2.0.9). SDL2 is the ONE shared library kept dynamic: the device loads its own.
#     SDL2's own dependencies (X11, pulse, alsa ...) are not in the sysroot and not needed to link (--allow-shlib-undefined).
#
# Sysroot: a Debian buster arm64 tree (libc6, libc6-dev, linux-libc-dev, libgcc1, libsdl2-2.0-0, libsdl2-dev) with absolute
# symlinks made relative. Default location below; override with -DEMBER_AARCH64_SYSROOT=/path or the same-named env var.
# The recipe for building it is in docs/ROADMAP.md (Ember Pocket on the Gaminja ANS13) and in the sysroot's README.txt.
#
# Build needs: qemu-aarch64 (qemu-user). The console's music filters are made at build time by ember_aot (examples/filter_plugin/aot), an
# arm64 program that the build runs under `qemu-aarch64 -cpu cortex-a35 -L <sysroot>`; with no qemu the configure step stops and says so.
#
# Usage:
#   cmake -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=console/linux/toolchain-aarch64-rk3326-oldglibc.cmake \
#     -DCMAKE_BUILD_TYPE=Release -DEMBER_BUILD_VST3=OFF -DEMBER_BUILD_LINUX_CONSOLE=ON \
#     -B build_ans13
#   cmake --build build_ans13 --target ember_pocket_native
#   qemu-aarch64 -cpu cortex-a35 -L <sysroot> build_ans13/ember_pocket_native --headless ...

if(NOT DEFINED EMBER_AARCH64_SYSROOT)
    if(DEFINED ENV{EMBER_AARCH64_SYSROOT})
        set(EMBER_AARCH64_SYSROOT "$ENV{EMBER_AARCH64_SYSROOT}")
    else()
        set(EMBER_AARCH64_SYSROOT "$ENV{HOME}/sysroots/debian-buster-arm64")
    endif()
endif()
if(NOT EXISTS "${EMBER_AARCH64_SYSROOT}/usr/include/stdio.h" OR NOT EXISTS "${EMBER_AARCH64_SYSROOT}/lib/aarch64-linux-gnu/libc.so.6")
    message(FATAL_ERROR "EMBER_AARCH64_SYSROOT='${EMBER_AARCH64_SYSROOT}' is not a Debian arm64 sysroot (no usr/include/stdio.h or lib/aarch64-linux-gnu/libc.so.6). "
                        "Build the glibc 2.28 sysroot first; see the header of this file.")
endif()
set(EMBER_AARCH64_SYSROOT "${EMBER_AARCH64_SYSROOT}" CACHE PATH "arm64 sysroot with the OLDEST glibc the port must run on" FORCE)
# try_compile (compiler checks) re-reads this file in a nested project: hand it the sysroot too.
list(APPEND CMAKE_TRY_COMPILE_PLATFORM_VARIABLES EMBER_AARCH64_SYSROOT)

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_LIBRARY_ARCHITECTURE aarch64-linux-gnu)
set(CMAKE_SYSROOT "${EMBER_AARCH64_SYSROOT}")

set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)
set(CMAKE_ASM_COMPILER aarch64-linux-gnu-gcc)

# Ask the compiler for its own header search list and keep everything except the build machine's glibc include dir
# (/usr/aarch64-linux-gnu/include itself; its c++/ subdirectory is libstdc++, which we want and which has no glibc ABI in it).
function(_ember_oldglibc_system_includes out_var compiler lang)
    execute_process(COMMAND ${compiler} -x ${lang} -E -v /dev/null
                    ERROR_VARIABLE _v OUTPUT_QUIET RESULT_VARIABLE _rc)
    if(NOT _rc EQUAL 0)
        message(FATAL_ERROR "cannot run ${compiler} to read its include search list")
    endif()
    string(REGEX REPLACE "^.*#include <\\.\\.\\.> search starts here:\n(.*)\nEnd of search list\\..*$" "\\1" _list "${_v}")
    string(REPLACE "\n" ";" _list "${_list}")
    set(_keep "")
    foreach(_d IN LISTS _list)
        string(STRIP "${_d}" _d)
        if(_d STREQUAL "")
            continue()
        endif()
        get_filename_component(_real "${_d}" REALPATH)
        # Drop the build machine's libc headers: <dir>/include is the host glibc, <dir>/include/c++/... is libstdc++.
        if(_real MATCHES "/aarch64-linux-gnu/include$" AND NOT _real MATCHES "^${EMBER_AARCH64_SYSROOT}")
            continue()
        endif()
        if(_real MATCHES "^${EMBER_AARCH64_SYSROOT}" OR _real MATCHES "^/usr/include" OR _real MATCHES "^/usr/local/include")
            continue()   # the sysroot's own dirs are added explicitly below, in a fixed order
        endif()
        list(APPEND _keep "${_real}")
    endforeach()
    set(${out_var} "${_keep}" PARENT_SCOPE)
endfunction()
_ember_oldglibc_system_includes(_ember_cxx_inc "${CMAKE_CXX_COMPILER}" c++)
_ember_oldglibc_system_includes(_ember_c_inc "${CMAKE_C_COMPILER}" c)

set(_ember_sysroot_inc "${EMBER_AARCH64_SYSROOT}/usr/include/aarch64-linux-gnu" "${EMBER_AARCH64_SYSROOT}/usr/include")
# console/linux/oldglibc-include/bits/c++config.h goes FIRST so its #include_next reaches libstdc++'s own header and then switches
# off the glibc>=2.30 features (pthread_mutex_clocklock ...) that a 2.28 sysroot lacks.
set(_ember_cxx_isys "")
foreach(_d "${CMAKE_CURRENT_LIST_DIR}/oldglibc-include" ${_ember_cxx_inc} ${_ember_sysroot_inc})
    string(APPEND _ember_cxx_isys " -isystem ${_d}")
endforeach()
set(_ember_c_isys "")
foreach(_d IN LISTS _ember_c_inc _ember_sysroot_inc)
    string(APPEND _ember_c_isys " -isystem ${_d}")
endforeach()

# crt1.o/crti.o/crtn.o and libc.so must come from the sysroot, not the build machine's /usr/aarch64-linux-gnu/lib
# (which this gcc searches first): -B for the startfiles, -L for the libraries.
#
# libgcc_eh.a: the cross gcc 12's static unwinder calls _dl_find_object (glibc 2.35), which does not exist on an old firmware and
# cannot be faked cheaply (C++ exception unwinding depends on it). Debian buster's gcc 8.3 libgcc_eh.a (same _Unwind_* ABI) uses
# dl_iterate_phdr (glibc 2.2.4) instead. It sits alone in <sysroot>/usr/lib/ember-gcc8-eh so -L finds it BEFORE gcc 12's, while libgcc.a
# (outline atomics etc.) still comes from gcc 12.
set(_ember_libdirs "-B${EMBER_AARCH64_SYSROOT}/usr/lib/aarch64-linux-gnu/ -L${EMBER_AARCH64_SYSROOT}/usr/lib/ember-gcc8-eh -L${EMBER_AARCH64_SYSROOT}/lib/aarch64-linux-gnu -L${EMBER_AARCH64_SYSROOT}/usr/lib/aarch64-linux-gnu")
if(NOT EXISTS "${EMBER_AARCH64_SYSROOT}/usr/lib/ember-gcc8-eh/libgcc_eh.a")
    message(FATAL_ERROR "missing ${EMBER_AARCH64_SYSROOT}/usr/lib/ember-gcc8-eh/libgcc_eh.a (libgcc_eh.a from Debian buster libgcc-8-dev 8.3.0-6)")
endif()

set(CMAKE_C_FLAGS_INIT "-mcpu=cortex-a35 -nostdinc${_ember_c_isys}")
set(CMAKE_CXX_FLAGS_INIT "-mcpu=cortex-a35 -nostdinc${_ember_cxx_isys}")
set(CMAKE_ASM_FLAGS_INIT "-mcpu=cortex-a35")
# -pthread: glibc 2.28 keeps pthread_* in libpthread (2.34+ merged them into libc), and libstdc++.a needs them even where the project
# does not link Threads. -static-libstdc++/-static-libgcc: no GLIBCXX/CXXABI/GCC_ needs. --allow-shlib-undefined: libSDL2's own NEEDED libs (X11, pulse,
# alsa, wayland ...) are not in the sysroot; the device has them. --as-needed keeps NEEDED to what is really used.
set(_ember_link "-pthread -static-libstdc++ -static-libgcc ${_ember_libdirs} -Wl,--allow-shlib-undefined -Wl,--as-needed")
set(CMAKE_EXE_LINKER_FLAGS_INIT "${_ember_link}")
set(CMAKE_SHARED_LINKER_FLAGS_INIT "${_ember_link}")
set(CMAKE_MODULE_LINKER_FLAGS_INIT "${_ember_link}")

# Consumed by the root CMakeLists.txt: compile console/linux/glibc_compat.c into the Pocket executables, and find SDL2 in the
# sysroot with our own config (the Debian 2.0.9 sdl2-config.cmake hard-codes /usr/include/SDL2, i.e. the build machine's x86 headers).
set(EMBER_GLIBC_COMPAT ON CACHE BOOL "link console/linux/glibc_compat.c (old-glibc shim)" FORCE)
set(SDL2_DIR "${CMAKE_CURRENT_LIST_DIR}/sdl2-sysroot" CACHE PATH "SDL2 config for the old-glibc sysroot" FORCE)

# Search ONLY the sysroot for libraries/packages; tools (cmake, python) from the host.
set(CMAKE_FIND_ROOT_PATH "${EMBER_AARCH64_SYSROOT}")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE BOTH)
