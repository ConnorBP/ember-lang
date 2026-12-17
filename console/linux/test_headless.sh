#!/usr/bin/env bash
# console/linux/test_headless.sh - End-to-end headless test for ember_pocket_native.
# Verifies scripts/ discovery, BMP icon decoding, cart_launch handoff, disk-backed saves,
# PPM frame dump, determinism, and embedded cart boot without requiring SDL2 or a display.
set -euo pipefail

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

TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/ember_linux_test.XXXXXX")"
trap 'rm -rf "$TMP_DIR"' EXIT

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

echo "$OUT1" | grep -q "BOOT launcher"
echo "$OUT1" | grep -q "CATALOG_OK"
echo "$OUT1" | grep -q "ICON_OK"
echo "$OUT1" | grep -q "LAUNCH_REQ"
echo "$OUT1" | grep -q "LAUNCH t=10 target=demo_game idx=0"
echo "$OUT1" | grep -q "BOOT demo_game"
echo "$OUT1" | grep -q "SAVE_WRITTEN"
echo "$OUT1" | grep -q "DONE cart=demo_game ticks=40 launches=1"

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
head -n 2 "$TMP_DIR/frame1.ppm" | grep -q "^P6$"
head -n 2 "$TMP_DIR/frame1.ppm" | grep -q "^480 432$"

# 5. Re-run directly into demo_game and verify save slot 0 is restored from disk.
OUT2="$(run_bin "$BIN" --headless --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_DIR" \
    --cart demo_game --seed 42 --ticks 15)"
echo "$OUT2"
echo "$OUT2" | grep -q "BOOT demo_game"
echo "$OUT2" | grep -q "SAVE_LOADED"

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
echo "$OUT4" | grep -q "BOOT hello"
echo "$OUT4" | grep -q "DONE cart=hello ticks=20"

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
echo "$OUT5" | grep -q "SAVE_LOADED"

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
echo "$OUT6" | grep -q "BOOT launcher"
echo "$OUT6" | grep -qE "DONE cart=launcher ticks=5 launches=0 catalog=[1-9][0-9]*"

# 12. Verify repo console/carts/ resolves flat bundled carts over unbundled source directories.
REPO_ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
if [ -f "$REPO_ROOT/console/carts/homefire.ember" ]; then
    OUT7="$(run_bin "$BIN" --headless --scripts-dir "$REPO_ROOT/console/carts" --saves-dir "$SAVES_DIR2" \
        --cart homefire --seed 42 --ticks 10)"
    echo "$OUT7"
    echo "$OUT7" | grep -q "BOOT homefire"
    echo "$OUT7" | grep -q "DONE cart=homefire ticks=10"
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
if echo "$SDL_OUT" | grep -q "built without SDL2"; then
    echo "SDL2 smoke test skipped (headless-only build)"
else
    if [ "$SDL_RC" -ne 0 ]; then
        echo "$SDL_OUT" >&2
        echo "error: SDL2 dummy smoke test failed (rc=$SDL_RC)" >&2
        exit 1
    fi
    echo "$SDL_OUT"
    echo "$SDL_OUT" | grep -q "BOOT launcher"
    echo "$SDL_OUT" | grep -q "LAUNCH t=10 target=demo_game idx=0"
    echo "$SDL_OUT" | grep -q "DONE cart=demo_game ticks=40 launches=1"
    SDL_HASH="$(echo "$SDL_OUT" | sed -n 's/.*fb_fnv=\([0-9a-f]\{8\}\).*/\1/p')"
    if [ "$SDL_HASH" != "$HASH1" ]; then
        echo "error: SDL2 frame hash ($SDL_HASH) differed from headless ($HASH1)" >&2
        exit 1
    fi
    test -s "$TMP_DIR/sdl_frame.ppm"
    head -n 2 "$TMP_DIR/sdl_frame.ppm" | grep -q "^480 432$"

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
    head -n 2 "$TMP_DIR/sdl_sigterm.ppm" | grep -q "^480 432$"
fi

# 14. Verify PortMaster staging script produces a valid package layout.
if [ -f "$REPO_ROOT/tools/package_portmaster.sh" ]; then
    PM_STAGE="$TMP_DIR/pm_stage"
    bash "$REPO_ROOT/tools/package_portmaster.sh" --stage-only --bin "$BIN" --out "$PM_STAGE" >/dev/null
    bash -n "$PM_STAGE/Ember Pocket.sh"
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
    echo "$OUT_PM" | grep -q "BOOT launcher"
    echo "$OUT_PM" | grep -q "catalog=14"
fi

echo "linux_console_headless: PASS (fb_fnv=$HASH1)"
