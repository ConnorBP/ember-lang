#!/bin/bash
# run_tl_shimmer.sh   SPIKE ONLY. How much each texture rule flickers while walking forward for a second from four views (shimmer.cpp).
export PATH=/home/connor/emsdk/node/22.16.0_64bit/bin:$PATH
ROOT=$(cd "$(dirname "$0")/../.." && pwd); D=$(mktemp -d); B=$ROOT/build_spike
g++ -O2 -std=c++17 -I"$ROOT/console/core" "$ROOT/tools/blockspike/shimmer.cpp" "$B/CMakeFiles/console_run.dir/console/core/console_abi.cpp.o" \
  "$B"/libember_console_core.a "$B"/libember_console_carts.a "$B"/libember_ext_math.a "$B"/libember.a "$B"/libember_frontend.a "$B"/libember.a \
  "$B"/libember_frontend.a "$B"/libember_ed25519.a -o "$D/shimmer" || exit 1
node -e "
const m=require('$ROOT/tools/blockspike/make_tl_variants.cjs'),fs=require('fs');
const L='FACE LIGHT FOG SKY2 PLANE',T={'0 no texture':[''],'1 8x8 everywhere':['TEX SPHERE','LOD',4000],'2 8x8 within 8 blocks':['TEX SPHERE'],'3 8x8 by apparent size':['TEX'],'4 the same + half detail':['TEX MIP'],'5 16x16 everywhere':['TEX TEX16 SPHERE','LOD',4000],'6 16x16 by size + half detail':['TEX TEX16 MIP'],'7 16x16, half the range':['TEX TEX16 MIP','LOD',80]};
for(const v of [0,2,3,4])for(const [n,[f,k,x]] of Object.entries(T)){const o={VIEWS:v+2,FLAGS:(L+' '+f).split(' ').filter(Boolean).reduce((a,q)=>a|m.F[q],0)};if(k)o[k]=x;fs.writeFileSync('$D/v'+v+' '+n+'.ember',m.build('shimmer',o));}"
"$D/shimmer" 60 "$D"/v*.ember
