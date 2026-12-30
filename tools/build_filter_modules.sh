#!/usr/bin/env bash
# Builds web/console/filter_modules.js: the Ember filter scripts compiled to WebAssembly, for the web console's music filters.
#   tools/build_filter_modules.sh [--check] [EMBER_CLI]     (EMBER_CLI defaults to $EMBER_CLI, then build*/ember_cli)
# --check regenerates into a temporary directory and fails when the committed file differs (the CTest and the web gate).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
CHECK=""
if [ "${1:-}" = "--check" ]; then CHECK="--check"; shift; fi
CLI="${1:-${EMBER_CLI:-}}"
if [ -z "$CLI" ]; then
  for c in "$ROOT"/build*/ember_cli "$ROOT"/build/*/ember_cli; do [ -x "$c" ] && { CLI="$c"; break; }; done
fi
[ -n "$CLI" ] && [ -x "$CLI" ] || { echo "build_filter_modules: no ember_cli (build the ember_cli target, or pass its path)" >&2; exit 2; }
TMP="$(mktemp -d)"
trap 'rm -rf -- "$TMP"' EXIT INT TERM
for f in howl cascade prism squelch; do
  "$CLI" emit-wasm "$ROOT/examples/filters/${f}_vst.ember" "$TMP/$f.wasm" --profile audio > "$TMP/$f.log" 2>&1 || { cat "$TMP/$f.log"; echo "build_filter_modules: emit-wasm failed for $f" >&2; exit 1; }
done
for f in reverb_room bus_glue; do
  "$CLI" emit-wasm "$ROOT/examples/filters/${f}.ember" "$TMP/$f.wasm" --profile audio > "$TMP/$f.log" 2>&1 || { cat "$TMP/$f.log"; echo "build_filter_modules: emit-wasm failed for $f" >&2; exit 1; }
done
node "$ROOT/tools/build_filter_modules.cjs" "$TMP" "$ROOT/web/console/filter_modules.js" ${CHECK:+"$CHECK"}
