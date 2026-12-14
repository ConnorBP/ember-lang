# console/linux/toolchain-aarch64-rk3326.cmake
# CMake cross-compilation toolchain for Rockchip RK3326 Linux handhelds
# (R36S, RG36, RG351MP, RGB20S, ANS13 — quad-core ARM Cortex-A35, aarch64-linux-gnu).
#
# Usage (headless or with arm64 SDL2 sysroot if installed):
#   cmake -G Ninja \
#     -DCMAKE_TOOLCHAIN_FILE=console/linux/toolchain-aarch64-rk3326.cmake \
#     -DCMAKE_BUILD_TYPE=Release \
#     -DEMBER_BUILD_VST3=OFF \
#     -DEMBER_BUILD_LINUX_CONSOLE=ON \
#     -B build_aarch64

set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_LIBRARY_ARCHITECTURE aarch64-linux-gnu)

set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)
set(CMAKE_ASM_COMPILER aarch64-linux-gnu-gcc)

# Tune for the Rockchip RK3326 ARMv8-A Cortex-A35 core (R36S / RG36).
set(CMAKE_C_FLAGS_INIT "-mcpu=cortex-a35")
set(CMAKE_CXX_FLAGS_INIT "-mcpu=cortex-a35")

# Keep library/package search strictly scoped to the aarch64 sysroot so CMake never
# accidentally links host x86_64 libraries (such as x86_64 libSDL2).
set(CMAKE_FIND_ROOT_PATH /usr/aarch64-linux-gnu)
if(EXISTS "/usr/lib/aarch64-linux-gnu/cmake/SDL2")
    set(SDL2_DIR "/usr/lib/aarch64-linux-gnu/cmake/SDL2" CACHE PATH "aarch64 SDL2 CMake dir")
    list(APPEND CMAKE_FIND_ROOT_PATH /usr/lib/aarch64-linux-gnu /usr/include/aarch64-linux-gnu)
endif()

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
