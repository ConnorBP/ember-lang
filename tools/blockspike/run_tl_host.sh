#!/bin/bash
# run_tl_host.sh <outdir> <rounds> [cart ...]   SPIKE ONLY. Times the bt_* carts on the x64 JIT and under node (wasm).
# The carts take turns inside every round, so a busy moment of the host hits all of them alike; each tick is timed in every
# round and tl_summary.cjs keeps its fastest time, because the slower ones are other programs' work. Pinned to one core.
#   FROM=n goes on from round n.  MODULE=path/to/ember_console.js   CORE=3   JIT=1 WASM=1 (0 skips one)
ROOT=$(cd "$(dirname "$0")/../.." && pwd); OUT=$1; R=$2; shift 2
mkdir -p "$OUT"; CORE=${CORE:-3}; MODULE=${MODULE:-$ROOT/web/console/ember_console.js}
C=("$@"); [ ${#C[@]} -eq 0 ] && for f in "$ROOT"/console/spike/blocks/carts/bt_*.ember; do C+=("$(basename "$f" .ember)"); done
for r in $(seq "${FROM:-1}" "$R"); do
  echo "round $r load $(cut -d' ' -f1 /proc/loadavg)" >> "$OUT/load.txt"
  for c in "${C[@]}"; do
    f=$ROOT/console/spike/blocks/carts/$c.ember
    [ "${JIT:-1}" = 1 ] && taskset -c "$CORE" "$ROOT/build_spike/console_run" "$f" --backend jit --ticks 384 --units-out "$OUT/jit_${c}_$r.tsv" --quiet >> "$OUT/jit_$c.log" 2>&1
    [ "${WASM:-1}" = 1 ] && taskset -c "$CORE" node "$ROOT/tools/blockspike/node_bench.cjs" "$MODULE" "$f" --ticks 384 --warm --ms-out "$OUT/wasm_${c}_$r.tsv" --hash 17,384 --json >> "$OUT/wasm_$c.log" 2>&1
  done
done
