#!/usr/bin/env bash
# release_identity_dump.sh: dump the emitted code of every tests/lang fixture
# (via EMBER_CODE_DUMP) plus --emit-em files, for tools/release_identity_compare.py.
#
#   release_identity_dump.sh --cli CLI --runner RUNNER --lang LANGDIR --out OUT
#                            [--emu "qemu-aarch64 -cpu cortex-a35"] [--arch x64|arm64] [--debug]
#
# OUT must be an empty directory; nothing is ever deleted.
set -u
CLI=""; RUNNER=""; LANG_DIR=""; OUT=""; EMU=""; ARCH=x64; DEBUG=0
while [ $# -gt 0 ]; do
    case "$1" in
        --cli) CLI="$2"; shift 2 ;;
        --runner) RUNNER="$2"; shift 2 ;;
        --lang) LANG_DIR="$2"; shift 2 ;;
        --out) OUT="$2"; shift 2 ;;
        --emu) EMU="$2"; shift 2 ;;
        --arch) ARCH="$2"; shift 2 ;;
        --debug) DEBUG=1; shift ;;
        *) echo "unknown arg $1" >&2; exit 2 ;;
    esac
done
[ -n "$CLI" ] && [ -n "$LANG_DIR" ] && [ -n "$OUT" ] || { echo "usage: see header" >&2; exit 2; }
mkdir -p "$OUT" || exit 2
if [ -n "$(ls -A "$OUT" 2>/dev/null)" ]; then echo "OUT must be empty: $OUT" >&2; exit 2; fi
FULL="ssa,constprop,forward,copyprop,instcombine,dce,licm,dse,bounds-elim,simplifycfg,gvn,sccp,lsr,unroll,spill_elim,peephole,tco"
T=60; [ -n "$EMU" ] && T=300
echo "$ARCH" > "$OUT/arch"

flags_for() { # file -> FLAGS array
    FLAGS=()
    local tok
    for tok in $(sed -n 's|^[[:space:]]*//[[:space:]]*flags:||p' "$1" | tr -d '\r'); do
        case "$tok" in
            --ffi|--allow-io) FLAGS+=(--ffi) ;;
            --gc-env) FLAGS+=(--gc-env) ;;
            --strict-globals) FLAGS+=(--strict-globals) ;;
            --mem-limit=*) FLAGS+=(--mem-limit "${tok#--mem-limit=}") ;;
            --debug) ;;
        esac
    done
    [ "$DEBUG" = 1 ] && FLAGS+=(--debug)
}

shopt -s nullglob
for f in "$LANG_DIR"/*.ember; do
    b=$(basename "$f" .ember)
    flags_for "$f"
    for cfg in none full; do
        PA=(); [ "$cfg" = full ] && PA=(--passes "$FULL")
        mkdir -p "$OUT/cli/$cfg" "$OUT/em/$cfg"
        EMBER_CODE_DUMP="$OUT/cli/$cfg/$b/" timeout "$T" $EMU "$CLI" run "$f" "${FLAGS[@]}" "${PA[@]}" </dev/null >/dev/null 2>&1
        echo $? > "$OUT/cli/$cfg/$b.rc"
        timeout "$T" $EMU "$CLI" run "$f" "${FLAGS[@]}" "${PA[@]}" --emit-em "$OUT/em/$cfg/$b.em" </dev/null >/dev/null 2>&1
    done
    if [ -z "$EMU" ] && [ "$(uname -m)" = x86_64 ] && [ -n "$RUNNER" ]; then
        RF=(); [ "$DEBUG" = 1 ] && RF=(--debug)
        mkdir -p "$OUT/tw" "$OUT/a64/none" "$OUT/a64/full"
        EMBER_CODE_DUMP="$OUT/tw/$b/" timeout "$T" "$RUNNER" --backend tw "${RF[@]}" --fn main "$f" </dev/null >/dev/null 2>&1
        echo $? > "$OUT/tw/$b.rc"
        EMBER_CODE_DUMP="$OUT/a64/none/$b/" timeout "$T" "$RUNNER" --backend a64-emit "${RF[@]}" --fn main "$f" </dev/null >/dev/null 2>&1
        echo $? > "$OUT/a64/none/$b.rc"
        EMBER_CODE_DUMP="$OUT/a64/full/$b/" timeout "$T" "$RUNNER" --backend a64-emit "${RF[@]}" --passes "$FULL" --fn main "$f" </dev/null >/dev/null 2>&1
        echo $? > "$OUT/a64/full/$b.rc"
    fi
done
echo "dumped to $OUT"
