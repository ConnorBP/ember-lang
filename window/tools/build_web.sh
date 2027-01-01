#!/usr/bin/env bash
# window/tools/build_web.sh [BUILD_FOLDER] - builds Ember Window for the web into BUILD_FOLDER/dist (default: build_window_web/dist in the repository).
# Needs Emscripten in the PATH (source emsdk_env.sh; tried with 6.0.4), CMake, Ninja and Node 20 or newer. The folder dist then holds exactly:
#   ember_window.wasm        the engine, its hash inside
#   ember_window.mjs         the loader: browsers, Node, Workers       ember_window.d.mts       its types
#   ember_window_host.mjs    the browser host                          ember_window_host.d.mts  its types
#   ember_window_compile.mjs the command that compiles a game ahead of time, with its module ember_window_compile.wasm (bearing the engine's hash) and its types:
#                            for the developer's machine, never for a page or a server
#   build.json               the hash, the sizes, the compiler
# Beside dist lie ew_standin.wasm and ew_faults.wasm, for window/tests only. JOBS sets the number of compiler processes.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
W="$ROOT/window"
B="${1:-$ROOT/build_window_web}"
command -v emcmake >/dev/null || { echo "build_web.sh: emcmake is not in the PATH (source emsdk_env.sh)" >&2; exit 1; }
mkdir -p "$B"
B="$(cd "$B" && pwd)"
D="$B/dist"
[ -f "$B/build.ninja" ] || emcmake cmake -G Ninja -S "$W" -B "$B" -DCMAKE_BUILD_TYPE=Release
cmake --build "$B" --target ember_window ember_window_compile ew_standin ew_faults -j "${JOBS:-$(getconf _NPROCESSORS_ONLN)}"
mkdir -p "$D"
HASH="$(node "$W/tools/stamp_hash.mjs" "$B/ember_window.wasm" "$D/ember_window.wasm")"
node "$W/tools/bundle.mjs" "$W/web/ember_window.mjs" "$D/ember_window.mjs"
node "$W/tools/stamp_hash.mjs" "$B/ember_window_compile.wasm" "$D/ember_window_compile.wasm" "$D/ember_window.wasm" >/dev/null
node "$W/tools/bundle.mjs" "$W/web/ember_window_compile.mjs" "$D/ember_window_compile.mjs"
node "$W/host/wrap_audio.mjs"
node "$W/tools/bundle.mjs" "$W/host/ember_window_host.mjs" "$D/ember_window_host.mjs"
cp "$W/web/ember_window.d.ts" "$D/ember_window.d.mts"
cp "$W/web/ember_window_host.d.ts" "$D/ember_window_host.d.mts"
cp "$W/web/ember_window_compile.d.ts" "$D/ember_window_compile.d.mts"
node "$W/tools/build_info.mjs" "$D" "$(em++ --version | head -n 1)"
echo "engine $HASH"
echo "built $D"
