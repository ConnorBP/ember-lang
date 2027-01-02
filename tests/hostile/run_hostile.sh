#!/usr/bin/env bash
# run_hostile.sh - the fixed hostile-program set of plan_ARM_SPEED.md 4.3 (the CI job "hostile-programs"; about a minute).
#
#   tests/hostile/run_hostile.sh HOST_HOSTILE_RUN [ARM_HOSTILE_RUN]
#   tests/hostile/run_hostile.sh --long SECONDS SEED HOST_HOSTILE_RUN [ARM_HOSTILE_RUN]    a long run by hand (batches of new programs)
#
# Also 300 programs of the scenario tval (maps whose values are texts) natively and 40 under qemu, and 200 of the scenario handles
# (calls through function handles and lambdas) natively and 30 under qemu, and 300 of the scenario far (fields far inside the elements of
# an array; levels 0, 1 and 2) natively and 60 under qemu.
# Fixed set: 1500 programs (seed 101) on this machine's JIT, and 150 programs (seed 102) on an AArch64 build under qemu-user, if the second
# binary is given. In both, every program runs on the interpreter and on JIT levels 0 and 2 and the three must agree: same result, same trap
# (message, line, column), same units, same globals. The 150 programs also run natively here and their interpreter transcripts must be
# the same on both architectures (a digest per program). Exit 0 only if everything agrees and (--strict) every program compiled.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
GEN="$HERE/gen_hostile.py"
QEMU="${QEMU:-qemu-aarch64 -cpu cortex-a35 -L /usr/aarch64-linux-gnu -E LD_LIBRARY_PATH=/usr/aarch64-linux-gnu/lib}"
PY="${PYTHON:-python3}"
WORK="$(mktemp -d)"

if [ "${1:-}" = "--long" ]; then
  SECS="$2"; SEED="$3"; HOST="$4"; ARM="${5:-}"
  END=$(( $(date +%s) + SECS )); B=0; rc=0
  while [ "$(date +%s)" -lt "$END" ]; do
    "$PY" -B "$GEN" --seed "$SEED" --first $((B * 500)) --count 500 --out "$WORK/b.txt"
    if [ -n "$ARM" ]; then
      # shellcheck disable=SC2086
      $QEMU "$ARM" --strict --verbose "$WORK/b.txt" || rc=1
    else
      "$HOST" --strict --verbose "$WORK/b.txt" || rc=1
    fi
    B=$((B + 1))
  done
  echo "long run done: $B batches of 500 (seed $SEED, first index 0), exit $rc"
  exit $rc
fi

HOST="${1:?usage: run_hostile.sh HOST_HOSTILE_RUN [ARM_HOSTILE_RUN]}"; ARM="${2:-}"
"$PY" -B "$GEN" --seed 101 --count 1500 --out "$WORK/host.txt" || exit 1
"$PY" -B "$GEN" --seed 102 --count 150 --out "$WORK/arm.txt" || exit 1
# maps whose values are texts: only that scenario, 300 programs natively and 40 under qemu
"$PY" -B "$GEN" --seed 103 --count 300 --only tval --out "$WORK/tval.txt" || exit 1
"$PY" -B "$GEN" --seed 104 --count 40 --only tval --out "$WORK/tval_arm.txt" || exit 1
# calls through function handles and lambdas (the JIT checks the layout of every indirect call): 200 natively, 30 under qemu
"$PY" -B "$GEN" --seed 105 --count 200 --only handles --out "$WORK/handles.txt" || exit 1
"$PY" -B "$GEN" --seed 106 --count 30 --only handles --out "$WORK/handles_arm.txt" || exit 1
# fields far inside the elements of an array: 300 natively, 60 under qemu
"$PY" -B "$GEN" --seed 107 --count 300 --only far --out "$WORK/far.txt" || exit 1
"$PY" -B "$GEN" --seed 108 --count 60 --only far --out "$WORK/far_arm.txt" || exit 1
# and the four programs beyond the reach of the short forms of an instruction, on both
"$PY" -B "$HERE/gen_limits.py" --out "$WORK/limits.txt" || exit 1
cat "$WORK/limits.txt" >> "$WORK/far.txt"; cat "$WORK/limits.txt" >> "$WORK/far_arm.txt"
rc=0
"$HOST" --strict --min-jit 80 --verbose "$WORK/host.txt" > "$WORK/host.log" 2>&1 &
P1=$!
if [ -n "$ARM" ]; then
  # shellcheck disable=SC2086
  $QEMU "$ARM" --strict --min-jit 80 --verbose --digests "$WORK/arm.txt" > "$WORK/arm.log" 2>&1 &
  P2=$!
fi
"$HOST" --strict --min-jit 80 --modes i --digests "$WORK/arm.txt" > "$WORK/arm_native.log" 2>&1 || rc=1
wait "$P1" || { rc=1; echo "FAIL: native run"; }
if [ -n "$ARM" ]; then
  wait "$P2" || { rc=1; echo "FAIL: arm64 run under qemu"; }
  if ! diff <(grep '^DIGEST' "$WORK/arm.log") <(grep '^DIGEST' "$WORK/arm_native.log") > "$WORK/digest.diff"; then
    rc=1; echo "FAIL: interpreter transcripts differ between the architectures:"; head -20 "$WORK/digest.diff"
  fi
fi
"$HOST" --strict --min-jit 80 --verbose "$WORK/tval.txt" > "$WORK/tval.log" 2>&1 || { rc=1; echo "FAIL: text value programs (native)"; }
# shellcheck disable=SC2086
[ -n "$ARM" ] && { $QEMU "$ARM" --strict --min-jit 80 --verbose "$WORK/tval_arm.txt" > "$WORK/tval_arm.log" 2>&1 || { rc=1; echo "FAIL: text value programs (arm64 under qemu)"; }; }
"$HOST" --strict --min-jit 80 --verbose "$WORK/handles.txt" > "$WORK/handles.log" 2>&1 || { rc=1; echo "FAIL: handle and lambda programs (native)"; }
# shellcheck disable=SC2086
[ -n "$ARM" ] && { $QEMU "$ARM" --strict --min-jit 80 --verbose "$WORK/handles_arm.txt" > "$WORK/handles_arm.log" 2>&1 || { rc=1; echo "FAIL: handle and lambda programs (arm64 under qemu)"; }; }
"$HOST" --strict --min-jit 80 --modes i,0,1,2 --verbose "$WORK/far.txt" > "$WORK/far.log" 2>&1 || { rc=1; echo "FAIL: far field programs (native)"; }
# shellcheck disable=SC2086
[ -n "$ARM" ] && { $QEMU "$ARM" --strict --min-jit 80 --modes i,0,1,2 --verbose "$WORK/far_arm.txt" > "$WORK/far_arm.log" 2>&1 || { rc=1; echo "FAIL: far field programs (arm64 under qemu)"; }; }
tail -3 "$WORK/host.log"
[ -n "$ARM" ] && tail -3 "$WORK/arm.log"
tail -1 "$WORK/tval.log"
[ -n "$ARM" ] && tail -1 "$WORK/tval_arm.log"
tail -1 "$WORK/handles.log"
[ -n "$ARM" ] && tail -1 "$WORK/handles_arm.log"
tail -1 "$WORK/far.log"
[ -n "$ARM" ] && tail -1 "$WORK/far_arm.log"
if [ "$rc" != 0 ]; then
  grep -h -A8 '^DIFF\|^FAIL\|^HANG\|^INVALID' "$WORK/host.log" "$WORK/tval.log" "$WORK/handles.log" "$WORK/far.log" "${ARM:+$WORK/arm.log}" "${ARM:+$WORK/far_arm.log}" 2>/dev/null | head -80
fi
echo "hostile programs: exit $rc (logs in $WORK)"
exit $rc
