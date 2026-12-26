#!/usr/bin/env bash
# Print one hex hash over everything an Ember Pocket web module is built from.
#   tools/console_inputs_hash.sh REPO_ROOT MODE        MODE = wasm (ember_console.js) | wasm2js (ember_console_js.js)
# The file list mirrors CMakeLists.txt: ember (core lib), ember_frontend, ember_ed25519, ember_ext_math,
# ember_console_core, ember_console_carts and ember_console_web, plus every header in src/, extensions/ and
# thirdparty/ed25519, console/core/*, the bundles console/carts/*.ember (not the part files in console/carts/<id>/),
# console/kern/* (the byte-row routines console_device.cpp includes), console/embed_carts.cmake and CMakeLists.txt itself.
# Each file is hashed with `git hash-object --path=<path>`, so .gitattributes eol rules apply (CRLF and LF
# checkouts hash alike) and untracked files work. Works with GNU and BSD tools.
# Needs a git work tree (CRLF normalisation comes from git's eol handling, so a tarball or plain copy without
# .git is refused). tools/console_inputs_hash.sh and tools/build_console_web.sh are hashed too, so a change to the
# build flags invalidates the stamp. Exits 1 (never prints a hash) if any input is missing or git cannot hash it.
# Used by tools/build_console_web.sh (writes console/web_module_inputs.txt) and tools/check_console_web.sh.
set -euo pipefail
if [ "$#" -ne 2 ]; then echo "usage: $0 REPO_ROOT wasm|wasm2js" >&2; exit 2; fi
ROOT="$1"; MODE="$2"
case "$MODE" in
  wasm)    FLAGS='EMBER_WASM_INTERP=ON EMBER_WASM_EH=wasm EMBER_CONSOLE_WASM2JS=OFF CMAKE_BUILD_TYPE=Release' ;;
  wasm2js) FLAGS='EMBER_WASM_INTERP=ON EMBER_WASM_EH=js EMBER_CONSOLE_WASM2JS=ON CMAKE_BUILD_TYPE=Release' ;;
  *) echo "console_inputs_hash.sh: unknown mode '$MODE'" >&2; exit 2 ;;
esac
cd "$ROOT"
export LC_ALL=C
if [ "$(git rev-parse --is-inside-work-tree 2>/dev/null || true)" != true ]; then
  echo "console_inputs_hash.sh: $ROOT is not inside a git work tree (needed for eol normalisation); use a git checkout" >&2
  exit 1
fi

# .cpp sources: every src/*.cpp except the ones CMakeLists.txt does not compile into the console libs (fail safe:
# a new src/*.cpp is included by default), plus the ember_ext_math extension.
EXCLUDE=' src/import.cpp '
# console/core: only source-like files, so stray .DS_Store or editor swap files cannot move the hash.
list="$(mktemp)"; trap 'rm -f "$list" "$list.blobs"' EXIT
{
  for f in src/*.cpp extensions/math/*.cpp; do
    [ -f "$f" ] || { echo "console_inputs_hash.sh: missing build input $f" >&2; exit 1; }
    case "$EXCLUDE" in *" $f "*) continue ;; esac
    echo "$f"
  done
  echo CMakeLists.txt
  find src extensions thirdparty/ed25519 thirdparty/musl_libm console/core console/kern \
       \( -name '*.h' -o -name '*.hpp' -o -name '*.inc' -o -name '*.c' -o -name '*.ember' \) \
       -type f | sed 's|^\./||'
  # the carts are the committed bundles console/carts/<id>.ember plus optional BMP icons; part .ember files are not inputs
  find console/carts -maxdepth 1 \( -name '*.ember' -o -name '*.bmp' \) -type f
  find console/carts -mindepth 2 -maxdepth 2 -name 'icon.bmp' -type f
  find console/core -type f -name '*.cpp'
  echo console/embed_carts.cmake
  echo tools/console_inputs_hash.sh
  echo tools/build_console_web.sh
} | sort -u > "$list"

: > "$list.blobs"
while IFS= read -r f; do
  [ -f "$f" ] || { echo "console_inputs_hash.sh: missing build input $f" >&2; exit 1; }
  # Capture first: a failure inside printf's argument substitution would not trip set -e.
  case "$f" in
    console/carts/launcher.ember) ;;
    console/carts/*.ember)
      # a game other than the launcher: the module holds only the head of its text (console/embed_carts.cmake KEEP, 4096 bytes: the @cart.*
      # header), the rest is a file the page fetches (tools/build_web_carts.cjs), so only the head is an input
      blob="$(head -c 4096 -- "$f" | git hash-object --path="$f" --stdin)" || { echo "console_inputs_hash.sh: git hash-object failed for the head of $f" >&2; exit 1; }
      [ -n "$blob" ] || { echo "console_inputs_hash.sh: empty blob id for the head of $f" >&2; exit 1; }
      printf '%s %s\n' "$f#head" "$blob" >> "$list.blobs"
      continue ;;
  esac
  blob="$(git hash-object --path="$f" -- "$f")" || { echo "console_inputs_hash.sh: git hash-object failed for $f" >&2; exit 1; }
  [ -n "$blob" ] || { echo "console_inputs_hash.sh: empty blob id for $f" >&2; exit 1; }
  printf '%s %s\n' "$f" "$blob" >> "$list.blobs"
done < "$list"
digest="$({ echo "inputs-v2 mode=$MODE $FLAGS"; cat "$list.blobs"; } | {
  if command -v sha256sum >/dev/null 2>&1; then sha256sum; else shasum -a 256; fi
} | cut -d' ' -f1)"
printf '%s\n' "$digest" | grep -Eq '^[0-9a-f]{64}$' || { echo "console_inputs_hash.sh: sha256 produced '$digest'" >&2; exit 1; }
echo "$digest"
