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
echo "night script test: $([ $fail = 0 ] && echo passed || echo FAILED) (files in $T)"
exit $fail
