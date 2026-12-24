#!/usr/bin/env bash
# "Tick while the GPU draws" (EMBER_OVERLAP) must not change the game: the real binary under SDL's offscreen driver on a software EGL device,
# a shader cart and two others, the same ticks and seed with the overlap off (EMBER_OVERLAP=0) and forced on (=1): the DONE line (state hash)
# and the window must be byte for byte equal. A third run with EMBER_SHADER_HALO=cpu must end in the same state (the DONE line). Exit 77 (ctest SKIP) without a software EGL device. Usage: test_overlap_native.sh <ember_pocket_native> <pocket_display_gl_test> <repo>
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
T="$(mktemp -d "${TMPDIR:-/tmp}/ember_overlap_e2e.XXXXXX")"
mkdir "$T/scripts"
FILES=()
cleanup() { for f in "${FILES[@]}"; do rm -f "$f"; done; rmdir "$T/scripts" "$T" 2>/dev/null || true; }
trap cleanup EXIT
n=0
for c in cairnlight kiln_stack mosskeep; do
    [ -f "$REPO/console/carts/$c.ember" ] || continue
    cp "$REPO/console/carts/$c.ember" "$T/scripts/"; FILES+=("$T/scripts/$c.ember")
    for m in 0 1 h; do
        S="$T/saves$m"; mkdir "$S"
        ov=$m; hv=""; [ "$m" = h ] && { ov=1; hv=cpu; }
        o="$(EMBER_OVERLAP=$ov EMBER_SHADER_HALO=$hv timeout -k 5 150 "$BIN" --scripts-dir "$T/scripts" --saves-dir "$S" --cart "$c" --seed 7 --ticks 120 --no-audio \
            --width 640 --height 480 --border handheld --status off --display soft --jit-retry --dump-window-ppm "$T/$c.$m.ppm" 2>&1)" || fail "$c: run $m failed: $o"
        FILES+=("$T/$c.$m.ppm"); rmdir "$S" 2>/dev/null || true
        echo "$o" | grep -q 'OpenGL ES 2.0 unavailable' && skip "no offscreen OpenGL ES context"
        echo "$o" | grep -E '^(DONE|WINDOW) ' > "$T/$c.$m.txt"; FILES+=("$T/$c.$m.txt")
    done
    [ -s "$T/$c.0.txt" ] || fail "$c: no DONE line"
    cmp -s "$T/$c.0.txt" "$T/$c.1.txt" || fail "$c: the state or window differs with the overlap on"
    cmp -s "$T/$c.0.ppm" "$T/$c.1.ppm" || fail "$c: the window differs with the overlap on"
    # the halo of a shader picture on the processor changes the look (a little), never the game: the state hash only
    [ "$(grep "^DONE" "$T/$c.0.txt")" = "$(grep "^DONE" "$T/$c.h.txt")" ] || fail "$c: the game state differs with EMBER_SHADER_HALO=cpu"
    echo "  [ok] $c: overlap on == overlap off"
    n=$((n + 1))
done
[ "$n" -gt 0 ] || fail "no cart found"
echo "test_overlap_native: PASS ($n carts)"
