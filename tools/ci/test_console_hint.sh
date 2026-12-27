#!/usr/bin/env bash
# test_console_hint.sh - a build without the console prints one configure line that names -DEMBER_BUILD_POCKET_NATIVE=ON,
# and a build with it prints none (CMakeLists.txt, "Ember Pocket console tests are NOT built"). Configure only, no build.
#   tools/ci/test_console_hint.sh [SCRATCH_PARENT]     (the scratch folders are left behind: nothing here deletes)
set -u
HERE="$(cd "$(dirname "$0")/../.." && pwd)"
T="$(mktemp -d "${1:-${TMPDIR:-/tmp}}/console_hint.XXXXXX")"
fail=0
plain="$(cmake -G Ninja -DEMBER_BUILD_VST3=OFF -S "$HERE" -B "$T/plain" 2>&1)"
on="$(cmake -G Ninja -DEMBER_BUILD_VST3=OFF -DEMBER_BUILD_LINUX_CONSOLE=ON -S "$HERE" -B "$T/on" 2>&1)"
if [ "$(uname -s)" = Darwin ]; then
  echo "skip: macOS builds the console without the option"; exit 0
fi
n="$(printf '%s\n' "$plain" | grep -c 'console tests are NOT built.*EMBER_BUILD_POCKET_NATIVE=ON')"
if [ "$n" = 1 ]; then echo "ok:   a plain configure prints the hint once"; else echo "FAIL: plain configure printed the hint $n times"; fail=1; fi
if printf '%s\n' "$on" | grep -q 'console tests are NOT built'; then echo "FAIL: the console build prints the hint"; fail=1; else echo "ok:   the console build prints no hint"; fi
exit "$fail"
