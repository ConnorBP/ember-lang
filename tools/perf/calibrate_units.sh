#!/usr/bin/env bash
# calibrate_units.sh - what does one budget unit cost on THIS machine, and what tick budget does that allow?
#
#   tools/perf/calibrate_units.sh [-n TICKS] [-c CARTDIR] [-i INPUTFILE] [-b CURRENT_BUDGET] [-r "RUNNER..."] CONSOLE_RUN
#
#   CONSOLE_RUN  the console_run binary built for this machine (on the handheld: copy it over with the carts)
#   TICKS        ticks per cart (default 600)
#   CARTDIR      the bundled carts (default: console/carts next to this script's repo, else ./carts)
#   INPUTFILE    scripted input (default input.txt beside this script)
#   CURRENT      the budget to compare with (default: kDefaultTickBudget read from console/core/ember_console.hpp, else 2000000)
#   RUNNER       command prefix for the binary (e.g. "qemu-aarch64 -cpu cortex-a35 -L SYSROOT"; timings under emulation mean nothing)
#
# Runs a fixed set of carts with `console_run --backend jit --timing` and prints, for each, the units a tick uses and the
# nanoseconds one unit costs (mean tick time / mean units). The reference is calib/raycast.ember, a ray marcher written in
# Ember: script work, not drawing natives, so it is the rate of ordinary cart code. Games that draw mostly through natives
# cost more per unit, because a native charges pixels >> 4, far less than its real cost (TODO.md lists the worst).
#
# The suggestion is the formula of console/core/ember_console.hpp:
#   game time = frame - showing the picture - drawing it - a reserve for sound, the system and slow moments
#             = 16.7 - 2.6 - 0.4 - 2.7 = 11.0 ms        (the ANS13, 172 s of real play, 2026-12-22)
#   budget    = game time / ns per unit of the reference, rounded down to 50,000
# The 2.6, 0.4 and 2.7 are for the ANS13; override them with FRAME_MS, SHOW_MS, DRAW_MS and RESERVE_MS in the environment.
# RUN THIS AGAIN on the handheld when the JIT gets faster (float registers, better code): a faster unit lets the limit
# rise further. Only a run on the handheld itself counts for the handheld; on a PC the suggestion is only a ceiling.
#
# Written for bash with BusyBox tools (sed, awk, cut, printf): no gawk-only features, no mktemp -d needed.
set -u
HERE="$(cd "$(dirname "$0")" && pwd)"
TICKS=600; CARTS=""; INFILE="$HERE/input.txt"; CURRENT=""; RUNNER=""
while getopts "n:c:i:b:r:" o; do
  case "$o" in
    n) TICKS="$OPTARG" ;; c) CARTS="$OPTARG" ;; i) INFILE="$OPTARG" ;; b) CURRENT="$OPTARG" ;; r) RUNNER="$OPTARG" ;;
    *) echo "usage: $0 [-n TICKS] [-c CARTDIR] [-i INPUT] [-b CURRENT_BUDGET] [-r RUNNER] CONSOLE_RUN" >&2; exit 2 ;;
  esac
done
shift $((OPTIND - 1))
BIN="${1:-}"
if [ -z "$BIN" ] || [ ! -x "$BIN" ]; then echo "usage: $0 [-n TICKS] [-c CARTDIR] [-i INPUT] [-b CURRENT_BUDGET] [-r RUNNER] CONSOLE_RUN" >&2; exit 2; fi
if [ -z "$CARTS" ]; then
  if [ -d "$HERE/../../console/carts" ]; then CARTS="$HERE/../../console/carts"; else CARTS="$HERE/carts"; fi
fi
if [ -z "$CURRENT" ]; then
  CURRENT="$(sed -n 's/^constexpr int64_t kDefaultTickBudget = \([0-9]*\);.*/\1/p' "$HERE/../../console/core/ember_console.hpp" 2>/dev/null | head -1)"
  [ -n "$CURRENT" ] || CURRENT=2000000
fi
IN="$(cat "$INFILE" 2>/dev/null || echo std)"
FRAME_MS="${FRAME_MS:-16.7}"; SHOW_MS="${SHOW_MS:-2.6}"; DRAW_MS="${DRAW_MS:-0.4}"; RESERVE_MS="${RESERVE_MS:-2.7}"

# the fixed set: the reference first, then the bundled carts the 2026-12-22 measurements used
REF="$HERE/calib/raycast.ember"
SET="last_ember ridge_run mosskeep iron_crater cinder_run blaze_maze steamworks romis_castle"

echo "calibrate_units: $(uname -m), $(uname -sr), $TICKS ticks per cart, console_run --backend jit --timing"
printf "%-14s %10s %10s %10s %10s  %s\n" cart mean_ms avg_units max_units ns/unit note
REF_NS=""
measure() {   # measure LABEL FILE
  local label="$1" file="$2" out rc ms au mu ns note=""
  # shellcheck disable=SC2086
  out="$($RUNNER "$BIN" "$file" --ticks "$TICKS" --input "$IN" --backend jit --timing 2>&1)"; rc=$?
  if [ "$rc" = 3 ]; then printf "%-14s %10s %10s %10s %10s  %s\n" "$label" - - - - "fell back to the interpreter: not measured"; return; fi
  ms="$(printf '%s\n' "$out" | sed -n 's/^TIMING .*mean_ms=\([0-9.]*\).*/\1/p' | head -1)"
  au="$(printf '%s\n' "$out" | sed -n 's/^ticks=.* avg_units=\([0-9]*\).*/\1/p' | head -1)"
  mu="$(printf '%s\n' "$out" | sed -n 's/^ticks=.* max_units=\([0-9]*\).*/\1/p' | head -1)"
  if [ -z "$ms" ] || [ -z "$au" ] || [ "$au" = 0 ]; then printf "%-14s %10s %10s %10s %10s  %s\n" "$label" - - - - "no result (rc=$rc)"; return; fi
  [ "$rc" = 70 ] && note="trapped"
  ns="$(awk -v ms="$ms" -v u="$au" 'BEGIN { printf "%.2f", ms * 1000000 / u }')"
  printf "%-14s %10s %10s %10s %10s  %s\n" "$label" "$ms" "$au" "$mu" "$ns" "$note"
  [ "$label" = raycast ] && [ -z "$note" ] && REF_NS="$ns"
}
if [ -f "$REF" ]; then measure raycast "$REF"; else echo "calibrate_units: $REF is missing"; fi
for c in $SET; do
  if [ -f "$CARTS/$c.ember" ]; then measure "$c" "$CARTS/$c.ember"
  else printf "%-14s %10s %10s %10s %10s  %s\n" "$c" - - - - "missing: not in $CARTS"; fi
done

echo
if [ -z "$REF_NS" ]; then echo "no reference rate (raycast did not run): no suggestion"; exit 1; fi
awk -v ns="$REF_NS" -v fr="$FRAME_MS" -v sh="$SHOW_MS" -v dr="$DRAW_MS" -v rs="$RESERVE_MS" -v cur="$CURRENT" 'BEGIN {
  game = fr - sh - dr - rs
  raw = game * 1000000 / ns
  sug = int(raw / 50000) * 50000
  printf "reference rate  : %s ns per unit (calib/raycast.ember)\n", ns
  printf "game time       : %.1f ms = %.1f frame - %.1f showing - %.1f drawing - %.1f reserve\n", game, fr, sh, dr, rs
  printf "suggested budget: %d units (%.1f ms / %s ns, rounded down to 50,000)\n", sug, game, ns
  printf "current budget  : %d units\n", cur
  if (sug > cur) printf "-> this machine could take a higher limit (%d). Only a run on the handheld decides it.\n", sug
  else if (sug < cur) printf "-> the current limit is above what this machine fits in a frame: a cart at the limit would drop frames here.\n"
  else printf "-> the current limit matches.\n"
}'
