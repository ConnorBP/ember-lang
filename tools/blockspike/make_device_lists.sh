#!/bin/bash
# make_device_lists.sh <outdir> [rawdir]   writes the files the device commands read (plan_BLOCK_GAME_SPIKE 7.5):
#   carts_r1.txt  cart ids of Round 1 (A and B; they run on the card's preview binary)
#   carts_r2.txt  every cart id (Round 2, the spike build; C needs it)
#   ticks.txt     "<id> <N>": two laps of the flythrough (loading ticks + 2 * 768 / STRIDE * SLICES)
#   expected.txt  "<id> <N> <fb_fnv> <max_units> <avg_units>" after N ticks, from the host x64 JIT; expected144.txt the same after 144 ticks
#                 (the JIT-proof runs); expectedP1.txt the same at the cart's first pose tick P1 (loading ticks + (64/STRIDE + 1) * SLICES).
#                 The C carts' lap ends on an all-sky frame (every row of expected.txt for C is the same hash), so for C only expected144.txt
#                 and expectedP1.txt prove that the renderer drew something; the units columns prove that the native charged for it.
# The hashes are the host's: the aarch64 JIT under QEMU gave the same hash at each cart's first pose (parity table).
ROOT=$(cd "$(dirname "$0")/../.." && pwd); OUT=$1; mkdir -p "$OUT"
RUN=${CONSOLE_RUN:-$ROOT/build_spike/console_run}
: > "$OUT/carts_r1.txt"; : > "$OUT/carts_r2.txt"; : > "$OUT/ticks.txt"; : > "$OUT/expected.txt"; : > "$OUT/expected144.txt"; : > "$OUT/expectedP1.txt"
run_fields() {  # run_fields <cart> <ticks>  ->  "<fnv> <max_units> <avg_units>"
  "$RUN" "$1" --backend jit --ticks "$2" --quiet 2>&1 | sed -n 's/^ticks=.* max_units=\([0-9]*\) avg_units=\([0-9]*\) .* fnv=\(.*\)/\3 \1 \2/p' | tail -1
}
for f in "$ROOT"/console/spike/blocks/carts/bs_*.ember; do
  id=$(basename "$f" .ember)
  K=$(sed -n 's/^const SLICES: i64 = \(.*\);/\1/p' "$f"); S=$(sed -n 's/^const STRIDE: i64 = \(.*\);/\1/p' "$f")
  L=0; [[ $id =~ ^bs_b ]] && L=26
  N=$((L + 2 * (768 / S) * K))
  [[ $id =~ ^bs_c ]] || echo "$id" >> "$OUT/carts_r1.txt"
  echo "$id" >> "$OUT/carts_r2.txt"
  echo "$id $N" >> "$OUT/ticks.txt"
  P1=$((L + (64 / S + 1) * K))
  echo "$id $N $(run_fields "$f" $N)" >> "$OUT/expected.txt"
  echo "$id 144 $(run_fields "$f" 144)" >> "$OUT/expected144.txt"
  echo "$id $P1 $(run_fields "$f" $P1)" >> "$OUT/expectedP1.txt"
done
