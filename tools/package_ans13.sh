#!/usr/bin/env bash
# tools/package_ans13.sh - stage and zip the Ember Pocket port for the Gaminja ANS13 (RK3326, 720x720) and other RK3326 handhelds
# whose firmware has an OLD glibc (ArkOS / R36S clones, EmuELEC-style images).
#
# It never deletes anything recursively: the staging directory must not exist yet (or be empty). Use a fresh path.
#
# Build the binary first with the old-glibc toolchain (glibc 2.28 sysroot):
#   cmake -G Ninja -DCMAKE_TOOLCHAIN_FILE=console/linux/toolchain-aarch64-rk3326-oldglibc.cmake -DCMAKE_BUILD_TYPE=Release \
#         -DEMBER_BUILD_VST3=OFF -DEMBER_BUILD_LINUX_CONSOLE=ON -DEMBER_JIT_LEVEL_DEFAULT=2 -B build_ans13 && cmake --build build_ans13 --target ember_pocket_native
#
# Usage:
#   tools/package_ans13.sh --bin build_ans13/ember_pocket_native [--stage DIR] [--out dist-ans13/ember-pocket-ans13.zip] [--layout flat|emuelec]
#
# --layout flat (default): the zip holds exactly what to copy into the SD card's ports folder (ArkOS / PortMaster style):
#   Ember Pocket.sh, Ember Pocket Probe.sh, emberpocket/{ember_pocket_native, scripts/, saves/, gamecontrollerdb.txt,
#   emberpocket.gptk, ans13_probe.sh, pad_lib.sh, es_restore.sh, README.txt, port.json}
# --layout emuelec (the real ANS13, EmuELEC 4.7): the same files, laid out for the roms partition (/storage/roms), unzip there:
#   ports_scripts/Ember Pocket.sh, ports_scripts/Ember Pocket Probe.sh, ports/emberpocket/...
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$REPO_ROOT/tools/ans13"
BIN_PATH=""
STAGE_DIR=""
OUT_PATH="$REPO_ROOT/dist-ans13/ember-pocket-ans13.zip"
MARKET_URL="https://ember.segfault.site/api/v1"
LAYOUT="flat"

usage() { sed -n '2,24p' "$0" | sed 's/^# \{0,1\}//'; }

while [ $# -gt 0 ]; do
    case "$1" in
        --bin) BIN_PATH="${2:-}"; shift 2 ;;
        --stage) STAGE_DIR="${2:-}"; shift 2 ;;
        --out) OUT_PATH="${2:-}"; shift 2 ;;
        --layout) LAYOUT="${2:-}"; shift 2 ;;
        --market-url) MARKET_URL="${2:-}"; shift 2 ;;
        --help|-h) usage; exit 0 ;;
        *) echo "error: unknown argument '$1'" >&2; usage >&2; exit 2 ;;
    esac
done

case "$LAYOUT" in flat|emuelec) ;; *) echo "error: --layout must be flat or emuelec" >&2; exit 2 ;; esac
if [ -z "$BIN_PATH" ] || [ ! -f "$BIN_PATH" ]; then
    echo "error: --bin must point to an existing ember_pocket_native binary" >&2
    exit 2
fi
command -v zip >/dev/null 2>&1 || { echo "error: 'zip' not found" >&2; exit 1; }
for f in "Ember Pocket.sh" "Ember Pocket Probe.sh" ans13_probe.sh pad_lib.sh es_restore.sh gamecontrollerdb.txt emberpocket.gptk README.txt; do
    [ -f "$SRC/$f" ] || { echo "error: missing $SRC/$f" >&2; exit 1; }
done

# The ELF must be aarch64 and must not need a glibc newer than the 2.28 the sysroot provides.
if command -v readelf >/dev/null 2>&1; then
    readelf -h "$BIN_PATH" | grep -qi 'AArch64' || { echo "error: $BIN_PATH is not an AArch64 ELF (use the old-glibc build)" >&2; exit 1; }
    MAXG="$(readelf -V "$BIN_PATH" 2>/dev/null | grep -oE 'GLIBC_[0-9]+\.[0-9]+(\.[0-9]+)?' | sed 's/GLIBC_//' | sort -V | tail -1 || true)"
    if [ -n "$MAXG" ] && [ "$(printf '%s\n%s\n' "2.28" "$MAXG" | sort -V | tail -1)" != "2.28" ]; then
        echo "error: $BIN_PATH needs GLIBC_$MAXG (> 2.28): build with toolchain-aarch64-rk3326-oldglibc.cmake" >&2
        exit 1
    fi
    echo "binary: aarch64, highest GLIBC_ needed: ${MAXG:-none}"
fi

if [ -z "$STAGE_DIR" ]; then
    STAGE_DIR="$(mktemp -d "${TMPDIR:-/tmp}/ember_ans13_stage.XXXXXX")"
elif [ -e "$STAGE_DIR" ] && [ -n "$(ls -A "$STAGE_DIR" 2>/dev/null)" ]; then
    echo "error: staging dir '$STAGE_DIR' is not empty; give a fresh path (this script never deletes directories)" >&2
    exit 1
fi
mkdir -p "$STAGE_DIR"
if [ "$LAYOUT" = emuelec ]; then
    SCRIPT_DIR="$STAGE_DIR/ports_scripts"; PORT_DIR="$STAGE_DIR/ports/emberpocket"
    mkdir -p "$SCRIPT_DIR"
else
    SCRIPT_DIR="$STAGE_DIR"; PORT_DIR="$STAGE_DIR/emberpocket"
fi
mkdir -p "$PORT_DIR/scripts" "$PORT_DIR/saves"

cp "$BIN_PATH" "$PORT_DIR/ember_pocket_native"
chmod 755 "$PORT_DIR/ember_pocket_native"

# Carts and icons, the same selection as tools/package_portmaster.sh.
CARTS_SRC="$REPO_ROOT/console/carts"
for f in "$CARTS_SRC"/*.ember "$CARTS_SRC"/*.bmp; do
    [ -f "$f" ] && cp "$f" "$PORT_DIR/scripts/"
done
for d in "$CARTS_SRC"/*/; do
    [ -d "$d" ] || continue
    [ -f "$d/icon.bmp" ] && cp "$d/icon.bmp" "$PORT_DIR/scripts/$(basename "$d").bmp"
done

# Launcher (market URL baked in), probe launcher, helper files.
sed "s|__DEFAULT_MARKET_URL__|${MARKET_URL}|g" "$SRC/Ember Pocket.sh" > "$SCRIPT_DIR/Ember Pocket.sh"
cp "$SRC/Ember Pocket Probe.sh" "$SCRIPT_DIR/Ember Pocket Probe.sh"
cp "$SRC/ans13_probe.sh" "$SRC/pad_lib.sh" "$SRC/es_restore.sh" "$SRC/gamecontrollerdb.txt" "$SRC/emberpocket.gptk" "$SRC/README.txt" "$PORT_DIR/"
cp "$REPO_ROOT/THIRD_PARTY_NOTICES.txt" "$PORT_DIR/"
chmod 755 "$SCRIPT_DIR/Ember Pocket.sh" "$SCRIPT_DIR/Ember Pocket Probe.sh" "$PORT_DIR/ans13_probe.sh" "$PORT_DIR/pad_lib.sh" "$PORT_DIR/es_restore.sh"
bash -n "$SCRIPT_DIR/Ember Pocket.sh"
bash -n "$SCRIPT_DIR/Ember Pocket Probe.sh"
bash -n "$PORT_DIR/ans13_probe.sh"
bash -n "$PORT_DIR/pad_lib.sh"
bash -n "$PORT_DIR/es_restore.sh"

cat > "$PORT_DIR/port.json" << 'JSON'
{
  "version": 3,
  "name": "emberpocket.zip",
  "items": [
    "Ember Pocket.sh",
    "Ember Pocket Probe.sh",
    "emberpocket/"
  ],
  "items_opt": [],
  "attr": {
    "title": "Ember Pocket",
    "porter": [
      "Ember Language Project"
    ],
    "desc": "Ember Pocket retro fantasy console with built-in Ember bootloader and drop-in scripts/ games (Gaminja ANS13 build: glibc 2.28, 720x720).",
    "inst": "Copy Ember Pocket.sh and Ember Pocket Probe.sh into ports_scripts (EmuELEC) or the ports folder, and emberpocket/ into the ports folder (roms/ports or /storage/roms/ports), then refresh the game list.",
    "genres": ["action", "adventure", "puzzle", "arcade"],
    "image": null,
    "rtr": true,
    "exp": false,
    "runtime": null,
    "reqs": ["power"],
    "arch": ["aarch64"]
  }
}
JSON
python3 -m json.tool "$PORT_DIR/port.json" >/dev/null

mkdir -p "$(dirname "$OUT_PATH")"
OUT_ABS="$(cd "$(dirname "$OUT_PATH")" && pwd)/$(basename "$OUT_PATH")"
rm -f "$OUT_ABS"
if [ "$LAYOUT" = emuelec ]; then
    (cd "$STAGE_DIR" && zip -qr "$OUT_ABS" ports_scripts ports)
else
    (cd "$STAGE_DIR" && zip -qr "$OUT_ABS" "Ember Pocket.sh" "Ember Pocket Probe.sh" emberpocket)
fi
unzip -tq "$OUT_ABS" >/dev/null
echo "staged: $STAGE_DIR"
echo "zip:    $OUT_ABS"
