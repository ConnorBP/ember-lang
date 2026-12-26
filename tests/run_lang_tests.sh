#!/usr/bin/env bash
# ember lang regression suite - lex + parse + sema + import-resolver tests.
#
# Adapted from prism/tests/run_lang_tests.sh (the lang-suite portion only;
# the prism-specific spectator/obf/benchmark/loadscript/hot_reload/features/
# examples blocks are NOT lang-suite and stay in prism). This script is the
# canonical standalone runner: ctest invokes it as
#   bash <src>/tests/run_lang_tests.sh <build_dir>
# and it resolves the three exes out of <build_dir>:
#   PARSE = <build_dir>/ember_check.exe    (parse-only: lex + resolve_imports + parse)
#   SEMA  = <build_dir>/sema_check.exe     (parse + sema against the six standard extensions)
#   CLI   = <build_dir>/ember_cli.exe      (required for positive execution/trap coverage)
#
# Classification (verbatim from prism's runner):
#   valid_*.ember + sema_valid_*.ember + sema_invalid_*.ember  -> must PARSE ok
#       + parse_only_*.ember (sema_invalid_* only fails at sema, not parse;
#       parse_only_* call host natives no ember host registers)
#   invalid_*.ember                                           -> must parse ERROR
#   sema_valid_*.ember + import_test.ember
#       + valid_structs_slices.ember                          -> must SEMA ok
#   sema_invalid_*.ember                                      -> must sema ERROR
#   import_nested/diamond/double/dotdot/self                  -> parse ok AND
#       run end-to-end via CLI (soft-fail SKIP if ember_cli.exe not built yet)
#
# EMBER_LANG_FRONTEND_ONLY=1 runs only the parse + sema checks (ember_check /
# sema_check) and skips every check that executes a script through ember_cli.
# It exists for hosts that cannot run JIT code (SysV x86-64 Linux: the JIT and
# natives use the Win64 convention) so a sanitizer job there still covers the
# frontend. It is never a substitute for the full run.
set -u
FRONTEND_ONLY="${EMBER_LANG_FRONTEND_ONLY:-0}"

BUILD="${1:-./build}"
cd "$(dirname "$0")/.." || exit 2

# Binary suffix: .exe on Windows, empty on macOS/Linux (plan_MACOS_ARM64.md).
EXE=""
case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) EXE=".exe" ;; esac

PARSE="${BUILD}/ember_check${EXE}"
SEMA="${BUILD}/sema_check${EXE}"
CLI="${BUILD}/ember_cli${EXE}"

pass=0; fail=0; skip=0

# SAFETY FAILSAFE: every child invocation runs under a hard per-process timeout
# so a runaway program (infinite loop / unbounded output) is killed BEFORE it
# can freeze the host. `timeout` sends SIGTERM (rc=124) on overrun. Without this
# a looping child that prints forever would grow the captured `out` buffer
# without limit and exhaust RAM — the incident root cause for the test path.
RUN_TIMEOUT=120   # seconds per child process

# Portable `timeout SECONDS CMD...`: macOS has no GNU `timeout`/`gtimeout` by
# default (plan_MACOS_ARM64.md). Use gtimeout if present, else GNU timeout if
# present, else a background-child + watchdog-kill shell shim. The shim runs
# the child in the background, sleeps, and kills it (SIGTERM) if still running
# after SECONDS -> returns 124; otherwise returns the child's REAL exit code
# (so a program that legitimately exits 142 is NOT misread as a SIGALRM
# timeout — the earlier perl `alarm;exec` idiom conflated exit-142 with
# SIGALRM+128 and broke valid_struct_destructure).
if command -v gtimeout >/dev/null 2>&1; then
    timeout() { gtimeout "$@"; }
elif command -v timeout >/dev/null 2>&1; then
    : # GNU timeout already on PATH
else
    timeout() {
        local secs="$1"; shift
        ( "$@" ) & local pid=$!
        # Poll every 0.05 s: a 1 s poll added up to a full second to EVERY one
        # of the ~1000 child runs, which was most of this script's wall time.
        local ticks=0 limit=$((secs * 20))
        while kill -0 "$pid" 2>/dev/null; do
            [ "$ticks" -ge "$limit" ] && { kill -TERM "$pid" 2>/dev/null; wait "$pid" 2>/dev/null; return 124; }
            sleep 0.05; ticks=$((ticks+1))
        done
        wait "$pid" 2>/dev/null; return $?
    }
fi

# Negative fixtures may pin WHICH diagnostic fired (otherwise a fixture passes
# on any unrelated error, e.g. a const-assignment error masking the check it
# is named for). In the file:
#   // expect-error: <substring>      (repeatable; each must appear verbatim)
#   // expect-error-count: N          (the tool's "<KIND>_ERROR (N)" header)
#   // expect-error-sema-check: <substring>
#                                     (like expect-error, but checked only
#                                      against sema_check: for a rule reached
#                                      through one of sema_check's test-only
#                                      natives, which `ember test` lacks)
# All are checked only for `err` expectations (the same grammar `ember test`
# reads; it ignores the -sema-check variant).
check_expected_errors() {
    local file="$1" out="$2" tool="${3:-}" sub n
    while IFS= read -r sub; do
        [ -n "$sub" ] || continue
        if ! printf '%s\n' "$out" | grep -qF -- "$sub"; then
            printf "  missing expected diagnostic: %s\n" "$sub"; return 1
        fi
    done < <( { sed -n 's|^[[:space:]]*//[[:space:]]*expect-error:[[:space:]]*||p' "$file"
                if [ "$tool" = "$SEMA" ]; then
                    sed -n 's|^[[:space:]]*//[[:space:]]*expect-error-sema-check:[[:space:]]*||p' "$file"
                fi; } | sed 's/[[:space:]]*$//')
    n=$(sed -n 's|^[[:space:]]*//[[:space:]]*expect-error-count:[[:space:]]*\([0-9][0-9]*\).*|\1|p' "$file" | head -1)
    if [ -n "$n" ] && ! printf '%s\n' "$out" | grep -qE "_ERROR \($n\)"; then
        printf "  expected exactly %s diagnostic(s)\n" "$n"; return 1
    fi
    return 0
}

# Per-file run options (TC41/TC85), the same `// flags:` header `ember test`
# honours, one or more tokens per line:
#   // flags: --gc-env    lambda envs on the tracing GC heap (ember_cli only;
#                         codegen, so nothing for the frontend checkers)
#   // flags: --ffi       grant PERM_FFI (ember_cli --ffi / sema_check --ffi)
#   // flags: --debug     checked signed arithmetic (ember_cli and sema_check)
#   // flags: --strict-globals  a non-foldable global initializer is an error
#                         (ember_cli and sema_check)
#   // flags: --mem-limit=N  per-context extension-store byte quota (ember_cli
#                         only; SIZE with K/M/G suffixes, 0 = unlimited)
#   // flags: --budget=N / --max-depth=N  per-call instruction budget / call-depth
#                         limit (ember_cli only; a file may lower, never raise)
# file_flags FILE TOOL sets FLAGS to the arguments for TOOL ("cli", "sema" or
# "parse") and returns 1 (with FLAGS_ERR set) on an unknown token: a flag the
# runner does not understand fails the test, it is never silently dropped.
# Trust (RV16): --ffi WIDENS permissions (PERM_FFI also gates call_raw /
# make_executable). `ember test` honours it only with the operator's
# --trust-test-flags. This script needs no such opt-in because it only ever
# runs the repository's OWN corpus (tests/lang next to this script, never a
# directory the caller chooses), which is as trusted as the script itself;
# do not point it at untrusted files.
FLAGS=(); FLAGS_ERR=""
file_flags() {
    local file="$1" kind="$2" tok
    FLAGS=(); FLAGS_ERR=""
    for tok in $(sed -n 's|^[[:space:]]*//[[:space:]]*flags:||p' "$file" | tr -d '\r'); do
        case "$tok" in
            --gc-env)          [ "$kind" = cli ] && FLAGS+=(--gc-env) ;;
            --ffi|--allow-io)  { [ "$kind" = cli ] || [ "$kind" = sema ]; } && FLAGS+=(--ffi) ;;
            --debug)           { [ "$kind" = cli ] || [ "$kind" = sema ]; } && FLAGS+=(--debug) ;;
            --strict-globals)  { [ "$kind" = cli ] || [ "$kind" = sema ]; } && FLAGS+=(--strict-globals) ;;
            --mem-limit=*)     [ "$kind" = cli ] && FLAGS+=("$tok") ;;
            --budget=*|--max-depth=*)  [ "$kind" = cli ] && FLAGS+=("$tok") ;;
            *) FLAGS_ERR="$tok"; return 1 ;;
        esac
    done
    return 0
}

# Which trap ended a runtime_trap_* run (TC21/F105). A trap test passes on
# exit 70 + a "RUNTIME TRAP" report; the file may also pin the reason:
#   // expect-trap: <substring>   (repeatable; each must appear in the host's
#                                 "ember: RUNTIME TRAP: ... (<reason>)" line (under
#                                 --debug "<file>:<line>:<col> in <fn>: ..." and the
#                                 "ember:   called from ..." lines that follow it),
#                                 never just anywhere in the output)
# The passes group's bounds-elim negatives (runtime_trap_fix_passes_oob_* and
# runtime_trap_fix_passes_bounds_elim_*) exist to prove a NEEDED bounds check
# survived the pass, so without their own annotation they must report
# "bounds check": a budget or depth trap (also exit 70) cannot satisfy them.
check_expected_trap() {
    local file="$1" out="$2" sub trap_lines subs
    trap_lines=$(printf '%s\n' "$out" | grep -E 'RUNTIME TRAP:|^ember:   called from ')
    subs=$(sed -n 's|^[[:space:]]*//[[:space:]]*expect-trap:[[:space:]]*||p' "$file" | sed 's/[[:space:]]*$//' | tr -d '\r')
    if [ -z "$subs" ]; then
        case "$(basename "$file")" in
            runtime_trap_fix_passes_oob_*|runtime_trap_fix_passes_bounds_elim_*) subs="bounds check" ;;
        esac
    fi
    while IFS= read -r sub; do
        [ -n "$sub" ] || continue
        if ! printf '%s\n' "$trap_lines" | grep -qF -- "$sub"; then
            printf "  the trap reported is not '%s'\n" "$sub"; return 1
        fi
    done <<< "$subs"
    return 0
}

run() {
    local tool="$1" file="$2" expect="$3"
    local out rc why kind=parse
    [ "$tool" = "$SEMA" ] && kind=sema
    if ! file_flags "$file" "$kind"; then
        printf "FAIL  %s (unknown \`// flags:\` option '%s')\n" "$file" "$FLAGS_ERR"
        fail=$((fail+1)); return
    fi
    out=$(timeout "$RUN_TIMEOUT" "$tool" ${FLAGS[@]+"${FLAGS[@]}"} "$file" 2>&1); rc=$?
    if [ $rc -eq 124 ]; then
        printf "FAIL  %s (TIMEOUT after %ss — possible runaway/infinite loop)\n" "$file" "$RUN_TIMEOUT"
        fail=$((fail+1)); return
    fi
    # ember_check / sema_check exit 1 for a reported diagnostic and 2 for a
    # usage/IO error. Anything else (134 abort, 139 segfault, ...) is a crash,
    # which must never count as "errored as expected".
    if [ "$expect" = "ok" ] && [ $rc -eq 0 ]; then
        printf "PASS  %s\n" "$file"; pass=$((pass+1))
    elif [ "$expect" = "err" ] && [ $rc -eq 1 ] && why=$(check_expected_errors "$file" "$out" "$tool"); then
        printf "PASS  %s (errored as expected)\n" "$file"; pass=$((pass+1))
    else
        printf "FAIL  %s (expected %s, got rc=%d)\n" "$file" "$expect" "$rc"
        [ -n "${why:-}" ] && printf "%s\n" "$why"
        printf "  --- output ---\n%s\n  --------------\n" "$out"
        fail=$((fail+1))
    fi
}

# --- hard requirement: parse + sema checks ---
if [ ! -x "$PARSE" ]; then printf "FATAL: ember_check not found at %s\n" "$PARSE"; exit 2; fi
if [ ! -x "$SEMA" ];  then printf "FATAL: sema_check not found at %s\n" "$SEMA";  exit 2; fi

# parse-only regression (syntactic errors only - sema_invalid_* parse fine,
# failing at sema instead).
# parse_only_*: fixtures that only have to parse (they call host natives no
# ember host registers), so their name does not promise a compilable program.
for f in tests/lang/valid_*.ember tests/lang/runtime_*.ember tests/lang/sema_valid_*.ember tests/lang/sema_invalid_*.ember \
         tests/lang/invalid_realtime_*.ember tests/lang/parse_only_*.ember; do
    run "$PARSE" "$f" ok
done
for f in tests/lang/invalid_*.ember; do
    case "$f" in *invalid_realtime_*) continue;; esac
    run "$PARSE" "$f" err
done

# Sema regression. sema_valid_basics is intentionally standalone (no Prism
# ru64/rf32/clamp dependency), so the entire sema_valid set is a hard gate.
for f in tests/lang/sema_valid_*.ember tests/lang/runtime_audit_semantics.ember \
         tests/lang/runtime_cast_regressions.ember tests/lang/runtime_division_forms.ember tests/lang/runtime_integer_boundaries.ember \
         tests/lang/runtime_language_features.ember tests/lang/import_test.ember \
         tests/lang/valid_structs_slices.ember tests/lang/valid_fn_types.ember tests/lang/valid_realtime.ember \
         tests/lang/runtime_struct_reassign_single.ember tests/lang/runtime_struct_reassign_loop.ember \
         tests/lang/runtime_struct_reassign_multi.ember \
         tests/lang/valid_try_catch.ember tests/lang/valid_throw_nested.ember tests/lang/valid_throw_value.ember \
         tests/lang/valid_try_return.ember tests/lang/valid_catch_return.ember tests/lang/valid_throw_in_catch.ember \
         tests/lang/valid_nested_try_catch.ember tests/lang/runtime_trap_throw_uncaught.ember; do
    run "$SEMA" "$f" ok
done
for f in tests/lang/sema_invalid_*.ember tests/lang/invalid_realtime_*.ember; do
    run "$SEMA" "$f" err
done

# --- import resolver corner cases: parse + run end-to-end via CLI ---
# These parse via ember_check AND run end-to-end via ember_cli (each has a
# main() that returns the chained result). Positive execution is a release
# requirement, not a soft parse-only fallback.
#
# ember_cli's return convention (see examples/ember_cli.cpp): if the entry
# returns i64, that value IS the process exit code (the validation signal).
# So a successful run of import_nested (whose main returns 111) exits 111,
# NOT 0. The runner must assert against each script's documented expected
# value, not rc==0. import_diamond's main returns 2003, but process exit codes
# truncate to 8 bits -> 2003 & 0xFF = 211, so we expect 211 (the OS truncation
# is real and the CLI's comment documents the i64-as-exit-code convention).
if [ "$FRONTEND_ONLY" = 1 ]; then
    for f in tests/lang/import_nested.ember tests/lang/import_diamond.ember \
             tests/lang/import_double.ember tests/lang/import_dotdot.ember \
             tests/lang/import_self.ember; do
        run "$PARSE" "$f" ok
    done
    printf "NOTE  EMBER_LANG_FRONTEND_ONLY=1: parse + sema only, every execution check skipped\n"
else
if [ ! -x "$CLI" ]; then printf "FATAL: ember_cli not found at %s\n" "$CLI"; exit 2; fi

# expected exit codes per import_* script (from each script's header comment;
# import_diamond's 2003 truncates to 211 as an 8-bit exit code).
exp_nested=111; exp_diamond=211; exp_double=100; exp_dotdot=101; exp_self=42

run_import_cli() {
    local f="$1" exp="$2"
    local out rc
    out=$(timeout "$RUN_TIMEOUT" "$CLI" run "$f" 2>&1); rc=$?
    if [ $rc -eq 124 ]; then
        printf "FAIL  %s (TIMEOUT after %ss — possible runaway)\n" "$f" "$RUN_TIMEOUT"
        fail=$((fail+1)); return
    fi
    if [ $rc -eq "$exp" ]; then
        printf "PASS  %s (run main, rc=%d == expected %d)\n" "$f" "$rc" "$exp"; pass=$((pass+1))
    else
        printf "FAIL  %s (run main, rc=%d != expected %d)\n%s\n" "$f" "$rc" "$exp" "$out"; fail=$((fail+1))
    fi
}

# Executable language regressions use main's exit code as their assertion.
for spec in "runtime_audit_semantics.ember:77" "runtime_cast_regressions.ember:42" \
            "runtime_division_forms.ember:78" "runtime_divconst_exact.ember:42" "runtime_intidx_exact.ember:42" "runtime_lambda_ref_capture.ember:42" "runtime_integer_boundaries.ember:79" "runtime_language_features.ember:93" \
            "runtime_global_string_init.ember:42" \
            "runtime_string_encryption.ember:42" \
            "runtime_string_encryption_long.ember:42" \
            "runtime_struct_reassign_single.ember:42" \
            "runtime_struct_reassign_loop.ember:50" \
            "runtime_struct_reassign_multi.ember:3" \
            "runtime_many_params_i64.ember:21" \
            "runtime_many_params_mixed.ember:14" \
            "runtime_many_params_struct_throw.ember:12" \
            "sema_valid_basics.ember:6" "sema_valid_defer_local_ref.ember:94" \
            "sema_valid_priv_fn_intra_module.ember:42" \
            "valid_constexpr.ember:49" "valid_constexpr_recursive.ember:55" \
            "valid_constexpr_in_expr.ember:177" "valid_constexpr_runtime_fallback.ember:20" \
            "valid_static_assert.ember:42" "valid_static_assert_constexpr.ember:49" \
            "valid_for_each_array.ember:60" "valid_for_each_array_u8.ember:60" \
            "valid_for_each_array_empty.ember:0" "valid_for_each_array_break.ember:60" \
            "valid_for_each_array_continue.ember:90" "valid_for_each_array_single.ember:42" \
            "valid_for_each_array_f32.ember:1" \
            "valid_typed_enum.ember:0" "valid_typed_enum_match.ember:20" \
            "valid_enum_from_constexpr.ember:42" \
            "valid_type_stress.ember:123" \
            "valid_fn_types.ember:250" \
            "valid_namespaces.ember:52" \
            "valid_namespaces_intra_call.ember:30" \
            "valid_namespaces_two_ns.ember:7" \
            "valid_struct_destructure.ember:142" \
            "valid_match_guards.ember:3" \
            "valid_try_catch.ember:42" \
            "valid_throw_nested.ember:99" \
            "valid_throw_value.ember:7" \
            "valid_try_return.ember:100" \
            "valid_catch_return.ember:200" \
            "valid_throw_in_catch.ember:55" \
            "valid_nested_try_catch.ember:44" \
            "valid_else_if_chain_long.ember:7" \
            "valid_expr_mix.ember:48" \
            "valid_deep_nested_blocks.ember:42"; do
    f=${spec%%:*}; exp=${spec##*:}
    if ! file_flags "tests/lang/$f" cli; then
        printf "FAIL  %s (unknown \`// flags:\` option '%s')\n" "$f" "$FLAGS_ERR"; fail=$((fail+1)); continue
    fi
    out=$(timeout "$RUN_TIMEOUT" "$CLI" run "tests/lang/$f" ${FLAGS[@]+"${FLAGS[@]}"} 2>&1); rc=$?
    if [ $rc -eq 124 ]; then printf "FAIL  %s (TIMEOUT after %ss)\n" "$f" "$RUN_TIMEOUT"; fail=$((fail+1)); continue; fi
    if [ $rc -eq "$exp" ]; then printf "PASS  %s (explicit expected rc=%d)\n" "$f" "$rc"; pass=$((pass+1))
    else printf "FAIL  %s (rc=%d, expected %d)\n%s\n" "$f" "$rc" "$exp" "$out"; fail=$((fail+1)); fi
done
for f in tests/lang/runtime_trap_*.ember; do
    if ! file_flags "$f" cli; then
        printf "FAIL  %s (unknown \`// flags:\` option '%s')\n" "$f" "$FLAGS_ERR"; fail=$((fail+1)); continue
    fi
    out=$(timeout "$RUN_TIMEOUT" "$CLI" run "$f" ${FLAGS[@]+"${FLAGS[@]}"} 2>&1); rc=$?
    if [ $rc -eq 124 ]; then printf "FAIL  %s (TIMEOUT after %ss)\n" "$f" "$RUN_TIMEOUT"; fail=$((fail+1)); continue; fi
    if [ $rc -eq 70 ] && printf "%s" "$out" | grep -q "RUNTIME TRAP" && why=$(check_expected_trap "$f" "$out"); then
        printf "PASS  %s (recoverable trap)\n" "$f"; pass=$((pass+1))
    else
        printf "FAIL  %s (expected a recoverable trap: rc=70 + the expected RUNTIME TRAP report; got rc=%d)\n" "$f" "$rc"
        [ -n "${why:-}" ] && printf "%s\n" "$why"
        printf "%s\n" "$out"; fail=$((fail+1))
    fi
    why=""
done

# Files that ask for run options (`// flags:`) are executed WITH them: an
# `// expect: N` file must exit N & 0xFF (bash sees 8-bit exit codes on every
# platform). These run only here and in `ember test`; the curated list above
# does not name them.
for f in tests/lang/*.ember; do
    grep -qE '^[[:space:]]*//[[:space:]]*flags:' "$f" || continue
    case "$(basename "$f")" in runtime_trap_*) continue ;; esac
    exp=$(sed -n 's|^[[:space:]]*//.*expect:[[:space:]]*\(-\{0,1\}[0-9][0-9]*\).*|\1|p' "$f" | head -1)
    [ -n "$exp" ] || continue
    exp=$(( exp & 255 ))
    if ! file_flags "$f" cli; then
        printf "FAIL  %s (unknown \`// flags:\` option '%s')\n" "$f" "$FLAGS_ERR"; fail=$((fail+1)); continue
    fi
    out=$(timeout "$RUN_TIMEOUT" "$CLI" run "$f" ${FLAGS[@]+"${FLAGS[@]}"} 2>&1); rc=$?
    if [ $rc -eq 124 ]; then printf "FAIL  %s (TIMEOUT after %ss)\n" "$f" "$RUN_TIMEOUT"; fail=$((fail+1)); continue; fi
    if [ $rc -eq "$exp" ]; then printf "PASS  %s (run with %s, rc=%d)\n" "$f" "${FLAGS[*]:-no flags}" "$rc"; pass=$((pass+1))
    else printf "FAIL  %s (run with %s, rc=%d, expected %d)\n%s\n" "$f" "${FLAGS[*]:-no flags}" "$rc" "$exp" "$out"; fail=$((fail+1)); fi
done

for f in tests/lang/import_nested.ember tests/lang/import_diamond.ember \
         tests/lang/import_double.ember tests/lang/import_dotdot.ember \
         tests/lang/import_self.ember; do
    run "$PARSE" "$f" ok
    case "$f" in
        *import_nested.ember)  run_import_cli "$f" "$exp_nested";;
        *import_diamond.ember) run_import_cli "$f" "$exp_diamond";;
        *import_double.ember)  run_import_cli "$f" "$exp_double";;
        *import_dotdot.ember) run_import_cli "$f" "$exp_dotdot";;
        *import_self.ember)   run_import_cli "$f" "$exp_self";;
    esac
done

# --- --tick lifecycle regressions (surfaced by demo/game) ---
# Two CLI fixes the game-entity sim surfaced, each with its own regression:
#  1. lifecycle_entry_unload: @entry returning <= 0 must NOT start the tick
#     loop (docs/LIFECYCLE.md §1). Before the fix the return-sign clamp misread a
#     negative unload signal as stay-loaded. Assert: no "stopped after" line
#     (no tick ran) + the "module unloaded (no tick)" line is printed.
#  2. lifecycle_tick_trap_exit: a tick-time trap must exit 70 (the recoverable-
#     trap code), not @entry's positive stay-loaded return, so a harness can
#     detect a tick-time assertion failure. Assert: rc==70 + "a tick trapped".
out=$(timeout "$RUN_TIMEOUT" "$CLI" run tests/lang/lifecycle_entry_unload.ember --tick --tick-count 5 --tick-interval 1 2>&1); rc=$?
if [ $rc -eq 124 ]; then printf "FAIL  lifecycle_entry_unload.ember (TIMEOUT after %ss)\n" "$RUN_TIMEOUT"; fail=$((fail+1)); fi
if printf '%s' "$out" | grep -q 'module unloaded (no tick)' && ! printf '%s' "$out" | grep -q 'stopped after'; then
    printf "PASS  lifecycle_entry_unload.ember (negative @entry did not start tick)\n"; pass=$((pass+1))
else
    printf "FAIL  lifecycle_entry_unload.ember (negative @entry should NOT tick)\n%s\n" "$out"; fail=$((fail+1))
fi
out=$(timeout "$RUN_TIMEOUT" "$CLI" run tests/lang/lifecycle_tick_trap_exit.ember --tick --tick-count 10 --tick-interval 1 2>&1); rc=$?
if [ $rc -eq 124 ]; then printf "FAIL  lifecycle_tick_trap_exit.ember (TIMEOUT after %ss)\n" "$RUN_TIMEOUT"; fail=$((fail+1)); fi
if [ $rc -eq 70 ] && printf '%s' "$out" | grep -q 'a tick trapped'; then
    printf "PASS  lifecycle_tick_trap_exit.ember (tick trap -> exit 70)\n"; pass=$((pass+1))
else
    printf "FAIL  lifecycle_tick_trap_exit.ember (expected rc=70 + tick-trap print, got rc=%d)\n%s\n" "$rc" "$out"; fail=$((fail+1))
fi
fi  # FRONTEND_ONLY

# Doc-consistency regression: the shipped defer implementation is
# lexical-block-exit LIFO (docs/spec/CODEGEN_SPEC.md Section 13). Catch a future
# reintroduction of the stale "function-exit" + defer framing in non-audit
# docs (audit .md files legitimately quote the stale text when reporting it).
if grep -rn 'function-exit' docs/ --exclude='AUDIT_*' | grep -i defer; then
    printf "FAIL  docs still say defer is function-exit LIFO (should be lexical-block-exit)\n"
    fail=$((fail+1))
else
    printf "PASS  docs defer semantic is lexical-block-exit (no stale function-exit framing)\n"
    pass=$((pass+1))
fi

printf "\n%d passed, %d failed, %d skipped\n" "$pass" "$fail" "$skip"
[ $fail -eq 0 ]
