#!/usr/bin/env bash
# Self-hosted compiler differential correctness suite (POSIX runner; ctest
# `self_hosted_correctness`). The Windows PowerShell runner
# run_correctness_audit.ps1 covers the same corpus with full 64-bit exit codes.
#
# usage: bash self_hosted/correctness_tests/run_correctness.sh <ember_cli>
#
# Positive programs (every *.ember here with a `// expect: N` line, except the
# reject_* fixtures and the two utilities): the native compiler AND the
# Ember-written pipeline (self_hosted/emberc.ember, path on stdin) must both
# exit with (N & 255), and the self-hosted run must not report a compile
# failure. POSIX exit statuses are 8 bits, so values are compared mod 256.
#
# Rejection fixtures (reject_*.ember, `// selfhost-reject: <code>|negative`):
# emberc.ember must print "self-host compile failed with code <code>" (any
# negative code for `negative`). Fixtures listed in STALE_REJECTS predate
# subset growth (the preview now compiles them correctly) and are reported as
# SKIP until their owner turns them into positive fixtures.
set -u

CLI="${1:?usage: run_correctness.sh <ember_cli>}"
cd "$(dirname "$0")/../.." || exit 2
[ -x "$CLI" ] || { echo "FATAL: ember_cli not found at $CLI"; exit 2; }

TESTS=self_hosted/correctness_tests
RUN_TIMEOUT=120
STALE_REJECTS=" reject_float.ember reject_match.ember reject_string.ember reject_struct.ember "

# Portable `timeout SECONDS CMD...` (macOS has no GNU timeout by default).
if command -v gtimeout >/dev/null 2>&1; then
    run_limited() { gtimeout "$@"; }
elif command -v timeout >/dev/null 2>&1; then
    run_limited() { timeout "$@"; }
else
    run_limited() {
        local secs="$1"; shift
        # Explicit <&0: an async command's stdin is otherwise /dev/null, and
        # the self-hosted driver reads the program path from stdin.
        ( "$@" ) <&0 & local pid=$!
        local ticks=0 limit=$((secs * 20))
        while kill -0 "$pid" 2>/dev/null; do
            [ "$ticks" -ge "$limit" ] && { kill -TERM "$pid" 2>/dev/null; wait "$pid" 2>/dev/null; return 124; }
            sleep 0.05; ticks=$((ticks+1))
        done
        wait "$pid" 2>/dev/null; return $?
    }
fi

selfhost() {   # selfhost <path>  -> stdout+stderr of emberc.ember, returns its exit
    printf '%s\n' "$1" | run_limited "$RUN_TIMEOUT" "$CLI" run self_hosted/emberc.ember --fn main --ffi 2>&1
}

pass=0; fail=0; skip=0; positives=0; rejects=0

for t in "$TESTS"/*.ember; do
    name=$(basename "$t")
    case "$name" in reject_*|diagnose_file.ember|file_pipeline_runner.ember) continue;; esac
    exp=$(sed -n 's|^[[:space:]]*//[[:space:]]*expect:[[:space:]]*\(-\{0,1\}[0-9][0-9]*\)[[:space:]]*$|\1|p' "$t" | head -1)
    if [ -z "$exp" ]; then echo "FAIL $name (no // expect: line)"; fail=$((fail+1)); continue; fi
    positives=$((positives+1))
    e8=$(( exp & 255 ))
    run_limited "$RUN_TIMEOUT" "$CLI" run "$t" --fn main >/dev/null 2>&1; n=$?
    out=$(selfhost "$t"); s=$?
    if [ "$n" -eq "$e8" ] && [ "$s" -eq "$e8" ] && ! printf '%s\n' "$out" | grep -q 'compile failed with code'; then
        echo "PASS $name native=$n self=$s expect=$e8"; pass=$((pass+1))
    else
        echo "FAIL $name native=$n self=$s expect=$e8"
        printf '%s\n' "$out" | tail -3 | sed 's/^/  self: /'
        fail=$((fail+1))
    fi
done

for t in "$TESTS"/reject_*.ember; do
    name=$(basename "$t")
    case "$STALE_REJECTS" in *" $name "*) echo "SKIP $name (stale: the preview subset now accepts it)"; skip=$((skip+1)); continue;; esac
    tag=$(sed -n 's|^[[:space:]]*//[[:space:]]*selfhost-reject:[[:space:]]*\([^[:space:]]*\).*|\1|p' "$t" | head -1)
    if [ -z "$tag" ]; then echo "FAIL $name (no // selfhost-reject: line)"; fail=$((fail+1)); continue; fi
    rejects=$((rejects+1))
    out=$(selfhost "$t"); s=$?
    if [ "$s" -eq 124 ]; then echo "FAIL $name (TIMEOUT)"; fail=$((fail+1)); continue; fi
    code=$(printf '%s\n' "$out" | sed -n 's/.*self-host compile failed with code \(-[0-9][0-9]*\)[[:space:]]*$/\1/p' | tail -1)
    # -60x is the driver failing to read the file, never a subset rejection.
    case "$code" in -60[0-9]) code="";; esac
    if [ -n "$code" ] && { [ "$tag" = negative ] || [ "$code" = "$tag" ]; }; then
        echo "PASS $name rejected with $code"; pass=$((pass+1))
    else
        echo "FAIL $name wanted=$tag got=${code:-accepted (exit $s)}"; fail=$((fail+1))
    fi
done

echo
echo "self-hosted correctness: $pass passed, $fail failed, $skip skipped ($positives positive, $rejects reject)"
# Floor: a glob/cwd mistake must not turn into an empty, green run.
if [ "$positives" -lt 30 ] || [ "$rejects" -lt 10 ]; then
    echo "FAIL corpus too small ($positives positive, $rejects reject)"; exit 1
fi
[ "$fail" -eq 0 ]
