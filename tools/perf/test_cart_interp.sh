#!/usr/bin/env bash
# test_cart_interp.sh CONSOLE_RUN REPO [TICKS] - every bundled and market cart on the interpreter, with the audit of what its decoder makes
# (interp_bc::audit in src/thin_interp_bc.hpp: exit 99 and the function's name when something is wrong), and tick by tick against the machine
# code: the units, the picture and the sound of every tick (console_run --trace) must be the same. No function of any of them may be left to the
# interpreter's general handlers, which are several times slower (the line INTERP of --interp-audit); struct_arg.ember beside this file is a small
# game of the kind that was, until the decoder learned to fetch registers from homes at odd offsets.
# Controls: a trace that differs in one tick must be seen; without that fetch (--interp-fault 101) struct_arg.ember must be counted. Exit 0 pass, 1 fail.
set -u
run="$1"; repo="$2"; ticks="${3:-240}"
in="$(cat "$repo/tools/perf/input.txt")"
tmp="$(mktemp -d)"; fail=0; n=0; compared=0
same() { cmp -s "$1" "$2"; }
functions=0
for c in "$repo"/console/carts/*.ember "$repo"/market/carts/*/cart.ember "$repo"/tools/perf/struct_arg.ember; do
  name="$(basename "$c" .ember)"; [ "$name" = cart ] && name="market $(basename "$(dirname "$c")")"
  : > "$tmp/i.trace"; : > "$tmp/j.trace"
  "$run" "$c" --ticks "$ticks" --input "$in" --backend interp --interp-audit --quiet --trace "$tmp/i.trace" > "$tmp/out" 2>&1; rc=$?
  n=$((n + 1))
  if [ $rc != 0 ] || [ "$(wc -l < "$tmp/i.trace")" -ne "$ticks" ]; then echo "FAIL $name: exit $rc on the interpreter: $(grep -E 'audit|TRAP' "$tmp/out" | head -n 2)"; fail=1; continue; fi
  left="$(sed -n 's/^INTERP functions=\([0-9]*\) canonical=\([0-9]*\)$/\1 \2/p' "$tmp/out")"
  functions=$((functions + ${left% *}))
  if [ "${left#* }" != 0 ]; then echo "FAIL $name: functions on the general handlers: ${left#* } of ${left% *}"; grep '^INTERP canonical' "$tmp/out" | head -n 5; fail=1; fi
  "$run" "$c" --ticks "$ticks" --input "$in" --backend jit --quiet --trace "$tmp/j.trace" > "$tmp/out" 2>&1; rc=$?
  if [ $rc = 3 ]; then echo "note $name: no machine code here, only audited"; continue; fi
  compared=$((compared + 1))
  if ! same "$tmp/i.trace" "$tmp/j.trace"; then echo "FAIL $name: interpreter (<) and machine code (>) differ:"; diff "$tmp/i.trace" "$tmp/j.trace" | head -n 4; fail=1; fi
done
sed '100s/^100 /100 9/' "$tmp/i.trace" > "$tmp/j.trace"
if same "$tmp/i.trace" "$tmp/j.trace"; then echo "FAIL control: a changed tick is not seen"; fail=1; fi
"$run" "$repo/tools/perf/struct_arg.ember" --ticks 1 --backend interp --interp-audit --interp-fault 101 --quiet > "$tmp/out" 2>&1
if ! grep -q '^INTERP functions=[0-9]* canonical=1$' "$tmp/out"; then echo "FAIL control: a function that is not decoded is not counted: $(grep '^INTERP' "$tmp/out" | head -n 2)"; fail=1; fi
rm -f "$tmp/i.trace" "$tmp/j.trace" "$tmp/out"; rmdir "$tmp"
echo "carts on the interpreter: $n audited, all $functions functions decoded or named above, $compared compared tick by tick with the machine code"
[ $n -ge 29 ] || { echo "FAIL: only $n carts"; fail=1; }
exit $fail
