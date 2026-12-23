#!/usr/bin/env bash
# test_console_run_backend.sh CONSOLE_RUN REPO - console_run's --timing and --backend options
# (docs/planning/plan_CONSOLE_JIT.md 4.8, Stage 0 and 1), including the stack rule under a 1 MiB stack.
set -u
BIN="${1:?usage: $0 CONSOLE_RUN REPO}"; REPO="${2:?usage: $0 CONSOLE_RUN REPO}"
RUNNER_ARGS=()
[ -n "${EMBER_RUNNER:-}" ] && read -r -a RUNNER_ARGS <<< "$EMBER_RUNNER"
run() { ${RUNNER_ARGS[@]+"${RUNNER_ARGS[@]}"} "$BIN" "$@"; }
fail=0
ok() { echo "ok:   $1"; }
bad() { echo "FAIL: $1"; fail=1; }
HELLO="$REPO/console/carts/hello.ember"
BIG="$REPO/console/tests/fixtures/jit_big_frames.ember"

# --timing: both lines, the documented fields, and nothing else changes on stdout
out="$(run "$HELLO" --ticks 50 --quiet --timing 2>/dev/null)"
for key in 'TIMING ticks=50 mean_ms=' 'p50_ms=' 'p99_ms=' 'max_ms=' 'over16_7=' 'TIMING2 p999_ms=' 'over4='; do
  case "$out" in *"$key"*) ok "--timing prints '$key'" ;; *) bad "--timing is missing '$key'"; echo "$out" ;; esac
done
plain="$(run "$HELLO" --ticks 50 --quiet 2>/dev/null)"
[ "$plain" = "$(printf '%s\n' "$out" | grep -v '^TIMING')" ] && ok "--timing only adds the TIMING lines" || bad "--timing changed other output"

# --backend
run "$HELLO" --ticks 3 --backend bogus >/dev/null 2>&1; [ $? = 2 ] && ok "--backend bogus is a usage error (exit 2)" || bad "--backend bogus did not exit 2"
a="$(run "$HELLO" --ticks 50 --quiet --backend interp 2>/dev/null)"
b="$(run "$HELLO" --ticks 50 --quiet --backend jit 2>/dev/null)"; jrc=$?
[ "$jrc" = 0 ] && [ "$a" = "$b" ] && ok "--backend jit: exit 0 and the same stdout as the interpreter" || bad "--backend jit differs from interp (rc $jrc)"
err="$(run "$HELLO" --ticks 3 --backend jit 2>&1 >/dev/null)"
case "$err" in *"backend: jit-x64"*|*"backend: jit-arm64"*) ok "--backend jit reports the JIT backend on stderr" ;; *) bad "no 'backend: jit-*' line: $err" ;; esac
c="$(EMBER_CONSOLE_BACKEND=auto run "$HELLO" --ticks 3 --quiet 2>&1 >/dev/null)"
case "$c" in *"backend: jit-"*) ok "EMBER_CONSOLE_BACKEND=auto selects the JIT" ;; *) bad "EMBER_CONSOLE_BACKEND did not select the JIT: $c" ;; esac

# the default is auto: no option and no environment selects the JIT (as the native frontends do), --backend interp /
# EMBER_CONSOLE_BACKEND=interp still pick the interpreter, and stdout is the same on every backend.
d="$(env -u EMBER_CONSOLE_BACKEND "${RUNNER_ARGS[@]+"${RUNNER_ARGS[@]}"}" "$BIN" "$HELLO" --ticks 3 --quiet 2>&1 >/dev/null)"
case "$d" in *"backend: jit-"*) ok "the default backend is auto: 'backend: jit-' on stderr" ;; *) bad "the default did not select the JIT: $d" ;; esac
e="$(EMBER_CONSOLE_BACKEND=interp run "$HELLO" --ticks 3 --quiet 2>&1 >/dev/null)"
case "$e" in *"backend:"*) bad "EMBER_CONSOLE_BACKEND=interp printed a backend line: $e" ;; *) ok "EMBER_CONSOLE_BACKEND=interp: no 'backend:' line" ;; esac
ds="$(env -u EMBER_CONSOLE_BACKEND "${RUNNER_ARGS[@]+"${RUNNER_ARGS[@]}"}" "$BIN" "$HELLO" --ticks 50 --quiet 2>/dev/null)"
is="$(EMBER_CONSOLE_BACKEND=interp run "$HELLO" --ticks 50 --quiet 2>/dev/null)"
[ "$ds" = "$is" ] && ok "default (auto) and interpreter stdout are equal" || bad "default and interpreter stdout differ"

# metering (GA-PERF-07): indexing and viewing a big global array is charged for the access, and the interpreter and the JIT count
# the same units for it (max_units of the last line)
MU="$REPO/console/tests/fixtures/meter_units.ember"
ui="$(run "$MU" --ticks 5 --quiet --backend interp 2>/dev/null | grep -o 'max_units=[0-9]*')"
uj="$(run "$MU" --ticks 5 --quiet --backend jit 2>/dev/null | grep -o 'max_units=[0-9]*')"
[ -n "$ui" ] && [ "$ui" = "$uj" ] && ok "the same units on the interpreter and the JIT ($ui)" || bad "units differ: interp '$ui' jit '$uj'"
n="${ui#max_units=}"
[ -n "$n" ] && [ "$n" -lt 20000 ] && ok "256 indexes and views of a 4 KB array cost $n units (under 20000, not 2 x 256 x 512)" || bad "indexing a 4 KB array cost '$n' units"

# the stack rule: 32 KiB frames at depth 256 do not fit 1 MiB (or 8 MiB): the cart falls back and traps like the interpreter
ref="$(run "$BIG" --ticks 2 --backend interp 2>/dev/null | grep '^TRAP')"
sh -c 'ulimit -s 1024 2>/dev/null; exec "$@"' sh ${RUNNER_ARGS[@]+"${RUNNER_ARGS[@]}"} "$BIN" "$BIG" --ticks 2 --backend auto > "${TMPDIR:-/tmp}/crb.$$.out" 2> "${TMPDIR:-/tmp}/crb.$$.err"; rc=$?
if [ "$rc" = 70 ] && [ "$(grep '^TRAP' "${TMPDIR:-/tmp}/crb.$$.out")" = "$ref" ] && grep -q 'backend: interpreter (stack: need' "${TMPDIR:-/tmp}/crb.$$.err"; then
  ok "1 MiB stack, 32 KiB frames: falls back (stack rule) and traps exactly like the interpreter"
else bad "1 MiB stack run: rc $rc"; cat "${TMPDIR:-/tmp}/crb.$$.err"; fi
sh -c 'ulimit -s 1024 2>/dev/null; exec "$@"' sh ${RUNNER_ARGS[@]+"${RUNNER_ARGS[@]}"} "$BIN" "$BIG" --ticks 2 --backend jit > /dev/null 2>&1; [ $? = 3 ] && ok "--backend jit exits 3 when the stack rule forces a fallback" || bad "--backend jit did not exit 3 on the stack fallback"
sh -c 'ulimit -s 1024 2>/dev/null; exec "$@"' sh ${RUNNER_ARGS[@]+"${RUNNER_ARGS[@]}"} "$BIN" "$HELLO" --ticks 2 --backend jit > /dev/null 2>&1; [ $? = 0 ] && ok "a small cart still JITs on a 1 MiB stack" || bad "hello did not JIT on a 1 MiB stack"
rm -f "${TMPDIR:-/tmp}/crb.$$.out" "${TMPDIR:-/tmp}/crb.$$.err"

# per-call fallbacks: --test-private-stack runs every tick on a private 1 MiB stack, where the stack headroom is unknown, so every call
# of a JIT module runs on the interpreter. --backend jit must say so and exit 3; --backend auto carries on with the same stdout.
# (Not under AddressSanitizer: it does not follow a plain swapcontext fiber switch. The option is Linux/macOS only.)
if run "$HELLO" --ticks 1 --quiet --test-private-stack >/dev/null 2>&1; then
  pj="$(run "$HELLO" --ticks 3 --backend jit --test-private-stack 2>"${TMPDIR:-/tmp}/crb.$$.perr" >"${TMPDIR:-/tmp}/crb.$$.pout")"; prc=$?
  if [ "$prc" = 3 ] && grep -q '^backend: interpreter (3 calls fell back: stack: headroom unknown)$' "${TMPDIR:-/tmp}/crb.$$.perr"; then
    ok "--backend jit --test-private-stack: 3 calls fell back, exit 3 with the reason"
  else bad "--backend jit --test-private-stack: rc $prc"; cat "${TMPDIR:-/tmp}/crb.$$.perr"; fi
  pa="$(run "$HELLO" --ticks 3 --quiet --backend auto --test-private-stack 2>/dev/null)"; parc=$?
  pi="$(run "$HELLO" --ticks 3 --quiet --backend interp 2>/dev/null)"
  [ "$parc" = 0 ] && [ "$pa" = "$pi" ] && ok "--backend auto on a private stack: exit 0 and the interpreter's stdout" || bad "--backend auto on a private stack differs (rc $parc)"
  rm -f "${TMPDIR:-/tmp}/crb.$$.perr" "${TMPDIR:-/tmp}/crb.$$.pout"
else
  echo "skip: --test-private-stack is not available here (ASan build or not Linux/macOS)"
fi
# the work limit and the COST line (2,000,000 units, 2026-12-22): a runaway loop traps at the limit on both backends,
# the COST line gives the p99 tick in ms on the handheld and in the browser and warns when one is over a frame
TL="$REPO/console/tests/fixtures/trap_loop.ember"
for be in interp jit; do
  t="$(run "$TL" --ticks 3 --backend "$be" 2>/dev/null)"
  case "$t" in *"max_units=2000000"* | *"max_units=1999"*) ok "a runaway loop traps at the 2,000,000-unit limit ($be)" ;; *) bad "the runaway loop did not stop at 2,000,000 units ($be)"; echo "$t" ;; esac
  case "$t" in *"COST p99_units="*"budget=2000000"*) ok "COST line names the budget ($be)" ;; *) bad "no COST line with budget=2000000 ($be)"; echo "$t" ;; esac
  case "$t" in *"COST-WARN"*"in the browser"*) ok "a tick at the limit is over a frame in the browser ($be)" ;; *) bad "no browser COST-WARN at the limit ($be)" ;; esac
done
h="$(run "$HELLO" --ticks 50 --quiet 2>/dev/null)"
case "$h" in *"COST p99_units="*"handheld_ms="*"browser_ms="*) ok "COST line of a small cart has both estimates" ;; *) bad "COST line is missing or incomplete"; echo "$h" ;; esac
case "$h" in *COST-WARN*) bad "a small cart must not warn" ;; *) ok "a small cart does not warn" ;; esac

# tools/perf/calibrate_units.sh: a short run measures the reference cart and suggests a budget
cal="$(bash "$REPO/tools/perf/calibrate_units.sh" -n 40 -r "${EMBER_RUNNER:-}" "$BIN" 2>&1)"
case "$cal" in *"suggested budget:"*"current budget  : 2000000"*) ok "calibrate_units.sh prints a suggestion next to the current budget" ;; *) bad "calibrate_units.sh printed no suggestion"; echo "$cal" ;; esac
case "$cal" in *"raycast "*) ok "calibrate_units.sh measured the reference cart" ;; *) bad "calibrate_units.sh did not measure raycast" ;; esac
exit "$fail"
