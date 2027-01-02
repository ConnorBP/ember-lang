#!/bin/sh
# run_fuzz_ci.sh MODE BUILD_DIR - the differential fuzzer's CI tests (tools/fuzz/README.md).
#
#   fixed     a fixed run: seeds 1..1000 on the interpreter, the x64 JIT, the WebAssembly module and the tree-walker, with the
#             passes none, default and full. No difference may appear, at least 930 programs must be compared on every back end and the front end
#             may reject at most 3 percent (a generator that stops producing valid programs must not pass). Then the second row, seeds
#             1..500 of the features that only run when asked for: comparisons of texts, `defer` (also in recursions) and bounded lists.
#   bits      seeds 1..300 with `--feature +floatbits`: the exact bits of every float are part of the result, and NaN are made in many
#             ways. Its control: a host that shows a NaN with the sign an x86-64 processor gives it must be reported for at least
#             a tenth of the programs that ran there.
#   controls  the fuzzer must be able to fail: a deliberate fault in each back end (FUZZ_PERTURB=wasm|jit|jit2|tw|passes) must be
#             reported (exit 1); an empty run and a missing build must fail (exit 2); the same seed must give the same program.
#   shrink    a difference is reduced: with a fault in the JIT a generated program of more than 100 lines must shrink to
#             at most 12 lines and still show the difference.
#   hot       programs in the shape of a game's inner loops (gen_hot.py), seeds 1..1000, for the interpreter's decoded instructions: no
#             difference, at least 950 compared on the interpreter, the JIT and the WebAssembly module, every decoded function audited.
#   far       programs with large structs (gen_far.py), seeds 1..250: fields on both sides of every limit of an address form
#   far_controls  a back end that is wrong only at such an offset must be found in them
#   hot_controls  each deliberate fault of the interpreter's decoder that such programs can show must be found in them (the others, which only
#             hand-made ThinIR can show, are in tests/interp_bytecode_test.cpp).
#   quick     the first 150 seeds only (a few seconds; for a change to the generator).
# Exit 0 pass, 1 fail, 77 skipped (no python3 or no node).
mode=$1
build=$2
here=$(cd "$(dirname "$0")" && pwd)
PY=${PYTHON3:-$(command -v python3)}
[ -x "$PY" ] || { echo "run_fuzz_ci: no python3"; exit 77; }
if [ -z "$NODE" ]; then
  NODE=$(command -v node)
  for n in "$HOME"/emsdk/node/*/bin/node; do [ -z "$NODE" ] && [ -x "$n" ] && NODE=$n; done
  export NODE
fi
[ -n "$NODE" ] && [ -x "$NODE" ] || { echo "run_fuzz_ci: no node"; exit 77; }
[ -n "$build" ] || { echo "usage: run_fuzz_ci.sh fixed|bits|controls|shrink|hot|hot_controls|far|far_controls|quick BUILD_DIR"; exit 2; }
tmp=$(mktemp -d)
JOBS=${FUZZ_JOBS:-3}   # three processes at most unless FUZZ_JOBS says otherwise
fail=0
cleanup() {
  # only what this script made, by name, one level deep (no recursive delete)
  for d in "$tmp"/*; do
    if [ -d "$d" ]; then
      for f in "$d"/*; do [ -f "$f" ] && rm -f "$f"; done
      rmdir "$d" 2>/dev/null
    elif [ -f "$d" ]; then rm -f "$d"; fi
  done
  rmdir "$tmp" 2>/dev/null
}
trap cleanup EXIT

ROW2=ints,floats,structs,arrays,slices,enums,match,loops,calls,ns,globals,subslice,texts,defer,blists

case "$mode" in
fixed|quick)
  count=1000; minc=930
  if [ "$mode" = quick ]; then count=150; minc=140; fi
  # every back end must really have run on most programs (a silent skip must not read as a pass); wasm is refused for the
  # one program in five that has a lambda
  floors="--floor interp=$minc --floor jit=$minc --floor jit2=$minc --floor wasm=$((minc * 6 / 10))"
  [ -x "$build/math_matrix_runner" ] && floors="$floors --floor tw=$((minc * 4 / 10))"
  "$PY" "$here/fuzz.py" run --build "$build" --seed 1 --count "$count" --jobs "$JOBS" --out "$tmp/out" \
        --min-compared "$minc" --max-reject-pct 3 --no-shrink $floors
  rc=$?
  [ $rc -eq 0 ] || { echo "run_fuzz_ci: FAIL fixed run exit $rc"; fail=1; }
  # the second row has no lambdas, so the wasm module takes every program but the few that go below its smallest call depth
  count=500; minc=465
  if [ "$mode" = quick ]; then count=80; minc=74; fi
  floors="--floor interp=$minc --floor jit=$minc --floor wasm=$((minc * 9 / 10))"
  [ -x "$build/math_matrix_runner" ] && floors="$floors --floor tw=$((minc * 9 / 10))"
  "$PY" "$here/fuzz.py" run --build "$build" --feature "$ROW2" --seed 1 --count "$count" --jobs "$JOBS" --out "$tmp/out2" \
        --min-compared "$minc" --max-reject-pct 3 --no-shrink $floors
  rc=$?
  [ $rc -eq 0 ] || { echo "run_fuzz_ci: FAIL fixed run of the second row exit $rc"; fail=1; }
  ;;
bits)
  "$PY" "$here/fuzz.py" run --build "$build" --seed 1 --count 300 --jobs "$JOBS" --feature +floatbits --out "$tmp/out" \
        --min-compared 280 --max-reject-pct 3 --no-shrink --floor interp=280 --floor jit=280 --floor jit2=280 --floor wasm=180
  rc=$?
  [ $rc -eq 0 ] || { echo "run_fuzz_ci: FAIL the bits of floats, exit $rc"; fail=1; }
  CONF_RAW_NAN=1 "$PY" "$here/fuzz.py" run --build "$build" --seed 1 --count 100 --jobs "$JOBS" --feature +floatbits --out "$tmp/o_raw" --no-shrink > "$tmp/c_raw.log" 2>&1
  rc=$?
  n=$(sed -n 's/^.*; differences \([0-9]*\) in .*$/\1/p' "$tmp/c_raw.log")
  if [ $rc -ne 1 ] || [ "${n:-0}" -lt 10 ]; then echo "run_fuzz_ci: FAIL a host with another NaN gave exit $rc and ${n:-no} differences in 100 programs, wanted 1 and at least 10"; tail -3 "$tmp/c_raw.log"; fail=1
  else echo "run_fuzz_ci: ok a host with another NaN is reported for $n of 100 programs"; fi
  ;;
controls)
  for m in wasm jit jit2 tw passes; do
    FUZZ_PERTURB=$m "$PY" "$here/fuzz.py" run --build "$build" --seed 1 --count 25 --jobs "$JOBS" --out "$tmp/o_$m" --no-shrink > "$tmp/c_$m.log" 2>&1
    rc=$?
    if [ $rc -ne 1 ]; then echo "run_fuzz_ci: FAIL a fault in '$m' gave exit $rc, wanted 1"; tail -3 "$tmp/c_$m.log"; fail=1
    else echo "run_fuzz_ci: ok a fault in '$m' is reported"; fi
  done
  "$PY" "$here/fuzz.py" run --build "$build" --seed 1 --count 0 --out "$tmp/o_empty" --min-compared 1 > "$tmp/c_empty.log" 2>&1
  rc=$?
  if [ $rc -ne 2 ]; then echo "run_fuzz_ci: FAIL an empty run gave exit $rc, wanted 2"; fail=1; else echo "run_fuzz_ci: ok an empty run fails"; fi
  "$PY" "$here/fuzz.py" run --build "$tmp/no_such_build" --seed 1 --count 5 --jobs 1 --out "$tmp/o_nobuild" --min-compared 1 --no-shrink > "$tmp/c_nobuild.log" 2>&1
  rc=$?
  if [ $rc -eq 0 ]; then echo "run_fuzz_ci: FAIL a missing build passed"; fail=1; else echo "run_fuzz_ci: ok a missing build fails (exit $rc)"; fi
  "$PY" "$here/fuzz.py" run --build "$build" --feature ints,loops,calls,charge --seed 1 --count 25 --jobs "$JOBS" --out "$tmp/o_charge" --no-shrink > "$tmp/c_charge.log" 2>&1
  rc=$?
  if [ $rc -ne 0 ]; then echo "run_fuzz_ci: FAIL charge clean run gave exit $rc"; tail -3 "$tmp/c_charge.log"; fail=1
  else echo "run_fuzz_ci: ok charge clean run passes"; fi
  if [ -x "$build/backend_conf_runner_mut" ]; then
    "$PY" "$here/fuzz.py" run --build "$build" --feature ints,loops,calls,charge --mutant 13 --seed 1 --count 50 --jobs "$JOBS" --out "$tmp/o_m13" --no-shrink > "$tmp/c_m13.log" 2>&1
    rc=$?
    if [ $rc -ne 1 ]; then echo "run_fuzz_ci: FAIL mutant 13 gave exit $rc, wanted 1"; tail -3 "$tmp/c_m13.log"; fail=1
    else echo "run_fuzz_ci: ok mutant 13 is killed"; fi
    # the second row: a module that never gives a handler of a `defer` back runs out of them
    "$PY" "$here/fuzz.py" run --build "$build" --feature "$ROW2" --mutant 25 --seed 1 --count 60 --jobs "$JOBS" --out "$tmp/o_m25" --no-shrink > "$tmp/c_m25.log" 2>&1
    rc=$?
    if [ $rc -ne 1 ]; then echo "run_fuzz_ci: FAIL mutant 25 gave exit $rc, wanted 1"; tail -3 "$tmp/c_m25.log"; fail=1
    else echo "run_fuzz_ci: ok mutant 25 is killed"; fi
  fi
  # and a host whose order of texts takes bytes above 127 for negative ones
  CONF_TEXT_SIGNED=1 "$PY" "$here/fuzz.py" run --build "$build" --feature "$ROW2" --seed 1 --count 60 --jobs "$JOBS" --out "$tmp/o_signed" --no-shrink > "$tmp/c_signed.log" 2>&1
  rc=$?
  if [ $rc -ne 1 ]; then echo "run_fuzz_ci: FAIL a signed order of texts gave exit $rc, wanted 1"; tail -3 "$tmp/c_signed.log"; fail=1
  else echo "run_fuzz_ci: ok a signed order of texts is reported"; fi
  "$PY" "$here/gen.py" --seed 4242 > "$tmp/a.ember"
  "$PY" "$here/gen.py" --seed 4242 > "$tmp/b.ember"
  "$PY" "$here/gen.py" --seed 4243 > "$tmp/c.ember"
  if ! cmp -s "$tmp/a.ember" "$tmp/b.ember"; then echo "run_fuzz_ci: FAIL the same seed gave two programs"; fail=1; fi
  if cmp -s "$tmp/a.ember" "$tmp/c.ember"; then echo "run_fuzz_ci: FAIL two seeds gave one program"; fail=1; fi
  ;;
hot)
  "$PY" "$here/fuzz.py" run --build "$build" --feature hot --seed 1 --count 1000 --jobs "$JOBS" --out "$tmp/out" \
        --min-compared 950 --max-reject-pct 2 --no-shrink --floor interp=950 --floor jit=950 --floor wasm=950
  rc=$?
  [ $rc -eq 0 ] || { echo "run_fuzz_ci: FAIL hot run exit $rc"; fail=1; }
  ;;
far)
  # programs with large structs (gen_far.py): every back end must take nearly all of them
  "$PY" "$here/fuzz.py" run --build "$build" --feature far --seed 1 --count 250 --jobs "$JOBS" --out "$tmp/out" \
        --min-compared 245 --max-reject-pct 2 --no-shrink --floor interp=230 --floor jit=230 --floor jit2=230 --floor wasm=215
  rc=$?
  [ $rc -eq 0 ] || { echo "run_fuzz_ci: FAIL far run exit $rc"; fail=1; }
  ;;
far_controls)
  # an emitter that puts the length of a slice 64 bytes behind its pointer instead of 8 when the field stands more than 255 bytes inside an element:
  # load and store agree with each other, so only what the wrong place held before shows it. The general programs never get there; these must.
  "$PY" "$here/fuzz.py" run --build "$build" --feature far --mutant 27 --seed 1 --count 40 --jobs "$JOBS" --out "$tmp/o_m27" --no-shrink > "$tmp/c_m27.log" 2>&1
  rc=$?
  n=$(sed -n 's/^.*; differences \([0-9]*\) in .*$/\1/p' "$tmp/c_m27.log")
  if [ $rc -ne 1 ] || [ "${n:-0}" -lt 8 ]; then echo "run_fuzz_ci: FAIL fault 27 gave exit $rc and ${n:-no} differences in 40 programs, wanted 1 and at least 8"; tail -3 "$tmp/c_m27.log"; fail=1
  else echo "run_fuzz_ci: ok fault 27 is found in $n of 40 programs"; fi
  ;;
hot_controls)
  for m in 3 4 5 6 8 10; do   # interp_bc::BcFault
    "$PY" "$here/fuzz.py" run --build "$build" --feature hot --interp-fault $m --seed 1 --count 200 --stop-after 1 --jobs "$JOBS" --out "$tmp/o_$m" --no-shrink > "$tmp/h_$m.log" 2>&1
    rc=$?
    if [ $rc -ne 1 ]; then echo "run_fuzz_ci: FAIL fault $m of the interpreter's decoder gave exit $rc, wanted 1"; tail -3 "$tmp/h_$m.log"; fail=1
    else echo "run_fuzz_ci: ok fault $m of the interpreter's decoder is found"; fi
  done
  ;;
shrink)
  "$PY" "$here/gen.py" --seed 12 --size 5 > "$tmp/big.ember"
  before=$(wc -l < "$tmp/big.ember")
  if [ "$before" -lt 100 ]; then echo "run_fuzz_ci: FAIL the program to shrink has only $before lines"; fail=1; fi
  FUZZ_PERTURB=jit "$PY" "$here/fuzz.py" shrink --build "$build" --out "$tmp/small.ember" "$tmp/big.ember" > "$tmp/shrink.log" 2>&1
  rc=$?
  after=$(wc -l < "$tmp/small.ember" 2>/dev/null || echo 9999)
  if [ $rc -ne 0 ] || [ "$after" -gt 12 ]; then echo "run_fuzz_ci: FAIL shrink exit $rc, $before lines to $after (wanted at most 12)"; tail -3 "$tmp/shrink.log"; fail=1
  else
    echo "run_fuzz_ci: ok $before lines shrunk to $after"
    if FUZZ_PERTURB=jit "$PY" "$here/fuzz.py" file --build "$build" "$tmp/small.ember" > /dev/null 2>&1; then
      echo "run_fuzz_ci: FAIL the shrunk program shows no difference"; fail=1
    fi
  fi
  ;;
*)
  echo "usage: run_fuzz_ci.sh fixed|bits|controls|shrink|hot|hot_controls|far|far_controls|quick BUILD_DIR"; exit 2 ;;
esac
[ $fail -eq 0 ] && echo "run_fuzz_ci: $mode PASS" || echo "run_fuzz_ci: $mode FAIL"
exit $fail
