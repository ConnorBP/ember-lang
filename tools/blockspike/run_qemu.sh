#!/bin/bash
# run_qemu.sh <outdir> <console_run (aarch64)> [variant ...]   aarch64 JIT under QEMU: PARITY ONLY (never speed).
# Runs each variant up to its first pose tick (P1) with EMBER_CONSOLE_JIT=1 and prints "<id> P1=<tick> fnv=<hash> max_units=<n> rc=<rc>".
# Round 1 uses the preview console_run on the device (/home/connor/ember-lang-ans13listen/build_ans13/console_run; A and B carts);
# C needs the spike build (build_ans13_spike/console_run).
ROOT=$(cd "$(dirname "$0")/../.." && pwd); OUT=$1; BIN=$2; shift 2
mkdir -p "$OUT"
VARS=("$@"); if [ ${#VARS[@]} -eq 0 ]; then for f in "$ROOT"/console/spike/blocks/carts/bs_*.ember; do VARS+=("$(basename "$f" .ember)"); done; fi
for v in "${VARS[@]}"; do
  f=$ROOT/console/spike/blocks/carts/$v.ember; id=${v#bs_}
  K=$(sed -n 's/^const SLICES: i64 = \(.*\);/\1/p' "$f"); S=$(sed -n 's/^const STRIDE: i64 = \(.*\);/\1/p' "$f")
  L=0; [[ $id =~ ^b ]] && L=26
  P1=$((L + (64 / S + 1) * K))
  r=$(EMBER_CONSOLE_JIT=1 qemu-aarch64 -cpu cortex-a35 -L ~/sysroots/debian-buster-arm64 \
      -E LD_LIBRARY_PATH=$HOME/sysroots/debian-buster-arm64/usr/lib/aarch64-linux-gnu:$HOME/sysroots/debian-buster-arm64/lib/aarch64-linux-gnu \
      "$BIN" "$f" --ticks $P1 --dump $P1 --out "$OUT" --quiet 2>&1); rc=$?
  echo "$id P1=$P1 $(echo "$r" | sed -n 's/^dump t=[0-9]* fnv=\(.*\)/fnv=\1/p') $(echo "$r" | sed -n 's/.*max_units=\([0-9]*\).*/max_units=\1/p') rc=$rc"
done
