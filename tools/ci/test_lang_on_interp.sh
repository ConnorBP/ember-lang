#!/usr/bin/env bash
# test_lang_on_interp.sh - lang_on_interp.sh against a fake runner: a sanitizer abort, a leak exit, a run without a result line and too few
# scripts must each exit non-zero; scripts the runner refuses or skips must not. No build needed.
#   tools/ci/test_lang_on_interp.sh [SCRATCH_PARENT]     (the scratch folder is left behind: nothing here deletes)
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
T="$(mktemp -d "${1:-${TMPDIR:-/tmp}}/lang_on_interp_test.XXXXXX")"
export TMPDIR="$T"
mkdir -p "$T/lang"
for n in valid_a valid_b valid_refused runtime_trap_c runtime_gc; do echo "fn main() -> i64 { return 0; }" > "$T/lang/$n.ember"; done
echo "fn main( {" > "$T/lang/err_not_run.ember"
cat > "$T/fake" <<'FAKE'
#!/usr/bin/env bash
# fake backend_conf_runner: --no-jit FILE
[ "$1" = --no-jit ] || { echo "fake: expected --no-jit"; exit 2; }
n="$(basename "$2" .ember)"
case "$n" in err_*) echo "fake: an err_ script must not be run"; exit 99 ;; esac
case "${FAKE_MODE:-ok}:$n" in
  asan:valid_b)  echo "==1==ERROR: AddressSanitizer: heap-buffer-overflow"; echo "SUMMARY: AddressSanitizer: heap-buffer-overflow in n_fake"; exit 134 ;;
  leak:valid_b)  echo "SUMMARY: AddressSanitizer: 16 byte(s) leaked in 1 allocation(s)."; exit 23 ;;
  silent:valid_b) exit 0 ;;
esac
case "$n" in
  valid_refused) echo "COMPILE-ERROR fake"; exit 4 ;;
  runtime_gc)    echo "NATIVE-SKIP gc-heap"; exit 0 ;;
  runtime_trap_*) echo "interp main TRAP DivideByZero LOC 1:1 OPS - UNITS 3 GHASH 0"; exit 0 ;;
  *)             echo "interp main RESULT 0x0000000000000000 UNITS 3 GHASH 0"; exit 0 ;;
esac
FAKE
chmod +x "$T/fake"
fail=0
expect() {   # expect WANT_RC WORDS DESCRIPTION FLOOR
  bash "$HERE/lang_on_interp.sh" "$T/fake" "$T/lang" "$4" > "$T/out.txt" 2>&1; rc=$?
  if [ "$rc" = "$1" ] && grep -q "$2" "$T/out.txt"; then echo "ok:   $3"; else echo "FAIL: $3 (exit $rc, wanted $1 and '$2')"; cat "$T/out.txt"; fail=1; fi
}
FAKE_MODE=ok     expect 0 '3 ran on the interpreter, 1 not compiled by the runner.s host, 1 skipped by the runner (collector heap), 0 failed' "three scripts ran, a refused and a skipped one are counted, a trap is a result" 3
FAKE_MODE=ok     expect 1 'only 3 scripts ran (floor 4)' "fewer scripts than the floor fails" 4
FAKE_MODE=asan   expect 1 'FAIL valid_b rc=134' "a sanitizer abort fails" 2
if grep -q 'SUMMARY: AddressSanitizer: heap-buffer-overflow in n_fake' "$T/out.txt"; then echo "ok:   the sanitizer's summary line is shown"; else echo "FAIL: no summary line"; fail=1; fi
FAKE_MODE=leak   expect 1 'FAIL valid_b rc=23' "a leak exit fails" 2
FAKE_MODE=silent expect 1 'FAIL valid_b: exit 0 but no interpreter result line' "a run without a result line fails" 2
bash "$HERE/lang_on_interp.sh" "$T/nothing_here" "$T/lang" > "$T/out.txt" 2>&1; [ $? = 2 ] && echo "ok:   a missing runner exits 2" || { echo "FAIL: a missing runner"; fail=1; }
mkdir -p "$T/empty"
bash "$HERE/lang_on_interp.sh" "$T/fake" "$T/empty" > "$T/out.txt" 2>&1; [ $? = 1 ] && echo "ok:   an empty folder fails" || { echo "FAIL: an empty folder passed"; fail=1; }
exit "$fail"
