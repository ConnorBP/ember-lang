#!/usr/bin/env bash
# console/linux/test_qemu_aarch64.sh - Cross-compile and validate Ember Pocket for
# Rockchip RK3326 handhelds (R36S, RG36, RG351MP, RGB20S, ANS13 — ARM Cortex-A35 aarch64)
# using QEMU user-mode emulation (`qemu-aarch64 -cpu cortex-a35`).
#
# Usage:
#   bash console/linux/test_qemu_aarch64.sh [options]
#
# Options:
#   --build-dir DIR       Build directory (default: <repo>/build_aarch64_qemu)
#   --compare-native BIN  Also compare aarch64 Cortex-A35 frame hashes against a native host binary
#   --artifacts-dir DIR   Save captured 3x PPM frames from the QEMU live run
#   --keep-build          Do not delete temporary build dir if created automatically
#   --headless-only       Force -DEMBER_LINUX_HEADLESS_ONLY=ON even if arm64 SDL2 is installed
#   --help                Show this help
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD_DIR=""
COMPARE_NATIVE=""
ARTIFACTS_DIR=""
KEEP_BUILD=0
HEADLESS_ONLY=0
AUTO_BUILD_DIR=0

while [ $# -gt 0 ]; do
    case "$1" in
        --build-dir)
            BUILD_DIR="${2:-}"
            shift 2
            ;;
        --compare-native)
            COMPARE_NATIVE="${2:-}"
            shift 2
            ;;
        --artifacts-dir)
            ARTIFACTS_DIR="${2:-}"
            shift 2
            ;;
        --keep-build)
            KEEP_BUILD=1
            shift
            ;;
        --headless-only)
            HEADLESS_ONLY=1
            shift
            ;;
        --help|-h)
            sed -n '2,15p' "$0" | sed 's/^# \{0,1\}//'
            exit 0
            ;;
        *)
            echo "error: unknown argument '$1'" >&2
            exit 2
            ;;
    esac
done

# 1. Verify cross-compiler and QEMU prerequisites.
MISSING=()
if ! command -v aarch64-linux-gnu-g++ >/dev/null 2>&1; then
    MISSING+=("g++-aarch64-linux-gnu")
fi
QEMU_BIN=""
if command -v qemu-aarch64 >/dev/null 2>&1; then
    QEMU_BIN="$(command -v qemu-aarch64)"
elif command -v qemu-aarch64-static >/dev/null 2>&1; then
    QEMU_BIN="$(command -v qemu-aarch64-static)"
else
    MISSING+=("qemu-user")
fi
if [ "${#MISSING[@]}" -gt 0 ]; then
    echo "error: missing required tool(s) for RK3326 aarch64 QEMU validation: ${MISSING[*]}" >&2
    echo "Install on Debian/Ubuntu with:" >&2
    echo "  sudo apt-get update && sudo apt-get install -y ${MISSING[*]}" >&2
    echo "For full SDL2 aarch64 handheld builds, also enable arm64 multiarch:" >&2
    echo "  sudo dpkg --add-architecture arm64 && sudo apt-get update && sudo apt-get install -y libsdl2-dev:arm64" >&2
    exit 1
fi

SYSROOT="/usr/aarch64-linux-gnu"
if [ ! -d "$SYSROOT" ]; then
    echo "error: expected aarch64 sysroot at $SYSROOT (from g++-aarch64-linux-gnu)" >&2
    exit 1
fi

QEMU_CPU="cortex-a35"
CPU_LIST="$("$QEMU_BIN" -cpu help 2>/dev/null || true)"
if ! printf '%s\n' "$CPU_LIST" | grep -qw "cortex-a35"; then
    echo "warning: $QEMU_BIN does not list cortex-a35; falling back to -cpu max" >&2
    QEMU_CPU="max"
fi

if [ -z "$BUILD_DIR" ]; then
    BUILD_DIR="$(mktemp -d "${TMPDIR:-/tmp}/ember_aarch64_qemu.XXXXXX")"
    AUTO_BUILD_DIR=1
fi
cleanup() {
    if [ "$AUTO_BUILD_DIR" -eq 1 ] && [ "$KEEP_BUILD" -eq 0 ]; then
        rm -rf "$BUILD_DIR"
    fi
}
trap cleanup EXIT

echo "== [1/5] Cross-compiling Ember Pocket for RK3326 (aarch64 Cortex-A35)"
echo "  compiler : $(aarch64-linux-gnu-g++ --version | head -n 1)"
echo "  emulator : $QEMU_BIN ($("$QEMU_BIN" --version | head -n 1)), -cpu $QEMU_CPU"
echo "  sysroot  : $SYSROOT"

CMAKE_EXTRA=()
if [ "$HEADLESS_ONLY" -eq 1 ]; then
    CMAKE_EXTRA+=(-DEMBER_LINUX_HEADLESS_ONLY=ON)
fi

cmake -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$REPO_ROOT/console/linux/toolchain-aarch64-rk3326.cmake" \
    -DCMAKE_BUILD_TYPE=Release \
    -DEMBER_BUILD_VST3=OFF \
    -DEMBER_BUILD_LINUX_CONSOLE=ON \
    -DEMBER_REQUIRE_JIT_HOST=ON \
    "${CMAKE_EXTRA[@]}" \
    -S "$REPO_ROOT" \
    -B "$BUILD_DIR"

cmake --build "$BUILD_DIR" -j "$(nproc)" \
    --target ember_pocket_native console_bootloader_test ember_cli

NATIVE_BIN="$BUILD_DIR/ember_pocket_native"
BOOT_TEST_BIN="$BUILD_DIR/console_bootloader_test"
CLI_BIN="$BUILD_DIR/ember_cli"

echo "== [2/5] Verifying ELF architecture is ARM aarch64"
for bin in "$NATIVE_BIN" "$BOOT_TEST_BIN" "$CLI_BIN"; do
    if command -v readelf >/dev/null 2>&1; then
        ARCH_LINE="$(readelf -h "$bin" | grep -i 'Machine:')"
        echo "  $(basename "$bin"): $ARCH_LINE"
        echo "$ARCH_LINE" | grep -qi "AArch64" || {
            echo "error: $bin is not an AArch64 ELF binary!" >&2
            exit 1
        }
    elif command -v file >/dev/null 2>&1; then
        FILE_LINE="$(file "$bin")"
        echo "  $FILE_LINE"
        echo "$FILE_LINE" | grep -qi "aarch64" || {
            echo "error: $bin is not an AArch64 ELF binary!" >&2
            exit 1
        }
    fi
done

if [ -e "/lib/ld-linux-aarch64.so.1" ] && [ -d "/usr/lib/aarch64-linux-gnu" ]; then
    # Host has multiarch arm64 runtime (/lib/ld-linux-aarch64.so.1 matches
    # /usr/lib/aarch64-linux-gnu/libc.so.6 and libSDL2-2.0.so.0); avoid mixing
    # libc6-arm64-cross ld.so with multiarch libc.so.6.
    QEMU_CMD="$QEMU_BIN -cpu $QEMU_CPU"
else
    # Coherent cross runtime: ld.so AND libc/libstdc++ both from $SYSROOT.
    # NEVER plain `-L $SYSROOT`: the guest loader then falls back to the host's
    # multiarch libc (version skew vs the cross libc) -> pthread stack-cache
    # spin at startup (rc 124).
    QEMU_CMD="$QEMU_BIN -cpu $QEMU_CPU -L $SYSROOT -E LD_LIBRARY_PATH=$SYSROOT/lib"
fi
export EMBER_RUNNER="$QEMU_CMD"

echo "== [3/5] Running console_bootloader_test under QEMU ($QEMU_CPU)"
# shellcheck disable=SC2086
$QEMU_CMD "$BOOT_TEST_BIN"

# ember_cli native-JIT smoke. A mixed runtime (sysroot ld.so + multiarch libc)
# makes pthread_create spin forever at startup with NO output, so every run is
# under a hard timeout and failures print captured stderr.
echo "== [3b] ember_cli native-JIT smoke under QEMU ($QEMU_CPU)"
CLI_TMO="${EMBER_QEMU_CLI_TIMEOUT:-120}"
qemu_cli() {  # qemu_cli <expected_rc> <label> <ember_cli args...>
    local want="$1" label="$2" err rc; shift 2
    set +e
    # shellcheck disable=SC2086
    err="$(timeout -k 5 "$CLI_TMO" $QEMU_CMD "$CLI_BIN" "$@" 2>&1 >/dev/null)"
    rc=$?
    set -e
    if [ "$rc" -ne "$want" ]; then
        echo "error: aarch64 ember_cli $label rc=$rc (expected $want; 124/137 = hang/kill; check for a mixed ld.so/libc sysroot)" >&2
        printf '%s\n' "$err" | tail -20 >&2
        exit 1
    fi
    echo "  ember_cli $label: exit $rc ok"
}
OPTV="$REPO_ROOT/tests/lang/optimization_validation.ember"
qemu_cli 0   "--help"                               --help
qemu_cli 109 "run hello.ember"                      run "$REPO_ROOT/hello.ember"
qemu_cli 177 "optimization_validation (no passes)"  run "$OPTV" --fn main
qemu_cli 177 "optimization_validation (--passes)"   run "$OPTV" --fn main \
    --passes constprop,forward,copyprop,instcombine,dce,licm,dse
qemu_cli 32  "coroutine (valid_coroutine_basic)"    run "$REPO_ROOT/tests/lang/valid_coroutine_basic.ember" --fn main
qemu_cli 70  "trap (runtime_trap_div_zero)"         run "$REPO_ROOT/tests/lang/runtime_trap_div_zero.ember" --fn main

echo "== [4/5] Running test_headless.sh under QEMU ($QEMU_CPU)"
bash "$REPO_ROOT/console/linux/test_headless.sh" "$NATIVE_BIN"

echo "== [5/6] Running test_live_run.sh (all 12 shipped carts + aarch64 PortMaster zip) under QEMU ($QEMU_CPU)"
LIVE_ARGS=()
if [ -n "$ARTIFACTS_DIR" ]; then
    LIVE_ARGS+=(--artifacts-dir "$ARTIFACTS_DIR")
fi
bash "$REPO_ROOT/console/linux/test_live_run.sh" "$NATIVE_BIN" "${LIVE_ARGS[@]}"

echo "== [6/6] Running test_market_live.sh (Market sync, signed updates, .epsav & Global Scoreboard) under QEMU ($QEMU_CPU)"
bash "$REPO_ROOT/console/linux/test_market_live.sh" "$NATIVE_BIN"

echo "== [shell] Running pocket_shell_test (integer border layout, hit test, PointerSet, float fit_shell sweeps) under QEMU ($QEMU_CPU)"
cmake --build "$BUILD_DIR" -j "$(nproc)" --target pocket_shell_test
$QEMU_CMD "$BUILD_DIR/pocket_shell_test" --repo "$REPO_ROOT"

echo "== [display] Running pocket_display_test (GL-free display core: LUT, blur weights, cell gap, ladder, pass plan) under QEMU ($QEMU_CPU)"
cmake --build "$BUILD_DIR" -j "$(nproc)" --target pocket_display_test
$QEMU_CMD "$BUILD_DIR/pocket_display_test" --repo "$REPO_ROOT"

echo "== [kern] Running kern_test (the NEON row routines against their plain twins) under QEMU ($QEMU_CPU), and the no-fused-operation check on our own objects"
# pocket_audio_test is built here too: a headless-only cross build has no pocket_sdl.cpp, so the sound code (pocket_audio.hpp) is checked through it.
cmake --build "$BUILD_DIR" -j "$(nproc)" --target kern_test pocket_audio_test
$QEMU_CMD "$BUILD_DIR/kern_test"
$QEMU_CMD "$BUILD_DIR/pocket_audio_test"
bash "$REPO_ROOT/tools/check_no_fma.sh" --selftest
NOFMA_DIRS=()
for d in ember ember_frontend ember_ext_math ember_ext_mat ember_ext_quat ember_ext_vec ember_console_core ember_pocket_display ember_pocket_native pocket_audio_test; do
    [ -d "$BUILD_DIR/CMakeFiles/$d.dir" ] && NOFMA_DIRS+=("$BUILD_DIR/CMakeFiles/$d.dir")
done
bash "$REPO_ROOT/tools/check_no_fma.sh" "${NOFMA_DIRS[@]}"

echo "== [halo] Running halo_cpu_test (the halo on the processor: NEON against its plain twin, both against the first version) under QEMU ($QEMU_CPU)"
cmake --build "$BUILD_DIR" -j "$(nproc)" --target halo_cpu_test
$QEMU_CMD "$BUILD_DIR/halo_cpu_test" --rounds 40

echo "== [display-gl] Running pocket_display_gl_test (the display shaders on arm64 Mesa llvmpipe, EGL surfaceless) under QEMU ($QEMU_CPU)"
cmake --build "$BUILD_DIR" -j "$(nproc)" --target pocket_display_gl_test
# Exit 77 = no GLES2 context here (CI has no arm64 Mesa): reported as SKIP. EMBER_REQUIRE_GL is deliberately not set.
# These arm64 GL runs are local-only: CI has no arm64 Mesa, so they are never enforced there (the x64 runs are, with EMBER_REQUIRE_GL=1).
# EMBER_QEMU_NO_GL=1 leaves both GL runs out (the release run: SDL for arm64 brings an arm64 Mesa with it there, and an older one rounds the glow another way than the pictures allow).
GL_RC=77
if [ -z "${EMBER_QEMU_NO_GL:-}" ]; then
    set +e
    LIBGL_ALWAYS_SOFTWARE=1 EGL_PLATFORM=surfaceless timeout -k 5 900 $QEMU_CMD "$BUILD_DIR/pocket_display_gl_test" --repo "$REPO_ROOT"
    GL_RC=$?
    set -e
fi
if [ "$GL_RC" -eq 77 ]; then
    echo "SKIP: pocket_display_gl_test found no arm64 GLES2 context under QEMU"
elif [ "$GL_RC" -ne 0 ]; then
    echo "FAIL: pocket_display_gl_test exited $GL_RC under QEMU" >&2
    exit "$GL_RC"
fi

echo "== [display-e2e] Running test_display_gl.sh (the real binary, SDL offscreen + arm64 llvmpipe, window vs DisplayGl) under QEMU ($QEMU_CPU)"
# Only when this build has SDL2 (a headless-only build cannot open a window). Exit 77 = SKIP; EMBER_REQUIRE_GL is not applied.
if [ -n "${EMBER_QEMU_NO_GL:-}" ]; then
    echo "SKIP: test_display_gl.sh (EMBER_QEMU_NO_GL)"
elif grep -aq 'DISPLAY gles2' "$NATIVE_BIN"; then
    set +e
    LIBGL_ALWAYS_SOFTWARE=1 bash "$REPO_ROOT/console/linux/test_display_gl.sh" "$NATIVE_BIN" "$BUILD_DIR/pocket_display_gl_test"
    E2E_RC=$?
    set -e
    if [ "$E2E_RC" -eq 77 ]; then
        echo "SKIP: test_display_gl.sh found no arm64 GLES2 context under QEMU"
    elif [ "$E2E_RC" -ne 0 ]; then
        echo "FAIL: test_display_gl.sh exited $E2E_RC under QEMU" >&2
        exit "$E2E_RC"
    fi
else
    echo "SKIP: this arm64 build has no SDL2 (headless-only); no windowed e2e"
fi

if [ -n "$COMPARE_NATIVE" ] && [ -x "$COMPARE_NATIVE" ]; then
    echo "== [extra] Verifying bit-identical frame hashes: host native vs ARM64 $QEMU_CPU"
    CMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/ember_arch_cmp.XXXXXX")"
    trap 'rm -rf "$CMP_DIR"; cleanup' EXIT
    # way_to GAME: the buttons that lead to a game in the launcher's grid (four a row, the games by name). Worked out from the files, because a new game
    # moves the others: rows written down by hand started other games than they named (2026-12-26).
    way_to() {
        local g i=0 k t=10; WAY=""
        for g in $(cd "$REPO_ROOT/console/carts" && printf '%s\n' *.ember | sed 's/\.ember$//' | grep -v '^launcher$' | LC_ALL=C sort); do
            if [ "$g" = "$1" ]; then
                for ((k = 0; k < i / 4; k++)); do WAY+="$t:8,$((t + 1)):0,"; t=$((t + 4)); done
                for ((k = 0; k < i % 4; k++)); do WAY+="$t:2,$((t + 1)):0,"; t=$((t + 4)); done
                WAY+="$((t + 2)):16,$((t + 3)):0"
                return 0
            fi
            i=$((i + 1))
        done
        echo "error: no game $1 in console/carts" >&2; exit 1
    }
    # GAME, or LABEL=GAME+more buttons|ticks
    for spec in cairnlight glasskey_hall homefire sunward tidewatch updraft warmlings cinder_run lantern_wall ember_pinball ember_brawl romis_castle \
        "romis_castle_hub=romis_castle+100:16,101:0,140:64,141:0,200:0,230:2,330:0|400" spire_flight steamworks; do
        cart="${spec%%=*}"; game="${spec#*=}"; game="${game%%+*}"; ticks=70; more=""
        case "$spec" in *"+"*) more="${spec#*+}"; ticks="${more#*|}"; more=",${more%%|*}" ;; esac
        # CAIRNLIGHT after 20 ticks (three of its own), not 70: its first screen says MAKING THE LAND, and how far the bar is later depends on how fast the
        # store answers, so host and ARM showed two pictures. (The land itself is held equal on every backend by its hashes: cairnlight_land_test.)
        [ "$cart" = cairnlight ] && ticks=20
        way_to "$game"; inp="$WAY$more"
        # Each run gets its own copy of the bundles: the native binary writes <cart>.epsav next to
        # the carts whatever --saves-dir says, so a shared dir would hand the host run's save to the ARM run.
        mkdir -p "$CMP_DIR/host_carts_$cart" "$CMP_DIR/arm_carts_$cart"
        cp "$REPO_ROOT"/console/carts/*.ember "$CMP_DIR/host_carts_$cart/"
        cp "$REPO_ROOT"/console/carts/*.ember "$CMP_DIR/arm_carts_$cart/"
        HOST_OUT="$("$COMPARE_NATIVE" --headless --scripts-dir "$CMP_DIR/host_carts_$cart" \
            --saves-dir "$CMP_DIR/host_$cart" --seed 42 --ticks "$ticks" --input "$inp")"
        # shellcheck disable=SC2086
        ARM_OUT="$($QEMU_CMD "$NATIVE_BIN" --headless --scripts-dir "$CMP_DIR/arm_carts_$cart" \
            --saves-dir "$CMP_DIR/arm_$cart" --seed 42 --ticks "$ticks" --input "$inp")"
        grep -q "^BOOT $game " <<< "$HOST_OUT" || { echo "$HOST_OUT" >&2; echo "error: the buttons did not start $game" >&2; exit 1; }
        HOST_FNV="$(echo "$HOST_OUT" | sed -n 's/.*fb_fnv=\([0-9a-f]\{8\}\).*/\1/p')"
        ARM_FNV="$(echo "$ARM_OUT" | sed -n 's/.*fb_fnv=\([0-9a-f]\{8\}\).*/\1/p')"
        if [ -z "$HOST_FNV" ] || [ "$HOST_FNV" != "$ARM_FNV" ]; then
            echo "error: cross-arch FNV mismatch on $cart (host=$HOST_FNV vs aarch64=$ARM_FNV)" >&2
            exit 1
        fi
        echo "  [parity ok] launcher -> $cart: host=$HOST_FNV == aarch64-$QEMU_CPU=$ARM_FNV"
    done
fi

echo "test_qemu_aarch64: PASS (RK3326 / $QEMU_CPU validated)"
