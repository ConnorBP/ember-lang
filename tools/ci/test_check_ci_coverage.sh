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

# a test that exists only with the console option: linux-x64 builds the console and runs whatever is there, so it is covered; without the console in
# linux-x64 it is in no list of linux-console and must be red. (The group `rest` of linux-arm64-qemu runs whatever is there as well, but does not build the
# console, though two other groups of that job do: a check that looks at a job as a whole would count it and stay green here.)
out="$("${CHECK[@]}" --inject-ctest zz_fake_console@console 2>&1)"; rc=$?
if [ $rc -eq 0 ]; then echo "ok   a new test of the console is run by linux-x64 without being named"; else echo "FAIL a new test of the console counts as not run"; printf '%s\n' "$out" | tail -3; fails=$((fails + 1)); fi
W0="$TMP/ci_x64_without_console.yml"
sed 's/ -DEMBER_BUILD_LINUX_CONSOLE=ON -B build_linux_x64$/ -B build_linux_x64/' "$ROOT/.github/workflows/ci.yml" > "$W0"
cmp -s "$W0" "$ROOT/.github/workflows/ci.yml" && { echo "FAIL self-test: the sed changed nothing (linux-x64 without the console)"; fails=$((fails + 1)); }
expect_red "a ctest that exists only with the console option and is in no -R list, when linux-x64 does not build the console" 'ctest not run.*zz_fake_console' --inject-ctest zz_fake_console@console --workflow "$W0"
expect_red "a test script that no job reaches" 'script not run.*zz_fake_test.cjs' --inject-script console/tests/zz_fake_test.cjs
expect_red "an exception for a test that a job runs" 'stale exception.*pocket_pad' --inject-exception 'pocket_pad no reason'

# changed copies of ci.yml
W="$TMP/ci_no_shader_core_vox.yml"
sed 's/|shader_core|shader_core_vox|/|shader_core|/' "$ROOT/.github/workflows/ci.yml" > "$W"
cmp -s "$W" "$ROOT/.github/workflows/ci.yml" && { echo "FAIL self-test: the sed changed nothing (shader_core_vox)"; fails=$((fails + 1)); }
expect_red "shader_core_vox taken out of the linux-console ctest list (linux-x64 leaves it out on purpose)" 'ctest not run.*shader_core_vox' --workflow "$W"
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
# a test that is left out of every job again (in_context_threads was out of all of them for months): its name goes back into the -E lists
W10="$TMP/ci_threads_out_again.yml"
sed 's/|bench_codegen_paths)\$/|bench_codegen_paths|in_context_threads)$/; s/|bench_codegen_paths|filter_lab_(howl|cascade|prism|squelch))\$/|bench_codegen_paths|in_context_threads|filter_lab_(howl|cascade|prism|squelch))$/; s/|linux_market_live|filter_lab_/|in_context_threads|linux_market_live|filter_lab_/' "$ROOT/.github/workflows/ci.yml" > "$W10"
cmp -s "$W10" "$ROOT/.github/workflows/ci.yml" && { echo "FAIL self-test: the sed changed nothing (in_context_threads)"; fails=$((fails + 1)); }
expect_red "in_context_threads left out of every job again" 'ctest not run.*in_context_threads' --workflow "$W10"
# a script name in a comment is no proof that the script runs (a comment in a workflow run block, in a shell script, in a js file)
W8="$TMP/ci_comment_only.yml"
sed 's|^      - name: Check that every test is in a job$|      - name: Check that every test is in a job\n        run: \|\n          # zz_plant_test.cjs will be wired in later|; ' "$ROOT/.github/workflows/ci.yml" > "$W8"
python3 -I - "$W8" <<'PY'
import sys, re
s = open(sys.argv[1]).read()
# the step above got a second `run:`; put the comment into the run block of the first step that has one instead
s = re.sub(r'\n        run: \|\n          # zz_plant_test.cjs will be wired in later\n        run: ', '\n        run: |\n          # zz_plant_test.cjs will be wired in later\n          ', s, count=1)
open(sys.argv[1], 'w').write(s)
PY
grep -q 'zz_plant_test.cjs will be wired' "$W8" || { echo "FAIL self-test: the comment was not planted"; fails=$((fails + 1)); }
expect_red "a script named only in a comment line of a workflow run block" 'script not run.*zz_plant_test.cjs' --inject-script console/tests/zz_plant_test.cjs --workflow "$W8"
W9="$TMP/ci_really_run.yml"
sed 's|^          # zz_plant_test.cjs will be wired in later$|          node console/tests/zz_plant_test.cjs|' "$W8" > "$W9"
out="$("${CHECK[@]}" --inject-script console/tests/zz_plant_test.cjs --workflow "$W9" 2>&1)"; rc=$?
if [ $rc -eq 0 ]; then echo "ok   the same script named in a command line is counted as run"; else echo "FAIL a script named in a command line is not counted"; printf '%s\n' "$out" | tail -3; fails=$((fails + 1)); fi
if python3 -I - "$HERE" <<'PY'
import sys, importlib.util
sys.dont_write_bytecode = True
sp = importlib.util.spec_from_file_location('c', sys.argv[1] + '/check_ci_coverage.py'); m = importlib.util.module_from_spec(sp); sp.loader.exec_module(m)
sh = m.strip_comments('# a_test.sh\nbash b_test.sh   # c_test.sh\necho "${#x}" d_test.sh\n')
js = m.strip_comments('// a_test.cjs\n/* b_test.cjs\n c_test.cjs */\nrequire("./d_test.cjs"); // e_test.cjs\nconst u = "http://x/f_test.cjs";\n', js=True)
ok = all(n in sh for n in ('b_test.sh', 'd_test.sh')) and not any(n in sh for n in ('a_test.sh', 'c_test.sh')) \
    and all(n in js for n in ('d_test.cjs', 'f_test.cjs')) and not any(n in js for n in ('a_test.cjs', 'b_test.cjs', 'c_test.cjs', 'e_test.cjs'))
sys.exit(0 if ok else 1)
PY
then echo "ok   comments are cut from shell and js text, code is kept"; else echo "FAIL strip_comments"; fails=$((fails + 1)); fi
# (the scratch folder $TMP is left behind: nothing here deletes)
if [ $fails -ne 0 ]; then echo "test_check_ci_coverage: $fails FAILED"; exit 1; fi
echo "test_check_ci_coverage: PASS"
