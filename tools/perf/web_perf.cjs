// web_perf.cjs REPO [EXTRA_CART.ember ...]: start-up, load and tick times of the carts in the web module under node.
//   env MODULES=ember_console.js,ember_console_js.js   which modules of REPO/web/console to run (default the first)
//   env MODULE_FILE=/path/ember_console.js             run this module file instead (the "before" module of an older commit)
//   env BACKEND=auto|interp                            auto (default): as the page does, the cart runs compiled once the background build is done
//   env CARTS=all                                      every bundled cart, not the eight of the default list
//   env TICKS=900                                      ticks measured per cart
// A module that has ec_wasm_step builds the compiled version in the background the way the page does (one slice, then a yield to the
// event loop, between ticks) and the measured ticks start after the switch; the row says which back end ran them (be) and when it
// switched. A module without it (an older build) just runs the interpreter.
const fs=require('fs'),path=require('path'); const REPO=path.resolve(process.argv[2]); const extra=process.argv.slice(3);
const BACKEND=process.env.BACKEND||'auto', N=+(process.env.TICKS||900);
const mask=i=>(i%120<3?64:0)|(i%97<40?2:0)|(i%53<8?16:0);
const yieldNow=()=>new Promise(r=>setImmediate(r));
(async()=>{
  const dir=path.join(REPO,'console/carts');
  const names=process.env.CARTS==='all'?fs.readdirSync(dir).filter(f=>f.endsWith('.ember')).map(f=>f.slice(0,-6)).sort():['ridge_run','mosskeep','cinder_run','last_ember','steamworks','iron_crater','blaze_maze','ember_pinball'];
  const files=names.map(n=>path.join(dir,n+'.ember')).concat(extra);
  const mods=process.env.MODULE_FILE?[process.env.MODULE_FILE]:(process.env.MODULES||'ember_console.js').split(',').map(w=>path.join(REPO,'web/console',w));
  for(const which of mods){
    const t0=performance.now(); const M=await require(path.resolve(which))(); console.log('==',path.basename(which),'started in',(performance.now()-t0).toFixed(0),'ms, backend',BACKEND,'load',require('os').loadavg()[0].toFixed(1));
    const canCompile=typeof M._ec_wasm_step==='function'&&typeof M._ec_set_backend==='function';
    for(const f of files){ const b=fs.readFileSync(f); M._ec_set_seed(1); if(canCompile) M._ec_set_backend(BACKEND==='interp'?1:0);
      const a=performance.now(); M.HEAPU8.set(b,M._ec_src_buffer(b.length)); const rc=M._ec_load(b.length,1); const load=performance.now()-a;
      // settle: the page's loop, a tick then one slice of the background build, until it is done (or 120 ticks on the interpreter)
      let i=0, switchTick=-1, worst=0, slices=0;
      if(canCompile&&BACKEND!=='interp'){ for(;i<3000;i++){ const x=performance.now(); M._ec_tick(mask(i)); const y=performance.now(); const st=M._ec_wasm_step(2); const z=performance.now(); slices++; worst=Math.max(worst,z-y); if(st===2||st===3){ switchTick=st===2?i:-2; i++; break; } if(i%2===0) await yieldNow(); } }
      else { for(;i<120;i++) M._ec_tick(mask(i)); }
      const be=canCompile?M._ec_stat(16):0;
      const ts=[],us=[]; for(let k=0;k<N;k++,i++){ const x=performance.now(); M._ec_tick(mask(i)); ts.push(performance.now()-x); us.push(M._ec_stat(1)); }
      const first=ts[0], t=ts.slice(120),u=us.slice(120),s=[...t].sort((x,y)=>x-y),mt=t.reduce((x,y)=>x+y,0)/t.length,mu=u.reduce((x,y)=>x+y,0)/u.length;
      const info=canCompile&&be===3?' sw@'+switchTick+' emit '+(M._ec_wasm_stat(2)/1000).toFixed(1)+' compile '+(M._ec_wasm_stat(3)/1000).toFixed(1)+' KB '+(M._ec_wasm_stat(1)>>10)+' slice<='+worst.toFixed(1)+' first '+first.toFixed(2):(canCompile&&BACKEND!=='interp'&&switchTick===-2?' REFUSED '+M.UTF8ToString(M._ec_backend_reason()):'');
      console.log(path.basename(f,'.ember').padEnd(14),'be',be,'load',load.toFixed(0).padStart(5),'ms  rc',rc,' tick p50',s[s.length>>1].toFixed(3).padStart(7),'p99',s[Math.floor(s.length*.99)].toFixed(3).padStart(7),'ms  units',String(Math.round(mu)).padStart(7),' ns/unit',(mt*1e6/mu).toFixed(1)+info); }
  }
})().catch(e=>{console.error(e.stack||e);process.exit(1)});
