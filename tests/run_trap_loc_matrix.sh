#!/usr/bin/env bash
# trap_loc_matrix: GA-DIAG-04. Every runtime_trap_debugloc_* fixture must report the
# SAME located trap text on every backend, and release builds must keep the
# unchanged text.
#
#   run_trap_loc_matrix.sh CLI RUNNER LANGDIR WORKDIR
#
# Per fixture (LANGDIR/runtime_trap_debugloc_*.ember):
#   // expect-trap: <substring>        every one must appear in the report
#   // expect-trap-not: <substring>    must NOT appear in the report
#   // expect-trap-callers: N          exactly N "ember:   called from" lines
#   // trap-loc-skip: <config> <why>   skip a config (printed)
#   // trap-loc-no-parity: <why>       skip the byte-identical parity check (a
#                                      pending trap is noticed at a backend-
#                                      specific budget check); expect-trap still applies
# Report = the lines matching "RUNTIME TRAP:" or "^ember:   called from ".
#
# Configs: cli, cli-full (ember_cli run --debug [--passes FULL]), interp,
# interp-full (math_matrix_runner --backend interp --debug), tw (the Win64
# tree-walker via math_matrix_runner --backend tw --debug; x86-64 hosts without an emulator), cli-release (no --debug: the
# trap line keeps its old shape "<detail> (<reason>)" and has no caller lines).
# Debug configs must exit 70 and print text IDENTICAL to the cli config.
# MATH_MATRIX_EMULATOR (e.g. "qemu-aarch64 -cpu cortex-a35") prefixes every run.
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
FILES=("$LANGDIR"/runtime_trap_debugloc_*.ember)
if [ ${#FILES[@]} -eq 0 ]; then
    echo "trap_loc_matrix: no fixtures found in $LANGDIR" >&2
    exit 1
fi

# Portable timeout (same shim as run_math_matrix.sh).
if command -v gtimeout >/dev/null 2>&1; then TIMEOUT_BIN=gtimeout
elif command -v timeout >/dev/null 2>&1; then TIMEOUT_BIN=timeout
else TIMEOUT_BIN=""; fi
if [ -n "${EMBER_MATRIX_TIMEOUT_SHIM:-}" ]; then TIMEOUT_BIN=""; fi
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
    local wd=$! rc start=$SECONDS
    wait "$pid"; rc=$?
    pkill -P "$wd" 2>/dev/null; kill "$wd" 2>/dev/null; wait "$wd" 2>/dev/null
    if { [ "$rc" -eq 143 ] || [ "$rc" -eq 137 ]; } && [ $((SECONDS - start)) -ge "$t" ]; then return 124; fi
    return "$rc"
}

CONFIGS="cli cli-full interp interp-full cli-release"
if [ -z "$EMU" ] && [ "$(uname -m)" = "x86_64" ]; then
    CONFIGS="cli cli-full interp interp-full tw cli-release"
fi

FAILS=0; CHECKS=0; NFIX=0
mismatch() { # file config message
    printf 'MISMATCH %s %s %s\n' "$1" "$2" "$3"
    FAILS=$((FAILS + 1))
}

for F in "${FILES[@]}"; do
    base=$(basename "$F")
    NFIX=$((NFIX + 1))
    SUBS=$(sed -n 's|^[[:space:]]*//[[:space:]]*expect-trap:[[:space:]]*||p' "$F" | tr -d '\r' | sed 's/[[:space:]]*$//')
    NCALL=$(sed -n 's|^[[:space:]]*//[[:space:]]*expect-trap-callers:[[:space:]]*\([0-9][0-9]*\).*|\1|p' "$F" | head -1)
    if [ -z "$SUBS" ] || [ -z "$NCALL" ]; then
        mismatch "$base" - "missing expect-trap / expect-trap-callers"; continue
    fi
    SKIPS=" "
    while IFS= read -r line; do
        line=$(printf '%s' "$line" | tr -d '\r')
        body=${line#*trap-loc-skip:}
        SKIPS="$SKIPS$(printf '%s' "$body" | awk '{print $1}') "
        echo "SKIP $base $body"
    done < <(grep -E '^[[:space:]]*//[[:space:]]*trap-loc-skip:' "$F")

    REF=""
    for cfg in $CONFIGS; do
        case "$SKIPS" in *" $cfg "*) continue ;; esac
        out="$WORKDIR/$base.$cfg.out"
        case "$cfg" in
            cli)          run_t 60 "$CLI" run "$F" --debug >"$out" 2>&1; rc=$? ;;
            cli-full)     run_t 60 "$CLI" run "$F" --debug --passes "$FULL" >"$out" 2>&1; rc=$? ;;
            interp)       run_t 60 "$RUNNER" --backend interp --debug --fn main "$F" >"$out" 2>&1; rc=$? ;;
            interp-full) run_t 60 "$RUNNER" --backend interp --debug --passes "$FULL" --fn main "$F" >"$out" 2>&1; rc=$? ;;
            tw)           run_t 60 "$RUNNER" --backend tw --debug --fn main "$F" >"$out" 2>&1; rc=$? ;;
            cli-release)  run_t 60 "$CLI" run "$F" >"$out" 2>&1; rc=$? ;;
        esac
        rep=$(grep -E 'RUNTIME TRAP:|^ember:   called from ' "$out" || true)
        CHECKS=$((CHECKS + 1))
        if [ "$cfg" = cli-release ]; then
            # Release keeps the old text: "<detail> (<reason>)", no location, no caller lines.
            if [ "$rc" -ne 70 ]; then mismatch "$base" "$cfg" "rc=$rc expected 70"; continue; fi
            if ! printf '%s\n' "$rep" | head -1 | grep -qE '^ember: RUNTIME TRAP: .* \([a-z ]+\)$'; then
                mismatch "$base" "$cfg" "release trap line has an unexpected shape: $(printf '%s' "$rep" | head -1)"
            fi
            if printf '%s\n' "$rep" | grep -q '^ember:   called from '; then
                mismatch "$base" "$cfg" "release output has caller lines"
            fi
            if printf '%s\n' "$rep" | head -1 | grep -qE '\.ember:[0-9]+'; then
                mismatch "$base" "$cfg" "release output carries a location"
            fi
            continue
        fi
        if [ "$rc" -ne 70 ]; then mismatch "$base" "$cfg" "rc=$rc expected 70"; continue; fi
        while IFS= read -r sub; do
            [ -n "$sub" ] || continue
            if ! printf '%s\n' "$rep" | grep -qF -- "$sub"; then
                mismatch "$base" "$cfg" "report lacks [$sub]"
            fi
        done <<< "$SUBS"
        while IFS= read -r nsub; do
            [ -n "$nsub" ] || continue
            if printf '%s\n' "$rep" | grep -qF -- "$nsub"; then
                mismatch "$base" "$cfg" "report contains forbidden [$nsub]"
            fi
        done < <(sed -n 's|^[[:space:]]*//[[:space:]]*expect-trap-not:[[:space:]]*||p' "$F" | tr -d '\r' | sed 's/[[:space:]]*$//')
        ncall=$(printf '%s\n' "$rep" | grep -c '^ember:   called from ' || true)
        if [ "$ncall" -ne "$NCALL" ]; then mismatch "$base" "$cfg" "called-from lines: $ncall, expected $NCALL"; fi
        # Backend parity: byte-identical to the first debug config (cli).
        if grep -qE '^[[:space:]]*//[[:space:]]*trap-loc-no-parity:' "$F"; then continue; fi
        if [ -z "$REF" ]; then REF="$rep"
        elif [ "$rep" != "$REF" ]; then
            mismatch "$base" "$cfg" "report differs from cli:
  cli: $(printf '%s' "$REF" | tr '\n' '|')
  $cfg: $(printf '%s' "$rep" | tr '\n' '|')"
        fi
    done
done

echo "trap_loc_matrix: $NFIX fixtures, $CHECKS checks, $FAILS mismatches"
[ "$FAILS" -eq 0 ]
