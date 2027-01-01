#!/usr/bin/env bash
# Rebuild the Ember Pocket web module(s) into web/console/. Run from anywhere.
#   tools/build_console_web.sh [--fallback] [--no-test]
#     (default)    build_wasm_console    (wasm EH)  -> web/console/ember_console.js
#     --fallback   build_wasm_console_js (wasm2js)  -> web/console/ember_console_js.js
#     --no-test    build and copy the module only; do not build or run the console tests
# The module is copied BEFORE the tests run (so the page gets it early); the script still exits
# non-zero when the tests fail.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
if [ -d /opt/homebrew/bin ]; then export PATH="/opt/homebrew/bin:$PATH"; fi
# Default the Emscripten python only on Apple Silicon Homebrew; elsewhere keep emsdk's own value (or python3 on PATH).
if [ -z "${EMSDK_PYTHON:-}" ] && [ -x /opt/homebrew/bin/python3 ]; then export EMSDK_PYTHON=/opt/homebrew/bin/python3; fi
FALLBACK=0; RUN_TESTS=1
for arg in "$@"; do
  case "$arg" in
    --fallback) FALLBACK=1 ;;
    --no-test)  RUN_TESTS=0 ;;
    *) echo "usage: $0 [--fallback] [--no-test]" >&2; exit 2 ;;
  esac
done
if [ "$FALLBACK" = 1 ]; then B="$ROOT/build_wasm_console_js"; EH=js;   W2J=ON;  OUT=ember_console_js.js
else                         B="$ROOT/build_wasm_console";    EH=wasm; W2J=OFF; OUT=ember_console.js; fi
mkdir -p "$ROOT/web/console"
if [ -f "$B/CMakeCache.txt" ]; then
  # Re-run: keep the cached Emscripten toolchain. Passing -DCMAKE_CXX_COMPILER=em++ again would look like a
  # changed compiler (the cache holds the absolute path), wipe the cache and break the toolchain.
  cmake -DEMBER_WASM_EH=$EH -DEMBER_CONSOLE_WASM2JS=$W2J -B "$B" "$ROOT"
else
  emcmake cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=em++ -DEMBER_WASM_INTERP=ON \
        -DEMBER_WASM_EH=$EH -DEMBER_CONSOLE_WASM2JS=$W2J -B "$B" "$ROOT"
fi
cmake --build "$B" --target ember_console_web
cp "$B/$OUT" "$ROOT/web/console/$OUT"
# ASCII-only: delete tab, LF, CR and 0x20..0x7e; anything left is a bad byte (tool-independent; a UTF-8-aware
# grep such as ugrep passes a '[^[:print:]]' check vacuously).
if [ "$(LC_ALL=C tr -d '\11\12\15\40-\176' < "$ROOT/web/console/$OUT" | wc -c)" -ne 0 ]; then
  echo "ERROR: non-ASCII or control bytes in web/console/$OUT" >&2; exit 1; fi
ls -l "$ROOT/web/console/$OUT"
# the interpreter's loop must stay below the size up to which V8 makes fast code of a function (the web gate checks the committed module too)
if [ "$FALLBACK" = 1 ]; then "${EMSDK_NODE:-node}" "$ROOT/tools/perf/fallback_loop_size.cjs" "$ROOT/web/console/$OUT"; fi
# Record what this module was built from; tools/check_console_web.sh (CI, pages) fails when the inputs move on.
# The stamp lives in console/, outside web/console, so Pages never serves it.
if [ "$FALLBACK" = 1 ]; then STAMP_KEY=ember_console_js; STAMP_MODE=wasm2js; else STAMP_KEY=ember_console; STAMP_MODE=wasm; fi
STAMP="$ROOT/console/web_module_inputs.txt"
STAMP_HASH="$(bash "$ROOT/tools/console_inputs_hash.sh" "$ROOT" "$STAMP_MODE")" || { echo "ERROR: cannot compute the build-input hash" >&2; exit 1; }
# Capture before writing the stamp: a failure inside the echo's substitution would not trip set -e.
MOD_BLOB="$(git hash-object --no-filters -- "$ROOT/web/console/$OUT")" || { echo "ERROR: git hash-object failed for web/console/$OUT" >&2; exit 1; }
[ -n "$STAMP_HASH" ] && [ -n "$MOD_BLOB" ] || { echo "ERROR: empty stamp hash or module blob id" >&2; exit 1; }
{ if [ -f "$STAMP" ]; then grep -v "^$STAMP_KEY " "$STAMP" || true; fi; echo "$STAMP_KEY $STAMP_HASH $MOD_BLOB"; } | LC_ALL=C sort > "$STAMP.tmp"
mv "$STAMP.tmp" "$STAMP"
echo "stamped $STAMP_KEY $STAMP_HASH"
# The check hashes working-tree content, but CI hashes the commit: untracked inputs would pass here and fail there.
UNTRACKED="$(cd "$ROOT" && git ls-files -o --exclude-standard -- src extensions thirdparty/ed25519 thirdparty/musl_libm console/core console/kern console/carts console/embed_carts.cmake CMakeLists.txt tools/console_inputs_hash.sh tools/build_console_web.sh)"
if [ -n "$UNTRACKED" ]; then
  echo "WARNING: untracked build inputs are part of this stamp; git add them before committing:" >&2
  printf '%s\n' "$UNTRACKED" | sed 's/^/  /' >&2
fi
echo "serve: python3 -m http.server 8765 -d \"$ROOT/web/console\""
rc=0
if [ "$RUN_TESTS" = 1 ]; then
  cmake --build "$B" --target console_headless_test console_interp_bytecode_test
  (cd "$B" && ctest -R '^console_' --output-on-failure) || rc=$?
  if [ "$rc" != 0 ]; then
    echo "ERROR: console tests failed in $B (web/console/$OUT was still updated)" >&2; fi
fi
exit "$rc"
