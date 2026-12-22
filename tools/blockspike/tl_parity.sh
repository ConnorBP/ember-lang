#!/bin/bash
# tl_parity.sh <device folder of make_tl_device.sh> <module.js> [cart ...]   SPIKE ONLY. The frames and light planes a web module draws at ticks 17, 110
# and 140 against the x64 JIT's (expected_tl.txt). Prints the lines compared, and any that differ.
export LC_ALL=C PATH=/home/connor/emsdk/node/22.16.0_64bit/bin:$PATH
ROOT=$(cd "$(dirname "$0")/../.." && pwd); DEV=$1; MOD=$2; shift 2; T=$(mktemp -d)
C=("$@"); [ ${#C[@]} -eq 0 ] && while read -r c _; do C+=("$c"); done < "$DEV/carts_tl.txt"
for c in "${C[@]}"; do
  node "$ROOT/tools/blockspike/node_bench.cjs" "$MOD" "$DEV/scripts/$c.ember" --ticks 140 --hash 17,110,140 --frames | sed "s/^/$c /"
  grep "^$c " "$DEV/expected_tl.txt" >> "$T/want"
done | sort > "$T/got"
sort -o "$T/want" "$T/want"
diff "$T/got" "$T/want" && echo "$(wc -l < "$T/got") lines equal, ${#C[@]} carts, $(basename "$MOD")"
