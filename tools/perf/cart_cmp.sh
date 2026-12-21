#!/usr/bin/env bash
# cart_cmp.sh - run every cart on both console backends and compare them (plan_CONSOLE_JIT.md gates 0 and 2).
#
#   tools/perf/cart_cmp.sh [-r "RUNNER..."] [-n TICKS] [-a ARCH] [-l ALLOWLIST] [-i INPUTFILE] CONSOLE_RUN [CARTDIR]
#
#   RUNNER     command prefix for the binary, e.g. "qemu-aarch64 -cpu cortex-a35 -L /path/to/sysroot"
#   TICKS      ticks per run (default 1800)
#   ARCH       x86_64 or aarch64, for the allowlist (default: uname -m; pass aarch64 when RUNNER is QEMU)
#   ALLOWLIST  default tools/perf/jit_fallback_allowlist.txt (one "<arch> <cart>" per line, # comments)
#   INPUTFILE  the scripted input (default tools/perf/input.txt, the plan's 1,800-tick input)
#   CARTDIR    default console/carts
#
# Per cart: the interpreter run (--backend interp) and the JIT run (--backend jit, exit 3 when the cart fell back
# to the interpreter). MATCH = the same summary line (ticks, max and mean units, audio record count, save slot 0,
# framebuffer hash) and the same trap lines. Exit status: 0 only if every cart is MATCH or an allowlisted
# FALLBACK; 1 on any DIFF, any FALLBACK that is not allowlisted or any ERROR.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
RUNNER=""; TICKS=1800; ARCH=""; ALLOW="$HERE/jit_fallback_allowlist.txt"; INFILE="$HERE/input.txt"
while getopts "r:n:a:l:i:" o; do
  case "$o" in
    r) RUNNER="$OPTARG" ;; n) TICKS="$OPTARG" ;; a) ARCH="$OPTARG" ;; l) ALLOW="$OPTARG" ;; i) INFILE="$OPTARG" ;;
    *) echo "usage: $0 [-r RUNNER] [-n TICKS] [-a ARCH] [-l ALLOWLIST] [-i INPUT] CONSOLE_RUN [CARTDIR]" >&2; exit 2 ;;
  esac
done
shift $((OPTIND - 1))
BIN="${1:-}"; CARTS="${2:-$HERE/../../console/carts}"
if [ -z "$BIN" ]; then echo "usage: $0 [-r RUNNER] [-n TICKS] [-a ARCH] [-l ALLOWLIST] [-i INPUT] CONSOLE_RUN [CARTDIR]" >&2; exit 2; fi
[ -n "$ARCH" ] || ARCH="$(uname -m)"
case "$ARCH" in arm64) ARCH=aarch64 ;; amd64) ARCH=x86_64 ;; esac
IN="$(cat "$INFILE")"

allowed() {   # allowed CART: is "<arch> <cart>" in the allowlist?
  [ -f "$ALLOW" ] || return 1
  grep -v '^[[:space:]]*#' "$ALLOW" | awk -v a="$ARCH" -v c="$1" '$1 == a && $2 == c { f = 1 } END { exit !f }'
}

bad=0
printf "%-14s %-12s %10s %10s %7s | %s\n" cart status interp_ms jit_ms speedup summary
for c in "$CARTS"/*.ember; do
  n="$(basename "$c" .ember)"
  # shellcheck disable=SC2086
  ia="$($RUNNER "$BIN" "$c" --ticks "$TICKS" --input "$IN" --backend interp --timing 2>&1)"; irc=$?
  # shellcheck disable=SC2086
  ja="$($RUNNER "$BIN" "$c" --ticks "$TICKS" --input "$IN" --backend jit --timing 2>&1)"; jrc=$?
  isum="$(printf '%s\n' "$ia" | grep -E '^(ticks=|TRAP)' | tr '\n' ' ' | sed 's/ *$//')"
  jsum="$(printf '%s\n' "$ja" | grep -E '^(ticks=|TRAP)' | tr '\n' ' ' | sed 's/ *$//')"
  ims="$(printf '%s\n' "$ia" | sed -n 's/^TIMING .*mean_ms=\([0-9.]*\).*/\1/p')"
  jms="$(printf '%s\n' "$ja" | sed -n 's/^TIMING .*mean_ms=\([0-9.]*\).*/\1/p')"
  sp="-"
  if [ -n "$ims" ] && [ -n "$jms" ]; then sp="$(awk -v a="$ims" -v b="$jms" 'BEGIN { if (b > 0) printf "%.0fx", a / b; else print "-" }')"; fi
  if [ "$jrc" = 3 ]; then
    why="$(printf '%s\n' "$ja" | sed -n 's/^backend: interpreter (\(.*\))$/\1/p' | head -1)"
    if allowed "$n"; then st="FALLBACK(ok)"; else st="FALLBACK"; bad=1; fi
    printf "%-14s %-12s %10s %10s %7s | %s\n" "$n" "$st" "${ims:--}" "-" "-" "$why"
  elif { [ "$irc" != 0 ] && [ "$irc" != 70 ]; } || { [ "$jrc" != 0 ] && [ "$jrc" != 70 ]; }; then
    printf "%-14s %-12s %10s %10s %7s | interp rc=%s jit rc=%s\n" "$n" ERROR "${ims:--}" "${jms:--}" "$sp" "$irc" "$jrc"
    bad=1
  elif [ "$isum" = "$jsum" ] && [ -n "$isum" ] && [ "$irc" = "$jrc" ]; then
    printf "%-14s %-12s %10s %10s %7s | %s\n" "$n" MATCH "${ims:--}" "${jms:--}" "$sp" "$isum"
  else
    printf "%-14s %-12s %10s %10s %7s | interp: %s\n%*s jit:    %s\n" "$n" DIFF "${ims:--}" "${jms:--}" "$sp" "$isum" 53 "" "$jsum"
    bad=1
  fi
done
if [ "$bad" = 0 ]; then echo "cart_cmp: OK (arch $ARCH, $TICKS ticks)"; else echo "cart_cmp: FAILED (arch $ARCH, $TICKS ticks)" >&2; fi
exit "$bad"
