#!/bin/bash
# run_host.sh <outdir> [variant ...]   (plan_BLOCK_GAME_SPIKE 7.2 to 7.4: the host and node measurements)
# For each variant (default: every cart in console/spike/blocks/carts) it runs
#   - the host x64 JIT (console_run --backend jit --units-out), three times, pinned with taskset -c 3: two laps of the flythrough
#   - the x64 interpreter and node wasm / wasm2js up to the first pose tick (P1), for the parity hashes and a time sample
#   - node wasm over two laps (warm lap, cold reload, measured lap) unless WASM_FULL=0
# and appends TSV rows to <outdir>/*.tsv. Needs build_spike/console_run (and web/console/ember_console*.js for node).
#   PATH=/home/connor/emsdk/node/22.16.0_64bit/bin:$PATH bash tools/blockspike/run_host.sh DIR
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd); OUT=$1; shift
RUN=${CONSOLE_RUN:-$ROOT/build_spike/console_run}
mkdir -p "$OUT"
VARS=("$@"); if [ ${#VARS[@]} -eq 0 ]; then for f in "$ROOT"/console/spike/blocks/carts/bs_*.ember; do VARS+=("$(basename "$f" .ember)"); done; fi
for v in "${VARS[@]}"; do
  f=$ROOT/console/spike/blocks/carts/$v.ember; id=${v#bs_}
  K=$(sed -n 's/^const SLICES: i64 = \(.*\);/\1/p' "$f"); S=$(sed -n 's/^const STRIDE: i64 = \(.*\);/\1/p' "$f")
  L=0; [[ $id =~ ^b ]] && L=26
  N=$((L + 2 * (768 / S) * K)); P1=$((L + (64 / S + 1) * K))
  echo "$id K=$K S=$S L=$L N=$N P1=$P1" >> "$OUT/variants.txt"
  for r in 1 2 3; do
    echo "load $(cut -d' ' -f1 /proc/loadavg)" > "$OUT/jit_${id}_r$r.log"
    taskset -c 3 "$RUN" "$f" --backend jit --ticks $N --units-out "$OUT/jit_${id}_r$r.tsv" --dump "$P1" --out "$OUT" --quiet >> "$OUT/jit_${id}_r$r.log" 2>&1
    echo "rc=$?" >> "$OUT/jit_${id}_r$r.log"
  done
  # interpreter proxy: up to P1
  taskset -c 3 "$RUN" "$f" --backend interp --ticks $P1 --units-out "$OUT/interp_${id}.tsv" --dump "$P1" --out "$OUT" --quiet > "$OUT/interp_${id}.log" 2>&1
  for mod in ember_console ember_console_js; do
    case $mod in ember_console) tag=wasm; n=$N;; *) tag=wasm2js; n=$P1;; esac
    [ "$tag" = wasm ] && [ "${WASM_FULL:-1}" = 0 ] && n=$P1
    node "$ROOT/tools/blockspike/node_bench.cjs" "${MODDIR:-$ROOT/web/console}/$mod.js" "$f" --ticks $((n - L)) --skip $L --hash $P1 --json $( [ "$tag" = wasm ] && echo --warm ) > "$OUT/${tag}_${id}.json" 2> "$OUT/${tag}_${id}.err"
  done
done
