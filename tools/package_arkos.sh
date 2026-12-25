#!/usr/bin/env bash
# tools/package_arkos.sh - write the installable Ember Pocket folder for ArkOS (RK3326 handhelds: R36S, RG36 ..., 640x480).
#
#   tools/package_arkos.sh --bin ember_pocket_native (--out PORTS_DIR | --zip FILE) [--market-url URL] [--carts-dir DIR]
#
# --bin   the AARCH64 program built against the old glibc (cmake -DCMAKE_TOOLCHAIN_FILE=console/linux/toolchain-aarch64-rk3326-oldglibc.cmake,
#         tools/build_handheld_runtime.sh does it). It is refused when it is not an AArch64 ELF or needs a glibc newer than 2.28.
# --out   the ports folder of the card (or a folder to copy there). It may already hold an installation: this is the UPDATE. What is written:
#           Ember Pocket.sh, emberpocket/{ember_pocket_native, README.txt, port.json, THIRD_PARTY_NOTICES.txt, scripts/<games>},
#           images/ember_pocket.png and the entry "Ember Pocket" in gamelist.xml (added when missing, a foreign entry stays, a file
#           without a gamelist is created).
#         What is never touched: emberpocket/saves/, every *.sav and *.epsav, emberpocket/ember.conf, games the script does not ship,
#         other entries of gamelist.xml. Nothing is deleted.
# --zip   the same, as a zip made from a fresh staging folder (never from an existing card).
# Both may be given. --carts-dir defaults to console/carts. Needs: bash, python3, zip (only for --zip).
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$REPO_ROOT/tools/arkos"
BIN=""; OUT=""; ZIP=""; CARTS="$REPO_ROOT/console/carts"
MARKET_URL="https://ember.segfault.site/api/v1"
usage() { sed -n '2,19p' "$0" | sed 's/^# \{0,1\}//'; }
while [ $# -gt 0 ]; do
    case "$1" in
        --bin) BIN="${2:-}"; shift 2 ;;
        --out) OUT="${2:-}"; shift 2 ;;
        --zip) ZIP="${2:-}"; shift 2 ;;
        --market-url) MARKET_URL="${2:-}"; shift 2 ;;
        --carts-dir) CARTS="${2:-}"; shift 2 ;;
        --help|-h) usage; exit 0 ;;
        *) echo "error: unknown argument '$1'" >&2; usage >&2; exit 2 ;;
    esac
done
[ -f "$BIN" ] || { echo "error: --bin must be an existing ember_pocket_native" >&2; exit 2; }
[ -n "$OUT" ] || [ -n "$ZIP" ] || { echo "error: give --out PORTS_DIR and/or --zip FILE" >&2; exit 2; }
[ -d "$CARTS" ] || { echo "error: no carts folder $CARTS" >&2; exit 2; }
for f in "Ember Pocket.sh" README.txt ember_pocket.png gamelist_entry.xml; do [ -f "$SRC/$f" ] || { echo "error: missing $SRC/$f" >&2; exit 1; }; done

# The program: an AArch64 ELF (magic, 64 bit, little endian, machine 0xb7) of a plausible size, and not newer than glibc 2.28.
hdr="$(head -c 20 "$BIN" | od -An -tx1 | tr -d ' \n')"
case "$hdr" in
    7f454c46020101*b700) ;;
    *) echo "error: $BIN is not an AArch64 ELF program (the handhelds need the aarch64 build)" >&2; exit 1 ;;
esac
size="$(wc -c < "$BIN")"
[ "$size" -ge 1000000 ] || { echo "error: $BIN is only $size bytes: not a whole ember_pocket_native" >&2; exit 1; }
if command -v readelf >/dev/null 2>&1; then
    maxg="$(readelf -V "$BIN" 2>/dev/null | grep -oE 'GLIBC_[0-9]+\.[0-9]+(\.[0-9]+)?' | sed 's/GLIBC_//' | sort -V | tail -1 || true)"
    if [ -n "$maxg" ] && [ "$(printf '%s\n%s\n' 2.28 "$maxg" | sort -V | tail -1)" != 2.28 ]; then
        echo "error: $BIN needs GLIBC_$maxg (newer than 2.28): build with toolchain-aarch64-rk3326-oldglibc.cmake" >&2
        exit 1
    fi
fi

# put_file SRC DEST: copy through a temporary name, so a card pulled out half way never holds a cut file under a real name
put_file() {
    local tmp="$2.part"
    cp "$1" "$tmp" && mv -f "$tmp" "$2"
}

# stage_into DIR: write everything the package holds into DIR (new or existing)
stage_into() {
    local d="$1"
    mkdir -p "$d/emberpocket/scripts" "$d/emberpocket/saves" "$d/images"
    sed "s|__DEFAULT_MARKET_URL__|${MARKET_URL}|g" "$SRC/Ember Pocket.sh" > "$d/Ember Pocket.sh.part"
    chmod 755 "$d/Ember Pocket.sh.part"
    bash -n "$d/Ember Pocket.sh.part"
    mv -f "$d/Ember Pocket.sh.part" "$d/Ember Pocket.sh"
    put_file "$BIN" "$d/emberpocket/ember_pocket_native"; chmod 755 "$d/emberpocket/ember_pocket_native"
    put_file "$SRC/README.txt" "$d/emberpocket/README.txt"
    put_file "$REPO_ROOT/THIRD_PARTY_NOTICES.txt" "$d/emberpocket/THIRD_PARTY_NOTICES.txt"
    put_file "$SRC/ember_pocket.png" "$d/images/ember_pocket.png"
    cat > "$d/emberpocket/port.json.part" <<'JSON'
{
  "version": 3,
  "name": "emberpocket.zip",
  "items": ["Ember Pocket.sh", "emberpocket/"],
  "items_opt": [],
  "attr": {
    "title": "Ember Pocket",
    "porter": ["Ember Language Project"],
    "desc": "Ember Pocket, a small fantasy console with its own games in one launcher. More games go into emberpocket/scripts.",
    "inst": "Copy Ember Pocket.sh and emberpocket/ into the ports folder, then refresh the game list.",
    "genres": ["action", "adventure", "puzzle", "arcade"],
    "image": null, "rtr": true, "exp": false, "runtime": null, "reqs": ["power"], "arch": ["aarch64"]
  }
}
JSON
    python3 -I -c 'import json,sys; json.load(open(sys.argv[1]))' "$d/emberpocket/port.json.part"
    mv -f "$d/emberpocket/port.json.part" "$d/emberpocket/port.json"
    # the games: .ember and .bmp files, and a cart folder's icon.bmp as NAME.bmp; never a save
    local f n
    for f in "$CARTS"/*.ember "$CARTS"/*.bmp; do [ -f "$f" ] && put_file "$f" "$d/emberpocket/scripts/$(basename "$f")"; done
    for f in "$CARTS"/*/icon.bmp; do
        [ -f "$f" ] || continue
        n="$(basename "$(dirname "$f")")"
        put_file "$f" "$d/emberpocket/scripts/$n.bmp"
    done
    merge_gamelist "$d/gamelist.xml"
}

# merge_gamelist FILE: add the entry "Ember Pocket" when it is not there; a foreign file stays as it is, apart from the one added node
merge_gamelist() {
    python3 -I - "$1" "$SRC/gamelist_entry.xml" <<'PY'
import os, sys
import xml.dom.minidom as md
path, entry_path = sys.argv[1], sys.argv[2]
entry = open(entry_path, encoding='utf-8').read().rstrip('\n') + '\n'
md.parseString('<gameList>' + entry + '</gameList>')                 # the entry itself is well formed
if not os.path.exists(path):
    text = '<?xml version="1.0"?>\n<gameList>\n' + entry + '</gameList>\n'
else:
    text = open(path, encoding='utf-8', errors='surrogateescape').read()
    md.parseString(text.encode('utf-8', 'surrogateescape'))          # a broken file is refused, not overwritten
    if '<path>./Ember Pocket.sh</path>' in text:
        sys.exit(0)
    i = text.rfind('</gameList>')
    if i < 0:
        print('error: ' + path + ' has no </gameList>', file=sys.stderr); sys.exit(1)
    text = text[:i] + entry + text[i:]
md.parseString(text.encode('utf-8', 'surrogateescape'))
tmp = path + '.part'
with open(tmp, 'w', encoding='utf-8', errors='surrogateescape') as f:
    f.write(text)
os.replace(tmp, path)
PY
}

if [ -n "$OUT" ]; then
    stage_into "$OUT"
    echo "ports folder written: $OUT"
fi
if [ -n "$ZIP" ]; then
    command -v zip >/dev/null 2>&1 || { echo "error: 'zip' not found" >&2; exit 1; }
    stage="$(mktemp -d "${TMPDIR:-/tmp}/ember_arkos_stage.XXXXXX")"
    stage_into "$stage"
    mkdir -p "$(dirname "$ZIP")"
    zipabs="$(cd "$(dirname "$ZIP")" && pwd)/$(basename "$ZIP")"
    rm -f "$zipabs"
    (cd "$stage" && zip -qrX "$zipabs" "Ember Pocket.sh" emberpocket images gamelist.xml)
    unzip -tq "$zipabs" >/dev/null
    echo "zip: $zipabs (staged in $stage, which is left in place: this script deletes no folders)"
fi
