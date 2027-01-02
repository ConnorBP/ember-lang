#!/usr/bin/env bash
# tools/arkos/test_export_qemu.sh - CI: start an EXPORT under qemu. The program built by tools/build_handheld_runtime.sh goes through
# tools/stage_handheld.sh (its checksum is checked there), the page's own export code makes a zip of two real games, the zip is unpacked like
# an SD card, and the launcher of the card starts the program (aarch64, glibc 2.28, real SDL 2.0.9 with the dummy drivers) under qemu-aarch64.
#
#   tools/arkos/test_export_qemu.sh --sysroot DIR --runtime-dir DIR      (DIR holds ember_pocket_arkos and runtime.json)
# Needs node, unzip, python3, qemu-aarch64 and aarch64-linux-gnu-gcc (for the stand-in libraries). Scratch: mktemp -d, kept. Prints
# "test_export_qemu: PASS" at the end.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SYSROOT=""; RTDIR=""
while [ $# -gt 0 ]; do
    case "$1" in --sysroot) SYSROOT="${2:-}"; shift 2 ;; --runtime-dir) RTDIR="${2:-}"; shift 2 ;; *) echo "error: unknown argument '$1'" >&2; exit 2 ;; esac
done
[ -d "$SYSROOT/lib/aarch64-linux-gnu" ] && [ -f "$RTDIR/runtime.json" ] || { echo "error: --sysroot and --runtime-dir are required" >&2; exit 2; }
T="$(mktemp -d "${TMPDIR:-/tmp}/ember_export_qemu.XXXXXX")"; echo "scratch: $T (kept)"
fail() { echo "FAIL: $*" >&2; exit 1; }

echo "== site: stage the kit and the program (checksum checked)"
mkdir "$T/site"
EMBER_HANDHELD_RUNTIME_DIR="$RTDIR" EMBER_HANDHELD_REQUIRE=1 bash "$ROOT/tools/stage_handheld.sh" "$ROOT" "$T/site"
[ -f "$T/site/handheld/ember_pocket_arkos" ] || fail "the program was not staged"

echo "== export: two games, then a second export of a third game onto the same card"
node "$ROOT/tools/arkos/export_cli.cjs" "$ROOT" "$T/site" "$T/one.zip" "Last Ember=$ROOT/console/carts/last_ember.ember" "Cinder Run=$ROOT/console/carts/cinder_run.ember"
node "$ROOT/tools/arkos/export_cli.cjs" "$ROOT" "$T/site" "$T/two.zip" --games-only "Hello=$ROOT/console/carts/hello.ember"
unzip -tq "$T/one.zip" >/dev/null; unzip -tq "$T/two.zip" >/dev/null
mkdir "$T/card"; unzip -q "$T/one.zip" -d "$T/card"
printf 'SAVE-KEEP' > "$T/card/ports/emberpocket/saves/last_ember.sav"
unzip -o -q "$T/two.zip" -d "$T/card"
[ "$(cat "$T/card/ports/emberpocket/saves/last_ember.sav")" = SAVE-KEEP ] || fail "a save was changed by the second export"
for g in last_ember cinder_run hello; do [ -f "$T/card/ports/emberpocket/scripts/$g.ember" ] || fail "game $g is missing on the card"; done
cmp -s "$RTDIR/ember_pocket_arkos" "$T/card/ports/emberpocket/ember_pocket_native" || fail "the program on the card is not the checked program"

echo "== qemu: the program of the card, headless, on the exported games"
# shellcheck disable=SC1091
. "$ROOT/console/linux/oldglibc_stubs.sh"
make_stubs "$T/stubs"
LIBS="$T/stubs:$SYSROOT/usr/lib/aarch64-linux-gnu:$SYSROOT/lib/aarch64-linux-gnu"
Q=(qemu-aarch64 -cpu cortex-a35 -L "$SYSROOT" -E "LD_LIBRARY_PATH=$LIBS")
BIN="$T/card/ports/emberpocket/ember_pocket_native"; chmod 755 "$BIN"
for g in last_ember cinder_run hello; do
    out="$("${Q[@]}" "$BIN" --headless --scripts-dir "$T/card/ports/emberpocket/scripts" --saves-dir "$T/hl_$g" --cart "$g" --seed 42 --ticks 30 2>&1 | grep -v 'no version information')" || { echo "$out" >&2; fail "$g did not run"; }
    echo "$out" | grep -q "DONE cart=$g ticks=30" || { echo "$out" >&2; fail "no DONE line for $g"; }
    echo "  [ok] $g runs headless from the card (catalog of the card: $(echo "$out" | grep -o 'catalog=[0-9]*' | head -1))"
done
out="$("${Q[@]}" "$BIN" --headless --scripts-dir "$T/card/ports/emberpocket/scripts" --saves-dir "$T/hl_menu" --seed 42 --ticks 20 2>&1)"
echo "$out" | grep -q 'catalog=3' || { echo "$out" >&2; fail "the menu of the card does not list the 3 exported games"; }
echo "  [ok] the menu lists all 3 games"

echo "== qemu: the launcher of the card (ArkOS entry), SDL dummy drivers"
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
EMBER_POCKET_RUNNER="${Q[*]}" EMBER_POCKET_EXTRA_ARGS="--seed 42 --ticks 20" bash "$T/card/ports/Ember Pocket.sh" || true
LOG="$T/card/ports/emberpocket/log.txt"
grep -q '^exit rc=0$' "$LOG" || { cat "$LOG" >&2; fail "the launcher run did not end with rc=0"; }
grep -q '^AUDIO driver=dummy' "$LOG" || { cat "$LOG" >&2; fail "SDL did not start (no AUDIO line)"; }
grep -q '^DONE cart=launcher ticks=20 launches=0 catalog=3' "$LOG" || { cat "$LOG" >&2; fail "the menu of the card did not run 20 ticks with 3 games"; }
echo "  [ok] launcher -> program -> SDL -> the menu with 3 games -> rc=0"
# the handhelds' program writes the fast machine code by itself, and a line in ember.conf goes back to the careful one
grep -q '^backend: jit-arm64 level 2$' "$LOG" || { cat "$LOG" >&2; fail "the program did not take level 2 by itself"; }
printf 'EMBER_JIT_LEVEL=0\n' > "$T/card/ports/emberpocket/ember.conf"
EMBER_POCKET_RUNNER="${Q[*]}" EMBER_POCKET_EXTRA_ARGS="--seed 42 --ticks 20" bash "$T/card/ports/Ember Pocket.sh" || true
grep -q '^backend: jit-arm64 level 0$' "$LOG" && ! grep -q 'level 2' "$LOG" || { cat "$LOG" >&2; fail "EMBER_JIT_LEVEL=0 in ember.conf did not go back to level 0"; }
echo "  [ok] level 2 by itself, level 0 with EMBER_JIT_LEVEL=0 in ember.conf"

echo "test_export_qemu: PASS"
