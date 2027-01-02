// node mute_check.mjs [repo_root] : the speaker button on the console, in a real browser, at five sizes (both shells, a phone both ways).
//   HS=/path/to/chromium OUT=/some/dir node tools/page_check/mute_check.mjs .
// The button can be reached, the first press mutes (what is read is the gain that reaches the speakers), the page remembers it, a second press gives the sound back, no press
// reaches the game, the key M does the same while the game has the keys (not in the editor), and the Sound button of the settings (Screen and sound) is the same setting. Pictures go to OUT.
import http from 'node:http'; import fs from 'node:fs'; import path from 'node:path';
import { launch, endBrowser } from '../display/gl/cdp.mjs';
const ROOT = path.join(path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..')), 'web', 'console');
const W = process.env.OUT; if (!W) throw new Error('set OUT');
fs.mkdirSync(path.join(W, 'p'), { recursive: true });
const T={'.html':'text/html','.js':'text/javascript','.css':'text/css','.woff2':'font/woff2','.json':'application/json','.wasm':'application/wasm'};
const s=http.createServer((q,r)=>{ const f=path.join(ROOT,decodeURIComponent(q.url.split('?')[0]).replace(/\/$/,'/index.html')); fs.readFile(f,(e,d)=>{ if(e){r.writeHead(404);r.end();return;} r.writeHead(200,{'content-type':T[path.extname(f)]||'application/octet-stream'}); r.end(d); }); });
await new Promise(r=>s.listen(0,'127.0.0.1',r)); const U='http://127.0.0.1:'+s.address().port+'/'; const zz=ms=>new Promise(r=>setTimeout(r,ms));
const DBG = +(process.env.DBG || 9878);
const g=await launch(W+'/p',DBG); let bad=0; const ck=(ok,n)=>{ console.log((ok?'ok   ':'FAIL ')+n); if(!ok) bad++; };
// counts what really reaches the speakers: the master gain's value
await g.send('Page.enable'); await g.send('Page.addScriptToEvaluateOnNewDocument',{source:"(function(){const A=window.AudioContext; if(!A) return; window.__g=[]; const o=A.prototype.createGain; A.prototype.createGain=function(){const n=o.call(this); if(!this.__m){this.__m=n; window.__g.push(n);} return n;};})()"});
const st=()=>g.ev("JSON.stringify({m:EP.App.state.muted,p:document.getElementById('btnMute').getAttribute('aria-pressed'),t:document.getElementById('btnSound').textContent,g:window.__g.length?Math.round(window.__g[window.__g.length-1].gain.value*1000)/1000:null,b:EP.App.state.buttons,a:EP.App.state.audio,f:document.activeElement&&document.activeElement.id})").then(JSON.parse);
const waitFor = async (expr, ms = 10000) => { for (let t = 0; t < ms; t += 50) { try { if (await g.ev(`!!(${expr})`)) return true; } catch (e) {} await zz(50); } return false; };
const nav=async(q)=>{ await g.send('Page.navigate',{url:U+q}); await waitFor("window.EP&&EP.App&&EP.App.state.loaded&&document.getElementById('btnMute')&&document.getElementById('btnMute').getClientRects().length>0", 30000); await g.ev('new Promise(r=>requestAnimationFrame(()=>requestAnimationFrame(r)))'); };
const at=()=>g.ev("(function(){const b=document.getElementById('btnMute').getBoundingClientRect(),x=b.left+b.width/2,y=b.top+b.height/2,h=document.elementFromPoint(x,y);return JSON.stringify({x:x,y:y,w:Math.round(b.width),hit:!!(h&&h.closest('#btnMute'))})})()").then(JSON.parse);
const click=async(p)=>{ const was=await g.ev("EP.App.state.muted"); for (const t of ['mousePressed','mouseReleased']) await g.send('Input.dispatchMouseEvent',{type:t,x:p.x,y:p.y,button:'left',clickCount:1}); await waitFor(`EP.App.state.muted !== ${JSON.stringify(was)}`, 5000); };
const tap=async(p)=>{ const was=await g.ev("EP.App.state.muted"); await g.send('Input.dispatchTouchEvent',{type:'touchStart',touchPoints:[{x:p.x,y:p.y}]}); await g.send('Input.dispatchTouchEvent',{type:'touchEnd',touchPoints:[]}); await waitFor(`EP.App.state.muted !== ${JSON.stringify(was)}`, 5000); };
const key=async()=>{ for (const t of ['keyDown','keyUp']) await g.send('Input.dispatchKeyEvent',{type:t,code:'KeyM',key:'m',windowsVirtualKeyCode:77}); await zz(200); };
for (const [n,q,w,h,mob] of [['desk_pocket','?cart=last_ember&console=pocket',1280,900,0],['desk_plus','?cart=ridge_run&console=plus',1280,900,0],['phone_pocket','?cart=last_ember&console=pocket',390,844,1],['phone_plus','?cart=ridge_run&console=plus',390,844,1],['phone_side','?cart=ridge_run&console=plus',844,390,1]]) {
  await g.send('Emulation.setDeviceMetricsOverride',{width:w,height:h,deviceScaleFactor:2,mobile:!!mob}); await g.send('Emulation.setTouchEmulationEnabled',{enabled:!!mob,maxTouchPoints:mob?5:1});
  await nav(q); await g.ev("localStorage.clear()"); await nav(q);
  let p=await at(), press=mob?tap:click; ck(p.hit&&p.w>=20,`${n}: the button is there and reachable (${p.w} px)`);
  await press(p); let a=await st(); ck(a.m&&a.p==='true'&&a.t==='Sound is off'&&(a.g===0||a.g===null),`${n}: the first press mutes ${JSON.stringify(a)}`); ck(a.b===0,`${n}: no game button`);
  { const c=await g.send('Page.captureScreenshot',{format:'png'}); fs.writeFileSync(`${W}/${n}_muted.png`,Buffer.from(c.result.data,'base64')); }
  await nav(q); a=await st(); ck(a.m&&a.p==='true',`${n}: still muted after a reload`);
  p=await at(); await press(p); a=await st(); ck(!a.m&&a.p==='false'&&a.g>0&&a.a==='running',`${n}: the second press gives the sound back ${JSON.stringify(a)}`);
  if(!mob){ await key(); a=await st(); ck(a.m&&a.g===0,`${n}: M mutes`); await key(); a=await st(); ck(!a.m&&a.g>0,`${n}: M again: sound`); await g.ev("document.getElementById('btnSound').click()"); await waitFor("EP.App.state.muted === true", 3000); a=await st(); ck(a.m&&a.p==='true',`${n}: the button of the settings moves this one too`); await g.ev("document.getElementById('btnSound').click()"); await waitFor("EP.App.state.muted === false", 3000);
    await g.ev("document.querySelector('textarea').focus()"); await key(); a=await st(); ck(!a.m,`${n}: an m typed in the editor does not mute`); }
  { const c=await g.send('Page.captureScreenshot',{format:'png'}); fs.writeFileSync(`${W}/${n}.png`,Buffer.from(c.result.data,'base64')); }
}
console.log(bad?`FAILED ${bad}`:'ALL OK'); g.close(); await endBrowser(DBG); s.close(); process.exit(bad?1:0);
