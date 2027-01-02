#!/usr/bin/env bash
# test_night.sh HOST_HOSTILE_RUN [ARM_HOSTILE_RUN]: the long-run script on a short run (it must finish with no difference and print its hourly line), and
# against a runner that always reports a difference (it must stop at once, exit 1 and keep the programs).
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
HOST="${1:?usage: test_night.sh HOST_HOSTILE_RUN [ARM_HOSTILE_RUN]}"; ARM="${2:-}"
T="$(mktemp -d)"; fail=0
ck() { if eval "$2"; then echo "  ok   $1"; else echo "  FAIL $1"; fail=1; fi; }
echo "== a short real run =="
NIGHT_HOUR_SECS=25 bash "$HERE/run_night.sh" -s 70 -b 25 -S 9100 "$HOST" ${ARM:+"$ARM"} > "$T/real.txt" 2>&1; rc=$?
cat "$T/real.txt"
ck "exit 0" '[ "$rc" = 0 ]'
ck "an hourly line was printed" 'grep -q "^hour 1 " "$T/real.txt"'
ck "it says done with no difference" 'grep -q "^done after .* no difference" "$T/real.txt"'
echo "== a runner that reports a difference =="
cat > "$T/bad.sh" <<'BAD'
#!/bin/sh
echo "DIFF s9200_3"; echo "SUMMARY programs=25 diffs=1 traps=0 invalid=0 nojit_runs=0 modes=4"; exit 1
BAD
chmod +x "$T/bad.sh"
bash "$HERE/run_night.sh" -s 600 -b 25 -S 9200 "$T/bad.sh" > "$T/bad.txt" 2>&1; rc=$?
cat "$T/bad.txt"
ck "exit 1" '[ "$rc" = 1 ]'
ck "it stopped long before the time" 'grep -q "^DIFFERENCE in native worker" "$T/bad.txt"'
w="$(sed -n 's/^night run: work folder \([^,]*\),.*/\1/p' "$T/bad.txt")"
ck "the programs and the runner's log are kept" '[ -s "$w/diff_native.txt" ] && grep -q "DIFF s9200_3" "$w/diff_native.log"'
echo "== the AArch64 script: a short run, and a runner that reports a difference (it goes on, keeps the programs and ends with 1) =="
if [ -n "$ARM" ]; then R="$ARM"; Q="${QEMU-qemu-aarch64 -cpu cortex-a35 -L /usr/aarch64-linux-gnu -E LD_LIBRARY_PATH=/usr/aarch64-linux-gnu/lib}"; else R="$HOST"; Q=""; fi
QEMU="$Q" NIGHT_COUNT=10 bash "$HERE/run_night_arm.sh" -s 20 -S 9300 -j 2 -o "$T/arm" "$R" > "$T/arm.txt" 2>&1; rc=$?
cat "$T/arm.txt"
ck "exit 0" '[ "$rc" = 0 ]'
ck "programs ran and none differed" 'grep -Eq "^done: [1-9][0-9]* programs, 0 batches with a difference" "$T/arm.txt"'
QEMU="" NIGHT_COUNT=10 bash "$HERE/run_night_arm.sh" -s 3 -S 9400 -o "$T/armbad" "$T/bad.sh" > "$T/armbad.txt" 2>&1; rc=$?
ck "a difference: exit 1" '[ "$rc" = 1 ]'
ck "and its programs are kept" '[ -s "$T/armbad/diff_9400_0.txt" ] && grep -q "DIFF s9200_3" "$T/armbad/diff_9400_0.log"'
echo "night script test: $([ $fail = 0 ] && echo passed || echo FAILED) (files in $T)"
exit $fail
