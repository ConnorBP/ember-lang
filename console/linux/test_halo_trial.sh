#!/usr/bin/env bash
# console/linux/test_halo_trial.sh BIN GLTEST FAULT_EGL - the trial of the display in the REAL program (docs/planning/plan_DISPLAY.md 19.2): its watch, its start in its own place, its note, with a
# graphics driver beneath it that hangs, crashes and refuses on demand (console/tests/fault_egl.cpp, loaded where SDL looks for libEGL; nothing of it is in the program).
# The rule itself, at every call and in every state, is display_way_test's. Here is what only the whole program can show: that it is started again when nothing was shown and NEVER when a game runs, that
# the cart and the launcher are not blamed for the driver, that a slow card and the power switch change nothing, two programs at once, and the word of the settings screen.
# Each case has a folder of its own and they run side by side (HALO_TRIAL_JOBS at once, 4); HALO_TRIAL_CASES="4 5" runs only these.
# Exit 77 (ctest SKIP) without a software EGL device; EMBER_REQUIRE_GL=1 turns that into a failure.
set -euo pipefail
BIN="${1:-}"; GLTEST="${2:-}"; FAULT="${3:-}"
if [ ! -x "$BIN" ] || [ ! -x "$GLTEST" ] || [ ! -f "$FAULT" ]; then echo "usage: $0 <ember_pocket_native> <pocket_display_gl_test> <libfault_egl.so>" >&2; exit 2; fi
fail() { echo "FAIL: $*" >&2; exit 1; }
idx="$("$GLTEST" --list-egl-devices 2>&1 | sed -n 's/^software=\([0-9][0-9]*\)$/\1/p' | head -n 1)" || true
if [ -z "$idx" ]; then [ "${EMBER_REQUIRE_GL:-0}" = 1 ] && fail "no software EGL device"; echo "SKIP: no software EGL device"; exit 77; fi
unset EMBER_HALO EMBER_HALO_MOST EMBER_POCKET_DISPLAY EMBER_POCKET_BORDER EMBER_POCKET_STATUS EMBER_SHADER_CACHE
export SDL_HINT_EGL_DEVICE="$idx" LIBGL_ALWAYS_SOFTWARE=1 SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy SDL_VIDEO_EGL_DRIVER="$FAULT"
export FAULT_RENDERER="Mali-G31" FAULT_VERSION="OpenGL ES 3.2 v1.r6p0-01rel0.test" EMBER_HALO_STEP_MS=5000   # (a driver nobody has tried; a hang is waited for five seconds instead of fifteen)
. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/../../tools/test_tmp/tidy.sh"
tidy_mk TMP ember_halo_trial

# One folder for each case. The cart has light and moves in every tick.
T=""
case_dir() { T="$TMP/$1"; mkdir -p "$T/scripts" "$T/saves"; cat > "$T/scripts/lamp.ember" <<'CART'
global t: i64 = 0;
@on_tick
fn tick() { t = t + 1; cls(1); color(14); rect(20 + t % 100, 50, 30, 30); color(11); rect(10, 20, 24, 24); }
CART
}
ARGS=(--display soft --width 640 --height 480 --border handheld --status off --no-audio --seed 1)
# start TICKS [NAME=VALUE ...]: a whole start, its words in $OUT, its exit code in $RC
start() {
    local ticks="$1"; shift
    RC=0
    OUT="$(env EMBER_HALO=try "$@" timeout -k 5 170 "$BIN" --scripts-dir "$T/scripts" --saves-dir "$T/saves" --cart lamp --ticks "$ticks" "${ARGS[@]}" 2>&1)" || RC=$?
}
way() { sed -n 's/^DISPLAY halo=\([a-z ]*\) (.*/\1/p' <<<"$OUT" | tail -n 1; }
again() { grep -c '^display: the graphics driver hangs in this step' <<<"$OUT" || true; }
note() { cat "$T"/shader_programs/dw_* 2>/dev/null | sed 's/ *$//' || true; }
says() { [[ " $(note) " == *" $1 "* ]] || fail "$2: the note does not say '$1': $(note)"; }
innocent() {   # neither the cart nor the launcher is blamed
    [ ! -e "$T/saves/jit.booting" ] && [ ! -e "$T/saves/jit.crashed" ] || fail "$1: a mark of the JIT guard is left"
    if grep -qs '^stale \|^[0-9a-f]\{16,\} ' "$T/saves/jit_quarantine.txt"; then fail "$1: the cart is blamed: $(cat "$T/saves/jit_quarantine.txt")"; fi
}
ended() { [ "$RC" = 0 ] && grep -q "^DONE cart=lamp ticks=$2 " <<<"$OUT" || fail "$1: the run did not come to its end (rc $RC): $OUT"; }

# A healthy trial ends with the dispatch, or with the three passes where the clocks say so: that hangs on the machine and on what else it does, so a case compares with what ITS first start found.
healthy() { case "$(way)" in dispatch|passes) ;; *) fail "$1: a healthy driver draws with: $(way): $(note): $OUT" ;; esac; }

# ---- 1. nobody asks: no trial ----
case_1() {
    case_dir plain
    start 100 EMBER_HALO=
    ended "no word" 100
    [ "$(way)" = "seven passes" ] && [ -z "$(note)" ] || fail "no word: $(way), note '$(note)'"
    echo "  [ok] a driver nobody has tried, and no word: seven passes, no note"
}

# ---- 2. a healthy driver; then the power switch at many moments of a start: one of them costs nothing, and no start after it is without a picture ----
case_2() {
    case_dir healthy
    start 200; ended "healthy" 200
    healthy "a first start"
    says "at=done" "healthy"
    local best; best="$(way)"
    for ms in 050 120 200 300 420 560 720 900; do
        env EMBER_HALO=try "$BIN" --scripts-dir "$T/scripts" --saves-dir "$T/saves" --cart lamp --ticks 100000 "${ARGS[@]}" >/dev/null 2>&1 &
        pid=$!; sleep "0.$ms"; kill -9 "$pid"; wait "$pid" 2>/dev/null || true
        start 150; ended "after the switch at $ms ms" 150
        [ "$(way)" = "$best" ] || fail "one power switch at $ms ms took $best away: $(way), $(note)"
    done
    echo "  [ok] healthy: $best; eight power switches, each between good starts, change nothing"
}

# ---- 3. a hang before anything was shown: the program starts again in its own place, and nobody else is blamed ----
case_3() {
    case_dir build
    start 150 FAULT_HANG="build dispatch"; ended "a hang in the dispatch's build" 150
    [ "$(again)" = 1 ] && [ "$(way)" = passes ] || fail "a hang in the dispatch's build: $(again) new starts, $(way): $OUT"
    says "way=three" "a hang in the dispatch's build"; innocent "a hang in the dispatch's build"
    start 150 FAULT_HANG="build dispatch"; ended "the start after it" 150
    [ "$(again)" = 0 ] && [ "$(way)" = passes ] || fail "the start after it: $(again) new starts, $(way)"
    echo "  [ok] a hang in the dispatch's build: one start of its own, three passes; the next start goes there at once"
}

# ---- 4. a hang in a game that runs: NEVER started again; noted; the next start draws ----
case_4() {
    case_dir running
    start 150; ended "before the hang" 150
    env EMBER_HALO=try FAULT_HANG=swap FAULT_NTH=90 "$BIN" --scripts-dir "$T/scripts" --saves-dir "$T/saves" --cart lamp --ticks 100000 "${ARGS[@]}" >"$T/run.txt" 2>&1 &
    pid=$!
    for i in $(seq 600); do [[ "$(note)" == *" at=hung "* ]] && break; kill -0 "$pid" 2>/dev/null || break; sleep 0.1; done
    says "at=hung" "a hang in a running game"
    sleep 1
    kill -0 "$pid" 2>/dev/null || fail "a hang in a running game: the program is gone: $(cat "$T/run.txt")"
    if grep -q "starts again" "$T/run.txt" || [ "$(grep -c '^FAULT hang' "$T/run.txt")" != 1 ] || [ "$(grep -c '^DISPLAY gles2' "$T/run.txt")" != 1 ]; then fail "A RUNNING GAME WAS STARTED AGAIN: $(cat "$T/run.txt")"; fi
    kill -9 "$pid"; wait "$pid" 2>/dev/null || true
    innocent "a hang in a running game, and the power switch"
    start 150; ended "the start after a hang in a running game" 150
    [ "$(again)" = 0 ] || fail "the start after a hang in a running game started again: $OUT"
    echo "  [ok] a hang in a running game: it stands until it is switched off, is never started again, and the next start draws ($(way))"
}

# ---- 5. a context lost before the first picture, and the new one hangs: a game's ticks have run, so not started again either ----
case_5() {
    case_dir lost
    start 150; ended "before the loss" 150
    healthy "before the loss"
    local best; best="$(way)"
    env EMBER_HALO=try EMBER_TEST_LOSE_CONTEXT=1 FAULT_HANG="build first" FAULT_CONTEXT=2 "$BIN" --scripts-dir "$T/scripts" --saves-dir "$T/saves" --cart lamp --ticks 100000 "${ARGS[@]}" >"$T/run.txt" 2>&1 &
    pid=$!
    for i in $(seq 600); do [[ "$(note)" == *" at=hung "* ]] && break; kill -0 "$pid" 2>/dev/null || break; sleep 0.1; done
    says "at=hung" "a hang in the new context"
    sleep 1
    kill -0 "$pid" 2>/dev/null && ! grep -q "starts again" "$T/run.txt" || fail "A RUNNING GAME WAS STARTED AGAIN after a lost context: $(cat "$T/run.txt")"
    kill -9 "$pid"; wait "$pid" 2>/dev/null || true
    start 150 EMBER_TEST_LOSE_CONTEXT=100; ended "one lost context" 150
    says "fails=1" "(the hang before counts once)"
    start 150 EMBER_TEST_LOSE_CONTEXT=100; ended "one lost context" 150
    [ "$(way)" = "$best" ] || fail "one lost context in a start took $best away: $(way), $(note)"
    echo "  [ok] a lost context whose new one hangs: not started again; one lost context in every start: nothing is lost"
}

# ---- 6. the driver crashes in a step of the display's: one way down, the cart is not blamed and keeps its compiled code ----
case_6() {
    case_dir crash
    start 150 FAULT_CRASH="draw down"
    [ "$RC" = 139 ] || fail "a crash of the driver should end the program as a crash does: rc $RC"
    says "at=crashed" "a crash of the driver"; innocent "a crash of the driver"
    start 150; ended "the start after a crash of the driver" 150
    [ "$(way)" = "seven passes" ] && ! grep -q "backend: interpreter" <<<"$OUT" || fail "the start after a crash of the driver: $(way): $OUT"
    echo "  [ok] a crash of the driver in a new way: the next start takes the surer one, and the cart is not blamed"
}

# ---- 7. the window's own program hangs, which every way of ours needs: down to the flat picture, in this one start. (A driver whose SWAP hangs leaves nothing to draw with: SDL's flat picture is
# swapped, too.) ----
case_7() {
    case_dir window
    start 150 FAULT_HANG="draw win"; ended "the window's program hangs" 150
    n="$(again)"
    [ "$n" -ge 3 ] && [ "$n" -le 5 ] && grep -q "drawing the flat screen" <<<"$OUT" || fail "the window's program hangs: $n new starts: $OUT"
    innocent "the window's program hangs"
    start 150; ended "the start after it" 150
    grep -q "drawing the flat screen" <<<"$OUT" && [ "$(again)" = 0 ] || fail "the start after it: $OUT"
    echo "  [ok] the window's own program hangs: the flat picture after $n starts of its own, and at once in the next"
}

# ---- 8. a card that takes six seconds for each sync, longer than a step may: no start of its own, no way lost ----
case_8() {
    case_dir slow
    start 150 LD_PRELOAD="$FAULT" FAULT_SYNC_MS=6000; ended "a slow card" 150
    [ "$(again)" = 0 ] || fail "a slow card: $(again) new starts, $(way): $OUT"
    healthy "a slow card"
    says "at=done" "a slow card"
    echo "  [ok] a card that takes six seconds for each sync: $(way), and no start of its own"
}

# ---- 9. two programs at once on one folder ----
case_9() {
    case_dir both
    env EMBER_HALO=try "$BIN" --scripts-dir "$T/scripts" --saves-dir "$T/saves" --cart lamp --ticks 3000 "${ARGS[@]}" >"$T/run.txt" 2>&1 &
    pid=$!
    for i in $(seq 600); do [ -n "$(note)" ] && break; sleep 0.05; done
    start 150; ended "the second program" 150
    case "$OUT" in *"another program is at it"*) ;; *) healthy "the second program" ;; esac
    # the second hangs while ITS game runs: it is never started again, for it does not hold the note; and the first one's note knows nothing of it
    env EMBER_HALO=try FAULT_HANG=swap FAULT_NTH=100 "$BIN" --scripts-dir "$T/scripts" --saves-dir "$T/saves" --cart lamp --ticks 100000 "${ARGS[@]}" >"$T/second.txt" 2>&1 &
    local second=$!
    for i in $(seq 600); do grep -q '^FAULT hang' "$T/second.txt" && break; kill -0 "$second" 2>/dev/null || break; sleep 0.1; done
    grep -q '^FAULT hang' "$T/second.txt" || fail "the second program did not come to its hang: $(cat "$T/second.txt")"
    sleep 8   # (longer than a step may take: whoever watched would have acted)
    kill -0 "$pid" 2>/dev/null || fail "the first program is gone before the second has stood long enough: $(cat "$T/run.txt")"
    kill -0 "$second" 2>/dev/null && ! grep -q "starts again" "$T/second.txt" && [ "$(grep -c '^DISPLAY gles2' "$T/second.txt")" = 1 ] || fail "A RUNNING GAME OF THE SECOND PROGRAM WAS STARTED AGAIN: $(cat "$T/second.txt")"
    [[ "$(note)" != *" at=hung "* ]] || fail "the second program's hang stands in the first one's note: $(note)"
    kill -9 "$second"; wait "$second" 2>/dev/null || true
    wait "$pid" || fail "the first program failed: $(cat "$T/run.txt")"
    says "at=done" "two programs at once"
    start 150; ended "after both" 150
    healthy "after two programs at once"
    echo "  [ok] two programs at once: the note stays the first one's, and nothing is lost"
}

# ---- 10. the settings screen: what is drawn, a new trial, and the old way again ----
case_10() {
    case_dir word
    TO_GLOW="20:192,25:0,30:128,33:0,40:8,42:0,44:8,46:0,48:8,50:0,52:8,54:0,56:8,58:0"   # the pause screen, SELECT, and five rows down
    start 100 EMBER_HALO=; ended "the settings screen: before" 100
    [ "$(way)" = "seven passes" ] || fail "the settings screen: before: $(way)"
    ARGS+=(--messages on)
    ARGS+=(--input "$TO_GLOW,60:2,62:0"); start 90 EMBER_HALO=; unset 'ARGS[-1]' 'ARGS[-1]'
    grep -q '^SETTING glow next=again$' <<<"$OUT" && grep -qx 'glow=again' "$T/saves/settings.txt" || fail "the settings screen does not ask for a trial: $(grep SETTING <<<"$OUT") $(cat "$T/saves/settings.txt")"
    start 150 EMBER_HALO=; ended "the trial the settings screen asked for" 150
    healthy "the trial the settings screen asked for"
    local best; best="$(way)"
    grep -qx 'glow=try' "$T/saves/settings.txt" || fail "the trial the settings screen asked for: $(way), $(cat "$T/saves/settings.txt")"
    start 150 EMBER_HALO=
    [ "$(way)" = "$best" ] || fail "the trial stays on: $(way)"
    ARGS+=(--input "$TO_GLOW,60:2,62:0,66:2,68:0"); start 90 EMBER_HALO=; unset 'ARGS[-1]' 'ARGS[-1]'
    grep -qx 'glow=old' "$T/saves/settings.txt" || fail "the settings screen does not go back: $(cat "$T/saves/settings.txt")"
    start 100 EMBER_HALO=
    [ "$(way)" = "seven passes" ] || fail "the old way does not come back: $(way)"
    echo "  [ok] the settings screen: a trial, $best, and the old way again"
}

# ---- 11. a way that was good, and the window's own program hangs from now on; the game begins dark, so that a picture was shown before it stands: one start that the player switches off, and the next
# finds it out before it shows anything and goes down to the flat picture by itself ----
case_11() {
    case_dir old
    cat > "$T/scripts/lamp.ember" <<'CART'
global t: i64 = 0;
@on_tick
fn tick() { t = t + 1; cls(1); color(1 + (t % 2)); rect(0, 0, 4, 4); if (t > 30) { color(14); rect(20 + t % 100, 50, 30, 30); } }
CART
    start 200; ended "before it gives up" 200
    healthy "before it gives up"
    env EMBER_HALO=try FAULT_HANG="draw win" "$BIN" --scripts-dir "$T/scripts" --saves-dir "$T/saves" --cart lamp --ticks 100000 "${ARGS[@]}" >"$T/run.txt" 2>&1 &
    pid=$!
    for i in $(seq 600); do [[ "$(note)" == *" at=hung "* ]] && break; kill -0 "$pid" 2>/dev/null || break; sleep 0.1; done
    says "at=hung" "a good way that gives up"
    kill -0 "$pid" 2>/dev/null && ! grep -q "starts again" "$T/run.txt" || fail "a picture was shown, and it was started again: $(cat "$T/run.txt")"
    kill -9 "$pid"; wait "$pid" 2>/dev/null || true
    start 150 FAULT_HANG="draw win"; ended "the start after it" 150
    n="$(again)"
    [ "$n" -ge 2 ] && grep -q "drawing the flat screen" <<<"$OUT" || fail "the start after it: $n new starts: $OUT"
    innocent "a good way that gives up"
    echo "  [ok] a good way, and the window's program hangs from now on: one start that stands, then the flat picture after $n starts of the program's own"
}

# ---- 12. the row of the glow says what is drawn, and is worked by the keys: F2, five rows down, Left ----
case_12() {
    case_dir row
    local down="30:8,32:0,34:8,36:0,38:8,40:0,42:8,44:0,46:8,48:0"
    ARGS+=(--messages on --lifecycle-script "20:f2" --input "$down,54:1,56:0")
    local w
    for w in "|7 STEPS|again" "cpu|PROCESSOR|" "gpu|3 STEPS|" "compute|1 STEP|" "seven|7 STEPS|" "flat|NONE|"; do
        IFS='|' read -r word want next <<<"$w"
        rm -f "$T/saves/settings.txt"
        start 80 EMBER_HALO="$word"; ended "the row with '$word'" 80
        grep -qx "SETTING GLOW DRAWN IN: $want" <<<"$OUT" || fail "the row with EMBER_HALO='$word' does not say $want: $(grep '^SETTING' <<<"$OUT")"
        if [ -n "$next" ]; then grep -qx "SETTING glow next=$next" <<<"$OUT" || fail "the key does not ask for '$next': $(grep '^SETTING' <<<"$OUT")"
        elif grep -q "^SETTING glow next=" <<<"$OUT"; then fail "the row can be changed although EMBER_HALO=$word says the way"; fi
    done
    echo "  [ok] the row of the glow: 7 steps, processor, 3 steps, 1 step, none, each where that is drawn; Left asks for a trial, and where a word says the way there is nothing to ask"
}

# ---- all of them, side by side ----
N=12; JOBS="${HALO_TRIAL_JOBS:-4}"; pids=(); bad=0
for i in $(seq "$N"); do
    [ -z "${HALO_TRIAL_CASES:-}" ] || [[ " $HALO_TRIAL_CASES " == *" $i "* ]] || continue
    while [ "$(jobs -rp | wc -l)" -ge "$JOBS" ]; do sleep 0.2; done
    ( trap - EXIT; "case_$i" ) >"$TMP/case_$i.txt" 2>&1 & pids+=("$i:$!")
done
for p in "${pids[@]}"; do
    wait "${p#*:}" || bad=1
    cat "$TMP/case_${p%%:*}.txt"
done
[ "$bad" = 0 ] || fail "see above"
echo "test_halo_trial: PASS"
