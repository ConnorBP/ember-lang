#!/bin/bash
# make_device_lists.sh <outdir> [rawdir]   writes the files the device commands read (plan_BLOCK_GAME_SPIKE 7.5):
#   carts_r1.txt  cart ids of Round 1 (A and B; they run on the card's preview binary)
#   carts_r2.txt  every cart id (Round 2, the spike build; C needs it)
#   ticks.txt     "<id> <N>": two laps of the flythrough (loading ticks + 2 * 768 / STRIDE * SLICES)
#   expected.txt  "<id> <N> <fb_fnv>" after N ticks, from the host x64 JIT; expected144.txt the same after 144 ticks (the JIT-proof runs)
# The hashes are the host's: the aarch64 JIT under QEMU gave the same hash at each cart's first pose (parity table).
ROOT=$(cd "$(dirname "$0")/../.." && pwd); OUT=$1; mkdir -p "$OUT"
RUN=${CONSOLE_RUN:-$ROOT/build_spike/console_run}
: > "$OUT/carts_r1.txt"; : > "$OUT/carts_r2.txt"; : > "$OUT/ticks.txt"; : > "$OUT/expected.txt"; : > "$OUT/expected144.txt"
for f in "$ROOT"/console/spike/blocks/carts/bs_*.ember; do
  id=$(basename "$f" .ember)
  K=$(sed -n 's/^const SLICES: i64 = \(.*\);/\1/p' "$f"); S=$(sed -n 's/^const STRIDE: i64 = \(.*\);/\1/p' "$f")
  L=0; [[ $id =~ ^bs_b ]] && L=26
  N=$((L + 2 * (768 / S) * K))
  [[ $id =~ ^bs_c ]] || echo "$id" >> "$OUT/carts_r1.txt"
  echo "$id" >> "$OUT/carts_r2.txt"
  echo "$id $N" >> "$OUT/ticks.txt"
  h=$("$RUN" "$f" --backend jit --ticks $N --quiet 2>&1 | sed -n 's/.* fnv=\(.*\)/\1/p' | tail -1)
  echo "$id $N $h" >> "$OUT/expected.txt"
  h=$("$RUN" "$f" --backend jit --ticks 144 --quiet 2>&1 | sed -n 's/.* fnv=\(.*\)/\1/p' | tail -1)
  echo "$id 144 $h" >> "$OUT/expected144.txt"
done
