#!/usr/bin/env bash
# lang_on_interp.sh - every tests/lang valid_* and runtime_* script EXECUTED on the ThinIR interpreter (the code that runs strangers' scripts
# on the web page), meant for a sanitizer build: the interpreter is compiled C++, so AddressSanitizer and UBSan see every read and write it
# makes for a script, which they cannot for JIT code.
#
#   tools/ci/lang_on_interp.sh RUNNER [LANG_DIR] [FLOOR]
#
#   RUNNER    a backend_conf_runner (tests/backend_conf/backend_conf_runner.cpp); it is run as `RUNNER --no-jit FILE`
#   LANG_DIR  default tests/lang
#   FLOOR     the least number of scripts that must have run (default 600; 704 ran when this was written)
#
# Per script: exit 0 with an `interp` line = it ran (a trap the script provokes is a normal result line); exit 0 with `NATIVE-SKIP` = the
# runner leaves programs on the collector's heap out; exit 4 = the runner's small host cannot compile it (coroutines, threads, some
# natives); both are counted, not failures. Anything else (a sanitizer abort, a leak, a crash, a time-out, no result at all) = FAIL.
# The results themselves are compared elsewhere (the backend-conf job: interpreter against JIT against wasm); this is the memory check.
# Exit 0 only if nothing failed and at least FLOOR scripts ran. JOBS = scripts run side by side (default: the number of cores).
set -u
RUNNER="${1:-}"; HERE="$(cd "$(dirname "$0")/../.." && pwd)"; DIR="${2:-$HERE/tests/lang}"; FLOOR="${3:-600}"
if [ -z "$RUNNER" ]; then echo "usage: $0 RUNNER [LANG_DIR] [FLOOR]" >&2; exit 2; fi
if [ ! -x "$RUNNER" ]; then echo "lang_on_interp: no runner at $RUNNER" >&2; exit 2; fi
T="$(mktemp -d "${TMPDIR:-/tmp}/lang_on_interp.XXXXXX")"   # left behind: nothing here deletes
export RUNNER T
one() {
  f="$1"; n="$(basename "$f" .ember)"
  timeout 300 "$RUNNER" --no-jit "$f" > "$T/$n.out" 2>&1; rc=$?
  case "$rc" in
    0) if grep -q '^interp ' "$T/$n.out"; then echo "ran $n"
       elif grep -q '^NATIVE-SKIP ' "$T/$n.out"; then echo "skipped $n"
       else echo "FAIL $n: exit 0 but no interpreter result line"; head -20 "$T/$n.out" | sed 's/^/    /'; fi ;;
    4) echo "refused $n" ;;
    *) echo "FAIL $n rc=$rc"; { grep -m1 '^SUMMARY: ' "$T/$n.out"; head -30 "$T/$n.out"; } | sed 's/^/    /' ;;
  esac
}
export -f one
ls "$DIR"/valid_*.ember "$DIR"/runtime_*.ember 2>/dev/null | xargs -r -P "${JOBS:-$(nproc)}" -I{} bash -c 'one "$1"' _ {} > "$T/all.txt"
ran="$(grep -c '^ran ' "$T/all.txt")"; refused="$(grep -c '^refused ' "$T/all.txt")"; skipped="$(grep -c '^skipped ' "$T/all.txt")"; failed="$(grep -c '^FAIL ' "$T/all.txt")"
grep -v '^ran \|^refused \|^skipped ' "$T/all.txt"
echo "lang_on_interp: $ran ran on the interpreter, $refused not compiled by the runner's host, $skipped skipped by the runner (collector heap), $failed failed"
if [ "$failed" != 0 ]; then exit 1; fi
if [ "$ran" -lt "$FLOOR" ]; then echo "lang_on_interp: only $ran scripts ran (floor $FLOOR)" >&2; exit 1; fi
exit 0
