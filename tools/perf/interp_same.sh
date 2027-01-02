#!/usr/bin/env bash
# interp_same.sh - do two builds of the interpreter play every cart alike, tick by tick?
#
#   tools/perf/interp_same.sh [-n TICKS] [-i INPUTFILE] OLD_CONSOLE_RUN NEW_CONSOLE_RUN [CART.ember ...]
#
# Every cart (default: all bundled and market carts) is played on both with --backend interp and the scripted input (default
# tools/perf/input.txt, 900 ticks). Compared are the traces (console_run --trace: the units, the picture and the sound of every tick) and the
# rest of the output (loading, traps, the units of @entry). Printed is the mean time of a tick on both; for that the machine should be quiet.
# Exit status: 0 only if every cart is the same on both and ran.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"; ROOT="$(cd "$HERE/../.." && pwd)"
TICKS=900; INFILE="$HERE/input.txt"
while getopts "n:i:" o; do case "$o" in n) TICKS="$OPTARG" ;; i) INFILE="$OPTARG" ;; *) exit 2 ;; esac; done
shift $((OPTIND - 1))
[ $# -ge 2 ] || { echo "usage: $0 [-n TICKS] [-i INPUTFILE] OLD_CONSOLE_RUN NEW_CONSOLE_RUN [CART.ember ...]" >&2; exit 2; }
A="$1"; B="$2"; shift 2
[ $# -gt 0 ] || set -- "$ROOT"/console/carts/*.ember "$ROOT"/market/carts/*/cart.ember
tmp="$(mktemp -d)"; bad=0
printf "%-18s %-10s %9s %9s %7s  %s\n" cart result old_ms new_ms faster "last line"
for c in "$@"; do
  n="$(basename "$c" .ember)"; [ "$n" = cart ] && n="$(basename "$(dirname "$c")")"
  for s in a b; do
    [ $s = a ] && bin="$A" || bin="$B"
    : > "$tmp/$s.trace"
    "$bin" "$c" --ticks "$TICKS" --input "$(cat "$INFILE")" --backend interp --quiet --timing --trace "$tmp/$s.trace" > "$tmp/$s.all" 2>&1
    grep -v '^TIMING' "$tmp/$s.all" > "$tmp/$s.out"
  done
  ma="$(sed -n 's/^TIMING .*mean_ms=\([0-9.]*\).*/\1/p' "$tmp/a.all")"; mb="$(sed -n 's/^TIMING .*mean_ms=\([0-9.]*\).*/\1/p' "$tmp/b.all")"
  if [ ! -s "$tmp/a.trace" ]; then r=NOT-RUN; bad=1
  elif cmp -s "$tmp/a.trace" "$tmp/b.trace" && cmp -s "$tmp/a.out" "$tmp/b.out"; then r=same
  else r=DIFFERENT; bad=1; fi
  printf "%-18s %-10s %9s %9s %7s  %s\n" "$n" "$r" "${ma:--}" "${mb:--}" "$(awk -v a="${ma:-0}" -v b="${mb:-0}" 'BEGIN { if (b > 0) printf "%.2fx", a / b; else print "-" }')" "$(grep '^ticks=' "$tmp/b.out")"
  [ $r = DIFFERENT ] && diff "$tmp/a.trace" "$tmp/b.trace" | head -n 4
done
rm -f "$tmp/a.trace" "$tmp/b.trace" "$tmp/a.all" "$tmp/b.all" "$tmp/a.out" "$tmp/b.out"; rmdir "$tmp"
exit $bad
