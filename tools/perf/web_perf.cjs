// web_perf.cjs REPO [EXTRA_CART.ember ...]: start-up, load and tick times of the carts in the web module under node.
const fs=require('fs'),path=require('path'); const REPO=path.resolve(process.argv[2]); const extra=process.argv.slice(3);
const mask=i=>(i%120<3?64:0)|(i%97<40?2:0)|(i%53<8?16:0);
(async()=>{
  const files=['ridge_run','mosskeep','cinder_run','last_ember','steamworks','iron_crater','blaze_maze','ember_pinball'].map(n=>path.join(REPO,'console/carts',n+'.ember')).concat(extra);
  for(const which of (process.env.MODULES||'ember_console.js').split(',')){
    const t0=performance.now(); const M=await require(path.join(REPO,'web/console',which))(); console.log('==',which,'started in',(performance.now()-t0).toFixed(0),'ms');
    for(const f of files){ const b=fs.readFileSync(f); M._ec_set_seed(1); const a=performance.now(); M.HEAPU8.set(b,M._ec_src_buffer(b.length)); const rc=M._ec_load(b.length,1); const load=performance.now()-a;
      const ts=[],us=[]; for(let i=0;i<900;i++){ const x=performance.now(); M._ec_tick(mask(i)); ts.push(performance.now()-x); us.push(M._ec_stat(1)); }
      const t=ts.slice(120),u=us.slice(120),s=[...t].sort((x,y)=>x-y),mt=t.reduce((x,y)=>x+y,0)/t.length,mu=u.reduce((x,y)=>x+y,0)/u.length;
      console.log(path.basename(f,'.ember').padEnd(14),'load',load.toFixed(0).padStart(5),'ms  rc',rc,' tick p50',s[s.length>>1].toFixed(2).padStart(6),'p99',s[Math.floor(s.length*.99)].toFixed(2).padStart(6),'ms  units',String(Math.round(mu)).padStart(7),' ns/unit',(mt*1e6/mu).toFixed(1)); }
  }
})().catch(e=>{console.error(e.stack||e);process.exit(1)});
