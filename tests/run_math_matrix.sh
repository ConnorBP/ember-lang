#!/usr/bin/env bash
# math_semantics_matrix: run every arithmetic/conversion fixture under several
# backends and pass pipelines and require one answer.
#
#   run_math_matrix.sh CLI RUNNER LANGDIR WORKDIR
#
# Fixtures: LANGDIR/valid_math_*.ember (`// expect: N`) and
# LANGDIR/runtime_trap_math_*.ember (`// expect-trap: <reason>`). Extra entry
# points are declared with `// matrix-case: FN => N` or
# `// matrix-case: FN => trap <reason>` (zero-argument fns returning i64).
# `// flags: --debug` is forwarded; `// matrix-skip: <config> <reason>` skips a
# config for the file and is printed.
#
# Configs: cli, cli-full (ember_cli run --fn, one process per case),
# interp, interp-full (math_matrix_runner --backend interp --all-cases),
# tw (the x86-64 tree-walker; x86-64 hosts without an emulator), tw-mba (tw with
# MBA obfuscation, overflow fixtures only),
# a64, a64-full (math_matrix_runner --backend a64-emit: emits ARM64, never runs).
# MATH_MATRIX_EMULATOR (e.g. "qemu-aarch64 -cpu cortex-a35") prefixes every run.
# MATH_MATRIX_SHARD=K/N (1-based) runs the K-th of N interleaved parts of the fixture list, so that CI can run the parts as parallel
# ctests (math_semantics_matrix_shard_K); a shard without a fixture fails.
set -u

if [ $# -ne 4 ]; then
    echo "usage: $0 CLI RUNNER LANGDIR WORKDIR" >&2
    exit 2
fi
CLI="$1"; RUNNER="$2"; LANGDIR="$3"; WORKDIR="$4"
EMU="${MATH_MATRIX_EMULATOR:-}"
FULL="ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco"

mkdir -p "$WORKDIR" || exit 2

shopt -s nullglob
FILES=()
# valid_math_* also names the pre-existing native-library tests (they call the
# math extension natives, which the runner does not register): not matrix fixtures.
LEGACY=" valid_math_abs_i64_negative.ember valid_math_addons.ember valid_math_extended.ember valid_math_float_bits.ember valid_math_pow_f64.ember valid_math_sqrt_f64.ember "
for f in "$LANGDIR"/valid_math_*.ember "$LANGDIR"/runtime_trap_math_*.ember; do
    case "$LEGACY" in *" $(basename "$f") "*) continue ;; esac
    FILES+=("$f")
done
if [ ${#FILES[@]} -eq 0 ]; then
    echo "math_semantics_matrix: no fixtures found in $LANGDIR" >&2
    exit 1
fi
if [ -n "${MATH_MATRIX_SHARD:-}" ]; then
    case "$MATH_MATRIX_SHARD" in
        [1-9]*/[1-9]*) ;;
        *) echo "math_semantics_matrix: MATH_MATRIX_SHARD wants K/N, not '$MATH_MATRIX_SHARD'" >&2; exit 2 ;;
    esac
    SH_K=${MATH_MATRIX_SHARD%/*}; SH_N=${MATH_MATRIX_SHARD#*/}
    if [ "$SH_K" -lt 1 ] || [ "$SH_K" -gt "$SH_N" ]; then echo "math_semantics_matrix: bad MATH_MATRIX_SHARD '$MATH_MATRIX_SHARD'" >&2; exit 2; fi
    ALL_FILES=("${FILES[@]}"); FILES=()
    for ((i = 0; i < ${#ALL_FILES[@]}; i++)); do
        [ $((i % SH_N)) -eq $((SH_K - 1)) ] && FILES+=("${ALL_FILES[$i]}")
    done
    if [ ${#FILES[@]} -eq 0 ]; then
        echo "math_semantics_matrix: shard $MATH_MATRIX_SHARD has no fixture (of ${#ALL_FILES[@]})" >&2
        exit 1
    fi
    echo "math_semantics_matrix: shard $MATH_MATRIX_SHARD runs ${#FILES[@]} of ${#ALL_FILES[@]} fixtures"
fi

# Portable timeout: macOS has no GNU `timeout` unless coreutils is installed
# (`gtimeout`). Without either, fall back to a background child plus a sleeping
# watchdog: TERM after SECONDS, KILL 5 s later, exit 124 on timeout, otherwise
# the child's real exit code (no polling, so it adds no per-run latency).
if command -v gtimeout >/dev/null 2>&1; then TIMEOUT_BIN=gtimeout
elif command -v timeout >/dev/null 2>&1; then TIMEOUT_BIN=timeout
else TIMEOUT_BIN=""; fi
if [ -n "${EMBER_MATRIX_TIMEOUT_SHIM:-}" ]; then TIMEOUT_BIN=""; fi   # test hook for the shim
run_t() { # seconds cmd...
    local t="$1"; shift
    if [ -n "$TIMEOUT_BIN" ]; then
        # shellcheck disable=SC2086
        "$TIMEOUT_BIN" -k 5 "$t" $EMU "$@"
        return $?
    fi
    # shellcheck disable=SC2086
    $EMU "$@" &
    local pid=$!
    # Watchdog: its output goes to /dev/null so it never holds a $(...) pipe open.
    ( sleep "$t"; kill -TERM "$pid" 2>/dev/null; sleep 5; kill -KILL "$pid" 2>/dev/null ) >/dev/null 2>&1 &
    local wd=$! rc start=$SECONDS
    wait "$pid"; rc=$?
    pkill -P "$wd" 2>/dev/null; kill "$wd" 2>/dev/null; wait "$wd" 2>/dev/null   # stop the watchdog and its sleep
    # Killed by TERM/KILL at or after the limit: report a timeout like GNU timeout.
    if { [ "$rc" -eq 143 ] || [ "$rc" -eq 137 ]; } && [ $((SECONDS - start)) -ge "$t" ]; then return 124; fi
    return "$rc"
}

CONFIGS="cli cli-full interp interp-full"
if [ -z "$EMU" ] && [ "$(uname -m)" = "x86_64" ]; then
    CONFIGS="$CONFIGS tw tw-mba a64 a64-full"
fi
# Windows (MinGW) reports x86_64 as well; an ARM64 host without tw only runs the first four.

FAILS=0; CASES=0; SKIPPED=0
mismatch() { # file fn config expected got
    printf 'MISMATCH %s %s %s expected=[%s] got=[%s]\n' "$1" "$2" "$3" "$4" "$5"
    FAILS=$((FAILS + 1))
}

for F in "${FILES[@]}"; do
    base=$(basename "$F")
    DBG=()
    for tok in $(sed -n 's|^[[:space:]]*//[[:space:]]*flags:||p' "$F" | tr -d '\r'); do
        case "$tok" in
            --debug) DBG=(--debug) ;;
            *) echo "MISMATCH $base - flags unsupported flag [$tok]"; FAILS=$((FAILS + 1)) ;;
        esac
    done
    # expectations: lines "fn|kind|value" (kind = val | trap)
    EXP=()
    v=$(sed -n 's|^[[:space:]]*//[[:space:]]*expect:[[:space:]]*\(-\{0,1\}[0-9][0-9]*\).*|\1|p' "$F" | head -1)
    t=$(sed -n 's|^[[:space:]]*//[[:space:]]*expect-trap:[[:space:]]*||p' "$F" | tr -d '\r' | sed 's/[[:space:]]*$//' | head -1)
    if [ -n "$t" ]; then EXP+=("main|trap|$t")
    elif [ -n "$v" ]; then EXP+=("main|val|$v")
    else echo "MISMATCH $base main - no expect/expect-trap"; FAILS=$((FAILS + 1)); continue; fi
    while IFS= read -r line; do
        line=$(printf '%s' "$line" | tr -d '\r')
        body=${line#*matrix-case:}
        fn=$(printf '%s' "$body" | sed -n 's|^[[:space:]]*\([A-Za-z_][A-Za-z0-9_]*\)[[:space:]]*=>.*|\1|p')
        rhs=$(printf '%s' "$body" | sed -n 's|^[^=]*=>[[:space:]]*||p' | sed 's/[[:space:]]*$//')
        [ -z "$fn" ] && { echo "MISMATCH $base - bad matrix-case line [$line]"; FAILS=$((FAILS + 1)); continue; }
        case "$rhs" in
            trap\ *) EXP+=("$fn|trap|${rhs#trap }") ;;
            *) EXP+=("$fn|val|$rhs") ;;
        esac
    done < <(grep -E '^[[:space:]]*//[[:space:]]*matrix-case:' "$F")

    SKIPS=" "
    while IFS= read -r line; do
        line=$(printf '%s' "$line" | tr -d '\r')
        body=${line#*matrix-skip:}
        cfg=$(printf '%s' "$body" | awk '{print $1}')
        SKIPS="$SKIPS$cfg "
        echo "SKIP $base $body"
        SKIPPED=$((SKIPPED + 1))
    done < <(grep -E '^[[:space:]]*//[[:space:]]*matrix-skip:' "$F")

    for cfg in $CONFIGS; do
        case "$SKIPS" in *" $cfg "*) continue ;; esac
        # tw-mba (the tree-walker with MBA obfuscation) only runs the overflow
        # fixtures: release MBA results must equal the plain ones, and a --debug
        # build skips the MBA rewrite of checked signed + - * and still traps.
        if [ "$cfg" = tw-mba ]; then
            case "$base" in valid_math_ovf_release_wrap_*|runtime_trap_math_ovf_*) ;; *) continue ;; esac
        fi
        case "$cfg" in
            cli|cli-full)
                extra=()
                [ "$cfg" = cli-full ] && extra=(--passes "$FULL")
                for e in "${EXP[@]}"; do
                    fn=${e%%|*}; rest=${e#*|}; kind=${rest%%|*}; want=${rest#*|}
                    CASES=$((CASES + 1))
                    out="$WORKDIR/$base.$cfg.$fn.out"
                    run_t 60 "$CLI" run "$F" "${DBG[@]+"${DBG[@]}"}" "${extra[@]+"${extra[@]}"}" --fn "$fn" >"$out" 2>&1
                    rc=$?
                    if [ "$kind" = trap ]; then
                        if [ $rc -ne 70 ] || ! grep -q "RUNTIME TRAP: .*($want)" "$out"; then
                            mismatch "$base" "$fn" "$cfg" "trap $want" "rc=$rc $(grep -m1 -E 'RUNTIME TRAP|error' "$out" | head -c 160)"
                        fi
                    else
                        w=$(( (want % 256 + 256) % 256 ))
                        if [ $rc -ne $w ]; then
                            mismatch "$base" "$fn" "$cfg" "$want (rc $w)" "rc=$rc $(grep -m1 -E 'RUNTIME TRAP|error' "$out" | head -c 160)"
                        fi
                    fi
                done ;;
            interp|interp-full|tw|tw-mba)
                backend=interp; extra=()
                [ "$cfg" = interp-full ] && extra=(--passes "$FULL")
                [ "$cfg" = tw ] && backend=tw
                [ "$cfg" = tw-mba ] && { backend=tw; extra=(--mba); }
                out="$WORKDIR/$base.$cfg.out"
                run_t 300 "$RUNNER" --backend "$backend" "${DBG[@]+"${DBG[@]}"}" "${extra[@]+"${extra[@]}"}" --all-cases "$F" >"$out" 2>"$out.err"
                rc=$?
                if [ $rc -ne 0 ]; then
                    CASES=$((CASES + 1))
                    mismatch "$base" "*" "$cfg" "exit 0" "rc=$rc $(head -c 200 "$out.err") $(head -c 100 "$out")"
                    continue
                fi
                for e in "${EXP[@]}"; do
                    fn=${e%%|*}; rest=${e#*|}; kind=${rest%%|*}; want=${rest#*|}
                    CASES=$((CASES + 1))
                    got=$(grep -m1 "^CASE $fn " "$out")
                    if [ "$kind" = trap ]; then
                        [ "$got" = "CASE $fn TRAP $want" ] || mismatch "$base" "$fn" "$cfg" "trap $want" "${got:-<none>}"
                    else
                        [ "$got" = "CASE $fn RESULT $want" ] || mismatch "$base" "$fn" "$cfg" "$want" "${got:-<none>}"
                    fi
                done ;;
            a64|a64-full)
                extra=()
                [ "$cfg" = a64-full ] && extra=(--passes "$FULL")
                CASES=$((CASES + 1))
                out="$WORKDIR/$base.$cfg.out"
                run_t 300 "$RUNNER" --backend a64-emit "${DBG[@]+"${DBG[@]}"}" "${extra[@]+"${extra[@]}"}" --all-cases "$F" >"$out" 2>&1
                rc=$?
                [ $rc -eq 0 ] || mismatch "$base" "*" "$cfg" "exit 0" "rc=$rc $(head -c 200 "$out")"
                ;;
        esac
    done
done

echo "math_semantics_matrix: ${#FILES[@]} fixtures, $CASES checks, $FAILS mismatches, $SKIPPED skips (configs: $CONFIGS)"
[ $FAILS -eq 0 ] || exit 1
exit 0
