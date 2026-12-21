#!/bin/bash
# emberpocket/ans13_probe.sh - collect the facts the Ember Pocket ANS13 port needs from the real device.
#
# It only READS the system and writes ONE file: emberpocket/probe.txt (next to this script). It installs nothing, changes no
# setting and runs nothing but read-only commands and, for the loader check, "ember_pocket_native --help" (prints and exits).
# Run it from the ports menu ("Ember Pocket Probe.sh") or from a shell:  bash emberpocket/ans13_probe.sh
# Then copy emberpocket/probe.txt from the SD card and send it back.

SELF="${BASH_SOURCE[0]:-$0}"
DIR="$(cd "$(dirname "$SELF")" 2>/dev/null && pwd)"
OUT="$DIR/probe.txt"
BIN="$DIR/ember_pocket_native"
# A read-only card must not make the probe print "written" for a file that is not there: try the card, then /tmp.
if ! : > "$OUT" 2>/dev/null; then
  echo "Ember Pocket Probe: cannot write $OUT, trying /tmp/ember_probe.txt"
  OUT="/tmp/ember_probe.txt"
fi
GUIDS=()          # every SDL GUID printed below, looked up in the firmware's gamecontrollerdb.txt files afterwards

sect() { printf '\n===== %s =====\n' "$1"; }
have() { command -v "$1" >/dev/null 2>&1; }
run() { printf '$ %s\n' "$*"; "$@" 2>&1; }          # print the command, then its output (stderr included)
tmo() { if have timeout; then timeout 5 "$@"; else "$@"; fi; }

# GUID helpers shared with the launcher (the GUID form, the CRC-ignoring comparison and the "which devices are joysticks" rule live there).
HAVE_LIB=0
if [ -f "$DIR/pad_lib.sh" ]; then . "$DIR/pad_lib.sh" && HAVE_LIB=1; fi
sdl_guid() { ep_sdl_guid "$@"; }
sdl_name_guid() { ep_sdl_name_guid "$@"; }

{
echo "Ember Pocket ANS13 probe  $(date 2>/dev/null)"
echo "probe script: $SELF  (writes only $OUT)"

sect "os-release"
cat /etc/os-release 2>&1
for f in /etc/issue /etc/emuelec-release /etc/arkos-release; do [ -r "$f" ] && { echo "-- $f"; cat "$f"; }; done

sect "uname -a / cpu / board"
uname -a 2>&1
[ -r /proc/device-tree/model ] && { printf 'device-tree model: '; tr -d '\0' < /proc/device-tree/model; echo; }
[ -r /proc/device-tree/compatible ] && { printf 'device-tree compatible: '; tr '\0' ' ' < /proc/device-tree/compatible; echo; }
grep -m6 -E '^(model name|Features|CPU implementer|CPU part|Hardware)' /proc/cpuinfo 2>&1
have nproc && echo "cores: $(nproc)"

sect "userland bitness (uname -m shows only the kernel)"
printf '/bin/sh first bytes: '; od -An -tx1 -N5 /bin/sh 2>&1
bc="$(od -An -tx1 -j4 -N1 /bin/sh 2>/dev/null | tr -d ' ')"
case "$bc" in 02) echo "ELF class 02 = 64-bit userland (the aarch64 port binary can run)" ;; 01) echo "ELF class 01 = 32-bit userland (the aarch64 port binary will NOT run)" ;; *) echo "ELF class: unknown ('$bc')" ;; esac
have file && file -L /bin/sh 2>&1
echo "ld.so: $(ls /lib/ld-linux-aarch64.so.1 /lib64/ld-linux-aarch64.so.1 /lib/ld-linux-armhf.so.3 2>/dev/null | tr '\n' ' ')"

sect "glibc (ldd --version)"
if have ldd; then ldd --version 2>&1 | head -2; else echo "no ldd"; fi
for l in /lib/aarch64-linux-gnu/libc.so.6 /lib/libc.so.6 /lib64/libc.so.6 /usr/lib/libc.so.6; do
  [ -e "$l" ] && { echo "-- $l"; ls -l "$l"; tmo "$l" 2>&1 | head -1; }
done

sect "memory"
have free && free -m 2>&1
grep -E '^(MemTotal|MemFree|MemAvailable|SwapTotal)' /proc/meminfo 2>&1

sect "user"
echo "whoami: $(whoami 2>&1)"
echo "id: $(id 2>&1)"
echo "sudo: $(command -v sudo || echo none)"
echo "bash: ${BASH_VERSION:-unknown}"

sect "libSDL2 (files and versions)"
for d in /usr/lib /usr/lib64 /lib /lib64 /usr/lib/aarch64-linux-gnu /lib/aarch64-linux-gnu /usr/local/lib /opt/lib /usr/lib/arm-linux-gnueabihf /storage/.config/emuelec/lib /storage/roms/ports/lib "$DIR/libs"; do
  [ -d "$d" ] && ls -l "$d"/libSDL2* 2>/dev/null
done
if have ldconfig; then echo "-- ldconfig -p"; ldconfig -p 2>/dev/null | grep -iE 'libSDL2|libEGL|libGLES|libgbm|libmali|libdrm|libasound'; fi
have sdl2-config && echo "sdl2-config --version: $(sdl2-config --version 2>&1)"
if have dpkg; then echo "-- dpkg"; dpkg -l 2>/dev/null | grep -iE 'libsdl2|libmali|libegl|libgles|libgbm'; fi
for l in /usr/lib/aarch64-linux-gnu/libSDL2-2.0.so.0 /usr/lib/libSDL2-2.0.so.0 /lib/libSDL2-2.0.so.0 /usr/lib64/libSDL2-2.0.so.0; do
  [ -e "$l" ] && { echo "-- $l"; ls -lL "$l"; grep -aoE 'SDL-[0-9]+\.[0-9]+\.[0-9]+|hg-[0-9]+:[0-9a-f]+|[0-9]\.[0-9]+\.[0-9]+-[a-z0-9]+' "$l" 2>/dev/null | sort -u | head -5; }
done

sect "the port binary (does it start on this loader?)"
if [ -f "$BIN" ]; then
  ls -l "$BIN"
  if have ldd; then echo "-- ldd"; ldd "$BIN" 2>&1; fi
  echo "-- ember_pocket_native --help (first line; rc follows)"
  tmo "$BIN" --help 2>&1 | head -1
  echo "rc: ${PIPESTATUS[0]}   (126 = not executable here / noexec mount; 127 = loader or library missing)"
else
  echo "no $BIN"
fi

sect "input devices (SDL names/GUIDs)"
echo "(SDL 2.0.x joystick name = the evdev name below; the GUID is computed the way SDL does.)"
[ -d /dev/input ] && run ls -l /dev/input
[ -d /dev/input/by-path ] && run ls -l /dev/input/by-path
if [ -r /proc/bus/input/devices ]; then
  name=""; bus=""; ven=""; pro=""; ver=""; handlers=""
  while IFS= read -r line; do
    case "$line" in
      I:*) bus="${line#*Bus=}"; bus="${bus%% *}"; ven="${line#*Vendor=}"; ven="${ven%% *}"
           pro="${line#*Product=}"; pro="${pro%% *}"; ver="${line#*Version=}"; ver="${ver%% *}" ;;
      N:*) name="${line#*Name=}" ;;
      H:*) handlers="${line#*Handlers=}" ;;
      "")  if [ -n "$name" ]; then
             case "$handlers" in
               *js[0-9]*|*joydev*) kind="joystick" ;;
               *) kind="" ;;
             esac
             case "$name$handlers" in
               *oypad*|*amepad*|*ontroller*|*joystick*|*js[0-9]*|*keys*|*Advance*) kind="${kind:-input}"; show=1 ;;
               *) show=0 ;;
             esac
             if [ "$show" = 1 ]; then
               g="$(sdl_guid "$bus" "$ven" "$pro" "$ver" 2>/dev/null)"
               known="no"
               [ "$HAVE_LIB" = 1 ] && [ -f "$DIR/gamecontrollerdb.txt" ] && ep_guid_covered "$g" < "$DIR/gamecontrollerdb.txt" >/dev/null && known="YES (in gamecontrollerdb.txt)"
               echo "device: $name | handlers:$handlers | Bus=$bus Vendor=$ven Product=$pro Version=$ver"
               echo "SDL GUID (vendor/product form): $g | in shipped db: $known"
               GUIDS+=("$g")
               if [ $((16#${ven:-0})) -eq 0 ] || [ $((16#${pro:-0})) -eq 0 ]; then
                 gn="$(sdl_name_guid "$bus" "${name//\"/}" 2>/dev/null)"
                 echo "SDL GUID (name form, used by SDL when vendor or product is 0): $gn"
                 GUIDS+=("$gn")
               fi
             fi
           fi
           name=""; handlers="" ;;
    esac
  done < /proc/bus/input/devices
  echo "-- full /proc/bus/input/devices"
  cat /proc/bus/input/devices 2>&1
fi

sect "EmulationStation input config (es_input.cfg): the real SDL deviceName / deviceGUID and the button, hat or axis ids"
ESDIRS=(/etc/emulationstation "$HOME/.emulationstation" /storage/.emulationstation /storage/.config/emulationstation /home/ark/.emulationstation)
esfound=0
for d in "${ESDIRS[@]}"; do
  f="$d/es_input.cfg"
  if [ -r "$f" ]; then
    esfound=1
    echo "-- $f ($(wc -c < "$f" 2>/dev/null) bytes)"
    head -n 400 "$f" 2>&1
  fi
done
[ "$esfound" = 0 ] && echo "no es_input.cfg in: ${ESDIRS[*]}"

sect "EmulationStation systems (es_systems.cfg): the ports stanza (path and command) = where the Ports menu looks"
esfound=0
for d in "${ESDIRS[@]}"; do
  f="$d/es_systems.cfg"
  if [ -r "$f" ]; then
    esfound=1
    echo "-- $f"
    awk '/<system>/ {buf=""; on=1} on {buf=buf $0 "\n"} /<\/system>/ {if (on && buf ~ /<name>ports<\/name>/) printf "%s", buf; on=0; buf=""}' "$f" 2>&1
    echo "(lines mentioning ports in this file: $(grep -c -i 'ports' "$f" 2>/dev/null))"
  fi
done
[ "$esfound" = 0 ] && echo "no es_systems.cfg in: ${ESDIRS[*]}"

sect "ports folder layout (is there a ports_scripts folder next to ports?)"
for r in "$DIR/../.." /roms /storage/roms /roms2 /userdata/roms; do
  [ -d "$r" ] || continue
  echo "-- $(cd "$r" 2>/dev/null && pwd): ports=$([ -d "$r/ports" ] && echo yes || echo no) ports_scripts=$([ -d "$r/ports_scripts" ] && echo yes || echo no)"
  for sub in ports ports_scripts; do
    if [ -d "$r/$sub" ]; then
      printf '   %s: %s entries; .sh files: ' "$sub" "$(ls "$r/$sub" 2>/dev/null | wc -l)"
      for x in "$r/$sub"/*.sh; do [ -f "$x" ] && printf '[%s] ' "${x##*/}"; done
      echo
    fi
  done
done

sect "firmware gamecontrollerdb.txt files and whether the GUIDs above are in them"
dbs=()
for f in /opt/inttools/gamecontrollerdb.txt /storage/.config/SDL-GameControllerDB/gamecontrollerdb.txt ${EMBER_POCKET_FWDB:+"$EMBER_POCKET_FWDB"} /usr/share/sdl2-gamecontrollerdb/gamecontrollerdb.txt \
         /usr/share/SDL_GameControllerDB/gamecontrollerdb.txt /roms/tools/PortMaster/gamecontrollerdb.txt /roms2/tools/PortMaster/gamecontrollerdb.txt \
         /storage/roms/tools/PortMaster/gamecontrollerdb.txt /opt/system/Tools/PortMaster/gamecontrollerdb.txt /opt/tools/PortMaster/gamecontrollerdb.txt \
         "${XDG_DATA_HOME:-$HOME/.local/share}/PortMaster/gamecontrollerdb.txt" "$DIR/../tools/PortMaster/gamecontrollerdb.txt" \
         "$DIR/../../tools/PortMaster/gamecontrollerdb.txt" /roms/ports/PortMaster/gamecontrollerdb.txt /storage/roms/ports/PortMaster/gamecontrollerdb.txt; do
  [ -r "$f" ] && dbs+=("$f")
done
if [ "${#dbs[@]}" = 0 ]; then echo "no gamecontrollerdb.txt found at the usual places"; fi
for f in "${dbs[@]}"; do
  echo "-- $f: $(wc -l < "$f" 2>/dev/null) lines, $(grep -c 'platform:Linux' "$f" 2>/dev/null) Linux lines, $(grep -c '^19' "$f" 2>/dev/null) bus-0x19 (handheld) lines"
  for g in "${GUIDS[@]}"; do
    # the name CRC (characters 5-8) is ignored, like the launcher does
    m="$(ep_guid_covered "$g" < "$f" 2>/dev/null)"
    echo "   $g: ${m:-not in this file}"
  done
done
[ "${#GUIDS[@]}" = 0 ] && echo "(no joystick GUIDs were computed above)"

sect "pad coverage: would the launcher's safety timer arm? (same rule as Ember Pocket.sh section 4/6)"
if [ "$HAVE_LIB" = 1 ]; then
  echo "joysticks = input devices with a jsN handler (keyboards, adc-keys, power keys are not):"
  ep_joystick_guids | sed 's/^/   /'
  JOYS="$(ep_joystick_guids)"
  if [ -z "$JOYS" ]; then
    echo "no joystick found: the timer WOULD arm (90 s)"
  else
    covered_any=""
    while IFS= read -r jl; do
      g="${jl%% *}"
      where=""
      for f in "$DIR/gamecontrollerdb.txt" "${dbs[@]}" ${SDL_GAMECONTROLLERCONFIG_FILE:+"$SDL_GAMECONTROLLERCONFIG_FILE"}; do
        [ -r "$f" ] || continue
        tr -d '\r' < "$f" | ep_guid_covered "$g" >/dev/null && { where="$f"; break; }
      done
      echo "   $jl -> ${where:+covered by $where}${where:-NOT covered}"
      [ -n "$where" ] && covered_any=1
    done <<< "$JOYS"
    if [ -n "$covered_any" ]; then
      echo "verdict: the safety timer would be OFF (a connected joystick is mapped; the launcher exports Linux lines of these files, capped at 120000 bytes, bus-0x19 first)"
    else
      echo "verdict: the safety timer WOULD ARM (90 s) until emberpocket/pad_ok exists"
    fi
  fi
else
  echo "pad_lib.sh missing next to the probe: no verdict"
fi
echo "pad_ok: $([ -f "$DIR/pad_ok" ] && echo exists || echo "does not exist")   EMBER_POCKET_TRIAL_SECS=${EMBER_POCKET_TRIAL_SECS:-(unset)}   SDL_GAMECONTROLLERCONFIG_FILE=${SDL_GAMECONTROLLERCONFIG_FILE:-(unset)}"

sect "EmuELEC / EmulationStation service (how the launcher hands over; read-only)"
echo "systemctl: $(command -v systemctl || echo none)   systemd-run: $(command -v systemd-run || echo none)   timeout: $(command -v timeout || echo none)   unzip: $(command -v unzip || echo none)"
have systemctl && { echo "$(systemctl --version 2>&1 | head -1)"; echo "emustation is-active: $(systemctl is-active emustation 2>&1)"; echo "-- systemctl cat emustation.service"; systemctl cat emustation.service 2>&1 | head -30; echo "emberpocket-game unit: $(systemctl is-active emberpocket-game 2>&1)"; }
ls -l /var/lock/start.games 2>&1
[ -d /storage/.config/emulationstation ] && echo "/storage/.config/emulationstation: present (the launcher treats this as EmuELEC)" || echo "/storage/.config/emulationstation: absent (the launcher runs the game directly, no systemctl)"
have gptokeyb && echo "gptokeyb on PATH: $(command -v gptokeyb)"
have journalctl && { echo "-- last journal lines of the launcher unit (if it ran)"; journalctl -u emberpocket-game -n 25 --no-pager 2>&1 | tail -25; }

sect "display (framebuffer / DRM)"
for fb in /sys/class/graphics/fb*; do
  [ -d "$fb" ] || continue
  echo "$fb: size=$(cat "$fb/virtual_size" 2>/dev/null) bpp=$(cat "$fb/bits_per_pixel" 2>/dev/null) name=$(cat "$fb/name" 2>/dev/null) rotate=$(cat "$fb/rotate" 2>/dev/null)"
done
have fbset && fbset -s 2>&1
for m in /sys/class/drm/card*-*/modes; do [ -r "$m" ] && echo "$m: $(head -3 "$m" | tr '\n' ' ') status=$(cat "$(dirname "$m")/status" 2>/dev/null)"; done
[ -d /dev/dri ] && run ls -l /dev/dri
for e in /sys/class/graphics/fb0/modes /sys/class/graphics/fb0/stride; do [ -r "$e" ] && echo "$e: $(cat "$e" 2>/dev/null | head -3 | tr '\n' ' ')"; done

sect "storage / mounts (noexec? FAT/exFAT?)"
mount 2>/dev/null | grep -E ' /(roms|storage|userdata|boot|opt|dev/shm|tmp)[^ ]* ' | head -20
echo "script dir mount: $(df "$DIR" 2>/dev/null | tail -1)"

sect "PortMaster (control.txt)"
found=0
for c in /opt/system/Tools/PortMaster /opt/tools/PortMaster "${XDG_DATA_HOME:-$HOME/.local/share}/PortMaster" /roms/ports/PortMaster \
         /roms2/ports/PortMaster /storage/roms/ports/PortMaster /roms/tools/PortMaster /roms2/tools/PortMaster /storage/roms/tools/PortMaster \
         "$DIR/../PortMaster" "$DIR/../tools/PortMaster" "$DIR/../../tools/PortMaster"; do
  if [ -d "$c" ]; then
    echo "PortMaster dir: $c   version: $(cat "$c/version" 2>/dev/null)   control.txt: $([ -f "$c/control.txt" ] && echo YES || echo no)"
    [ -f "$c/control.txt" ] && found=1
  fi
done
echo "control.txt found anywhere: $([ "$found" = 1 ] && echo YES || echo NO)"
for pd in /opt/inttools /opt/system/Tools/PortMaster /opt/tools/PortMaster /roms/tools/PortMaster /roms2/tools/PortMaster /storage/roms/tools/PortMaster \
          /roms/ports/PortMaster /storage/roms/ports/PortMaster "${XDG_DATA_HOME:-$HOME/.local/share}/PortMaster" "$DIR/../tools/PortMaster" "$DIR/../../tools/PortMaster" "$DIR/../PortMaster"; do
  for h in gptokeyb oga_controls; do [ -e "$pd/$h" ] && echo "$h: $pd/$h $([ -x "$pd/$h" ] && echo '(executable)' || echo '(NOT executable)')"; done
done
[ -e /dev/uinput ] && ls -l /dev/uinput

sect "environment (display/audio drivers)"
env 2>/dev/null | grep -E '^(SDL_|XDG_RUNTIME_DIR|DISPLAY|WAYLAND|HOME=|PATH=|LD_LIBRARY_PATH)' | sort
[ -d /proc/asound ] && { echo "-- /proc/asound/cards"; cat /proc/asound/cards 2>&1; }

sect "last 50 lines of the port log ($DIR/log.txt)"
if [ -f "$DIR/log.txt" ]; then tail -n 50 "$DIR/log.txt" 2>&1; else echo "(no log.txt yet: start Ember Pocket once, then run the probe again)"; fi

echo
echo "end of probe"
} > "$OUT" 2>&1

if [ -s "$OUT" ]; then
  echo "Probe written: $OUT"
else
  echo "Probe FAILED: $OUT was not written (is the card read-only?)"
fi
sleep 3
exit 0
