#!/bin/bash
# Ember Pocket on ArkOS (R36S, RG36 and other RK3326 handhelds, 640x480). Needs nothing but ArkOS itself.
# On EmuELEC (the Ports menu is ports_scripts) the script hands over to the EmuELEC launcher that sits there.
# Log: emberpocket/log.txt. Settings, one NAME=value a line, in emberpocket/ember.conf (see README.txt there).
# The games and the saves are never touched by this script.
SELF="${BASH_SOURCE[0]:-$0}"
HERE="$(cd "$(dirname "$SELF")" 2>/dev/null && pwd)"
GAMEDIR="$HERE/emberpocket"
if [ ! -f "$GAMEDIR/ember_pocket_native" ]; then
  # the script may sit in another folder than emberpocket/ (ports_scripts next to ports)
  for d in "$HERE/../ports" /roms/ports /roms2/ports /storage/roms/ports; do
    [ -f "$d/emberpocket/ember_pocket_native" ] && { GAMEDIR="$(cd "$d/emberpocket" && pwd)"; break; }
  done
fi
if [ ! -f "$GAMEDIR/ember_pocket_native" ]; then
  echo "Ember Pocket: the folder emberpocket is missing next to this script. Copy it to the same folder as 'Ember Pocket.sh'."
  sleep 5
  exit 1
fi
# EmuELEC keeps its Ports scripts in ports_scripts and has to stop its menu while a game runs: its own launcher does that.
if [ -z "${EMBER_POCKET_NO_HANDOVER:-}" ] && [ -d "${EMBER_POCKET_ES_CFG_DIR:-/storage/.config/emulationstation}" ]; then
  for l in "$HERE/../ports_scripts/Ember Pocket.sh" /storage/roms/ports_scripts/"Ember Pocket.sh"; do
    if [ -f "$l" ] && [ "$(cd "$(dirname "$l")" && pwd)/$(basename "$l")" != "$HERE/$(basename "$SELF")" ]; then
      exec bash "$l" "$@"
    fi
  done
fi
cd "$GAMEDIR" || exit 1
LOG="$GAMEDIR/log.txt"
: > "$LOG" 2>/dev/null || LOG=/tmp/emberpocket-log.txt
exec > "$LOG" 2>&1
echo "== $(date) $(uname -r) game folder: $GAMEDIR"
# The buttons and sticks, from the system's own list (GO-Super Gamepad is ArkOS's name for the built-in pad).
for db in /opt/inttools/gamecontrollerdb.txt /opt/system/Tools/PortMaster/gamecontrollerdb.txt; do
  if [ -f "$db" ]; then
    MAP="$(grep -h -E '^190000004b4800000011000000010000,' "$db" | head -1)"
    [ -n "$MAP" ] && export SDL_GAMECONTROLLERCONFIG="$MAP"
    break
  fi
done
# emberpocket/ember.conf may change these (a file written on a PC may have CR line ends)
# The border and the look are passed to the program only when ember.conf names them: the player's own choices on the program's settings screen
# are kept in saves/settings.txt, and the command line would win over that file. Without them the program starts with the stored choice, and
# with no stored choice with handheld and soft, as before.
EMBER_POCKET_BORDER=; EMBER_POCKET_DISPLAY=; EMBER_POCKET_STATUS=on
# ember.conf is READ, never run: only lines NAME=value with a name from this list count, and the value is taken as plain text (a pair of quotes around
# it is removed; nothing is expanded, no command runs). A file written on a PC (CR LF line ends, a BOM) is fine. Anything else is named in the log.
ember_conf_names=" EMBER_POCKET_DISPLAY EMBER_POCKET_BORDER EMBER_POCKET_STATUS EMBER_POCKET_CLOCK EMBER_POCKET_TRIAL_SECS EMBER_POCKET_GPTOKEYB EMBER_POCKET_STOP_ES EMBER_POCKET_EARLY_START EMBER_MARKET_URL "
ember_conf_read() {
  local file="$1" line name val n=0 first=1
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
    case "$ember_conf_names" in *" $name "*) ;; *) echo "  ember.conf line $n ignored (unknown name)"; continue ;; esac
    case "$val" in
      \"*\") val="${val#\"}"; val="${val%\"}" ;;
      \'*\') val="${val#\'}"; val="${val%\'}" ;;
      *) val="${val%%[[:space:]]#*}"; val="${val%"${val##*[![:space:]]}"}" ;;   # an unquoted value ends at a blank and #
    esac
    case "$val" in *[[:cntrl:]]*) echo "  ember.conf line $n ignored (control characters)"; continue ;; esac
    printf -v "$name" '%s' "$val"
  done < "$file"
}
if [ -f ember.conf ]; then
  ember_conf_read ember.conf
fi
export EMBER_POCKET_CLOCK
chmod 755 ./ember_pocket_native 2>/dev/null
# EMBER_POCKET_RUNNER is a hook for the tests (a program that starts the binary, such as qemu-aarch64); it is empty on a handheld.
# shellcheck disable=SC2086
${EMBER_POCKET_RUNNER:-} ./ember_pocket_native --fullscreen ${EMBER_POCKET_BORDER:+--border "$EMBER_POCKET_BORDER"} ${EMBER_POCKET_DISPLAY:+--display "$EMBER_POCKET_DISPLAY"} --status "$EMBER_POCKET_STATUS" \
  --scripts-dir "$GAMEDIR/scripts" --saves-dir "$GAMEDIR/saves" --market-url "${EMBER_MARKET_URL:-__DEFAULT_MARKET_URL__}" $EMBER_POCKET_EXTRA_ARGS
echo "exit rc=$?"
sync
