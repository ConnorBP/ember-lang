#!/usr/bin/env bash
# console/linux/test_display_gl.sh BIN GLTEST - end to end for the native screen shaders (GA-POCKET-10).
#
# BIN    = ember_pocket_native (built with SDL2)
# GLTEST = pocket_display_gl_test (its --compare-window mode rebuilds the expected window from the dumped screen state)
#
# Real windows through SDL's offscreen driver and Mesa's software EGL device (llvmpipe): the binary draws with the display shaders,
# dumps its window and its final screen state, and GLTEST rebuilds that window (CPU border + DisplayGl on the DUMPED look, ladder
# level, Calm and gain) and compares it byte for byte. Also checked: the flat fallbacks (--display off, SDL's dummy driver) still
# give the old window goldens. Exit 77 (ctest SKIP) when no software EGL device or no SDL offscreen GL is available; this test
# never fails for want of a GL driver, unless EMBER_REQUIRE_GL=1, which turns every SKIP into exit 1 (CI sets it).
set -euo pipefail

BIN="${1:-}"
GLTEST="${2:-}"
if [ -z "$BIN" ] || [ ! -x "$BIN" ] || [ -z "$GLTEST" ] || [ ! -x "$GLTEST" ]; then
    echo "usage: $0 <ember_pocket_native> <pocket_display_gl_test>" >&2
    exit 2
fi

RUNNER_ARGS=()
if [ -n "${EMBER_RUNNER:-}" ]; then
    read -r -a RUNNER_ARGS <<< "$EMBER_RUNNER"
fi
run_bin() {
    if [ "${#RUNNER_ARGS[@]}" -gt 0 ]; then
        "${RUNNER_ARGS[@]}" "$@"
    else
        "$@"
    fi
}

unset EMBER_POCKET_DISPLAY EMBER_POCKET_CALM EMBER_POCKET_BORDER

TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/ember_display_e2e.XXXXXX")"
# Cleanup deletes only the files this script creates, by name, then rmdirs the known directories. Nothing is deleted recursively;
# a directory that still holds a file nobody listed (e.g. a save written by the binary) is simply left in place.
TMP_FILES=("$TMP_DIR/dummy.ppm" "$TMP_DIR/off_dummy.ppm" "$TMP_DIR/off_offscreen.ppm"
           "$TMP_DIR/scripts/win_cart.ember" "$TMP_DIR/scripts/gl_cart.ember")
cleanup() {
    local f
    for f in "${TMP_FILES[@]}"; do rm -f "$f"; done
    rmdir "$TMP_DIR/scripts" "$TMP_DIR/saves" "$TMP_DIR" 2>/dev/null || true
}
trap cleanup EXIT

fail() { echo "FAIL: $*" >&2; exit 1; }
# skip <why...>: exit 77 (ctest SKIP), or exit 1 when EMBER_REQUIRE_GL=1 (CI: the shader path must really run).
skip() {
    if [ "${EMBER_REQUIRE_GL:-0}" = "1" ]; then
        echo "FAIL (EMBER_REQUIRE_GL=1): would skip: $*" >&2
        exit 1
    fi
    echo "SKIP: $*"
    exit 77
}
field() { echo "$1" | grep '^WINDOW ' | tr ' ' '\n' | grep "^$2=" | head -n 1 | cut -d= -f2-; }

SCRIPTS="$TMP_DIR/scripts"
SAVES="$TMP_DIR/saves"
mkdir -p "$SCRIPTS" "$SAVES"
# The cart of the window goldens (test_headless.sh section 15): the flat fallbacks must reproduce its golden.
cat > "$SCRIPTS/win_cart.ember" << 'CART'
@on_tick
fn tick() { cls(1); color(11); rect(10, 20, 24, 24); color(8); rect(100, 90, 40, 30); color(7); rect(60, 120, 30, 8); }
CART
# The GL cart: a cart backlight, a light() plane (bright spot in colour 14, ambient elsewhere) and two lit colours, so the
# backlight level, the plane and the bloom are all live.
cat > "$SCRIPTS/gl_cart.ember" << 'CART'
@on_tick
fn tick() {
    cls(1);
    backlight(60);
    light(100);
    color(14); rect(60, 50, 30, 30);
    light(-1);
    color(11); rect(10, 20, 24, 24);
    color(13); rect(110, 100, 30, 20);
}
CART
GOLDEN_HH640="160184cc"

sdl_run() {  # sdl_run <driver> <cart> <args...>  (stdout+stderr)
    local driver="$1" cart="$2"
    shift 2
    ( export SDL_VIDEODRIVER="$driver" SDL_AUDIODRIVER=dummy
      timeout -k 5 240 "${RUNNER_ARGS[@]}" "$BIN" --scripts-dir "$SCRIPTS" --saves-dir "$SAVES" --cart "$cart" --seed 42 "$@" 2>&1 )
}
# With an empty RUNNER_ARGS "${RUNNER_ARGS[@]}" is unset under bash < 4.4 -u; guard it.
if [ "${#RUNNER_ARGS[@]}" -eq 0 ]; then RUNNER_ARGS=(env); fi

# ---- 1. the flat fallbacks keep today's window golden ------------------------------------------------------------------------
out="$(sdl_run dummy win_cart --ticks 5 --width 640 --height 480 --border handheld --dump-window-ppm "$TMP_DIR/dummy.ppm")" \
    || fail "SDL dummy run exited non-zero: $out"
echo "$out" | grep -q '^warning: display: OpenGL ES 2.0 unavailable (' || fail "the dummy driver should warn that OpenGL ES 2.0 is unavailable: $out"
[ "$(field "$out" renderer)" = "software" ] || fail "dummy driver default look: renderer=$(field "$out" renderer), want software"
[ "$(field "$out" win_fnv)" = "$GOLDEN_HH640" ] || fail "dummy driver default look: win_fnv=$(field "$out" win_fnv), want $GOLDEN_HH640"
echo "  [ok] SDL dummy driver, default look: warning + renderer=software + win_fnv $GOLDEN_HH640"

# ---- 2. the GL path needs a software EGL device ---------------------------------------------------------------------------------
devs="$(run_bin "$GLTEST" --list-egl-devices 2>&1 || true)"
idx="$(echo "$devs" | sed -n 's/^software=\([0-9][0-9]*\)$/\1/p' | head -n 1)"
if [ -z "$idx" ]; then
    skip "no software EGL device (Mesa llvmpipe) for SDL's offscreen driver: $(echo "$devs" | tr '\n' ' ')"
fi
export SDL_HINT_EGL_DEVICE="$idx" LIBGL_ALWAYS_SOFTWARE=1

# --display off never touches GL: not on the dummy driver (software renderer), not where GL works (offscreen + a software EGL device,
# where SDL's own renderer may pick opengl; the picture is the same flat golden).
for drv in dummy offscreen; do
    out="$(sdl_run "$drv" win_cart --ticks 5 --display off --width 640 --height 480 --border handheld --dump-window-ppm "$TMP_DIR/off_$drv.ppm")" \
        || fail "--display off ($drv) exited non-zero: $out"
    echo "$out" | grep -q 'DISPLAY gles2' && fail "--display off ($drv) must not create a GL context: $out"
    echo "$out" | grep -q 'OpenGL ES 2.0 unavailable' && fail "--display off ($drv) must not warn about GL: $out"
    [ "$(field "$out" display)" = "off" ] || fail "--display off ($drv): display=$(field "$out" display)"
    [ "$(field "$out" win_fnv)" = "$GOLDEN_HH640" ] || fail "--display off ($drv): win_fnv=$(field "$out" win_fnv), want $GOLDEN_HH640"
    if [ "$drv" = dummy ]; then
        [ "$(field "$out" renderer)" = "software" ] || fail "--display off (dummy): renderer=$(field "$out" renderer), want software: $out"
    fi
    echo "  [ok] --display off ($drv): renderer=$(field "$out" renderer), win_fnv $GOLDEN_HH640, no GL"
done

# ---- 3. the shaders through the real binary ---------------------------------------------------------------------------------------
gl_case() {  # gl_case <name> <look> <border> <w> <h> [--fit]
    local name="$1" look="$2" border="$3" w="$4" h="$5" fit="${6:-}"
    local fit_args=()
    if [ -n "$fit" ]; then fit_args=("$fit"); fi
    local ppm="$TMP_DIR/$name.ppm" state="$TMP_DIR/$name.state" ref="$TMP_DIR/$name.ref.ppm"
    TMP_FILES+=("$ppm" "$state" "$ref")
    out="$(sdl_run offscreen gl_cart --ticks 30 --display "$look" --width "$w" --height "$h" --border "$border" ${fit_args[@]+"${fit_args[@]}"} \
           --dump-window-ppm "$ppm" --dump-screen-state "$state")" || fail "$name: the binary exited non-zero: $out"
    if echo "$out" | grep -q 'OpenGL ES 2.0 unavailable'; then
        skip "SDL's offscreen driver could not make an OpenGL ES 2.0 context here: $(echo "$out" | grep 'OpenGL ES 2.0 unavailable')"
    fi
    echo "$out" | grep '^DISPLAY gles2 ' >/dev/null || fail "$name: no 'DISPLAY gles2' line: $out"
    echo "$out" | grep '^DISPLAY gles2 ' | sed 's/^/  /'
    [ "$(field "$out" renderer)" = "gles2" ] || fail "$name: renderer=$(field "$out" renderer), want gles2: $out"
    [ "$(field "$out" display)" = "$look" ] || fail "$name: display=$(field "$out" display), want $look"
    # the headless CPU window of the same cart and size: the border (everything outside the screen rect) must be identical
    ( timeout -k 5 120 "${RUNNER_ARGS[@]}" "$BIN" --headless --scripts-dir "$SCRIPTS" --saves-dir "$SAVES" --cart gl_cart --seed 42 --ticks 30 \
        --border "$border" ${fit_args[@]+"${fit_args[@]}"} --width "$w" --height "$h" --dump-window-ppm "$ref" >/dev/null 2>&1 ) || fail "$name: the headless reference run failed"
    local r
    r="$(run_bin "$GLTEST" --compare-window "$ppm" --state "$state" --border "$border" --width "$w" --height "$h" --outside-of "$ref" ${fit_args[@]+"${fit_args[@]}"} 2>&1)" \
        || { echo "$r" >&2; fail "$name: the window differs from DisplayGl on the dumped state"; }
    echo "$r" | grep -E '^(state|compare-window):' | sed 's/^/  /'
    echo "  [ok] $name"
}
gl_case soft_handheld soft handheld 640 480
gl_case crisp_full crisp full 1080 1920
# --fit: the screen rect is not a whole multiple, so the composite is presented LINEAR (the web's non-integer-scale path).
gl_case soft_handheld_fit soft handheld 640 480 --fit
gl_case soft_full_fit soft full 1000 1700 --fit

echo "test_display_gl: PASS"
