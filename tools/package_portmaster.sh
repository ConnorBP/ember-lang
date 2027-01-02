#!/usr/bin/env bash
# tools/package_portmaster.sh - Package Ember Pocket for PortMaster (RK3326 ArkOS / ROCKNIX).
#
# Target handhelds:
#   - R36S / RGB20S / RG351MP (RK3326 aarch64, 640x480 4:3 -> crisp 3x integer 480x432)
#   - ANS13 / RGB30 / R36S Plus (RK3326/RK3566 aarch64, 720x720 1:1 -> crisp 4x integer 640x576)
#
# Usage:
#   tools/package_portmaster.sh --bin <path/to/ember_pocket_native> [--out <ember-pocket-portmaster.zip>]
#   tools/package_portmaster.sh --stage-only --bin <path/to/ember_pocket_native> --out <staging-dir>
set -euo pipefail

REPO_ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN_PATH=""
OUT_PATH="$REPO_ROOT/ember-pocket-portmaster.zip"
MARKET_URL="https://ember.segfault.site/api/v1"
STAGE_ONLY=0

usage() {
    cat << 'EOF'
Usage: tools/package_portmaster.sh --bin <ember_pocket_native> [options]

Options:
  --bin PATH        Path to the compiled aarch64 (or native) ember_pocket_native binary (required)
  --out PATH        Output zip path (default: ./ember-pocket-portmaster.zip) or dir if --stage-only
  --market-url URL  Default Cart Market API base URL for Ember Pocket.sh (default: https://ember.segfault.site/api/v1; pass "" to omit)
  --stage-only      Populate the staging directory without creating a zip archive
  --help            Show this help
EOF
}

while [ $# -gt 0 ]; do
    case "$1" in
        --bin)
            BIN_PATH="${2:-}"
            shift 2
            ;;
        --out)
            OUT_PATH="${2:-}"
            shift 2
            ;;
        --market-url)
            MARKET_URL="${2:-}"
            shift 2
            ;;
        --stage-only)
            STAGE_ONLY=1
            shift
            ;;
        --help|-h)
            usage
            exit 0
            ;;
        *)
            echo "error: unknown argument '$1'" >&2
            usage >&2
            exit 2
            ;;
    esac
done

if [ -z "$BIN_PATH" ] || [ ! -f "$BIN_PATH" ]; then
    echo "error: --bin must point to an existing ember_pocket_native binary" >&2
    exit 2
fi

if [ -n "$MARKET_URL" ]; then
    python3 -I - "$MARKET_URL" <<'PY' || exit 2
import re, sys
u = sys.argv[1]
if not re.fullmatch(r'https?://[A-Za-z0-9._:/-]+', u):
    sys.stderr.write('error: --market-url must be an http(s) URL without shell/query characters\n')
    sys.exit(2)
PY
fi

if [ "$STAGE_ONLY" -eq 1 ]; then
    STAGE_DIR="$OUT_PATH"
    mkdir -p "$STAGE_DIR"
else
    STAGE_DIR="$(mktemp -d "${TMPDIR:-/tmp}/ember_pm_stage.XXXXXX")"
    trap 'rm -rf "$STAGE_DIR"' EXIT
fi

PORT_DIR="$STAGE_DIR/emberpocket"
mkdir -p "$PORT_DIR/scripts" "$PORT_DIR/saves"

# 1. Copy the native binary.
cp "$BIN_PATH" "$PORT_DIR/ember_pocket_native"
chmod 755 "$PORT_DIR/ember_pocket_native"
cp "$REPO_ROOT/THIRD_PARTY_NOTICES.txt" "$PORT_DIR/"

# 2. Populate scripts/ with shipped Ember carts and BMP icons.
CARTS_SRC="$REPO_ROOT/console/carts"
if [ -d "$CARTS_SRC" ]; then
    for f in "$CARTS_SRC"/*.ember; do
        [ -f "$f" ] || continue
        cp "$f" "$PORT_DIR/scripts/"
    done
    for f in "$CARTS_SRC"/*.bmp; do
        [ -f "$f" ] || continue
        cp "$f" "$PORT_DIR/scripts/"
    done
    for d in "$CARTS_SRC"/*/; do
        [ -d "$d" ] || continue
        name="$(basename "$d")"
        if [ -f "$d/icon.bmp" ]; then
            cp "$d/icon.bmp" "$PORT_DIR/scripts/${name}.bmp"
        fi
    done
fi

# 3. Write PortMaster top-level launcher script ("Ember Pocket.sh").
cat > "$STAGE_DIR/Ember Pocket.sh" << 'EOF'
#!/bin/bash

XDG_DATA_HOME=${XDG_DATA_HOME:-$HOME/.local/share}

if [ -d "/opt/system/Tools/PortMaster/" ]; then
  controlfolder="/opt/system/Tools/PortMaster"
elif [ -d "/opt/tools/PortMaster/" ]; then
  controlfolder="/opt/tools/PortMaster"
elif [ -d "$XDG_DATA_HOME/PortMaster/" ]; then
  controlfolder="$XDG_DATA_HOME/PortMaster"
else
  controlfolder="/roms/ports/PortMaster"
fi

source "$controlfolder/control.txt"
[ -f "${controlfolder}/mod_${CFW_NAME}.txt" ] && source "${controlfolder}/mod_${CFW_NAME}.txt"

get_controls

GAMEDIR="/$directory/ports/emberpocket"
cd "$GAMEDIR"

> "$GAMEDIR/log.txt" && exec > >(tee "$GAMEDIR/log.txt") 2>&1

export SDL_GAMECONTROLLERCONFIG="$sdl_controllerconfig"

$ESUDO chmod 755 "$GAMEDIR/ember_pocket_native"

MARKET_ARGS=()
EMBER_MARKET_URL="${EMBER_MARKET_URL:-__DEFAULT_MARKET_URL__}"
if [ -n "$EMBER_MARKET_URL" ]; then
  MARKET_ARGS+=(--market-url "$EMBER_MARKET_URL")
fi

BORDER="${EMBER_POCKET_BORDER:-handheld}"
LOOK="${EMBER_POCKET_DISPLAY:-soft}"
STATUS="${EMBER_POCKET_STATUS:-on}"
# A typo must not stop the port from starting (the binary exits 2 on a bad --display or --status): fall back to the defaults.
case "$STATUS" in on|off) ;; *) echo "warning: ignoring EMBER_POCKET_STATUS='$STATUS' (expected on or off)" >&2; STATUS=on ;; esac
case "$LOOK" in off|crisp|soft|glow) ;; *) echo "warning: ignoring EMBER_POCKET_DISPLAY='$LOOK' (expected off, crisp, soft or glow)" >&2; LOOK=soft ;; esac

# The border and the look are passed only when the variable is set: the player's own choices on the program's settings screen are kept in
# saves/settings.txt, and the command line would win over that file. Without them the program takes the stored choice, else handheld and soft.
BORDER_ARGS=(); if [ -n "${EMBER_POCKET_BORDER:-}" ]; then BORDER_ARGS=(--border "$BORDER"); fi
LOOK_ARGS=(); if [ -n "${EMBER_POCKET_DISPLAY:-}" ]; then LOOK_ARGS=(--display "$LOOK"); fi

# emberpocket/ember.conf, a setting a line, is READ, never run, and only EMBER_JIT_LEVEL=0, 1 or 2 counts here: how the machine code of the games is
# written (0: the careful way, slower). A file written on a PC (CR LF line ends, a BOM) is fine.
if [ -f "$GAMEDIR/ember.conf" ]; then
  LEVEL="$(tr -d '\r' < "$GAMEDIR/ember.conf" | sed -n -e '1s/^\xef\xbb\xbf//' -e 's/^[[:space:]]*EMBER_JIT_LEVEL[[:space:]]*=[[:space:]]*\([012]\)[[:space:]]*$/\1/p' | tail -n 1)"
  if [ -n "$LEVEL" ]; then export EMBER_JIT_LEVEL="$LEVEL"; echo "ember.conf: EMBER_JIT_LEVEL=$LEVEL"; fi
fi

pm_platform_helper "$GAMEDIR/ember_pocket_native"
"$GAMEDIR/ember_pocket_native" \
  --fullscreen \
  "${BORDER_ARGS[@]}" \
  "${LOOK_ARGS[@]}" \
  --status "$STATUS" \
  --scripts-dir "$GAMEDIR/scripts" \
  --saves-dir "$GAMEDIR/saves" \
  "${MARKET_ARGS[@]}"

pm_finish
EOF
python3 -I - "$STAGE_DIR/Ember Pocket.sh" "$MARKET_URL" <<'PY'
import sys
path, market = sys.argv[1], sys.argv[2]
data = open(path, 'rb').read().replace(b'__DEFAULT_MARKET_URL__', market.encode('utf-8'))
open(path, 'wb').write(data)
PY
chmod 755 "$STAGE_DIR/Ember Pocket.sh"

# 4. Write PortMaster metadata (port.json).
cat > "$PORT_DIR/port.json" << 'EOF'
{
  "version": 3,
  "name": "emberpocket.zip",
  "items": [
    "Ember Pocket.sh",
    "emberpocket/"
  ],
  "items_opt": [],
  "attr": {
    "title": "Ember Pocket",
    "porter": [
      "Ember Language Project"
    ],
    "desc": "Ember Pocket retro fantasy console with built-in Ember bootloader and drop-in scripts/ games.",
    "inst": "Copy Ember Pocket.sh and emberpocket/ into your ports folder. Drop additional .ember carts and optional .bmp icons into emberpocket/scripts/.",
    "genres": [
      "action",
      "adventure",
      "puzzle",
      "arcade"
    ],
    "image": null,
    "rtr": true,
    "exp": false,
    "runtime": null,
    "reqs": [
      "power"
    ],
    "arch": [
      "aarch64"
    ]
  }
}
EOF

# 5. Write quick on-device README.
cat > "$PORT_DIR/README.txt" << 'EOF'
Ember Pocket for Linux Handhelds (PortMaster)
=============================================

Controls:
  D-Pad / Left Stick : Move
  A (South)          : Action / Launch selected game
  B (East)           : Back / Secondary action
  Start              : Start / Pause
  Select             : Select
  Select + Start     : Hold briefly to return to the Ember Bootloader
                       (hold again in the bootloader to exit)

Adding Games:
  Copy any <game>.ember file (and optional <game>.bmp icon, up to 32x32)
  into emberpocket/scripts/. It appears automatically in the bootloader.

Saves:
  Stored beside the games in emberpocket/scripts/: <game>.epsav, and for the block games <game>.epw* and <game>.epr* files.
  Saves of the games built into the program lie in emberpocket/saves/builtin/. Keep these folders when you replace or back up.

A game closes by itself or shows faults it has nowhere else?
  Make a text file emberpocket/ember.conf with the line
    EMBER_JIT_LEVEL=0
  The games then run with the careful machine code: slower, the same games. Delete the file to go back. (A game that crashed once is
  started that way by itself.)
EOF

if [ "$STAGE_ONLY" -eq 1 ]; then
    echo "PortMaster staging directory ready: $STAGE_DIR"
    exit 0
fi

if ! command -v zip >/dev/null 2>&1; then
    echo "error: 'zip' command not found; install zip or use --stage-only" >&2
    exit 1
fi

mkdir -p "$(dirname "$OUT_PATH")"
OUT_ABS="$(cd "$(dirname "$OUT_PATH")" && pwd)/$(basename "$OUT_PATH")"
rm -f "$OUT_ABS"
(cd "$STAGE_DIR" && zip -qr "$OUT_ABS" "Ember Pocket.sh" "emberpocket")
echo "Packaged PortMaster archive: $OUT_ABS"
