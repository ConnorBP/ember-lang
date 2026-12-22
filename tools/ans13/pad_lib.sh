#!/bin/bash
# emberpocket/pad_lib.sh - sourced by "Ember Pocket.sh" and ans13_probe.sh. Defines functions only (nothing runs on source).
#
# Why: the launcher must know whether SDL will recognise the pad (a pad that SDL has no mapping for has no working Select+Start exit,
# see README.txt "The safety timer"). It computes the SDL joystick GUIDs of the connected joysticks from /proc/bus/input/devices and
# looks them up in the mapping text the game will get.
#
# SDL 2.x builds the GUID of an evdev pad from bus/vendor/product/version, each 16 bit little endian:
#     bus(2) crc(2) vendor(2) 0(2) product(2) 0(2) version(2) 0(2)       when vendor and product are both non-zero
#     bus(2) crc(2) <first 11 bytes of the device name> 0                otherwise  (the ANS13's "play_joystick" is of this kind)
# The CRC (hex characters 5-8) is a CRC16 of the name that SDL 2.0.10+ writes and 2.0.9 does not. A mapping line matches the same pad
# whether it carries one or not, so the comparison ignores characters 5-8 (SDL itself ignores it when it compares in newer versions).

ep_sdl_guid() { # bus vendor product version (hex, as printed in /proc/bus/input/devices): the vendor/product form, CRC field 0000
  local b=$((16#$1)) v=$((16#$2)) p=$((16#$3)) r=$((16#$4))
  printf '%02x%02x0000%02x%02x0000%02x%02x0000%02x%02x0000' \
    $((b & 255)) $((b >> 8)) $((v & 255)) $((v >> 8)) $((p & 255)) $((p >> 8)) $((r & 255)) $((r >> 8))
}
ep_sdl_name_guid() { # bus name: the name form (SDL copies 11 name characters and a NUL into the 12 bytes after the bus and CRC)
  local b=$((16#$1)) hx
  hx="$(printf '%s' "$2" | head -c 11 | od -An -tx1 | tr -d ' \n')"
  while [ "${#hx}" -lt 24 ]; do hx="${hx}00"; done
  printf '%02x%02x0000%s' $((b & 255)) $((b >> 8)) "$hx"
}

# ep_joystick_guids [devices file]: one line per connected JOYSTICK (an input device with a jsN handler; keyboards, power keys and
# "adc-keys" are not joysticks and must not count): "<guid> <name>". The name form is printed too when vendor or product is 0.
ep_joystick_guids() {
  local f="${1:-${EP_PROC_INPUT_DEVICES:-/proc/bus/input/devices}}" line name="" bus="" ven="" pro="" ver="" handlers=""
  [ -r "$f" ] || return 1
  while IFS= read -r line || [ -n "$line" ]; do
    line="${line%$'\r'}"
    case "$line" in
      I:*) bus="${line#*Bus=}"; bus="${bus%% *}"; ven="${line#*Vendor=}"; ven="${ven%% *}"
           pro="${line#*Product=}"; pro="${pro%% *}"; ver="${line#*Version=}"; ver="${ver%% *}" ;;
      N:*) name="${line#*Name=}"; name="${name#\"}"; name="${name%\"}" ;;
      H:*) handlers="${line#*Handlers=}" ;;
      "") ep__emit_joystick ; name=""; handlers="" ;;
    esac
  done < "$f"
  ep__emit_joystick   # a file without a trailing blank line
  return 0
}
ep__emit_joystick() {
  [ -n "$name" ] || return 0
  case " $handlers " in *" js"[0-9]*) ;; *) return 0 ;; esac
  if [ $((16#${ven:-0})) -ne 0 ] && [ $((16#${pro:-0})) -ne 0 ]; then
    printf '%s %s\n' "$(ep_sdl_guid "$bus" "$ven" "$pro" "$ver")" "$name"
  else
    printf '%s %s\n' "$(ep_sdl_name_guid "$bus" "$name")" "$name"
  fi
  name=""; handlers=""
}

# ep_guid_covered <guid>... : reads mapping text (SDL_GAMECONTROLLERCONFIG format, one mapping per line) on stdin; exit 0 when a mapping
# line that SDL would use on Linux (platform:Linux or no platform field) names one of the GUIDs, characters 5-8 (the name CRC) ignored.
# Prints the first matching line's GUID and name field on stdout.
ep_guid_covered() {
  LC_ALL=C awk -F, -v guids="$*" '
    BEGIN { n = split(tolower(guids), g, " "); for (i = 1; i <= n; i++) want[substr(g[i], 1, 4) substr(g[i], 9)] = 1 }
    { sub(/\r$/, "") }
    /^[[:space:]]*(#|$)/ { next }
    /platform:/ && !/platform:Linux/ { next }
    { k = tolower($1); k = substr(k, 1, 4) substr(k, 9); if (k in want) { print $1 " " $2; found = 1; exit } }
    END { exit found ? 0 : 1 }'
}
