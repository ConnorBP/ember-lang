#!/bin/bash
# Ember screen look test for the Gaminja ANS13. Run it with no arguments:   bash run_look.sh
# It takes under two minutes. It stops the menu (EmulationStation), times the soft look made in four ways on the Mali GPU (the
# screen stays dark, then shows them for some seconds each), and starts the menu again if it was running, also after an error, a
# timeout or a dropped connection. The result is look_round2.log beside this script; pictures2/ holds the looks of eight scenes.
cd "$(dirname "$0")" || exit 1
LOG="$PWD/look_round2.log"
LIMIT=112      # seconds; the program itself stops measuring at 95
for p in /proc/[0-9]*; do            # by the program a process runs, not by words in its command line
  n=$(readlink "$p/exe" 2>/dev/null); n=${n##*/}
  case "$n" in ember_pocket_native*|cairnlight_native*|retroarch*) echo "A game is running ($n). Quit it first; nothing was changed."; exit 3 ;; esac
done
MENU=0
systemctl is-active --quiet emustation 2>/dev/null && MENU=1
CHILD=""
finish() {
  trap '' HUP INT TERM
  [ -n "$CHILD" ] && kill -9 "$CHILD" 2>/dev/null
  if [ "$MENU" = 1 ]; then systemctl start emustation; echo "menu: started again" >> "$LOG"; fi
}
trap finish EXIT
trap 'exit 129' HUP INT TERM
{
  echo "== $(date) $(uname -r) load $(cut -d' ' -f1-3 /proc/loadavg)"
  echo "cpu governor $(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor 2>/dev/null) $(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq 2>/dev/null) kHz, menu running: $MENU"
  for d in /sys/class/devfreq/*; do [ -f "$d/cur_freq" ] && echo "devfreq $d governor=$(cat "$d/governor") cur=$(cat "$d/cur_freq")"; done
} > "$LOG" 2>&1
[ "$MENU" = 1 ] && { systemctl stop emustation; sleep 1; }
mkdir -p pictures2
chmod +x ./look_proof 2>/dev/null
./look_proof --window --budget 95 --scenes scenes.bin --ppm pictures2 >> "$LOG" 2>&1 &
CHILD=$!
i=0
while kill -0 "$CHILD" 2>/dev/null; do
  i=$((i + 1))
  if [ "$i" -ge "$LIMIT" ]; then echo "TIMEOUT after $LIMIT s" >> "$LOG"; kill "$CHILD" 2>/dev/null; sleep 2; kill -9 "$CHILD" 2>/dev/null; break; fi
  sleep 1
done
wait "$CHILD"; RC=$?
CHILD=""
echo "exit rc=$RC, $(date)" >> "$LOG"
grep -E '^(FAIL|TIMEOUT|DONE|SKIPPED|exit)' "$LOG"
echo "log: $LOG"
exit "$RC"
