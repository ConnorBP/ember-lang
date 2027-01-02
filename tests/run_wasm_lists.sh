#!/usr/bin/env bash
# run_wasm_lists.sh BUILD [NODE]: growable lists and maps as 32-bit WebAssembly, in a build with -DEMBER_WASM_INTERP=ON (the web console's store, where a
# pointer and a size_t have four bytes). Until 2027-01 only the console's own test ran there; the store's unit test had never done so.
#   1. list_store_test, with the spoiling allocator and with "guard" (there are no guard pages in WebAssembly: the spoiling one stands in, as on Windows)
#   2. the same test with each fault that is built into the store: every one must make it fail, or the run above says nothing (one of them never ends)
#   3. every program of tests/lang about lists and maps that says what it returns, through ember_wasm
# Exit 0 = all passed.
set -u
BUILD="${1:?usage: run_wasm_lists.sh <build_dir> [node]}"; NODE="${2:-node}"
LANG_DIR="$(cd "$(dirname "$0")" && pwd)/lang"
fail=0
bad() { echo "FAIL  $*"; fail=$((fail + 1)); }

for how in plain guard; do
  out=$("$NODE" "$BUILD/list_store_test.js" $how 2>&1); rc=$?
  if [ $rc -eq 0 ]; then echo "PASS  list_store_test $how: $(printf '%s\n' "$out" | tail -n 1)"; else bad "list_store_test $how (exit $rc)"; printf '%s\n' "$out" | tail -n 8 | sed 's/^/      | /'; fi
done

faults=$(sed -n 's/^foreach(_lf \(.*\))$/\1/p' "$LANG_DIR/../../CMakeLists.txt")      # the same list as the native build's
[ -n "$faults" ] || bad "the list of the store's faults was not found in CMakeLists.txt"
seen=0; n=0
limit=""; command -v timeout >/dev/null 2>&1 && limit="timeout 20"
for f in $faults; do
  n=$((n + 1))
  if LIST_FAULT=$f $limit "$NODE" "$BUILD/list_store_faults_test.js" guard >/dev/null 2>&1; then bad "the store's fault $f was not seen"; else seen=$((seen + 1)); fi
done
if "$NODE" "$BUILD/list_store_faults_test.js" guard >/dev/null 2>&1; then echo "PASS  $seen of $n faults of the store were seen"; else bad "list_store_faults_test fails without a fault: the controls say nothing"; fi

ran=0; skipped=0
for p in "$LANG_DIR"/valid_list*.ember "$LANG_DIR"/valid_map*.ember "$LANG_DIR"/runtime*list*.ember "$LANG_DIR"/runtime*map*.ember; do
  want=$(sed -n 's|^// expect: *\(-\{0,1\}[0-9][0-9]*\).*|\1|p' "$p" | head -n 1)
  trap_=$(sed -n 's|^// expect-trap: *\(.*[^ ]\) *$|\1|p' "$p" | head -n 1)      # a part of the trap's text, as in the language suite
  flags=$(sed -n 's|^// flags: *||p' "$p" | head -n 1)
  # coroutines do not exist in WebAssembly, and this program has no --debug
  case "$want$trap_|$flags" in "|"*|*--debug*) skipped=$((skipped + 1)); continue ;; esac
  grep -q 'coroutine_start' "$p" && { skipped=$((skipped + 1)); continue; }
  # shellcheck disable=SC2086
  out=$("$NODE" "$BUILD/ember_wasm.js" "$p" $flags 2>&1)
  got=$(printf '%s\n' "$out" | grep -E '^(RESULT|TRAP) ' | head -n 1)
  ok=0
  if [ -n "$trap_" ]; then case "$got" in "TRAP "*"$trap_"*) ok=1 ;; esac; elif [ "$got" = "RESULT $want" ]; then ok=1; fi
  if [ $ok = 1 ]; then ran=$((ran + 1)); else bad "$(basename "$p"): got '$got', want '${trap_:-$want}'"; printf '%s\n' "$out" | tail -n 3 | sed 's/^/      | /'; fi
done
echo "      $ran list and map programs gave what they say; $skipped are for coroutines or --debug"
[ $ran -ge 90 ] || bad "only $ran programs ran"
[ $fail -eq 0 ] && echo "run_wasm_lists: ok"
exit $((fail > 0))
