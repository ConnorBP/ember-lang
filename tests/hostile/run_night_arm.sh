#!/usr/bin/env bash
# run_night_arm.sh - random hostile programs on an AArch64 hostile_run under qemu-user for a given time, several processes at once: the interpreter against
# the JIT at levels 0, 1 and 2 (plan_ARM_SPEED.md 4.3, points 3 and 4). The nightly workflow runs it; by hand the same.
#
#   tests/hostile/run_night_arm.sh [-s SECONDS] [-S SEED] [-j JOBS] [-o FOLDER] ARM_HOSTILE_RUN
#
# Two batches of three are the random handful of scenarios, the third is one of those a handful never takes (far, tval, handles) in turn. Every process has
# a seed of its own (SEED, SEED + 1, ...). A difference does not stop the run: its programs and the runner's log are kept in FOLDER (diff_*), and the exit
# status is 1 at the end. 2: a bad call, or nothing ran.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
PY="${PYTHON:-python3}"
QEMU="${QEMU-qemu-aarch64 -cpu cortex-a35 -L /usr/aarch64-linux-gnu -E LD_LIBRARY_PATH=/usr/aarch64-linux-gnu/lib}"
SECS=3600; SEED=300000; JOBS=1; OUT=""; COUNT="${NIGHT_COUNT:-200}"
while getopts "s:S:j:o:" o; do
  case "$o" in s) SECS="$OPTARG" ;; S) SEED="$OPTARG" ;; j) JOBS="$OPTARG" ;; o) OUT="$OPTARG" ;; *) echo "usage: $0 [-s SECONDS] [-S SEED] [-j JOBS] [-o FOLDER] ARM_HOSTILE_RUN" >&2; exit 2 ;; esac
done
shift $((OPTIND - 1))
RUN="${1:-}"
[ -n "$RUN" ] && [ -x "$RUN" ] || { echo "usage: $0 [-s SECONDS] [-S SEED] [-j JOBS] [-o FOLDER] ARM_HOSTILE_RUN" >&2; exit 2; }
[ -n "$OUT" ] || OUT="$(mktemp -d)"
mkdir -p "$OUT"
END=$(( $(date +%s) + SECS ))
echo "hostile programs on AArch64: first seed $SEED, $JOBS at once, $SECS s, folder $OUT"

worker() {   # worker SEED: batches until the time is up; "PROGRAMS DIFFERENT" in $OUT/count_SEED
  local seed="$1" b=0 n=0 d=0 only
  local special=(far tval handles)
  while [ "$(date +%s)" -lt "$END" ]; do
    only=""; [ $((b % 3)) = 2 ] && only="--only ${special[$((b / 3 % 3))]}"
    # shellcheck disable=SC2086
    "$PY" -B "$HERE/gen_hostile.py" --seed "$seed" --first $((b * COUNT)) --count "$COUNT" $only --out "$OUT/batch_$seed.txt" || { echo "generator failed (seed $seed, batch $b)"; d=$((d + 1)); break; }
    # shellcheck disable=SC2086
    if ! $QEMU "$RUN" --strict --verbose --modes i,0,1,2 "$OUT/batch_$seed.txt" > "$OUT/log_$seed.txt" 2>&1 || ! grep -q '^SUMMARY .*diffs=0 ' "$OUT/log_$seed.txt"; then
      d=$((d + 1)); cp "$OUT/batch_$seed.txt" "$OUT/diff_${seed}_$b.txt"; cp "$OUT/log_$seed.txt" "$OUT/diff_${seed}_$b.log"
      echo "DIFFERENCE: seed $seed, programs $((b * COUNT)) to $((b * COUNT + COUNT - 1)) $only"; grep -a -A8 '^DIFF\|^HANG\|^INVALID' "$OUT/log_$seed.txt" | head -20
    fi
    n=$((n + COUNT)); b=$((b + 1)); echo "$n $d" > "$OUT/count_$seed"
  done
  echo "$n $d" > "$OUT/count_$seed"
}
PIDS=()
for ((k = 0; k < JOBS; ++k)); do worker $((SEED + k)) & PIDS+=($!); done
for p in "${PIDS[@]}"; do wait "$p"; done
TOTAL=$(cat "$OUT"/count_* | awk '{ n += $1; d += $2 } END { print n + 0, d + 0 }')
echo "done: ${TOTAL% *} programs, ${TOTAL#* } batches with a difference"
[ "${TOTAL% *}" -gt 0 ] || exit 2
[ "${TOTAL#* }" = 0 ]
