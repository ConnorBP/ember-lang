#!/usr/bin/env bash
# --debug (checked arithmetic) vs .em modules: the header flag EM_FLAG_CHECKED_ARITH
# records the mode a module was compiled in and the loader refuses a mismatch.
# usage: em_debug_flag_test.sh <ember_cli> <tests/lang dir> <work dir>
# The work dir is created if absent; files are overwritten in place (nothing is
# ever deleted here).
set -u
CLI="$1"; LANGDIR="$2"; WORK="$3"
mkdir -p "$WORK" || exit 2
SRC="$LANGDIR/valid_debug_flag_plain.ember"
fail=0
ok()  { echo "ok   - $1"; }
bad() { echo "FAIL - $1"; fail=1; }

# expect_rc DESC EXPECTED_RC STDERR_SUBSTR CMD...
expect_rc() {
    local desc="$1" want="$2" sub="$3"; shift 3
    local err="$WORK/stderr.txt"
    "$@" >"$WORK/stdout.txt" 2>"$err"
    local rc=$?
    if [ "$rc" -ne "$want" ]; then bad "$desc (rc=$rc, want $want): $(head -c 300 "$err")"; return; fi
    if [ -n "$sub" ] && ! grep -q -- "$sub" "$err"; then bad "$desc (stderr lacks '$sub'): $(head -c 300 "$err")"; return; fi
    ok "$desc"
}

for variant in plain rawcode; do
    if [ "$variant" = plain ]; then P=(); else P=(--passes constprop); fi
    DBG="$WORK/dbg_$variant.em"; REL="$WORK/rel_$variant.em"
    "$CLI" emit-em "$SRC" "$DBG" --debug ${P[@]+"${P[@]}"} >/dev/null 2>&1 || bad "$variant: emit-em --debug"
    "$CLI" emit-em "$SRC" "$REL" ${P[@]+"${P[@]}"} >/dev/null 2>&1 || bad "$variant: emit-em (release)"
    expect_rc "$variant: debug .em without --debug is refused" 2 "compiled with --debug" "$CLI" run --allow-raw-em --load-em "$DBG"
    expect_rc "$variant: debug .em with --debug runs" 42 "" "$CLI" run --allow-raw-em --load-em "$DBG" --debug
    expect_rc "$variant: release .em without --debug runs" 42 "" "$CLI" run --allow-raw-em --load-em "$REL"
    expect_rc "$variant: release .em with --debug is refused" 2 "compiled without --debug" "$CLI" run --allow-raw-em --load-em "$REL" --debug
    # run --emit-em shares the writer path
    RUNEM="$WORK/runemit_$variant.em"
    "$CLI" run "$SRC" --debug --emit-em "$RUNEM" ${P[@]+"${P[@]}"} >/dev/null 2>&1 || bad "$variant: run --emit-em --debug"
    expect_rc "$variant: run --emit-em --debug output needs --debug" 2 "compiled with --debug" "$CLI" run --allow-raw-em --load-em "$RUNEM"
done

# The header bit and the IR must agree: a debug module (it carries IntOverflowCheck
# guards) whose header bit is cleared is refused by the loader, not run under release.
OVF="$LANGDIR/runtime_trap_math_ovf_enum_rt2_debug.ember"
TAMP="$WORK/tampered_ovf.em"
if "$CLI" emit-em "$OVF" "$TAMP" --debug >/dev/null 2>&1; then
    printf '\000' | dd of="$TAMP" bs=1 seek=8 count=1 conv=notrunc 2>/dev/null
    expect_rc "an IntOverflowCheck module with a cleared debug bit is refused" 2 "IntOverflowCheck" "$CLI" run --allow-raw-em --load-em "$TAMP"
else
    bad "emit-em --debug of the overflow program"
fi

# --debug is accepted by run, test (a one-file dir), bench and pipe-less usage.
expect_rc "run --debug" 42 "" "$CLI" run "$SRC" --debug
expect_rc "bench --debug" 0 "" "$CLI" bench "$SRC" --debug --iters 1 --warmup 0
exit $fail
