#!/usr/bin/env bash
# tw_gc_rooting: GCV-3 GC-rooting fixtures (tests/lang/valid_gc_root_*.ember and
# valid_gc_index_call_collect.ember) must give one answer on every backend.
#
#   run_tw_gc_rooting.sh RUNNER CLI LANGDIR
#
# runtime_trap_gc_delete_*.ember fixtures are also run: every config must exit 70 and print the `// expect-trap:` text on its RUNTIME TRAP line.
# Per file: `// expect: N`; `// flags: --gc-env` is forwarded to the runner.
# Configs: interp, interp-full, interp-lg (math_matrix_runner --backend interp;
# interp-lg = --passes licm,gvn only: licm before gvn hoists/merges the root-clear
# zeros, which once crashed the interpreter),
# tw (the x86-64 tree-walker; x86-64 hosts without an emulator),
# cli, cli-full (ember_cli run). Exit code must equal N & 255.
# MATH_MATRIX_EMULATOR prefixes every run.
set -u
if [ $# -ne 3 ]; then
    echo "usage: $0 RUNNER CLI LANGDIR" >&2
    exit 2
fi
RUNNER="$1"; CLI="$2"; LANGDIR="$3"
EMU="${MATH_MATRIX_EMULATOR:-}"
FULL="ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco"

shopt -s nullglob
FILES=("$LANGDIR"/valid_gc_root_*.ember "$LANGDIR"/valid_gc_index_call_collect.ember
       "$LANGDIR"/runtime_trap_gc_delete_*.ember)
if [ ! -e "${FILES[0]}" ]; then
    echo "tw_gc_rooting: no fixtures found in $LANGDIR" >&2
    exit 1
fi

if command -v gtimeout >/dev/null 2>&1; then TIMEOUT_BIN=gtimeout
elif command -v timeout >/dev/null 2>&1; then TIMEOUT_BIN=timeout
else TIMEOUT_BIN=""; fi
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
    ( sleep "$t"; kill -TERM "$pid" 2>/dev/null; sleep 5; kill -KILL "$pid" 2>/dev/null ) >/dev/null 2>&1 &
    local wd=$! rc
    wait "$pid"; rc=$?
    pkill -P "$wd" 2>/dev/null; kill "$wd" 2>/dev/null; wait "$wd" 2>/dev/null
    return "$rc"
}

CONFIGS="cli cli-full interp interp-full interp-lg"
if [ -z "$EMU" ] && [ "$(uname -m)" = "x86_64" ]; then CONFIGS="$CONFIGS tw"; fi

ERR=$(mktemp)
trap 'rm -f "$ERR"' EXIT
FAILS=0; CASES=0
for F in "${FILES[@]}"; do
    base=$(basename "$F")
    if [[ "$base" == runtime_trap_* ]]; then
        v=70; want=70
        TRAPWHY=$(sed -n 's|^[[:space:]]*//[[:space:]]*expect-trap:[[:space:]]*\(.*[^[:space:]]\).*|\1|p' "$F" | head -1)
    else
    v=$(sed -n 's|^[[:space:]]*//[[:space:]]*expect:[[:space:]]*\(-\{0,1\}[0-9][0-9]*\).*|\1|p' "$F" | head -1)
    if [ -z "$v" ]; then echo "MISMATCH $base - no expect"; FAILS=$((FAILS + 1)); continue; fi
    want=$(( (v % 256 + 256) % 256 ))
    # 0/1/2/70 collide with ok/trap/usage-or-compile-error exits: a fixture expecting one passes while broken
    case "$want" in 0|1|2|70) echo "MISMATCH $base - expect $v collides with a runner error exit code"; FAILS=$((FAILS + 1)); continue ;; esac
    fi
    [[ "$base" == runtime_trap_* ]] || TRAPWHY=""
    GCENV=()
    if grep -qE '^[[:space:]]*//[[:space:]]*flags:.*--gc-env' "$F"; then GCENV=(--gc-env); fi
    for cfg in $CONFIGS; do
        CASES=$((CASES + 1))
        case "$cfg" in
            cli)         run_t 60 "$CLI" run "$F" --fn main >/dev/null 2>"$ERR" ;;
            cli-full)    run_t 60 "$CLI" run "$F" --passes "$FULL" --fn main >/dev/null 2>"$ERR" ;;
            interp)      run_t 120 "$RUNNER" --backend interp "${GCENV[@]+"${GCENV[@]}"}" --fn main "$F" >/dev/null 2>"$ERR" ;;
            interp-full) run_t 120 "$RUNNER" --backend interp --passes "$FULL" "${GCENV[@]+"${GCENV[@]}"}" --fn main "$F" >/dev/null 2>"$ERR" ;;
            interp-lg)   run_t 120 "$RUNNER" --backend interp --passes licm,gvn "${GCENV[@]+"${GCENV[@]}"}" --fn main "$F" >/dev/null 2>"$ERR" ;;
            tw)          run_t 120 "$RUNNER" --backend tw "${GCENV[@]+"${GCENV[@]}"}" --fn main "$F" >/dev/null 2>"$ERR" ;;
        esac
        rc=$?
        if [ $rc -ne $want ]; then
            printf 'MISMATCH %s %s expected=%s got=%s\n' "$base" "$cfg" "$want" "$rc"
            FAILS=$((FAILS + 1))
        elif [ -n "$TRAPWHY" ] && ! grep -F 'RUNTIME TRAP:' "$ERR" | grep -qF -- "$TRAPWHY"; then
            # exit 70 alone also matches an unrelated trap (e.g. a plain null dereference)
            printf 'MISMATCH %s %s expected trap "%s" got: %s\n' "$base" "$cfg" "$TRAPWHY" "$(grep -F 'RUNTIME TRAP:' "$ERR" | head -1)"
            FAILS=$((FAILS + 1))
        fi
    done
done
echo "tw_gc_rooting: ${#FILES[@]} fixtures, $CASES checks, $FAILS mismatches (configs: $CONFIGS)"
[ $FAILS -eq 0 ] || exit 1
exit 0
