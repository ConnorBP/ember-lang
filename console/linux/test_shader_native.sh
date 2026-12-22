#!/usr/bin/env bash
# The @shader example carts through the real binary under SDL's offscreen driver on a software EGL device (Mesa llvmpipe):
# the window drawn with the shaders on the GPU (an OpenGL ES 3.0 context) must be byte for byte the window of the same cart drawn by
# the core on the CPU (EMBER_GL_ES2=1 keeps the context out of the shader path). Exit 77 (ctest SKIP) without a software EGL device;
# EMBER_REQUIRE_GL=1 turns the SKIP into a failure. Usage: test_shader_native.sh <ember_pocket_native> <pocket_display_gl_test> <repo>
set -euo pipefail
BIN="${1:-}"; GLTEST="${2:-}"; REPO="${3:-}"
if [ -z "$BIN" ] || [ ! -x "$BIN" ] || [ -z "$GLTEST" ] || [ ! -x "$GLTEST" ] || [ ! -d "$REPO/console/tests/shaders" ]; then
    echo "usage: $0 <ember_pocket_native> <pocket_display_gl_test> <repo>" >&2; exit 2
fi
skip() { if [ "${EMBER_REQUIRE_GL:-0}" = 1 ]; then echo "FAIL (EMBER_REQUIRE_GL=1): would skip: $*" >&2; exit 1; fi; echo "SKIP: $*"; exit 77; }
fail() { echo "FAIL: $*" >&2; exit 1; }
devs="$("$GLTEST" --list-egl-devices 2>&1 || true)"
idx="$(echo "$devs" | sed -n 's/^software=\([0-9][0-9]*\)$/\1/p' | head -n 1)"
[ -n "$idx" ] || skip "no software EGL device"
export SDL_HINT_EGL_DEVICE="$idx" LIBGL_ALWAYS_SOFTWARE=1 SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy
T="$(mktemp -d "${TMPDIR:-/tmp}/ember_shader_e2e.XXXXXX")"
mkdir "$T/scripts" "$T/saves"
FILES=()
cleanup() { for f in "${FILES[@]}"; do rm -f "$f"; done; rmdir "$T/scripts" "$T/saves" "$T" 2>/dev/null || true; }
trap cleanup EXIT
for c in "$REPO"/console/tests/shaders/*.ember; do cp "$c" "$T/scripts/"; FILES+=("$T/scripts/$(basename "$c")"); done
run() {  # run <cart> <out.ppm> [env...]
    local cart="$1" out="$2"; shift 2
    FILES+=("$out")
    env "$@" timeout -k 5 120 "$BIN" --scripts-dir "$T/scripts" --saves-dir "$T/saves" --cart "$cart" --seed 42 --ticks 30 --no-audio \
        --width 640 --height 480 --border handheld --status off --display soft --jit-retry --dump-window-ppm "$out" 2>&1
}
n=0
for f in "$REPO"/console/tests/shaders/*.ember; do
    c="$(basename "$f" .ember)"
    g="$(run "$c" "$T/$c.gpu.ppm" X=1 EMBER_DUMP_WINDOW_GPU=1)" || fail "$c: the GPU run failed: $g"
    echo "$g" | grep -q 'OpenGL ES 2.0 unavailable' && skip "no offscreen OpenGL ES context"
    echo "$g" | grep -q '^SHADER gpu on' || { echo "$g" | grep -q 'shader: the GPU path is off' && fail "$c: $g"; skip "the context has no ES 3.0 ($(echo "$g" | grep '^DISPLAY' | head -1))"; }
    p="$(run "$c" "$T/$c.cpu.ppm" EMBER_GL_ES2=1)" || fail "$c: the CPU run failed: $p"
    echo "$p" | grep -q '^SHADER gpu on' && fail "$c: EMBER_GL_ES2=1 still used the GPU path"
    cmp -s "$T/$c.gpu.ppm" "$T/$c.cpu.ppm" || fail "$c: the window drawn on the GPU differs from the CPU one"
    echo "  [ok] $c: GPU window == CPU window ($(echo "$g" | sed -n 's/^SHADER [0-9]* compiled on the GPU in \([0-9.]*\) ms.*/compile \1 ms/p' | head -1))"
    n=$((n + 1))
done
echo "test_shader_native: PASS ($n carts)"
