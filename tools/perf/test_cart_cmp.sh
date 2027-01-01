#!/usr/bin/env bash
# test_cart_cmp.sh - cart_cmp.sh against a fake console_run: it must exit non-zero on a DIFF and on a fallback that is
# not in the allowlist, and zero on a MATCH or an allowlisted fallback. No console build needed.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/../test_tmp/tidy.sh"
tidy_mk T cart_cmp_test
mkdir "$T/carts"
echo "fn main() {}" > "$T/carts/fakecart.ember"
cat > "$T/fake_run" <<'FAKE'
#!/usr/bin/env bash
# FAKE_MODE: match | fallback | callfallback | diff | nolevel (the JIT run ignores --jit-level, as a binary without it would)
backend=interp
level=0
while [ $# -gt 0 ]; do [ "$1" = --backend ] && backend="$2"; [ "$1" = --jit-level ] && level="$2"; shift; done
fnv=0000abcd
case "$level" in 0|1|2) ;; *) level=custom ;; esac
if [ "$backend" = jit ]; then
  [ "${FAKE_MODE:-match}" = nolevel ] && echo "backend: jit-x64" >&2 || echo "backend: jit-x64 level $level" >&2
  case "${FAKE_MODE:-match}" in
    fallback) echo "backend: interpreter (fake refusal)" >&2; exit 3 ;;
    callfallback)   # the cart loaded on the JIT but 2 calls ran on the interpreter: same summary, exit 3
      echo "TIMING ticks=3 mean_ms=1.0000 p50_ms=1.0 p99_ms=1.0 max_ms=1.0 over16_7=0"
      echo "ticks=3 max_units=10 avg_units=9 audio=0 saves0=0 fnv=$fnv"
      echo "backend: interpreter (2 calls fell back: stack: headroom unknown)" >&2
      exit 3 ;;
    diff) fnv=0000dead ;;
  esac
fi
if [ "${FAKE_MODE:-match}" = noload ]; then echo "TRAP t0 fake"; exit 70; fi   # both runs trap in @entry: no tick summary at all
if [ "${FAKE_MODE:-match}" = latetrap ]; then   # both runs trap at tick 2 the same way: a summary of the ticks before it follows
  echo "TRAP t2 fake"; echo "ticks=2 max_units=10 avg_units=9 audio=0 saves0=0 fnv=$fnv"; exit 0
fi
echo "TIMING ticks=3 mean_ms=1.0000 p50_ms=1.0 p99_ms=1.0 max_ms=1.0 over16_7=0"
echo "ticks=3 max_units=10 avg_units=9 audio=0 saves0=0 fnv=$fnv"
FAKE
chmod +x "$T/fake_run"
: > "$T/empty_allow.txt"
printf '# a comment\nx86_64 fakecart\n' > "$T/allow.txt"

fail=0
expect() {   # expect WANT_RC DESCRIPTION ... (runs cart_cmp with FAKE_MODE from the env)
  local want="$1" what="$2"; shift 2
  "$HERE/cart_cmp.sh" -n 3 -a x86_64 "$@" "$T/fake_run" "$T/carts" > "$T/out.txt" 2>&1
  local rc=$?
  if [ "$rc" != "$want" ]; then echo "FAIL: $what: exit $rc, wanted $want"; cat "$T/out.txt"; fail=1; else echo "ok:   $what"; fi
}
FAKE_MODE=match    expect 0 "equal backends exit 0"             -l "$T/empty_allow.txt"
FAKE_MODE=diff     expect 1 "a DIFF exits non-zero"             -l "$T/empty_allow.txt"
FAKE_MODE=fallback expect 1 "an unlisted fallback exits non-zero" -l "$T/empty_allow.txt"
FAKE_MODE=fallback expect 0 "an allowlisted fallback exits 0"   -l "$T/allow.txt"
FAKE_MODE=fallback expect 1 "the allowlist is per architecture" -l "$T/allow.txt" -a aarch64
FAKE_MODE=diff     expect 1 "a DIFF is not excused by the allowlist" -l "$T/allow.txt"
# -L LEVEL: the JIT run is asked for the level, and must say it ran at it.
FAKE_MODE=match    expect 0 "-L 2: equal backends at level 2 exit 0"  -l "$T/empty_allow.txt" -L 2
FAKE_MODE=match    expect 0 "-L with a list of words"            -l "$T/empty_allow.txt" -L forward,layout
FAKE_MODE=nolevel  expect 1 "-L: a backend line without the level is an ERROR" -l "$T/empty_allow.txt" -L 2
if grep -q 'does not name level 2' "$T/out.txt"; then echo "ok:   the missing level is reported"; else echo "FAIL: the missing level was not reported"; cat "$T/out.txt"; fail=1; fi
FAKE_MODE=nolevel  expect 0 "without -L a missing level is not checked" -l "$T/empty_allow.txt"
FAKE_MODE=diff     expect 1 "-L: a DIFF at level 1 exits non-zero" -l "$T/empty_allow.txt" -L 1
# A cart whose summaries are equal but whose JIT run had per-call interpreter fallbacks is a FALLBACK, never a MATCH.
FAKE_MODE=callfallback expect 1 "a per-call fallback exits non-zero even when the summaries are equal" -l "$T/empty_allow.txt"
if grep -q 'FALLBACK' "$T/out.txt" && grep -q '2 calls fell back: stack: headroom unknown' "$T/out.txt" && ! grep -q ' MATCH ' "$T/out.txt"; then
  echo "ok:   the per-call fallback is reported as FALLBACK with its reason"
else echo "FAIL: the per-call fallback was not reported as FALLBACK with its reason"; cat "$T/out.txt"; fail=1; fi
# A cart that never ran (no tick summary in either run) must not be a MATCH just because both empty runs are equal.
FAKE_MODE=noload   expect 1 "a cart that did not run its ticks exits non-zero" -l "$T/empty_allow.txt"
if grep -q 'no tick summary' "$T/out.txt" && ! grep -q ' MATCH ' "$T/out.txt"; then echo "ok:   the cart that did not run is reported as ERROR"; else echo "FAIL: not reported"; cat "$T/out.txt"; fail=1; fi
# A cart that trapped after some ticks is not a MATCH either (both runs stopped early), and it is not "did not run".
FAKE_MODE=latetrap expect 1 "a cart that trapped after some ticks exits non-zero" -l "$T/empty_allow.txt"
if grep -q ' TRAP .*the cart trapped (the same way on both backends)' "$T/out.txt" && ! grep -qE ' MATCH |did not run' "$T/out.txt"; then
  echo "ok:   the cart that trapped later is reported as TRAP, with what both runs said"
else echo "FAIL: the late trap was not reported as TRAP"; cat "$T/out.txt"; fail=1; fi
# The shipped allowlist is empty: only comments and blank lines.
if grep -Ev '^[[:space:]]*(#.*)?$' "$HERE/jit_fallback_allowlist.txt" | grep -q .; then
  echo "FAIL: tools/perf/jit_fallback_allowlist.txt must be empty (every cart JITs on x86_64 and aarch64)"; fail=1
else echo "ok:   the shipped allowlist is empty"; fi
# (the scratch folder is left behind on purpose: nothing here deletes)
exit "$fail"
