#!/usr/bin/env bash
# console/linux/test_messages.sh BIN [GLTEST] - end to end for the program's own message screens (stop screen, pause screen,
# lifecycle events, quit signals), driving the real ember_pocket_native in real windows (SDL's dummy driver: the flat picture; SDL's
# offscreen driver with Mesa's software EGL device: the screen shaders).
#
# What it checks, with a control for every group (the same check, run with --messages off, must FAIL):
#   - a game that stops in its first tick, in a later tick and inside drawing code, on the interpreter and on the JIT, in every border,
#     with and without OpenGL and in Calm mode, puts the stop screen over its last picture;
#   - each choice: START AGAIN loads the game afresh with its saves kept, MENU goes to the launcher, B does nothing, a button still held
#     when the game stops does not choose, a game that stops at once every time puts the cursor on MENU (no loop);
#   - the pause screen (a tap of Select+Start): the game stops ticking, resumes without a jump, the game never sees the chord,
#     and a hold of the chord is still the way to the launcher;
#   - the system's lifecycle events (--lifecycle-script): background writes the save and shows the pause screen; terminate ends in order;
#   - SIGTERM ends the program with exit code 0 and an intact save.
# Exit 77 (ctest SKIP) for the GL cases when no software EGL device is there, unless EMBER_REQUIRE_GL=1 (then 1). Ends with a PASS line.
set -euo pipefail

BIN="${1:-}"
GLTEST="${2:-}"
if [ -z "$BIN" ] || [ ! -x "$BIN" ]; then
    echo "usage: $0 <ember_pocket_native> [<pocket_display_gl_test>]" >&2
    exit 2
fi
HERE="$(cd "$(dirname "$0")" && pwd)"
CHECK=(python3 -I "$HERE/messages_check.py")

RUNNER_ARGS=()
if [ -n "${EMBER_RUNNER:-}" ]; then read -r -a RUNNER_ARGS <<< "$EMBER_RUNNER"; fi
if [ "${#RUNNER_ARGS[@]}" -eq 0 ]; then RUNNER_ARGS=(env); fi

unset EMBER_POCKET_DISPLAY EMBER_POCKET_CALM EMBER_POCKET_BORDER EMBER_POCKET_STATUS EMBER_POCKET_STATUS_ROOT EMBER_POCKET_STATUS_TRACE EMBER_POCKET_CLOCK
. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/../../tools/test_tmp/tidy.sh"
tidy_mk TMP ember_messages
CASES=()
fail() { echo "FAIL: $*" >&2; exit 1; }
skip() {
    if [ "${EMBER_REQUIRE_GL:-0}" = "1" ]; then echo "FAIL (EMBER_REQUIRE_GL=1): would skip: $*" >&2; exit 1; fi
    echo "SKIP the GL cases: $*"
    GL_SKIPPED=1
}
GL_SKIPPED=0

# ---- the games -----------------------------------------------------------------------------------------------------------------
write_carts() {   # write_carts DIR
    local d="$1"
    cat > "$d/stop_first.ember" << 'CART'
global a: i64[4];
@entry
fn start() { trace("START"); }
@on_tick
fn tick() { cls(3); color(11); rect(10, 20, 24, 24); let i: i64 = 12; a[i] = 5; }
CART
    cat > "$d/stop_save.ember" << 'CART'
global t: i64 = 0;
@entry
fn start() { trace("START"); tracen(load(1)); }
@on_tick
fn tick() {
    cls(3); color(11); rect(10 + t, 20, 24, 24);
    t += 1;
    save(1, t);
    if (t == 30) { let z: i64 = t - 30; tracen(100 / z); }
}
CART
    cat > "$d/stop_draw.ember" << 'CART'
global tiles: i64[8];
global t: i64 = 0;
@entry
fn start() { trace("START"); }
fn draw_row(n: i64) { for (let mut i: i64 = 0; i < n; i += 1) { color(tiles[i] + 5); rect(i * 8, 100, 7, 7); } }
@on_tick
fn tick() { cls(3); color(11); rect(10, 20, 24, 24); t += 1; draw_row(t / 10); }
CART
    cat > "$d/stop_shader.ember" << 'CART'
global t: f32 = 0.0;
global n: i64 = 0;
@entry
fn start() { trace("START"); }
@shader
fn plasma(x: f32, y: f32) -> i64 { return 11 + (sin(x * 0.08 + t) + sin(y * 0.1 + t) + sin((x + y) * 0.05 - t)) as i64; }
@on_tick
fn tick() { t += 0.05; n += 1; shade(plasma); color(7); cursor(4, 4); text("PLASMA"); if (n == 20) { let z: i64 = n - 20; tracen(5 / z); } }
CART
    cat > "$d/run_shader.ember" << 'CART'
global t: f32 = 0.0;
global n: i64 = 0;
@entry
fn start() { trace("START"); tracen(0); }
@shader
fn plasma(x: f32, y: f32) -> i64 { return 11 + (sin(x * 0.08 + t) + sin(y * 0.1 + t) + sin((x + y) * 0.05 - t)) as i64; }
@on_tick
fn tick() { t += 0.05; n += 1; shade(plasma); color(7); cursor(4, 4); text("PLASMA"); if (n % 10 == 0) { trace("T"); tracen(n); } }
CART
    cat > "$d/slowgpu.ember" << 'CART'
global t: f32 = 0.0;
global n: i64 = 0;
@entry
fn start() { trace("START"); }
@shader
fn heavy(x: f32, y: f32) -> i64 {
    let mut s: f32 = x * 0.01 + y * 0.013;
    for (let mut i: i64 = 0; i < 500; i += 1) { s = sin(s * 1.7 + t) + cos(s * 0.3 + x * 0.001); }
    return 1 + (s * 3.0 + 6.0) as i64 % 15;
}
@on_tick
fn tick() { t += 0.05; n += 1; shade(heavy); if (n % 10 == 0) { trace("T"); tracen(n); } }
CART
    cat > "$d/blobby.ember" << 'CART'
global t: i64 = 0;
global buf: u8[16];
@entry
fn start() { trace("START"); }
@on_tick
fn tick() {
    cls(3); color(11); rect(10 + t % 100, 20, 24, 24);
    t += 1;
    if (t == 5) { buf[0] = 7 as u8; blob_save(buf[..], 0 + 16 * 16); }
    if (leaving() != 0) { trace("LEAVING"); }
    if (t % 10 == 0) { trace("T"); tracen(t); }
}
CART
    cat > "$d/runner.ember" << 'CART'
global t: i64 = 0;
@entry
fn start() { trace("START"); tracen(load(1)); }
@on_tick
fn tick() {
    cls(3); color(11); rect(10 + t % 100, 20, 24, 24);
    t += 1;
    save(1, t);
    if (t % 10 == 0) { trace("T"); tracen(t); }
    if (btnp(6) || btnp(7)) { trace("EDGE"); }
}
CART
}

N=0
OUT=""; RC=0; PPM=""
# run CASE-LABEL DRIVER CART ARGS...: a fresh scripts and saves folder; sets OUT (stdout and stderr), RC, PPM (the window dump), DIR.
run() {
    local label="$1" drv="$2" cart="$3"
    shift 3
    N=$((N + 1))
    DIR="$TMP/c$N"
    mkdir -p "$DIR/scripts" "$DIR/saves"
    CASES+=("$DIR")
    write_carts "$DIR/scripts"
    if [ -n "${HOSTILE:-}" ]; then cp "$HERE/../tests/shaders_hostile/$HOSTILE.ember" "$DIR/scripts/aaa_$HOSTILE.ember"; fi   # sorts first in the launcher
    PPM="$DIR/win.ppm"
    if [ -n "${PRESET:-}" ]; then printf '%s' "$PRESET" > "$DIR/saves/settings.txt"; fi   # a settings file that is there before the start
    RC=0
    OUT="$( ( export SDL_VIDEODRIVER="$drv" SDL_AUDIODRIVER=dummy
              timeout -k 5 120 "${RUNNER_ARGS[@]}" "$BIN" --scripts-dir "$DIR/scripts" --saves-dir "$DIR/saves" --cart "$cart" --seed 42 \
                  --status off --dump-window-ppm "$PPM" "$@" 2>&1 ) )" || RC=$?
    echo "$OUT" > "$DIR/last.out"
    :
}
field() { echo "$OUT" | grep '^WINDOW ' | tr ' ' '\n' | grep "^$1=" | head -n 1 | cut -d= -f2-; }
count() { echo "$OUT" | grep -c "^$1\$" || true; }
# the numbers a cart traced, in order, on one line
traced() { echo "$OUT" | grep -E '^[0-9]+$' | tr '\n' ' '; }
amber_white() {   # of the window dump: amber and white pixels inside the screen rectangle
    local r; r="$(field screen)"
    IFS=, read -r sx sy sw sh <<< "$r"
    "${CHECK[@]}" panel "$PPM" "$sx" "$sy" "$sw" "$sh"
}
# panel_shown: the stop or pause panel is in the window (its title and text are in colours no game of this test uses)
panel_shown() {
    local a w; read -r a w <<< "$(amber_white)"
    [ "$a" -ge 250 ] && [ "$w" -ge 250 ]
}
no_panel() { ! panel_shown; }
# big_panel: over the launcher, whose own amber and white text would pass panel_shown: the panel's text alone is well over 8000 white pixels
big_panel() { local a w; read -r a w <<< "$(amber_white)"; [ "$w" -ge 8000 ]; }
# control NAME CHECK...: the check must hold with the feature on (the caller ran it) and FAIL in the run that follows with it off
MSG=(--messages on)
BASE_ARGS=(--display off --border handheld --width 640 --height 480)

mk_args() { ARGS=("${BASE_ARGS[@]}" "${MSG[@]}"); }

echo "test_messages: flat pictures (SDL dummy driver)"
mk_args
# ---- 1. the stop screen: first tick, later tick, drawing code; JIT and interpreter ------------------------------------------------------
for cart in stop_first stop_save stop_draw; do
    ticks=40; [ "$cart" = stop_draw ] && ticks=120
    for mode in jit interp; do
        extra=(); [ "$mode" = interp ] && extra=(--interp)
        run "$cart $mode" dummy "$cart" --ticks "$ticks" "${ARGS[@]}" "${extra[@]}"
        [ "$RC" = 0 ] || fail "$cart $mode: exit $RC: $OUT"
        grep -q "trap in cart '$cart'" <<< "$OUT" || fail "$cart $mode: no trap line: $OUT"
        if [ "$mode" = jit ]; then grep -q 'backend: jit' <<< "$OUT" || fail "$cart: not on the JIT: $(echo "$OUT" | grep backend)"; fi
        if [ "$mode" = interp ]; then grep -q 'backend: interpreter' <<< "$OUT" || fail "$cart: not on the interpreter"; fi
        panel_shown || fail "$cart $mode: the stop screen is not in the window ($(amber_white))"
        echo "  [ok] $cart ($mode): stop screen shown, amber/white $(amber_white)"
    done
done
# the screen stands still: the same picture 60 ticks later, and the game printed its trap line once
run "still a" dummy stop_save --ticks 60 "${ARGS[@]}"; cp "$PPM" "$TMP/still_a.ppm"
run "still b" dummy stop_save --ticks 140 "${ARGS[@]}"
[ "$("${CHECK[@]}" same "$TMP/still_a.ppm" "$PPM")" = 1 ] || fail "the stop screen changes while it stands"
[ "$(echo "$OUT" | grep -c "^trap in cart")" = 1 ] || fail "the trap line must come once, not every tick"
rm -f "$TMP/still_a.ppm"
echo "  [ok] the stop screen stands still and the trap is reported once"
# control: with the screens off the picture shows no panel (and the run ends with the old exit code 70)
run "control stop" dummy stop_save --ticks 60 "${BASE_ARGS[@]}" --messages off
[ "$RC" = 70 ] || fail "control: --messages off should keep the old exit code 70, got $RC"
no_panel || fail "control: the panel is there with --messages off ($(amber_white))"
echo "  [ok] control: --messages off shows no panel (exit 70)"

# ---- 2. the choices -----------------------------------------------------------------------------------------------------------------
# bits: left 1 right 2 up 4 down 8 A 16 B 32 start 64 select 128
run "again" dummy stop_save --ticks 90 "${ARGS[@]}" --input "60:16,63:0"
[ "$(count START)" = 2 ] || fail "START AGAIN: the game started $(count START) times, want 2: $OUT"
[ "$(traced)" = "0 30 " ] || fail "START AGAIN: saves not kept, the game read '$(traced)', want '0 30 '"
grep -q '^DONE cart=stop_save' <<< "$OUT" || fail "START AGAIN: not back in the game"
[ -f "$DIR/scripts/stop_save.epsav" ] || fail "START AGAIN: no save file"
echo "  [ok] START AGAIN: second start, the save (30) was read"
run "again control" dummy stop_save --ticks 90 "${BASE_ARGS[@]}" --messages off --input "60:16,63:0"
[ "$(count START)" = 2 ] && fail "control: the game started again with --messages off"
echo "  [ok] control: nothing starts again with --messages off"

run "menu" dummy stop_save --ticks 120 "${ARGS[@]}" --input "50:8,52:0,60:16,62:0"
grep -q '^DONE cart=launcher' <<< "$OUT" || fail "MENU: did not reach the launcher: $(echo "$OUT" | grep DONE)"
[ -f "$DIR/scripts/stop_save.epsav" ] || fail "MENU: no save file"
echo "  [ok] MENU: the launcher is running, the save file is there"

run "b does nothing" dummy stop_save --ticks 90 "${ARGS[@]}" --input "50:32,52:0"
grep -q '^DONE cart=stop_save' <<< "$OUT" && panel_shown || fail "B changed the stop screen"
echo "  [ok] B does nothing on the stop screen"

run "held a" dummy stop_save --ticks 90 "${ARGS[@]}" --input "20:16,60:0"   # A is down when the game stops (tick 30) and released at 60
[ "$(count START)" = 1 ] || fail "a button held when the game stopped chose START AGAIN: $OUT"
panel_shown || fail "held A: the screen is gone"
echo "  [ok] a button held when the game stops chooses nothing"

# a game that stops at once, every time: the second time the cursor is on MENU, so one more A leaves
run "loop" dummy stop_first --ticks 120 "${ARGS[@]}" --input "20:16,22:0,50:16,52:0"
[ "$(count START)" = 2 ] || fail "loop guard: the game started $(count START) times, want 2"
grep -q '^DONE cart=launcher' <<< "$OUT" || fail "loop guard: the second A did not leave to the launcher: $(echo "$OUT" | grep DONE)"
echo "  [ok] a game that stops at once every time: the second stop has the cursor on MENU, A leaves"
run "loop control" dummy stop_first --ticks 120 "${BASE_ARGS[@]}" --messages off --input "20:16,22:0,50:16,52:0"
grep -q '^DONE cart=launcher' <<< "$OUT" && fail "control: reached the launcher with --messages off"
echo "  [ok] control: no way out with --messages off"

# ---- 3. the pause screen ------------------------------------------------------------------------------------------------------------
# a tap of Select+Start (192) at tick 20, resume with a second tap at tick 45
run "pause" dummy runner --ticks 80 "${ARGS[@]}" --input "20:192,25:0,45:192,50:0"
[ "$(traced)" = "0 10 20 30 40 50 " ] || fail "pause: the ticks of the game are '$(traced)', want '0 10 20 30 40 50 ' (stopped after 20, went on at 30 without a jump)"
[ "$(count EDGE)" = 0 ] || fail "pause: the game saw START or SELECT during the chord tap"
echo "  [ok] pause: the game stops after tick 20 and goes on with 30 (no jump); START and SELECT stayed with the console"
# a pause is not a close: a game that saves big blobs is not asked to leave, and no extra tick runs
run "pause blob" dummy blobby --ticks 80 "${ARGS[@]}" --input "20:192,25:0,45:192,50:0" --lifecycle-script "30:bg;35:fg"
[ "$(count LEAVING)" = 0 ] || fail "pause: the game was told it is leaving ($(count LEAVING) times)"
[ "$(traced)" = "10 20 30 40 50 " ] || fail "pause with blob saves: the ticks '$(traced)'"
echo "  [ok] pause and background do not ask a blob-saving game to leave (no extra ticks)"
# real thumbs: Start a little before Select, or Select before Start, then both, then let go. The chord is the pause; one lone press of the
# first button reaches the game before the chord is seen (known, in the docs); nothing else does
run "stagger start first" dummy runner --ticks 60 "${ARGS[@]}" --input "20:64,22:192,26:0"
panel_shown || fail "staggered Start then Select: no pause screen"
[ "$(count EDGE)" = 1 ] || fail "staggered Start first: the game saw $(count EDGE) START/SELECT edges, want exactly the one lone press"
run "stagger select first" dummy runner --ticks 60 "${ARGS[@]}" --input "20:128,22:192,26:0"
panel_shown || fail "staggered Select then Start: no pause screen"
[ "$(count EDGE)" = 1 ] || fail "staggered Select first: the game saw $(count EDGE) edges, want exactly the one lone press"
echo "  [ok] staggered presses pause too; the game saw only the one lone press that came before the chord (documented leak)"
run "pause shown" dummy runner --ticks 40 "${ARGS[@]}" --input "20:192,25:0"
panel_shown || fail "pause: the pause screen is not in the window"
grep -q '^DONE cart=runner' <<< "$OUT" || fail "pause: wrong cart"
echo "  [ok] pause: the pause screen is in the window"
run "pause control" dummy runner --ticks 80 "${BASE_ARGS[@]}" --messages off --input "20:192,25:0,45:192,50:0"
[ "$(traced)" = "0 10 20 30 40 50 " ] && fail "control: the game paused with --messages off"
echo "  [ok] control: no pause with --messages off"
run "start alone" dummy runner --ticks 40 "${ARGS[@]}" --input "20:64,25:0"
[ "$(count EDGE)" = 1 ] || fail "START alone must reach the game (the games' own pause): $(count EDGE) edges"
echo "  [ok] START alone still reaches the game"
run "pause again" dummy runner --ticks 80 "${ARGS[@]}" --input "20:192,25:0,40:8,42:0,45:16,47:0"
[ "$(count START)" = 2 ] || fail "pause START AGAIN: started $(count START) times"
echo "  [ok] pause: START AGAIN loads the game afresh"
run "pause menu" dummy runner --ticks 100 "${ARGS[@]}" --input "20:192,25:0,40:8,42:0,45:8,47:0,50:16,52:0"
grep -q '^DONE cart=launcher' <<< "$OUT" || fail "pause MENU: $(echo "$OUT" | grep DONE)"
echo "  [ok] pause: MENU goes to the launcher"
run "hold chord" dummy runner --ticks 100 "${ARGS[@]}" --input "20:192,60:0"
grep -q '^DONE cart=launcher' <<< "$OUT" || fail "a hold of Select+Start must still go to the launcher: $(echo "$OUT" | grep DONE)"
echo "  [ok] a hold of Select+Start still goes to the launcher"

# ---- 3b. the settings screen, the settings file, the focus pause and --watch -------------------------------------------------------------
# SELECT alone on the pause screen opens SETTINGS (VOLUME, SCREEN LOOK, BORDER, CALM, SHOW SPEED, GLOW, BACK); Left and Right change the row at once
# and each change is written to settings.txt beside the saves. Pad bits: left 1 right 2 up 4 down 8 A 16 B 32 start 64 select 128.
SETIN="20:192,25:0,30:128,33:0,40:2,42:0,45:8,47:0,50:2,52:0,55:8,57:0,60:2,62:0,65:8,67:0,70:2,72:0,75:8,77:0,80:2,82:0"
run "settings" dummy runner --ticks 90 "${ARGS[@]}" --input "$SETIN"
panel_shown || fail "settings: no screen in the window"
[ "$(traced)" = "0 10 20 " ] || fail "settings: the game went on while the screens were up: '$(traced)'"
[ "$(grep -c '^SETTING row=' <<< "$OUT")" = 5 ] || fail "settings: want 5 changes: $(grep '^SETTING' <<< "$OUT")"
for want in volume=8 look=crisp border=full calm=1 speed=1; do
    grep -q "^$want\$" "$DIR/saves/settings.txt" || fail "settings: '$want' is not in the file: $(cat "$DIR/saves/settings.txt")"
done
echo "  [ok] settings: SELECT on the pause screen opens them, five rows changed by the pad, each one written to settings.txt, the game stood still"
cp "$PPM" "$TMP/settings_a.ppm"
# the screen is the same one with a different row selected: the change was visible at once (the value text changed the picture)
run "settings pic" dummy runner --ticks 90 "${ARGS[@]}" --input "20:192,25:0,30:128,33:0"
[ "$("${CHECK[@]}" same "$TMP/settings_a.ppm" "$PPM")" = 1 ] && fail "settings: the picture did not change with the rows"
rm -f "$TMP/settings_a.ppm"
# BACK (B) returns to the pause screen, which resumes
run "settings back" dummy runner --ticks 110 "${ARGS[@]}" --input "20:192,25:0,30:128,33:0,40:32,42:0,50:192,55:0"
[ "$(traced)" = "0 10 20 30 40 50 60 70 80 " ] || fail "settings: B then resume: '$(traced)'"
no_panel || fail "settings: after B and resume a panel is still there"
echo "  [ok] settings: B returns to the pause screen and the chord resumes the game"
# the staggered chord is the pause, not the settings: Select a little before Start, both let go
run "select stagger" dummy runner --ticks 60 "${ARGS[@]}" --input "20:128,22:192,27:0"
panel_shown || fail "a staggered chord must pause (the pause screen)"
# ... and it is the PAUSE screen, not the settings: a tap of the chord resumes it (from the settings screen a chord tap does nothing)
run "select stagger resume" dummy runner --ticks 90 "${ARGS[@]}" --input "20:128,22:192,27:0,40:192,45:0"
[ "$(traced)" = "0 10 20 30 40 50 60 70 " ] || fail "a staggered chord opened the settings instead of the pause screen: '$(traced)'"
# control: with the screens off there is no settings screen and no file
run "settings control" dummy runner --ticks 90 "${BASE_ARGS[@]}" --messages off --input "$SETIN"
[ ! -f "$DIR/saves/settings.txt" ] && [ "$(grep -c '^SETTING row=' <<< "$OUT")" = 0 ] || fail "control: settings changed with --messages off"
echo "  [ok] control: no settings with --messages off"

# order of power: command line, environment, file, default; a damaged file means the defaults, unknown lines stay
NOD=(--border handheld --width 640 --height 480 --messages on)
PRESET=$'volume=3\nlook=glow\ncalm=1\nspeed=1\nsomething=else\n' run "file" dummy runner --ticks 3 "${NOD[@]}"
grep -q '^SETTINGS volume=3 look=glow border=handheld calm=1 speed=1$' <<< "$OUT" || fail "the file's choices are not used: $(grep '^SETTINGS' <<< "$OUT")"
PRESET=$'volume=3\nlook=glow\ncalm=1\nspeed=1\n' EMBER_POCKET_DISPLAY=crisp EMBER_POCKET_CALM=0 EMBER_POCKET_VOLUME=5 EMBER_POCKET_SHOW_SPEED=0 run "env" dummy runner --ticks 3 "${NOD[@]}"
grep -q '^SETTINGS volume=5 look=crisp border=handheld calm=0 speed=0$' <<< "$OUT" || fail "the environment does not win over the file: $(grep '^SETTINGS' <<< "$OUT")"
PRESET=$'volume=3\nlook=glow\n' EMBER_POCKET_DISPLAY=crisp EMBER_POCKET_VOLUME=5 run "cli" dummy runner --ticks 3 "${NOD[@]}" --display off --volume 9 --calm --show-speed on
grep -q '^SETTINGS volume=9 look=off border=handheld calm=1 speed=1$' <<< "$OUT" || fail "the command line does not win: $(grep '^SETTINGS' <<< "$OUT")"
PRESET=$'volume=3\nlook=glow\n\001\002 garbage' run "damaged" dummy runner --ticks 3 "${NOD[@]}"
grep -q '^SETTINGS volume=7 look=soft border=handheld calm=0 speed=0$' <<< "$OUT" || fail "a damaged file must mean the defaults: $(grep '^SETTINGS' <<< "$OUT")"
PRESET=$'border=full\n' run "file border" dummy runner --ticks 3 --width 640 --height 480 --messages on --display off
grep -q '^SETTINGS .* border=full ' <<< "$OUT" || fail "the file's border is not used: $(grep '^SETTINGS' <<< "$OUT")"
PRESET=$'border=full\n' EMBER_POCKET_BORDER=handheld run "env border" dummy runner --ticks 3 --width 640 --height 480 --messages on --display off
grep -q '^SETTINGS .* border=handheld ' <<< "$OUT" || fail "the environment's border does not win over the file: $(grep '^SETTINGS' <<< "$OUT")"
PRESET=$'border=full\n' EMBER_POCKET_BORDER=handheld run "cli border" dummy runner --ticks 3 --width 640 --height 480 --messages on --display off --border full
grep -q '^SETTINGS .* border=full ' <<< "$OUT" || fail "the command line's border does not win: $(grep '^SETTINGS' <<< "$OUT")"
# a one-off choice of a start script is not stored by touching another row: only the changed row is written
EMBER_POCKET_CALM=1 run "one-off" dummy runner --ticks 60 "${ARGS[@]}" --input "20:192,25:0,30:128,33:0,40:2,42:0"
grep -q '^volume=8$' "$DIR/saves/settings.txt" && ! grep -q '^calm=' "$DIR/saves/settings.txt" || fail "a one-off calm was stored with the volume: $(cat "$DIR/saves/settings.txt")"
PRESET=$'# kept\nvolume=2\nnewer_key=1\n' run "unknown kept" dummy runner --ticks 90 "${ARGS[@]}" --input "$SETIN"
grep -q '^# kept$' "$DIR/saves/settings.txt" && grep -q '^newer_key=1$' "$DIR/saves/settings.txt" || fail "unknown lines were lost: $(cat "$DIR/saves/settings.txt")"
echo "  [ok] settings file: the order of power (command line, environment, file, default), a damaged file gives the defaults, unknown lines stay"

# the speed counter: a number in the corner of the game's picture (a stamp on the flat picture too), a SPEED line on stdout each second
run "speed off" dummy runner --ticks 130 "${NOD[@]}" --display off; cp "$PPM" "$TMP/speed_off.ppm"
[ "$(grep -c '^SPEED ' <<< "$OUT")" = 0 ] || fail "speed off: SPEED lines come with the counter off"
run "speed on" dummy runner --ticks 130 "${NOD[@]}" --display off --show-speed on
[ "$(grep -c '^SPEED pictures=' <<< "$OUT")" -ge 1 ] || fail "speed on: no SPEED line"
[ "$("${CHECK[@]}" same "$TMP/speed_off.ppm" "$PPM")" = 1 ] && fail "speed on: the picture shows no counter"
rm -f "$TMP/speed_off.ppm"
echo "  [ok] the speed counter: a number in the picture's corner and a SPEED line each second; off: neither"

# a lost window focus pauses the game and writes the save; coming back does not resume; the handhelds' own video drivers do not pause
run "focus" dummy runner --ticks 80 "${ARGS[@]}" --lifecycle-script "25:blur;45:focus"
[ "$(traced)" = "0 10 20 " ] || fail "focus lost: the game did not stop where it was: '$(traced)'"
panel_shown || fail "focus lost: no pause screen (and none after the focus came back)"
[ -f "$DIR/saves/runner.epsav" ] || [ -f "$DIR/scripts/runner.epsav" ] || fail "focus lost: the save was not written"
echo "  [ok] focus lost: PAUSED over the game, the save written, and the screen stays when the focus comes back"
EMBER_POCKET_FOCUS_DRIVER=kmsdrm run "focus kmsdrm" dummy runner --ticks 80 "${ARGS[@]}" --lifecycle-script "25:blur;45:focus"
[ "$(traced)" = "0 10 20 30 40 50 60 70 80 " ] && no_panel || fail "kmsdrm: a false focus event paused the game: '$(traced)'"
EMBER_POCKET_FOCUS_DRIVER=mali run "focus mali" dummy runner --ticks 80 "${ARGS[@]}" --lifecycle-script "25:blur;45:focus"
[ "$(traced)" = "0 10 20 30 40 50 60 70 80 " ] || fail "mali: a false focus event paused the game"
run "focus while opening" dummy runner --ticks 80 "${ARGS[@]}" --lifecycle-script "0:blur;11:blur"
[ "$(traced)" = "0 10 20 30 40 50 60 70 80 " ] && no_panel || fail "a focus loss while the window opens paused the game before it began: '$(traced)'"
echo "  [ok] focus: a loss in the first fifth of a second (the window is opening) does not pause"
run "focus control" dummy runner --ticks 80 "${BASE_ARGS[@]}" --messages off --lifecycle-script "25:blur;45:focus"
[ "$(traced)" = "0 10 20 30 40 50 60 70 80 " ] || fail "control: the focus paused the game with --messages off"
echo "  [ok] focus: no pause on kmsdrm and mali, and none with --messages off"

# --watch: the file is swapped in while the game runs (state kept); a broken change leaves the old game running and shows the message with its line
WATCHDIR="$TMP/watch"; mkdir -p "$WATCHDIR/saves"; CASES+=("$WATCHDIR")
watch_cart() {   # watch_cart FILE VERSION: version 1 traces T and the counter every 10 ticks; version 2 traces V2T and the counter
    local f="$1" v="$2" mark="T"
    if [ "$v" = 2 ]; then mark="V2T"; fi
    cat > "$f.tmp" << CART
global t: i64 = 0;
@entry
fn start() { trace("START"); }
@on_tick
fn tick() { cls(3); color(11); rect(10 + t % 100, 20, 24, 24); t += 1; if (t % 10 == 0) { trace("$mark"); tracen(t); } }
CART
    mv -f "$f.tmp" "$f"
}
wait_for() {   # wait_for FILE PATTERN SECONDS
    local n=$(( $3 * 20 ))
    for _ in $(seq 1 "$n"); do grep -q "$2" "$1" 2>/dev/null && return 0; sleep 0.05; done
    return 1
}
watch_run() {   # watch_run LABEL SWAPTICKS... : sets WOUT; env of the caller reaches the program
    local lab="$1"; shift
    local g="$WATCHDIR/$lab.ember" o="$WATCHDIR/$lab.out"
    watch_cart "$g" 1
    ( export SDL_VIDEODRIVER="${WATCH_DRV:-dummy}" SDL_AUDIODRIVER=dummy EMBER_POCKET_WATCH_MS=50
      exec timeout -k 5 60 stdbuf -oL "$BIN" --scripts-dir "$WATCHDIR" --saves-dir "$WATCHDIR/saves" --watch "$g" --seed 42 --status off \
          "${WATCH_ARGS[@]:-${BASE_ARGS[@]}}" --messages on "$@" > "$o" 2>&1 ) &
    WPID=$!
    CASES+=("$WATCHDIR")
}
watch_run_file() {   # like watch_run, for a file that is already in $WATCHDIR (name without .ember)
    local lab="$1"; shift
    local g="$WATCHDIR/$lab.ember" o="$WATCHDIR/$lab.out"
    ( export SDL_VIDEODRIVER="${WATCH_DRV:-dummy}" SDL_AUDIODRIVER=dummy EMBER_POCKET_WATCH_MS=50
      exec timeout -k 5 60 stdbuf -oL "$BIN" --scripts-dir "$WATCHDIR" --saves-dir "$WATCHDIR/saves" --watch "$g" --seed 42 --status off \
          "${WATCH_ARGS[@]:-${BASE_ARGS[@]}}" --messages on "$@" > "$o" 2>&1 ) &
    WPID=$!
}
# a good change
watch_run good --ticks 300
G="$WATCHDIR/good.ember"; O="$WATCHDIR/good.out"
wait_for "$O" '^30$' 10 || { kill "$WPID" 2>/dev/null || true; fail "watch: the game did not run: $(cat "$O")"; }
watch_cart "$G" 2
wait_for "$O" '^V2T$' 10 || { kill "$WPID" 2>/dev/null || true; fail "watch: the new version never ran: $(cat "$O")"; }
wait "$WPID" || true
grep -q '^SWAP rc=1 ' "$O" || fail "watch: no good SWAP line: $(grep SWAP "$O")"
[ "$(grep -c '^START$' "$O")" = 1 ] || fail "watch: the game started again ($(grep -c '^START$' "$O") starts): a swap is not a restart"
FIRST_V2="$(grep -A1 '^V2T$' "$O" | sed -n 2p)"
[ "${FIRST_V2:-0}" -ge 40 ] || fail "watch: the counter did not go on across the swap (first number of version 2 is '$FIRST_V2')"
echo "  [ok] --watch: a changed file is swapped in while the game runs, no second START, the counter goes on (first value '$FIRST_V2')"
# control: a watcher that restarts the game starts the counter again
EMBER_POCKET_WATCH_COLD=1 watch_run cold --ticks 300
G="$WATCHDIR/cold.ember"; O="$WATCHDIR/cold.out"
wait_for "$O" '^30$' 10 || { kill "$WPID" 2>/dev/null || true; fail "watch control: the game did not run"; }
watch_cart "$G" 2
wait_for "$O" '^V2T$' 10 || { kill "$WPID" 2>/dev/null || true; fail "watch control: the new version never ran"; }
wait "$WPID" || true
FIRST_COLD="$(grep -A1 '^V2T$' "$O" | sed -n 2p)"
[ "${FIRST_COLD:-0}" -ge 40 ] && fail "control: a restarting watcher still passed the 'counter goes on' check ($FIRST_COLD)"
echo "  [ok] control: a watcher that restarts the game fails the counter check (first value '$FIRST_COLD')"
# a broken change: the old game stays, the message names the line; OK closes it and the next good change swaps
watch_run broken --ticks 420 --input "150:16,152:0,200:16,202:0,250:16,252:0"
G="$WATCHDIR/broken.ember"; O="$WATCHDIR/broken.out"
wait_for "$O" '^30$' 10 || { kill "$WPID" 2>/dev/null || true; fail "watch broken: the game did not run"; }
cat > "$G.tmp" << 'CART'
global t: i64 = 0;
@entry
fn start() { trace("START"); }
@on_tick
fn tick() { cls(3); t += 1;
    let x: i64 = ;
}
CART
mv -f "$G.tmp" "$G"
wait_for "$O" '^SWAP rc=-1' 10 || { kill "$WPID" 2>/dev/null || true; fail "watch broken: the broken file was not refused: $(tail -5 "$O")"; }
grep -q "^parse"$'\t'"6"$'\t' "$O" || { kill "$WPID" 2>/dev/null || true; fail "watch broken: the report does not name line 6: $(grep -v '^[0-9T]*$' "$O" | tail -5)"; }
sleep 0.5
grep -q '^V2T$' "$O" && { kill "$WPID" 2>/dev/null || true; fail "watch broken: the broken version ran"; }
grep -q 'sema\|parse\|syntax\|error' "$O" || true
wait_for "$O" '^40$' 20 || { kill "$WPID" 2>/dev/null || true; fail "watch broken: after OK the old game did not go on: $(tail -8 "$O")"; }
watch_cart "$G" 2
wait_for "$O" '^V2T$' 10 || { kill "$WPID" 2>/dev/null || true; fail "watch broken: the fixed file never ran: $(tail -5 "$O")"; }
wait "$WPID" || true
echo "  [ok] --watch: a broken change is refused (SWAP rc=-1), the old game goes on after OK, and the fixed file swaps in"
# a change that stops the game (a trap in its tick): the stop screen; the mended file is taken while that screen is up, without a press
# (before, the screen kept every change out and START AGAIN loaded the text that had stopped: twice, and the cursor stood on MENU)
trap_cart() {   # trap_cart FILE BAD(0|1)
    local f="$1" bad=""
    if [ "$2" = 1 ]; then bad="arr[t + 4] = 1;"; fi
    cat > "$f.tmp" << CART
global t: i64 = 0;
global arr: i64[4];
@entry
fn start() { trace("START"); }
@on_tick
fn tick() { cls(3); t += 1; $bad if (t % 10 == 0) { trace("${3:-T}"); tracen(t); } }
CART
    mv -f "$f.tmp" "$f"
}
watch_run trapfix --ticks 420
G="$WATCHDIR/trapfix.ember"; O="$WATCHDIR/trapfix.out"
wait_for "$O" '^30$' 10 || { kill "$WPID" 2>/dev/null || true; fail "watch trap: the game did not run"; }
trap_cart "$G" 1
wait_for "$O" '^trap in cart' 10 || { kill "$WPID" 2>/dev/null || true; fail "watch trap: the changed game did not stop: $(tail -5 "$O")"; }
sleep 0.3
trap_cart "$G" 0 V2T
wait_for "$O" '^V2T$' 10 || { kill "$WPID" 2>/dev/null || true; fail "watch trap: the mended file was not taken while the stop screen was up: $(grep -v '^[0-9T]*$' "$O" | tail -6)"; }
wait "$WPID" || true
[ "$(grep -c '^START$' "$O")" = 1 ] && [ "$(grep -c '^BOOT ' "$O")" = 1 ] || fail "watch trap: the game was started again instead of swapped: $(grep -c '^BOOT ' "$O") loads"
[ "$(grep -c '^SWAP rc=1 ' "$O")" = 2 ] || fail "watch trap: want two good swaps: $(grep '^SWAP' "$O")"
echo "  [ok] --watch: a change that stops the game shows the stop screen, and the mended file swaps in while that screen is up"
# a change between the program's read of the file and the start of the watching (the window opens in between; here the display gate holds
# it open for 1.5 s) is not lost
GATE="$WATCHDIR/gate.fifo"; mkfifo "$GATE"
watch_run early --ticks 200 --display-gate "$GATE" --display-gate-ms 1500
G="$WATCHDIR/early.ember"; O="$WATCHDIR/early.out"
wait_for "$O" '^BOOT ' 10 || { kill "$WPID" 2>/dev/null || true; rm -f "$GATE"; fail "watch early: the game was not loaded: $(cat "$O")"; }
grep -q '^DISPLAY gate=' "$O" && { kill "$WPID" 2>/dev/null || true; rm -f "$GATE"; fail "watch early: the gate was over before the change (a busy machine?): run again"; }
watch_cart "$G" 2
wait_for "$O" '^V2T$' 15 || { kill "$WPID" 2>/dev/null || true; rm -f "$GATE"; fail "watch early: a change made before the watching began was lost: $(grep -v '^[0-9T]*$' "$O" | tail -6)"; }
wait "$WPID" || true
rm -f "$GATE"
grep -q '^DISPLAY gate=timeout' "$O" || fail "watch early: the gate did not hold the window back: $(grep '^DISPLAY' "$O")"
echo "  [ok] --watch: a change made while the window was still opening is swapped in"
# F2 opens the settings from the keyboard, without the pause screen
run "f2" dummy runner --ticks 60 "${ARGS[@]}" --lifecycle-script "25:f2" --input "40:2,42:0"
[ "$(traced)" = "0 10 20 " ] && panel_shown || fail "F2: no settings screen over the standing game: '$(traced)'"
grep -q '^SETTING row=0 volume=8 ' <<< "$OUT" || fail "F2: Right did not change the first row: $(grep '^SETTING' <<< "$OUT")"
echo "  [ok] F2 opens the settings"

# the MENU button of the full border on a touch screen or with the mouse: a tap pauses, a hold still goes to the launcher (window 1080 x 1920:
# MENU at 894,1234, the layout of test_headless.sh section 15)
FULL=(--display off --border full --width 1080 --height 1920 --messages on)
run "menu tap" dummy runner --ticks 40 "${FULL[@]}" --pointer-script "20:894,1234,d;25:894,1234,u"
panel_shown || fail "a tap of MENU did not show the pause screen"
run "menu tap control" dummy runner --ticks 40 --display off --border full --width 1080 --height 1920 --messages off --pointer-script "20:894,1234,d;25:894,1234,u"
no_panel || fail "control: a tap of MENU paused with --messages off"
run "menu hold" dummy runner --ticks 100 "${FULL[@]}" --pointer-script "20:894,1234,d;80:894,1234,u"
grep -q '^DONE cart=launcher' <<< "$OUT" || fail "a hold of MENU must still go to the launcher: $(echo "$OUT" | grep DONE)"
echo "  [ok] MENU button: a tap pauses, a hold goes to the launcher"

# the interface other parts use (the shader system's "drawn without its graphics" / "try again"): any title, lines and choices with their own ids
run "custom message" dummy runner --ticks 60 "${ARGS[@]}" --test-message 20 --input "30:8,32:0,35:16,37:0"
grep -q '^MESSAGE choice=101$' <<< "$OUT" || fail "the example message: choice 2 (id 101) did not come back: $(echo "$OUT" | grep MESSAGE)"
[ "$(traced)" = "0 10 20 30 40 " ] || fail "the example message: the game's ticks '$(traced)': stopped at 20, the screen closed, went on"
run "custom message shown" dummy runner --ticks 40 "${ARGS[@]}" --test-message 20
panel_shown || fail "the example message is not in the window"
run "custom message control" dummy runner --ticks 40 "${BASE_ARGS[@]}" --messages off --test-message 20
no_panel || fail "control: the example message shows with --messages off"
echo "  [ok] the message interface: title, lines, two choices with the caller's ids; the choice comes back, the game goes on"

# a game that does not start (launched from the launcher): the player is told over the launcher, not only in the log. A cart that does not
# load (a hostile shader of the shader branch: a loop that never ends) and one whose @entry traps
HOSTILE=endless run "did not load" dummy launcher --ticks 60 "${ARGS[@]}" --input "10:16,12:0"
grep -q "cart 'aaa_endless' did not start" <<< "$OUT" || fail "the hostile cart was not launched: $OUT"
big_panel || fail "a game that does not load: no message in the window"
HOSTILE=endless run "did not load ok" dummy launcher --ticks 90 "${ARGS[@]}" --input "10:16,12:0,40:16,42:0"
! big_panel && grep -q '^DONE cart=launcher' <<< "$OUT" || fail "OK did not close the message over the launcher"
HOSTILE=endless run "did not load control" dummy launcher --ticks 60 "${BASE_ARGS[@]}" --messages off --input "10:16,12:0"
! big_panel || fail "control: the message is there with --messages off"
cat > "$TMP/bad_entry.ember" << 'CART'
global a: i64[4];
@entry
fn start() { let i: i64 = 9; a[i] = 1; }
@on_tick
fn tick() { cls(2); }
CART
N=$((N + 1)); DIR="$TMP/c$N"; mkdir -p "$DIR/scripts" "$DIR/saves"; CASES+=("$DIR"); cp "$TMP/bad_entry.ember" "$DIR/scripts/aaa_bad_entry.ember"; rm -f "$TMP/bad_entry.ember"
OUT="$( ( export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
          timeout -k 5 60 "$BIN" --scripts-dir "$DIR/scripts" --saves-dir "$DIR/saves" --seed 42 --status off --dump-window-ppm "$DIR/win.ppm" --ticks 60 "${ARGS[@]}" --input "10:16,12:0" 2>&1 ) )" || fail "bad @entry run: $OUT"
PPM="$DIR/win.ppm"
grep -q "cart 'aaa_bad_entry' did not start" <<< "$OUT" || fail "the @entry cart was not launched: $OUT"
big_panel || fail "a game whose @entry stops: no message in the window"
echo "  [ok] a game that does not load, or whose @entry stops, shows 'DID NOT START' over the launcher; OK closes it; --messages off shows nothing"

# ---- 4. the system's lifecycle events --------------------------------------------------------------------------------------------------
run "background" dummy runner --ticks 60 "${ARGS[@]}" --lifecycle-script "25:bg;40:fg"
[ "$(traced)" = "0 10 20 " ] || fail "background: the game kept ticking: '$(traced)'"
panel_shown || fail "background: no pause screen on return"
[ -f "$DIR/scripts/runner.epsav" ] || fail "background: the save was not written"
echo "  [ok] background: the save is written, the game stops, the pause screen waits on return"
run "background resume" dummy runner --ticks 90 "${ARGS[@]}" --lifecycle-script "25:bg;40:fg" --input "50:16,52:0"
[ "$(traced)" = "0 10 20 30 40 50 60 " ] || fail "background resume: '$(traced)'"
echo "  [ok] background then A: the game goes on from tick 25 without a jump"
run "background control" dummy runner --ticks 60 "${BASE_ARGS[@]}" --messages off --lifecycle-script "25:bg;40:fg"
[ "$(traced)" = "0 10 20 " ] && fail "control: the game stopped at background with --messages off"
echo "  [ok] control: nothing stops with --messages off"
run "terminate" dummy runner --ticks 90 "${ARGS[@]}" --lifecycle-script "35:term"
[ "$RC" = 0 ] || fail "terminate: exit $RC"
grep -q '^DONE cart=runner' <<< "$OUT" || fail "terminate: no orderly end"
echo "  [ok] terminate: orderly end, exit 0"

# ---- 5. SIGTERM ---------------------------------------------------------------------------------------------------------------------------
N=$((N + 1)); DIR="$TMP/c$N"; mkdir -p "$DIR/scripts" "$DIR/saves"; CASES+=("$DIR"); write_carts "$DIR/scripts"
( export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
  exec "$BIN" --scripts-dir "$DIR/scripts" --saves-dir "$DIR/saves" --cart runner --seed 42 --status off "${ARGS[@]}" > "$DIR/term.out" 2>&1 ) &
PID=$!
for _ in $(seq 1 100); do [ -f "$DIR/scripts/runner.epsav" ] && break; sleep 0.1; done
[ -f "$DIR/scripts/runner.epsav" ] || { kill -KILL "$PID" 2>/dev/null || true; fail "SIGTERM: the game never ran"; }
sleep 0.7
kill -TERM "$PID"
RC=0; wait "$PID" || RC=$?
[ "$RC" = 0 ] || fail "SIGTERM: exit code $RC, want 0 (an orderly end)"
# the save is whole: a new start of the same game reads a value the first one wrote
OUT="$( ( export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
          timeout -k 5 60 "$BIN" --scripts-dir "$DIR/scripts" --saves-dir "$DIR/saves" --cart runner --seed 42 --status off --ticks 2 "${ARGS[@]}" 2>&1 ) )" || fail "SIGTERM: the restart failed: $OUT"
first="$(traced | awk '{print $1}')"
[ "${first:-0}" -ge 5 ] || fail "SIGTERM: the save holds '$first', want a value the first run wrote (>= 5)"
echo "  [ok] SIGTERM: exit 0, the save is whole (a restart reads $first)"

# SIGHUP (a closed terminal or ssh session): the same orderly end
N=$((N + 1)); DIR="$TMP/c$N"; mkdir -p "$DIR/scripts" "$DIR/saves"; CASES+=("$DIR"); write_carts "$DIR/scripts"
( export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
  exec "$BIN" --scripts-dir "$DIR/scripts" --saves-dir "$DIR/saves" --cart runner --seed 42 --status off "${ARGS[@]}" > "$DIR/hup.out" 2>&1 ) &
PID=$!
for _ in $(seq 1 100); do [ -f "$DIR/scripts/runner.epsav" ] && break; sleep 0.1; done
sleep 0.5
kill -HUP "$PID"
RC=0; wait "$PID" || RC=$?
[ "$RC" = 0 ] || fail "SIGHUP: exit code $RC, want 0 (it was 129 before the handler)"
echo "  [ok] SIGHUP: exit 0"

# ---- 6. every border, Calm, and OpenGL ------------------------------------------------------------------------------------------------------
shown_in() {   # shown_in LABEL DRIVER CART TICKS ARGS...
    local label="$1" drv="$2" cart="$3" ticks="$4"
    shift 4
    run "$label" "$drv" "$cart" --ticks "$ticks" "$@" --messages on
    [ "$RC" = 0 ] || fail "$label: exit $RC: $OUT"
    panel_shown || fail "$label: no panel in the window ($(amber_white)): $(echo "$OUT" | grep -E 'DISPLAY|WINDOW|warning')"
    echo "  [ok] $label (renderer $(field renderer), amber/white $(amber_white))"
}
shown_in "full border, flat" dummy stop_save 60 --display off --border full --width 540 --height 960
shown_in "handheld with the status bar, flat" dummy stop_save 60 --display off --border handheld --width 640 --height 480 --status on
shown_in "handheld, Calm, flat" dummy stop_save 60 --display off --border handheld --width 640 --height 480 --calm
shown_in "bare screen (--fit), flat" dummy stop_save 60 --display off --border handheld --width 640 --height 480 --fit

echo "test_messages: with the screen shaders (OpenGL ES through Mesa's software device)"
if [ -z "$GLTEST" ] || [ ! -x "$GLTEST" ]; then
    skip "no pocket_display_gl_test given"
else
    devs="$("$GLTEST" --list-egl-devices 2>&1 || true)"
    idx="$(echo "$devs" | sed -n 's/^software=\([0-9][0-9]*\)$/\1/p' | head -n 1)"
    if [ -z "$idx" ]; then
        skip "no software EGL device: $(echo "$devs" | tr '\n' ' ')"
    else
        export SDL_HINT_EGL_DEVICE="$idx" LIBGL_ALWAYS_SOFTWARE=1
        run "gl probe" offscreen stop_save --ticks 40 --display soft --border handheld --width 640 --height 480 --messages on
        if grep -q 'OpenGL ES 2.0 unavailable' <<< "$OUT"; then
            skip "SDL's offscreen driver could not make an OpenGL ES 2.0 context here"
        else
            grep -q '^DISPLAY gles2 ' <<< "$OUT" || fail "gl probe: no gles2 line: $OUT"
            for look in soft crisp glow; do
                shown_in "GL $look, handheld, JIT" offscreen stop_save 60 --display "$look" --border handheld --width 640 --height 480
                [ "$(field renderer)" = gles2 ] || fail "GL $look: renderer $(field renderer)"
            done
            shown_in "GL soft, full border, interpreter" offscreen stop_first 60 --display soft --border full --width 540 --height 960 --interp
            shown_in "GL soft, drawing code" offscreen stop_draw 120 --display soft --border handheld --width 640 --height 480
            shown_in "GL soft, Calm" offscreen stop_save 80 --display soft --border handheld --width 640 --height 480 --calm
            shown_in "GL soft, handheld with the status bar" offscreen stop_save 60 --display soft --border handheld --width 720 --height 720 --status on
            run "gl pause" offscreen runner --ticks 40 --display soft --border handheld --width 640 --height 480 --messages on --input "20:192,25:0"
            panel_shown || fail "GL pause: no pause screen"
            run "gl again" offscreen stop_save --ticks 90 --display soft --border handheld --width 640 --height 480 --messages on --input "60:16,63:0"
            [ "$(count START)" = 2 ] && no_panel || fail "GL START AGAIN: the game did not start again with the panel gone ($(count START) starts, $(amber_white))"
            # a game drawn by @shader functions on the GPU: the screen takes the GPU's last picture as its ground and the display stops reading
            # the shader textures; after the pause the shaders are back
            run "gl shader stop" offscreen stop_shader --ticks 60 --display soft --border handheld --width 640 --height 480 --messages on
            if grep -q '^SHADER gpu on' <<< "$OUT"; then
                panel_shown || fail "GL shader game: no stop screen over the GPU picture ($(amber_white)): $OUT"
                run "gl shader pause" offscreen run_shader --ticks 80 --display soft --border handheld --width 640 --height 480 --messages on --input "20:192,25:0,45:192,50:0"
                grep -q '^SHADER gpu on' <<< "$OUT" && no_panel || fail "GL shader game: after resume the panel is still there or the GPU path is off ($(amber_white))"
                [ "$(traced)" = "0 10 20 30 40 50 " ] || fail "GL shader game: pause and resume: '$(traced)'"
                run "gl shader pause shown" offscreen run_shader --ticks 40 --display soft --border handheld --width 640 --height 480 --messages on --input "20:192,25:0"
                panel_shown || fail "GL shader game: no pause screen"
                echo "  [ok] GL: a game drawn on the GPU by @shader: stop screen, pause screen, and the shaders back after resume"
                # the settings over a shader game (pause, SELECT, BACK, resume), and Calm switched on live: the shaders are still on, nothing is left over
                run "gl shader settings" offscreen run_shader --ticks 80 --display soft --border handheld --width 640 --height 480 --messages on --input "20:192,25:0,30:128,33:0,40:32,42:0,50:192,55:0"
                grep -q '^SHADER gpu on' <<< "$OUT" && no_panel || fail "GL shader game: after the settings and BACK the panel is still there or the GPU path is off ($(amber_white))"
                [ "$(traced)" = "0 10 20 30 40 50 " ] || fail "GL shader game: settings then resume: '$(traced)'"
                run "gl shader calm live" offscreen run_shader --ticks 100 --display soft --border handheld --width 640 --height 480 --messages on --input "20:192,25:0,30:128,33:0,35:8,37:0,38:8,40:0,41:8,43:0,44:2,46:0,50:32,52:0,60:192,65:0"
                grep -q '^SETTING row=3 .* calm=1 ' <<< "$OUT" || fail "GL shader game: Calm was not switched on by the settings: $(grep '^SETTING' <<< "$OUT")"
                grep -q '^SHADER gpu on' <<< "$OUT" && no_panel || fail "GL shader game: with Calm on live the GPU path is off or the panel stays ($(amber_white))"
                echo "  [ok] GL: the settings over a shader game, Calm switched on live, and the shaders still run after BACK and resume"
                # the look key (F3, on a pad L1+R1) and the SCREEN LOOK row are one choice: after the key the row steps from the look that is shown
                run "gl look key" offscreen runner --ticks 80 --display soft --border handheld --width 640 --height 480 --messages on --lifecycle-script "10:f3" --input "20:192,25:0,30:128,33:0,35:8,37:0,40:2,42:0"
                grep -q '^DISPLAY look=glow$' <<< "$OUT" || fail "GL look key: F3 did not go from soft to glow: $(grep '^DISPLAY look' <<< "$OUT")"
                grep -q '^SETTING row=1 .* look=off ' <<< "$OUT" || fail "GL look key: the row did not step on from the look the key chose (glow): $(grep '^SETTING' <<< "$OUT")"
                echo "  [ok] GL: the look key and the SCREEN LOOK row agree"
                # a look of off that the settings screen stored (no --display on the command line, as the handheld launchers start the program):
                # the window still has its GL context, so the SCREEN LOOK row leaves off again at once, without a restart
                PRESET=$'look=off\n' run "gl stored off" offscreen runner --ticks 80 --border handheld --width 640 --height 480 --messages on --input "20:192,25:0,30:128,33:0,35:8,37:0,40:2,42:0"
                grep -q '^SETTINGS .* look=off ' <<< "$OUT" && grep -q '^DISPLAY gles2 ' <<< "$OUT" || fail "GL stored off: a stored look of off must still open the GL window: $(grep '^SETTINGS\|^DISPLAY\|display:' <<< "$OUT")"
                grep -q '^SETTING row=1 .* look=crisp ' <<< "$OUT" && ! grep -q 'screen looks need' <<< "$OUT" || fail "GL stored off: the row could not leave off: $(grep '^SETTING \|display:' <<< "$OUT")"
                run "gl explicit off" offscreen runner --ticks 20 --display off --border handheld --width 640 --height 480 --messages on
                grep -q '^DISPLAY gles2 ' <<< "$OUT" && fail "GL explicit off: --display off must stay the flat presenter"
                echo "  [ok] GL: a stored look of off keeps the GL window (the row leaves off at once); --display off stays the flat presenter"
                # --watch with an edited @shader body: the swap compiles the new GLSL
                WG=(--display soft --border handheld --width 640 --height 480)
                cat > "$WATCHDIR/gshw.ember" << 'CART'
global n: i64 = 0;
@entry
fn start() { trace("START"); }
@shader
fn bands(x: f32, y: f32) -> i64 { return 3 + ((x * 0.1) as i64 % 8); }
@on_tick
fn tick() { n += 1; shade(bands); if (n % 10 == 0) { trace("T"); tracen(n); } }
CART
                WATCH_DRV=offscreen; WATCH_ARGS=("${WG[@]}")
                watch_run_file gshw --ticks 300
                WATCH_DRV=dummy; WATCH_ARGS=()
                wait_for "$WATCHDIR/gshw.out" '^SHADER gpu on' 20 || { kill "$WPID" 2>/dev/null || true; fail "GL watch: the shaders did not start: $(tail -5 "$WATCHDIR/gshw.out")"; }
                sed 's/3 + ((x \* 0.1)/6 + ((y * 0.1)/' "$WATCHDIR/gshw.ember" > "$WATCHDIR/gshw.tmp"; mv -f "$WATCHDIR/gshw.tmp" "$WATCHDIR/gshw.ember"
                wait "$WPID" || true
                grep -q '^SWAP rc=1 ' "$WATCHDIR/gshw.out" || fail "GL watch: no swap: $(grep -v '^[0-9T]*$' "$WATCHDIR/gshw.out" | tail -6)"
                [ "$(grep -c '^SHADER 0 ' "$WATCHDIR/gshw.out")" -ge 2 ] || fail "GL watch: the edited @shader was not built again: $(grep '^SHADER' "$WATCHDIR/gshw.out")"
                echo "  [ok] GL: --watch with an edited @shader body builds the new shader and the game goes on"
            else
                skip "the context has no OpenGL ES 3.0 for the @shader cases"
            fi
            # The shader guard (console/display/shader_pace.hpp) speaks to the player: too slow (the limits made tiny by the test variables), and
            # "stopped the device last time" (a marker left by a run that was killed)
            PACE=(EMBER_SHADER_PACE_SLOW_MS=0.0001 EMBER_SHADER_PACE_BAD_MS=0.0002)
            GLA=(--display soft --border handheld --width 640 --height 480)
            N=$((N + 1)); DIR="$TMP/c$N"; mkdir -p "$DIR/scripts" "$DIR/saves"; CASES+=("$DIR"); write_carts "$DIR/scripts"; PPM="$DIR/win.ppm"
            slow() { OUT="$( ( export SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy ${PACE[@]+"${PACE[@]}"}
                timeout -k 5 120 "$BIN" --scripts-dir "$DIR/scripts" --saves-dir "$DIR/saves" --cart slowgpu --seed 42 --status off --dump-window-ppm "$PPM" "$@" 2>&1 ) )" || fail "guard slow: $OUT"; }
            # (the guard judges pictures, and how many ticks lie between two of them is the machine's business: each run has 200 ticks for the message to come, and what follows is counted from there)
            slow --ticks 200 "${GLA[@]}" --messages on
            grep -q 'the GPU path is off (off:' <<< "$OUT" || fail "guard slow: the guard did not switch the shaders off: $OUT"
            panel_shown || fail "guard slow: no NO GRAPHICS message in the window"
            slow --ticks 255 "${GLA[@]}" --messages on --input "200:16,202:0"      # CARRY ON is the only choice
            no_panel || fail "guard slow: CARRY ON did not close the message"
            # The game stood from the message's tick to the press, and then ran its 55 ticks: the last number it says (every tenth tick) is 50 or 60 after the last before the message. Had it not stood, it
            # would say 250; had it stopped for good, or the message come again, nothing after the press.
            last="$(grep -E '^[0-9]+$' <<< "$OUT" | tail -n 1 || true)"
            before="$(sed '/the GPU path is off/,$d' <<< "$OUT" | grep -E '^[0-9]+$' | tail -n 1 || true)"
            ran=$(( ${last:-0} - ${before:-0} ))
            [ "$ran" = 50 ] || [ "$ran" = 60 ] || fail "guard slow: the game stopped or the message came again: '$(traced)', the message after '${before:-0}'"
            slow --ticks 200 "${GLA[@]}" --messages off
            no_panel || fail "guard slow control: the message is there with --messages off"
            grep -q 'the GPU path is off' <<< "$OUT" || fail "guard slow control: the stderr line is gone"
            echo "  [ok] the guard switched the graphics off for being too slow: NO GRAPHICS over the game, CARRY ON goes on (shown once), the control shows nothing but the log line"
            # stopped the device last time: kill the program while its shaders are unproven, then start again
            N=$((N + 1)); DIR="$TMP/c$N"; mkdir -p "$DIR/scripts" "$DIR/saves"; CASES+=("$DIR"); write_carts "$DIR/scripts"; PPM="$DIR/win.ppm"
            ( export SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy
              exec "$BIN" --scripts-dir "$DIR/scripts" --saves-dir "$DIR/saves" --cart slowgpu --seed 42 --status off "${GLA[@]}" > "$DIR/kill.out" 2>&1 ) &
            PID=$!
            for _ in $(seq 1 500); do [ -f "$DIR/shader_pace/shader.booting" ] && break; sleep 0.02; done
            [ -f "$DIR/shader_pace/shader.booting" ] || { kill -KILL "$PID" 2>/dev/null || true; fail "guard locked: no marker was written"; }
            sleep 0.15; kill -KILL "$PID"; wait "$PID" 2>/dev/null || true
            PACE=()
            slow --ticks 60 "${GLA[@]}" --messages on
            grep -q 'STOPPED THE MACHINE LAST TIME' <<< "$OUT" || fail "guard locked: the guard did not find the marker: $OUT"
            panel_shown || fail "guard locked: no message in the window"
            grep -q '^SHADER gpu on' <<< "$OUT" && fail "guard locked: the shaders ran although the guard locked them"
            echo "  [ok] the graphics stopped the device last time: NO GRAPHICS with TRY AGAIN, the game drawn without them"
            # the same marker again (a second kill) is the lasting lock; TRY AGAIN is the guard's way back
            ( export SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy
              exec "$BIN" --scripts-dir "$DIR/scripts" --saves-dir "$DIR/saves" --cart slowgpu --seed 42 --status off "${GLA[@]}" > "$DIR/kill.out" 2>&1 ) &
            PID=$!
            for _ in $(seq 1 500); do [ -f "$DIR/shader_pace/shader.booting" ] && break; sleep 0.02; done
            sleep 0.15; kill -KILL "$PID"; wait "$PID" 2>/dev/null || true
            slow --ticks 90 "${GLA[@]}" --messages on --input "40:16,42:0"      # A on TRY AGAIN
            grep -q '^SHADER gpu on' <<< "$OUT" || fail "TRY AGAIN: the shaders did not come back: $OUT"
            no_panel || fail "TRY AGAIN: the message is still there"
            echo "  [ok] TRY AGAIN lifts the guard's lock and the graphics run again"
            run "gl control" offscreen stop_save --ticks 60 --display soft --border handheld --width 640 --height 480 --messages off
            no_panel || fail "GL control: the panel is there with --messages off"
            echo "  [ok] GL: pause, START AGAIN (the panel is gone), and the control"
        fi
    fi
fi
if [ "$GL_SKIPPED" = 1 ]; then echo "test_messages: PASS (the GL cases were skipped)"; else echo "test_messages: PASS"; fi
