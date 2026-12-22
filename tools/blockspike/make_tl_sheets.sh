#!/bin/bash
# make_tl_sheets.sh <outdir>   SPIKE ONLY. The pictures of TEXTURES_AND_LIGHT.md: every panel is a real frame of console_run
# (with the light plane, as the screen shows it), 160x144 at 3x, nearest neighbour.
#   sheet.png     the shore, the cave mouth, the hillside: flat, textured, lit, combined; the console's palette, then the game's
#   shading.png   today's look, step 1, and step 2's light shown four ways (darker colours, screen dither, texel dither, light plane)
#   greys.png     how few greys the ramps can manage with
#   daynight.png  day, dusk, night; night by colours alone
#   textures.png  8x8 against 16x16, and three rules for where the texture ends
export PATH=/home/connor/emsdk/node/22.16.0_64bit/bin:$PATH
ROOT=$(cd "$(dirname "$0")/../.." && pwd); OUT=$1; mkdir -p "$OUT"; D=$(mktemp -d); N=0
A='TEX MIP FACE DIST LIGHT AO SMOOTH FOG SKY2 PLANE'; TODAY='TEX SPHERE FACE COVER FOG SKY2'; R='AO: 12, RANGE: 40,'
# panels <file prefix> <pal> <flags> <extra knobs> <view numbers 1..6>   -> $D/<prefix>_<view>.png
panels() {
  N=$((N+1)); local c=$D/c$N.ember o=$D/o$N; mkdir "$o"
  node -e "const m=require('$ROOT/tools/blockspike/make_tl_variants.cjs');let t=m.build('view',{pal:'$2',VIEWS:1,FLAGS:'$3'.split(' ').filter(Boolean).reduce((a,k)=>a|m.F[k],0),$4});
    for(const r of '${RAMP:-}'.split(',').filter(Boolean)){const [a,b]=r.split(':');t=t.replace(new RegExp('vt_ramp\\\\('+a+', \\\\d+\\\\)'),'vt_ramp('+a+', '+b+')');}
    require('fs').writeFileSync('$c',t)" || exit 1
  "$ROOT/build_spike/console_run" "$c" --backend jit --ticks 6 --dump "$5" --dump-lit --out "$o" --quiet > "$o/log" 2>&1 || { cat "$o/log"; exit 1; }
  for v in ${5//,/ }; do if [ -f "$o/lit_$v.ppm" ]; then pnmtopng "$o/lit_$v.ppm" > "$D/$1_$v.png" 2>/dev/null; else pnmtopng "$o/frame_$v.ppm" > "$D/$1_$v.png" 2>/dev/null; fi; done
}
MONT="-geometry +6+4 -background #181818 -fill white -font DejaVu-Sans -pointsize 20"
VN=(x "the shore" "the cave mouth" "the hillside" "the hut" "deep in the cave" "under the ledge")
# ---- sheet
args=()
for pal in fire own; do
  [ $pal = fire ] && pn="console palette" || pn="game palette"
  panels ${pal}flat $pal 'SKY2' '' 1,2,3; panels ${pal}tex $pal 'TEX MIP FOG SKY2' '' 1,2,3
  panels ${pal}lit $pal 'FACE DIST LIGHT AO SMOOTH FOG SKY2 PLANE' '' 1,2,3; panels ${pal}all $pal "$A" '' 1,2,3
  for v in 1 2 3; do args+=(-label "$pn: ${VN[$v]}, flat" $D/${pal}flat_$v.png -label "textured" $D/${pal}tex_$v.png -label "lit" $D/${pal}lit_$v.png -label "combined" $D/${pal}all_$v.png); done
done
montage "${args[@]}" -tile 4x $MONT "$OUT/sheet.png"
for f in "$D"/{fire,own}{flat,tex,lit,all}_[123].png; do cp "$f" "$OUT/view_$(basename "$f")"; done
# ---- the ways to show a shade, game palette
args=(); S='TEX MIP FACE DIST LIGHT AO SMOOTH FOG SKY2'
panels today own "$TODAY" '' 2,3,5,6; panels first own 'TEX MIP FACE COVER AO DIST FOG SKY2 PLANE' '' 2,3,5,6; panels ramp own "$S" "$R" 2,3,5,6; panels bayer own "$S BAYER" "$R" 2,3,5,6; panels texel own "$S TEXEL" "$R" 2,3,5,6; panels plane own "$S PLANE" '' 2,3,5,6
for p in "today:the block game's look today" "first:step 1, no light map" "ramp:light, darker colours" "bayer:light, screen dither" "texel:light, texel dither" "plane:step 2, light in the light plane"; do
  for v in 2 3 5 6; do args+=(-label "${p#*:}: ${VN[$v]}" "$D/${p%%:*}_$v.png"); done; done
montage "${args[@]}" -tile 4x $MONT "$OUT/shading.png"
# ---- greys
args=(); G='TEX MIP FACE DIST LIGHT AO SMOOTH FOG SKY2'
panels g7 own "$G" "$R" 2,5,6; RAMP=2:0,4:2 panels g6 own "$G" "$R" 2,5,6; RAMP=2:0,3:0,4:0 panels g5 own "$G" "$R" 2,5,6; panels gp own "$A" '' 2,5,6; panels gs plus "$A" '' 2,5,6
for p in "g7:ramps, all 7 greys" "g6:ramps, no NIGHT" "g5:ramps, no NIGHT or DUSK" "gp:light plane, palette as written" "gs:light plane, STEEL in NIGHT's slot"; do
  for v in 2 5 6; do args+=(-label "${p#*:}" "$D/${p%%:*}_$v.png"); done; done
montage "${args[@]}" -tile 3x $MONT "$OUT/greys.png"
# ---- day and night
args=(); panels day own "$A" '' 1,3,4,2; panels dusk own "$A LANTERN" 'TIME: 1,' 1,3,4,2; panels night own "$A LANTERN" 'TIME: 2,' 1,3,4,2; panels nopal own "$A LANTERN" 'TIME: 2, PALNIGHT: 0,' 1,3,4,2; panels palnight own "$A" 'TIME: 2, LVNIGHT: 0,' 1,3,4,2; panels fnight fire "$A LANTERN" 'TIME: 2,' 1,3,4,2
for p in "day:day" "dusk:dusk, light and tint, lantern" "night:night, light and tint, lantern" "nopal:night, light only, lantern" "palnight:night, colours only" "fnight:night, console palette, lantern"; do
  for v in 1 3 4 2; do args+=(-label "${p#*:}" "$D/${p%%:*}_$v.png"); done; done
montage "${args[@]}" -tile 4x $MONT "$OUT/daynight.png"
# ---- textures
args=(); Tx='FACE DIST LIGHT AO SMOOTH FOG SKY2 PLANE TEX'
panels t0 own "$Tx SPHERE" 'LOD: 4000,' 1,3,4,5; panels t1 own "$Tx SPHERE" '' 1,3,4,5; panels t2 own "$Tx" '' 1,3,4,5; panels t3 own "$Tx MIP" '' 1,3,4,5; panels t4 own "$Tx TEX16 MIP" '' 1,3,4,5
for p in "t0:8x8 at every distance" "t1:8x8 within 8 blocks (today's rule)" "t2:8x8 by apparent size" "t3:the same with a half-detail step" "t4:16x16 with the half-detail step"; do
  for v in 1 3 4 5; do args+=(-label "${p#*:}" "$D/${p%%:*}_$v.png"); done; done
montage "${args[@]}" -tile 4x $MONT "$OUT/textures.png"
echo "sheets in $OUT (scratch $D kept)"
