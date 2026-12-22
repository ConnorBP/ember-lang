#!/bin/sh
# run_backend_conf.sh MODE BUILD_DIR - the backend conformance suite (docs/planning/plan_WASM_BACKEND.md section 8).
#
#   corpus    every tests/lang valid_* and runtime_* script, the semantics matrix and the hand-built IR case, run on the ThinIR
#             interpreter, the host JIT and the wasm module under node, with the passes off and on. The scripts the emitter
#             refuses are listed in allowlist_<passes>.txt with the reason; an unlisted refusal fails, a listed script that now
#             compiles fails, and fewer than 250 compared scripts fails.
#   controls  an empty corpus must fail, and a deliberate difference on one backend must be reported.
#   mutants   the 12 deliberate emitter faults: every one must make the corpus fail.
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
tmp=$(mktemp -d)
fail=0
A64=
if [ -n "$EMBER_A64_RUNNER" ]; then A64="--a64 $EMBER_A64_RUNNER"; fi
dirs="--dir $root/tests/lang:valid_,runtime_ --dir $here/matrix --dir $here/synthetic"

case "$mode" in
corpus)
  for ps in none default; do
    "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner" $A64 $dirs --tmp "$tmp" --passes $ps --jobs "${JOBS:-6}" \
      --allowlist "$here/allowlist_$ps.txt" --floor 250 || fail=1
  done ;;
controls)
  mkdir -p "$tmp/empty"
  if "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner" --dir "$tmp/empty" --tmp "$tmp" >/dev/null 2>&1; then
    echo "FAIL: an empty corpus passed"; fail=1; else echo "ok: an empty corpus fails"; fi
  if CONF_PERTURB=jit "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner" --dir "$here/matrix" --tmp "$tmp" --expect-mismatch >/dev/null 2>&1; then
    echo "ok: a deliberate difference on the JIT is reported"; else echo "FAIL: a deliberate difference was not reported"; fail=1; fi
  if CONF_PERTURB=interp "$NODE" "$here/run_conf.cjs" --runner "$build/backend_conf_runner" --dir "$here/matrix" --tmp "$tmp" --expect-mismatch >/dev/null 2>&1; then
    echo "ok: a deliberate difference on the interpreter is reported"; else echo "FAIL: a deliberate difference on the interpreter was not reported"; fail=1; fi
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
exit $fail
