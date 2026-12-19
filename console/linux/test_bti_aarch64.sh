#!/usr/bin/env bash
# console/linux/test_bti_aarch64.sh - validate the AArch64 Linux JIT under BTI
# (and PAC) ENFORCEMENT with `qemu-aarch64 -cpu max`.
#
# Usage: bash console/linux/test_bti_aarch64.sh [--build-dir DIR]
#   (default DIR: <repo>/build_bti_aarch64; configured here if missing)
#
# The build must carry the GNU property note: configure with
#   -DCMAKE_{C,CXX,ASM}_FLAGS=-mbranch-protection=standard
# so the hand-written .S files (guarded by __ARM_FEATURE_BTI_DEFAULT) and all C++
# get BTI-marked. This script asserts `readelf -n` shows BTI on ember_cli (fails
# otherwise: without the note -cpu max enforces nothing and the run proves
# nothing; pass --allow-unmarked to run anyway, NON-enforcing, and say so), then runs hello, optimization_validation, an OOB trap, coroutines and
# the lang suite under -cpu max. Coherent glibc runtime only (never plain -L).
#
# Known limitation: the linker ANDs the BTI property over every input, so a
# sysroot whose crt*.o / libgcc / libc_nonshared are NOT BTI-marked (Debian 12
# cross sysroot) yields an unmarked ember_cli, and forcing it with
# -Wl,-z,force-bti makes qemu fault in the unmarked startup/libc code (SIGILL
# before main). Use a BTI-marked sysroot (Ubuntu 22.04+ default) for a real run.
set -euo pipefail
REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD_DIR="$REPO_ROOT/build_bti_aarch64"
ALLOW_UNMARKED=0
while [ $# -gt 0 ]; do
    case "$1" in
        --build-dir) BUILD_DIR="${2:-}"; shift 2 ;;
        --allow-unmarked) ALLOW_UNMARKED=1; shift ;;
        --help|-h) sed -n '2,24p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "error: unknown argument '$1'" >&2; exit 2 ;;
    esac
done
case "$BUILD_DIR" in /*) ;; *) BUILD_DIR="$PWD/$BUILD_DIR" ;; esac

if [ ! -f "$BUILD_DIR/build.ninja" ] && [ ! -f "$BUILD_DIR/Makefile" ]; then
    F="-mbranch-protection=standard"
    cmake -G Ninja -S "$REPO_ROOT" -B "$BUILD_DIR" \
        -DCMAKE_TOOLCHAIN_FILE="$REPO_ROOT/console/linux/toolchain-aarch64-rk3326.cmake" \
        -DCMAKE_BUILD_TYPE=Release -DEMBER_BUILD_VST3=OFF -DEMBER_REQUIRE_JIT_HOST=ON \
        "-DCMAKE_C_FLAGS=$F" "-DCMAKE_CXX_FLAGS=$F" "-DCMAKE_ASM_FLAGS=$F"
fi
cmake --build "$BUILD_DIR" -j "$(nproc)" --target ember_cli

CLI="$BUILD_DIR/ember_cli"
NOTE="$(readelf -n "$CLI" 2>/dev/null | grep -i 'AArch64 feature' || true)"
echo "ember_cli GNU property: ${NOTE:-<none>}"
case "$NOTE" in
    *BTI*) ;;
    *)
        if [ "$ALLOW_UNMARKED" -eq 1 ]; then
            echo "WARNING: ember_cli has no BTI note (unmarked sysroot objects?): NOT enforcing BTI;" \
                 "this only checks the branch-protected build still runs" >&2
        else
            echo "FAIL: ember_cli carries no BTI note; this run would not enforce BTI" >&2; exit 1
        fi ;;
esac

QEMU_ARGS=(-cpu max)
if [ ! -e /lib/ld-linux-aarch64.so.1 ] || [ ! -d /usr/lib/aarch64-linux-gnu ]; then
    QEMU_ARGS+=(-L /usr/aarch64-linux-gnu -E LD_LIBRARY_PATH=/usr/aarch64-linux-gnu/lib)
fi
q() { timeout -k 5 120 qemu-aarch64 "${QEMU_ARGS[@]}" "$@"; }
FAILS=0
expect() {
    local want="$1"; shift
    set +e; q "$@" >/dev/null 2>&1; local rc=$?; set -e
    if [ "$rc" -eq "$want" ]; then echo "  ok   rc=$rc  $*"; else echo "  FAIL rc=$rc (want $want)  $*"; FAILS=$((FAILS+1)); fi
}
cd "$REPO_ROOT"
expect 109 "$CLI" run hello.ember
expect 177 "$CLI" run tests/lang/optimization_validation.ember --fn main
expect 177 "$CLI" run tests/lang/optimization_validation.ember --fn main \
    --passes constprop,forward,copyprop,instcombine,dce,licm,dse
expect 70  "$CLI" run tests/lang/runtime_trap_fix_lower_nested_index_oob.ember
expect 32  "$CLI" run tests/lang/valid_coroutine_basic.ember
expect 66  "$CLI" run tests/lang/valid_coroutine_interleaved.ember
set +e
# ~1020 fixtures in one qemu process under -cpu max (pointer auth and BTI
# emulated); a slow runner reached fixture 982 at 1500 s on 2026-12-18.
OUT="$(timeout -k 5 3600 qemu-aarch64 "${QEMU_ARGS[@]}" "$CLI" test tests/lang --trust-test-flags 2>&1)"; RC=$?
set -e
echo "$OUT" | tail -2
if [ "$RC" -ne 0 ] || ! echo "$OUT" | grep -q ' 0 failed'; then echo "  FAIL lang suite rc=$RC"; FAILS=$((FAILS+1)); fi
if [ "$FAILS" -ne 0 ]; then echo "BTI enforcement run: $FAILS failure(s)"; exit 1; fi
echo "BTI enforcement run: all passed under qemu-aarch64 -cpu max"
