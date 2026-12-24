#!/usr/bin/env bash
# Proves that tools/ci/check_ci_coverage.py can fail: each case below changes one thing and the check must go red (and say why),
# after the unchanged tree has passed.
#   usage: test_check_ci_coverage.sh DEFAULT_BUILD_DIR CONSOLE_BUILD_DIR
# The two directories are configured (not built): default, and with -DEMBER_BUILD_LINUX_CONSOLE=ON.
set -u
[ $# -eq 2 ] || { echo "usage: $0 DEFAULT_BUILD_DIR CONSOLE_BUILD_DIR" >&2; exit 2; }
HERE="$(cd "$(dirname "$0")" && pwd)"; ROOT="$(cd "$HERE/../.." && pwd)"
CHECK=(python3 -I "$HERE/check_ci_coverage.py" --build-dir "$1" --console-build-dir "$2")
TMP="$(mktemp -d "${TMPDIR:-/tmp}/ci_coverage_selftest.XXXXXX")"
fails=0
expect_red() { # description, grep pattern, extra args...
    local what="$1" pat="$2"; shift 2
    local out; out="$("${CHECK[@]}" "$@" 2>&1)"; local rc=$?
    if [ $rc -ne 0 ] && printf '%s\n' "$out" | grep -q -- "$pat"; then echo "ok   red as it must be: $what"
    else echo "FAIL the check stayed green or said something else: $what (rc $rc)"; printf '%s\n' "$out" | tail -5; fails=$((fails + 1)); fi
}
out="$("${CHECK[@]}" 2>&1)"; rc=$?
if [ $rc -eq 0 ]; then echo "ok   the tree as it is passes"; else echo "FAIL the tree as it is does not pass"; printf '%s\n' "$out" | tail; fails=$((fails + 1)); fi

expect_red "a ctest that exists only with the console option and is in no -R list of linux-console" 'ctest not run.*zz_fake_console' --inject-ctest zz_fake_console@console
expect_red "a test script that no job reaches" 'script not run.*zz_fake_test.cjs' --inject-script console/tests/zz_fake_test.cjs
expect_red "an exception for a test that a job runs" 'stale exception.*pocket_pad' --inject-exception 'pocket_pad no reason'

# changed copies of ci.yml
W="$TMP/ci_no_blob_store.yml"
sed 's/|blob_store|cart_seed|/|cart_seed|/' "$ROOT/.github/workflows/ci.yml" > "$W"
cmp -s "$W" "$ROOT/.github/workflows/ci.yml" && { echo "FAIL self-test: the sed changed nothing (blob_store)"; fails=$((fails + 1)); }
expect_red "blob_store taken out of the linux-console ctest list" 'ctest not run.*blob_store' --workflow "$W"
W2="$TMP/ci_one_stride.yml"
sed 's/shard: \[1, 2\]/shard: [1]/' "$ROOT/.github/workflows/ci.yml" > "$W2"
cmp -s "$W2" "$ROOT/.github/workflows/ci.yml" && { echo "FAIL self-test: the sed changed nothing (stride)"; fails=$((fails + 1)); }
expect_red "macos-arm64 with only the first of its two ctest strides" 'ctest stride' --workflow "$W2"
W3="$TMP/ci_qemu_sixth.yml"
python3 -I - "$ROOT/.github/workflows/ci.yml" "$W3" <<'PY'
import sys
s = open(sys.argv[1]).read()
a = s.index('          - group: g6\n'); b = s.index('          - group: rest\n')
open(sys.argv[2], 'w').write(s[:a] + s[b:])      # the sixth shard of math_semantics_matrix and ember_test_cli is gone
PY
expect_red "linux-arm64-qemu without the sixth shard group" 'linux-arm64-qemu.*not the complete shards' --workflow "$W3"
W5="$TMP/ci_qemu_nothing_for_fuzz.yml"
sed 's/|fuzz_batch|fuzz_em_seeds)\$'"'"'"$/)$'"'"'"/' "$ROOT/.github/workflows/ci.yml" > "$W5"
cmp -s "$W5" "$ROOT/.github/workflows/ci.yml" && { echo "FAIL self-test: the sed changed nothing (fuzz_batch)"; fails=$((fails + 1)); }
expect_red "fuzz_batch left out of the group that runs it (the rest group still excludes it)" 'selected by no group.*fuzz_batch' --workflow "$W5"
W4="$TMP/ci_continue_on_error.yml"
python3 -I - "$ROOT/.github/workflows/ci.yml" "$W4" <<'PY'
import sys, re
s = open(sys.argv[1]).read()
s = s.replace("  linux-arm64-bti:\n    runs-on: ubuntu-latest\n", "  linux-arm64-bti:\n    runs-on: ubuntu-latest\n    continue-on-error: true\n", 1)
s = s.replace("  macos-arm64:\n    runs-on: macos-15\n", "  macos-arm64:\n    runs-on: macos-15\n    continue-on-error: true\n", 1)
open(sys.argv[2], 'w').write(s)
PY
expect_red "macos-arm64 marked continue-on-error (its tests no longer count)" 'not run by any' --workflow "$W4"
W6="$TMP/ci_no_wasm_console.yml"
sed "s/ctest -R '^console_' -j 3 --output-on-failure/true/" "$ROOT/.github/workflows/ci.yml" > "$W6"
cmp -s "$W6" "$ROOT/.github/workflows/ci.yml" && { echo "FAIL self-test: the sed changed nothing (wasm console)"; fails=$((fails + 1)); }
expect_red "the wasm job without its console ctests (names that exist only in the emscripten build)" 'ctest not run.*console_abi' --workflow "$W6"
W7="$TMP/ci_vst3_advisory.yml"
sed 's/      - name: VST3 ctests/      - name: VST3 ctests\n        continue-on-error: true/' "$ROOT/.github/workflows/ci.yml" > "$W7"
cmp -s "$W7" "$ROOT/.github/workflows/ci.yml" && { echo "FAIL self-test: the sed changed nothing (vst3)"; fails=$((fails + 1)); }
expect_red "the VST3 ctest step marked continue-on-error again" 'ctest not run.*vst3_stress' --workflow "$W7"
rm -f "$W6" "$W7"
rm -f "$W" "$W2" "$W3" "$W4" "$W5"
rmdir "$TMP" 2>/dev/null || true
if [ $fails -ne 0 ]; then echo "test_check_ci_coverage: $fails FAILED"; exit 1; fi
echo "test_check_ci_coverage: PASS"
