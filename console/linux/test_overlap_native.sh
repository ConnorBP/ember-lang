#!/usr/bin/env bash
# "Tick while the GPU draws" (EMBER_OVERLAP) must not change the game: the real binary under SDL's offscreen driver on a software EGL device,
# a shader cart and two others, the same ticks and seed with the overlap off (EMBER_OVERLAP=0) and forced on (=1): the DONE line (state hash)
# and the window must be byte for byte equal. Exit 77 (ctest SKIP) without a software EGL device. Usage: test_overlap_native.sh <ember_pocket_native> <pocket_display_gl_test> <repo>
set -euo pipefail
BIN="${1:-}"; GLTEST="${2:-}"; REPO="${3:-}"
if [ -z "$BIN" ] || [ ! -x "$BIN" ] || [ -z "$GLTEST" ] || [ ! -x "$GLTEST" ] || [ ! -d "$REPO/console/carts" ]; then
    echo "usage: $0 <ember_pocket_native> <pocket_display_gl_test> <repo>" >&2; exit 2
fi
skip() { if [ "${EMBER_REQUIRE_GL:-0}" = 1 ]; then echo "FAIL (EMBER_REQUIRE_GL=1): would skip: $*" >&2; exit 1; fi; echo "SKIP: $*"; exit 77; }
fail() { echo "FAIL: $*" >&2; exit 1; }
devs="$("$GLTEST" --list-egl-devices 2>&1 || true)"
idx="$(echo "$devs" | sed -n 's/^software=\([0-9][0-9]*\)$/\1/p' | head -n 1)"
[ -n "$idx" ] || skip "no software EGL device"
export SDL_HINT_EGL_DEVICE="$idx" LIBGL_ALWAYS_SOFTWARE=1 SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy
. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/../../tools/test_tmp/tidy.sh"
tidy_mk T ember_overlap_e2e
mkdir "$T/scripts"
FILES=()
cleanup() { for f in "${FILES[@]}"; do rm -f "$f"; done; rmdir "$T/scripts" "$T" 2>/dev/null || true; }
tidy_trap cleanup
# EMBER_SHADER_PACE=off: on a slow or busy machine the pace draws coarser pictures, at another moment in each run.
# EMBER_DISPLAY_LADDER=off: a machine that shows 90 pictures a little too slowly gets a simpler glow (one step of 255 in some pixels).
# where two pictures differ: how many pixels, in which rectangle, by how much
ppm_diff() {
    command -v python3 >/dev/null || return 0
    python3 -I - "$1" "$2" <<'PY'
import sys
def rd(p):
    d = open(p, 'rb').read(); i = 0; f = []
    while len(f) < 4:
        while d[i:i + 1].isspace(): i += 1
        j = i
        while not d[j:j + 1].isspace(): j += 1
        f.append(d[i:j]); i = j
    return int(f[1]), int(f[2]), d[i + 1:]
w, h, a = rd(sys.argv[1]); w2, h2, b = rd(sys.argv[2])
px = [k for k in range(w * h) if a[3 * k:3 * k + 3] != b[3 * k:3 * k + 3]]
if px:
    xs = [k % w for k in px]; ys = [k // w for k in px]
    print('window: %d of %d pixels differ, x %d..%d, y %d..%d, largest step %d' % (len(px), w * h, min(xs), max(xs), min(ys), max(ys),
          max(abs(a[3 * k + c] - b[3 * k + c]) for k in px for c in range(3))))
else: print('window: the same pixels')
PY
}
n=0
for c in cairnlight kiln_stack mosskeep; do
    [ -f "$REPO/console/carts/$c.ember" ] || continue
    cp "$REPO/console/carts/$c.ember" "$T/scripts/"; FILES+=("$T/scripts/$c.ember")
    for m in 0 1; do
        S="$T/saves$m"; mkdir "$S"
        o="$(EMBER_OVERLAP=$m EMBER_SHADER_PACE=off EMBER_DISPLAY_LADDER=off timeout -k 5 150 "$BIN" --scripts-dir "$T/scripts" --saves-dir "$S" --cart "$c" --seed 7 --ticks 120 --no-audio \
            --width 640 --height 480 --border handheld --status off --display soft --jit-retry --dump-window-ppm "$T/$c.$m.ppm" 2>&1)" || fail "$c: run $m failed: $o"
        FILES+=("$T/$c.$m.ppm"); rmdir "$S" 2>/dev/null || true
        echo "$o" | grep -q 'OpenGL ES 2.0 unavailable' && skip "no offscreen OpenGL ES context"
        echo "$o" | grep -E '^(DONE|WINDOW) ' > "$T/$c.$m.txt"; FILES+=("$T/$c.$m.txt")
    done
    [ -s "$T/$c.0.txt" ] || fail "$c: no DONE line"
    cmp -s "$T/$c.0.txt" "$T/$c.1.txt" || { cat "$T/$c.0.txt" "$T/$c.1.txt" >&2; ppm_diff "$T/$c.0.ppm" "$T/$c.1.ppm" >&2; fail "$c: the state or window differs with the overlap on"; }
    cmp -s "$T/$c.0.ppm" "$T/$c.1.ppm" || fail "$c: the window differs with the overlap on"
    echo "  [ok] $c: overlap on == overlap off"
    n=$((n + 1))
done
# A walk through an endless world, as the CHIP drew it: with the overlap on the plan and the uploads of the world run before the swap of the picture before (world_early).
# The last ticks stand still, so that both runs have every piece of the land on the chip, however many pictures the machine made on the way. (What the runs save stays in the
# temp folder: the machine cleans that.)
c=endless
cp "$REPO/console/examples/$c.ember" "$T/scripts/"; FILES+=("$T/scripts/$c.ember")
for m in 0 1; do
    S="$T/endless$m"; mkdir "$S"
    o="$(EMBER_OVERLAP=$m EMBER_DUMP_WINDOW_GPU=1 EMBER_SHADER_PACE=off EMBER_DISPLAY_LADDER=off timeout -k 5 150 "$BIN" --scripts-dir "$T/scripts" --saves-dir "$S" --cart "$c" --seed 7 --ticks 260 --no-audio \
        --width 640 --height 480 --border handheld --status off --display soft --jit-retry --input 5:17,60:25,90:17,120:32,122:17,170:0 --dump-window-ppm "$T/$c.$m.ppm" 2>&1)" || fail "$c: run $m failed: $o"
    FILES+=("$T/$c.$m.ppm")
    grep -q '^SHADER gpu on' <<<"$o" || fail "$c: the chip did not draw it: $o"
done
cmp -s "$T/$c.0.ppm" "$T/$c.1.ppm" || { ppm_diff "$T/$c.0.ppm" "$T/$c.1.ppm" >&2; fail "$c: the chip's picture differs with the overlap on"; }
echo "  [ok] $c: the chip's picture with the overlap on == off"
n=$((n + 1))
[ "$n" -gt 0 ] || fail "no cart found"
echo "test_overlap_native: PASS ($n carts)"
