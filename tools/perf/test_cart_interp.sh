#!/usr/bin/env bash
# test_cart_interp.sh CONSOLE_RUN REPO [TICKS] - every bundled and market cart on the interpreter, with the audit of what its decoder makes
# (interp_bc::audit in src/thin_interp_bc.hpp: exit 99 and the function's name when something is wrong), and tick by tick against the machine
# code: the units, the picture and the sound of every tick (console_run --trace) must be the same.
# Control: a trace that differs in one tick must be seen. Exit 0 pass, 1 fail.
set -u
run="$1"; repo="$2"; ticks="${3:-240}"
in="$(cat "$repo/tools/perf/input.txt")"
tmp="$(mktemp -d)"; fail=0; n=0; compared=0
same() { cmp -s "$1" "$2"; }
for c in "$repo"/console/carts/*.ember "$repo"/market/carts/*/cart.ember; do
  name="$(basename "$c" .ember)"; [ "$name" = cart ] && name="market $(basename "$(dirname "$c")")"
  : > "$tmp/i.trace"; : > "$tmp/j.trace"
  "$run" "$c" --ticks "$ticks" --input "$in" --backend interp --interp-audit --quiet --trace "$tmp/i.trace" > "$tmp/out" 2>&1; rc=$?
  n=$((n + 1))
  if [ $rc != 0 ] || [ "$(wc -l < "$tmp/i.trace")" -ne "$ticks" ]; then echo "FAIL $name: exit $rc on the interpreter: $(grep -E 'audit|TRAP' "$tmp/out" | head -n 2)"; fail=1; continue; fi
  "$run" "$c" --ticks "$ticks" --input "$in" --backend jit --quiet --trace "$tmp/j.trace" > "$tmp/out" 2>&1; rc=$?
  if [ $rc = 3 ]; then echo "note $name: no machine code here, only audited"; continue; fi
  compared=$((compared + 1))
  if ! same "$tmp/i.trace" "$tmp/j.trace"; then echo "FAIL $name: interpreter (<) and machine code (>) differ:"; diff "$tmp/i.trace" "$tmp/j.trace" | head -n 4; fail=1; fi
done
sed '100s/^100 /100 9/' "$tmp/i.trace" > "$tmp/j.trace"
if same "$tmp/i.trace" "$tmp/j.trace"; then echo "FAIL control: a changed tick is not seen"; fail=1; fi
rm -f "$tmp/i.trace" "$tmp/j.trace" "$tmp/out"; rmdir "$tmp"
echo "carts on the interpreter: $n audited, $compared compared tick by tick with the machine code"
[ $n -ge 29 ] || { echo "FAIL: only $n carts"; fail=1; }
exit $fail
