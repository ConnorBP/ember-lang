#!/usr/bin/env bash
# tools/arkos/test_arkos.sh - host test (no handheld, no qemu) of "Ember Pocket.sh" (stub program) and of tools/package_arkos.sh.
# Usage: tools/arkos/test_arkos.sh      Prints "test_arkos: PASS" at the end. Scratch is mktemp -d; nothing is deleted.
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
PKG="$ROOT/tools/package_arkos.sh"
T="$(mktemp -d "${TMPDIR:-/tmp}/ember_arkos_test.XXXXXX")"
fails=0; n=0
ok()   { n=$((n + 1)); echo "ok   $*"; }
bad()  { n=$((n + 1)); fails=$((fails + 1)); echo "FAIL $*"; }
check() { local what="$1"; shift; if "$@" >/dev/null 2>&1; then ok "$what"; else bad "$what"; fi; }
refuse() { local what="$1"; shift; if "$@" >/dev/null 2>&1; then bad "$what (was accepted)"; else ok "$what"; fi; }

# a fake AArch64 program: a real ELF header (class 64, little endian, machine 0xb7) and 1.2 MB of padding
fake_elf() { { printf '\x7fELF\x02\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x02\x00\xb7\x00'; head -c 1200000 /dev/zero; printf '%s' "$2"; } > "$1"; }

# ---- 1. the launcher, with a stub program that records how it was started ----
mkport() {   # mkport DIR: a ports folder with the launcher and a stub program
    mkdir -p "$1/emberpocket/scripts" "$1/emberpocket/saves"
    sed 's|__DEFAULT_MARKET_URL__|https://market.test/api|' "$ROOT/tools/arkos/Ember Pocket.sh" > "$1/Ember Pocket.sh"
    cat > "$1/emberpocket/ember_pocket_native" <<'STUB'
#!/bin/bash
echo "ARGS: $*" > "$PWD/stub_args.txt"
echo "PWD: $PWD" >> "$PWD/stub_args.txt"
echo "PAD: ${SDL_GAMECONTROLLERCONFIG:-none}" >> "$PWD/stub_args.txt"
echo "ENV: dz=${EMBER_POCKET_STICK_DEADZONE-unset} rate=${EMBER_POCKET_AUDIO_RATE-unset} log=${EMBER_POCKET_PAD_LOG-unset} out=${EMBER_POCKET_AUDIO_OUT-unset} halo=${EMBER_HALO-unset} jit=${EMBER_JIT_LEVEL-unset}" >> "$PWD/stub_args.txt"
exit "${STUB_RC:-0}"
STUB
    chmod 644 "$1/emberpocket/ember_pocket_native"       # the launcher must make it executable itself (a FAT card has no mode bits)
}
P="$T/p1"; mkport "$P"
(cd / && bash "$P/Ember Pocket.sh") >/dev/null 2>&1
A="$P/emberpocket/stub_args.txt"
check "launcher starts the program from another working directory" test -f "$A"
check "launcher passes fullscreen and status" grep -q -- '--fullscreen .*--status on' "$A"
refuse "no ember.conf: no --border and no --display, so the choices of the settings screen (saves/settings.txt) are used" grep -q -e '--border' -e '--display' "$A"
printf 'EMBER_POCKET_BORDER=full\n' > "$P/emberpocket/ember.conf"
(cd / && bash "$P/Ember Pocket.sh") >/dev/null 2>&1
check "ember.conf names the border: it is passed, the look is not" bash -c "grep -q -- '--border full' '$A' && ! grep -q -- '--display' '$A'"
: > "$P/emberpocket/ember.conf"
check "launcher points the program at its own scripts and saves" grep -q -- "--scripts-dir $P/emberpocket/scripts --saves-dir $P/emberpocket/saves" "$A"
check "launcher bakes the market address in" grep -q -- '--market-url https://market.test/api' "$A"
check "launcher runs the program in its own folder" grep -q "^PWD: $P/emberpocket\$" "$A"
check "launcher writes a log with the exit code" grep -q '^exit rc=0$' "$P/emberpocket/log.txt"
# a program that fails: the log says so
STUB_RC=3 bash "$P/Ember Pocket.sh" >/dev/null 2>&1; check "launcher logs a failing exit code" grep -q '^exit rc=3$' "$P/emberpocket/log.txt"
# settings from a file written on a PC (CR LF line ends and a byte order mark)
printf '\xef\xbb\xbfEMBER_POCKET_DISPLAY=crt\r\nEMBER_POCKET_STATUS=off\r\n' > "$P/emberpocket/ember.conf"
bash "$P/Ember Pocket.sh" >/dev/null 2>&1
check "ember.conf with CR LF and a BOM is read" grep -q -- '--display crt --status off' "$A"
# ember.conf is read, never run: commands, expansions and unknown names in it do nothing, the known names still count
printf '%s\n' "touch '$T/pwned1'" "\$(touch '$T/pwned2')" "EMBER_POCKET_DISPLAY=\$(touch '$T/pwned3')" 'EMBER_POCKET_STATUS=off;touch "'"$T"'/pwned4"' "PATH=/nonexistent" "EMBER_POCKET_EXTRA_ARGS=--evil" "FOO=bar" 'EMBER_POCKET_BORDER=full # a comment' > "$P/emberpocket/ember.conf"
bash "$P/Ember Pocket.sh" >/dev/null 2>&1
check "ember.conf: no command in it ran" bash -c "! ls '$T'/pwned* >/dev/null 2>&1"
check "ember.conf: a known name with a plain value still counts (a trailing comment is dropped)" grep -q -- '--border full' "$A"
check "ember.conf: a value is text, not shell (a substitution is passed on as the letters it is)" grep -q -F -- '--display $(touch' "$A"
check "ember.conf: an unknown name (PATH, EXTRA_ARGS) changes nothing" bash -c "! grep -q -- '--evil' '$A' && grep -q -- '^ARGS: ' '$A'"
# a value in quotes with a comment after it (fine while the file was shell), and the names the program reads itself (README: the stick's deadzone)
printf '%s\n' 'EMBER_POCKET_DISPLAY="crt"   # my look' "EMBER_POCKET_BORDER = 'full'" 'export EMBER_POCKET_STICK_DEADZONE=8000' 'EMBER_POCKET_AUDIO_RATE=$(id)' 'EMBER_POCKET_AUDIO_OUT=alsa' 'EMBER_POCKET_PAD_LOG="1"' 'EMBER_HALO=try' 'EMBER_JIT_LEVEL=0' > "$P/emberpocket/ember.conf"
bash "$P/Ember Pocket.sh" >/dev/null 2>&1
check "ember.conf: a value in quotes followed by a comment counts without its quotes" grep -q -- '--border full --display crt ' "$A"
check "ember.conf: the stick's deadzone, the pad log, the way to the sound card, the trial of the display and the level of the machine code reach the program, a value that is not a short word or number does not" grep -q -- '^ENV: dz=8000 rate=unset log=1 out=alsa halo=try jit=0$' "$A"
: > "$P/emberpocket/ember.conf"
bash "$P/Ember Pocket.sh" >/dev/null 2>&1
check "without the line nobody asks for the trial of the display" grep -q -- '^ENV: .* halo=unset jit=unset$' "$A"
printf '\xef\xbb\xbfEMBER_POCKET_DISPLAY=crt\r\nEMBER_POCKET_STATUS=off\r\n' > "$P/emberpocket/ember.conf"
bash "$P/Ember Pocket.sh" >/dev/null 2>&1
check "launcher passes the settings of the runner hook" bash -c "EMBER_POCKET_RUNNER='echo RUNNER' bash '$P/Ember Pocket.sh' >/dev/null 2>&1; grep -q '^RUNNER ./ember_pocket_native --fullscreen' '$P/emberpocket/log.txt'"
# the script in ports_scripts, the data in ports (the EmuELEC layout): found through ../ports
Q="$T/p2"; mkport "$Q/ports"; mkdir -p "$Q/ports_scripts"; cp "$Q/ports/Ember Pocket.sh" "$Q/ports_scripts/Ember Pocket.sh"
(cd "$Q/ports_scripts" && bash "Ember Pocket.sh") >/dev/null 2>&1
check "launcher in ports_scripts finds emberpocket in ../ports" grep -q -- "--scripts-dir $Q/ports/emberpocket/scripts" "$Q/ports/emberpocket/stub_args.txt"
# EmuELEC: the entry in ports hands over to the entry in ports_scripts and does not start the program itself
R="$T/p3"; mkport "$R/ports"; mkdir -p "$R/ports_scripts" "$R/es_cfg"
printf '#!/bin/bash\necho HANDOVER "$@" > "%s/handover.txt"\n' "$R" > "$R/ports_scripts/Ember Pocket.sh"
EMBER_POCKET_ES_CFG_DIR="$R/es_cfg" bash "$R/ports/Ember Pocket.sh" arg1 >/dev/null 2>&1
check "on EmuELEC the ports entry hands over to ports_scripts" grep -q '^HANDOVER arg1$' "$R/handover.txt"
check "on EmuELEC the ports entry does not start the program" test ! -f "$R/ports/emberpocket/stub_args.txt"
# the handover never loops: the script in ports_scripts started by itself runs the program
rm -f "$R/handover.txt"
cp "$R/ports/Ember Pocket.sh" "$R/ports_scripts/Ember Pocket.sh"
EMBER_POCKET_ES_CFG_DIR="$R/es_cfg" bash "$R/ports_scripts/Ember Pocket.sh" >/dev/null 2>&1
check "launcher in ports_scripts with a launcher beside it does not hand over to itself" test -f "$R/ports/emberpocket/stub_args.txt"
# the folder is missing
mkdir -p "$T/p4"; sed 's|__DEFAULT_MARKET_URL__|x|' "$ROOT/tools/arkos/Ember Pocket.sh" > "$T/p4/Ember Pocket.sh"
refuse "launcher without emberpocket/ exits with an error" bash -c "bash '$T/p4/Ember Pocket.sh' >/dev/null 2>&1"

# ---- 2. the package script ----
BIN="$T/bin1"; fake_elf "$BIN" "version one"
OUT="$T/card"
check "package_arkos writes a ports folder" bash "$PKG" --bin "$BIN" --out "$OUT"
check "the launcher is written and has no placeholder left" bash -c "test -f '$OUT/Ember Pocket.sh' && ! grep -q __DEFAULT_MARKET_URL__ '$OUT/Ember Pocket.sh' && bash -n '$OUT/Ember Pocket.sh'"
check "the program is in place" cmp -s "$BIN" "$OUT/emberpocket/ember_pocket_native"
check "the picture, README and port.json are there" bash -c "test -f '$OUT/images/ember_pocket.png' && test -f '$OUT/emberpocket/README.txt' && python3 -I -c 'import json,sys; json.load(open(sys.argv[1]))' '$OUT/emberpocket/port.json'"
nsrc="$(ls "$ROOT"/console/carts/*.ember | wc -l)"; ndst="$(ls "$OUT"/emberpocket/scripts/*.ember | wc -l)"
if [ "$nsrc" = "$ndst" ] && [ "$ndst" -gt 5 ]; then ok "all $ndst games are in scripts/"; else bad "games: $nsrc in console/carts, $ndst copied"; fi
check "no save file travels with the games" bash -c "! ls '$OUT'/emberpocket/scripts/ | grep -E '\\.(sav|epsav)\$'"
check "the gamelist is well formed and has the entry once" bash -c "python3 -I -c \"import sys,xml.dom.minidom as m; d=m.parse(sys.argv[1]); p=[n.firstChild.data for n in d.getElementsByTagName('path')]; assert p==['./Ember Pocket.sh'], p\" '$OUT/gamelist.xml'"
check "the program runs from the package (stub swapped in)" bash -c "cp '$T/p1/emberpocket/ember_pocket_native' '$OUT/emberpocket/ember_pocket_native' && bash '$OUT/Ember Pocket.sh' >/dev/null 2>&1; grep -q -- '--scripts-dir $OUT/emberpocket/scripts' '$OUT/emberpocket/stub_args.txt'"
# refusals
printf '\x7fELF\x02\x01\x01\x00\x00\x00\x00\x00\x00\x00\x00\x00\x02\x00\x3e\x00' > "$T/x86.bin"; head -c 1200000 /dev/zero >> "$T/x86.bin"
refuse "an x86-64 program is refused" bash "$PKG" --bin "$T/x86.bin" --out "$T/never1"
head -c 3000 "$BIN" > "$T/short.bin"; refuse "a cut program is refused" bash "$PKG" --bin "$T/short.bin" --out "$T/never2"
head -c 1300000 /dev/zero > "$T/zero.bin"; refuse "a file that is no program is refused" bash "$PKG" --bin "$T/zero.bin" --out "$T/never3"
check "nothing was written for a refused program" bash -c "! test -e '$T/never1' && ! test -e '$T/never2' && ! test -e '$T/never3'"

# ---- 3. the update: saves, settings, own games and foreign gamelist entries stay ----
printf 'SAVE-A' > "$OUT/emberpocket/saves/last_ember.sav"
printf 'SAVE-B' > "$OUT/emberpocket/scripts/ember_pinball.epsav"
printf 'my own game' > "$OUT/emberpocket/scripts/mygame.ember"
printf 'EMBER_POCKET_DISPLAY=off\n' > "$OUT/emberpocket/ember.conf"
printf '<?xml version="1.0"?>\n<gameList>\n\t<game>\n\t\t<path>./Other.sh</path>\n\t\t<name>Other</name>\n\t</game>\n</gameList>\n' > "$OUT/gamelist.xml"
BIN2="$T/bin2"; fake_elf "$BIN2" "version two"
check "update over an installation works" bash "$PKG" --bin "$BIN2" --out "$OUT"
check "update replaces the program" cmp -s "$BIN2" "$OUT/emberpocket/ember_pocket_native"
check "update keeps the save in saves/" bash -c "test \"\$(cat '$OUT/emberpocket/saves/last_ember.sav')\" = SAVE-A"
check "update keeps the save beside the games" bash -c "test \"\$(cat '$OUT/emberpocket/scripts/ember_pinball.epsav')\" = SAVE-B"
check "update keeps the player's own game" bash -c "test \"\$(cat '$OUT/emberpocket/scripts/mygame.ember')\" = 'my own game'"
check "update keeps ember.conf" bash -c "test \"\$(cat '$OUT/emberpocket/ember.conf')\" = 'EMBER_POCKET_DISPLAY=off'"
check "update keeps a foreign gamelist entry and adds ours once" bash -c "python3 -I -c \"import sys,xml.dom.minidom as m; d=m.parse(sys.argv[1]); p=[n.firstChild.data for n in d.getElementsByTagName('path')]; assert sorted(p)==['./Ember Pocket.sh','./Other.sh'], p\" '$OUT/gamelist.xml'"
bash "$PKG" --bin "$BIN2" --out "$OUT" >/dev/null 2>&1
check "a third run adds nothing twice" bash -c "test \$(grep -c 'Ember Pocket.sh' '$OUT/gamelist.xml') = 1"
check "no half written file is left behind" bash -c "! find '$OUT' -name '*.part' | grep -q ."
# a broken gamelist is refused and stays as it was
printf '<gameList><game>' > "$OUT/gamelist.xml"; cp "$OUT/gamelist.xml" "$T/broken.xml"
refuse "a broken gamelist stops the update" bash "$PKG" --bin "$BIN2" --out "$OUT"
check "the broken gamelist is not overwritten" cmp -s "$T/broken.xml" "$OUT/gamelist.xml"

# ---- 4. the zip ----
Z="$T/out/ember.zip"
check "package_arkos --zip works" bash "$PKG" --bin "$BIN" --zip "$Z"
check "the zip tests clean" unzip -tq "$Z"
check "the zip holds the launcher, the program and the gamelist but no save" bash -c "unzip -Z1 '$Z' > '$T/zip.lst'; grep -qx 'Ember Pocket.sh' '$T/zip.lst' && grep -qx emberpocket/ember_pocket_native '$T/zip.lst' && grep -qx gamelist.xml '$T/zip.lst' && ! grep -E '\\.(sav|epsav)\$|^emberpocket/saves/.' '$T/zip.lst'"

# ---- 4b. the PortMaster bundle's launcher: ember.conf gives the level of the machine code, read and never run, and nothing else ----
PMB="$T/pm"; fake_elf "$T/pm_bin" pm
check "package_portmaster --stage-only works" bash "$ROOT/tools/package_portmaster.sh" --stage-only --bin "$T/pm_bin" --out "$PMB"
# PortMaster itself, stubbed: its control.txt names the folder of the games and brings the functions the launcher calls
mkdir -p "$T/xdg/PortMaster"
printf '%s\n' 'directory="${PM_ROOT#/}"' 'sdl_controllerconfig=none' 'ESUDO=' 'get_controls() { :; }' 'pm_platform_helper() { :; }' 'pm_finish() { :; }' > "$T/xdg/PortMaster/control.txt"
mkdir -p "$PMB/ports"; mv "$PMB/emberpocket" "$PMB/ports/emberpocket"
cat > "$PMB/ports/emberpocket/ember_pocket_native" <<'STUB'
#!/bin/bash
echo "JIT: ${EMBER_JIT_LEVEL-unset}" > "$PWD/stub_args.txt"
STUB
pm_level() {   # pm_level TEXT: what the program is given with this ember.conf
    printf "$1" > "$PMB/ports/emberpocket/ember.conf"
    env -u EMBER_JIT_LEVEL PM_ROOT="$PMB" XDG_DATA_HOME="$T/xdg" HOME="$T" bash "$PMB/Ember Pocket.sh" >/dev/null 2>&1; sleep 0.2
    cat "$PMB/ports/emberpocket/stub_args.txt"
}
if [ -d /opt/system/Tools/PortMaster ] || [ -d /opt/tools/PortMaster ]; then echo "skip PortMaster is installed here"; else
    check "PortMaster: EMBER_JIT_LEVEL=0 in ember.conf reaches the program" test "$(pm_level 'EMBER_JIT_LEVEL=0\n')" = "JIT: 0"
    check "PortMaster: also from a file with a BOM and CR LF, the last line counts" test "$(pm_level '\xef\xbb\xbfEMBER_JIT_LEVEL=1\r\n# x\r\n EMBER_JIT_LEVEL = 2 \r\n')" = "JIT: 2"
    check "PortMaster: no such line: the program's own default" test "$(pm_level 'FOO=1\n')" = "JIT: unset"
    check "PortMaster: another value, or a command behind it, is not taken" test "$(pm_level 'EMBER_JIT_LEVEL=7\nEMBER_JIT_LEVEL=0; touch '"$T"'/pwned_pm\nEMBER_JIT_LEVEL=$(touch '"$T"'/pwned_pm)\n')" = "JIT: unset"
    check "PortMaster: and no command in ember.conf ran" test ! -e "$T/pwned_pm"
fi

# ---- 5. the sysroot recipe and the program build refuse what they must (no network: the files are there already) ----
DEBS="$T/debs"; mkdir -p "$DEBS"; echo "not a package" > "$DEBS/libc6_2.28-10+deb10u1_arm64.deb"
refuse "the sysroot recipe refuses a package that does not match its pinned SHA-256" bash "$ROOT/tools/make_oldglibc_sysroot.sh" "$T/sysroot_never" --debs-dir "$DEBS"
check "and unpacks nothing" bash -c "! find '$T/sysroot_never' -type f | grep -q ."
mkdir -p "$T/notempty"; echo x > "$T/notempty/f"
refuse "the sysroot recipe refuses a folder that is not empty" bash "$ROOT/tools/make_oldglibc_sysroot.sh" "$T/notempty" --debs-dir "$DEBS"
refuse "the program build refuses an x86-64 program" bash "$ROOT/tools/build_handheld_runtime.sh" --bin /bin/sh --out "$T/rt_never"

echo "test_arkos: $n checks, $fails failed (scratch $T)"
[ "$fails" = 0 ] && echo "test_arkos: PASS"
exit "$fails"
