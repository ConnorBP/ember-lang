#!/usr/bin/env bash
# Differential runner: check the in-subset tests/lang/ allowlist through both
# the native compiler (`ember_cli`) and the bundled self-hosted preview
# (`ember_selfhost_preview.exe`).
#
# usage: bash self_hosted/correctness_tests/run_lang_allowlist.sh <ember_cli> <preview_exe> [emulator]
set -u

CLI="${1:?usage: run_lang_allowlist.sh <ember_cli> <preview_exe> [emulator]}"
PREVIEW="${2:?usage: run_lang_allowlist.sh <ember_cli> <preview_exe> [emulator]}"
EMULATOR="${3:-}"

cd "$(dirname "$0")/../.." || exit 2
[ -x "$CLI" ] || { echo "FATAL: ember_cli not found at $CLI"; exit 2; }
[ -x "$PREVIEW" ] || { echo "FATAL: preview executable not found at $PREVIEW"; exit 2; }

ALLOWLIST=self_hosted/correctness_tests/lang_allowlist.txt
RUN_TIMEOUT=60

# Portable `timeout SECONDS CMD...`.
if command -v gtimeout >/dev/null 2>&1; then
    run_limited() { gtimeout "$@"; }
elif command -v timeout >/dev/null 2>&1; then
    run_limited() { timeout "$@"; }
else
    run_limited() {
        local secs="$1"; shift
        ( "$@" ) <&0 & local pid=$!
        local ticks=0 limit=$((secs * 20))
        while kill -0 "$pid" 2>/dev/null; do
            [ "$ticks" -ge "$limit" ] && { kill -TERM "$pid" 2>/dev/null; wait "$pid" 2>/dev/null; return 124; }
            sleep 0.05; ticks=$((ticks+1))
        done
        wait "$pid" 2>/dev/null; return $?
    }
fi

EMU_CMD=()
if [ -n "$EMULATOR" ]; then
    # shellcheck disable=SC2206
    EMU_CMD=($EMULATOR)
fi

selfhost_preview() {
    printf '%s\n' "$1" | run_limited "$RUN_TIMEOUT" "${EMU_CMD[@]}" "$PREVIEW" 2>&1
}

pass=0; fail=0; pos_n=0; neg_n=0

while IFS= read -r line || [ -n "$line" ]; do
    line="${line%%#*}"
    line="$(printf '%s' "$line" | sed -e 's/^[[:space:]]*//' -e 's/[[:space:]]*$//')"
    [ -z "$line" ] && continue
    read -r kind name extra <<< "$line"
    t="tests/lang/$name"
    if [ ! -f "$t" ]; then
        echo "FAIL $name (missing file $t)"
        fail=$((fail+1))
        continue
    fi
    if [ "$kind" = "pos" ]; then
        pos_n=$((pos_n+1))
        exp=$(sed -n 's|^[[:space:]]*//[[:space:]]*expect:[[:space:]]*\(-\{0,1\}[0-9][0-9]*\)[[:space:]]*$|\1|p' "$t" | head -1)
        if [ -z "$exp" ]; then
            echo "FAIL $name (no // expect: line)"
            fail=$((fail+1))
            continue
        fi
        e8=$(( exp & 255 ))
        run_limited "$RUN_TIMEOUT" "$CLI" run "$t" --fn main >/dev/null 2>&1; n=$?
        out=$(selfhost_preview "$t"); s=$?
        if [ "$n" -eq "$e8" ] && [ "$s" -eq "$e8" ] && ! printf '%s\n' "$out" | grep -q 'compile failed with code'; then
            pass=$((pass+1))
        else
            echo "FAIL $name native=$n self=$s expect=$e8"
            printf '%s\n' "$out" | tail -3 | sed 's/^/  self: /'
            fail=$((fail+1))
        fi
    elif [ "$kind" = "neg" ]; then
        neg_n=$((neg_n+1))
        run_limited "$RUN_TIMEOUT" "$CLI" check "$t" >/dev/null 2>&1; n=$?
        out=$(selfhost_preview "$t"); s=$?
        if [ "$s" -eq 124 ]; then
            echo "FAIL $name (TIMEOUT)"
            fail=$((fail+1))
            continue
        fi
        code=$(printf '%s\n' "$out" | sed -n 's/.*self-host compile failed with code \(-[0-9][0-9]*\)[[:space:]]*$/\1/p' | tail -1)
        case "$code" in -3[0-9][0-9]) ;; *) code="";; esac
        if [ "$n" -ne 0 ] && [ -n "$code" ]; then
            pass=$((pass+1))
        else
            echo "FAIL $name native_rc=$n self_code=${code:-accepted (exit $s)}"
            printf '%s\n' "$out" | tail -3 | sed 's/^/  self: /'
            fail=$((fail+1))
        fi
    else
        echo "FAIL unknown allowlist kind '$kind' for $name"
        fail=$((fail+1))
    fi
done < "$ALLOWLIST"

echo "self-hosted tests/lang allowlist: $pass passed, $fail failed ($pos_n positive, $neg_n negative)"
if [ "$pos_n" -lt 100 ] || [ "$neg_n" -lt 5 ]; then
    echo "FAIL allowlist too small ($pos_n positive, $neg_n negative)"
    exit 1
fi
[ "$fail" -eq 0 ]
