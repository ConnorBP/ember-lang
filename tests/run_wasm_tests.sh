#!/usr/bin/env bash
# run_wasm_tests.sh — WASM W1 acceptance: run .ember scripts through the
# Emscripten ThinIR-interpreter CLI (ember_wasm.js) + assert correct results.
#
# Usage: bash tests/run_wasm_tests.sh <build_dir> [node_path]
#
# Curated to the interpreter's W0-validated subset (int arithmetic i64,
# control flow, calls + recursion, for-each, match, structs with i64 fields,
# simple try/catch, lambdas). Narrow-width (i8/i16/i32) arithmetic/casts/
# struct fields + nested try/catch are W2 interpreter coverage gaps (noted in
# docs/planning/WASM_PROGRESS.md W1) — they are EXCLUDED here. Coroutines /
# threads / call_raw are stubbed (not supported in WASM).
#
# Exit 0 = all pass, 1 = any fail.
set -u

BUILD="${1:?usage: run_wasm_tests.sh <build_dir> [node]}"
NODE="${2:-node}"
SRC="$(dirname "$0")/.."
PASS=0; FAIL=0

# each line: <relative script path> <expected RESULT or TRAP> [--fn NAME]
#
# Matching is EXACT per kind of expectation (never a bare prefix match, which
# let "RESULT 1" accept RESULT 10/13/1999 and "RESULT 42" accept 420):
#   RESULT <n>     -> the first RESULT/TRAP line must equal it exactly, and
#                     node must exit (n & 0xFF) (ember_wasm.cpp's convention).
#   TRAP <reason>  -> the line must equal it, or be it followed by ": <detail>"
#                     (ember_wasm prints "TRAP <reason>: <detail>"; the detail
#                     is run-specific and not asserted), and node must exit 70.
# A missing line, a different value, or an abort after the line (wrong exit
# code) all FAIL. On failure the tail of node's stdout+stderr is shown.
run_one() {
    local script="$1"; local expect="$2"; shift 2
    local path="${SRC}/${script}"
    local raw rc out want_rc ok=0
    raw=$("$NODE" "${BUILD}/ember_wasm.js" "$path" "$@" 2>&1); rc=$?
    out=$(printf '%s\n' "$raw" | grep -E '^(RESULT|TRAP) ' | head -1)
    case "$expect" in
        "RESULT "*)
            want_rc=$(( ${expect#RESULT } & 255 ))
            [ "$out" = "$expect" ] && ok=1 ;;
        "TRAP "*)
            want_rc=70
            case "$out" in "$expect"|"$expect: "*) ok=1 ;; esac ;;
        *)
            echo "FAIL  $script -> malformed expectation '$expect' (must start with 'RESULT ' or 'TRAP ')"
            FAIL=$((FAIL+1)); return ;;
    esac
    if [ "$ok" -eq 1 ] && [ "$rc" -eq "$want_rc" ]; then
        echo "PASS  $script -> $out"
        PASS=$((PASS+1))
    else
        echo "FAIL  $script -> got '$out' (rc=$rc), expected '$expect' (rc=$want_rc)"
        printf '%s\n' "$raw" | tail -5 | sed 's/^/      | /'
        FAIL=$((FAIL+1))
    fi
}

echo "=== WASM W1: ember_wasm interpreter acceptance ==="

# 1. arithmetic + params (i64)
run_one tests/lang/valid_arith.ember            "RESULT 13"
# 2. control flow (if/else/while)
run_one tests/lang/valid_control.ember          "RESULT 132"
# 3. recursion: fib(20) = 6765
run_one tests/lang/wasm_fib.ember               "RESULT 6765"
# 4. for-each over a slice
run_one tests/lang/valid_for_each.ember         "RESULT 150"
# 5. match
run_one tests/lang/valid_match.ember            "RESULT 20"
# 6. structs (i64 fields) + destructuring
run_one tests/lang/valid_struct_destructure.ember "RESULT 142"
# 7. simple try/catch (single handler; throw caught)
run_one tests/lang/valid_throw_nested.ember     "RESULT 99"
# 8. lambdas (no capture)
run_one tests/lang/valid_lambda_no_capture.ember "RESULT 84"
# 9. lambdas (capture)
run_one tests/lang/valid_lambda.ember           "RESULT 42"
# 10. integer division/modulo forms (i64)
run_one tests/lang/runtime_division_forms.ember "RESULT 78"
# 11. constexpr recursive fn (fib(10)=55, const-folded at sema)
run_one tests/lang/valid_constexpr_recursive.ember "RESULT 55"
# 12. namespaced intra-module calls
run_one tests/lang/valid_namespaces_intra_call.ember "RESULT 30"
# 13. array push/pop (i64) via the array extension
run_one tests/lang/valid_array_push_pop_i64.ember "RESULT 1"
# 14. struct reassign (i64 fields) — runtime probe
run_one tests/lang/runtime_struct_reassign_single.ember "RESULT 42"
# 15. uncaught throw -> TRAP (the interpreter's recoverable-trap path)
run_one tests/lang/runtime_trap_throw_uncaught.ember "TRAP unhandled throw"
# 16. struct-returning call assigned to a global (CopyBytes frame->global):
#     the interpreter used to read CopyBytes' src1 sentinel as a pointer and
#     copy from linear-memory address 0 into the global.
run_one tests/lang/valid_global_struct_copy_far.ember "RESULT 42"
# 17. narrow packed global field store must not clobber its neighbours
run_one tests/lang/valid_global_field_store_unaligned.ember "RESULT 42"
# 18. runaway recursion is a recoverable StackOverflow trap, not a host abort
run_one tests/lang/runtime_trap_wasm_runaway_recursion.ember "TRAP stack overflow"

# 19. a pathologically deep expression must be a clean COMPILE ERROR in WASM,
#     never an abort: the frontend's recursive walkers run on the JS engine's
#     native stack there, so safety::platform_depth_cap bounds them.
. "$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" && pwd)/../tools/test_tmp/tidy.sh"
tidy_mk GEN_DIR ember_wasm_gen
{ printf 'fn main() -> i64 { return 1'; for _ in $(seq 1 3000); do printf '+1'; done; printf '; }\n'; } > "$GEN_DIR/deep_sum.ember"
deep_out=$("$NODE" "${BUILD}/ember_wasm.js" "$GEN_DIR/deep_sum.ember" 2>&1)
deep_rc=$?
if [ "$deep_rc" -eq 2 ] && printf '%s' "$deep_out" | grep -q "recursion depth exceeded"; then
    echo "PASS  <generated 3000-term sum> -> clean compile error (rc=2)"
    PASS=$((PASS+1))
else
    echo "FAIL  <generated 3000-term sum> -> rc=$deep_rc (expected clean compile error rc=2)"
    FAIL=$((FAIL+1))
fi

# 20. a 600-arm else-if chain (tests/lang/valid_else_if_chain_long.ember,
#     expect 7 natively). The parser, sema and thin_lower all walk else-if
#     chains iteratively (thin_lower since the round-2 repair), so the WASM
#     recursion cap (256, safety::platform_depth_cap) is never reached and the
#     WASM build must compile and run it: exactly RESULT 7, no longer a
#     "recursion depth exceeded" compile error. The second file holds two
#     150-200-arm chains (expect 71), which the pre-fix WASM build refused.
run_one tests/lang/valid_else_if_chain_long.ember "RESULT 7"
run_one tests/lang/valid_fix2_lower_else_if_chain.ember "RESULT 71"

# ---- security-audit fix rounds: interpreter / host regressions ----
# 21. interpreter fixes (interp group): each returns 42 only when fixed.
for t in index_wide abs_i64_min string_from_u64 literal_immutable \
         i64_to_f32_round mpsc_producer_cap string_find_linear value_snapshot; do
    run_one "tests/lang/valid_fix_interp_${t}.ember" "RESULT 42"
done
# 22. WASM host defaults (F149): the instruction budget is ON by default, so a
#     runaway loop is a clean budget trap; struct/array globals get a real
#     layout (no index*8 fallback).
run_one tests/lang/runtime_trap_fix_hosts_budget_loop.ember "TRAP budget exceeded"
run_one tests/lang/valid_fix_hosts_globals_layout.ember     "RESULT 77"
# 23. value aliasing through assignment-as-value and slice args (x86ir RC16
#     PoC shapes: y + (y = 5) == 12, a re-homed slice argument).
for t in assign_value_alias slice_arg_alias slice_rehome; do
    run_one "tests/lang/valid_fix_x86ir_${t}.ember" "RESULT 42"
done
# 24. sema fix-round programs (TC10): K1 bare-fn coercions, constexpr budgets
#     (valid_fix_sema_constexpr_deep_body must still fold or fall back to
#     runtime under the WASM depth cap of 256), namespaces, global layouts.
for spec in alias_controls:68 bare_fn_scalar:59 constexpr_deep_body:80 \
            constexpr_fanout_budget:7 constexpr_loop_budget:9 global_fn_handles:46 \
            global_init_cast:42 global_struct_array_stride:234 \
            global_struct_empty_slice:12 lambda_capture_fn_handle_call:42 \
            lambda_forward:46 lambda_shadow_local:149 narrow_index_in_range:81 \
            ns_constexpr_target:42 ns_handle_target:42 ns_qualified_upgrade:42 \
            ns_upgrade_target:42 string_handle_ok:5 string_neq:86 struct_slice_sync:34; do
    run_one "tests/lang/valid_fix_sema_${spec%%:*}.ember" "RESULT ${spec##*:}"
done
# 25. bounds-check negatives (TC21/F105): the trap must be the BOUNDS check,
#     never a budget or depth trap (run_one pins the TRAP reason exactly).
for t in oob_load oob_negative oob_slice oob_store bounds_elim_bound_too_big \
         bounds_elim_iv_written bounds_elim_le bounds_elim_negative_start; do
    run_one "tests/lang/runtime_trap_fix_passes_${t}.ember" "TRAP bounds check"
done

# 26. GC collection is metered (R18/RC58): ext_gc charges each script
#     collection (live objects + roots + trace candidates) to the run's
#     budget, so 200 collections over 2000 pinned 64-byte objects exhaust a
#     200000 budget. Unmetered, the same script returned 7. Controls: the
#     loops alone fit the same budget (so only collection work trips it), and
#     the full script completes under the default budget. The interpreter
#     traps as soon as a charging native returns with the budget exhausted
#     (RC58), so the collects need not sit in a loop: the straight-line case
#     below (40 gc_collect() calls over a 4M-element array store, ~1.6e8
#     units > the default 1e8 budget) printed RESULT 0 before RC58 and now
#     traps at the native return. (The JIT backends trap at the next budget
#     check instead, and ext_gc refuses collections once the budget is gone.)
gc_script() {  # $1 = number of gc_collect() iterations
    printf 'fn main() -> i64 {\n    let mut keep: i64 = 0;\n    let mut i: i64 = 0;\n'
    printf '    while (i < 2000) { keep = gc_new(64); i = i + 1; }\n'
    printf '    let mut j: i64 = 0;\n    while (j < %s) { gc_collect(); j = j + 1; }\n' "$1"
    printf '    return 7;\n}\n'
}
gc_script 200 > "$GEN_DIR/gc_metered.ember"
gc_script 0   > "$GEN_DIR/gc_no_collect.ember"
SRC_SAVED="$SRC"; SRC="$GEN_DIR"
run_one gc_metered.ember    "TRAP budget exceeded" --budget 200000
run_one gc_no_collect.ember "RESULT 7"             --budget 200000
run_one gc_metered.ember    "RESULT 7"
SRC="$SRC_SAVED"
run_one tests/lang/runtime_trap_fix3_runtime_gc_straight_line_budget.ember "TRAP budget exceeded"

# 27. runaway recursion on a SMALLER node stack (Fu): the WASM default depth
#     cap (256) must trap before V8's stack runs out (hosts embed the runtime
#     with less headroom than node's ~984 KB default). Per-level stack use
#     differs across node/V8 versions, so this gates at 600 KB, the size the
#     hosts group reported failing with the old default (512). Measured on
#     node 20.18 (2026-12): depth 512 died with a RangeError at <= 400 KB and
#     depth 256 trapped cleanly down to ~300 KB. run_one cannot pass node
#     flags, so inline.
LOWSTACK_KB=600
lowstack_raw=$("$NODE" --stack-size=$LOWSTACK_KB "${BUILD}/ember_wasm.js" \
    "${SRC}/tests/lang/runtime_trap_wasm_runaway_recursion.ember" 2>&1)
lowstack_rc=$?
lowstack_out=$(printf '%s\n' "$lowstack_raw" | grep -E '^(RESULT|TRAP) ' | head -1)
case "$lowstack_out" in
    "TRAP stack overflow"|"TRAP stack overflow: "*) lowstack_ok=1 ;;
    *) lowstack_ok=0 ;;
esac
if [ "$lowstack_ok" -eq 1 ] && [ "$lowstack_rc" -eq 70 ]; then
    echo "PASS  runtime_trap_wasm_runaway_recursion.ember (node --stack-size=$LOWSTACK_KB) -> $lowstack_out"
    PASS=$((PASS+1))
else
    echo "FAIL  runtime_trap_wasm_runaway_recursion.ember (node --stack-size=$LOWSTACK_KB) -> got '$lowstack_out' (rc=$lowstack_rc), expected 'TRAP stack overflow' (rc=70)"
    printf '%s\n' "$lowstack_raw" | grep -v '^var Module' | tail -5 | cut -c1-200 | sed 's/^/      | /'
    FAIL=$((FAIL+1))
fi

# 28. call-target provenance (TC91/F179, FX7): ember_wasm gives thin_lower
#     the module's registered-fn allowlist, so every fn-handle call is
#     preceded by a CallTargetGuard (the interpreter's bit test). Without it
#     no guard was lowered at all (fail-open). EMBER_WASM_DUMP_IR prints the
#     lowered IR on stderr; the program must still return 250.
guard_raw=$(EMBER_WASM_DUMP_IR=1 "$NODE" "${BUILD}/ember_wasm.js" "${SRC}/tests/lang/valid_fn_types.ember" 2>&1)
guard_rc=$?
guard_n=$(printf '%s\n' "$guard_raw" | grep -c 'CallTargetGuard')
if [ "$guard_rc" -eq 250 ] && printf '%s\n' "$guard_raw" | grep -qx 'RESULT 250' && [ "$guard_n" -ge 1 ]; then
    echo "PASS  tests/lang/valid_fn_types.ember -> RESULT 250 with $guard_n CallTargetGuard(s) lowered"
    PASS=$((PASS+1))
else
    echo "FAIL  tests/lang/valid_fn_types.ember -> rc=$guard_rc, $guard_n CallTargetGuard(s) (expected RESULT 250 and >= 1 guard)"
    FAIL=$((FAIL+1))
fi

# 29. views of GLOBAL arrays may be returned and stored (slice-view rule):
#     the slice points into the interpreter's globals block, not a frame.
#     Each file returns a value that depends on reading through, or writing
#     through, that slice after the producing call has returned.
run_one tests/lang/valid_global_view_return.ember             "RESULT 60"
run_one tests/lang/valid_global_view_struct_field.ember       "RESULT 77"
run_one tests/lang/valid_global_view_store_slice_global.ember "RESULT 8"
run_one tests/lang/valid_global_view_slice_global_return.ember "RESULT 33"
run_one tests/lang/valid_global_view_two_levels.ember         "RESULT 66"
run_one tests/lang/valid_global_view_mutate.ember             "RESULT 99"
run_one tests/lang/valid_global_view_alias.ember              "RESULT 44"
run_one tests/lang/valid_global_view_nested.ember             "RESULT 17"
run_one tests/lang/valid_global_view_nested_alias.ember       "RESULT 66"
run_one tests/lang/valid_zero_global_all_types.ember          "RESULT 42"
run_one tests/lang/valid_repeat_global.ember                  "RESULT 100"
run_one tests/lang/valid_repeat_local.ember                   "RESULT 26"
run_one tests/lang/valid_blist_decl.ember                     "RESULT 78"
run_one tests/lang/valid_blist_sizeof.ember                   "RESULT 72"
run_one tests/lang/valid_const_capacity.ember                  "RESULT 42"
run_one tests/lang/valid_const_capacity_ns.ember               "RESULT 12"
run_one tests/lang/valid_const_repeat_count.ember              "RESULT 65"
run_one tests/lang/valid_blist_index.ember                    "RESULT 156"
run_one tests/lang/valid_blist_views.ember                    "RESULT 100"
run_one tests/lang/runtime_trap_blist_index_past_len.ember    "TRAP bounds check"
run_one tests/lang/valid_blist_push_pop.ember                 "RESULT 94"
run_one tests/lang/valid_blist_insert_remove.ember            "RESULT 1"
run_one tests/lang/runtime_trap_blist_push_full.ember        "TRAP bounds check"
run_one tests/lang/valid_foreach_fixed_array.ember          "RESULT 190"
run_one tests/lang/valid_foreach_blist.ember                "RESULT 98"

echo
echo "$PASS passed, $FAIL failed"
[ "$FAIL" -eq 0 ]
