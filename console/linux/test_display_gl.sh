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

unset EMBER_HALO EMBER_HALO_MOST EMBER_POCKET_DISPLAY EMBER_POCKET_CALM EMBER_POCKET_BORDER EMBER_POCKET_STATUS EMBER_POCKET_STATUS_ROOT EMBER_POCKET_STATUS_TRACE EMBER_POCKET_CLOCK

. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/../../tools/test_tmp/tidy.sh"
tidy_mk TMP_DIR ember_display_e2e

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
# A cart that flips the whole screen between two colours every tick: Calm must hold the picture (the colour guard).
cat > "$SCRIPTS/flip_cart.ember" << 'CART'
global t: i64 = 0;
@on_tick
fn tick() { t = t + 1; if (t % 2 == 0) { cls(8); } else { cls(11); } }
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
out="$(sdl_run dummy win_cart --ticks 5 --width 640 --height 480 --border handheld --status off --dump-window-ppm "$TMP_DIR/dummy.ppm")" \
    || fail "SDL dummy run exited non-zero: $out"
echo "$out" | grep -q '^warning: display: OpenGL ES 2.0 unavailable (' || fail "the dummy driver should warn that OpenGL ES 2.0 is unavailable: $out"
[ "$(field "$out" renderer)" = "software" ] || fail "dummy driver default look: renderer=$(field "$out" renderer), want software"
[ "$(field "$out" win_fnv)" = "$GOLDEN_HH640" ] || fail "dummy driver default look: win_fnv=$(field "$out" win_fnv), want $GOLDEN_HH640"
echo "  [ok] SDL dummy driver, default look: warning + renderer=software + win_fnv $GOLDEN_HH640"

# ---- 1b. Calm on the flat presenter: the window shows the last allowed picture, not the live framebuffer -----------------------------------
# Ticks 40 to 43 lie inside the phase where the guard holds. Calm off: the window alternates every tick. Calm on: it stands still.
flip_fnv() {  # flip_fnv <ticks> [--calm]
    local o
    # EMBER_POCKET_FIXED_STEP=1: one tick per turn of the loop, not as many as the clock allows (a busy machine ran two ticks in one picture)
    o="$(EMBER_POCKET_FIXED_STEP=1 sdl_run dummy flip_cart --ticks "$1" --display off ${2:+"$2"} --width 640 --height 480 --border handheld --status off --dump-window-ppm "$TMP_DIR/flip.ppm")" \
        || fail "flip_cart run ($1 ticks $2) exited non-zero: $o"
    field "$o" win_fnv
}
off40="$(flip_fnv 40)"; off41="$(flip_fnv 41)"
[ -n "$off40" ] && [ "$off40" != "$off41" ] || fail "flip_cart without Calm should alternate every tick: $off40 $off41"
calm40="$(flip_fnv 40 --calm)"
for n in 41 42 43; do
    [ "$(flip_fnv "$n" --calm)" = "$calm40" ] || fail "flat presenter, Calm on: the window changed at tick $n inside the hold (the guard has no effect on the flat path)"
done
echo "  [ok] flat presenter, Calm on: ticks 40..43 show one picture ($calm40), Calm off alternates ($off40 / $off41)"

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
    out="$(sdl_run "$drv" win_cart --ticks 5 --display off --width 640 --height 480 --border handheld --status off --dump-window-ppm "$TMP_DIR/off_$drv.ppm")" \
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
# GL_STATUS: --status off (the default for every case: they compare with a layout computed without the bar) or on, with GL_ROOT the fake root.
GL_STATUS=off
GL_ROOT=""
gl_case() {  # gl_case <name> <look> <border> <w> <h> [--fit]
    local name="$1" look="$2" border="$3" w="$4" h="$5" fit="${6:-}"
    local fit_args=()
    if [ -n "$fit" ]; then fit_args=("$fit"); fi
    local st_args=(--status "$GL_STATUS") glt_args=()
    if [ "$GL_STATUS" = on ]; then glt_args=(--status on --status-root "$GL_ROOT" --status-title gl_cart); fi
    local ppm="$TMP_DIR/$name.ppm" state="$TMP_DIR/$name.state" ref="$TMP_DIR/$name.ref.ppm"
    TMP_FILES+=("$ppm" "$state" "$ref")
    out="$(EMBER_POCKET_STATUS_ROOT="$GL_ROOT" sdl_run offscreen gl_cart --ticks 30 --display "$look" --width "$w" --height "$h" --border "$border" ${fit_args[@]+"${fit_args[@]}"} \
           "${st_args[@]}" --dump-window-ppm "$ppm" --dump-screen-state "$state")" || fail "$name: the binary exited non-zero: $out"
    if echo "$out" | grep -q 'OpenGL ES 2.0 unavailable'; then
        skip "SDL's offscreen driver could not make an OpenGL ES 2.0 context here: $(echo "$out" | grep 'OpenGL ES 2.0 unavailable')"
    fi
    echo "$out" | grep '^DISPLAY gles2 ' >/dev/null || fail "$name: no 'DISPLAY gles2' line: $out"
    echo "$out" | grep '^DISPLAY gles2 ' | sed 's/^/  /'
    [ "$(field "$out" renderer)" = "gles2" ] || fail "$name: renderer=$(field "$out" renderer), want gles2: $out"
    [ "$(field "$out" display)" = "$look" ] || fail "$name: display=$(field "$out" display), want $look"
    # the headless CPU window of the same cart and size: the border (everything outside the screen rect) must be identical
    ( export EMBER_POCKET_STATUS_ROOT="$GL_ROOT"; timeout -k 5 120 "${RUNNER_ARGS[@]}" "$BIN" --headless --scripts-dir "$SCRIPTS" --saves-dir "$SAVES" --cart gl_cart --seed 42 --ticks 30 \
        --border "$border" ${fit_args[@]+"${fit_args[@]}"} "${st_args[@]}" --width "$w" --height "$h" --dump-window-ppm "$ref" >/dev/null 2>&1 ) || fail "$name: the headless reference run failed"
    local r
    r="$(run_bin "$GLTEST" --compare-window "$ppm" --state "$state" --border "$border" --width "$w" --height "$h" --outside-of "$ref" ${fit_args[@]+"${fit_args[@]}"} ${glt_args[@]+"${glt_args[@]}"} 2>&1)" \
        || { echo "$r" >&2; fail "$name: the window differs from DisplayGl on the dumped state"; }
    echo "$r" | grep -E '^(state|compare-window):' | sed 's/^/  /'
    echo "  [ok] $name"
}
gl_case soft_handheld soft handheld 640 480
gl_case crisp_full crisp full 1080 1920
# --fit: the screen rect is not a whole multiple, so the composite is presented LINEAR (the web's non-integer-scale path).
gl_case soft_handheld_fit soft handheld 640 480 --fit
gl_case soft_full_fit soft full 1000 1700 --fit

# ---- 3b. EMBER_DISPLAY_LEVEL holds the display quality ladder at level 0, 1 or 2 from the first frame ----------------------------
for lv in 0 1 2; do
    lv_ppm="$TMP_DIR/lv${lv}.ppm"; lv_state="$TMP_DIR/lv${lv}.state"
    TMP_FILES+=("$lv_ppm" "$lv_state")
    lv_out="$(EMBER_DISPLAY_LEVEL="$lv" sdl_run offscreen gl_cart --ticks 5 --display soft --width 640 --height 480 --border handheld --status off \
        --dump-window-ppm "$lv_ppm" --dump-screen-state "$lv_state")" || fail "EMBER_DISPLAY_LEVEL=$lv: the binary exited non-zero: $lv_out"
    lv_r="$(run_bin "$GLTEST" --compare-window "$lv_ppm" --state "$lv_state" --border handheld --width 640 --height 480 2>&1)" \
        || { echo "$lv_r" >&2; fail "EMBER_DISPLAY_LEVEL=$lv: the window differs from DisplayGl on the dumped state"; }
    echo "$lv_r" | grep -q "^state: look=soft ladder=$lv " || fail "EMBER_DISPLAY_LEVEL=$lv: expected state ladder=$lv, got: $(echo "$lv_r" | grep '^state:')"
    if [ "$lv" -gt 0 ]; then
        echo "$lv_out" | grep -q "^DISPLAY ladder level=$lv state=off " || fail "EMBER_DISPLAY_LEVEL=$lv: missing DISPLAY ladder level=$lv log"
    fi
done
[ "$(sha256sum "$TMP_DIR/lv0.ppm" | awk '{print $1}')" != "$(sha256sum "$TMP_DIR/lv2.ppm" | awk '{print $1}')" ] \
    || fail "EMBER_DISPLAY_LEVEL=0 and 2 produced identical windows on gl_cart (bloom should be off at level 2)"
echo "  [ok] EMBER_DISPLAY_LEVEL=0|1|2 hold ladder levels from tick 1 and match DisplayGl"

# ---- 4. the handheld status bar through the shaders: the row is part of the CPU border, uploaded once and then only the changed rect ----
SBR="$TMP_DIR/sbroot"
mkdir -p "$SBR/sys/class/power_supply/battery" "$SBR/sys/class/net/wlan0"
TMP_DIRS+=("$SBR/sys/class/power_supply/battery" "$SBR/sys/class/power_supply" "$SBR/sys/class/net/wlan0" "$SBR/sys/class/net" "$SBR/sys/class" "$SBR/sys" "$SBR")
TMP_FILES+=("$SBR/sys/class/power_supply/battery/type" "$SBR/sys/class/power_supply/battery/capacity" "$SBR/sys/class/power_supply/battery/status"
            "$SBR/sys/class/net/wlan0/operstate" "$SBR/clock")
printf 'Battery\n' > "$SBR/sys/class/power_supply/battery/type"; printf '35\n' > "$SBR/sys/class/power_supply/battery/capacity"
printf 'Discharging\n' > "$SBR/sys/class/power_supply/battery/status"; printf 'up\n' > "$SBR/sys/class/net/wlan0/operstate"; printf '14:32\n' > "$SBR/clock"
GL_STATUS=on; GL_ROOT="$SBR"
gl_case soft_handheld_bar soft handheld 720 720
gl_case crisp_handheld_bar_640 crisp handheld 640 480
GL_STATUS=off; GL_ROOT=""

# A bar change while the picture stands still: the cart draws once; the clock file changes about a second in; the worker (woken by its own
# poll, at most 5 s) redraws the minute and the main loop uploads only that rect, once, and presents. STATUS lines come from
# EMBER_POCKET_STATUS_TRACE=1. With nothing changing there are exactly the uploads of the first row and the change, no more.
printf '14:32\n' > "$SBR/clock"
STILL_OUT="$TMP_DIR/still.out"; STILL_PPM="$TMP_DIR/still.ppm"; STILL_STATE="$TMP_DIR/still.state"
TMP_FILES+=("$STILL_OUT" "$STILL_PPM" "$STILL_STATE")
( export SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy EMBER_POCKET_STATUS_ROOT="$SBR" EMBER_POCKET_STATUS_TRACE=1
  timeout -k 5 120 "${RUNNER_ARGS[@]}" "$BIN" --scripts-dir "$SCRIPTS" --saves-dir "$SAVES" --cart gl_cart --seed 42 --ticks 480 --display soft \
      --width 720 --height 720 --border handheld --dump-window-ppm "$STILL_PPM" --dump-screen-state "$STILL_STATE" > "$STILL_OUT" 2>&1 ) &
STILL_PID=$!
sleep 2
printf '14:33\n' > "$SBR/clock"
wait "$STILL_PID" || fail "the still-picture run exited non-zero: $(cat "$STILL_OUT")"
n_up="$(grep -c '^STATUS upload ' "$STILL_OUT" || true)"
grep '^STATUS upload ' "$STILL_OUT" | sed 's/^/  /'
[ "$n_up" -ge 1 ] && [ "$n_up" -le 3 ] || fail "the still picture: $n_up bar uploads, want 1 to 3 (the new minute, maybe one more)"
r="$(run_bin "$GLTEST" --compare-window "$STILL_PPM" --state "$STILL_STATE" --border handheld --width 720 --height 720 --status on --status-root "$SBR" --status-title gl_cart 2>&1)" \
    || { echo "$r" >&2; fail "the still picture: the window does not show the new minute"; }
printf '14:32\n' > "$SBR/clock"
echo "  [ok] still picture: the bar change reached the screen ($n_up upload(s)) and the window equals the shaders with 14:33"

# ---- 5. how this driver draws: nobody has tried it, so the seven passes, without a trial, a note or a comparison; the trial where it is asked for (EMBER_HALO=try), and back again without the word ----
way_run() {  # way_run [NAME=VALUE]: the DISPLAY halo line of one start
    local o
    o="$(if [ -n "${1:-}" ]; then export "${1?}"; fi; sdl_run offscreen gl_cart --ticks 100 --display soft --width 640 --height 480 --border handheld --status off)" || fail "the run with '${1:-no word}' exited non-zero: $o"
    sed -n 's/^DISPLAY halo=//p' <<<"$o"
}
notes() { find "$TMP_DIR" -name 'dw_*' | wc -l; }
[ "$(notes)" = 0 ] || fail "the runs above left $(notes) notes of a trial that nobody asked for"
w="$(way_run)"
case "$w" in "seven passes (the way every driver draws that was not tried; "*) ;; *) fail "a driver nobody has tried draws with: $w" ;; esac
[ "$(notes)" = 0 ] || fail "a start without the word left a note"
t="$(way_run EMBER_HALO=try)"
case "$t" in "dispatch ("*"of 255 from the seven)"|"passes ("*) ;; *) fail "the trial says: $t" ;; esac
[ "$(notes)" = 1 ] || fail "the trial left $(notes) notes, want 1"
[ "$(way_run)" = "$w" ] || fail "without the word again the seven passes do not come back"
echo "  [ok] no word: $w"; echo "  [ok] EMBER_HALO=try: $t; and back without it"

echo "test_display_gl: PASS"
