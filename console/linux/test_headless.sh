#!/usr/bin/env bash
# console/linux/test_headless.sh - End-to-end headless test for ember_pocket_native.
# Verifies scripts/ discovery, BMP icon decoding, cart_launch handoff, disk-backed saves,
# PPM frame dump, determinism, and embedded cart boot without requiring SDL2 or a display.
set -euo pipefail
# (A line is looked for in a here-string, never with `echo | grep -q`: grep leaves at the first hit, and with pipefail the echo that is still
# writing then counts as a failure, 1 time in 100 on a busy machine.)

BIN="${1:-}"
if [ -z "$BIN" ] || [ ! -x "$BIN" ]; then
    echo "usage: $0 <path-to-ember_pocket_native>" >&2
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

. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/../../tools/test_tmp/tidy.sh"
tidy_mk TMP_DIR ember_linux_test

SCRIPTS_DIR="$TMP_DIR/scripts"
SAVES_DIR="$TMP_DIR/saves"
mkdir -p "$SCRIPTS_DIR" "$SAVES_DIR"

# 1. Create a minimal 4x4 uncompressed 24-bit BMP icon (54-byte header + 48-byte pixel data = 102 bytes).
# Row size for 4 pixels * 3 bytes = 12 bytes (already 4-byte aligned).
# Little-endian header fields:
#   "BM", file size=102 (0x66), reserved=0, offset=54 (0x36)
#   DIB header=40 (0x28), width=4, height=4, planes=1, bpp=24 (0x18), comp=0, imgsize=48 (0x30)
printf '\x42\x4d\x66\x00\x00\x00\x00\x00\x00\x00\x36\x00\x00\x00' > "$SCRIPTS_DIR/demo_game.bmp"
printf '\x28\x00\x00\x00\x04\x00\x00\x00\x04\x00\x00\x00\x01\x00\x18\x00' >> "$SCRIPTS_DIR/demo_game.bmp"
printf '\x00\x00\x00\x00\x30\x00\x00\x00\x13\x0b\x00\x00\x13\x0b\x00\x00' >> "$SCRIPTS_DIR/demo_game.bmp"
printf '\x00\x00\x00\x00\x00\x00\x00\x00' >> "$SCRIPTS_DIR/demo_game.bmp"
# 16 BGR pixels (bright ember orange: B=0x1b, G=0x7b, R=0xf4).
for _ in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16; do
    printf '\x1b\x7b\xf4' >> "$SCRIPTS_DIR/demo_game.bmp"
done

# 2. Create a minimal Ember bootloader cart in scripts/launcher.ember.
cat > "$SCRIPTS_DIR/launcher.ember" << 'EOF'
global g_checked: i64 = 0;

@entry
fn boot() -> i64 {
    g_checked = 0;
    return 1;
}

@on_tick
fn tick() {
    cls(0);
    let n: i64 = cart_count();
    if (g_checked == 0) {
        g_checked = 1;
        if (n == 1) {
            trace("CATALOG_OK");
        }
        if (cart_has_icon(0)) {
            let ok: i64 = cart_draw_icon(0, 8, 8);
            if (ok == 1) {
                trace("ICON_OK");
            }
        }
    }
    color(12);
    cursor(8, 24);
    cart_draw_name(0);
    if (btnp(4)) {
        let rc: i64 = cart_launch(0);
        if (rc == 1) {
            trace("LAUNCH_REQ");
        }
    }
}
EOF

# 3. Create a test game cart in scripts/demo_game.ember that writes & reads save slot 0.
cat > "$SCRIPTS_DIR/demo_game.ember" << 'EOF'
global g_frame: i64 = 0;

@entry
fn boot() -> i64 {
    g_frame = 0;
    let prev: i64 = load(0);
    if (prev == 1337) {
        trace("SAVE_LOADED");
    } else {
        save(0, 1337);
        trace("SAVE_WRITTEN");
    }
    return 1;
}

@on_tick
fn tick() {
    g_frame = g_frame + 1;
    cls(1);
    color(11);
    rect(10 + (g_frame % 40), 20, 24, 24);
}
EOF

# 4. Boot launcher from scripts/, press A at tick 10 to launch demo_game, dump PPM.
OUT1="$(run_bin "$BIN" --headless --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_DIR" \
    --seed 42 --ticks 40 --input "10:16,11:0" --dump-ppm "$TMP_DIR/frame1.ppm")"
echo "$OUT1"

grep -q "BOOT launcher" <<< "$OUT1"
grep -q "CATALOG_OK" <<< "$OUT1"
grep -q "ICON_OK" <<< "$OUT1"
grep -q "LAUNCH_REQ" <<< "$OUT1"
grep -q "LAUNCH t=10 target=demo_game idx=0" <<< "$OUT1"
grep -q "BOOT demo_game" <<< "$OUT1"
grep -q "SAVE_WRITTEN" <<< "$OUT1"
grep -q "DONE cart=demo_game ticks=40 launches=1" <<< "$OUT1"

# Verify binary .epsav save file is created right next to demo_game.ember (276 bytes, EPSV magic, valid CRC32).
test -f "$SCRIPTS_DIR/demo_game.epsav"
test ! -f "$SAVES_DIR/demo_game.sav"
EPSAV_SZ="$(wc -c < "$SCRIPTS_DIR/demo_game.epsav" | tr -d ' ')"
if [ "$EPSAV_SZ" != "276" ]; then
    echo "error: expected 276-byte .epsav file, got $EPSAV_SZ bytes" >&2
    exit 1
fi
if [ "$(head -c 4 "$SCRIPTS_DIR/demo_game.epsav")" != "EPSV" ]; then
    echo "error: .epsav missing EPSV magic header" >&2
    exit 1
fi
if command -v python3 >/dev/null 2>&1; then
    python3 - "$SCRIPTS_DIR/demo_game.epsav" <<'PY'
import struct, sys, zlib
data = open(sys.argv[1], "rb").read()
assert len(data) == 276
magic, ver, flags, nslots, reserved, crc = struct.unpack("<4sHHIII", data[:20])
assert magic == b"EPSV" and ver == 1 and flags == 0 and nslots == 64 and reserved == 0
calc = zlib.crc32(data[:16] + data[20:]) & 0xFFFFFFFF
assert calc == crc, f"crc mismatch: {calc:#x} != {crc:#x}"
slots = struct.unpack("<64i", data[20:])
assert slots[0] == 1337 and slots[1] == 0, f"unexpected slots: {slots[:4]}"
PY
fi

# Verify PPM output exists and has P6 header (480x432 at 3x scale).
test -s "$TMP_DIR/frame1.ppm"
head -n 2 "$TMP_DIR/frame1.ppm" | grep "^P6$" > /dev/null
head -n 2 "$TMP_DIR/frame1.ppm" | grep "^480 432$" > /dev/null

# 5. Re-run directly into demo_game and verify save slot 0 is restored from disk.
OUT2="$(run_bin "$BIN" --headless --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_DIR" \
    --cart demo_game --seed 42 --ticks 15)"
echo "$OUT2"
grep -q "BOOT demo_game" <<< "$OUT2"
grep -q "SAVE_LOADED" <<< "$OUT2"

# 6. Verify deterministic frame hash across identical runs (use clean scripts copy so .epsav starts empty).
HASH1="$(echo "$OUT1" | sed -n 's/.*fb_fnv=\([0-9a-f]\{8\}\).*/\1/p')"
SAVES_DIR2="$TMP_DIR/saves2"
SCRIPTS_DIR2="$TMP_DIR/scripts2"
mkdir -p "$SAVES_DIR2" "$SCRIPTS_DIR2"
cp "$SCRIPTS_DIR/demo_game.bmp" "$SCRIPTS_DIR/launcher.ember" "$SCRIPTS_DIR/demo_game.ember" "$SCRIPTS_DIR2/"
OUT3="$(run_bin "$BIN" --headless --scripts-dir "$SCRIPTS_DIR2" --saves-dir "$SAVES_DIR2" \
    --seed 42 --ticks 40 --input "10:16,11:0")"
HASH3="$(echo "$OUT3" | sed -n 's/.*fb_fnv=\([0-9a-f]\{8\}\).*/\1/p')"
if [ -z "$HASH1" ] || [ "$HASH1" != "$HASH3" ]; then
    echo "error: non-deterministic frame hash ($HASH1 vs $HASH3)" >&2
    exit 1
fi

# 7. Verify booting an embedded cart works cleanly without --scripts-dir.
OUT4="$(run_bin "$BIN" --headless --saves-dir "$SAVES_DIR2" --cart hello --seed 42 --ticks 20)"
echo "$OUT4"
grep -q "BOOT hello" <<< "$OUT4"
grep -q "DONE cart=hello ticks=20" <<< "$OUT4"

# 8. Verify multi-cart Web PWA legacy ember-pocket-saves v1 JSON transparently migrates when .epsav is absent.
SAVES_MULTI="$TMP_DIR/saves_multi"
SCRIPTS_LEGACY="$TMP_DIR/scripts_legacy"
mkdir -p "$SAVES_MULTI" "$SCRIPTS_LEGACY"
cp "$SCRIPTS_DIR/demo_game.ember" "$SCRIPTS_LEGACY/"
cat > "$SAVES_MULTI/demo_game.sav" << 'EOF'
{
  "format": "ember-pocket-saves",
  "version": 1,
  "saved": "2026-12-14T12:00:00Z",
  "carts": [
    { "id": "other_game", "title": "Other Game", "slots": [999, 888] },
    { "id": "demo_game", "title": "Demo Game", "slots": [1337, 42] }
  ]
}
EOF
OUT5="$(run_bin "$BIN" --headless --scripts-dir "$SCRIPTS_LEGACY" --saves-dir "$SAVES_MULTI" \
    --cart demo_game --seed 42 --ticks 10)"
echo "$OUT5"
grep -q "SAVE_LOADED" <<< "$OUT5"

# 9. Verify CLI integer parsing rejects overflow, trailing garbage, whitespace, and negative ticks.
for bad_ticks in "99999999999999999999" "10abc" " 10" "-1"; do
    if run_bin "$BIN" --headless --saves-dir "$SAVES_DIR2" --cart hello --ticks "$bad_ticks" >/dev/null 2>&1; then
        echo "error: expected --ticks '$bad_ticks' to fail" >&2
        exit 1
    fi
done

# 10. Verify symlink escaping scripts/ is rejected by cart resolution.
OUTSIDE_DIR="$TMP_DIR/outside"
mkdir -p "$OUTSIDE_DIR"
cat > "$OUTSIDE_DIR/secret_cart.ember" << 'EOF'
@on_tick
fn tick() { cls(0); }
EOF
ln -s "$OUTSIDE_DIR/secret_cart.ember" "$SCRIPTS_DIR/secret_cart.ember"
if run_bin "$BIN" --headless --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_DIR2" \
    --cart secret_cart --ticks 5 >/dev/null 2>&1; then
    echo "error: symlink escaping scripts/ was unexpectedly loaded" >&2
    exit 1
fi
rm -f "$SCRIPTS_DIR/secret_cart.ember"

# 11. Verify auto-detected empty ./scripts/ falls back to the embedded catalog (catalog > 0).
EMPTY_CWD="$TMP_DIR/empty_cwd"
mkdir -p "$EMPTY_CWD/scripts"
BIN_ABS="$(cd "$(dirname "$BIN")" && pwd)/$(basename "$BIN")"
OUT6="$(cd "$EMPTY_CWD" && run_bin "$BIN_ABS" --headless --saves-dir "$SAVES_DIR2" --seed 42 --ticks 5)"
echo "$OUT6"
grep -q "BOOT launcher" <<< "$OUT6"
grep -qE "DONE cart=launcher ticks=5 launches=0 catalog=[1-9][0-9]*" <<< "$OUT6"

# 12. Verify repo console/carts/ resolves flat bundled carts over unbundled source directories.
REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
GAMES="$(sed -n 's/^games //p' "$REPO_ROOT/console/tests/bundled_games.txt")"   # the number of bundled games: one place
case "$GAMES" in ''|*[!0-9]*) echo "error: console/tests/bundled_games.txt has no games line" >&2; exit 1 ;; esac
if [ -f "$REPO_ROOT/console/carts/homefire.ember" ]; then
    OUT7="$(run_bin "$BIN" --headless --scripts-dir "$REPO_ROOT/console/carts" --saves-dir "$SAVES_DIR2" \
        --cart homefire --seed 42 --ticks 10)"
    echo "$OUT7"
    grep -q "BOOT homefire" <<< "$OUT7"
    grep -q "DONE cart=homefire ticks=10" <<< "$OUT7"
fi

# 13. If built with SDL2, exercise the SDL2 runtime (video, audio synth, launch handoff, PPM, SIGTERM)
#     using SDL's built-in dummy video/audio drivers so CI validates the SDL2 code path without a display.
SAVES_SDL="$TMP_DIR/saves_sdl"
mkdir -p "$SAVES_SDL"
set +e
SDL_OUT="$(SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy run_bin "$BIN" \
    --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_SDL" \
    --seed 42 --ticks 40 --input "10:16,11:0" --dump-ppm "$TMP_DIR/sdl_frame.ppm" 2>&1)"
SDL_RC=$?
set -e
if grep -q "built without SDL2" <<< "$SDL_OUT"; then
    echo "SDL2 smoke test skipped (headless-only build)"
else
    if [ "$SDL_RC" -ne 0 ]; then
        echo "$SDL_OUT" >&2
        echo "error: SDL2 dummy smoke test failed (rc=$SDL_RC)" >&2
        exit 1
    fi
    echo "$SDL_OUT"
    grep -q "BOOT launcher" <<< "$SDL_OUT"
    grep -q "LAUNCH t=10 target=demo_game idx=0" <<< "$SDL_OUT"
    grep -q "DONE cart=demo_game ticks=40 launches=1" <<< "$SDL_OUT"
    SDL_HASH="$(echo "$SDL_OUT" | sed -n 's/.*fb_fnv=\([0-9a-f]\{8\}\).*/\1/p')"
    if [ "$SDL_HASH" != "$HASH1" ]; then
        echo "error: SDL2 frame hash ($SDL_HASH) differed from headless ($HASH1)" >&2
        exit 1
    fi
    test -s "$TMP_DIR/sdl_frame.ppm"
    head -n 2 "$TMP_DIR/sdl_frame.ppm" | grep "^480 432$" > /dev/null

    # Verify SIGTERM triggers clean shutdown + PPM flush in SDL2 mode.
    (
        export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
        if [ "${#RUNNER_ARGS[@]}" -gt 0 ]; then
            exec "${RUNNER_ARGS[@]}" "$BIN" \
                --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_SDL" \
                --seed 42 --dump-ppm "$TMP_DIR/sdl_sigterm.ppm"
        else
            exec "$BIN" \
                --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_SDL" \
                --seed 42 --dump-ppm "$TMP_DIR/sdl_sigterm.ppm"
        fi
    ) >/dev/null 2>&1 &
    SDL_PID=$!
    sleep 0.3
    kill -TERM "$SDL_PID"
    wait "$SDL_PID"
    test -s "$TMP_DIR/sdl_sigterm.ppm"
    head -n 2 "$TMP_DIR/sdl_sigterm.ppm" | grep "^480 432$" > /dev/null

    # Fresh seed per cart load (console/native/cart_seed.hpp): two windowed runs with no --seed/--ticks/--input print two
    # different "SEED n" lines; --seed 42 (a repeatable run) prints none. Each run is ended by SIGTERM.
    seed_run() {
        local out="$1"; shift
        (
            export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
            if [ "${#RUNNER_ARGS[@]}" -gt 0 ]; then
                exec "${RUNNER_ARGS[@]}" "$BIN" --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_SDL" "$@"
            else
                exec "$BIN" --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_SDL" "$@"
            fi
        ) >"$out" 2>&1 &
        local pid=$!
        sleep 1
        kill -TERM "$pid"
        wait "$pid" || true
    }
    # A cart that fails at its start (here: its @entry declines) must not leave its saves to be written under the cart that started it:
    # alpha starts beta; the window host goes back to the launcher, and alpha's save file keeps alpha's own value (slot 0 = 111)
    # with no big-save file beside it. (Saves lie beside the scripts.)
    FAILSTART_SCRIPTS="$TMP_DIR/scripts_failstart"
    mkdir -p "$FAILSTART_SCRIPTS" "$TMP_DIR/saves_failstart"
    cat > "$FAILSTART_SCRIPTS/alpha.ember" << 'EOF'
global t: i64 = 0;
@entry
fn main() { save(0, 111); }
@on_tick
fn tick() { t += 1; if (t == 5) { let n: u8[] = "beta"; cart_launch_name(n); } if (t == 30) { save(1, 1); } }
EOF
    cat > "$FAILSTART_SCRIPTS/beta.ember" << 'EOF'
global b: u8[64];
@entry
fn main() -> i64 { save(0, 999); let a: u8[] = b[..]; blob_save(a, 0 + 16 * 64); return 0; }
@on_tick
fn tick() { }
EOF
    set +e
    FS_OUT="$(SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy run_bin "$BIN" --scripts-dir "$FAILSTART_SCRIPTS" \
        --saves-dir "$TMP_DIR/saves_failstart" --cart alpha --seed 42 --ticks 60 2>&1)"
    FS_RC=$?
    set -e
    echo "$FS_OUT"
    [ "$FS_RC" -eq 0 ] || { echo "error: the failed start of a launched cart ended the run with rc=$FS_RC" >&2; exit 1; }
    grep -q "back to the launcher" <<< "$FS_OUT"
    grep -q "DONE cart=launcher" <<< "$FS_OUT"
    FS_SLOT0="$(od -An -tu4 -j20 -N4 "$FAILSTART_SCRIPTS/alpha.epsav" | tr -d ' ')"
    if [ "$FS_SLOT0" != "111" ]; then
        echo "error: alpha's save slot 0 is '$FS_SLOT0' after beta failed to start (want 111)" >&2
        exit 1
    fi
    if ls "$FAILSTART_SCRIPTS"/alpha.epw* >/dev/null 2>&1 || ls "$TMP_DIR/saves_failstart"/alpha.epw* >/dev/null 2>&1; then
        echo "error: the failed cart's big save was written under alpha's name" >&2
        exit 1
    fi

    seed_run "$TMP_DIR/seed_a.txt"
    seed_run "$TMP_DIR/seed_b.txt"
    seed_run "$TMP_DIR/seed_fixed.txt" --seed 42
    SEED_A="$(sed -n 's/^SEED \([0-9]*\)$/\1/p' "$TMP_DIR/seed_a.txt" | head -n 1)"
    SEED_B="$(sed -n 's/^SEED \([0-9]*\)$/\1/p' "$TMP_DIR/seed_b.txt" | head -n 1)"
    if [ -z "$SEED_A" ] || [ -z "$SEED_B" ] || [ "$SEED_A" = "$SEED_B" ]; then
        echo "error: windowed runs without --seed must print two different SEED lines (got '$SEED_A' and '$SEED_B')" >&2
        exit 1
    fi
    if grep -q "^SEED " "$TMP_DIR/seed_fixed.txt"; then
        echo "error: a run with --seed 42 must not draw a fresh seed" >&2
        exit 1
    fi
fi

# 14. Verify PortMaster staging script produces a valid package layout.
if [ -f "$REPO_ROOT/tools/package_portmaster.sh" ]; then
    PM_STAGE="$TMP_DIR/pm_stage"
    bash "$REPO_ROOT/tools/package_portmaster.sh" --stage-only --bin "$BIN" --out "$PM_STAGE" >/dev/null
    bash -n "$PM_STAGE/Ember Pocket.sh"
    grep -q 'EMBER_POCKET_BORDER:-handheld' "$PM_STAGE/Ember Pocket.sh"
    grep -q -- '--border "$BORDER"' "$PM_STAGE/Ember Pocket.sh"
    grep -q 'EMBER_POCKET_DISPLAY:-soft' "$PM_STAGE/Ember Pocket.sh"
    grep -q -- '--display "$LOOK"' "$PM_STAGE/Ember Pocket.sh"
    test -x "$PM_STAGE/emberpocket/ember_pocket_native"
    test -f "$PM_STAGE/emberpocket/port.json"
    test -f "$PM_STAGE/emberpocket/scripts/launcher.ember"
    test -f "$PM_STAGE/emberpocket/scripts/homefire.ember"
    test -f "$PM_STAGE/emberpocket/scripts/homefire.bmp"
    if command -v python3 >/dev/null 2>&1; then
        python3 -m json.tool "$PM_STAGE/emberpocket/port.json" >/dev/null
    fi
    OUT_PM="$(run_bin "$PM_STAGE/emberpocket/ember_pocket_native" --headless \
        --scripts-dir "$PM_STAGE/emberpocket/scripts" \
        --saves-dir "$PM_STAGE/emberpocket/saves" \
        --seed 42 --ticks 15)"
    grep -q "BOOT launcher" <<< "$OUT_PM"
    grep -q "catalog=$GAMES" <<< "$OUT_PM"
fi

# SDL-free gate: the host layer and the shell library must never name SDL.
if grep -nE '#include <SDL|SDL_' "$REPO_ROOT"/console/native/pocket_host.* "$REPO_ROOT"/console/shell/*; then
    echo "error: console/native/pocket_host.* or console/shell/* mentions SDL" >&2
    exit 1
fi

# 15. Window goldens: the virtual console border composed around a deterministic inline cart.
#     The headless CPU compositor is the reference; the SDL readback must equal it when it is the software renderer.
WIN_SCRIPTS="$TMP_DIR/win_scripts"
WIN_SAVES="$TMP_DIR/win_saves"
mkdir -p "$WIN_SCRIPTS" "$WIN_SAVES"
cat > "$WIN_SCRIPTS/win_cart.ember" << 'EOF'
@on_tick
fn tick() { cls(1); color(11); rect(10, 20, 24, 24); color(8); rect(100, 90, 40, 30); color(7); rect(60, 120, 30, 8); }
EOF

# FNV-1a of the composed window RGB bytes (one table for x64, ARM64 under QEMU, and the SDL software readback).
WINDOW_GOLDENS_hh640="160184cc"
WINDOW_GOLDENS_hh720="478530a7"
WINDOW_GOLDENS_f1080="74bbe901"
WINDOW_GOLDENS_f1179="01959b47"
WINDOW_GOLDENS_f1080_17="cbcc0564"
WINDOW_GOLDENS_f1080_16="c05d69a7"
WINDOW_GOLDENS_f1080_late17="cbcc0564"   # pressed after the first frame: exercises the SDL controls-band redraw; same final pixels as f1080_17
# The handheld status bar (plan_STATUS_BAR.md): a fake root stands in for the battery, Wi-Fi and the clock (EMBER_POCKET_STATUS_ROOT).
# The hh* rows pass --status off and keep their goldens: "off" is today's pixels. The sb* rows have the bar on; headless and the SDL readback must agree.
SB_ROOT="$TMP_DIR/sb_root"
mkdir -p "$SB_ROOT/sys/class/power_supply/battery" "$SB_ROOT/sys/class/power_supply/ac" "$SB_ROOT/sys/class/net/wlan0/phy80211"
printf 'Battery\n' > "$SB_ROOT/sys/class/power_supply/battery/type"
printf '55\n' > "$SB_ROOT/sys/class/power_supply/battery/capacity"
printf 'Discharging\n' > "$SB_ROOT/sys/class/power_supply/battery/status"
printf 'Mains\n' > "$SB_ROOT/sys/class/power_supply/ac/type"
printf '0\n' > "$SB_ROOT/sys/class/power_supply/ac/online"
printf 'up\n' > "$SB_ROOT/sys/class/net/wlan0/operstate"
printf '14:32\n' > "$SB_ROOT/clock"
WINDOW_GOLDENS_sb640="74ee1036"
WINDOW_GOLDENS_sb720="fdadc072"
WINDOW_GOLDENS_sb1280="bda1ea34"
# key|border|W|H|--input|ticks|mode|cells|screen|shell|extra args (a key starting with sb gets the fake status root)
WIN_CASES=(
    "hh640|handheld|640|480||5|mode=handheld|cells=3|screen=80,24,480,432|shell=16,-55,608|--status off"
    "hh720|handheld|720|720||5|mode=handheld|cells=4|screen=40,72,640,576|shell=-45,-34,810|--status off"
    "sb640|handheld|640|480||5|mode=handheld|cells=3|screen=80,35,480,432|shell=0,0,0|bar=80,7,480,20"
    "sb720|handheld|720|720||5|mode=handheld|cells=4|screen=40,104,640,576|shell=0,0,0|bar=40,40,640,24"
    "sb1280|handheld|1280|720||5|mode=handheld|cells=5|screen=240,0,800,720|shell=0,0,0|bar=1044,20,236,24"
    "f1080|full|1080|1920||5|mode=full|cells=5|screen=140,423,800,720|shell=34,291,1012"
    "f1179|full|1179|2556||5|mode=full|cells=5|screen=189,741,800,720|shell=83,609,1012"
    "f1080_17|full|1080|1920|0:17|5|mode=full|cells=5|screen=140,423,800,720|shell=34,291,1012"
    "f1080_16|full|1080|1920|0:16|5|mode=full|cells=5|screen=140,423,800,720|shell=34,291,1012"
    "f1080_late17|full|1080|1920|0:0,3:17|12|mode=full|cells=5|screen=140,423,800,720|shell=34,291,1012"
)
win_run() {  # win_run <headless|sdl> <border> <w> <h> <input> <ticks> <ppm> [extra args...]
    local kind="$1" border="$2" w="$3" h="$4" input="$5" ticks="$6" ppm="$7"
    shift 7
    local args=(--scripts-dir "$WIN_SCRIPTS" --saves-dir "$WIN_SAVES" --cart win_cart --seed 42 --ticks "$ticks"
                --border "$border" --width "$w" --height "$h" --dump-window-ppm "$ppm")
    if [ -n "$input" ]; then args+=(--input "$input"); fi
    if [ "$kind" = headless ]; then
        ( unset EMBER_POCKET_BORDER EMBER_POCKET_DISPLAY EMBER_POCKET_CALM EMBER_POCKET_STATUS EMBER_POCKET_STATUS_ROOT EMBER_POCKET_CLOCK
          if [ -n "${WIN_STATUS_ROOT:-}" ]; then export EMBER_POCKET_STATUS_ROOT="$WIN_STATUS_ROOT"; fi
          run_bin "$BIN" --headless "${args[@]}" "$@" 2>&1 )
    else
        ( unset EMBER_POCKET_BORDER EMBER_POCKET_DISPLAY EMBER_POCKET_CALM EMBER_POCKET_STATUS EMBER_POCKET_STATUS_ROOT EMBER_POCKET_CLOCK
          if [ -n "${WIN_STATUS_ROOT:-}" ]; then export EMBER_POCKET_STATUS_ROOT="$WIN_STATUS_ROOT"; fi
          export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy; run_bin "$BIN" "${args[@]}" "$@" 2>&1 )
    fi
}
win_field() { echo "$1" | grep '^WINDOW ' | tr ' ' '\n' | grep "^$2=" | head -n 1 | cut -d= -f2-; }
check_ppm_header() {  # check_ppm_header <file> <w> <h>
    local hdr want
    hdr="$(head -n 3 "$1" | tr '\n' ' ')"
    if [ "$hdr" != "P6 $2 $3 255 " ]; then
        echo "error: bad PPM header '$hdr' in $1 (want P6 $2 $3 255)" >&2
        exit 1
    fi
    want=$(( $2 * $3 * 3 + ${#hdr} ))
    if [ "$(wc -c < "$1" | tr -d ' ')" != "$want" ]; then
        echo "error: $1 has the wrong size (want $want)" >&2
        exit 1
    fi
}

WIN_DONE_REF=""
for c in "${WIN_CASES[@]}"; do
    IFS='|' read -r key border w h input ticks e_mode e_cells e_screen e_shell e_extra <<< "$c"
    golden_var="WINDOW_GOLDENS_$key"
    golden="${!golden_var}"
    ppm="$TMP_DIR/win_$key.ppm"
    case "$key" in sb*) WIN_STATUS_ROOT="$SB_ROOT" ;; *) WIN_STATUS_ROOT="" ;; esac
    case "$e_extra" in bar=*) e_bar="${e_extra#bar=}"; e_extra="" ;; *) e_bar="" ;; esac
    out="$(win_run headless "$border" "$w" "$h" "$input" "$ticks" "$ppm" $e_extra)"
    WIN_STATUS_ROOT=""
    if [ -n "$e_bar" ]; then
        [ "$(win_field "$out" bar)" = "$e_bar" ] || { echo "error: $key WINDOW bar field $(win_field "$out" bar), want $e_bar" >&2; exit 1; }
    else
        [ -z "$(win_field "$out" bar)" ] || { echo "error: $key has a bar field with --status off or a full border" >&2; exit 1; }
    fi
    echo "$out" | grep '^WINDOW '
    check_ppm_header "$ppm" "$w" "$h"
    got="$(win_field "$out" win_fnv)"
    if [ "$got" != "$golden" ]; then
        echo "error: window golden $key: win_fnv=$got, want $golden" >&2
        exit 1
    fi
    [ "$(win_field "$out" border)" = "$border" ] || { echo "error: $key border field" >&2; exit 1; }
    [ "$(win_field "$out" size)" = "${w}x${h}" ] || { echo "error: $key size field" >&2; exit 1; }
    [ "$(win_field "$out" renderer)" = "cpu" ] || { echo "error: $key renderer field" >&2; exit 1; }
    for f in "$e_mode" "$e_cells" "$e_screen" "$e_shell"; do
        [ "$(win_field "$out" "${f%%=*}")" = "${f#*=}" ] || { echo "error: $key WINDOW field $f (got: $(echo "$out" | grep '^WINDOW '))" >&2; exit 1; }
    done
    # The border never changes the cart run: the same DONE line in every 5-tick case.
    if [ "$ticks" = 5 ]; then
        done_line="$(echo "$out" | grep '^DONE ')"
        if [ -z "$WIN_DONE_REF" ]; then WIN_DONE_REF="$done_line"; fi
        [ "$done_line" = "$WIN_DONE_REF" ] || { echo "error: DONE line moved with the border ($key)" >&2; exit 1; }
    fi
done

# Fallbacks and option plumbing.
out="$(win_run headless full 640 480 "" 5 "$TMP_DIR/win_fb1.ppm")"
[ "$(win_field "$out" mode)" = "handheld" ] || { echo "error: full 640x480 must fall back to handheld" >&2; exit 1; }
[ "$(win_field "$out" border)" = "full" ] || { echo "error: requested border must stay full" >&2; exit 1; }
for b in handheld full; do
    out="$(win_run headless "$b" 1080 1920 "" 5 "$TMP_DIR/win_fb2.ppm" --fit)"
    [ "$(win_field "$out" mode)" = "bare" ] || { echo "error: --border $b --fit must report mode=bare" >&2; exit 1; }
done
set +e
run_bin "$BIN" --headless --border bogus --ticks 1 >/dev/null 2>&1
BOGUS_RC=$?
set -e
[ "$BOGUS_RC" = 2 ] || { echo "error: --border bogus exit $BOGUS_RC, want 2" >&2; exit 1; }
( export EMBER_POCKET_BORDER=bogus; run_bin "$BIN" --headless --scripts-dir "$WIN_SCRIPTS" --saves-dir "$WIN_SAVES" --cart win_cart --ticks 1 > "$TMP_DIR/env_bogus.out" 2> "$TMP_DIR/env_bogus.err" )
grep -q "warning: ignoring EMBER_POCKET_BORDER='bogus'" "$TMP_DIR/env_bogus.err"

# Precedence: CLI > EMBER_POCKET_BORDER > platform default (Linux aarch64: handheld; everywhere else: full).
case " ${EMBER_RUNNER:-} $(uname -m) " in
    *aarch64*|*arm64*) DEFAULT_BORDER=handheld ;;
    *) DEFAULT_BORDER=full ;;
esac
prec_run() {  # prec_run <env value or -> [extra args...]
    local envv="$1"; shift
    ( unset EMBER_POCKET_BORDER EMBER_POCKET_DISPLAY EMBER_POCKET_CALM; if [ "$envv" != - ]; then export EMBER_POCKET_BORDER="$envv"; fi
      run_bin "$BIN" --headless --scripts-dir "$WIN_SCRIPTS" --saves-dir "$WIN_SAVES" --cart win_cart --seed 42 --ticks 2 \
          --width 1080 --height 1920 --dump-window-ppm "$TMP_DIR/win_prec.ppm" "$@" 2>/dev/null )
}
[ "$(win_field "$(prec_run -)" border)" = "$DEFAULT_BORDER" ] || { echo "error: platform default border should be $DEFAULT_BORDER" >&2; exit 1; }
[ "$(win_field "$(prec_run handheld)" border)" = handheld ] || { echo "error: env handheld ignored" >&2; exit 1; }
[ "$(win_field "$(prec_run full)" border)" = full ] || { echo "error: env full ignored" >&2; exit 1; }
[ "$(win_field "$(prec_run full --border handheld)" border)" = handheld ] || { echo "error: CLI must beat the env" >&2; exit 1; }
[ "$(win_field "$(prec_run handheld --border full)" border)" = full ] || { echo "error: CLI must beat the env" >&2; exit 1; }
[ "$(win_field "$(prec_run bogus)" border)" = "$DEFAULT_BORDER" ] || { echo "error: invalid env must fall back to the platform default" >&2; exit 1; }

# --display / EMBER_POCKET_DISPLAY: CLI > env > platform default (soft). The look and Calm never change headless pixels.
[ "$(win_field "$(prec_run -)" display)" = soft ] || { echo "error: default display should be soft" >&2; exit 1; }
[ "$(win_field "$(prec_run -)" renderer)" = cpu ] || { echo "error: headless renderer should be cpu" >&2; exit 1; }
disp_run() {  # disp_run <env value or -> [extra args...]
    local envv="$1"; shift
    ( unset EMBER_POCKET_DISPLAY EMBER_POCKET_CALM; if [ "$envv" != - ]; then export EMBER_POCKET_DISPLAY="$envv"; fi
      run_bin "$BIN" --headless --scripts-dir "$WIN_SCRIPTS" --saves-dir "$WIN_SAVES" --cart win_cart --seed 42 --ticks 2 \
          --border full --width 1080 --height 1920 --dump-window-ppm "$TMP_DIR/win_disp.ppm" "$@" 2>/dev/null )
}
[ "$(win_field "$(disp_run crisp)" display)" = crisp ] || { echo "error: env crisp ignored" >&2; exit 1; }
[ "$(win_field "$(disp_run glow --display off)" display)" = off ] || { echo "error: CLI must beat the env (display)" >&2; exit 1; }
[ "$(win_field "$(disp_run off --display glow)" display)" = glow ] || { echo "error: CLI must beat the env (display)" >&2; exit 1; }
[ "$(win_field "$(disp_run bogus)" display)" = soft ] || { echo "error: invalid display env must fall back to soft" >&2; exit 1; }
( export EMBER_POCKET_DISPLAY=bogus; run_bin "$BIN" --headless --scripts-dir "$WIN_SCRIPTS" --saves-dir "$WIN_SAVES" --cart win_cart --ticks 1 > /dev/null 2> "$TMP_DIR/disp_bogus.err" )
grep -q "warning: ignoring EMBER_POCKET_DISPLAY='bogus' (expected off, crisp, soft or glow)" "$TMP_DIR/disp_bogus.err" || { echo "error: bogus EMBER_POCKET_DISPLAY must warn" >&2; exit 1; }
( export EMBER_POCKET_CALM=2; run_bin "$BIN" --headless --scripts-dir "$WIN_SCRIPTS" --saves-dir "$WIN_SAVES" --cart win_cart --ticks 1 > /dev/null 2> "$TMP_DIR/calm_bogus.err" )
grep -q "warning: ignoring EMBER_POCKET_CALM='2'" "$TMP_DIR/calm_bogus.err" || { echo "error: bogus EMBER_POCKET_CALM must warn" >&2; exit 1; }
set +e
run_bin "$BIN" --headless --display bogus --ticks 1 >/dev/null 2> "$TMP_DIR/disp_cli.err"
DISP_RC=$?
set -e
[ "$DISP_RC" = 2 ] || { echo "error: --display bogus exit $DISP_RC, want 2" >&2; exit 1; }
grep -q 'error: --display must be off, crisp, soft or glow' "$TMP_DIR/disp_cli.err" || { echo "error: --display bogus message" >&2; exit 1; }
# The existing window goldens hold for every look and Calm.
for dargs in "--display off" "--display glow" "--calm"; do
    out="$(win_run headless handheld 640 480 "" 5 "$TMP_DIR/win_d.ppm" $dargs --status off)"
    [ "$(win_field "$out" win_fnv)" = "$WINDOW_GOLDENS_hh640" ] || { echo "error: '$dargs' hh640 win_fnv $(win_field "$out" win_fnv), want $WINDOW_GOLDENS_hh640" >&2; exit 1; }
    out="$(win_run headless full 1080 1920 "" 5 "$TMP_DIR/win_d.ppm" $dargs)"
    [ "$(win_field "$out" win_fnv)" = "$WINDOW_GOLDENS_f1080" ] || { echo "error: '$dargs' f1080 win_fnv $(win_field "$out" win_fnv), want $WINDOW_GOLDENS_f1080" >&2; exit 1; }
done
# --dump-screen-state: 46,158 bytes, 'EPSS' v1, look byte, calm byte.
for spec in "off:0" "crisp:1" "soft:2" "glow:3"; do
    lk="${spec%%:*}"; want="${spec##*:}"
    win_run headless full 1080 1920 "" 5 "$TMP_DIR/win_d.ppm" --display "$lk" --calm --dump-screen-state "$TMP_DIR/ss_$lk.bin" >/dev/null
    [ "$(wc -c < "$TMP_DIR/ss_$lk.bin")" = 46158 ] || { echo "error: screen state size $(wc -c < "$TMP_DIR/ss_$lk.bin"), want 46158" >&2; exit 1; }
    [ "$(head -c 5 "$TMP_DIR/ss_$lk.bin" | od -An -tx1 | tr -d ' \n')" = 4550535301 ] || { echo "error: screen state magic/version" >&2; exit 1; }
    [ "$(od -An -tu1 -j5 -N3 "$TMP_DIR/ss_$lk.bin" | tr -s ' ')" = " $want 0 1" ] || { echo "error: screen state look/level/calm for $lk: $(od -An -tu1 -j5 -N3 "$TMP_DIR/ss_$lk.bin")" >&2; exit 1; }
    [ "$(od -An -tx1 -j8 -N4 "$TMP_DIR/ss_$lk.bin" | tr -d ' \n')" = 0000803f ] || { echo "error: screen state gain must be 1.0f" >&2; exit 1; }
done

# --status / EMBER_POCKET_STATUS: CLI > env > on (a bad env value warns and is ignored, a bad --status exits 2); off is today's pixels.
stat_run() {  # stat_run <env value or -> [args...]: handheld 720x720, the section-15 cart, 5 ticks, no fake root
    local ev="$1"; shift
    ( unset EMBER_POCKET_STATUS EMBER_POCKET_STATUS_ROOT EMBER_POCKET_BORDER EMBER_POCKET_CLOCK
      if [ "$ev" != "-" ]; then export EMBER_POCKET_STATUS="$ev"; fi
      run_bin "$BIN" --headless --scripts-dir "$WIN_SCRIPTS" --saves-dir "$WIN_SAVES" --cart win_cart --seed 42 --ticks 5 --border handheld --width 720 --height 720 --dump-window-ppm "$TMP_DIR/win_st.ppm" "$@" 2>&1 )
}
[ -n "$(win_field "$(stat_run -)" bar)" ] || { echo "error: the status bar must be on by default" >&2; exit 1; }
[ -z "$(win_field "$(stat_run off)" bar)" ] || { echo "error: EMBER_POCKET_STATUS=off must turn the bar off" >&2; exit 1; }
[ -n "$(win_field "$(stat_run off --status on)" bar)" ] || { echo "error: --status on must beat the env" >&2; exit 1; }
[ -z "$(win_field "$(stat_run on --status off)" bar)" ] || { echo "error: --status off must beat the env" >&2; exit 1; }
[ "$(win_field "$(stat_run - --status off)" win_fnv)" = "$WINDOW_GOLDENS_hh720" ] || { echo "error: --status off must give today's hh720 pixels" >&2; exit 1; }
[ "$(win_field "$(stat_run off)" win_fnv)" = "$WINDOW_GOLDENS_hh720" ] || { echo "error: EMBER_POCKET_STATUS=off must give today's hh720 pixels" >&2; exit 1; }
[ -n "$(win_field "$(stat_run bogus)" bar)" ] || { echo "error: a bad EMBER_POCKET_STATUS must be ignored (bar stays on)" >&2; exit 1; }
( export EMBER_POCKET_STATUS=bogus; run_bin "$BIN" --headless --scripts-dir "$WIN_SCRIPTS" --saves-dir "$WIN_SAVES" --cart win_cart --ticks 1 > /dev/null 2> "$TMP_DIR/stat_bogus.err" )
grep -q "warning: ignoring EMBER_POCKET_STATUS='bogus' (expected on or off)" "$TMP_DIR/stat_bogus.err" || { echo "error: bogus EMBER_POCKET_STATUS must warn" >&2; exit 1; }
set +e
run_bin "$BIN" --headless --status bogus --ticks 1 >/dev/null 2> "$TMP_DIR/stat_cli.err"
STAT_RC=$?
set -e
[ "$STAT_RC" = 2 ] || { echo "error: --status bogus exit $STAT_RC, want 2" >&2; exit 1; }
grep -q 'error: --status must be on or off' "$TMP_DIR/stat_cli.err" || { echo "error: --status bogus message" >&2; exit 1; }
# Without a root, headless uses no readings: two dumps are identical (a dump never depends on the machine or the hour).
stat_run - > /dev/null; cp "$TMP_DIR/win_st.ppm" "$TMP_DIR/win_st_a.ppm"
stat_run - > /dev/null
cmp -s "$TMP_DIR/win_st.ppm" "$TMP_DIR/win_st_a.ppm" || { echo "error: two headless dumps without a status root differ" >&2; exit 1; }
# The full border and the bare screen ignore the bar: the status flag changes no pixel.
for sb in on off; do
    out="$(win_run headless full 1080 1920 "" 5 "$TMP_DIR/win_st_f.ppm" --status "$sb")"
    [ "$(win_field "$out" win_fnv)" = "$WINDOW_GOLDENS_f1080" ] || { echo "error: --status $sb changed the full border pixels" >&2; exit 1; }
    out="$(win_run headless handheld 1080 1920 "" 5 "$TMP_DIR/win_st_b.ppm" --fit --status "$sb")"
    [ "$(win_field "$out" mode)" = "bare" ] && [ -z "$(win_field "$out" bar)" ] || { echo "error: the bare screen must have no bar (--status $sb)" >&2; exit 1; }
    eval "BARE_FNV_$sb=\"$(win_field "$out" win_fnv)\""
done
[ "$BARE_FNV_on" = "$BARE_FNV_off" ] || { echo "error: --status changed the bare screen's pixels ($BARE_FNV_on vs $BARE_FNV_off)" >&2; exit 1; }
# A full request that falls back to the handheld layout (640x480) is not a handheld request: no bar either, same pixels with the flag on or off.
for sb in on off; do
    out="$(win_run headless full 640 480 "" 5 "$TMP_DIR/win_st_fb.ppm" --status "$sb")"
    [ -z "$(win_field "$out" bar)" ] || { echo "error: a full request that falls back to handheld must not get the bar (--status $sb)" >&2; exit 1; }
    eval "FB_FNV_$sb=\"$(win_field "$out" win_fnv)\""
done
[ "$FB_FNV_on" = "$FB_FNV_off" ] || { echo "error: --status changed the full-to-handheld fallback pixels" >&2; exit 1; }
# A bar with a fake root changes the pixels: the clock, the battery and Wi-Fi come from the root, and a new minute is a new picture.
out="$(WIN_STATUS_ROOT="$SB_ROOT" win_run headless handheld 720 720 "" 5 "$TMP_DIR/win_st_c.ppm")"
a="$(win_field "$out" win_fnv)"
printf '14:33\n' > "$SB_ROOT/clock"
out="$(WIN_STATUS_ROOT="$SB_ROOT" win_run headless handheld 720 720 "" 5 "$TMP_DIR/win_st_c.ppm")"
printf '14:32\n' > "$SB_ROOT/clock"
[ "$a" != "$(win_field "$out" win_fnv)" ] || { echo "error: a new minute must change the bar" >&2; exit 1; }
[ "$a" = "$WINDOW_GOLDENS_sb720" ] || { echo "error: the fake-root dump must equal the sb720 golden" >&2; exit 1; }

# --dump-ppm is still the 480x432 lit framebuffer, whatever the border.
for b in handheld full; do
    out="$(win_run headless "$b" 1080 1920 "" 5 "$TMP_DIR/win_x.ppm" --dump-ppm "$TMP_DIR/win_fb.ppm")"
    check_ppm_header "$TMP_DIR/win_fb.ppm" 480 432
    [ "$(echo "$out" | grep '^DONE ')" = "$WIN_DONE_REF" ] || { echo "error: --dump-ppm run DONE line moved ($b)" >&2; exit 1; }
done

# SDL branch (dummy driver): the readback must equal the golden when the renderer is software and the size is as requested.
if grep -q "built without SDL2" <<< "$SDL_OUT"; then
    echo "SDL window goldens skipped (headless-only build)"
else
    for c in "${WIN_CASES[@]}"; do
        IFS='|' read -r key border w h input ticks _m _c _s _sh e_extra <<< "$c"
        golden_var="WINDOW_GOLDENS_$key"
        golden="${!golden_var}"
        case "$key" in sb*) WIN_STATUS_ROOT="$SB_ROOT" ;; *) WIN_STATUS_ROOT="" ;; esac
        case "$e_extra" in bar=*) e_extra="" ;; esac
        out="$(win_run sdl "$border" "$w" "$h" "$input" "$ticks" "$TMP_DIR/win_sdl_$key.ppm" $e_extra)"
        WIN_STATUS_ROOT=""
        renderer="$(win_field "$out" renderer)"
        size="$(win_field "$out" size)"
        if [ "$renderer" = software ] && [ "$size" = "${w}x${h}" ]; then
            if [ "$(win_field "$out" win_fnv)" != "$golden" ]; then
                echo "error: SDL window golden $key: win_fnv=$(win_field "$out" win_fnv), want $golden" >&2
                exit 1
            fi
            check_ppm_header "$TMP_DIR/win_sdl_$key.ppm" "$w" "$h"
            echo "SDL window golden $key: ok"
        else
            echo "SDL window golden $key: skipped (renderer=$renderer size=$size)"
        fi
    done
fi

# 16. Pointer input in the full border (mouse/touch through the shared hit test), end to end. Every run passes
#     --border full --width 1080 --height 1920 explicitly; coordinates are the section-15 layout (A centre 927,1363;
#     MENU 894,1234). Inline carts only (never console/carts).
PTR_ARGS=(--border full --width 1080 --height 1920)
PTR_A="927,1363"
PTR_MENU="894,1234"
out="$(win_run headless full 1080 1920 "" 2 "$TMP_DIR/win_ptr_layout.ppm")"
[ "$(win_field "$out" shell)" = "34,291,1012" ] || { echo "error: layout moved: shell=$(win_field "$out" shell), want 34,291,1012" >&2; exit 1; }

ptr_scripts() {  # ptr_scripts <dir> <tag>: a fresh copy of the section-1 scripts, or (tags d*) a dir holding only the BOTH cart
    mkdir -p "$1"
    case "$2" in
        d*) ;;
        *) cp "$SCRIPTS_DIR/demo_game.bmp" "$SCRIPTS_DIR/launcher.ember" "$SCRIPTS_DIR/demo_game.ember" "$1/"; return 0 ;;
    esac
    cat > "$1/both_cart.ember" << 'EOF'
global g_done: i64 = 0;

@on_tick
fn tick() {
    cls(1);
    if (g_done == 0) {
        if (btn(0)) {
            if (btn(4)) {
                g_done = 1;
                trace("BOTH");
            }
        }
    }
}
EOF
}
ptr_run() {  # ptr_run <headless|sdl> <tag> [args...]: fresh scripts + saves, stdout+stderr
    local kind="$1" tag="$2"
    shift 2
    ptr_scripts "$TMP_DIR/ptr_scripts_$tag" "$tag"
    mkdir -p "$TMP_DIR/ptr_saves_$tag"
    local args=(--scripts-dir "$TMP_DIR/ptr_scripts_$tag" --saves-dir "$TMP_DIR/ptr_saves_$tag" --seed 42 "${PTR_ARGS[@]}" "$@")
    if [ "$kind" = headless ]; then
        ( unset EMBER_POCKET_BORDER EMBER_POCKET_DISPLAY EMBER_POCKET_CALM; run_bin "$BIN" --headless "${args[@]}" 2>&1 )
    else
        ( unset EMBER_POCKET_BORDER EMBER_POCKET_DISPLAY EMBER_POCKET_CALM; export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy; run_bin "$BIN" "${args[@]}" 2>&1 )
    fi
}
ptr_fb() { echo "$1" | sed -n 's/.*fb_fnv=\([0-9a-f]\{8\}\).*/\1/p'; }
ptr_have_sdl=1
if grep -q "built without SDL2" <<< "$SDL_OUT"; then ptr_have_sdl=0; fi

# (a) a pointer tap on A launches the cart exactly like the keyboard A at tick 10.
out="$(ptr_run headless a --ticks 40 --pointer-script "10:$PTR_A,d;11:$PTR_A,u")"
grep -q "LAUNCH t=10 target=demo_game idx=0" <<< "$out" || { echo "$out" >&2; echo "error: 16a: pointer A did not launch at t=10" >&2; exit 1; }
[ "$(ptr_fb "$out")" = "$HASH1" ] || { echo "error: 16a: fb_fnv $(ptr_fb "$out"), want $HASH1" >&2; exit 1; }

# (b) the same through the SDL handler (dummy driver).
if [ "$ptr_have_sdl" = 1 ]; then
    out="$(ptr_run sdl b --ticks 40 --pointer-script "10:$PTR_A,d;11:$PTR_A,u")"
    grep -q "LAUNCH t=10 target=demo_game idx=0" <<< "$out" || { echo "$out" >&2; echo "error: 16b: SDL pointer A did not launch at t=10" >&2; exit 1; }
    [ "$(ptr_fb "$out")" = "$HASH1" ] || { echo "error: 16b: SDL fb_fnv $(ptr_fb "$out"), want $HASH1" >&2; exit 1; }
fi

# (c) pointer A and scripted A are interchangeable (two runs compared with each other).
ptr_ref="$(ptr_run headless c1 --ticks 40 --input "10:16,11:0")"
ptr_got="$(ptr_run headless c2 --ticks 40 --pointer-script "10:$PTR_A,d;11:$PTR_A,u")"
[ "$(echo "$ptr_ref" | grep '^LAUNCH ')" = "$(echo "$ptr_got" | grep '^LAUNCH ')" ] || { echo "error: 16c: LAUNCH lines differ" >&2; exit 1; }
[ "$(ptr_fb "$ptr_ref")" = "$(ptr_fb "$ptr_got")" ] || { echo "error: 16c: fb_fnv differs" >&2; exit 1; }

# (d) simultaneous input: --input holds Left while the pointer holds A, in the same tick.
out="$(ptr_run headless d --cart both_cart --ticks 10 --input "3:1" --pointer-script "3:$PTR_A,d")"
grep -q "BOTH" <<< "$out" || { echo "$out" >&2; echo "error: 16d: headless Left+pointer A never reached the cart together" >&2; exit 1; }
out="$(ptr_run headless d0 --cart both_cart --ticks 10 --input "3:1")"
if grep -q "BOTH" <<< "$out"; then echo "error: 16d: BOTH logged without the pointer" >&2; exit 1; fi
if [ "$ptr_have_sdl" = 1 ]; then
    out="$(ptr_run sdl d --cart both_cart --ticks 10 --input "3:1" --pointer-script "3:$PTR_A,d")"
    grep -q "BOTH" <<< "$out" || { echo "$out" >&2; echo "error: 16d: SDL Left+pointer A never reached the cart together" >&2; exit 1; }
fi

if [ "$ptr_have_sdl" = 1 ]; then
    # (e) MENU held outside the launcher returns to it (the 24-tick chord): two BOOT launcher lines.
    out="$(ptr_run sdl e --ticks 60 --pointer-script "10:$PTR_A,d;11:$PTR_A,u;20:$PTR_MENU,d;50:$PTR_MENU,u")"
    grep -q "LAUNCH t=10 target=demo_game idx=0" <<< "$out" || { echo "$out" >&2; echo "error: 16e: demo_game not launched" >&2; exit 1; }
    [ "$(echo "$out" | grep -c 'BOOT launcher')" = 2 ] || { echo "$out" >&2; echo "error: 16e: MENU hold did not return to the launcher" >&2; exit 1; }
    # (f) MENU held in the launcher itself never quits (its bits are dropped in the bootloader).
    out="$(ptr_run sdl f --ticks 60 --pointer-script "10:$PTR_MENU,d;50:$PTR_MENU,u")"
    grep -q "DONE cart=launcher ticks=60 " <<< "$out" || { echo "$out" >&2; echo "error: 16f: MENU in the launcher must not quit" >&2; exit 1; }
    # A short MENU tap in a cart does not return either.
    out="$(ptr_run sdl e2 --ticks 60 --pointer-script "10:$PTR_A,d;11:$PTR_A,u;20:$PTR_MENU,d;30:$PTR_MENU,u")"
    [ "$(echo "$out" | grep -c 'BOOT launcher')" = 1 ] || { echo "$out" >&2; echo "error: 16e: a short MENU tap must not return to the launcher" >&2; exit 1; }
fi

# (g) a pointer holding A draws exactly like --input 0:16 (the section-15 pressed golden).
out="$(win_run headless full 1080 1920 "" 5 "$TMP_DIR/win_ptr_g.ppm" --pointer-script "0:$PTR_A,d")"
[ "$(win_field "$out" win_fnv)" = "$WINDOW_GOLDENS_f1080_16" ] || { echo "error: 16g: pointer-held A win_fnv $(win_field "$out" win_fnv), want $WINDOW_GOLDENS_f1080_16" >&2; exit 1; }
# (h) a released pointer leaves nothing stuck: the unpressed golden.
out="$(win_run headless full 1080 1920 "" 5 "$TMP_DIR/win_ptr_h.ppm" --pointer-script "1:$PTR_A,d;2:$PTR_A,u")"
[ "$(win_field "$out" win_fnv)" = "$WINDOW_GOLDENS_f1080" ] || { echo "error: 16h: released pointer win_fnv $(win_field "$out" win_fnv), want $WINDOW_GOLDENS_f1080" >&2; exit 1; }

# An invalid --pointer-script exits 2 (headless and windowed).
for bad in "x" "1:2,3" "1:2,3,z" "1:a,3,d" "-1:2,3,d" "1:2,3,dd" "1:2,3,d;;2:1,1,u"; do
    set +e
    run_bin "$BIN" --headless --ticks 1 --pointer-script "$bad" >/dev/null 2>&1
    rc=$?
    set -e
    [ "$rc" = 2 ] || { echo "error: --pointer-script '$bad' exit $rc, want 2" >&2; exit 1; }
done

# 17. --dump-audio: deterministic offline PCM16 WAV/raw dump and AUDIO_DUMP FNV line.
AUDIO_SCRIPTS="$TMP_DIR/audio_scripts"
AUDIO_SAVES="$TMP_DIR/audio_saves"
mkdir -p "$AUDIO_SCRIPTS" "$AUDIO_SAVES"
cat > "$AUDIO_SCRIPTS/audio_cart.ember" << 'EOF'
global t_count: i64 = 0;
@on_tick
fn tick() -> void {
    if (t_count == 0) {
        tone(440, 440, 120);
    }
    t_count = t_count + 1;
}
EOF
aud_out1="$(unset EMBER_POCKET_FILTERS; EMBER_POCKET_AUDIO_RATE=48000 run_bin "$BIN" --headless --scripts-dir "$AUDIO_SCRIPTS" --saves-dir "$AUDIO_SAVES" --cart audio_cart --seed 42 --ticks 12 --dump-audio "$TMP_DIR/aud1.wav")"
aud_out2="$(unset EMBER_POCKET_FILTERS; EMBER_POCKET_AUDIO_RATE=48000 run_bin "$BIN" --headless --scripts-dir "$AUDIO_SCRIPTS" --saves-dir "$AUDIO_SAVES" --cart audio_cart --seed 42 --ticks 12 --dump-audio "$TMP_DIR/aud2.wav")"
aud_line1="$(echo "$aud_out1" | grep '^AUDIO_DUMP ')"
aud_line2="$(echo "$aud_out2" | grep '^AUDIO_DUMP ')"
[ -n "$aud_line1" ] || { echo "$aud_out1" >&2; echo "error: 17: missing AUDIO_DUMP line" >&2; exit 1; }
[ "$aud_line1" = "$aud_line2" ] || { echo "error: 17: AUDIO_DUMP mismatch: '$aud_line1' vs '$aud_line2'" >&2; exit 1; }
cmp -s "$TMP_DIR/aud1.wav" "$TMP_DIR/aud2.wav" || { echo "error: 17: WAV dumps are not byte-identical" >&2; exit 1; }
grep -q '^AUDIO_DUMP frames=9600 rate=48000 fnv32=0x[0-9a-f]\{8\}$' <<< "$aud_line1" || { echo "error: 17: unexpected AUDIO_DUMP format: $aud_line1" >&2; exit 1; }
[ "$(wc -c < "$TMP_DIR/aud1.wav")" = 19244 ] || { echo "error: 17: WAV size $(wc -c < "$TMP_DIR/aud1.wav"), want 19244" >&2; exit 1; }
[ "$(head -c 4 "$TMP_DIR/aud1.wav")" = "RIFF" ] || { echo "error: 17: WAV missing RIFF header" >&2; exit 1; }
[ "$(dd if="$TMP_DIR/aud1.wav" bs=1 skip=8 count=4 2>/dev/null)" = "WAVE" ] || { echo "error: 17: WAV missing WAVE tag" >&2; exit 1; }

# Bundled cart PCM16 FNV-32 goldens (console/tests/audio_dump_golden.txt).
# Pinned to EMBER_POCKET_AUDIO_RATE=48000 with EMBER_POCKET_FILTERS unset so host env vars cannot drift them.
# pocket_audio{,_dsp}.hpp still use platform libm (std::pow/log2/sin/cos/exp/log10/sqrt), so exact FNV match
# is enforced against the verified glibc 2.36 baseline; other libm versions must still match frames/rate/size
# and prove back-to-back determinism on the host.
GLIBC_VER="$(ldd --version 2>/dev/null | head -n 1 | grep -oE '[0-9]+\.[0-9]+$' || true)"
AUDIO_GOLDEN_FILE="$REPO_ROOT/console/tests/audio_dump_golden.txt"
[ -f "$AUDIO_GOLDEN_FILE" ] || { echo "error: 17: missing $AUDIO_GOLDEN_FILE" >&2; exit 1; }
AUDIO_GOLDEN_COUNT=0
while read -r g_cart g_ticks g_frames g_rate g_fnv g_fnv_243 _rest; do
    case "$g_cart" in ""|\#*) continue ;; esac
    [ -n "$g_ticks" ] && [ -n "$g_frames" ] && [ -n "$g_rate" ] && [ -n "$g_fnv" ] || {
        echo "error: 17: malformed golden row in $AUDIO_GOLDEN_FILE: '$g_cart $g_ticks $g_frames $g_rate $g_fnv'" >&2
        exit 1
    }
    g_src="$REPO_ROOT/console/carts/${g_cart}.ember"
    [ -f "$g_src" ] || { echo "error: 17: missing bundled cart $g_src" >&2; exit 1; }
    g_scripts="$TMP_DIR/audio_gold_scripts_${g_cart}"
    g_saves="$TMP_DIR/audio_gold_saves_${g_cart}"
    mkdir -p "$g_scripts" "$g_saves"
    cp "$g_src" "$g_scripts/"
    g_wav="$TMP_DIR/audio_gold_${g_cart}.wav"
    g_out="$(unset EMBER_POCKET_FILTERS; EMBER_POCKET_AUDIO_RATE="$g_rate" run_bin "$BIN" --headless \
        --scripts-dir "$g_scripts" --saves-dir "$g_saves" --cart "$g_cart" \
        --seed 42 --ticks "$g_ticks" --dump-audio "$g_wav")"
    g_line="$(echo "$g_out" | grep '^AUDIO_DUMP ')"
    g_expected_fnv="$g_fnv"
    if [ "$GLIBC_VER" = "2.43" ] && [ -n "$g_fnv_243" ]; then
        g_expected_fnv="$g_fnv_243"
    fi
    g_want="AUDIO_DUMP frames=$g_frames rate=$g_rate fnv32=$g_expected_fnv"
    grep -qE "^AUDIO_DUMP frames=${g_frames} rate=${g_rate} fnv32=0x[0-9a-f]{8}$" <<< "$g_line" || {
        echo "error: 17: audio golden $g_cart (ticks=$g_ticks): unexpected format '$g_line'" >&2
        exit 1
    }
    if [ "$g_line" != "$g_want" ]; then
        if [ "$GLIBC_VER" = "2.36" ] || { [ "$GLIBC_VER" = "2.43" ] && [ -n "$g_fnv_243" ]; }; then
            echo "error: 17: audio golden $g_cart (ticks=$g_ticks, glibc=$GLIBC_VER): got '$g_line', want '$g_want'" >&2
            exit 1
        fi
        g_wav2="$TMP_DIR/audio_gold_${g_cart}_2.wav"
        g_out2="$(unset EMBER_POCKET_FILTERS; EMBER_POCKET_AUDIO_RATE="$g_rate" run_bin "$BIN" --headless \
            --scripts-dir "$g_scripts" --saves-dir "$g_saves" --cart "$g_cart" \
            --seed 42 --ticks "$g_ticks" --dump-audio "$g_wav2")"
        g_line2="$(echo "$g_out2" | grep '^AUDIO_DUMP ')"
        [ "$g_line2" = "$g_line" ] || { echo "error: 17: audio golden $g_cart non-deterministic: '$g_line' vs '$g_line2'" >&2; exit 1; }
        echo "audio golden $g_cart: deterministic on glibc=${GLIBC_VER:-unknown} ($g_line; baseline 2.36: $g_fnv)"
    else
        echo "audio golden $g_cart: ok ($g_line)"
    fi
    g_want_sz=$((g_frames * 2 + 44))
    g_got_sz="$(wc -c < "$g_wav" | tr -d ' ')"
    [ "$g_got_sz" = "$g_want_sz" ] || { echo "error: 17: audio golden $g_cart WAV size $g_got_sz, want $g_want_sz" >&2; exit 1; }
    AUDIO_GOLDEN_COUNT=$((AUDIO_GOLDEN_COUNT + 1))
done < "$AUDIO_GOLDEN_FILE"
[ "$AUDIO_GOLDEN_COUNT" -ge 1 ] || { echo "error: 17: no golden rows found in $AUDIO_GOLDEN_FILE" >&2; exit 1; }

# .pcm writes raw LE PCM16 matching WAV payload and exact same AUDIO_DUMP fnv32.
aud_pcm_out="$(unset EMBER_POCKET_FILTERS; EMBER_POCKET_AUDIO_RATE=48000 run_bin "$BIN" --headless --scripts-dir "$AUDIO_SCRIPTS" --saves-dir "$AUDIO_SAVES" --cart audio_cart --seed 42 --ticks 12 --dump-audio "$TMP_DIR/aud1.pcm")"
aud_pcm_line="$(echo "$aud_pcm_out" | grep '^AUDIO_DUMP ')"
[ "$aud_pcm_line" = "$aud_line1" ] || { echo "error: 17: PCM vs WAV AUDIO_DUMP mismatch: '$aud_pcm_line' vs '$aud_line1'" >&2; exit 1; }
[ "$(wc -c < "$TMP_DIR/aud1.pcm")" = 19200 ] || { echo "error: 17: PCM size $(wc -c < "$TMP_DIR/aud1.pcm"), want 19200" >&2; exit 1; }
cmp -s "$TMP_DIR/aud1.pcm" <(tail -c +45 "$TMP_DIR/aud1.wav") || { echo "error: 17: PCM payload differs from WAV data chunk" >&2; exit 1; }

# --no-audio produces exact silence (different hash from the tone cart).
aud_mute_out="$(unset EMBER_POCKET_FILTERS; EMBER_POCKET_AUDIO_RATE=48000 run_bin "$BIN" --headless --no-audio --scripts-dir "$AUDIO_SCRIPTS" --saves-dir "$AUDIO_SAVES" --cart audio_cart --seed 42 --ticks 12 --dump-audio "$TMP_DIR/aud_mute.pcm")"
aud_mute_line="$(echo "$aud_mute_out" | grep '^AUDIO_DUMP ')"
[ "$aud_mute_line" != "$aud_line1" ] || { echo "error: 17: audio dump was silent (matched --no-audio)" >&2; exit 1; }
cmp -s "$TMP_DIR/aud_mute.pcm" <(head -c 19200 /dev/zero) || { echo "error: 17: --no-audio dump is not exact silence" >&2; exit 1; }

# EMBER_POCKET_AUDIO_RATE=44100 scales frames deterministically (12 * 735 = 8820).
aud_44k_out="$(EMBER_POCKET_AUDIO_RATE=44100 run_bin "$BIN" --headless --scripts-dir "$AUDIO_SCRIPTS" --saves-dir "$AUDIO_SAVES" --cart audio_cart --seed 42 --ticks 12 --dump-audio "$TMP_DIR/aud_44k.wav")"
aud_44k_line="$(echo "$aud_44k_out" | grep '^AUDIO_DUMP ')"
grep -q '^AUDIO_DUMP frames=8820 rate=44100 fnv32=0x[0-9a-f]\{8\}$' <<< "$aud_44k_line" || { echo "error: 17: unexpected 44.1k AUDIO_DUMP line: $aud_44k_line" >&2; exit 1; }

# --quiet suppresses AUDIO_DUMP line; --dump-audio without --headless exits 2.
aud_quiet_out="$(run_bin "$BIN" --headless --quiet --scripts-dir "$AUDIO_SCRIPTS" --saves-dir "$AUDIO_SAVES" --cart audio_cart --seed 42 --ticks 12 --dump-audio "$TMP_DIR/aud_q.pcm")"
if grep -q '^AUDIO_DUMP ' <<< "$aud_quiet_out"; then echo "error: 17: --quiet must suppress AUDIO_DUMP" >&2; exit 1; fi
set +e
run_bin "$BIN" --ticks 1 --dump-audio "$TMP_DIR/aud_bad.wav" >/dev/null 2>&1
rc=$?
set -e
[ "$rc" = 2 ] || { echo "error: 17: --dump-audio without --headless exit $rc, want 2" >&2; exit 1; }

echo "linux_console_headless: PASS (fb_fnv=$HASH1)"
