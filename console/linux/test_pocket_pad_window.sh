#!/usr/bin/env bash
# test_pocket_pad_window.sh POCKET_NATIVE REPO - the real windowed loop passes scripted axes and bits 8..13 to the cart
# (plan_CONSOLE_STICKS 9.4, pocket_pad_window). Exit 77 (SKIP) when the binary was built without SDL2.
set -u
BIN="${1:?usage: $0 POCKET_NATIVE REPO}"; REPO="${2:?usage: $0 POCKET_NATIVE REPO}"
PROBE="$REPO/console/tests/fixtures/stick_probe.ember"
RUNNER_ARGS=()
[ -n "${EMBER_RUNNER:-}" ] && read -r -a RUNNER_ARGS <<< "$EMBER_RUNNER"
. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/../../tools/test_tmp/tidy.sh"
tidy_mk TMP test_pocket_pad_window
cleanup() { rm -f "$TMP"/*; rmdir "$TMP" 2>/dev/null; }
tidy_trap cleanup
fail() { echo "FAIL: $*"; exit 1; }
run() {
  local drv="$1"
  SDL_VIDEODRIVER="$drv" SDL_AUDIODRIVER=dummy timeout -k 5 120 ${RUNNER_ARGS[@]+"${RUNNER_ARGS[@]}"} "$BIN" --scripts-dir "$REPO/console/carts" --saves-dir "$TMP" \
    --cart "$PROBE" --no-audio --ticks 12 --seed 42 --input "0:0:0:0:127:0,6:1025:-127:0:0:0" 2>&1
}
out="$(run dummy)"; rc=$?
case "$out" in *"built without SDL2"*|*"SDL2 not available"*|*"requires SDL2"*) echo "SKIP: $out"; exit 77 ;; esac
if [ $rc -ne 0 ] || ! printf '%s\n' "$out" | grep -qx 'S'; then
  out="$(run offscreen)"; rc=$?
fi
[ $rc -eq 0 ] || fail "windowed run exited $rc: $out"
# one record per change: S lx ly rx ry held press
flat="$(printf '%s\n' "$out" | awk '/^S$/ { if (rec != "") print rec; rec = "S"; next } /^-?[0-9]+$/ && rec != "" { rec = rec " " $1; next } { if (rec != "") print rec; rec = "" } END { if (rec != "") print rec }')"
first="$(printf '%s\n' "$flat" | sed -n 1p)"
second="$(printf '%s\n' "$flat" | sed -n 2p)"
[ "$first" = "S 0 0 127 0 0 0" ] || fail "tick 0 record is '$first', want 'S 0 0 127 0 0 0' (rx 127)"
# tick 6: L1 (bit 10) and LEFT (bit 0) held and newly pressed, lx -127, rx back to 0
[ "$second" = "S -127 0 0 0 1025 1025" ] || fail "tick 6 record is '$second', want 'S -127 0 0 0 1025 1025'"
echo "ok: the windowed loop passes axes and bits 8..13 (rx 127 from tick 0; L1 + LEFT with lx -127 from tick 6)"
