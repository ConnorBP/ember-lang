#!/usr/bin/env bash
# test_console_run_sticks.sh CONSOLE_RUN REPO [POCKET_NATIVE] - scripted stick input (plan_CONSOLE_STICKS 7, 9.5).
set -u
BIN="${1:?usage: $0 CONSOLE_RUN REPO [POCKET_NATIVE]}"; REPO="${2:?usage: $0 CONSOLE_RUN REPO [POCKET_NATIVE]}"; NATIVE="${3:-}"
RUNNER_ARGS=()
[ -n "${EMBER_RUNNER:-}" ] && read -r -a RUNNER_ARGS <<< "$EMBER_RUNNER"
run() { ${RUNNER_ARGS[@]+"${RUNNER_ARGS[@]}"} "$BIN" "$@"; }
fail=0
ok() { echo "ok:   $1"; }
bad() { echo "FAIL: $1"; fail=1; }
PROBE="$REPO/console/tests/fixtures/stick_probe.ember"
. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/../test_tmp/tidy.sh"
tidy_mk TMP test_console_run_sticks
# The probe traces 7 lines per change: S lx ly rx ry held press. Flatten each record to one line per tick.
flat() { awk '/^LOG t[0-9]+ S$/ { if (rec != "") print rec; rec = $2; n = 0; next } /^LOG t/ { rec = rec " " $3; next } END { if (rec != "") print rec }'; }

out="$(run "$PROBE" --ticks 5 --input "1:0:0:0:127:-127,3:256" 2>&1 | flat)"
echo "$out" > "$TMP/o1"
[ "$(sed -n 1p "$TMP/o1")" = "t1 0 0 127 -127 0 0" ] && ok "ticks 1..2: rx 127, ry -127" || bad "tick 1 record: $(sed -n 1p "$TMP/o1")"
[ "$(sed -n 2p "$TMP/o1")" = "t3 0 0 0 0 256 256" ] && ok "tick 3: axes 0, btn(8) held and pressed" || bad "tick 3 record: $(sed -n 2p "$TMP/o1")"
[ "$(sed -n 3p "$TMP/o1")" = "t4 0 0 0 0 256 0" ] && ok "tick 4: btn(8) still held, no longer pressed" || bad "tick 4 record: $(sed -n 3p "$TMP/o1")"

# ember_pocket_native prints the raw log lines, without the LOG tN prefix
flatn() { awk '/^S$/ { if (rec != "") print rec; rec = "S"; next } /^-?[0-9]+$/ && rec != "" { rec = rec " " $1; next } END { if (rec != "") print rec }'; }

# every bad script is usage error 2
for bad_in in "1:0:0:0:128:0" "1:0:-128:0:0:0" "1:1048576" "1:0:1:2" "1:0:1:2:3:4:5" "1:0:a:0:0:0" "x:0" "1:-1"; do
  run "$PROBE" --ticks 2 --input "$bad_in" >/dev/null 2>&1; [ $? = 2 ] && ok "--input '$bad_in' exits 2" || bad "--input '$bad_in' did not exit 2"
done

# folded case: the script carries the D-pad bit itself (7.1)
out="$(run "$PROBE" --ticks 2 --input "1:1:-127:0:0:0" 2>&1 | flat | head -1)"
[ "$out" = "t1 -127 0 0 0 1 1" ] && ok "folded: LEFT and lx -127 on the same tick" || bad "folded record: $out"

# a 2-field entry sets the axes back to 0 and an old script still parses
out="$(run "$PROBE" --ticks 3 --input "1:0:100:0:0:0,2:16" 2>&1 | flat | sed -n 2p)"
[ "$out" = "t2 0 0 0 0 16 16" ] && ok "a 2-field entry zeroes the axes" || bad "2-field record: $out"

# parity: --input std on LAST EMBER keeps the golden frame hash
want="$(grep '^last_ember seed=12648430 input=std tick=600 ' "$REPO/console/tests/golden.txt" | sed 's/.*fnv=//')"
got="$(run "$REPO/console/carts/last_ember.ember" --ticks 600 --seed 12648430 --input std --dump 600 --out "$TMP" 2>&1 | sed -n 's/^dump t=600 fnv=\([0-9a-f]*\).*/\1/p')"
[ -n "$want" ] && [ "$want" = "$got" ] && ok "last_ember --input std @600 fnv=$got is the golden" || bad "last_ember fnv '$got' != golden '$want'"

# the headless native runner (optional)
if [ -n "$NATIVE" ]; then
  out="$("$NATIVE" --headless --cart "$PROBE" --ticks 3 --input "0:0:-127:0:0:0" 2>&1 | flatn | head -1)"
  case "$out" in "S -127 0 0 0 0 0") ok "ember_pocket_native --headless: probe sees lx -127" ;; *) bad "headless record: '$out'" ;; esac
  "$NATIVE" --headless --cart "$PROBE" --ticks 3 --input "0:0:-128:0:0:0" >/dev/null 2>&1; [ $? = 2 ] && ok "headless --input out of range exits 2" || bad "headless range check"
fi
rm -f "$TMP"/* ; rmdir "$TMP" 2>/dev/null
exit $fail
