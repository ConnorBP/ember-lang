#!/bin/sh
# run_backend_conf.sh MODE BUILD_DIR - the backend conformance suite (docs/planning/plan_WASM_BACKEND.md section 8).
#
#   corpus    every tests/lang valid_* and runtime_* script, the semantics matrix and the hand-built IR case, run on the ThinIR
#             interpreter, the host JIT and the wasm module under node, with the passes off and on. The scripts the emitter
#             refuses are listed in allowlist_<passes>.txt with the reason; an unlisted refusal fails, a listed script that now
#             compiles fails, and fewer than 250 compared scripts fails. Then the same again for the imported-memory module
#             (the carts' form: a host that owns the memory, the budget and the natives; plan_WASM_BACKEND.md 12), with the
#             scripts of imported/ added, its own allowlist_imported_<passes>.txt and a floor of 350.
#   controls  an empty corpus must fail, and a deliberate difference on one backend must be reported (the wasm back end of
#             either memory mode included).
#   mutants   the 12 deliberate emitter faults of the self-contained module, then faults 1 to 25 of the imported one: every one
#             must make its corpus fail. Fault 19 (the shadow frame not zeroed) cannot be seen: the lowering initialises every
#             local, so no script reads a frame before it writes it, and the native JIT, which does not zero its stack, agrees
#             with the interpreter. It is listed in UNREACHABLE below and the suite says so. Fault 26 (the count of open try handlers
#             is not set back for the next call from the host) needs a module that is called twice: window/tests/compiled has it.
#   filters   the four filters (Quality 0 and 1, a moving cutoff) as wasm against the native JIT, bit for bit, under node and (when
#             Chromium is installed) inside an AudioWorklet.
# Exit 0 pass, 1 fail, 77 skipped (no node).
mode=$1
build=$2
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
NODE=${NODE:-$(command -v node)}
if [ -z "$NODE" ]; then
  for n in "$HOME"/emsdk/node/*/bin/node; do [ -x "$n" ] && NODE=$n; done
fi
[ -x "$NODE" ] || { echo "run_backend_conf: no node found (set NODE)"; exit 77; }
[ -n "$build" ] || { echo "usage: run_backend_conf.sh corpus|controls|mutants|filters BUILD_DIR"; exit 2; }
. "$(cd "$(dirname "$0")" && pwd)/../../tools/test_tmp/tidy.sh"
tidy_mk tmp run_backend_conf
fail=0
A64=
if [ -n "$EMBER_A64_RUNNER" ]; then A64="--a64 $EMBER_A64_RUNNER"; fi
dirs="--dir $root/tests/lang:valid_,runtime_ --dir $here/matrix --dir $here/synthetic"
idirs="$dirs --dir $here/imported"
UNREACHABLE=" 19 "

case "$mode" in
corpus)
  for ps in none default; do
    "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner" $A64 $dirs --tmp "$tmp" --passes $ps --jobs "${JOBS:-6}" \
      --allowlist "$here/allowlist_$ps.txt" --floor 250 --max-canonical 0 || fail=1
  done
  # the imported-memory module, and the call-depth limit changed after the module was made (a module without depth checks does not take a
  # case below its smallest safe limit, so those are skipped and counted; one with them reads the limit at run time)
  for ps in none default; do
    "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner" --imported $idirs --tmp "$tmp" --passes $ps --jobs "${JOBS:-6}" \
      --allowlist "$here/allowlist_imported_$ps.txt" --floor 350 --max-canonical 0 || fail=1
  done
  "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner" --imported --depth 6 --dir "$here/matrix" --dir "$here/imported" --tmp "$tmp" \
    --passes default --jobs "${JOBS:-6}" || fail=1 ;;
controls)
  mkdir -p "$tmp/empty"
  if "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner" --dir "$tmp/empty" --tmp "$tmp" >/dev/null 2>&1; then
    echo "FAIL: an empty corpus passed"; fail=1; else echo "ok: an empty corpus fails"; fi
  if CONF_PERTURB=jit "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner" --dir "$here/matrix" --tmp "$tmp" --expect-mismatch >/dev/null 2>&1; then
    echo "ok: a deliberate difference on the JIT is reported"; else echo "FAIL: a deliberate difference was not reported"; fail=1; fi
  # a function that the interpreter does not decode is counted: without the fetch of registers from homes at odd offsets (interp_bc::BF_NoFetch), and
  # with a narrow load that counts as eight bytes (BF_WideLoad), odd_homes.ember has some
  for f in 0 101 102; do
    "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner" --imported --file "$here/imported/odd_homes.ember" --tmp "$tmp" --max-canonical 0 --interp-fault $f >"$tmp/f$f.log" 2>&1; rc=$?
    n=$(sed -n 's/^FAIL: \([0-9]*\) functions run on its general handlers.*/\1/p' "$tmp/f$f.log")
    if { [ $f = 0 ] && [ $rc = 0 ] && grep -q '^the interpreter decodes \([0-9][0-9]*\) of \1 functions' "$tmp/f$f.log"; } || { [ $f != 0 ] && [ $rc = 1 ] && [ "${n:-0}" -ge 1 ]; }; then
      echo "ok: functions that the interpreter does not decode are counted (fault $f: ${n:-0})"; else echo "FAIL: functions that the interpreter does not decode are not counted (fault $f)"; fail=1; fi
  done
  if "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner" --imported --file "$here/imported/odd_homes.ember" --tmp "$tmp" --interp-fault 11 --expect-mismatch >/dev/null 2>&1; then
    echo "ok: a register that is not fetched from its home is reported (fault 11)"; else echo "FAIL: fault 11 of the decoder was not reported"; fail=1; fi
  if CONF_PERTURB=interp "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner" --dir "$here/matrix" --tmp "$tmp" --expect-mismatch >/dev/null 2>&1; then
    echo "ok: a deliberate difference on the interpreter is reported"; else echo "FAIL: a deliberate difference on the interpreter was not reported"; fail=1; fi
  if CONF_PERTURB=wasm "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner" --dir "$here/matrix" --tmp "$tmp" --expect-mismatch >/dev/null 2>&1; then
    echo "ok: a deliberate difference on the wasm module is reported"; else echo "FAIL: a deliberate difference on the wasm module was not reported"; fail=1; fi
  if CONF_PERTURB=wasm "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner" --imported --dir "$here/imported" --tmp "$tmp" --expect-mismatch >/dev/null 2>&1; then
    echo "ok: a deliberate difference on the imported-memory module is reported"; else echo "FAIL: a deliberate difference on the imported-memory module was not reported"; fail=1; fi
  # the twin of the text maps is not decoration: with the store's fault 11 (a lookup of a text costs nothing) the native back ends charge
  # less than the JavaScript store, so the same script must now be reported as a difference
  if [ -x "$build/backend_conf_runner_lf" ]; then
    if EMBER_LIST_FAULT=11 LIST_FAULT=11 "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner_lf" --imported --file "$here/imported/text_maps.ember" --tmp "$tmp" --expect-mismatch >/dev/null 2>&1; then
      echo "ok: a text-map store that charges nothing for a lookup is reported (fault 11)"; else echo "FAIL: fault 11 of the text-map store was not reported"; fail=1; fi
    if EMBER_LIST_FAULT=13 LIST_FAULT=13 "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner_lf" --imported --file "$here/imported/text_maps.ember" --tmp "$tmp" --expect-mismatch >/dev/null 2>&1; then
      echo "ok: a text-map store that forgets to update its entries when the letters move is reported (fault 13)"; else echo "FAIL: fault 13 of the text-map store was not reported"; fail=1; fi
  else echo "FAIL: backend_conf_runner_lf is not built (the controls of the text-map twin need it)"; fail=1; fi
  # the control that matters most: a run in which no script compiled must fail, or every check passes while everything falls back
  # (the floor does that: a corpus whose scripts all use natives the host does not provide compiles none)
  if "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner" --imported --dir "$here/matrix" --tmp "$tmp" --passes none --floor 100 >/dev/null 2>&1; then
    echo "FAIL: a run that compared fewer scripts than its floor passed"; fail=1; else echo "ok: a run below its floor fails"; fi
  # ember_block must refuse frames > ember_max_frames (the sample helpers would write past the channel buffers)
  if "$build/ember_cli" emit-wasm "$here/audio/clamp_vst.ember" "$tmp/clamp.wasm" --profile audio >/dev/null 2>&1 && "$NODE" "$here/audio/clamp_check.cjs" "$tmp/clamp.wasm"; then
    echo "ok: ember_block refuses frames above ember_max_frames"; else echo "FAIL: ember_block accepted frames above ember_max_frames"; fail=1; fi ;;
mutants)
  [ -x "$build/backend_conf_runner_mut" ] || { echo "no backend_conf_runner_mut"; exit 77; }
  m=1
  while [ $m -le 12 ]; do
    if "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner_mut" --mutant $m $dirs --tmp "$tmp" --passes default \
         --jobs "${JOBS:-6}" >"$tmp/m$m.log" 2>&1; then
      echo "FAIL: mutant $m survived"; fail=1
    else
      echo "ok: mutant $m killed ($(grep -c '^MISMATCH' "$tmp/m$m.log") script(s) differ)"
    fi
    m=$((m + 1))
  done
  m=1
  while [ $m -le 25 ]; do
    case "$UNREACHABLE" in *" $m "*) echo "ok: imported mutant $m is not observable (see the header): not run"; m=$((m + 1)); continue ;; esac
    depth=; [ $m = 14 ] && depth="--depth 6"   # the baked limit only shows where the host's limit differs
    if "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner_mut" --imported --mutant $m $depth $idirs --tmp "$tmp" --passes default \
         --jobs "${JOBS:-6}" >"$tmp/im$m.log" 2>&1; then
      echo "FAIL: imported mutant $m survived"; fail=1
    else
      echo "ok: imported mutant $m killed ($(grep -c '^MISMATCH\|^FAIL' "$tmp/im$m.log") script(s) differ)"
    fi
    m=$((m + 1))
  done ;;
filters)
  [ -x "$build/filter_ref" ] || { echo "no filter_ref (EMBER_FILTER_LAB is off)"; exit 77; }
  for f in howl cascade prism squelch; do
    "$build/ember_cli" emit-wasm "$root/examples/filters/${f}_vst.ember" "$tmp/$f.wasm" --profile audio >/dev/null 2>&1 || { echo "FAIL: $f did not compile to wasm"; fail=1; continue; }
    for q in 0 1; do
      "$build/filter_ref" --script "$root/examples/filters/${f}_vst.ember" --quality $q --frames 96000 --block 128 --scene 1 --ftz 0 --cont 12800 --prefix "$tmp/${f}_$q" >/dev/null || { fail=1; continue; }
      # ember_save against the native save_state (same bytes), ember_load into a fresh instance and the continuation (same samples)
      if "$NODE" "$here/filter_wasm.cjs" "$tmp/$f.wasm" "$tmp/${f}_$q" --state >"$tmp/${f}_${q}_st.log" 2>&1; then echo "ok: $f q$q save/load round trip == native"; else echo "FAIL: $f q$q state"; cat "$tmp/${f}_${q}_st.log"; fail=1; fi
      if [ $q = 1 ]; then
        "$build/filter_ref" --script "$root/examples/filters/${f}_vst.ember" --quality 1 --frames 48000 --block 128 --scene 1 --f64 --prefix "$tmp/${f}_64" >/dev/null || fail=1
        if "$NODE" "$here/filter_wasm.cjs" "$tmp/$f.wasm" "$tmp/${f}_64" --f64 >/dev/null 2>&1; then echo "ok: $f ember_block64 == native process_f64"; else echo "FAIL: $f f64"; fail=1; fi
      fi
      if "$NODE" "$here/filter_wasm.cjs" "$tmp/$f.wasm" "$tmp/${f}_$q" --check >"$tmp/${f}_$q.log" 2>&1; then echo "ok: $f q$q wasm == native JIT (96000 samples)"
      else echo "FAIL: $f q$q"; cat "$tmp/${f}_$q.log"; fail=1; fi
      if [ -x "${CHROMIUM:-/usr/bin/chromium}" ] && [ -z "$NO_WORKLET" ]; then
        # Prism only: with the worklet's Math.tan/exp/log (not glibc's) 110 of 96,000 samples differ by at most 1.9e-9, the same samples
        # filter_wasm.cjs names for Math under node (plan 10.1); the others are bit for bit. Remove the tolerance with S1 (own libm).
        tol=0; [ "$f" = prism ] && tol=6e-8
        if "$NODE" "$here/worklet/worklet_render.cjs" "$tmp/$f.wasm" "$tmp/${f}_$q" --chrome "${CHROMIUM:-/usr/bin/chromium}" --max-abs $tol --out "$tmp" --port $((9700 + $$ % 200)) ; then :; else echo "FAIL: $f q$q in the AudioWorklet"; fail=1; fi
      fi
    done
  done
  # control: a fresh instance that skips ember_load must differ from the native continuation
  if "$NODE" "$here/filter_wasm.cjs" "$tmp/howl.wasm" "$tmp/howl_1" --state --skip-load >/dev/null 2>&1; then echo "ok: control: skipping ember_load is reported"; else echo "FAIL: control: skipping ember_load was not reported"; fail=1; fi
  # control: the output of a different filter must not compare equal
  "$build/filter_ref" --script "$root/examples/filters/cascade_vst.ember" --quality 1 --frames 12800 --block 128 --scene 1 --prefix "$tmp/other" >/dev/null
  "$build/filter_ref" --script "$root/examples/filters/howl_vst.ember" --quality 1 --frames 12800 --block 128 --scene 1 --prefix "$tmp/mine" >/dev/null
  if "$NODE" "$here/filter_wasm.cjs" "$tmp/howl.wasm" "$tmp/other" --check >/dev/null 2>&1; then echo "FAIL: control: the wrong reference compared equal"; fail=1; else echo "ok: control: the wrong reference is reported"; fi ;;
*) echo "unknown mode $mode"; exit 2 ;;
esac
# the generated programs and pictures of a good run are of no use to anybody (138 MB a run): the loose files of this run's own folder go, by name; a failed run keeps them
if [ $fail = 0 ]; then for f in "$tmp"/*; do [ -f "$f" ] && rm -f -- "$f"; done; rmdir "$tmp" 2>/dev/null; fi
exit $fail
