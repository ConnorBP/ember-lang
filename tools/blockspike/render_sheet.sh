#!/bin/bash
# render_sheet.sh <variant> <outdir> : dumps the 8 fixed poses of one variant through the host console_run (JIT) and writes
# PPM (3x) files <outdir>/<variant>_P<n>.ppm -> PNG when pnmtopng is installed. Usage: bash render_sheet.sh bs_a80_d16_k9_s8 DIR
set -e
V=$1; OUT=$2; ROOT=$(cd "$(dirname "$0")/../.." && pwd)
RUN=${CONSOLE_RUN:-$ROOT/build_spike/console_run}
CART=$ROOT/console/spike/blocks/carts/$V.ember
K=1; [[ $V =~ _k([0-9]+) ]] && K=${BASH_REMATCH[1]}
S=1; [[ $V =~ _s([0-9]+) ]] && S=${BASH_REMATCH[1]}
L=0; [[ $V =~ ^bs_b ]] && L=26
POSES=${POSES:-"64 128 192 320 480 544 624 672"}   # path indices; override with POSES="640 752" for the pitch extremes
TAG=${TAG:-P}
T=""; for p in $POSES; do T="$T,$((L + (p / S + 1) * K))"; done; T=${T#,}
LAST=0; for p in $POSES; do t=$((L + (p / S + 1) * K)); [ $t -gt $LAST ] && LAST=$t; done
D=$(mktemp -d)
$RUN "$CART" --backend jit --ticks $LAST --dump "$T" --out "$D" --quiet > "$D/run.log" 2>&1 || { cat "$D/run.log"; exit 1; }
i=1
for p in $POSES; do
  t=$((L + (p / S + 1) * K))
  f=frame_$t.ppm
  mkdir -p "$OUT"
  pnmtopng "$D/$f" > "$OUT/${V#bs_}_$TAG$i.png"
  i=$((i + 1))
done
echo "$V: poses written to $OUT (tmp $D)"
