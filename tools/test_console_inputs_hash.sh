#!/usr/bin/env bash
# The build-input hash of the web modules (tools/console_inputs_hash.sh) in a scratch repository with a few files of each kind:
#   - the body of a game other than the launcher is NOT an input (the module holds its first 4096 bytes only, the page fetches the rest),
#   - the first 4096 bytes of that game are (the @cart.* header lives there),
#   - the launcher's whole text is, a core source is, an icon is.
# usage: tools/test_console_inputs_hash.sh [REPO_ROOT]       prints one line per check and "test_console_inputs_hash: PASS" or exits 1
set -euo pipefail
ROOT="$(cd "${1:-$(dirname "$0")/..}" && pwd)"
. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/test_tmp/tidy.sh"
tidy_mk T inputs_hash
trap 'exit 130' INT TERM
cd "$T"
git init -q .
mkdir -p src extensions/math thirdparty/ed25519 thirdparty/musl_libm console/core console/kern console/carts tools
echo 'int a;' > src/a.cpp; echo 'int m;' > extensions/math/m.cpp; echo 'x' > CMakeLists.txt; echo 'int c;' > console/core/c.cpp; echo '#pragma once' > console/core/c.hpp
echo 'k' > console/kern/k.hpp; echo 'e' > console/embed_carts.cmake; echo 'b' > tools/build_console_web.sh
cp "$ROOT/tools/console_inputs_hash.sh" tools/console_inputs_hash.sh
{ echo '// @cart.version_code: 100'; echo 'fn tick() {}'; } > console/carts/launcher.ember
game() { { echo "// @cart.version_code: $1"; head -c 5000 /dev/zero | tr '\0' 'a'; head -c 1000 /dev/zero | tr '\0' "$2"; echo; } > console/carts/big.ember; }
game 100 a
printf 'BM-icon' > console/carts/big.bmp
H() { bash tools/console_inputs_hash.sh "$T" wasm; }
fails=0
check() { if [ "$1" = ok ]; then echo "ok   $2"; else echo "FAIL $2"; fails=$((fails + 1)); fi; }
base="$(H)"
[ "${#base}" = 64 ] && check ok "a 64 digit hash" || check no "a 64 digit hash"
[ "$(H)" = "$base" ] && check ok "the same tree, the same hash" || check no "the same tree, the same hash"
game 100 b   # the head is the same, the body is not
[ "$(H)" = "$base" ] && check ok "a changed body of a game (after its first 4096 bytes) leaves the hash alone" || check no "a changed body of a game leaves the hash alone"
game 101 b
[ "$(H)" != "$base" ] && check ok "a changed head of a game (its @cart.* header) moves the hash" || check no "a changed head of a game moves the hash"
game 100 a
[ "$(H)" = "$base" ] && check ok "the game as it was gives the hash as it was" || check no "the game as it was gives the hash as it was"
echo 'fn tick() { }' > console/carts/launcher.ember
[ "$(H)" != "$base" ] && check ok "a changed launcher moves the hash" || check no "a changed launcher moves the hash"
{ echo '// @cart.version_code: 100'; echo 'fn tick() {}'; } > console/carts/launcher.ember
[ "$(H)" = "$base" ] || check no "restoring the launcher"
echo 'int a2;' > src/a.cpp
[ "$(H)" != "$base" ] && check ok "a changed core source moves the hash" || check no "a changed core source moves the hash"
echo 'int a;' > src/a.cpp
printf 'BM-icon2' > console/carts/big.bmp
[ "$(H)" != "$base" ] && check ok "a changed icon moves the hash" || check no "a changed icon moves the hash"
[ "$fails" = 0 ] && echo "test_console_inputs_hash: PASS" || { echo "test_console_inputs_hash: FAIL"; exit 1; }
