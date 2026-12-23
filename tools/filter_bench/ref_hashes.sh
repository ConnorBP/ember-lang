#!/usr/bin/env bash
# ref_hashes.sh - the bit-identity reference for a compiler change: output hashes of every filter at Quality 0 and 1,
# fixed and automated parameters, f32 and f64, 1 and 3 lanes (filter_bench), and the hash of filter_lab renders.
# Run before and after a change and diff the two outputs: they must be identical (per architecture).
#   ref_hashes.sh <filter_bench> <filter_lab> <scripts dir> [runner and its arguments, e.g. qemu-aarch64 -cpu cortex-a35 -L SYSROOT]
# Scratch lives in mktemp -d (kept; nothing is deleted).
set -eu
BENCH="$1"; LAB="$2"; DIR="$3"; shift 3
RUN=("$@")
T="$(mktemp -d)"
for f in howl cascade prism squelch; do
    s="$DIR/${f}_vst.ember"
    for q in 0 1; do
        for opt in "--scene 0 --lanes 1" "--scene 1 --lanes 1" "--scene 1 --lanes 3" "--scene 1 --lanes 1 --f64"; do
            # shellcheck disable=SC2086
            "${RUN[@]}" "$BENCH" --script "$s" --quality "$q" $opt --frames 20000 --no-baseline
        done
        # a fixed-length render with the lab's own signal and a sweeping cutoff (1 s, then 2 s of a different setting)
        "${RUN[@]}" "$LAB" render "$s" --out "$T/${f}_q$q.wav" --seconds 1 --param Quality=$q > /dev/null
        echo "render $f q=$q $(sha256sum "$T/${f}_q$q.wav" | cut -c1-32)"
        "${RUN[@]}" "$LAB" render "$s" --out "$T/${f}_q${q}_hard.wav" --seconds 1 --rate 44100 --param Quality=$q --param Drive=0.9 --param Resonance=0.8 --param Mode=1 > /dev/null
        echo "render $f q=$q hard 44.1k $(sha256sum "$T/${f}_q${q}_hard.wav" | cut -c1-32)"
    done
done
echo "scratch: $T" >&2
