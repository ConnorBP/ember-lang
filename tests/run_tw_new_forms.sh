#!/usr/bin/env bash
# tw_new_forms: the x86-64 tree-walker (codegen.cpp, the back end of the Windows build) must agree with the ThinIR
# interpreter on the newer language forms: `|` and `..=` items in match and switch, assert(cond[, text]), the named
# missing-return trap, for ranges (also at the type maximum). Linux and macOS x86-64 hosts run the tree-walker
# natively through math_matrix_runner, so this is the check that does not wait for the Windows job.
#
#   run_tw_new_forms.sh RUNNER LANGDIR CASEDIR
#
# Part 1: fixtures of tests/lang run on the tw backend; exit code must be `// expect: N` & 255, or 70 with the
#         `// expect-trap:` text on the RUNTIME TRAP line.
# Part 2: every `// matrix-case:` of CASEDIR/*.ember (46 break cases written for the join review) is run on interp and
#         tw with --all-cases; the two outputs (results and trap reasons) must be equal.
# Skipped (exit 77) on hosts that are not x86-64 or run under an emulator (the tree-walker emits x86-64 code).
set -u
if [ $# -ne 3 ]; then echo "usage: $0 RUNNER LANGDIR CASEDIR" >&2; exit 2; fi
RUNNER="$1"; LANGDIR="$2"; CASEDIR="$3"
if [ -n "${MATH_MATRIX_EMULATOR:-}" ] || [ "$(uname -m)" != "x86_64" ]; then echo "tw_new_forms: skipped (not a native x86-64 host)"; exit 77; fi
if command -v timeout >/dev/null 2>&1; then T="timeout -k 5 120"; else T=""; fi
ERR=$(mktemp); OUT1=$(mktemp); OUT2=$(mktemp)
trap 'rm -f "$ERR" "$OUT1" "$OUT2"' EXIT
FAILS=0; N=0
FILES="valid_match_or_range valid_switch_or_range valid_assert_pass valid_assert_user_fn
 runtime_trap_assert_text runtime_trap_assert_plain runtime_trap_missing_return_named runtime_trap_match_range_arm valid_enum_cast_checked runtime_trap_enum_cast runtime_trap_enum_cast_wide_u64 runtime_trap_enum_cast_constexpr
 valid_enum_cast_u64_high valid_enum_cast_64_runs runtime_trap_enum_cast_narrow_wrap runtime_trap_enum_cast_u64_negative
 valid_for_range valid_for_range_inclusive_max valid_for_range_inclusive_max_break runtime_trap_for_range_bounds
 valid_math_off_end_missing_return valid_match_guards valid_match_no_wildcard"
for b in $FILES; do
    F="$LANGDIR/$b.ember"; N=$((N + 1))
    if [[ "$b" == runtime_trap_* ]]; then
        want=70
        WHY=$(sed -n 's|^[[:space:]]*//[[:space:]]*expect-trap:[[:space:]]*\(.*[^[:space:]]\).*|\1|p' "$F" | head -1)
    else
        v=$(sed -n 's|^[[:space:]]*//[[:space:]]*expect:[[:space:]]*\(-\{0,1\}[0-9][0-9]*\).*|\1|p' "$F" | head -1)
        if [ -z "$v" ]; then echo "MISMATCH $b - no expect"; FAILS=$((FAILS + 1)); continue; fi
        want=$(( (v % 256 + 256) % 256 )); WHY=""
    fi
    $T "$RUNNER" --backend tw --fn main "$F" >/dev/null 2>"$ERR"; rc=$?
    if [ $rc -ne $want ]; then echo "MISMATCH $b tw expected=$want got=$rc"; FAILS=$((FAILS + 1))
    elif [ -n "$WHY" ] && ! grep -F 'RUNTIME TRAP:' "$ERR" | grep -qF -- "$WHY"; then
        echo "MISMATCH $b tw expected trap \"$WHY\" got: $(grep -F 'RUNTIME TRAP:' "$ERR" | head -1)"; FAILS=$((FAILS + 1))
    fi
done
for F in "$CASEDIR"/*.ember; do
    N=$((N + 1))
    $T "$RUNNER" --backend interp --all-cases "$F" >"$OUT1" 2>&1
    $T "$RUNNER" --backend tw --all-cases "$F" >"$OUT2" 2>&1
    if [ "$(grep -c '^CASE ' "$OUT1")" -lt 5 ] || [ "$(cat "$OUT1")" != "$(cat "$OUT2")" ]; then   # no cmp or diff: the Windows runner has neither
        echo "MISMATCH $(basename "$F") interp vs tw:"; grep -vxF -f "$OUT1" "$OUT2" | head -6; FAILS=$((FAILS + 1))
    fi
done
echo "tw_new_forms: $N files, $FAILS mismatches"
[ $FAILS -eq 0 ] || exit 1
exit 0
