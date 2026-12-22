#!/usr/bin/env bash
# count_insns.sh - aarch64 instructions per sample for filter_bench under qemu (the difference of two runs of different
# length, so compile time and start-up cancel). Needs qemu's libinsn.so plugin (tests/tcg/plugins in a qemu build tree).
#   count_insns.sh <aarch64 filter_bench> <scripts dir> [lanes=1] [filter ...]
# Environment: FB_ARGS (extra filter_bench arguments, e.g. "--opts passes,regalloc"), QEMU_INSN_PLUGIN, SYSROOT (default ~/sysroots/debian-buster-arm64).
set -eu
BIN="$1"; DIR="$2"; LANES="${3:-1}"; shift 3 || true
PLUGIN="${QEMU_INSN_PLUGIN:-$HOME/Hypervisor-Phantom/Hypervisor-Phantom/src/qemu-9.2.3/build/tests/tcg/plugins/libinsn.so}"
SYSROOT="${SYSROOT:-$HOME/sysroots/debian-buster-arm64}"
FILTERS="${*:-howl cascade prism squelch}"
count() {  # script quality frames
    qemu-aarch64 -cpu cortex-a35 -L "$SYSROOT" -plugin "$PLUGIN" -d plugin "$BIN" --script "$1" --quality "$2" --lanes "$LANES" \
        --frames "$3" --no-baseline ${FB_ARGS:-} 2>&1 | sed -n 's/^total insns: //p'
}
for f in $FILTERS; do
    for q in 0 1; do
        s="$DIR/${f}_vst.ember"
        a=$(count "$s" "$q" 512); b=$(count "$s" "$q" 16896)
        h=$(qemu-aarch64 -cpu cortex-a35 -L "$SYSROOT" "$BIN" --script "$s" --quality "$q" --lanes "$LANES" --frames 16896 --no-baseline ${FB_ARGS:-} 2>&1 | sed -n 's/.*hash //p')
        echo "$f q=$q lanes=$LANES insn/sample $(( (b - a) / 16384 / LANES )) per lane  hash $h"
    done
done
