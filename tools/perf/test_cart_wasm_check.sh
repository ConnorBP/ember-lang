#!/bin/sh
# test_cart_wasm_check.sh CONSOLE_RUN REPO [DRAFTS_DIR] - the census of the WebAssembly emitter on the carts (plan_WASM_BACKEND.md 12.3, J1a).
#
# Every bundled cart (console/carts/*.ember), every market cart (market/carts/*/cart.ember) and, when a directory is given, every
# draft in it is loaded by console_run and turned into an imported-memory module by `--wasm-check`. The line printed for each is COMPILED
# or REFUSED with the reasons. The module's bytes go through node's engine (tests/backend_conf/validate_module.cjs): `compiled` means the
# browser's compiler accepts it, not just that the emitter made bytes.
# Fails when a bundled or market cart is refused or invalid, or when nothing compiled. A draft that is refused is listed and not a failure
# (a draft may use a construct no bundled cart does). It does not RUN the module: parity with the interpreter is the J1b test.
# Exit 0 pass, 1 fail, 77 skipped (no node).
run=$1; repo=$2; drafts=$3
NODE=${NODE:-$(command -v node)}
if [ -z "$NODE" ]; then for n in "$HOME"/emsdk/node/*/bin/node; do [ -x "$n" ] && NODE=$n; done; fi
[ -x "$NODE" ] || { echo "test_cart_wasm_check: no node (set NODE)"; exit 77; }
[ -x "$run" ] || { echo "usage: test_cart_wasm_check.sh CONSOLE_RUN REPO [DRAFTS_DIR]"; exit 2; }
. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/../test_tmp/tidy.sh"
tidy_mk tmp test_cart_wasm_check
fail=0; compiled=0; refused=0; draft_refused=0
check() {
  cart=$1; required=$2; name=$3
  out=$("$run" "$cart" --ticks 1 --wasm-out "$tmp/m.wasm" 2>&1)
  if echo "$out" | grep -q '^COMPILED'; then
    if "$NODE" "$(dirname "$0")/../../tests/backend_conf/validate_module.cjs" "$tmp/m.wasm" >"$tmp/v.log" 2>&1; then
      echo "COMPILED $name: $(echo "$out" | grep '^COMPILED' | cut -d' ' -f2-)"; compiled=$((compiled + 1))
    else echo "INVALID $name: $(cat "$tmp/v.log")"; fail=1; fi
  else
    refused=$((refused + 1))
    echo "REFUSED $name:"; echo "$out" | grep -A20 '^REFUSED' | sed 's/^/    /' | head -12
    if [ "$required" = 1 ]; then fail=1; else draft_refused=$((draft_refused + 1)); fi
  fi
  : > "$tmp/m.wasm"
}
for c in "$repo"/console/carts/*.ember; do check "$c" 1 "bundled $(basename "$c" .ember)"; done
for c in "$repo"/market/carts/*/cart.ember; do check "$c" 1 "market $(basename "$(dirname "$c")")"; done
if [ -n "$drafts" ]; then for c in "$drafts"/*.ember; do [ -f "$c" ] && check "$c" 0 "draft $(basename "$c" .ember)"; done; fi
echo "carts: $compiled compiled, $refused refused ($draft_refused of them drafts)"
[ "$compiled" -gt 0 ] || { echo "FAIL: no cart compiled (every check would pass while everything falls back to the interpreter)"; fail=1; }
exit $fail
