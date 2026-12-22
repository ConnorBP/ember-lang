#!/bin/bash
# make_renders.sh <outdir>   the renders of plan_BLOCK_GAME_SPIKE 7.7: every variant's 8 poses (3x PNG), a contact sheet per pose
# across the candidates, fast-turn strips for the half-frame (_k2) variants, edges off/on and the pitch extremes.
# Needs ImageMagick (montage, convert) and pnmtopng. Uses the host console_run (JIT): the parity tables show the device draws the same pixels.
set -e
ROOT=$(cd "$(dirname "$0")/../.." && pwd); OUT=$1; mkdir -p "$OUT"
for f in "$ROOT"/console/spike/blocks/carts/bs_*.ember; do v=$(basename "$f" .ember); bash "$ROOT/tools/blockspike/render_sheet.sh" "$v" "$OUT" > /dev/null || echo "no render for $v (it traps at the real budget)"; done
# contact sheet per pose: the candidates at their best 160-wide setting and 80-wide
PANELS="a80_d16_k24_s16 a160_d16_k144_s32 b80_d16_k5_s4 b160_d16_k9_s4 c80_d16_s4 c160_d16_s4"
for i in 1 2 3 4 5 6 7 8; do
  args=(); for p in $PANELS; do args+=(-label "${p%%_*}${p#*_}" "$OUT/${p}_P$i.png"); done
  montage "${args[@]}" -tile 3x2 -geometry +6+6 -background '#202020' -fill white -pointsize 14 "$OUT/sheet_P$i.png"
done
# pitch extremes (the shear clamp of B): path 640 (pitch -200) and 752 (pitch about +175)
for p in a80_d16_k24_s16 b80_d16_k5_s4 c160_d16_s4; do POSES="640 752" TAG=X bash "$ROOT/tools/blockspike/render_sheet.sh" "bs_$p" "$OUT" > /dev/null; done
montage -label A "$OUT/a80_d16_k24_s16_X1.png" -label B "$OUT/b80_d16_k5_s4_X1.png" -label C "$OUT/c160_d16_s4_X1.png" \
        -label A "$OUT/a80_d16_k24_s16_X2.png" -label B "$OUT/b80_d16_k5_s4_X2.png" -label C "$OUT/c160_d16_s4_X2.png" \
        -tile 3x2 -geometry +6+6 -background '#202020' -fill white -pointsize 14 "$OUT/sheet_pitch_extremes.png"
# edges off / on (C)
montage -label "edges off P1" "$OUT/c160_d24_s4_P1.png" -label "edges on P1" "$OUT/c160_d24_e_s4_P1.png" -label "edges off P3" "$OUT/c160_d24_s4_P3.png" -label "edges on P3" "$OUT/c160_d24_e_s4_P3.png" \
        -tile 2x2 -geometry +6+6 -background '#202020' -fill white -pointsize 14 "$OUT/sheet_edges.png"
# fast-turn strip (S2, 8 yaw units a frame) of the 30 fps half-frame cart: 8 consecutive completed frames
V=bs_c160_d16_k2_s4; T=""; for f in 32 33 34 35 36 37 38 39; do T="$T,$(( (f + 1) * 2 ))"; done; T=${T#,}
D=$(mktemp -d); "$ROOT/build_spike/console_run" "$ROOT/console/spike/blocks/carts/$V.ember" --backend jit --ticks 80 --dump "$T" --out "$D" --quiet > /dev/null
files=(); for t in ${T//,/ }; do pnmtopng "$D/frame_$t.ppm" > "$D/s_$t.png"; files+=("$D/s_$t.png"); done
montage "${files[@]}" -tile 4x2 -geometry +4+4 -background '#202020' "$OUT/strip_turn_c160_k2.png"
echo done
