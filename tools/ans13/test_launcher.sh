#!/bin/bash
# tools/ans13/test_launcher.sh - host test of "Ember Pocket.sh" with stubs (no device, no root, no systemd needed).
# Scenarios: EmuELEC layout (stage 1 hands over with systemd-run, stage 2 stops/starts emustation incl. SIGTERM and crash), ArkOS layout
# (no systemctl call at all), modern PortMaster stub (multi-word GPTOKEYB, a 470 KB sdl_controllerconfig that must be capped), noexec,
# the safety timer (mapped pad = off, unmapped pad = armed and fires), BOM + CRLF ember.conf, the retry ladder.
# It never deletes anything: everything happens under a fresh mktemp -d (printed at the end).
# Usage: tools/ans13/test_launcher.sh
set -u
REPO="$(cd "$(dirname "$0")/../.." && pwd)"
SRC="$REPO/tools/ans13"
ROOT="$(mktemp -d "${TMPDIR:-/tmp}/ember_ans13_launcher_test.XXXXXX")"
PASS=0; FAIL=0
ok()   { PASS=$((PASS + 1)); echo "  ok   $1"; }
bad()  { FAIL=$((FAIL + 1)); echo "  FAIL $1"; }
check() { if eval "$2"; then ok "$1"; else bad "$1  [$2]"; fi; }

# ---- fixtures ----------------------------------------------------------------------------------------------------------------------
# a stub for ember_pocket_native: records its argv and the size of the mapping it got; STUB_MODE = quick | sleep | fail | noexec
make_bin() { # make_bin <file>
  cat > "$1" <<'STUB'
#!/bin/bash
case "$1" in --help) [ "${STUB_NOEXEC:-0}" = 1 ] && case "$0" in "${STUB_EXEC_AT:-/dev/shm}"/emberpocket-bin.*) ;; *) exit 126 ;; esac; echo "stub help"; [ "${STUB_GATE:-0}" = 1 ] && echo "  --display-gate FIFO"; exit 0 ;; esac
{ echo "args: $*"; echo "maplen: ${#SDL_GAMECONTROLLERCONFIG}"; echo "pid: $$"; echo "env: dz=${EMBER_POCKET_STICK_DEADZONE-unset} rate=${EMBER_POCKET_AUDIO_RATE-unset} log=${EMBER_POCKET_PAD_LOG-unset} out=${EMBER_POCKET_AUDIO_OUT-unset} halo=${EMBER_HALO-unset} jit=${EMBER_JIT_LEVEL-unset}"; } >> "${STUB_OUT:-/dev/null}"
[ -n "${STUB_OUT:-}" ] && printf '%s\n' "$SDL_GAMECONTROLLERCONFIG" > "$STUB_OUT.map"
# --display-gate FIFO: like the program, wait for a byte (at most STUB_GATE_WAIT seconds), unless STUB_GATE_DEAF=1 (never reads the pipe)
echo "game-start" >> "${STUB_ORDER:-/dev/null}"
case " $* " in *" --display-gate "*)
  g=""; prev=""; for a in "$@"; do [ "$prev" = "--display-gate" ] && g="$a"; prev="$a"; done
  [ -p "$g" ] || { echo "gate-not-a-pipe" >> "${STUB_ORDER:-/dev/null}"; exit 4; }
  if [ "${STUB_GATE_DEAF:-0}" = 1 ]; then echo "gate-deaf" >> "${STUB_ORDER:-/dev/null}"
  else
    exec 6<>"$g"
    if read -r -t "${STUB_GATE_WAIT:-4}" -u 6 w; then echo "word-received" >> "${STUB_ORDER:-/dev/null}"; else echo "gate-timeout" >> "${STUB_ORDER:-/dev/null}"; fi
    exec 6>&-
  fi ;;
esac
case "${STUB_MODE:-quick}" in
  quick) sleep "${STUB_QUICK_SECS:-2}"; exit 0 ;;
  sleep) trap 'exit 0' TERM; sleep "${STUB_SLEEP_SECS:-30}" & wait; exit 0 ;;
  stubborn) trap '' TERM; sleep 60; exit 0 ;;
  fail) exit 3 ;;
  crash) exit 139 ;;
  crash1) [ "$(grep -c '^args:' "$STUB_OUT")" = 1 ] && exit 139; sleep "${STUB_QUICK_SECS:-2}"; exit 0 ;;
esac
STUB
  chmod 755 "$1"
}
# stub commands on PATH that log their argv
make_cmd() { # make_cmd <bindir> <name> [body]
  { echo '#!/bin/bash'; echo "echo \"$2 \$*\" >> \"\${STUB_CALLS:-/dev/null}\""; echo "${3:-exit 0}"; } > "$1/$2"; chmod 755 "$1/$2"
}
# new_env <name> <layout: emuelec|ark|flat>: creates $ROOT/<name>/roms ..., prints the script path; sets T (test dir)
new_env() {
  T="$ROOT/$1"; mkdir -p "$T/roms" "$T/bin" "$T/state"
  case "$2" in
    emuelec) mkdir -p "$T/roms/ports_scripts" "$T/roms/ports/emberpocket"; SCRIPT_DIR="$T/roms/ports_scripts"; GD="$T/roms/ports/emberpocket" ;;
    ark|flat) mkdir -p "$T/roms/ports/emberpocket"; SCRIPT_DIR="$T/roms/ports"; GD="$T/roms/ports/emberpocket" ;;
  esac
  mkdir -p "$GD/scripts" "$GD/saves"
  make_bin "$GD/ember_pocket_native"
  cp "$SRC/pad_lib.sh" "$SRC/es_restore.sh" "$SRC/gamecontrollerdb.txt" "$SRC/emberpocket.gptk" "$SRC/ans13_probe.sh" "$GD/"
  sed "s|__DEFAULT_MARKET_URL__|https://example.invalid/api|g" "$SRC/Ember Pocket.sh" > "$SCRIPT_DIR/Ember Pocket.sh"
  cp "$SRC/Ember Pocket Probe.sh" "$SCRIPT_DIR/"
  make_cmd "$T/bin" systemctl 'case "$1" in is-active) case "$*" in *emberpocket-game*) exit "${STUB_UNIT_ACTIVE:-3}" ;; *) exit "${STUB_ES_ACTIVE:-0}" ;; esac ;; cat) exit 0 ;; esac; exit 0'
  make_cmd "$T/bin" systemd-run 'exit "${STUB_SYSTEMD_RUN_RC:-0}"'
  : > "$T/calls.log"; : > "$T/out.log"
}
# run_launcher <name> [env assignments ...]: runs with a clean-ish environment; PAD_DEV selects the /proc dump
run_launcher() {
  local name="$1"; shift
  env -i HOME="$T/home" PATH="$T/bin:/usr/bin:/bin" STUB_CALLS="$T/calls.log" STUB_OUT="$T/out.log" \
      EP_PROC_INPUT_DEVICES="${PAD_DEV:-$SRC/testdata/ans13_input_devices.txt}" EMBER_POCKET_ES_CFG_DIR="$T/escfg" \
      EMBER_POCKET_START_GAMES_LOCK="$T/state/start.games" EMBER_POCKET_FWDB="$T/fwdb.txt" "$@" \
      bash "$SCRIPT_DIR/Ember Pocket.sh" > "$T/stdout.txt" 2>&1
  echo $? > "$T/rc.txt"
}
LOGF() { cat "$GD/log.txt" 2>/dev/null; }
# a firmware db like the real one (257 KB, many platforms), with the real play_joystick line
make_fwdb() { # make_fwdb <file> <bytes>
  python3 - "$1" "$2" <<'PY'
import sys, random
random.seed(5)
out = ["# firmware db", "19000f6a706c61795f6a6f7973746900,play_joystick,a:b0,b:b1,back:b8,dpdown:b15,dpleft:b16,dpright:b17,dpup:b14,leftshoulder:b4,lefttrigger:b6,leftx:a0,lefty:a3,rightshoulder:b5,righttrigger:b7,rightx:a2,righty:a1,start:b9,x:b3,y:b2,platform:Linux,"]
n = 0
while sum(len(l) + 1 for l in out) < int(sys.argv[2]):
    n += 1
    plat = random.choice(["Windows", "Mac OS X", "Linux", "Android", "iOS"])
    out.append("%032x,Pad %d,a:b0,b:b1,x:b2,y:b3,back:b6,start:b7,dpup:h0.1,dpdown:h0.4,dpleft:h0.8,dpright:h0.2,platform:%s," % (random.getrandbits(128) | (1 << 124), n, plat))
open(sys.argv[1], "w").write("\n".join(out) + "\n")
PY
}

echo "== 1. EmuELEC layout: stage 1 (run by EmulationStation) =="
new_env emuelec1 emuelec; mkdir -p "$T/escfg"; make_fwdb "$T/fwdb.txt" 260000
run_launcher x STUB_MODE=quick
check "stage 1 ends with status 0" '[ "$(cat $T/rc.txt)" = 0 ]'
check "stage 1 calls systemd-run" 'grep -q "^systemd-run " $T/calls.log'
check "unit name emberpocket-game" 'grep -q -- "--unit=emberpocket-game" $T/calls.log'
check "ExecStopPost restarts EmulationStation (es_restore.sh)" 'grep -q "ExecStopPost=/bin/bash \"$GD/es_restore.sh\"" $T/calls.log'
check "stage 2 is flagged and gets HOME" 'grep -q -- "--setenv=EMBER_POCKET_IN_UNIT=1" $T/calls.log && grep -q -- "--setenv=HOME=" $T/calls.log'
check "the big mapping is not passed through systemd-run" '! grep -q "SDL_GAMECONTROLLERCONFIG=" $T/calls.log'
check "stage 1 does not stop emustation itself" '! grep -q "^systemctl stop" $T/calls.log'
check "stage 1 did not run the game" '[ ! -s $T/out.log ]'
check "log says where the game folder was found" 'LOGF | grep -q "found in .*/ports"'

echo "== 2. EmuELEC layout: stage 2 (inside the unit): the play_joystick pad is mapped, the timer must not arm =="
: > "$T/calls.log"
run_launcher x STUB_MODE=quick EMBER_POCKET_IN_UNIT=1
check "stage 2 stops then starts emustation" 'grep -n "^systemctl" $T/calls.log | grep -q "stop emustation" && grep -q "^systemctl --no-block start emustation" $T/calls.log'
check "stop comes before the game and start after" 'awk "/stop emustation/{s=NR} /start emustation/{t=NR} END{exit !(s && t && s<t)}" $T/calls.log'
check "pad check says COVERED by play_joystick" 'LOGF | grep -q "pad check: COVERED, joystick .play_joystick. (19000000706c61795f6a6f7973746900)"'
check "safety timer is off" 'LOGF | grep -q "safety timer: off (the pad is mapped"'
check "the game started once and exited 0" '[ "$(grep -c "^args:" $T/out.log)" = 1 ] && LOGF | grep -q "exited with status 0"'
check "start lock file recreated" '[ -e $T/state/start.games ]'
check "the exported mapping is under the cap" 'm=$(sed -n "s/^maplen: //p" $T/out.log | head -1); [ "$m" -gt 100 ] && [ "$m" -le 120000 ]'
check "the log reports the cut" 'LOGF | grep -q "bytes exported (cap 120000)"'

echo "== 3. EmuELEC: a crash of the game and a SIGTERM of the launcher both bring the menu back =="
: > "$T/calls.log"; : > "$T/out.log"
run_launcher x STUB_MODE=fail EMBER_POCKET_IN_UNIT=1
check "game failing at once: the retry ladder ran (3 starts)" '[ "$(grep -c "^args:" $T/out.log)" = 3 ]'
check "emustation started after the failed game" 'grep -q "^systemctl --no-block start emustation" $T/calls.log'
: > "$T/calls.log"; : > "$T/out.log"
run_launcher x STUB_MODE=crash1 EMBER_POCKET_IN_UNIT=1
check "a crash (status 139) is retried once with the same options: 2 starts" '[ "$(grep -c "^args:" $T/out.log)" = 2 ]'
check "the same-options retry keeps the audio (no --no-audio on either start)" '! grep "^args:" $T/out.log | grep -q -- "--no-audio"'
: > "$T/calls.log"; : > "$T/out.log"
run_launcher x STUB_MODE=crash EMBER_POCKET_IN_UNIT=1
check "a crash every time: same-options retry first, then the no-audio ladder (4 starts)" '[ "$(grep -c "^args:" $T/out.log)" = 4 ]'
check "the second start still has audio, the third does not" '[ "$(grep "^args:" $T/out.log | sed -n 2p | grep -c -- --no-audio)" = 0 ] && grep "^args:" $T/out.log | sed -n 3p | grep -q -- --no-audio'
: > "$T/calls.log"; : > "$T/out.log"
( env -i HOME="$T/home" PATH="$T/bin:/usr/bin:/bin" STUB_CALLS="$T/calls.log" STUB_OUT="$T/out.log" STUB_MODE=sleep STUB_SLEEP_SECS=30 \
    EP_PROC_INPUT_DEVICES="$SRC/testdata/ans13_input_devices.txt" EMBER_POCKET_ES_CFG_DIR="$T/escfg" EMBER_POCKET_START_GAMES_LOCK="$T/state/start.games" \
    EMBER_POCKET_FWDB="$T/fwdb.txt" EMBER_POCKET_IN_UNIT=1 bash "$SCRIPT_DIR/Ember Pocket.sh" > "$T/stdout2.txt" 2>&1 & echo $! > "$T/pid.txt"; wait )  &
sleep 4; kill -TERM "$(cat "$T/pid.txt")" 2>/dev/null; sleep 3
check "SIGTERM of the launcher: emustation started again" 'grep -q "^systemctl --no-block start emustation" $T/calls.log'
for p in $(sed -n 's/^pid: //p' "$T/out.log"); do kill "$p" 2>/dev/null; done

echo "== 4. EmuELEC: systemd-run fails -> emustation is NOT stopped, the game runs directly =="
new_env emuelec2 emuelec; mkdir -p "$T/escfg"; make_fwdb "$T/fwdb.txt" 3000
run_launcher x STUB_SYSTEMD_RUN_RC=1 STUB_MODE=quick STUB_QUICK_SECS=1
check "no systemctl stop" '! grep -q "^systemctl stop" $T/calls.log'
check "the game ran directly" '[ "$(grep -c "^args:" $T/out.log)" -ge 1 ] && LOGF | grep -q "systemd-run FAILED"'
echo "== 4b. emustation not running (script started over SSH with the menu stopped) -> direct run, nothing stopped or started =="
new_env emuelec3 emuelec; mkdir -p "$T/escfg"; make_fwdb "$T/fwdb.txt" 3000
run_launcher x STUB_ES_ACTIVE=3 STUB_MODE=quick STUB_QUICK_SECS=1
check "no systemd-run, no stop, no start" '! grep -q "^systemd-run\|^systemctl stop\|start emustation" $T/calls.log'
echo "== 4c. EMBER_POCKET_STOP_ES=0 and the unit already running =="
new_env emuelec4 emuelec; mkdir -p "$T/escfg"; make_fwdb "$T/fwdb.txt" 3000
run_launcher x EMBER_POCKET_STOP_ES=0 STUB_MODE=quick STUB_QUICK_SECS=1
check "STOP_ES=0: no systemctl call at all" '! grep -q "^systemctl\|^systemd-run" $T/calls.log && LOGF | grep -q "left running"'
new_env emuelec5 emuelec; mkdir -p "$T/escfg"; make_fwdb "$T/fwdb.txt" 3000
run_launcher x STUB_UNIT_ACTIVE=0 STUB_MODE=quick
check "a second start while the unit runs does nothing" 'LOGF | grep -q "already running" && [ ! -s $T/out.log ]'

echo "== 5. ArkOS layout (user ark, sudo, PortMaster 2.8, no control.txt, no EmuELEC): zero systemctl calls =="
new_env ark1 ark; make_fwdb "$T/fwdb.txt" 3000
mkdir -p "$T/pm28"; make_cmd "$T/bin" sudo 'exec "$@"'
PAD_DEV="$SRC/testdata/ans13_input_devices.txt" run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1
check "no systemctl / systemd-run call" '! grep -q "^systemctl\|^systemd-run" $T/calls.log'
check "the game ran, log says not EmuELEC-style" '[ "$(grep -c "^args:" $T/out.log)" = 1 ] && LOGF | grep -q "not EmuELEC-style"'
check "no PortMaster control.txt noted" 'LOGF | grep -q "PortMaster control.txt: none"'

echo "== 6. safety timer =="
printf 'I: Bus=0003 Vendor=1234 Product=5678 Version=0100\nN: Name="Mystery Pad"\nH: Handlers=js0 event6\n\n' > "$ROOT/unmapped.txt"
printf 'I: Bus=0019 Vendor=0001 Product=0001 Version=0100\nN: Name="adc-keys"\nH: Handlers=kbd event4\n\n' > "$ROOT/keysonly.txt"
new_env timer1 ark
PAD_DEV="$ROOT/unmapped.txt" run_launcher x STUB_MODE=sleep EMBER_POCKET_TRIAL_SECS=3
check "unmapped pad: timer ON" 'LOGF | grep -q "safety timer: ON (3s): joystick .Mystery Pad."'
check "unmapped pad: SIGTERM after 3 s, PAD NOT RECOGNISED, no pad_ok" 'LOGF | grep -q "3s are up, stopping the game" && LOGF | grep -q "PAD NOT RECOGNISED" && [ ! -f $GD/pad_ok ]'
new_env timer2 ark
PAD_DEV="$ROOT/keysonly.txt" run_launcher x STUB_MODE=sleep EMBER_POCKET_TRIAL_SECS=2
check "only adc-keys (no jsN): not a joystick, timer ON" 'LOGF | grep -q "safety timer: ON" && LOGF | grep -q "no joystick found"'
new_env timer3 ark
PAD_DEV="$T/does-not-exist" run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1
check "unreadable /proc dump: timer ON" 'LOGF | grep -q "safety timer: ON"'
new_env timer4 ark; : > "$GD/pad_ok"
PAD_DEV="$ROOT/unmapped.txt" run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1
check "pad_ok wins over an unmapped pad" 'LOGF | grep -q "safety timer: off (pad_ok exists)"'
new_env timer5 ark
PAD_DEV="$ROOT/unmapped.txt" run_launcher x STUB_MODE=quick STUB_QUICK_SECS=3
check "unmapped pad, player leaves after 3 s (status 0): pad_ok is created" '[ -f $GD/pad_ok ] && LOGF | grep -q "pad confirmed"'
new_env timer6 ark
printf '#fw\n%s,Mystery Pad,a:b0,b:b1,platform:Linux,\n' "0300aaaa341200007856000000010000" > "$ROOT/fw_file.txt"
PAD_DEV="$ROOT/unmapped.txt" run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1 SDL_GAMECONTROLLERCONFIG_FILE="$ROOT/fw_file.txt"
check "mapped only through SDL_GAMECONTROLLERCONFIG_FILE (CRC differs): timer off" 'LOGF | grep -q "COVERED, joystick .Mystery Pad. .* mapping in $ROOT/fw_file.txt"'
new_env timer7 ark
printf '%s,Mystery Pad,a:b0,platform:Windows,\n' "03000000341200007856000000010000" > "$ROOT/win.txt"
PAD_DEV="$ROOT/unmapped.txt" run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1 SDL_GAMECONTROLLERCONFIG="$(cat $ROOT/win.txt)"
check "a Windows-only line does not count" 'LOGF | grep -q "safety timer: ON"'
new_env timer8 ark
PAD_DEV="$ROOT/unmapped.txt" run_launcher x STUB_MODE=stubborn EMBER_POCKET_TRIAL_SECS=1
check "a game that ignores SIGTERM is SIGKILLed" 'LOGF | grep -q "still running, SIGKILL"'

echo "== 7. modern PortMaster stub: multi-word GPTOKEYB, 470 KB sdl_controllerconfig capped =="
new_env pm1 flat; mkdir -p "$T/pm/PortMaster"; make_fwdb "$T/pmdb.txt" 470000; make_fwdb "$T/fwdb.txt" 260000
make_cmd "$T/bin" sudo 'exec "$@"'
make_cmd "$T/pm/PortMaster" gptokeyb 'sleep 5'
cat > "$T/pm/PortMaster/control.txt" <<CTL
ESUDO=""
GPTOKEYB="env PM_STUB=1 $T/pm/PortMaster/gptokeyb"
sdl_controllerconfig="\$(cat $T/pmdb.txt)"
get_controls() { echo "get_controls called" >> "$T/calls.log"; }
CTL
# the launcher looks in fixed places: use the XDG_DATA_HOME one
mkdir -p "$T/xdg"; ln -s "$T/pm/PortMaster" "$T/xdg/PortMaster" 2>/dev/null
run_launcher x XDG_DATA_HOME="$T/xdg" STUB_MODE=quick STUB_QUICK_SECS=1 EMBER_POCKET_GPTOKEYB=1
check "control.txt used, get_controls called" 'grep -q "get_controls called" $T/calls.log'
check "exec succeeded with the capped mapping (the stub got it)" 'm=$(sed -n "s/^maplen: //p" $T/out.log | head -1); [ -n "$m" ] && [ "$m" -le 120000 ] && [ "$m" -gt 1000 ]'
check "the log counts the cut" 'LOGF | grep -q "PortMaster sdl_controllerconfig [0-9]*/[0-9]*" && LOGF | grep -q "firmware [0-9]*/[0-9]*"'
check "the pad is still mapped after the cut" 'LOGF | grep -q "pad check: COVERED"'
check "multi-word GPTOKEYB was split and started" 'LOGF | grep -q "gptokeyb: env PM_STUB=1 "'
check "only Linux lines were exported, handheld lines first" '! grep -q "platform:Windows\|platform:Mac\|platform:iOS\|platform:Android" $T/out.log.map && head -1 $T/out.log.map | grep -q "^19"'
# The first place that can really run a file: /dev/shm on the handhelds, /tmp in a container (docker mounts /dev/shm noexec).
XAT=/tmp; xp="$(mktemp /dev/shm/ember_exec_probe.XXXXXX 2>/dev/null || true)"
if [ -n "$xp" ]; then printf '#!/bin/sh\nexit 0\n' > "$xp"; chmod 755 "$xp"; if "$xp" 2>/dev/null; then XAT=/dev/shm; fi; rm -f "$xp"; fi
echo "== 8. noexec mount (the stub exits 126 outside $XAT) =="
new_env nx ark; make_fwdb "$T/fwdb.txt" 1000
run_launcher x STUB_EXEC_AT="$XAT" STUB_NOEXEC=1 STUB_MODE=quick STUB_QUICK_SECS=1
check "RAM copy used" 'LOGF | grep -q "not executable here" && LOGF | grep -q "RAM copy: "'
check "RAM copy removed again" '! ls /dev/shm/emberpocket-bin.* /tmp/emberpocket-bin.* >/dev/null 2>&1'

echo "== 9. ember.conf with a BOM and CRLF =="
new_env conf ark; make_fwdb "$T/fwdb.txt" 1000
printf '\xef\xbb\xbfEMBER_POCKET_DISPLAY=off\r\nEMBER_POCKET_BORDER=full\r\n' > "$GD/ember.conf"
run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1
check "display off and border full came through" 'grep -q -- "--border full --display off" $T/out.log || grep -q -- "--display off" $T/out.log && grep -q -- "--border full" $T/out.log'

echo "== 9b. no ember.conf: no --border and no --display (the settings screen's stored choices are used); one of them named: only that one =="
new_env noconf ark; make_fwdb "$T/fwdb.txt" 1000
run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1
check "no --border and no --display without ember.conf" '[ "$(grep -c "^args:" $T/out.log)" -ge 1 ] && ! grep "^args:" $T/out.log | grep -q -e "--border" -e "--display "'
check "the other options are still there" 'grep "^args:" $T/out.log | grep -q -- "--fullscreen --status on --scripts-dir"'
new_env oneconf ark; make_fwdb "$T/fwdb.txt" 1000
printf 'EMBER_POCKET_DISPLAY=glow\n' > "$GD/ember.conf"
run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1
check "the look is named: --display glow and no --border" 'grep "^args:" $T/out.log | grep -q -- "--display glow" && ! grep "^args:" $T/out.log | grep -q -e "--border"'

echo "== 9c. ember.conf is read, never run: commands and expansions in it do nothing, unknown names change nothing, known names count =="
new_env hostile ark; make_fwdb "$T/fwdb.txt" 1000
printf '%s\n' "touch '$T/pwned1'" "\$(touch '$T/pwned2')" "EMBER_POCKET_DISPLAY=\$(touch '$T/pwned3')" 'EMBER_POCKET_STATUS=off;touch "'"$T"'/pwned4"' "PATH=/nonexistent" "FOO=bar" 'EMBER_POCKET_BORDER=full # a comment' > "$GD/ember.conf"
run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1
check "no command in ember.conf ran" '! ls $T/pwned* >/dev/null 2>&1'
check "a known name with a plain value still counts" 'grep "^args:" $T/out.log | grep -q -- "--border full"'
check "a value is text, not shell (the look is refused as the letters it is)" 'LOGF | grep -q -F -- "ignoring EMBER_POCKET_DISPLAY='"'"'\$(touch"'

new_env conf2 ark; make_fwdb "$T/fwdb.txt" 1000
printf '%s\n' 'EMBER_POCKET_BORDER="full"   # my border' 'export EMBER_POCKET_STICK_DEADZONE=8000' 'EMBER_POCKET_AUDIO_RATE=$(id)' 'EMBER_POCKET_AUDIO_OUT=alsa' "EMBER_POCKET_PAD_LOG = '1'" 'EMBER_HALO=try' 'EMBER_JIT_LEVEL=0' > "$GD/ember.conf"
run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1
check "a value in quotes followed by a comment counts without its quotes" 'grep "^args:" $T/out.log | grep -q -- "--border full"'
check "the stick deadzone, the pad log, the way to the sound card, the trial of the display and the level of the machine code reach the program; a value that is not a short word or number does not" 'grep -q "^env: dz=8000 rate=unset log=1 out=alsa halo=try jit=0$" $T/out.log'

echo "== 10. the probe runs on the EmuELEC layout and gives a verdict =="
new_env probe emuelec; mkdir -p "$T/escfg"; make_fwdb "$T/fwdb.txt" 1000
( cd "$T" && env -i HOME="$T/home" PATH="$T/bin:/usr/bin:/bin" EMBER_POCKET_FWDB="$T/fwdb.txt" EP_PROC_INPUT_DEVICES="$SRC/testdata/ans13_input_devices.txt" bash "$SCRIPT_DIR/Ember Pocket Probe.sh" ) > "$T/probe_stdout.txt" 2>&1
check "probe.txt written next to the data" '[ -s $GD/probe.txt ]'
check "probe: the safety timer would be OFF for play_joystick" 'grep -q "verdict: the safety timer would be OFF" $GD/probe.txt'

echo "== 11. the mapping text is kept (sdlmap.cache) and used again; a changed db, a cut cache or another inherited mapping builds it again =="
new_env mapc ark; make_fwdb "$T/fwdb.txt" 260000
run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1
cp "$T/out.log.map" "$T/map1.txt"
check "first start builds it (no cache used) and writes sdlmap.cache" '! LOGF | grep -q "from sdlmap.cache" && [ -s $GD/sdlmap.cache ]'
: > "$T/out.log"; run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1
check "second start uses the cache and exports the same text" 'LOGF | grep -q "pad mappings: .* (from sdlmap.cache)" && cmp -s "$T/out.log.map" "$T/map1.txt"'
printf '%s\n' "19000000aa00000000000000000000aa,Added Pad,a:b0,b:b1,platform:Linux," >> "$T/fwdb.txt"
: > "$T/out.log"; run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1
check "a changed firmware db is built again, with the new line" '! LOGF | grep -q "from sdlmap.cache" && grep -q "Added Pad" "$T/out.log.map"'
head -c 3000 "$GD/sdlmap.cache" > "$GD/sdlmap.cut" && cp "$GD/sdlmap.cut" "$GD/sdlmap.cache"
: > "$T/out.log"; run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1
check "a cut cache is refused and built again, with the full text" '! LOGF | grep -q "from sdlmap.cache" && grep -q "Added Pad" "$T/out.log.map" && [ "$(wc -c < "$T/out.log.map")" -gt 3000 ]'
: > "$T/out.log"; run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1 SDL_GAMECONTROLLERCONFIG="19000000bb00000000000000000000bb,Inherited Pad,a:b0,platform:Linux,"
check "another inherited mapping is another key: built again, with that line" '! LOGF | grep -q "from sdlmap.cache" && grep -q "Inherited Pad" "$T/out.log.map"'
chmod 555 "$GD" 2>/dev/null
: > "$T/out.log"; run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1
check "a folder that cannot be written still starts the game" '[ "$(grep -c "^args:" $T/out.log)" -ge 1 ]'
chmod 755 "$GD" 2>/dev/null

echo "== 12. after the menu stops, the script waits for the display to be free (polled), not a fixed second =="
new_env waitd emuelec; mkdir -p "$T/escfg"; make_fwdb "$T/fwdb.txt" 3000
make_cmd "$T/bin" fuser 'n=$(cat "$T/state/fuser.n" 2>/dev/null || echo 0); echo $((n + 1)) > "$T/state/fuser.n"; [ "$n" -lt "${STUB_FUSER_HELD:-0}" ]'
sed -i "s|\$T/state|$T/state|g" "$T/bin/fuser"
 echo 0 > "$T/state/fuser.n"
run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1 EMBER_POCKET_IN_UNIT=1 STUB_FUSER_HELD=3
check "held three times, then free: it says free after 3 polls" 'LOGF | grep -q "the display is free after [0-9]* ms (3 polls)"'
echo 0 > "$T/state/fuser.n"; : > "$T/out.log"
run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1 EMBER_POCKET_IN_UNIT=1 STUB_FUSER_HELD=0
check "free at once: no wait (0 polls)" 'LOGF | grep -q "the display is free after [0-9]* ms (0 polls)"'
echo 0 > "$T/state/fuser.n"; : > "$T/out.log"
run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1 EMBER_POCKET_IN_UNIT=1 STUB_FUSER_HELD=100000
check "never free: it goes on after about a second and says so" 'LOGF | grep -q "the display is still held after 1[0-9][0-9][0-9] ms ([0-9]* polls): going on"'
make_cmd "$T/bin" date 'case "$*" in *%N*) echo "$('"$(command -v date)"' +%s)%N" ;; *) exec '"$(command -v date)"' "$@" ;; esac'
echo 0 > "$T/state/fuser.n"; : > "$T/out.log"
run_launcher x STUB_MODE=quick STUB_QUICK_SECS=1 EMBER_POCKET_IN_UNIT=1 STUB_FUSER_HELD=100000
check "never free and a clock without nanoseconds: 60 polls, then it goes on and starts the game" 'LOGF | grep -q "the display is still held after 0 ms (60 polls): going on" && [ "$(grep -c "^args:" $T/out.log)" -ge 1 ]'
check "no fixed sleep of a second is left after the menu stops" '! grep -q "^  sleep 1$" "$SCRIPT_DIR/Ember Pocket.sh"'

echo "== 13. early start: the program starts before the menu is stopped and gets the word after =="
early_env() { # early_env <name>: an EmuELEC folder whose systemctl logs stop-begin/stop-end into $T/order.log (the stop takes 1 s)
  new_env "$1" emuelec; mkdir -p "$T/escfg"; make_fwdb "$T/fwdb.txt" 3000
  : > "$T/order.log"; mkdir -p "$T/tmp"
  make_cmd "$T/bin" systemctl 'case "$1" in stop) echo stop-begin >> "$T/order.log"; sleep 1; echo stop-end >> "$T/order.log" ;; is-active) case "$*" in *emberpocket-game*) exit 3 ;; *) exit 0 ;; esac ;; esac; exit 0'
  sed -i "s|\$T/order.log|$T/order.log|g" "$T/bin/systemctl"
}
early_env early1
run_launcher x TMPDIR="$T/tmp" STUB_GATE=1 STUB_ORDER="$T/order.log" STUB_MODE=quick STUB_QUICK_SECS=1 EMBER_POCKET_IN_UNIT=1
check "the log says the early start was used" 'LOGF | grep -q "early start: the program starts now"'
check "the program got --display-gate with a pipe" 'grep -q "^args: .*--display-gate /" $T/out.log'
check "order: game-start, stop-begin, stop-end, word-received" '[ "$(grep -v "^$" $T/order.log | tr "\n" " ")" = "game-start stop-begin stop-end word-received " ] || [ "$(grep -v "^$" $T/order.log | tr "\n" " ")" = "stop-begin game-start stop-end word-received " ]'
check "the game started once (no retry)" '[ "$(grep -c "^args:" $T/out.log)" = 1 ]'
check "emustation starts again at the end" 'grep -q "^systemctl --no-block start emustation" $T/calls.log'
check "the pipe is gone again" '! ls $T/tmp/emberpocket-gate.* >/dev/null 2>&1'
early_env early2
run_launcher x TMPDIR="$T/tmp" STUB_GATE=1 STUB_GATE_DEAF=1 STUB_ORDER="$T/order.log" STUB_MODE=quick STUB_QUICK_SECS=2 EMBER_POCKET_IN_UNIT=1
check "a program that never reads the pipe: the launcher does not hang, the game runs once, the menu is stopped" '[ "$(cat $T/rc.txt)" = 0 ] && [ "$(grep -c "^args:" $T/out.log)" = 1 ] && grep -q stop-end $T/order.log && grep -q gate-deaf $T/order.log'
early_env early3
run_launcher x TMPDIR="$T/tmp" STUB_GATE=0 STUB_ORDER="$T/order.log" STUB_MODE=quick STUB_QUICK_SECS=1 EMBER_POCKET_IN_UNIT=1
check "a program without the option: the old order (stop first), no pipe in its arguments" 'LOGF | grep -q "early start: not used (the program does not know" && ! grep -q -- "--display-gate" $T/out.log && [ "$(head -1 $T/order.log)" = stop-begin ]'
early_env early4
run_launcher x TMPDIR="$T/tmp" STUB_GATE=1 STUB_ORDER="$T/order.log" STUB_MODE=quick STUB_QUICK_SECS=1 EMBER_POCKET_IN_UNIT=1 EMBER_POCKET_EARLY_START=0
check "EMBER_POCKET_EARLY_START=0: the old order" 'LOGF | grep -q "early start: off" && ! grep -q -- "--display-gate" $T/out.log'
early_env early5
make_cmd "$T/bin" mkfifo 'exit 1'
run_launcher x TMPDIR="$T/tmp" STUB_GATE=1 STUB_ORDER="$T/order.log" STUB_MODE=quick STUB_QUICK_SECS=1 EMBER_POCKET_IN_UNIT=1
check "no pipe can be made: the old order" 'LOGF | grep -q "early start: not used (no pipe" && ! grep -q -- "--display-gate" $T/out.log && [ "$(grep -c "^args:" $T/out.log)" = 1 ]'
early_env early6
run_launcher x TMPDIR="$T/tmp" STUB_GATE=1 STUB_ORDER="$T/order.log" STUB_MODE=fail EMBER_POCKET_IN_UNIT=1
check "the early start fails at once: one start without the gate with the same options, then the ladder (4 starts), and the menu comes back" '[ "$(grep -c "^args:" $T/out.log)" = 4 ] && [ "$(grep "^args:" $T/out.log | sed -n 2p | grep -c -e --display-gate)" = 0 ] && [ "$(grep "^args:" $T/out.log | sed -n 2p | grep -c -e --no-audio)" = 0 ] && grep -q "^systemctl --no-block start emustation" $T/calls.log && grep -q stop-end $T/order.log'
early_env early7
# the launcher is ended (SIGTERM) while the helper is still stopping the menu: the menu must be started AFTER that stop is over, not in the middle of it
make_cmd "$T/bin" systemctl 'case "$1" in stop) echo stop-begin >> "$T/order.log"; sleep 3; echo stop-end >> "$T/order.log" ;; is-active) case "$*" in *emberpocket-game*) exit 3 ;; *) exit 0 ;; esac ;; *) case "$*" in *"start emustation"*) echo menu-start >> "$T/order.log" ;; esac ;; esac; exit 0'
sed -i "s|\$T/order.log|$T/order.log|g" "$T/bin/systemctl"
( env -i HOME="$T/home" PATH="$T/bin:/usr/bin:/bin" STUB_CALLS="$T/calls.log" STUB_OUT="$T/out.log" STUB_MODE=sleep STUB_SLEEP_SECS=30 TMPDIR="$T/tmp" STUB_GATE=1 \
    STUB_GATE_DEAF=1 STUB_ORDER="$T/order.log" EP_PROC_INPUT_DEVICES="$SRC/testdata/ans13_input_devices.txt" EMBER_POCKET_ES_CFG_DIR="$T/escfg" \
    EMBER_POCKET_START_GAMES_LOCK="$T/state/start.games" EMBER_POCKET_FWDB="$T/fwdb.txt" EMBER_POCKET_IN_UNIT=1 bash "$SCRIPT_DIR/Ember Pocket.sh" > "$T/stdout2.txt" 2>&1 & echo $! > "$T/pid.txt"; wait ) &
n=0; while [ "$n" -lt 100 ] && ! grep -q stop-begin "$T/order.log"; do sleep 0.1; n=$((n + 1)); done
sleep 0.5; kill -TERM "$(cat "$T/pid.txt")" 2>/dev/null
n=0; while [ "$n" -lt 100 ] && ! grep -q menu-start "$T/order.log"; do sleep 0.1; n=$((n + 1)); done; sleep 0.5
check "SIGTERM while the menu is being stopped: the menu is started again, and only after the stop is over" '[ "$(grep -e stop-end -e menu-start $T/order.log | tr "\n" " ")" = "stop-end menu-start " ]'
check "... and the pipe is gone" '! ls $T/tmp/emberpocket-gate.* >/dev/null 2>&1'
for p in $(sed -n 's/^pid: //p' "$T/out.log"); do kill "$p" 2>/dev/null; done

echo
echo "launcher test: $PASS passed, $FAIL failed (files kept under $ROOT)"
[ "$FAIL" = 0 ]
