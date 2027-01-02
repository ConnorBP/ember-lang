#!/bin/bash
# Ember Pocket - launcher for the Gaminja ANS13 (RK3326, 720x720) and other RK3326 handhelds.
#
# Runs on:
#   1. modern PortMaster      (control.txt exists):  uses it as the stock Ember Pocket launcher does;
#   2. old ArkOS clone        (PortMaster 2.8, NO control.txt, user "ark", sudo): finds itself, no pm_* helpers;
#   3. EmuELEC firmware (the real ANS13: EmuELEC 4.7, root, no sudo, glibc 2.36, SDL 2.28, /storage/roms): the script sits in
#      /storage/roms/ports_scripts/ and the data in /storage/roms/ports/emberpocket/; ESUDO is empty; the firmware's own
#      gamecontrollerdb.txt (which maps the ANS13's "play_joystick") is read; and the game runs in a transient systemd unit that stops
#      EmulationStation while it plays and starts it again afterwards (section 0 below says why).
# Nothing here depends on gptokeyb: the frontend reads the pad itself (SDL game controller, else raw joystick).
# Optional tweaks live in emberpocket/ember.conf (NAME=value lines with known names, read as text and never run; CRLF line endings and a BOM are fine); see emberpocket/README.txt.
#
# SAFETY TIMER: when SDL has NO mapping for any connected joystick (the GUIDs are computed from /proc/bus/input/devices and looked up in the
# mapping text this script exports and in SDL_GAMECONTROLLERCONFIG_FILE), the program runs under a timer (EMBER_POCKET_TRIAL_SECS, default
# 90 s) and is stopped with SIGTERM when it runs out. Reason: a pad that SDL does not know has no working Select+Start exit in the frontend
# (the raw-joystick fallback assumes buttons that this pad family does not have), and the console has no keyboard: without the timer the
# player could be locked inside the game. A pad that IS mapped (the ANS13's play_joystick is, by the firmware's gamecontrollerdb.txt) never
# arms it. The file emberpocket/pad_ok (created when the game was left by the player after the timer had been armed) switches it off for
# good; EMBER_POCKET_TRIAL_SECS=0 does too. See README.txt, "The safety timer".

# ---- 1. where am I? (the script's own folder; never assume /roms or /storage/roms) ------------------------------------------
SELF="${BASH_SOURCE[0]:-$0}"
HERE="$(cd "$(dirname "$SELF")" 2>/dev/null && pwd)"
GAMEDIR="$HERE/emberpocket"
GAMEDIR_HOW="next to the script"
if [ ! -f "$GAMEDIR/ember_pocket_native" ]; then
  # Ports_scripts layout (EmuELEC style, the real ANS13): the .sh sits in <roms>/ports_scripts and emberpocket/ in the sibling <roms>/ports.
  for d in "$HERE/../ports" /storage/roms/ports /roms/ports /roms2/ports /userdata/roms/ports /mnt/sdcard/ports; do
    if [ -f "$d/emberpocket/ember_pocket_native" ]; then
      GAMEDIR="$(cd "$d/emberpocket" 2>/dev/null && pwd)"
      GAMEDIR_HOW="found in $d (the script is in $HERE)"
      break
    fi
  done
fi
if [ ! -f "$GAMEDIR/ember_pocket_native" ]; then
  echo "Ember Pocket: cannot find emberpocket/ember_pocket_native next to '$SELF'. Copy BOTH 'Ember Pocket.sh' and the emberpocket/ folder into the ports folder."
  sleep 5
  exit 1
fi
cd "$GAMEDIR" || exit 1

# ---- 2. log (also what the probe reads); fall back to /tmp when the port folder is read-only ----------------------------------
# The second stage of an EmuELEC start (inside the transient unit, section 0) APPENDS to the log the first stage wrote.
LOG="$GAMEDIR/log.txt"
APPEND=0; [ "${EMBER_POCKET_IN_UNIT:-}" = "1" ] && APPEND=1
open_log() { if [ "$APPEND" = 1 ]; then : >> "$LOG"; else : > "$LOG"; fi; }
if ! open_log 2>/dev/null; then LOG="/tmp/emberpocket-log.txt"; open_log 2>/dev/null || LOG=/dev/null; fi
if command -v tee >/dev/null 2>&1; then
  if [ "$APPEND" = 1 ]; then exec > >(tee -a "$LOG") 2>&1; else exec > >(tee "$LOG") 2>&1; fi
else
  if [ "$APPEND" = 1 ]; then exec >>"$LOG" 2>&1; else exec >"$LOG" 2>&1; fi
fi
echo "Ember Pocket launcher $(date 2>/dev/null)${EMBER_POCKET_IN_UNIT:+ (stage 2, inside the transient unit)}"
echo "  script=$SELF user=$(id -un 2>/dev/null) uid=$(id -u 2>/dev/null) arch=$(uname -m 2>/dev/null)"
echo "  game folder: $GAMEDIR ($GAMEDIR_HOW)"

# Optional user settings (EMBER_POCKET_DISPLAY=off, EMBER_POCKET_BORDER=full, ...). The file is often written on a PC (CR LF, a BOM): see ember_conf_read.
# ember.conf is READ, never run: only lines NAME=value with a name from this list count, and the value is taken as plain text (a pair of quotes around
# it is removed; nothing is expanded, no command runs). A file written on a PC (CR LF line ends, a BOM) is fine. Anything else is named in the log.
ember_conf_names=" EMBER_POCKET_DISPLAY EMBER_POCKET_BORDER EMBER_POCKET_STATUS EMBER_POCKET_CLOCK EMBER_POCKET_TRIAL_SECS EMBER_POCKET_GPTOKEYB EMBER_POCKET_STOP_ES EMBER_POCKET_EARLY_START EMBER_MARKET_URL "
# Names the program reads itself (see the README): a short word or number only, handed on to it.
ember_conf_pass=" EMBER_POCKET_PAD_LOG EMBER_POCKET_STICK_DEADZONE EMBER_POCKET_AUDIO_RATE EMBER_POCKET_AUDIO_BUFFER EMBER_POCKET_EVEN_AUDIO EMBER_POCKET_AUDIO_OUT EMBER_HALO EMBER_JIT_LEVEL "
ember_conf_read() {
  local file="$1" line name val rest pass n=0 first=1
  while IFS= read -r line || [ -n "$line" ]; do
    n=$((n + 1))
    line="${line%$'\r'}"
    if [ "$first" = 1 ]; then line="${line#$'\xef\xbb\xbf'}"; first=0; fi
    line="${line#"${line%%[![:space:]]*}"}"                       # leading blanks
    case "$line" in ""|"#"*) continue ;; esac
    line="${line#export }"; line="${line#"${line%%[![:space:]]*}"}"
    case "$line" in *=*) ;; *) echo "  ember.conf line $n ignored (not NAME=value)"; continue ;; esac
    name="${line%%=*}"; val="${line#*=}"
    name="${name%"${name##*[![:space:]]}"}"
    case "$name" in ""|*[!A-Z_0-9]*) echo "  ember.conf line $n ignored (unknown name)"; continue ;; esac
    pass=0
    case "$ember_conf_names" in *" $name "*) ;; *)
      case "$ember_conf_pass" in *" $name "*) pass=1 ;; *) echo "  ember.conf line $n ignored (unknown name)"; continue ;; esac ;;
    esac
    val="${val#"${val%%[![:space:]]*}"}"                          # blanks after the =
    case "$val" in
      \"*\"*) rest="${val#\"}"; rest="${rest#*\"}"; rest="${rest#"${rest%%[![:space:]]*}"}"   # "text", then nothing or a comment
              case "$rest" in ""|"#"*) val="${val#\"}"; val="${val%%\"*}" ;; esac ;;
      \'*\'*) rest="${val#\'}"; rest="${rest#*\'}"; rest="${rest#"${rest%%[![:space:]]*}"}"
              case "$rest" in ""|"#"*) val="${val#\'}"; val="${val%%\'*}" ;; esac ;;
      *) val="${val%%[[:space:]]#*}"; val="${val%"${val##*[![:space:]]}"}" ;;   # an unquoted value ends at a blank and #
    esac
    case "$val" in *[[:cntrl:]]*) echo "  ember.conf line $n ignored (control characters)"; continue ;; esac
    if [ "$pass" = 1 ]; then
      case "$val" in ""|*[!A-Za-z0-9]*|?????????????????*) echo "  ember.conf line $n ignored ($name takes a short word or number)"; continue ;; esac
      printf -v "$name" '%s' "$val"; export "$name"
      continue
    fi
    printf -v "$name" '%s' "$val"
  done < "$file"
}
if [ -f "$GAMEDIR/ember.conf" ]; then
  echo "  settings: $GAMEDIR/ember.conf"
  ember_conf_read "$GAMEDIR/ember.conf"
fi
# ... and again from the variables themselves, in case tr is missing or the value came from the environment.
EMBER_POCKET_DISPLAY="${EMBER_POCKET_DISPLAY%$'\r'}"
EMBER_POCKET_BORDER="${EMBER_POCKET_BORDER%$'\r'}"
EMBER_POCKET_STATUS="${EMBER_POCKET_STATUS%$'\r'}"
EMBER_POCKET_CLOCK="${EMBER_POCKET_CLOCK%$'\r'}"
EMBER_POCKET_TRIAL_SECS="${EMBER_POCKET_TRIAL_SECS%$'\r'}"
EMBER_POCKET_GPTOKEYB="${EMBER_POCKET_GPTOKEYB%$'\r'}"
EMBER_POCKET_STOP_ES="${EMBER_POCKET_STOP_ES%$'\r'}"
EMBER_MARKET_URL="${EMBER_MARKET_URL%$'\r'}"

# ---- 2b. EmuELEC: stop EmulationStation while the game runs (two stages) --------------------------------------------------------
# DECISION (written reason). On EmuELEC the game must not run as a child of EmulationStation (ES), for two reasons:
#   - the display: ES owns the screen (DRM/KMS on the Mali-G31). Whether SDL's KMSDRM can open the same display while ES is alive is NOT
#     verified (and cannot be tried without taking the screen from a user who may be playing). The way that WAS verified on this device
#     (2026-12-20, started over SSH): `systemctl stop emustation`, run the game, `systemctl start emustation`: GLES2 on the Mali, pad,
#     Select+Start quit and "plays pretty smooth" all worked;
#   - a launcher started by ES lives inside emustation.service's cgroup, so stopping that service from the launcher would end the launcher
#     itself (the unit has KillMode=process, but it is stopped and restarted by name, and nothing here may depend on what survives).
# So on EmuELEC (detected: /storage/.config/emulationstation exists, systemctl and systemd-run exist, emustation.service is a known unit
# and is running) this script (stage 1) starts ITSELF as a transient unit "emberpocket-game" with systemd-run and ends at once; stage 2, in
# that unit, stops emustation, plays, and starts emustation again. The unit has ExecStopPost=es_restore.sh, which systemd runs after the
# unit ends however it ended (normal exit, a crash, the safety timer, a kill, SIGKILL): the menu always comes back. If systemd-run itself
# fails, emustation is NOT stopped and the game is run directly (which may or may not get the display; it is logged).
# Everywhere else (ArkOS, PortMaster, a PC) none of this is done: no systemctl call at all. EMBER_POCKET_STOP_ES in ember.conf:
# auto (default: as detected), 1 (force on EmuELEC-like systems that lack the config folder), 0 (never; run the game as a child of ES).
ES_CFG_DIR="${EMBER_POCKET_ES_CFG_DIR:-/storage/.config/emulationstation}"
ES_UNIT="emustation"
GAME_UNIT="emberpocket-game"
STOP_ES=0                       # becomes 1 in stage 2 when this run has to stop and restart emustation
es_detect() {
  # The config folder is checked FIRST: on ArkOS and PC systems no systemctl call is made at all.
  case "${EMBER_POCKET_STOP_ES:-auto}" in 1|on|yes|always) ;; *) [ -d "$ES_CFG_DIR" ] || return 1 ;; esac
  command -v systemctl >/dev/null 2>&1 && command -v systemd-run >/dev/null 2>&1 || return 1
  systemctl cat "$ES_UNIT.service" >/dev/null 2>&1
}
case "${EMBER_POCKET_STOP_ES:-auto}" in 0|off|no|never) echo "  EmulationStation: left running (EMBER_POCKET_STOP_ES=${EMBER_POCKET_STOP_ES})" ;;
  *)
  if [ "${EMBER_POCKET_IN_UNIT:-}" = "1" ]; then
    STOP_ES=1
  elif es_detect; then
    if ! systemctl is-active --quiet "$ES_UNIT" 2>/dev/null; then
      echo "  EmuELEC detected, but $ES_UNIT is not running: running the game directly, nothing is stopped or started"
    elif systemctl is-active --quiet "$GAME_UNIT" 2>/dev/null; then
      echo "  the unit $GAME_UNIT is already running (a second start while the game plays): nothing to do"
      exit 0
    else
      SELF_ABS="$HERE/$(basename "$SELF")"
      SETENV=()
      for n in $(compgen -e); do
        case "$n" in
          HOME|PATH|LANG|XDG_RUNTIME_DIR|EMBER_*|SDL_*|LC_*) ;;
          *) continue ;;
        esac
        [ "$n" = "SDL_GAMECONTROLLERCONFIG" ] && continue        # may be 100 KB: stage 2 rebuilds it itself
        v="${!n}"
        [ "${#v}" -le 4000 ] || { echo "  (not passing $n to the unit: ${#v} bytes)"; continue; }
        SETENV+=("--setenv=$n=$v")
      done
      SETENV+=("--setenv=EMBER_POCKET_IN_UNIT=1" "--setenv=EMBER_POCKET_STAGE1_PID=$$")
      [ -n "${HOME:-}" ] || SETENV+=("--setenv=HOME=/storage")
      if [ -f "$GAMEDIR/es_restore.sh" ]; then
        RESTORE_CMD="/bin/bash \"$GAMEDIR/es_restore.sh\""
      else
        RESTORE_CMD="/usr/bin/systemctl --no-block start $ES_UNIT"
      fi
      echo "  EmuELEC: starting the game as unit $GAME_UNIT (it stops $ES_UNIT while it plays and starts it again); this script ends now"
      systemctl reset-failed "$GAME_UNIT" 2>/dev/null
      if systemd-run --unit="$GAME_UNIT" --collect --description="Ember Pocket (stops EmulationStation while it plays)" \
           -p "ExecStopPost=$RESTORE_CMD" -p "WorkingDirectory=$GAMEDIR" \
           "${SETENV[@]}" /bin/bash "$SELF_ABS" "$@" >/dev/null 2>&1; then
        exit 0
      fi
      echo "  systemd-run FAILED: $ES_UNIT is NOT stopped; running the game directly (it may not get the display)"
    fi
  else
    echo "  EmulationStation: not EmuELEC-style (no $ES_UNIT unit / $ES_CFG_DIR), running the game directly"
  fi ;;
esac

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
#   2. the firmware's own gamecontrollerdb.txt files (the real ANS13: /storage/.config/SDL-GameControllerDB/gamecontrollerdb.txt, 257 KB)
#   3. an SDL_GAMECONTROLLERCONFIG the firmware already exported
#   4. PortMaster's sdl_controllerconfig         (strongest)
# One environment string is limited to 128 KB (131072 bytes including "SDL_GAMECONTROLLERCONFIG="; exec fails with "Argument list too long"
# above it), and PortMaster's control.txt may export a whole 470 KB gamecontrollerdb.txt. So EVERY part is filtered and the sum is capped:
# only lines for platform:Linux (or without a platform field, which SDL also accepts) are kept, bus-0x19 (handheld) lines first, and the
# total stays under SDL_MAP_BUDGET bytes. When it does not all fit the strongest parts get the room first (shipped, PortMaster, inherited,
# firmware); what does not fit is dropped line by line and the log says how much.
SDL_MAP_BUDGET=120000
map_clean() { tr -d '\r' < "$1" 2>/dev/null | grep -v -e '^[[:space:]]*#' -e '^[[:space:]]*$'; }
# map_take <bytes>: stdin -> stdout, the Linux lines (handheld bus 0x19 first) that fit in <bytes> (each line counts its newline).
map_take() {
  LC_ALL=C awk -v budget="$1" '
    { sub(/\r$/, "") }
    /^[[:space:]]*(#|$)/ { next }
    /platform:/ && !/platform:Linux/ { next }
    /^19/ { a[++na] = $0; next }
    { b[++nb] = $0 }
    END {
      used = 0
      for (i = 1; i <= na; i++) if (used + length(a[i]) + 1 <= budget) { print a[i]; used += length(a[i]) + 1 }
      for (i = 1; i <= nb; i++) if (used + length(b[i]) + 1 <= budget) { print b[i]; used += length(b[i]) + 1 }
    }'
}
nlines() { if [ -n "$1" ]; then printf '%s\n' "$1" | grep -c .; else echo 0; fi; }
# The mapping text depends only on the db files (name and content), the strings the environment brings and the budget, and building it costs about
# 0.4 s on the handheld (awk and grep over 260 KB, several times). So the result is kept beside the program (sdlmap.cache: key = a hash of all of that, hash of the text,
# the two log lines, the text) and used again while the key is the same. A cut or changed file does not match its checksum and is built again;
# a folder that cannot be written just builds every time, as before.
MAP_CACHE="$GAMEDIR/sdlmap.cache"
MAP_CACHED=0
MAP_CK=""; for t in sha256sum md5sum cksum; do command -v "$t" >/dev/null 2>&1 && { MAP_CK="$t"; break; }; done   # the handheld's busybox has no cksum
MAP_KEYV=""
if [ -n "$MAP_CK" ]; then
  MAP_KEYV="$( { for f in "$GAMEDIR/gamecontrollerdb.txt" /opt/inttools/gamecontrollerdb.txt "${EMBER_POCKET_FWDB:-/storage/.config/SDL-GameControllerDB/gamecontrollerdb.txt}" \
                   "${PMDIRS[@]/%//gamecontrollerdb.txt}"; do
                   [ -r "$f" ] && { echo "$f"; cat "$f"; }
                 done
                 printf '%s\n%s\n%s\n%s\n' "${SDL_GAMECONTROLLERCONFIG:-}" "${sdl_controllerconfig:-}" "$SDL_MAP_BUDGET" "v1"; } 2>/dev/null | "$MAP_CK" 2>/dev/null )"
fi
if [ -n "$MAP_KEYV" ] && [ -r "$MAP_CACHE" ]; then
  { IFS= read -r c_key; IFS= read -r c_sum; IFS= read -r c_i1; IFS= read -r c_i2; c_body="$(cat)"; } < "$MAP_CACHE" 2>/dev/null
  if [ "$c_key" = "$MAP_KEYV" ] && [ -n "$c_body" ] && [ "$(printf '%s\n' "$c_body" | "$MAP_CK" 2>/dev/null)" = "$c_sum" ]; then
    SDLMAP="$c_body"
    MAP_INFO1="$c_i1 (from sdlmap.cache)"; MAP_INFO2="$c_i2"
    export SDL_GAMECONTROLLERCONFIG="$SDLMAP"
    echo "$MAP_INFO1"
    [ -n "$MAP_INFO2" ] && echo "$MAP_INFO2"
    MAP_CACHED=1
  fi
fi
if [ "$MAP_CACHED" = 0 ]; then
MAP_INFO1=""; MAP_INFO2=""
MAP_SHIPPED_RAW=""
[ -f "$GAMEDIR/gamecontrollerdb.txt" ] && MAP_SHIPPED_RAW="$(map_clean "$GAMEDIR/gamecontrollerdb.txt")"
MAP_ENV_RAW="${SDL_GAMECONTROLLERCONFIG:-}"
MAP_PM_RAW="${sdl_controllerconfig:-}"
MAP_FW_RAW=""
MAP_FW_FILES=""
# firmware db files: the ANS13's EmuELEC path first, then PortMaster dirs (a later file wins over an earlier one for the same GUID)
for f in /opt/inttools/gamecontrollerdb.txt "${EMBER_POCKET_FWDB:-/storage/.config/SDL-GameControllerDB/gamecontrollerdb.txt}" \
         "${PMDIRS[@]/%//gamecontrollerdb.txt}"; do
  [ -r "$f" ] || continue
  case " $MAP_FW_FILES " in *" $f "*) continue ;; esac
  MAP_FW_FILES="$MAP_FW_FILES $f"
  MAP_FW_RAW="${MAP_FW_RAW}${MAP_FW_RAW:+
}$(map_clean "$f")"
done
MAP_REMAIN="$SDL_MAP_BUDGET"
MAP_SHIPPED="$(printf '%s\n' "$MAP_SHIPPED_RAW" | map_take "$MAP_REMAIN")"; MAP_REMAIN=$((MAP_REMAIN - ${#MAP_SHIPPED} - 1))
MAP_PM="$(printf '%s\n' "$MAP_PM_RAW" | map_take "$MAP_REMAIN")";           MAP_REMAIN=$((MAP_REMAIN - ${#MAP_PM} - 1))
MAP_ENV="$(printf '%s\n' "$MAP_ENV_RAW" | map_take "$MAP_REMAIN")";         MAP_REMAIN=$((MAP_REMAIN - ${#MAP_ENV} - 1))
MAP_FW="$(printf '%s\n' "$MAP_FW_RAW" | map_take "$MAP_REMAIN")"
SDLMAP=""
for part in "$MAP_SHIPPED" "$MAP_FW" "$MAP_ENV" "$MAP_PM"; do
  [ -n "$part" ] && SDLMAP="${SDLMAP}${SDLMAP:+
}${part}"
done
if [ -n "$SDLMAP" ]; then
  export SDL_GAMECONTROLLERCONFIG="$SDLMAP"
fi
MAP_INFO1="  pad mappings: $(nlines "$SDLMAP") lines, ${#SDLMAP} bytes exported (cap $SDL_MAP_BUDGET); kept/offered: shipped $(nlines "$MAP_SHIPPED")/$(nlines "$MAP_SHIPPED_RAW"), firmware $(nlines "$MAP_FW")/$(nlines "$MAP_FW_RAW")${MAP_FW_FILES:+ ($MAP_FW_FILES )}, inherited SDL_GAMECONTROLLERCONFIG $(nlines "$MAP_ENV")/$(nlines "$MAP_ENV_RAW"), PortMaster sdl_controllerconfig $(nlines "$MAP_PM")/$(nlines "$MAP_PM_RAW")"
echo "$MAP_INFO1"
[ -n "$SDLMAP" ] && [ "$(nlines "$SDLMAP")" -lt $(( $(nlines "$MAP_SHIPPED_RAW") + $(nlines "$MAP_FW_RAW") + $(nlines "$MAP_ENV_RAW") + $(nlines "$MAP_PM_RAW") )) ] && \
  MAP_INFO2="  (lines dropped: other platforms than Linux, and whatever did not fit under the cap)"
[ -n "$MAP_INFO2" ] && echo "$MAP_INFO2"
unset MAP_SHIPPED_RAW MAP_ENV_RAW MAP_PM_RAW MAP_FW_RAW
  if [ -n "$MAP_KEYV" ] && [ -n "$SDLMAP" ]; then
    { printf '%s\n%s\n%s\n%s\n%s\n' "$MAP_KEYV" "$(printf '%s\n' "$SDLMAP" | "$MAP_CK" 2>/dev/null)" "$MAP_INFO1" "$MAP_INFO2" "$SDLMAP"; } > "$MAP_CACHE.$$" 2>/dev/null \
      && mv -f "$MAP_CACHE.$$" "$MAP_CACHE" 2>/dev/null || rm -f "$MAP_CACHE.$$" 2>/dev/null
  fi
fi

# Is any connected joystick covered by a mapping? Decides the safety timer (section 6). GUIDs from /proc/bus/input/devices (only devices with a
# jsN handler), compared without the name CRC (characters 5-8), against the exported text and any file named by SDL_GAMECONTROLLERCONFIG_FILE.
PAD_COVERED=""; PAD_WHY=""
if [ -f "$GAMEDIR/pad_lib.sh" ]; then
  # shellcheck disable=SC1091
  . "$GAMEDIR/pad_lib.sh"
  JOY="$(ep_joystick_guids 2>/dev/null)"
  if [ -z "$JOY" ]; then
    PAD_WHY="no joystick found in ${EP_PROC_INPUT_DEVICES:-/proc/bus/input/devices}"
  else
    while IFS= read -r jl; do
      [ -n "$jl" ] || continue
      g="${jl%% *}"; jn="${jl#* }"
      hit="$(printf '%s\n' "$SDLMAP" | ep_guid_covered "$g")" && { PAD_COVERED=1; PAD_WHY="joystick '$jn' ($g) has a mapping in the exported text: $hit"; break; }
      if [ -n "${SDL_GAMECONTROLLERCONFIG_FILE:-}" ] && [ -r "$SDL_GAMECONTROLLERCONFIG_FILE" ]; then
        hit="$(tr -d '\r' < "$SDL_GAMECONTROLLERCONFIG_FILE" | ep_guid_covered "$g")" && { PAD_COVERED=1; PAD_WHY="joystick '$jn' ($g) has a mapping in $SDL_GAMECONTROLLERCONFIG_FILE: $hit"; break; }
      fi
      PAD_WHY="joystick '$jn' ($g) has no mapping"
    done <<< "$JOY"
  fi
else
  PAD_WHY="pad_lib.sh is missing from $GAMEDIR"
fi
echo "  pad check: ${PAD_COVERED:+COVERED, }${PAD_WHY}"

# ---- 5. the binary: make it executable; a noexec SD-card mount (FAT/exFAT) gets a copy in RAM ------------------------------
BIN="$GAMEDIR/ember_pocket_native"
RAMDIR=""
ES_WAS_STOPPED=0
es_restore() {
  # Idempotent. Also run by systemd (ExecStopPost) when this script is killed; here it is the quick path that also logs.
  [ "$ES_WAS_STOPPED" = 1 ] || return 0
  ES_WAS_STOPPED=0
  [ -w /dev/tty0 ] && printf "\033c" > /dev/tty0 2>/dev/null
  echo "  starting $ES_UNIT again"
  if [ -f "$GAMEDIR/es_restore.sh" ]; then bash "$GAMEDIR/es_restore.sh"; else systemctl --no-block start "$ES_UNIT"; fi
}
cleanup() {
  [ -n "$GPTK_PID" ] && { $ESUDO_N kill "$GPTK_PID" 2>/dev/null; GPTK_PID=""; }
  # The early start's helper may still be stopping the menu (this script was ended meanwhile): wait for it, so that the start of the menu that
  # follows comes after that stop and not in the middle of it (the stop is limited to 20 s and the look at the display to one more).
  if [ -n "$GATE_PID" ]; then wait "$GATE_PID" 2>/dev/null; GATE_PID=""; fi
  if [ -n "$GATE" ]; then exec 7>&- 2>/dev/null; rm -f "$GATE"; GATE=""; fi   # the early start's pipe (a file in the temporary folder)
  if [ -n "$RAMDIR" ]; then rm -f "$RAMDIR/ember_pocket_native"; rmdir "$RAMDIR" 2>/dev/null; RAMDIR=""; fi   # only our own copy: a file and an (empty) folder
}
GPTK_PID=""; GATE=""; GATE_PID=""
trap 'cleanup; es_restore' EXIT
trap 'exit 143' TERM
trap 'exit 130' INT
trap 'exit 129' HUP
[ -x "$BIN" ] || chmod 755 "$BIN" 2>/dev/null || { [ -n "$ESUDO_N" ] && $ESUDO_N chmod 755 "$BIN" 2>/dev/null; }
HELP_TXT="$("$BIN" --help 2>&1)"; HELP_RC=$?   # the same call tells later (section 8) whether the program knows --display-gate
if [ "$HELP_RC" = "126" ]; then
  echo "  $BIN is not executable here (noexec mount?): running a copy from RAM"
  for t in /dev/shm /tmp "${XDG_RUNTIME_DIR:-}"; do
    [ -n "$t" ] && [ -d "$t" ] && [ -w "$t" ] || continue
    d="$t/emberpocket-bin.$$"
    mkdir "$d" 2>/dev/null || continue
    if cp "$BIN" "$d/ember_pocket_native" 2>/dev/null && chmod 755 "$d/ember_pocket_native" 2>/dev/null; then
      HELP_TXT="$("$d/ember_pocket_native" --help 2>&1)"; rc=$?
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
# The status bar above the picture (time, Wi-Fi, battery; docs/planning/plan_STATUS_BAR.md). on by default; EMBER_POCKET_STATUS=off in ember.conf turns it off.
STATUS="${EMBER_POCKET_STATUS:-on}"
# A typo must not stop the port from starting (the binary exits 2 on a bad --display, --border or --status): fall back to the defaults.
case "$STATUS" in on|off) ;; *) echo "warning: ignoring EMBER_POCKET_STATUS='$STATUS' (expected on or off)" >&2; STATUS=on ;; esac
case "$BORDER" in handheld|full) ;; *) echo "warning: ignoring EMBER_POCKET_BORDER='$BORDER' (expected handheld or full)" >&2; BORDER=handheld ;; esac
# The bar's clock is 24-hour unless EMBER_POCKET_CLOCK=12 (ember.conf), or EmulationStation's own "12-hour clock" setting is on.
# ASSUMPTION, to be confirmed on the device: the key is ClockMode12 in es_settings.cfg, written as <bool name="ClockMode12" value="true" />.
if [ -z "$EMBER_POCKET_CLOCK" ]; then
  for ES_CFG in /storage/.emulationstation/es_settings.cfg /storage/.config/emulationstation/es_settings.cfg "$HOME/.emulationstation/es_settings.cfg"; do
    if [ -f "$ES_CFG" ] && grep -q 'name="ClockMode12" value="true"' "$ES_CFG" 2>/dev/null; then EMBER_POCKET_CLOCK=12; break; fi
  done
fi
case "$EMBER_POCKET_CLOCK" in 12|24) export EMBER_POCKET_CLOCK ;; *) unset EMBER_POCKET_CLOCK ;; esac
case "$LOOK" in off|crisp|soft|glow) ;; *) echo "warning: ignoring EMBER_POCKET_DISPLAY='$LOOK' (expected off, crisp, soft or glow)" >&2; LOOK=soft ;; esac
# The player's own choices on the program's settings screen are kept in saves/settings.txt, and the command line wins over that file. So the
# border and the look are passed to the program only when ember.conf (or the environment) names them; without them the program takes the
# stored choice, and with no stored choice handheld and soft, as before.
BORDER_ARG=""
if [ -n "${EMBER_POCKET_BORDER:-}" ]; then BORDER_ARG="$BORDER"; fi
if [ -z "${EMBER_POCKET_DISPLAY:-}" ]; then LOOK=""; fi

# Safety timer (see the top of this file). Armed only when no connected joystick has a mapping (section 4) and pad_ok does not exist.
# 0 switches it off. EMBER_POCKET_TRIAL_SECS=<n> with a pad that is not mapped sets the length; pad_ok always wins.
TRIAL="${EMBER_POCKET_TRIAL_SECS:-90}"
case "$TRIAL" in ''|*[!0-9]*) echo "warning: ignoring EMBER_POCKET_TRIAL_SECS='$TRIAL' (expected a number of seconds)" >&2; TRIAL=90 ;; esac
PAD_OK="$GAMEDIR/pad_ok"
if [ -f "$PAD_OK" ]; then
  TRIAL=0; echo "  safety timer: off (pad_ok exists)"
elif [ "$TRIAL" = 0 ]; then
  echo "  safety timer: off (EMBER_POCKET_TRIAL_SECS=0)"
elif [ -n "$PAD_COVERED" ]; then
  TRIAL=0; echo "  safety timer: off (the pad is mapped, so Select+Start works)"
else
  echo "  safety timer: ON (${TRIAL}s): $PAD_WHY; it stops the game after ${TRIAL}s unless the player has left it by then"
fi

# ---- 7. optional input helper (OFF by default; only if the pad is not recognised): touch emberpocket/use_gptokeyb ---------------
# gptokeyb (modern PortMaster; EmuELEC has /usr/bin/gptokeyb) or oga_controls (PortMaster 2.8 on ArkOS) turn the pad into keyboard keys.
# UNVERIFIED on the ANS13.
if [ -f "$GAMEDIR/use_gptokeyb" ] || [ "${EMBER_POCKET_GPTOKEYB:-0}" = "1" ]; then
  GPTK_CMD=(); SUDO_PFX=()
  [ -n "$ESUDO_N" ] && read -r -a SUDO_PFX <<< "$ESUDO_N"        # empty when root (EmuELEC); "sudo -n" otherwise
  if [ -n "${GPTOKEYB:-}" ]; then
    # control.txt sets GPTOKEYB to a COMMAND LINE, often several words ("sudo /opt/.../gptokeyb"): split it, do not quote it as one word.
    read -r -a GPTK_CMD <<< "$GPTOKEYB"
  else
    for p in "${PMDIRS[@]}"; do
      [ -x "$p/gptokeyb" ] && { GPTK_CMD=("${SUDO_PFX[@]}" "$p/gptokeyb"); break; }
    done
    # EmuELEC ships it as /usr/bin/gptokeyb
    if [ "${#GPTK_CMD[@]}" = 0 ] && command -v gptokeyb >/dev/null 2>&1; then GPTK_CMD=("${SUDO_PFX[@]}" "$(command -v gptokeyb)"); fi
  fi
  OGAC=""
  for p in "${PMDIRS[@]}"; do
    [ -x "$p/oga_controls" ] && { OGAC="$p/oga_controls"; break; }
  done
  if [ "${#GPTK_CMD[@]}" -gt 0 ] && command -v "${GPTK_CMD[0]}" >/dev/null 2>&1 && [ -f "$GAMEDIR/emberpocket.gptk" ]; then
    echo "  gptokeyb: ${GPTK_CMD[*]} (opt-in)"
    [ -e /dev/uinput ] && $ESUDO_N chmod 666 /dev/uinput 2>/dev/null
    "${GPTK_CMD[@]}" "ember_pocket_native" -c "$GAMEDIR/emberpocket.gptk" &
    GPTK_PID=$!
  elif [ -n "$OGAC" ]; then
    # Same device names as PortMaster 2.8's own PortMaster.sh (from the ANS13 SD backup): by-path of the pad, then es_input.cfg for the
    # ODROID Go 2 ("oga" when es_input.cfg knows the GUID 190000004b4800000010000001010000, else "rk2020").
    if [ -e "/dev/input/by-path/platform-ff300000.usb-usb-0:1.2:1.0-event-joystick" ]; then OGAPAR="anbernic"
    elif [ -e "/dev/input/by-path/platform-odroidgo2-joypad-event-joystick" ]; then
      if grep -qs "190000004b4800000010000001010000" /etc/emulationstation/es_input.cfg; then OGAPAR="oga"; else OGAPAR="rk2020"; fi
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

stop_es_and_wait() {
  # Stage 2 of an EmuELEC start (section 2b): the menu goes away now, the EXIT trap and the unit's ExecStopPost bring it back.
  ES_WAS_STOPPED=1
  echo "  stopping $ES_UNIT"
  if command -v timeout >/dev/null 2>&1; then timeout 20 systemctl stop "$ES_UNIT"; else systemctl stop "$ES_UNIT"; fi
  echo "  $ES_UNIT stopped (rc $?): is-active=$(systemctl is-active "$ES_UNIT" 2>&1)"
  # What the old `sleep 1` stood for: the menu owns the screen (DRM/KMS) until its process is gone. `systemctl stop` returns when it is (measured
  # on the ANS13: it takes 1.6 s, and no process holds /dev/dri when it returns), so the wait is for that very thing: no process holds a display
  # device. Polled every 20 ms, one second at most (the old fixed time); normally it is over at the first look.
  display_free() {
    if command -v fuser >/dev/null 2>&1; then
      fuser -s /dev/dri/card0 /dev/dri/card1 /dev/fb0 2>/dev/null && return 1
      return 0
    fi
    [ -z "$(ls -l /proc/[0-9]*/fd 2>/dev/null | grep -m1 -e '/dev/dri/' -e '/dev/fb0')" ]
  }
  # A clock without nanoseconds (some busybox builds print the letters) counts as 0: then the number of polls ends the wait.
  now_ns() { local t; t=$(date +%s%N 2>/dev/null); case "$t" in ""|*[!0-9]*) echo 0 ;; *) echo "$t" ;; esac; }
  w0=$(now_ns); w=0; held=0
  while ! display_free; do
    if [ "$w" -ge 60 ] || [ $(( $(now_ns) - w0 )) -ge 1000000000 ]; then held=1; break; fi
    sleep 0.02; w=$((w + 1))
  done
  w1=$(now_ns)
  if [ "$held" = 1 ]; then echo "  the display is still held after $(( (w1 - w0) / 1000000 )) ms ($w polls): going on"
  else echo "  the display is free after $(( (w1 - w0) / 1000000 )) ms ($w polls)"; fi
}

# EARLY START (EMBER_POCKET_EARLY_START=0 switches it off). The program takes about a second to load and compile its first cart before it needs
# the display, and the menu takes about 1.6 s to let go of it: so the program starts FIRST with --display-gate <pipe> (it opens the display when
# a byte comes through the pipe, or after 3 s on its own), and the menu is stopped in the background meanwhile. Used only when the program says it
# knows the option (an older program does not: the old order, stop first, then start) and a pipe can be made; anything that fails falls back to
# the old order. The pipe is held open by this script (read and write), so the word is never lost and the write never blocks.
if [ "$STOP_ES" = 1 ]; then
  ES_WAS_STOPPED=1          # set here, in the main shell: the EXIT trap brings the menu back whatever the helper below got to
  case "${EMBER_POCKET_EARLY_START:-1}" in
    0|off|no|never) echo "  early start: off (EMBER_POCKET_EARLY_START=${EMBER_POCKET_EARLY_START})" ;;
    *)
    G="${TMPDIR:-/tmp}/emberpocket-gate.$$"
    if ! printf '%s\n' "$HELP_TXT" | grep -q -e '--display-gate'; then
      echo "  early start: not used (the program does not know --display-gate)"
    elif ! command -v mkfifo >/dev/null 2>&1 || ! mkfifo "$G" 2>/dev/null; then
      echo "  early start: not used (no pipe could be made)"
    elif ! ( exec 7<>"$G" ) 2>/dev/null; then
      echo "  early start: not used (the pipe cannot be opened)"; rm -f "$G"
    else
      exec 7<>"$G"; GATE="$G"
      echo "  early start: the program starts now, the menu is stopped meanwhile"
      ( stop_es_and_wait; echo go >&7 ) &
      GATE_PID=$!
    fi ;;
  esac
  [ -n "$GATE" ] || stop_es_and_wait
fi

RC=0; ELAPSED=0; FIRED=0
# run_game <label> <display look, or "" for the program's own> [more program options]: one start of the program. While the safety timer is on, the program runs in
# the background next to a counter that sends SIGTERM when the time is up (SIGKILL five seconds later if it does not exit).
run_game() {
  local label="$1" look="$2" t0 pid wd=""
  shift 2
  echo "  start ($label): $BIN --fullscreen${BORDER_ARG:+ --border $BORDER_ARG}${look:+ --display $look} --status $STATUS $*"
  t0=$SECONDS
  "$BIN" \
    --fullscreen \
    ${BORDER_ARG:+--border "$BORDER_ARG"} \
    ${look:+--display "$look"} \
    --status "$STATUS" \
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

GATED=""; [ -n "$GATE" ] && GATED=1
run_game "normal" "$LOOK" ${GATE:+--display-gate "$GATE"}
# The menu is stopped by now (or the helper still is at it: the retries below need the display, so wait for it).
if [ -n "$GATE_PID" ]; then wait "$GATE_PID" 2>/dev/null; GATE_PID=""; fi
if [ -n "$GATE" ]; then exec 7>&- 2>/dev/null; rm -f "$GATE"; GATE=""; fi
# The early start failed at once (the display was still held after 3 s, or the option was refused): the old way first, one more start with the same
# options and no gate (the menu is stopped by now), before the retries below take the audio away.
if [ -n "$GATED" ] && [ "$RC" != 0 ] && [ "$FIRED" = 0 ] && [ "$ELAPSED" -lt 8 ]; then
  echo "  the early start failed (status $RC): starting again the old way, same options"
  run_game "retry, no gate" "$LOOK"
fi
# A start that dies at once (for example SDL_Init failing because the audio device cannot be opened) is retried: first without audio,
# then, if the look was not already "off", with the flat picture. Each attempt is logged.
if [ "$RC" != 0 ] && [ "$FIRED" = 0 ] && [ "$ELAPSED" -lt 8 ]; then
  # A fatal signal (status above 128) or a crash record from the JIT guard is not an audio problem: retry once with the same options,
  # audio kept. The guard grants exactly one interpreter load after a JIT boot crash, and that load should not also be silent.
  if [ "$RC" -gt 128 ] || [ -e "$GAMEDIR/saves/jit.crashed" ]; then
    echo "  the start crashed (status $RC): retrying once with the same options"
    run_game "retry, same options" "$LOOK"
  fi
fi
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
es_restore
exit 0
