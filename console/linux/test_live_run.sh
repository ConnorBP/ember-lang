#!/usr/bin/env bash
# console/linux/test_live_run.sh - Live end-to-end run harness for Ember Pocket on Linux.
#
# Exercises the real shipped bootloader cart (launcher.ember) and every shipped game (the number is in console/tests/bundled_games.txt) across:
#   1. Default boot into launcher (embedded catalog & scripts/ catalog) + visual frame validation
#   2. Real D-pad + A/START navigation launching every single shipped game for 60 ticks
#   3. Full SDL2 handheld lifecycle (R36S 640x480 & ANS13 720x720):
#      Bootloader -> D-Pad pick -> Launch game -> Hold Select+Start -> Return to Bootloader -> Hold Select+Start -> Clean Quit
#   4. Unpacked PortMaster zip end-to-end live run
#   5. Online web runtime default-cart and ABI export sanity check
#
# Usage:
#   bash console/linux/test_live_run.sh <path-to-ember_pocket_native> [--artifacts-dir <dir>]
set -euo pipefail

BIN=""
ARTIFACTS_DIR=""

while [ $# -gt 0 ]; do
    case "$1" in
        --artifacts-dir)
            ARTIFACTS_DIR="${2:-}"
            shift 2
            ;;
        --help|-h)
            echo "Usage: $0 <path-to-ember_pocket_native> [--artifacts-dir <dir>]"
            exit 0
            ;;
        *)
            if [ -z "$BIN" ]; then
                BIN="$1"
                shift
            else
                echo "error: unexpected argument '$1'" >&2
                exit 2
            fi
            ;;
    esac
done

if [ -z "$BIN" ] || [ ! -x "$BIN" ]; then
    echo "usage: $0 <path-to-ember_pocket_native> [--artifacts-dir <dir>]" >&2
    exit 2
fi

# Optional emulator prefix (e.g. EMBER_RUNNER="qemu-aarch64 -cpu cortex-a35" on a multiarch host, or "qemu-aarch64 -cpu cortex-a35 -L /usr/aarch64-linux-gnu -E LD_LIBRARY_PATH=/usr/aarch64-linux-gnu/lib"; never plain -L).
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

REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
GAMES="$(sed -n 's/^games //p' "$REPO_ROOT/console/tests/bundled_games.txt")"   # the number of bundled games: one place
case "$GAMES" in ''|*[!0-9]*) echo "error: console/tests/bundled_games.txt has no games line" >&2; exit 1 ;; esac
TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/ember_live_run.XXXXXX")"
trap 'rm -rf "$TMP_DIR"' EXIT
# A private copy: the program keeps saves beside the carts, also the start menu's own.
CARTS_DIR="$TMP_DIR/carts"; cp -r "$REPO_ROOT/console/carts" "$CARTS_DIR"; rm -f -- "$CARTS_DIR/launcher.epsav"

if [ -n "$ARTIFACTS_DIR" ]; then
    mkdir -p "$ARTIFACTS_DIR"
    FRAME_DIR="$ARTIFACTS_DIR"
else
    FRAME_DIR="$TMP_DIR/frames"
    mkdir -p "$FRAME_DIR"
fi

SAVES_DIR="$TMP_DIR/saves"
mkdir -p "$SAVES_DIR"

# Verify a P6 480x432 PPM has valid header, exact byte size, and at least $2 distinct RGB colors.
check_ppm() {
    local path="$1"
    local min_colors="$2"
    local label="$3"
    python3 - "$path" "$min_colors" "$label" << 'PY'
import sys
path, min_colors, label = sys.argv[1], int(sys.argv[2]), sys.argv[3]
data = open(path, "rb").read()
nl1 = data.index(b"\n")
nl2 = data.index(b"\n", nl1 + 1)
nl3 = data.index(b"\n", nl2 + 1)
magic = data[:nl1].decode("ascii")
dims = data[nl1 + 1:nl2].decode("ascii")
maxv = data[nl2 + 1:nl3].decode("ascii")
pix = data[nl3 + 1:]
assert magic == "P6", f"{label}: bad PPM magic {magic!r}"
assert dims == "480 432", f"{label}: unexpected dims {dims!r}"
assert maxv == "255", f"{label}: unexpected maxval {maxv!r}"
assert len(pix) == 480 * 432 * 3, f"{label}: bad pixel payload size {len(pix)}"
# Sample every 3rd pixel (each native pixel is 3x3) for speed
colors = set()
for y in range(0, 432, 3):
    row = y * 480 * 3
    for x in range(0, 480, 3):
        off = row + x * 3
        colors.add((pix[off], pix[off + 1], pix[off + 2]))
if len(colors) < min_colors:
    raise SystemExit(f"error: {label}: expected >= {min_colors} colors, got {len(colors)}")
print(f"  [frame ok] {label}: 480x432 P6, {len(colors)} distinct RGB colors")
PY
}

echo "== [1/5] Default boot into Ember Bootloader (launcher.ember)"
OUT_EMB="$(run_bin "$BIN" --headless --saves-dir "$SAVES_DIR" --seed 42 --ticks 30 \
    --dump-ppm "$FRAME_DIR/launcher_embedded.ppm")"
echo "$OUT_EMB" | grep -q "BOOT launcher"
echo "$OUT_EMB" | grep -q "DONE cart=launcher ticks=30 launches=0 catalog=$GAMES"
check_ppm "$FRAME_DIR/launcher_embedded.ppm" 8 "launcher (embedded catalog)"

OUT_DIR="$(run_bin "$BIN" --headless --scripts-dir "$CARTS_DIR" --saves-dir "$SAVES_DIR" --seed 42 --ticks 30 \
    --dump-ppm "$FRAME_DIR/launcher_scripts.ppm")"
echo "$OUT_DIR" | grep -q "BOOT launcher"
echo "$OUT_DIR" | grep -q "DONE cart=launcher ticks=30 launches=0 catalog=$GAMES"
check_ppm "$FRAME_DIR/launcher_scripts.ppm" 8 "launcher (scripts/ catalog)"

echo "== [2/5] Live D-Pad + A/START navigation launching all $GAMES shipped games from launcher"
# Sorted host scripts/ catalog order (4-column grid, 7 rows with vertical scroll):
#   0: blaze_maze    (-, A)
#   1: cairnlight    (Right, A)
#   2: cinder_run    (2x Right, A)
#   3: drift_rock    (3x Right, A)
#   4: ember_brawl   (Down, A)
#   5: ember_pinball (Down, Right, A)
#   6: ember_pong    (Down, 2x Right, START)
#   7: glasskey_hall (Down, 3x Right, A)
#   8: hello         (2x Down, A)
#   9: homefire      (2x Down, Right, A)
#  10: iron_crater   (2x Down, 2x Right, A)
#  11: kiln_stack    (2x Down, 3x Right, A)
#  12: lantern_cross (3x Down, A)
#  13: lantern_wall  (3x Down, Right, A)
#  14: last_ember    (3x Down, 2x Right, A)
#  15: mosskeep      (3x Down, 3x Right, A)
#  16: prism_break   (4x Down, A)
#  17: ridge_run     (4x Down, Right, A)
#  18: romis_castle  (4x Down, 2x Right, A)
#  19: room_404      (4x Down, 3x Right, A)
#  20: spire_flight  (5x Down, A)
#  21: steamworks    (5x Down, Right, A)
#  22: sunward       (5x Down, 2x Right, A)
#  23: tidewatch     (5x Down, 3x Right, A)
#  24: updraft       (6x Down, A)
#  25: warmlings     (6x Down, Right, A)
#  26: wildfire_karts(6x Down, 2x Right, A)
#  27: wyrm_grid     (6x Down, 3x Right, A)
CARTS=(blaze_maze cairnlight cinder_run drift_rock ember_brawl ember_pinball ember_pong glasskey_hall hello homefire iron_crater kiln_stack lantern_cross lantern_wall last_ember mosskeep prism_break ridge_run romis_castle room_404 spire_flight steamworks sunward tidewatch updraft warmlings wildfire_karts wyrm_grid)
INPUTS=(
    "10:16,11:0"
    "10:2,11:0,16:16,17:0"
    "10:2,11:0,14:2,15:0,20:16,21:0"
    "10:2,11:0,14:2,15:0,18:2,19:0,24:16,25:0"
    "10:8,11:0,16:16,17:0"
    "10:8,11:0,14:2,15:0,20:16,21:0"
    "10:8,11:0,14:2,15:0,18:2,19:0,24:64,25:0"
    "10:8,11:0,14:2,15:0,18:2,19:0,22:2,23:0,28:16,29:0"
    "10:8,11:0,14:8,15:0,20:16,21:0"
    "10:8,11:0,14:8,15:0,18:2,19:0,24:16,25:0"
    "10:8,11:0,14:8,15:0,18:2,19:0,22:2,23:0,28:16,29:0"
    "10:8,11:0,14:8,15:0,18:2,19:0,22:2,23:0,26:2,27:0,32:16,33:0"
    "10:8,11:0,14:8,15:0,18:8,19:0,24:16,25:0"
    "10:8,11:0,14:8,15:0,18:8,19:0,22:2,23:0,28:16,29:0"
    "10:8,11:0,14:8,15:0,18:8,19:0,22:2,23:0,26:2,27:0,32:16,33:0"
    "10:8,11:0,14:8,15:0,18:8,19:0,22:2,23:0,26:2,27:0,30:2,31:0,36:16,37:0"
    "10:8,11:0,14:8,15:0,18:8,19:0,22:8,23:0,28:16,29:0"
    "10:8,11:0,14:8,15:0,18:8,19:0,22:8,23:0,26:2,27:0,32:16,33:0"
    "10:8,11:0,14:8,15:0,18:8,19:0,22:8,23:0,26:2,27:0,30:2,31:0,36:16,37:0"
    "10:8,11:0,14:8,15:0,18:8,19:0,22:8,23:0,26:2,27:0,30:2,31:0,34:2,35:0,40:16,41:0"
    "10:8,11:0,14:8,15:0,18:8,19:0,22:8,23:0,26:8,27:0,32:16,33:0"
    "10:8,11:0,14:8,15:0,18:8,19:0,22:8,23:0,26:8,27:0,30:2,31:0,36:16,37:0"
    "10:8,11:0,14:8,15:0,18:8,19:0,22:8,23:0,26:8,27:0,30:2,31:0,34:2,35:0,40:16,41:0"
    "10:8,11:0,14:8,15:0,18:8,19:0,22:8,23:0,26:8,27:0,30:2,31:0,34:2,35:0,38:2,39:0,44:16,45:0"
    "10:8,11:0,14:8,15:0,18:8,19:0,22:8,23:0,26:8,27:0,30:8,31:0,36:16,37:0"
    "10:8,11:0,14:8,15:0,18:8,19:0,22:8,23:0,26:8,27:0,30:8,31:0,34:2,35:0,40:16,41:0"
    "10:8,11:0,14:8,15:0,18:8,19:0,22:8,23:0,26:8,27:0,30:8,31:0,34:2,35:0,38:2,39:0,44:16,45:0"
    "10:8,11:0,14:8,15:0,18:8,19:0,22:8,23:0,26:8,27:0,30:8,31:0,34:2,35:0,38:2,39:0,42:2,43:0,48:16,49:0"
)

[ "${#CARTS[@]}" -eq "${#INPUTS[@]}" ] || { echo "error: ${#CARTS[@]} games but ${#INPUTS[@]} button rows" >&2; exit 1; }

# way_to GAME: its place in the launcher (IDX), the buttons that lead there (WAY) and the tick of the last press (AT), from the two tables above.
# A new game moves the others, so no later step names a place or a row of buttons by itself.
way_to() {
    local i
    for i in "${!CARTS[@]}"; do
        if [ "${CARTS[$i]}" = "$1" ]; then
            IDX="$i"; WAY="${INPUTS[$i]}"; AT="${WAY%,*}"; AT="${AT##*,}"; AT="${AT%%:*}"
            return 0
        fi
    done
    echo "error: $1 is not in the table of games" >&2; exit 1
}

# The start menu begins on the game it started last and keeps that beside the carts (launcher.epsav in the private copy): before each run that is
# steered by the tables above it forgets, so that it begins at the first game.
first_game() { rm -f -- "$CARTS_DIR/launcher.epsav"; }

for idx in "${!CARTS[@]}"; do
    first_game
    cart="${CARTS[$idx]}"
    spec="${INPUTS[$idx]}"
    cart_saves="$TMP_DIR/saves_$cart"
    mkdir -p "$cart_saves"
    out="$(run_bin "$BIN" --headless --scripts-dir "$CARTS_DIR" --saves-dir "$cart_saves" \
        --seed 42 --ticks 85 --input "$spec" --dump-ppm "$FRAME_DIR/game_${cart}.ppm")"
    echo "$out" | grep -q "BOOT launcher"
    echo "$out" | grep -q "LAUNCH t=.* target=${cart} idx=${idx}"
    echo "$out" | grep -q "BOOT ${cart}"
    echo "$out" | grep -q "DONE cart=${cart} ticks=85 launches=1 catalog=$GAMES"
    check_ppm "$FRAME_DIR/game_${cart}.ppm" 3 "launched ${cart} (idx=${idx})"
done

echo "== [3/5] Live SDL2 handheld lifecycle (R36S 640x480 + ANS13 720x720 + Select+Start chord)"
SDL_SAVES="$TMP_DIR/saves_sdl"
mkdir -p "$SDL_SAVES"
set +e
SDL_PROBE="$(SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy run_bin "$BIN" \
    --scripts-dir "$CARTS_DIR" --saves-dir "$SDL_SAVES" \
    --width 640 --height 480 --seed 42 --ticks 5 2>&1)"
SDL_PROBE_RC=$?
set -e
if echo "$SDL_PROBE" | grep -q "built without SDL2"; then
    echo "  [skipped] binary built without SDL2"
else
    if [ "$SDL_PROBE_RC" -ne 0 ]; then
        echo "$SDL_PROBE" >&2
        echo "error: SDL2 R36S probe failed (rc=$SDL_PROBE_RC)" >&2
        exit 1
    fi

    # 3a. Determinism: SDL2 vs Headless launching homefire from the launcher.
    way_to homefire
    first_game
    HL_HOME="$(run_bin "$BIN" --headless --scripts-dir "$CARTS_DIR" --saves-dir "$TMP_DIR/det_hl" \
        --seed 42 --ticks 40 --input "$WAY")"
    first_game
    SDL_HOME="$(SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy run_bin "$BIN" \
        --scripts-dir "$CARTS_DIR" --saves-dir "$TMP_DIR/det_sdl" \
        --width 720 --height 720 --seed 42 --ticks 40 --input "$WAY" \
        --dump-ppm "$FRAME_DIR/sdl_ans13_homefire.ppm")"
    HL_FNV="$(echo "$HL_HOME" | sed -n 's/.*fb_fnv=\([0-9a-f]\{8\}\).*/\1/p')"
    SDL_FNV="$(echo "$SDL_HOME" | sed -n 's/.*fb_fnv=\([0-9a-f]\{8\}\).*/\1/p')"
    if [ -z "$HL_FNV" ] || [ "$HL_FNV" != "$SDL_FNV" ]; then
        echo "error: SDL2 vs headless hash mismatch for launcher->homefire ($SDL_FNV vs $HL_FNV)" >&2
        exit 1
    fi
    check_ppm "$FRAME_DIR/sdl_ans13_homefire.ppm" 4 "SDL2 ANS13 720x720 launcher->homefire (fnv=$SDL_FNV)"

    # 3b. Full handheld Select+Start chord lifecycle on R36S 640x480:
    #   before t=40: the way to homefire, A at t=$AT -> launch homefire
    #   t=40..66: hold Select+Start (192) for 26 ticks -> return to launcher!
    #   t=70..99: hold Select+Start (192) for 25 ticks in launcher -> clean quit BEFORE t=140!
    first_game
    CHORD_OUT="$(SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy run_bin "$BIN" \
        --scripts-dir "$CARTS_DIR" --saves-dir "$SDL_SAVES" \
        --width 640 --height 480 --fit --seed 42 --ticks 140 \
        --input "$WAY,40:192,66:0,70:192" \
        --dump-ppm "$FRAME_DIR/sdl_chord_exit.ppm")"
    echo "$CHORD_OUT"
    BOOT_COUNT="$(echo "$CHORD_OUT" | grep -c "BOOT launcher")"
    if [ "$BOOT_COUNT" -ne 2 ]; then
        echo "error: expected 2 'BOOT launcher' lines (initial + chord return), got $BOOT_COUNT" >&2
        exit 1
    fi
    echo "$CHORD_OUT" | grep -q "LAUNCH t=$AT target=homefire idx=$IDX"
    echo "$CHORD_OUT" | grep -q "BOOT homefire"
    echo "$CHORD_OUT" | grep -q "DONE cart=launcher"
    FINAL_TICKS="$(echo "$CHORD_OUT" | sed -n 's/.*ticks=\([0-9]*\).*/\1/p')"
    if [ -z "$FINAL_TICKS" ] || [ "$FINAL_TICKS" -ge 140 ]; then
        echo "error: expected Select+Start in bootloader to quit before tick 140 (got ticks=$FINAL_TICKS)" >&2
        exit 1
    fi
    echo "  [chord ok] full lifecycle: launcher -> homefire -> Select+Start -> launcher -> Select+Start -> quit at tick $FINAL_TICKS"
fi

echo "== [4/5] Live PortMaster zip unpack & run"
PM_ZIP="$TMP_DIR/ember-pocket-portmaster.zip"
PM_UNPACK="$TMP_DIR/pm_unpack"
bash "$REPO_ROOT/tools/package_portmaster.sh" --bin "$BIN" --out "$PM_ZIP" >/dev/null
unzip -q "$PM_ZIP" -d "$PM_UNPACK"
bash -n "$PM_UNPACK/Ember Pocket.sh"
python3 -m json.tool "$PM_UNPACK/emberpocket/port.json" >/dev/null
way_to last_ember
PM_OUT="$(run_bin "$PM_UNPACK/emberpocket/ember_pocket_native" --headless \
    --scripts-dir "$PM_UNPACK/emberpocket/scripts" \
    --saves-dir "$PM_UNPACK/emberpocket/saves" \
    --seed 42 --ticks 55 --input "$WAY")"
echo "$PM_OUT" | grep -q "BOOT launcher"
echo "$PM_OUT" | grep -q "LAUNCH t=$AT target=last_ember idx=$IDX"
echo "$PM_OUT" | grep -q "BOOT last_ember"
echo "$PM_OUT" | grep -q "DONE cart=last_ember ticks=55 launches=1 catalog=$GAMES"
echo "  [portmaster ok] zip unpacked and ran launcher -> last_ember cleanly"

echo "== [5/5] Online web runtime default-cart & bootloader ABI sanity check"
python3 - "$REPO_ROOT" << 'PY'
import os, sys
root = sys.argv[1]
app_js = open(os.path.join(root, "web/console/app.js"), "r", encoding="utf-8").read()
assert "let cartId = 'launcher';" in app_js, "web/console/app.js default cartId is not 'launcher'"
assert "cart: 'launcher'" in app_js, "web/console/app.js default prefs.cart is not 'launcher'"
assert "consumePendingLaunch()" in app_js, "web/console/app.js missing consumePendingLaunch()"
for mod in ("web/console/ember_console.js", "web/console/ember_console_js.js"):
    txt = open(os.path.join(root, mod), "r", encoding="utf-8").read()
    for sym in ("_ec_catalog_count", "_ec_take_pending_launch", "_ec_pending_launch_ptr", "_ec_pending_launch_len"):
        assert sym in txt, f"{mod} missing export {sym}"
print("  [web ok] web/console/app.js defaults to 'launcher' and both WASM modules export bootloader ABI")
PY

echo "test_live_run: ALL 5 LIVE SCENARIOS PASSED"
