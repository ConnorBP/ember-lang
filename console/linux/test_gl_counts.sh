#!/usr/bin/env bash
# What a picture costs in GL work, counted instead of timed: for every bundled game that uses a shader and every shader example, the real binary under
# SDL's offscreen driver on a software EGL device (Mesa llvmpipe) runs a few ticks with EMBER_GL_COUNTS=1 and prints the median picture's draw calls (passes),
# framebuffer switches, texture uploads and bytes uploaded (ShaderGl and the display together; the block world's own rows are not counted: they depend on when the world
# is built). The picture counted is the first one after each tick, which carries the tick's work too (the walk pass, the grid fills, the arrays that changed), and the
# median of them is taken. EMBER_POCKET_FIXED_STEP=1 makes the pictures and ticks follow each other the same way on every machine (the grid fills and the sweeps of a tick wait for the clock otherwise). The numbers are compared with the list
# console/tests/gl_counts.txt, one line a game: `name passes switches uploads bytes`. A game that needs MORE of any of them fails, with a line that names the game and
# both numbers (a picture that falls back to the long way through the shader pipeline is the same picture, only slower: no picture test sees it).
# Fewer is fine but is said, so that the list is brought down (--update rewrites it from this run). Exit 77 (ctest SKIP) without a software EGL device;
# EMBER_REQUIRE_GL=1 turns the SKIP into a failure.
# Usage: test_gl_counts.sh <ember_pocket_native> <pocket_display_gl_test> <repo> [--update] [--jobs N]
set -euo pipefail
BIN="${1:-}"; GLTEST="${2:-}"; REPO="${3:-}"
if [ -z "$BIN" ] || [ ! -x "$BIN" ] || [ -z "$GLTEST" ] || [ ! -x "$GLTEST" ] || [ ! -d "$REPO/console/tests/shaders" ]; then
    echo "usage: $0 <ember_pocket_native> <pocket_display_gl_test> <repo> [--update] [--jobs N]" >&2; exit 2
fi
shift 3
UPDATE=0
JOBS="${EMBER_GL_COUNTS_JOBS:-3}"
while [ $# -gt 0 ]; do
    case "$1" in
        --update) UPDATE=1; shift ;;
        --jobs)
            [ $# -ge 2 ] || { echo "error: --jobs requires a number" >&2; exit 2; }
            JOBS="$2"; shift 2 ;;
        --jobs=*) JOBS="${1#--jobs=}"; shift ;;
        *) echo "usage: $0 <ember_pocket_native> <pocket_display_gl_test> <repo> [--update] [--jobs N]" >&2; exit 2 ;;
    esac
done
case "$JOBS" in ''|*[!0-9]*|0) echo "error: invalid --jobs value '$JOBS'" >&2; exit 2 ;; esac
LIST="$REPO/console/tests/gl_counts.txt"
skip() { if [ "${EMBER_REQUIRE_GL:-0}" = 1 ]; then echo "FAIL (EMBER_REQUIRE_GL=1): would skip: $*" >&2; exit 1; fi; echo "SKIP: $*"; exit 77; }
devs="$("$GLTEST" --list-egl-devices 2>&1 || true)"
idx="$(echo "$devs" | sed -n 's/^software=\([0-9][0-9]*\)$/\1/p' | head -n 1)"
[ -n "$idx" ] || skip "no software EGL device"
export SDL_HINT_EGL_DEVICE="$idx" LIBGL_ALWAYS_SOFTWARE=1 EMBER_SHADER_PACE=off EMBER_DISPLAY_LADDER=off EMBER_POCKET_FIXED_STEP=1 SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy EMBER_GL_COUNTS=1
export EMBER_HALO=gpu   # (the display by its three passes, whatever this machine's driver takes: the list counts the games)
. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/../../tools/test_tmp/tidy.sh"
tidy_mk T ember_gl_counts
mkdir "$T/scripts" "$T/saves" "$T/res" "$T/rc" "$T/err"
# (the folder with the copied carts is left where it is: it is small, and the temp folder of the machine is cleaned by the machine)
FILES=()
# the games that show nothing of their shader before a button is pressed get a few presses of A (mask 16)
press() { case "$1" in lantern_cross|romis_castle) echo "--input 10:16,12:0,30:16,32:0,60:16,62:0,90:16,92:0,120:16,122:0,150:16,152:0" ;; esac; }
ticks() { case "$1" in romis_castle) echo 160 ;; *) echo "${NT:-30}" ;; esac; }
# Is a line in the run's output ($o)? Read from a here-string, never `echo "$o" | grep -q`: grep -q leaves at its first match, the echo behind it is then
# ended by SIGPIPE while it still writes, and with pipefail a line that IS there counts as missing (seen on a busy machine: "the GPU shader path was not on").
has() { grep -q -- "$1" <<<"$o"; }
names=()
for f in "$REPO"/console/carts/*.ember; do
    c="$(basename "$f" .ember)"
    grep -q '^@shader' "$f" "$REPO/console/carts/$c"/*.ember 2>/dev/null || continue
    cp "$f" "$T/scripts/"; FILES+=("$T/scripts/$c.ember"); names+=("$c")
done
for f in "$REPO"/console/tests/shaders/*.ember; do
    c="$(basename "$f" .ember)"
    cp "$f" "$T/scripts/"; FILES+=("$T/scripts/$c.ember"); names+=("$c")
done
[ "${#names[@]}" -gt 0 ] || { echo "FAIL: no game with a shader found" >&2; exit 1; }
run_one() {
    local c="$1" sdir="$T/saves/$c" o l lm sp
    mkdir -p "$sdir"
    if ! o="$(timeout -k 5 150 "$BIN" --scripts-dir "$T/scripts" --saves-dir "$sdir" --cart "$c" --seed 42 --ticks "$(ticks "$c")" --no-audio \
        --width 640 --height 480 --border handheld --status off --display soft --jit-retry $(press "$c") 2>&1)"; then
        echo "FAIL: $c: the run failed: $o" > "$T/err/$c"; echo 1 > "$T/rc/$c"; return
    fi
    if has 'OpenGL ES 2.0 unavailable'; then
        echo "no offscreen OpenGL ES context" > "$T/err/$c"; echo 77 > "$T/rc/$c"; return
    fi
    if ! has '^SHADER gpu on'; then
        if has "^DISPLAY" && ! has "ES_3"; then
            echo "the context has no ES 3.0" > "$T/err/$c"; echo 77 > "$T/rc/$c"; return
        fi
        echo "FAIL: $c: the GPU shader path was not on: $(grep -E "^(SHADER|shader:)" <<<"$o" | head -3)" > "$T/err/$c"; echo 1 > "$T/rc/$c"; return
    fi
    l="$(sed -n 's/^GLCOUNT .* passes=\([0-9]*\) switches=\([0-9]*\) uploads=\([0-9]*\) bytes=\([0-9]*\)$/\1 \2 \3 \4/p' <<<"$o" | tail -n 1)"
    lm="$(sed -n 's/^GLCOUNT_MAX passes=\([0-9]*\) switches=\([0-9]*\) uploads=\([0-9]*\) bytes=\([0-9]*\)$/\1 \2 \3 \4/p' <<<"$o" | tail -n 1)"
    sp="$(sed -n 's/^GLCOUNT .* shader_pictures=\([0-9]*\) .*/\1/p' <<<"$o" | tail -n 1)"
    if [ -z "$l" ]; then echo "FAIL: $c: no GLCOUNT line: $o" > "$T/err/$c"; echo 1 > "$T/rc/$c"; return; fi
    if [ -z "$lm" ]; then echo "FAIL: $c: no GLCOUNT_MAX line: $o" > "$T/err/$c"; echo 1 > "$T/rc/$c"; return; fi
    if [ "${sp:-0}" -le 3 ]; then echo "FAIL: $c: it drew no pictures with shader calls ($sp) in the ticks the test runs" > "$T/err/$c"; echo 1 > "$T/rc/$c"; return; fi
    printf '%s %s\n%s %s\n' "$c" "$l" "$c" "$lm" > "$T/res/$c"
    echo 0 > "$T/rc/$c"
}
pids=()
cleanup_jobs() { for p in "${pids[@]:-}"; do [ -n "$p" ] && kill "$p" 2>/dev/null || true; done; }
trap cleanup_jobs INT TERM
for c in "${names[@]}"; do
    run_one "$c" &
    pids+=("$!")
    if [ "${#pids[@]}" -ge "$JOBS" ]; then
        if [ "${BASH_VERSINFO[0]}" -gt 4 ] || { [ "${BASH_VERSINFO[0]}" -eq 4 ] && [ "${BASH_VERSINFO[1]}" -ge 3 ]; }; then
            wait -n || true
            live=()
            for p in "${pids[@]}"; do kill -0 "$p" 2>/dev/null && live+=("$p"); done
            pids=("${live[@]}")
        else
            wait "${pids[0]}" || true
            pids=("${pids[@]:1}")
        fi
    fi
done
for p in "${pids[@]}"; do wait "$p" || true; done
trap - INT TERM
now="$T/now.txt"; now_max="$T/now_max.txt"; FILES+=("$now" "$now_max"); : > "$now"; : > "$now_max"
for c in "${names[@]}"; do
    rc="$(cat "$T/rc/$c")"
    if [ "$rc" = 77 ]; then skip "$(cat "$T/err/$c")"; fi
    if [ "$rc" != 0 ]; then cat "$T/err/$c" >&2; exit 1; fi
    sed -n '1p' "$T/res/$c" >> "$now"
    sed -n '2p' "$T/res/$c" >> "$now_max"
done
if [ "$UPDATE" = 1 ]; then
    { echo "# name passes switches uploads bytes: what the median picture costs (draw calls, framebuffer switches, texture uploads, bytes uploaded) in ShaderGl and the display, on a software"
      echo "# GL context; written by console/linux/test_gl_counts.sh --update. A game that needs more of any of them fails the test."
      sort "$now"
      echo "# max name passes switches uploads bytes: what the largest picture costs per metric (catches regressions in fewer than half of a game's pictures)."
      sort "$now_max" | sed 's/^/max /'; } > "$LIST"
    echo "wrote $LIST ($(wc -l < "$now") games)"; exit 0
fi
[ -f "$LIST" ] || { echo "FAIL: $LIST is missing: run test_gl_counts.sh --update" >&2; exit 1; }
bad=0
while read -r c p s u b; do
    rec="$(grep -v '^#' "$LIST" | awk -v c="$c" '$1 == c { print $2, $3, $4, $5 }')"
    if [ -z "$rec" ]; then echo "FAIL $c: not in the list (passes $p, uploads $u, bytes $b): run --update" >&2; bad=1; continue; fi
    set -- $rec
    rp=$1; rs=$2; ru=$3; rb=$4
    if [ "$p" -gt "$rp" ] || [ "$u" -gt "$ru" ] || [ "$s" -gt "$rs" ] || [ "$b" -gt "$rb" ]; then
        echo "FAIL $c: a picture costs more than the list says: passes $rp -> $p, switches $rs -> $s, uploads $ru -> $u, bytes $rb -> $b" >&2; bad=1
    elif [ "$p" -lt "$rp" ] || [ "$u" -lt "$ru" ] || [ "$s" -lt "$rs" ] || [ "$b" -lt "$rb" ]; then
        echo "  [better] $c: passes $rp -> $p, switches $rs -> $s, uploads $ru -> $u, bytes $rb -> $b (run --update to keep it)"
    else
        echo "  [ok] $c: passes $p, switches $s, uploads $u, bytes $b"
    fi
done < "$now"
while read -r c p s u b; do
    rec="$(grep -v '^#' "$LIST" | awk -v c="$c" '$1 == "max" && $2 == c { print $3, $4, $5, $6 }')"
    if [ -z "$rec" ]; then echo "FAIL $c: max not in the list (passes $p, uploads $u, bytes $b): run --update" >&2; bad=1; continue; fi
    set -- $rec
    rp=$1; rs=$2; ru=$3; rb=$4
    if [ "$p" -gt "$rp" ] || [ "$u" -gt "$ru" ] || [ "$s" -gt "$rs" ] || [ "$b" -gt "$rb" ]; then
        echo "FAIL $c: largest picture costs more than the list says: passes $rp -> $p, switches $rs -> $s, uploads $ru -> $u, bytes $rb -> $b" >&2; bad=1
    elif [ "$p" -lt "$rp" ] || [ "$u" -lt "$ru" ] || [ "$s" -lt "$rs" ] || [ "$b" -lt "$rb" ]; then
        echo "  [better] $c (max): passes $rp -> $p, switches $rs -> $s, uploads $ru -> $u, bytes $rb -> $b (run --update to keep it)"
    else
        echo "  [ok] $c (max): passes $p, switches $s, uploads $u, bytes $b"
    fi
done < "$now_max"
for c in $(grep -v '^#' "$LIST" | awk '$1 != "max" { print $1 }'); do
    grep -q "^$c " "$now" || { echo "FAIL $c: in the list but not run (a game that is gone: run --update)" >&2; bad=1; }
done
for c in $(grep -v '^#' "$LIST" | awk '$1 == "max" { print $2 }'); do
    grep -q "^$c " "$now_max" || { echo "FAIL $c: max in the list but not run (a game that is gone: run --update)" >&2; bad=1; }
done
[ "$bad" = 0 ] || exit 1
echo "gl counts: ok (${#names[@]} games)"
