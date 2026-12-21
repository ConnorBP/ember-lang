#!/bin/bash
# Ember Pocket - launcher for the Gaminja ANS13 (RK3326, 720x720) and other RK3326 handhelds.
#
# Runs on:
#   1. modern PortMaster      (control.txt exists):  uses it as the stock Ember Pocket launcher does;
#   2. old ArkOS clone        (PortMaster 2.8, NO control.txt, user "ark", sudo): finds itself, no pm_* helpers;
#   3. EmuELEC-style firmware (runs as root, /storage/roms/ports, no sudo):       the same, with ESUDO empty.
# Nothing here depends on gptokeyb: the frontend reads the pad itself (SDL game controller, else raw joystick).
# Optional tweaks live in emberpocket/ember.conf (plain shell, sourced; CRLF line endings are fine); see emberpocket/README.txt.
#
# SAFETY TIMER: until the game has been left once by the player (that creates emberpocket/pad_ok), the program runs under a timer
# (EMBER_POCKET_TRIAL_SECS, default 90 s) and is stopped with SIGTERM when it runs out. Reason: a pad that SDL does not know has no
# working Select+Start exit in the frontend (the raw-joystick fallback assumes buttons that this pad family does not have), and the
# console has no keyboard: without the timer the player could be locked inside the game. See README.txt, "The safety timer".

# ---- 1. where am I? (the script's own folder; never assume /roms or /storage/roms) ------------------------------------------
SELF="${BASH_SOURCE[0]:-$0}"
HERE="$(cd "$(dirname "$SELF")" 2>/dev/null && pwd)"
GAMEDIR="$HERE/emberpocket"
if [ ! -f "$GAMEDIR/ember_pocket_native" ]; then
  # Ports_scripts layout (EmuELEC style): the .sh sits in <roms>/ports_scripts and emberpocket/ in the sibling <roms>/ports.
  for d in "$HERE/../ports" /roms/ports /roms2/ports /storage/roms/ports /userdata/roms/ports /mnt/sdcard/ports; do
    if [ -f "$d/emberpocket/ember_pocket_native" ]; then GAMEDIR="$(cd "$d/emberpocket" 2>/dev/null && pwd)"; break; fi
  done
fi
if [ ! -f "$GAMEDIR/ember_pocket_native" ]; then
  echo "Ember Pocket: cannot find emberpocket/ember_pocket_native next to '$SELF'. Copy BOTH 'Ember Pocket.sh' and the emberpocket/ folder into the ports folder."
  sleep 5
  exit 1
fi
cd "$GAMEDIR" || exit 1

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

# Optional user settings (EMBER_POCKET_DISPLAY=off, EMBER_POCKET_BORDER=full, ...). Plain shell. The file is often written on a PC:
# carriage returns are stripped before it is read (a trailing CR would turn "off" into "off\r" and the setting would be ignored).
if [ -f "$GAMEDIR/ember.conf" ]; then
  echo "  settings: $GAMEDIR/ember.conf"
  CONF_CLEAN="$(tr -d '\r' < "$GAMEDIR/ember.conf" 2>/dev/null)"
  if [ -n "$CONF_CLEAN" ]; then eval "$CONF_CLEAN"; else . "$GAMEDIR/ember.conf"; fi
  unset CONF_CLEAN
fi
# ... and again from the variables themselves, in case tr is missing or the value came from the environment.
EMBER_POCKET_DISPLAY="${EMBER_POCKET_DISPLAY%$'\r'}"
EMBER_POCKET_BORDER="${EMBER_POCKET_BORDER%$'\r'}"
EMBER_POCKET_TRIAL_SECS="${EMBER_POCKET_TRIAL_SECS%$'\r'}"
EMBER_POCKET_GPTOKEYB="${EMBER_POCKET_GPTOKEYB%$'\r'}"
EMBER_MARKET_URL="${EMBER_MARKET_URL%$'\r'}"

# ---- 3. modern PortMaster (control.txt), if present: same folder search order as the stock launcher -------------------------
XDG_DATA_HOME="${XDG_DATA_HOME:-$HOME/.local/share}"
controlfolder=""
for c in /opt/system/Tools/PortMaster /opt/tools/PortMaster "$XDG_DATA_HOME/PortMaster" \
         /roms/ports/PortMaster /roms2/ports/PortMaster /storage/roms/ports/PortMaster "$HERE/PortMaster" "$HERE/../ports/PortMaster"; do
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
# Never wait for a sudo password behind a black screen: every sudo call of THIS script is non-interactive (-n) and just fails.
ESUDO_N=""
[ -n "$ESUDO" ] && ESUDO_N="$ESUDO -n"

# PortMaster folders that may hold gptokeyb, oga_controls or a gamecontrollerdb.txt (modern and 2.8 / ArkOS layouts).
PMDIRS=()
for c in "$controlfolder" /opt/system/Tools/PortMaster /opt/tools/PortMaster /opt/inttools "$XDG_DATA_HOME/PortMaster" \
         /roms/tools/PortMaster /roms2/tools/PortMaster /storage/roms/tools/PortMaster "$HERE/../tools/PortMaster" "$HERE/tools/PortMaster" \
         /roms/ports/PortMaster /roms2/ports/PortMaster /storage/roms/ports/PortMaster; do
  [ -n "$c" ] && [ -d "$c" ] && PMDIRS+=("$c")
done

# ---- 4. controller mappings (never required: the frontend has a raw-joystick fallback) ---------------------------------------
# SDL 2.0.9 (the old firmwares) has NO SDL_GAMECONTROLLERCONFIG_FILE (absent from the 2.0.9 library and headers) and only reads the SDL_GAMECONTROLLERCONFIG
# variable: so every mapping goes into that variable (newline separated). SDL lets a LATER line for the same GUID win, so the order is
#   1. the shipped gamecontrollerdb.txt          (weakest)
#   2. the firmware's own gamecontrollerdb.txt files (Linux lines only; the handheld bus-0x19 lines first)
#   3. an SDL_GAMECONTROLLERCONFIG the firmware already exported
#   4. PortMaster's sdl_controllerconfig         (strongest)
# One environment string is limited to 128 KB (exec fails with "Argument list too long" above it): the firmware dbs are cut to fit.
SDL_MAP_BUDGET=100000
map_clean() { tr -d '\r' < "$1" 2>/dev/null | grep -v -e '^[[:space:]]*#' -e '^[[:space:]]*$'; }
MAP_SHIPPED=""
[ -f "$GAMEDIR/gamecontrollerdb.txt" ] && MAP_SHIPPED="$(map_clean "$GAMEDIR/gamecontrollerdb.txt")"
MAP_ENV="${SDL_GAMECONTROLLERCONFIG:-}"
MAP_PM="${sdl_controllerconfig:-}"
MAP_FW=""
fw_room=$(( SDL_MAP_BUDGET - ${#MAP_SHIPPED} - ${#MAP_ENV} - ${#MAP_PM} - 8 ))
MAP_FW_FILES=""
fw_add() { # fw_add <line>: append to MAP_FW while it fits
  [ -n "$1" ] || return 0
  [ $(( ${#MAP_FW} + ${#1} + 1 )) -le "$fw_room" ] || { MAP_FW_CUT=1; return 0; }
  MAP_FW="${MAP_FW}${MAP_FW:+
}${1}"
}
MAP_FW_CUT=0
for f in /opt/inttools/gamecontrollerdb.txt /storage/.config/SDL-GameControllerDB/gamecontrollerdb.txt \
         "${PMDIRS[@]/%//gamecontrollerdb.txt}"; do
  [ -r "$f" ] || continue
  case " $MAP_FW_FILES " in *" $f "*) continue ;; esac
  MAP_FW_FILES="$MAP_FW_FILES $f"
  linux_lines="$(map_clean "$f" | grep 'platform:Linux')"
  while IFS= read -r l; do case "$l" in 19*) fw_add "$l" ;; esac; done <<< "$linux_lines"
  while IFS= read -r l; do case "$l" in 19*) ;; *) fw_add "$l" ;; esac; done <<< "$linux_lines"
done
SDLMAP="$MAP_SHIPPED"
for part in "$MAP_FW" "$MAP_ENV" "$MAP_PM"; do
  [ -n "$part" ] && SDLMAP="${SDLMAP}${SDLMAP:+
}${part}"
done
if [ -n "$SDLMAP" ]; then
  export SDL_GAMECONTROLLERCONFIG="$SDLMAP"
fi
echo "  pad mappings: $(printf '%s\n' "$MAP_SHIPPED" | grep -c .) shipped, $(printf '%s\n' "$MAP_FW" | grep -c .) from firmware db files${MAP_FW_FILES:+ ($MAP_FW_FILES)}$([ "$MAP_FW_CUT" = 1 ] && echo ", cut to fit 100 KB"), $([ -n "$MAP_ENV" ] && echo "an inherited SDL_GAMECONTROLLERCONFIG kept" || echo "no inherited SDL_GAMECONTROLLERCONFIG"), $([ -n "$MAP_PM" ] && echo "PortMaster's sdl_controllerconfig added" || echo "no PortMaster mapping")"

# ---- 5. the binary: make it executable; a noexec SD-card mount (FAT/exFAT) gets a copy in RAM ------------------------------
BIN="$GAMEDIR/ember_pocket_native"
RAMDIR=""
cleanup() {
  [ -n "$GPTK_PID" ] && { $ESUDO_N kill "$GPTK_PID" 2>/dev/null; GPTK_PID=""; }
  if [ -n "$RAMDIR" ]; then rm -f "$RAMDIR/ember_pocket_native"; rmdir "$RAMDIR" 2>/dev/null; RAMDIR=""; fi   # only our own copy: a file and an (empty) folder
}
GPTK_PID=""
trap cleanup EXIT
[ -x "$BIN" ] || chmod 755 "$BIN" 2>/dev/null || { [ -n "$ESUDO_N" ] && $ESUDO_N chmod 755 "$BIN" 2>/dev/null; }
"$BIN" --help >/dev/null 2>&1
if [ "$?" = "126" ]; then
  echo "  $BIN is not executable here (noexec mount?): running a copy from RAM"
  for t in /dev/shm /tmp "${XDG_RUNTIME_DIR:-}"; do
    [ -n "$t" ] && [ -d "$t" ] && [ -w "$t" ] || continue
    d="$t/emberpocket-bin.$$"
    mkdir "$d" 2>/dev/null || continue
    if cp "$BIN" "$d/ember_pocket_native" 2>/dev/null && chmod 755 "$d/ember_pocket_native" 2>/dev/null; then
      "$d/ember_pocket_native" --help >/dev/null 2>&1; rc=$?
      if [ "$rc" != "126" ] && [ "$rc" != "127" ]; then
        BIN="$d/ember_pocket_native"; RAMDIR="$d"; echo "  RAM copy: $BIN"; break
      fi
      echo "  $t is noexec too (rc $rc): trying the next place"
    fi
    rm -f "$d/ember_pocket_native"; rmdir "$d" 2>/dev/null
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
# A typo must not stop the port from starting (the binary exits 2 on a bad --display or --border): fall back to the defaults.
case "$BORDER" in handheld|full) ;; *) echo "warning: ignoring EMBER_POCKET_BORDER='$BORDER' (expected handheld or full)" >&2; BORDER=handheld ;; esac
case "$LOOK" in off|crisp|soft|glow) ;; *) echo "warning: ignoring EMBER_POCKET_DISPLAY='$LOOK' (expected off, crisp, soft or glow)" >&2; LOOK=soft ;; esac

# Safety timer (see the top of this file). 0 switches it off.
TRIAL="${EMBER_POCKET_TRIAL_SECS:-90}"
case "$TRIAL" in ''|*[!0-9]*) echo "warning: ignoring EMBER_POCKET_TRIAL_SECS='$TRIAL' (expected a number of seconds)" >&2; TRIAL=90 ;; esac
PAD_OK="$GAMEDIR/pad_ok"
if [ "$TRIAL" -gt 0 ] && [ ! -f "$PAD_OK" ]; then
  echo "  safety timer: ON (${TRIAL}s) until the game has been left once; the pad is not proven yet"
else
  TRIAL=0
  echo "  safety timer: off ($([ -f "$PAD_OK" ] && echo "pad_ok exists" || echo "EMBER_POCKET_TRIAL_SECS=0"))"
fi

# ---- 7. optional input helper (OFF by default; only if the pad is not recognised): touch emberpocket/use_gptokeyb ---------------
# gptokeyb (modern PortMaster) or oga_controls (PortMaster 2.8 on ArkOS) turn the pad into keyboard keys. UNVERIFIED on the ANS13.
if [ -f "$GAMEDIR/use_gptokeyb" ] || [ "${EMBER_POCKET_GPTOKEYB:-0}" = "1" ]; then
  GPTK="${GPTOKEYB:-}"
  if [ -z "$GPTK" ]; then
    for p in "${PMDIRS[@]}"; do
      [ -x "$p/gptokeyb" ] && { GPTK="$p/gptokeyb"; break; }
    done
  fi
  OGAC=""
  for p in "${PMDIRS[@]}"; do
    [ -x "$p/oga_controls" ] && { OGAC="$p/oga_controls"; break; }
  done
  if [ -n "$GPTK" ] && [ -f "$GAMEDIR/emberpocket.gptk" ]; then
    echo "  gptokeyb: $GPTK (opt-in)"
    [ -e /dev/uinput ] && $ESUDO_N chmod 666 /dev/uinput 2>/dev/null
    $ESUDO_N "$GPTK" "ember_pocket_native" -c "$GAMEDIR/emberpocket.gptk" &
    GPTK_PID=$!
  elif [ -n "$OGAC" ]; then
    # Same device names as PortMaster 2.8's own PortMaster.sh picks from /dev/input/by-path.
    if [ -e "/dev/input/by-path/platform-ff300000.usb-usb-0:1.2:1.0-event-joystick" ]; then OGAPAR="anbernic"
    elif [ -e "/dev/input/by-path/platform-odroidgo2-joypad-event-joystick" ]; then OGAPAR="oga"
    elif [ -e "/dev/input/by-path/platform-odroidgo3-joypad-event-joystick" ]; then OGAPAR="ogs"
    else OGAPAR="chi"; fi
    echo "  oga_controls: $OGAC ember_pocket_native $OGAPAR (opt-in, no gptokeyb found; key map unverified)"
    $ESUDO_N "$OGAC" "ember_pocket_native" "$OGAPAR" > /dev/null 2>&1 &
    GPTK_PID=$!
  else
    echo "  input helper requested but neither gptokeyb nor oga_controls found: continuing with the built-in pad support"
  fi
fi

# ---- 8. go ---------------------------------------------------------------------------------------------------------------------
type pm_platform_helper >/dev/null 2>&1 && pm_platform_helper "$BIN"

RC=0; ELAPSED=0; FIRED=0
# run_game <label> <display look> [more program options]: one start of the program. While the safety timer is on, the program runs in
# the background next to a counter that sends SIGTERM when the time is up (SIGKILL five seconds later if it does not exit).
run_game() {
  local label="$1" look="$2" t0 pid wd=""
  shift 2
  echo "  start ($label): $BIN --fullscreen --border $BORDER --display $look $*"
  t0=$SECONDS
  "$BIN" \
    --fullscreen \
    --border "$BORDER" \
    --display "$look" \
    --scripts-dir "$GAMEDIR/scripts" \
    --saves-dir "$GAMEDIR/saves" \
    "${MARKET_ARGS[@]}" "$@" &
  pid=$!
  if [ "$TRIAL" -gt 0 ]; then
    (
      n=0
      while [ "$n" -lt "$TRIAL" ]; do
        sleep 1
        kill -0 "$pid" 2>/dev/null || exit 0
        n=$((n + 1))
      done
      echo "  safety timer: ${TRIAL}s are up, stopping the game (SIGTERM)"
      kill -TERM "$pid" 2>/dev/null
      n=0
      while [ "$n" -lt 5 ] && kill -0 "$pid" 2>/dev/null; do sleep 1; n=$((n + 1)); done
      kill -0 "$pid" 2>/dev/null && { echo "  safety timer: still running, SIGKILL"; kill -KILL "$pid" 2>/dev/null; }
    ) &
    wd=$!
  fi
  wait "$pid"; RC=$?
  ELAPSED=$((SECONDS - t0))
  FIRED=0
  [ -n "$wd" ] && [ "$ELAPSED" -ge "$TRIAL" ] && FIRED=1
  [ -n "$wd" ] && { kill "$wd" 2>/dev/null; wait "$wd" 2>/dev/null; }
  echo "  ember_pocket_native ($label) exited with status $RC after ${ELAPSED}s"
}

run_game "normal" "$LOOK"
# A start that dies at once (for example SDL_Init failing because the audio device cannot be opened) is retried: first without audio,
# then, if the look was not already "off", with the flat picture. Each attempt is logged.
if [ "$RC" != 0 ] && [ "$FIRED" = 0 ] && [ "$ELAPSED" -lt 8 ]; then
  echo "  the start failed at once: retrying without audio"
  run_game "no audio" "$LOOK" --no-audio
  if [ "$RC" != 0 ] && [ "$FIRED" = 0 ] && [ "$ELAPSED" -lt 8 ] && [ "$LOOK" != "off" ]; then
    echo "  still failing: retrying without audio and with the flat picture (display off)"
    run_game "no audio, display off" off --no-audio
  fi
fi

if [ "$TRIAL" -gt 0 ]; then
  if [ "$FIRED" = 1 ]; then
    echo "  PAD NOT RECOGNISED (or you were still playing): the game was stopped after ${TRIAL}s because it had not been left with"
    echo "  Select+Start. Run 'Ember Pocket Probe.sh' and send emberpocket/probe.txt. If your pad does work, leave the game yourself"
    echo "  once (Select+Start, then again in the menu), or create an empty file named pad_ok in the emberpocket folder."
  elif [ "$RC" = 0 ] && [ "$ELAPSED" -ge 2 ]; then
    if : > "$PAD_OK" 2>/dev/null; then
      echo "  pad confirmed (the game was left by the player after ${ELAPSED}s): safety timer off from now on ($PAD_OK)"
    else
      echo "  pad confirmed, but $PAD_OK cannot be written: the timer stays on (set EMBER_POCKET_TRIAL_SECS=0 in ember.conf)"
    fi
  fi
fi

if [ "$RC" != 0 ] && [ "$FIRED" = 0 ]; then
  echo "  ERROR: the program failed to start (last status $RC). Run 'Ember Pocket Probe.sh' and send emberpocket/probe.txt together with this log.txt."
fi

# ---- 9. clean up and hand the screen back ---------------------------------------------------------------------------------------
cleanup
type pm_finish >/dev/null 2>&1 && pm_finish
[ -w /dev/tty0 ] && printf "\033c" > /dev/tty0 2>/dev/null
exit 0
