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
OUT1="$("$BIN" --headless --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_DIR" \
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

# Verify save file on disk matches ember-pocket-saves v1 JSON format.
test -f "$SAVES_DIR/demo_game.sav"
grep -q '"ember-pocket-saves"' "$SAVES_DIR/demo_game.sav"
grep -q '1337' "$SAVES_DIR/demo_game.sav"

# Verify PPM output exists and has P6 header (480x432 at 3x scale).
test -s "$TMP_DIR/frame1.ppm"
head -n 2 "$TMP_DIR/frame1.ppm" | grep -q "^P6$"
head -n 2 "$TMP_DIR/frame1.ppm" | grep -q "^480 432$"

# 5. Re-run directly into demo_game and verify save slot 0 is restored from disk.
OUT2="$("$BIN" --headless --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_DIR" \
    --cart demo_game --seed 42 --ticks 15)"
echo "$OUT2"
echo "$OUT2" | grep -q "BOOT demo_game"
echo "$OUT2" | grep -q "SAVE_LOADED"

# 6. Verify deterministic frame hash across identical runs.
HASH1="$(echo "$OUT1" | sed -n 's/.*fb_fnv=\([0-9a-f]\{8\}\).*/\1/p')"
SAVES_DIR2="$TMP_DIR/saves2"
mkdir -p "$SAVES_DIR2"
OUT3="$("$BIN" --headless --scripts-dir "$SCRIPTS_DIR" --saves-dir "$SAVES_DIR2" \
    --seed 42 --ticks 40 --input "10:16,11:0")"
HASH3="$(echo "$OUT3" | sed -n 's/.*fb_fnv=\([0-9a-f]\{8\}\).*/\1/p')"
if [ -z "$HASH1" ] || [ "$HASH1" != "$HASH3" ]; then
    echo "error: non-deterministic frame hash ($HASH1 vs $HASH3)" >&2
    exit 1
fi

# 7. Verify booting an embedded cart works cleanly without --scripts-dir.
OUT4="$("$BIN" --headless --saves-dir "$SAVES_DIR2" --cart hello --seed 42 --ticks 20)"
echo "$OUT4"
echo "$OUT4" | grep -q "BOOT hello"
echo "$OUT4" | grep -q "DONE cart=hello ticks=20"

echo "linux_console_headless: PASS (fb_fnv=$HASH1)"
