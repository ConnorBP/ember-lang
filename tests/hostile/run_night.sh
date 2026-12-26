#!/usr/bin/env bash
# run_night.sh - the long run of random programs (plan_ARM_SPEED.md 4.3 point 4): fresh hostile programs, batch after batch, the interpreter against the
# JIT at levels 0, 1 and 2 in one process; it stops at the first difference (the program is kept) and prints one line an hour.
#
#   nice -n 19 tests/hostile/run_night.sh [-s SECONDS] [-b COUNT] [-S SEED] HOST_HOSTILE_RUN [ARM_HOSTILE_RUN]
#
#   SECONDS   how long (default 28800, eight hours)
#   COUNT     programs in a batch (default 300)
#   SEED      the first seed; the native worker uses SEED, the AArch64 worker (under qemu, if ARM_HOSTILE_RUN is given) SEED+1.
#             The fixed CI sets use seeds 101 and 102, so the default 9000 is new ground.
#   With only HOST_HOSTILE_RUN one process runs (native, two seeds one after the other would be the same load); with both, two processes
#   run at once (native and qemu). Start it under `nice -n 19` so a game or a build is never slowed.
# Output: the work folder (a fresh mktemp -d, printed first; nothing is deleted), the log file in it, one line an hour on stdout:
#   hour 3 (10800 s): native 41200 programs, 0 differences; arm64 6100 programs, 0 differences
# Exit 0 after the time is up with no difference; 1 at the first difference (the line starts with DIFFERENCE, the programs are in the folder as
# diff_<worker>.txt together with the runner's log); 2 for a bad call.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
GEN="$HERE/gen_hostile.py"
PY="${PYTHON:-python3}"
QEMU="${QEMU:-qemu-aarch64 -cpu cortex-a35 -L /usr/aarch64-linux-gnu -E LD_LIBRARY_PATH=/usr/aarch64-linux-gnu/lib}"
SECS=28800; COUNT=300; SEED=9000
while getopts "s:b:S:" o; do
  case "$o" in s) SECS="$OPTARG" ;; b) COUNT="$OPTARG" ;; S) SEED="$OPTARG" ;; *) echo "usage: $0 [-s SECONDS] [-b COUNT] [-S SEED] HOST_HOSTILE_RUN [ARM_HOSTILE_RUN]" >&2; exit 2 ;; esac
done
shift $((OPTIND - 1))
HOST="${1:-}"; ARM="${2:-}"
[ -n "$HOST" ] && [ -x "$HOST" ] || { echo "usage: $0 [-s SECONDS] [-b COUNT] [-S SEED] HOST_HOSTILE_RUN [ARM_HOSTILE_RUN]" >&2; exit 2; }
[ -z "$ARM" ] || [ -x "$ARM" ] || { echo "$0: $ARM is not executable" >&2; exit 2; }
WORK="$(mktemp -d)"
echo "night run: work folder $WORK, $SECS s, batches of $COUNT, seed $SEED"
START=$(date +%s); END=$((START + SECS)); HOURLEN="${NIGHT_HOUR_SECS:-3600}"   # (NIGHT_HOUR_SECS: only for the test of this script)

# worker NAME SEED RUNNER...: batches until the time is up or a difference; counts go to $WORK/NAME.count, a difference to $WORK/NAME.diff
worker() {
  local name="$1" seed="$2"; shift 2
  local b=0 total=0 out
  : > "$WORK/$name.count"
  while [ "$(date +%s)" -lt "$END" ] && [ ! -e "$WORK/STOP" ]; do
    "$PY" -B "$GEN" --seed "$seed" --first $((b * COUNT)) --count "$COUNT" --out "$WORK/$name.batch.txt" || { echo "generator failed" > "$WORK/$name.diff"; return; }
    # shellcheck disable=SC2086
    out="$("$@" --strict --verbose --modes i,0,1,2 "$WORK/$name.batch.txt" 2>&1)"; rc=$?
    if [ "$rc" != 0 ] || ! printf '%s\n' "$out" | grep -q 'diffs=0'; then
      cp "$WORK/$name.batch.txt" "$WORK/diff_$name.txt"
      printf '%s\n' "$out" > "$WORK/diff_$name.log"
      echo "seed $seed batch $b (programs $((b * COUNT)) to $((b * COUNT + COUNT - 1))), exit $rc" > "$WORK/$name.diff"
      return
    fi
    total=$((total + COUNT)); b=$((b + 1))
    echo "$total" > "$WORK/$name.count"
  done
}
PIDS=()
worker native "$SEED" "$HOST" & PIDS+=($!)
if [ -n "$ARM" ]; then
  # shellcheck disable=SC2086
  worker arm64 $((SEED + 1)) $QEMU "$ARM" & PIDS+=($!)
fi
hour=0; next=$((START + HOURLEN)); rc=0
while :; do
  sleep 20
  now=$(date +%s)
  if [ -e "$WORK/native.diff" ] || [ -e "$WORK/arm64.diff" ]; then
    : > "$WORK/STOP"
    for f in native arm64; do [ -e "$WORK/$f.diff" ] && echo "DIFFERENCE in $f worker: $(cat "$WORK/$f.diff") (programs in $WORK/diff_$f.txt, runner log in $WORK/diff_$f.log)"; done
    rc=1; break
  fi
  if [ "$now" -ge "$next" ] && [ "$now" -lt "$END" ]; then
    hour=$((hour + 1)); next=$((next + HOURLEN))
    echo "hour $hour ($((now - START)) s): native $(cat "$WORK/native.count") programs, 0 differences${ARM:+; arm64 $(cat "$WORK/arm64.count") programs, 0 differences}"
  fi
  [ "$now" -ge "$END" ] && break
done
for p in "${PIDS[@]}"; do wait "$p" 2>/dev/null; done
if [ "$rc" = 0 ]; then
  [ -e "$WORK/native.diff" ] || [ -e "$WORK/arm64.diff" ] && rc=1
fi
[ "$rc" = 0 ] && echo "done after $(( $(date +%s) - START )) s: native $(cat "$WORK/native.count") programs${ARM:+, arm64 $(cat "$WORK/arm64.count") programs}, no difference"
exit $rc
