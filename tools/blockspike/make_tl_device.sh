#!/bin/bash
# make_tl_device.sh <outdir>   SPIKE ONLY. Puts together the folder the main session copies to the ANS13: the aarch64 old-glibc
# binaries, the bt_* carts, the tick list, the frames the x64 JIT drew (expected_tl.txt) and the script. Build first:
#   cmake --build build_ans13_spike --target console_run ember_pocket_native
set -e
export LC_ALL=C PATH=/home/connor/emsdk/node/22.16.0_64bit/bin:$PATH
ROOT=$(cd "$(dirname "$0")/../.." && pwd); OUT=$1; mkdir -p "$OUT/scripts"; T=$(mktemp -d)
cp "$ROOT/build_ans13_spike/console_run" "$OUT/console_run_tl"; cp "$ROOT/build_ans13_spike/ember_pocket_native" "$OUT/ember_pocket_native_tl"
cp "$ROOT/tools/blockspike/blocktex_r3.sh" "$OUT/"
: > "$OUT/carts_tl.txt"; : > "$T/exp"
for c in $(node "$ROOT/tools/blockspike/make_tl_variants.cjs" --list); do
  case $c in check_light|scan_light|all_plus|bayer|texel) continue;; edit_*) n=120;; relight*) n=20;; *) n=384;; esac
  cp "$ROOT/console/spike/blocks/carts/bt_$c.ember" "$OUT/scripts/"
  case $c in look_*) continue;; esac
  echo "bt_$c $n" >> "$OUT/carts_tl.txt"
  "$ROOT/build_spike/console_run" "$OUT/scripts/bt_$c.ember" --backend jit --ticks 140 --dump 17,110,140 --out "$T" --quiet 2>/dev/null | grep -E '^dump|^display' | sed "s/^/bt_$c /" >> "$T/exp"
done
cp "$ROOT/console/spike/blocks/carts/bs_c160h_d16_s4.ember" "$OUT/scripts/"; echo "bs_c160h_d16_s4 384" >> "$OUT/carts_tl.txt"
"$ROOT/build_spike/console_run" "$OUT/scripts/bs_c160h_d16_s4.ember" --backend jit --ticks 140 --dump 17,110,140 --out "$T" --quiet 2>/dev/null | grep -E '^dump|^display' | sed "s/^/bs_c160h_d16_s4 /" >> "$T/exp"
sort "$T/exp" > "$OUT/expected_tl.txt"
(cd "$OUT" && md5sum console_run_tl ember_pocket_native_tl scripts/*.ember > md5.txt)
wc -l "$OUT/carts_tl.txt" "$OUT/expected_tl.txt"; ls -la "$OUT"
