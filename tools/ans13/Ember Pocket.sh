#!/bin/bash
# Ember Pocket - launcher for the Gaminja ANS13 (RK3326, 720x720) and other RK3326 handhelds.
#
# Runs on:
#   1. modern PortMaster      (control.txt exists):  uses it as the stock Ember Pocket launcher does;
#   2. old ArkOS clone        (PortMaster 2.8, NO control.txt, user "ark", sudo): finds itself, no pm_* helpers;
#   3. EmuELEC-style firmware (runs as root, /storage/roms/ports, no sudo):       the same, with ESUDO empty.
# Nothing here depends on gptokeyb: the frontend reads the pad itself (SDL game controller, else raw joystick).
# Optional tweaks live in emberpocket/ember.conf (plain shell, sourced); see emberpocket/README.txt.

# ---- 1. where am I? (the script's own folder; never assume /roms or /storage/roms) ------------------------------------------
SELF="${BASH_SOURCE[0]:-$0}"
HERE="$(cd "$(dirname "$SELF")" 2>/dev/null && pwd)"
GAMEDIR="$HERE/emberpocket"
if [ ! -f "$GAMEDIR/ember_pocket_native" ]; then
  for d in /roms/ports /roms2/ports /storage/roms/ports /roms/ports_scripts /userdata/roms/ports /mnt/sdcard/ports; do
    if [ -f "$d/emberpocket/ember_pocket_native" ]; then GAMEDIR="$d/emberpocket"; break; fi
  done
fi
if [ ! -f "$GAMEDIR/ember_pocket_native" ]; then
  echo "Ember Pocket: cannot find emberpocket/ember_pocket_native next to '$SELF'. Copy BOTH 'Ember Pocket.sh' and the emberpocket/ folder into the ports folder."
  sleep 5
  exit 1
fi
cd "$GAMEDIR" || exit 1

# Optional user settings (EMBER_POCKET_DISPLAY=off, EMBER_POCKET_BORDER=full, ...). Plain shell.
[ -f "$GAMEDIR/ember.conf" ] && . "$GAMEDIR/ember.conf"

# ---- 2. log (also what the probe reads); fall back to /tmp when the port folder is read-only ----------------------------------
LOG="$GAMEDIR/log.txt"
if ! : > "$LOG" 2>/dev/null; then LOG="/tmp/emberpocket-log.txt"; : > "$LOG" 2>/dev/null || LOG=/dev/null; fi
if command -v tee >/dev/null 2>&1; then
  exec > >(tee "$LOG") 2>&1
else
  exec >"$LOG" 2>&1
fi
echo "Ember Pocket launcher $(date 2>/dev/null)"
echo "  script=$SELF gamedir=$GAMEDIR user=$(id -un 2>/dev/null) uid=$(id -u 2>/dev/null) arch=$(uname -m 2>/dev/null)"

# ---- 3. modern PortMaster (control.txt), if present: same folder search order as the stock launcher -------------------------
XDG_DATA_HOME="${XDG_DATA_HOME:-$HOME/.local/share}"
controlfolder=""
for c in /opt/system/Tools/PortMaster /opt/tools/PortMaster "$XDG_DATA_HOME/PortMaster" \
         /roms/ports/PortMaster /roms2/ports/PortMaster /storage/roms/ports/PortMaster "$HERE/PortMaster"; do
  if [ -f "$c/control.txt" ]; then controlfolder="$c"; break; fi
done
if [ -n "$controlfolder" ]; then
  echo "  PortMaster control.txt: $controlfolder/control.txt"
  # shellcheck disable=SC1091
  source "$controlfolder/control.txt"
  [ -f "$controlfolder/mod_${CFW_NAME}.txt" ] && source "$controlfolder/mod_${CFW_NAME}.txt"
  type get_controls >/dev/null 2>&1 && get_controls
else
  echo "  PortMaster control.txt: none (old PortMaster 2.8 / no PortMaster): running without pm_* helpers"
fi

# sudo only when we are not root and sudo exists (EmuELEC runs as root and has no sudo). control.txt may already have set it.
if [ -z "${ESUDO+x}" ]; then
  if [ "$(id -u 2>/dev/null)" != "0" ] && command -v sudo >/dev/null 2>&1; then ESUDO="sudo"; else ESUDO=""; fi
fi

# ---- 4. controller mappings (never required: the frontend has a raw-joystick fallback) ---------------------------------------
# SDL 2.0.9 (the old firmwares) has NO SDL_GAMECONTROLLERCONFIG_FILE (absent from the 2.0.9 library and headers) and only reads the SDL_GAMECONTROLLERCONFIG
# variable: so the shipped db's lines go into that variable (newline separated). PortMaster's own mapping, when it has one, goes last
# (a later line for the same GUID wins).
SDLMAP=""
if [ -f "$GAMEDIR/gamecontrollerdb.txt" ]; then
  SDLMAP="$(grep -v -e '^[[:space:]]*#' -e '^[[:space:]]*$' "$GAMEDIR/gamecontrollerdb.txt" 2>/dev/null)"
fi
if [ -n "${sdl_controllerconfig:-}" ]; then
  SDLMAP="${SDLMAP}${SDLMAP:+
}${sdl_controllerconfig}"
fi
[ -n "$SDLMAP" ] && export SDL_GAMECONTROLLERCONFIG="$SDLMAP"

# ---- 5. the binary: make it executable; a noexec SD-card mount (FAT/exFAT) gets a copy in RAM ------------------------------
BIN="$GAMEDIR/ember_pocket_native"
$ESUDO chmod 755 "$BIN" 2>/dev/null
"$BIN" --help >/dev/null 2>&1
if [ "$?" = "126" ]; then
  echo "  $BIN is not executable here (noexec mount?): running a copy from RAM"
  for t in /dev/shm /tmp "${XDG_RUNTIME_DIR:-}"; do
    [ -n "$t" ] && [ -d "$t" ] && [ -w "$t" ] || continue
    mkdir -p "$t/emberpocket-bin" 2>/dev/null || continue
    if cp "$BIN" "$t/emberpocket-bin/ember_pocket_native" 2>/dev/null && chmod 755 "$t/emberpocket-bin/ember_pocket_native" 2>/dev/null; then
      BIN="$t/emberpocket-bin/ember_pocket_native"; break
    fi
  done
fi

# ---- 6. options -----------------------------------------------------------------------------------------------------------------
MARKET_ARGS=()
EMBER_MARKET_URL="${EMBER_MARKET_URL:-__DEFAULT_MARKET_URL__}"
if [ -n "$EMBER_MARKET_URL" ]; then
  MARKET_ARGS+=(--market-url "$EMBER_MARKET_URL")
fi

# 720x720 (ANS13): --border handheld shows the 160x144 screen at the largest whole scale that fits: 4x = 640x576, window offset 40,72.
# 640x480 (R36S): 3x = 480x432. Both are chosen by the binary from the real window size.
BORDER="${EMBER_POCKET_BORDER:-handheld}"
LOOK="${EMBER_POCKET_DISPLAY:-soft}"
# A typo must not stop the port from starting (the binary exits 2 on a bad --display): fall back to the default look.
case "$LOOK" in off|crisp|soft|glow) ;; *) echo "warning: ignoring EMBER_POCKET_DISPLAY='$LOOK' (expected off, crisp, soft or glow)" >&2; LOOK=soft ;; esac

# ---- 7. optional gptokeyb (OFF by default; only if the pad is not recognised): touch emberpocket/use_gptokeyb -----------------
GPTK_PID=""
if [ -f "$GAMEDIR/use_gptokeyb" ] || [ "${EMBER_POCKET_GPTOKEYB:-0}" = "1" ]; then
  GPTK="${GPTOKEYB:-}"
  if [ -z "$GPTK" ]; then
    for g in /opt/inttools/gptokeyb /opt/system/Tools/PortMaster/gptokeyb /opt/tools/PortMaster/gptokeyb "$controlfolder/gptokeyb"; do
      [ -x "$g" ] && { GPTK="$g"; break; }
    done
  fi
  if [ -n "$GPTK" ] && [ -f "$GAMEDIR/emberpocket.gptk" ]; then
    echo "  gptokeyb: $GPTK (opt-in)"
    [ -e /dev/uinput ] && $ESUDO chmod 666 /dev/uinput 2>/dev/null
    $ESUDO "$GPTK" "ember_pocket_native" -c "$GAMEDIR/emberpocket.gptk" &
    GPTK_PID=$!
  else
    echo "  gptokeyb requested but not found: continuing with the built-in pad support"
  fi
fi

# ---- 8. go ---------------------------------------------------------------------------------------------------------------------
type pm_platform_helper >/dev/null 2>&1 && pm_platform_helper "$BIN"
echo "  exec: $BIN --fullscreen --border $BORDER --display $LOOK"
"$BIN" \
  --fullscreen \
  --border "$BORDER" \
  --display "$LOOK" \
  --scripts-dir "$GAMEDIR/scripts" \
  --saves-dir "$GAMEDIR/saves" \
  "${MARKET_ARGS[@]}"
RC=$?
echo "  ember_pocket_native exited with status $RC"

# ---- 9. clean up and hand the screen back ---------------------------------------------------------------------------------------
[ -n "$GPTK_PID" ] && $ESUDO kill "$GPTK_PID" 2>/dev/null
case "$BIN" in "$GAMEDIR"/*) ;; *) rm -f "$BIN" ;; esac   # only the RAM copy of the binary, a single file
type pm_finish >/dev/null 2>&1 && pm_finish
[ -w /dev/tty0 ] && printf "\033c" > /dev/tty0 2>/dev/null
exit 0
