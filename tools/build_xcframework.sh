#!/usr/bin/env bash
# tools/build_xcframework.sh - Build an interpreter-only (EMBER_NO_JIT)
# ember.xcframework for iOS device (arm64) and iOS Simulator (arm64 + x86_64)
# exposing the GA-EMBED-02 C ABI (include/ember/ember.h) as module CEmber.
#
# Must be run on macOS with Xcode command-line tools installed.
#
# Usage:
#   tools/build_xcframework.sh [options]
#
# Options:
#   --out PATH            Output XCFramework path
#                         (default: bindings/swift/ember.xcframework)
#   --build-dir PATH      CMake intermediate build directory
#                         (default: build/ios-xcframework)
#   --ios-min VERSION     Minimum iOS deployment target (default: 14.0)
#   --build-type TYPE     CMake build type (default: Release)
#   --jobs N              Parallel build jobs (default: host CPU count)
#   --skip-no-jit-check   Skip symbol audit for forbidden JIT/exec-memory refs
#   --clean               Remove --build-dir and --out before building
#   -h, --help            Show this help text and exit
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/bindings/swift/ember.xcframework"
BUILD_DIR="$ROOT/build/ios-xcframework"
IOS_MIN="14.0"
BUILD_TYPE="Release"
JOBS="$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 2)"
SKIP_NO_JIT_CHECK=0
CLEAN=0

usage() {
    sed -n '2,21p' "$0" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
    case "$1" in
        --out)
            [ $# -ge 2 ] || { echo "error: --out requires a path" >&2; exit 2; }
            OUT="$2"; shift 2 ;;
        --build-dir)
            [ $# -ge 2 ] || { echo "error: --build-dir requires a path" >&2; exit 2; }
            BUILD_DIR="$2"; shift 2 ;;
        --ios-min)
            [ $# -ge 2 ] || { echo "error: --ios-min requires a version" >&2; exit 2; }
            IOS_MIN="$2"; shift 2 ;;
        --build-type)
            [ $# -ge 2 ] || { echo "error: --build-type requires a build type" >&2; exit 2; }
            BUILD_TYPE="$2"; shift 2 ;;
        --jobs)
            [ $# -ge 2 ] || { echo "error: --jobs requires a number" >&2; exit 2; }
            JOBS="$2"; shift 2 ;;
        --skip-no-jit-check)
            SKIP_NO_JIT_CHECK=1; shift ;;
        --clean)
            CLEAN=1; shift ;;
        -h|--help)
            usage; exit 0 ;;
        *)
            echo "error: unknown argument '$1'" >&2
            usage >&2
            exit 2 ;;
    esac
done

if [ "$(uname -s)" != "Darwin" ]; then
    echo "error: tools/build_xcframework.sh requires macOS with Xcode (detected $(uname -s))" >&2
    exit 1
fi

for tool in cmake xcodebuild xcrun libtool lipo; do
    command -v "$tool" >/dev/null 2>&1 || {
        echo "error: required tool '$tool' not found in PATH" >&2
        exit 1
    }
done

GENERATOR="Unix Makefiles"
if command -v ninja >/dev/null 2>&1; then
    GENERATOR="Ninja"
fi

if [ "$CLEAN" -eq 1 ]; then
    rm -rf "$BUILD_DIR" "$OUT"
fi

mkdir -p "$BUILD_DIR"
STAGE_DIR="$BUILD_DIR/staging"
rm -rf "$STAGE_DIR"
mkdir -p "$STAGE_DIR/headers/ember" "$STAGE_DIR/iphoneos" "$STAGE_DIR/iphonesimulator"

# Stage public header at canonical ember/ember.h plus an umbrella ember.h and
# Clang module map so both `#include "ember/ember.h"` and `import CEmber` work.
cp "$ROOT/include/ember/ember.h" "$STAGE_DIR/headers/ember/ember.h"
cat > "$STAGE_DIR/headers/ember.h" <<'EOF'
#ifndef EMBER_UMBRELLA_H
#define EMBER_UMBRELLA_H

#include "ember/ember.h"

#endif /* EMBER_UMBRELLA_H */
EOF
cat > "$STAGE_DIR/headers/module.modulemap" <<'EOF'
module CEmber {
    umbrella header "ember.h"
    export *
    link "c++"
}
EOF

find_static_lib() {
    local bdir="$1"
    local name="$2"
    if [ -f "$bdir/lib${name}.a" ]; then
        printf '%s\n' "$bdir/lib${name}.a"
    elif [ -f "$bdir/$BUILD_TYPE/lib${name}.a" ]; then
        printf '%s\n' "$bdir/$BUILD_TYPE/lib${name}.a"
    else
        echo "error: static library lib${name}.a not found under $bdir" >&2
        exit 1
    fi
}

check_darwin_no_jit() {
    local lib="$1"
    local mode="${2:-strict}"
    local nm_bin
    nm_bin="$(xcrun --find nm)"
    # Check both unprefixed and Mach-O leading-underscore symbol names.
    # mode=strict matches tools/ci/check_no_jit.sh (used for libember.a,
    # libember_ed25519.a, and libember_c_api.a).
    # mode=merged omits mmap/mprotect/munmap because libember_frontend.a
    # contains list_store.cpp's RW-only GuardAlloc test allocator (never PROT_EXEC).
    local pattern
    if [ "$mode" = "merged" ]; then
        pattern='(^|[[:space:]])_?(VirtualAlloc|VirtualProtect|VirtualFree|pthread_jit_write_protect_np|sys_icache_invalidate|MAP_JIT|ember_call_void_thunk|ember_call_i64_thunk|ember_call_i64_i64_thunk|ember_keyed_void_thunk|ember_keyed_i64_thunk|ember_keyed_i64_i64_thunk)([[:space:]]|$)'
    else
        pattern='(^|[[:space:]])_?(mmap|mprotect|munmap|VirtualAlloc|VirtualProtect|VirtualFree|pthread_jit_write_protect_np|sys_icache_invalidate|MAP_JIT|ember_call_void_thunk|ember_call_i64_thunk|ember_call_i64_i64_thunk|ember_keyed_void_thunk|ember_keyed_i64_thunk|ember_keyed_i64_i64_thunk)([[:space:]]|$)'
    fi
    local syms bad
    syms="$("$nm_bin" -u "$lib" 2>/dev/null; "$nm_bin" -g --defined-only "$lib" 2>/dev/null)"
    bad=$(printf '%s\n' "$syms" | grep -E "$pattern" || true)
    if [ -n "$bad" ]; then
        echo "error: forbidden JIT/exec-memory symbol(s) in $lib:" >&2
        printf '%s\n' "$bad" >&2
        exit 1
    fi
    echo "check_no_jit (darwin/$mode): PASS ($lib)"
}

build_slice() {
    local slice_name="$1"
    local sysroot="$2"
    local arch="$3"
    local out_lib="$4"
    local bdir="$BUILD_DIR/$slice_name"

    echo "==> Building $slice_name (sysroot=$sysroot arch=$arch ios-min=$IOS_MIN)"
    cmake -G "$GENERATOR" -S "$ROOT" -B "$bdir" \
        -DCMAKE_SYSTEM_NAME=iOS \
        -DCMAKE_OSX_SYSROOT="$sysroot" \
        -DCMAKE_OSX_ARCHITECTURES="$arch" \
        -DCMAKE_OSX_DEPLOYMENT_TARGET="$IOS_MIN" \
        -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
        -DEMBER_TARGET_IOS=ON \
        -DEMBER_NO_JIT=ON \
        -DEMBER_BUILD_VST3=OFF \
        -DEMBER_BUILD_LINUX_CONSOLE=OFF

    cmake --build "$bdir" -j "$JOBS" --target \
        ember_ed25519 ember ember_frontend ember_c_api

    local lib_ed25519 lib_ember lib_frontend lib_c_api
    lib_ed25519="$(find_static_lib "$bdir" ember_ed25519)"
    lib_ember="$(find_static_lib "$bdir" ember)"
    lib_frontend="$(find_static_lib "$bdir" ember_frontend)"
    lib_c_api="$(find_static_lib "$bdir" ember_c_api)"

    if [ "$SKIP_NO_JIT_CHECK" -eq 0 ]; then
        check_darwin_no_jit "$lib_ed25519" strict
        check_darwin_no_jit "$lib_ember" strict
        check_darwin_no_jit "$lib_c_api" strict
        if [ -f "$ROOT/tools/ci/check_no_jit.sh" ]; then
            NM="$(xcrun --find nm)" bash "$ROOT/tools/ci/check_no_jit.sh" "$lib_ember"
        fi
    fi

    libtool -static -o "$out_lib" \
        "$lib_ed25519" "$lib_ember" "$lib_frontend" "$lib_c_api"

    if [ "$SKIP_NO_JIT_CHECK" -eq 0 ]; then
        check_darwin_no_jit "$out_lib" merged
    fi
}

DEVICE_LIB="$STAGE_DIR/iphoneos/libember.a"
SIM_ARM64_LIB="$STAGE_DIR/iphonesimulator/libember-arm64.a"
SIM_X64_LIB="$STAGE_DIR/iphonesimulator/libember-x86_64.a"
SIM_FAT_LIB="$STAGE_DIR/iphonesimulator/libember.a"

# Build each architecture in its own CMake directory so target probes
# (e.g. EMBER_TARGET_IS_AARCH64) never share cached results across archs.
build_slice "iphoneos-arm64"         "iphoneos"        "arm64"  "$DEVICE_LIB"
build_slice "iphonesimulator-arm64"  "iphonesimulator" "arm64"  "$SIM_ARM64_LIB"
build_slice "iphonesimulator-x86_64" "iphonesimulator" "x86_64" "$SIM_X64_LIB"

echo "==> Creating universal simulator archive (arm64 + x86_64)"
xcrun lipo -create "$SIM_ARM64_LIB" "$SIM_X64_LIB" -output "$SIM_FAT_LIB"

echo "==> Packaging XCFramework at $OUT"
rm -rf "$OUT"
mkdir -p "$(dirname "$OUT")"
xcodebuild -create-xcframework \
    -library "$DEVICE_LIB" -headers "$STAGE_DIR/headers" \
    -library "$SIM_FAT_LIB" -headers "$STAGE_DIR/headers" \
    -output "$OUT"

echo "==> Done: $OUT"
xcrun lipo -info "$DEVICE_LIB" "$SIM_FAT_LIB"
