#!/bin/bash
# arm_counts.sh <outfile> <ticks> <cart.ember> ...   SPIKE ONLY. Instructions and cache misses a tick on aarch64, counted by QEMU.
# QEMU gives no times. These counts go through a line fitted on carts the ANS13 has really run (fit_arm.cjs) to estimate a
# device time before anybody has the device in hand. Needs a QEMU with plugins and its libcache.so ($PLUGIN).
# Cache model: Cortex-A35 as in the RK3326: 32 KB 4-way L1D, 32 KB 2-way L1I, 256 KB 8-way L2, 64-byte lines.
ROOT=$(cd "$(dirname "$0")/../.." && pwd); OUT=$1; N=$2; shift 2
PLUGIN=${PLUGIN:-/home/connor/Hypervisor-Phantom/Hypervisor-Phantom/src/qemu-9.2.3/build/contrib/plugins/libcache.so}
SR=$HOME/sysroots/debian-buster-arm64
one() {
  EMBER_CONSOLE_JIT=1 qemu-aarch64 -cpu cortex-a35 -L "$SR" -E LD_LIBRARY_PATH="$SR/usr/lib/aarch64-linux-gnu:$SR/lib/aarch64-linux-gnu" \
    -plugin "$PLUGIN,dcachesize=32768,dassoc=4,dblksize=64,icachesize=32768,iassoc=2,iblksize=64,l2=on,l2cachesize=262144,l2assoc=8,l2blksize=64,limit=1" \
    -d plugin "$ROOT/build_ans13_spike/console_run" "$1" --backend jit --ticks "$2" --quiet 2>&1 | awk '/^0 /{print $2, $3, $5, $6, $9}'
}
row() {   # cart: data accesses, L1D misses, instructions, L1I misses, L2 misses, each a tick
  local a b; a=$(one "$1" 0); b=$(one "$1" "$N")
  echo "$(basename "$1" .ember) $a $b" | awk -v n="$N" '{printf "%s %.0f %.0f %.0f %.0f %.0f\n", $1, ($7-$2)/n, ($8-$3)/n, ($9-$4)/n, ($10-$5)/n, ($11-$6)/n}'
}
export -f one row; export ROOT N PLUGIN SR
echo "cart data_acc l1d_miss insns l1i_miss l2_miss" > "$OUT"
printf '%s\n' "$@" | xargs -P "${JOBS:-4}" -I{} bash -c 'row {}' >> "$OUT"
