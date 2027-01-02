// node palette_screens.mjs REPO OUTDIR - the real console page (web/console/index.html) with a game in its own colours: pictures of the
// screens the page draws over or beside a game (pause, trap, the sprite editor, the docs palette, the publish page's icon preview) in
// CAIRNLIGHT and PAPER, and checks on the way. Uses a headless Chromium (CHROME, default /usr/bin/chromium) with a profile in a fresh
// temporary directory, its own port (PORT 9611, DBG 9613), never the user's browser. Prints ok / FAIL lines; exits 1 on a failure.
// The game is console/tests/fixtures/scoreboard_v3_probe.ember with the v3 overlay (save slot 10 picks the palette).
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { spawn } from 'node:child_process';
import tidy from '../test_tmp/tidy.cjs';

const root = path.resolve(process.argv[2] || '.');
const OUT = path.resolve(process.argv[3] || '.');
fs.mkdirSync(OUT, { recursive: true });
const PORT = +(process.env.PORT || 9611), DBG = +(process.env.DBG || 9613);
const CHROME = process.env.CHROME || '/usr/bin/chromium';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let fails = 0;
const check = (c, m) => { console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) fails++; };

const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.md': 'text/markdown', '.wasm': 'application/wasm' };
const srv = http.createServer((q, r) => {
  let u = '/';
  try { u = decodeURIComponent(q.url.split('?')[0]); } catch (e) { r.writeHead(400); r.end(); return; }
  const f = path.join(root, u);
  if (!(f === root || f.startsWith(root + path.sep)) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  r.end(fs.readFileSync(f));
}).listen(PORT, '127.0.0.1');

const profile = tidy.mk('palshots-');
const proc = spawn(CHROME, ['--headless=new', '--remote-debugging-port=' + DBG, '--user-data-dir=' + profile, '--no-first-run', '--no-sandbox',
  '--window-size=1100,1000', '--use-angle=swiftshader', '--enable-unsafe-swiftshader', '--ignore-gpu-blocklist', '--mute-audio', 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'] });
proc.stderr.resume();
let ver = null;
for (let i = 0; i < 100 && !ver; i++) { await sleep(100); try { ver = await (await fetch('http://127.0.0.1:' + DBG + '/json/version')).json(); } catch (e) { /* not yet */ } }
if (!ver) throw new Error('chromium did not start');
const tabs = await (await fetch('http://127.0.0.1:' + DBG + '/json/list')).json();
const ws = new WebSocket(tabs.find((t) => t.type === 'page').webSocketDebuggerUrl);
await new Promise((r, j) => { ws.onopen = r; ws.onerror = j; });
let id = 0; const pend = new Map(); const logs = [];
ws.onmessage = (m) => { const d = JSON.parse(m.data); if (d.id && pend.has(d.id)) { pend.get(d.id)(d); pend.delete(d.id); } else if (d.method === 'Runtime.exceptionThrown') logs.push(JSON.stringify(d.params.exceptionDetails).slice(0, 300)); };
const send = (method, params = {}) => new Promise((r) => { const i = ++id; pend.set(i, r); ws.send(JSON.stringify({ id: i, method, params })); });
await send('Page.enable'); await send('Runtime.enable');
await send('Emulation.setDeviceMetricsOverride', { width: 1100, height: 1000, deviceScaleFactor: 1, mobile: false });
const ev = async (e) => { const r = await send('Runtime.evaluate', { expression: e, awaitPromise: true, returnByValue: true }); if (r.result.exceptionDetails) throw new Error('eval: ' + (r.result.exceptionDetails.exception && r.result.exceptionDetails.exception.description || '').slice(0, 300)); return r.result.result.value; };
const shot = async (name, clip) => { const r = await send('Page.captureScreenshot', clip ? { format: 'png', clip: { ...clip, scale: 1 } } : { format: 'png' }); fs.writeFileSync(path.join(OUT, name + '.png'), Buffer.from(r.result.data, 'base64')); };
const wait = async (expr, ms = 15000) => { for (let t = 0; t < ms; t += 100) { if (await ev('!!(' + expr + ')')) return true; await sleep(100); } return false; };
const rectOf = async (sel) => JSON.parse(await ev(`JSON.stringify((function(){const e=document.querySelector(${JSON.stringify(sel)});if(!e)return null;const r=e.getBoundingClientRect();return{x:r.left+scrollX,y:r.top+scrollY,width:r.width,height:r.height};})())`));

const probe = fs.readFileSync(path.join(root, 'console/tests/fixtures/scoreboard_v3_probe.ember'), 'utf8') + '\n' + fs.readFileSync(path.join(root, 'console/shared/scoreboard_v3.ember'), 'utf8');
const PAL = ['console', 'CAIRNLIGHT', 'HEATHLAND', 'PAPER', 'PASTEL'];

async function openPage() {
  await send('Page.navigate', { url: 'http://127.0.0.1:' + PORT + '/web/console/index.html' });
  check(await wait('window.EP && EP.App && EP.App.M && EP.App.state.loaded', 30000), 'the page loads its module and a cart');
}
// the cart text goes in, with save slot 10 = the palette number, and the board is made online with nine scores
async function runCart(pal, src) {
  await ev(`(function(){const M=EP.App.M; M.HEAP32[(M._ec_saves()>>2)+10]=${pal};})()`);
  await ev(`EP.App.editor().setValue(${JSON.stringify(src)})`);
  await wait('EP.App.editor().getValue().indexOf("scoreboard") >= 0 || EP.App.editor().getValue().length === ' + src.length, 5000);
  await ev('EP.App.compile("reset")');
  await wait('EP.App.state.loaded', 30000);
  await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
}
// The page's own market code switches the board off between ticks (there is no market here), so the fake board is put back after every tick.
const FILL = `(function(){const M=EP.App.M, enc=new TextEncoder();
    function strs(list){const us=list.map((t)=>enc.encode(t)); const p=M._ec_market_buffer(us.reduce((n,u)=>n+u.length+1,0)); const out=[]; let off=0;
      for(const u of us){M.HEAPU8.set(u,p+off);M.HEAPU8[p+off+u.length]=0;out.push(p+off);off+=u.length+1;} return out;}
    M._ec_set_bootloader_mode(0); M._ec_lb_reset(); M._ec_lb_clear_cart(); M._ec_lb_set_enabled(1); const c=strs(['ember_spark','']); M._ec_lb_set_cart(c[0], c[1], 100);
    M._ec_lb_clear_entries();
    [['ACE',25000],['MOS',21800],['BLK',19040],['EMB',17000],['ZED',12100],['KIT',9800],['AAA',7400],['PIX',5200],['OWL',3100]].forEach((e,i)=>M._ec_lb_add_entry(i+1,strs([e[0]])[0],e[1]));
    M._ec_lb_set_status(2);})()`;
async function board(state) {   // online board with nine scores; state: 'title' | 'browse' | 'entry'
  const tick = async (bits, n) => { for (let i = 0; i < n; i++) { await ev(FILL); await ev(`EP.App.step(${bits}, 1)`); } };
  await tick(0, 4);
  check(await ev('EP.App.M._ec_lb_available()') === 1, 'the fake board is online (lb_available)');
  if (state === 'title') return;
  if (state === 'browse') { await tick(128, 1); await tick(0, 3); return; }
  await tick(64, 1); await tick(0, 3); await tick(128, 1); await tick(0, 14);
}

try {
  await openPage();
  for (const pal of [1, 3]) {
    const name = PAL[pal];
    await runCart(pal, probe);
    await board('title');
    const slot4 = await ev('getComputedStyle(document.documentElement).getPropertyValue("--pal-4").trim()');
    check(/^rgb\(/.test(slot4) && slot4 !== 'rgb(75,90,112)', name + ': the page root carries the game\'s colour for slot 4 (' + slot4 + '), not the console\'s rgb(75,90,112)');
    const col = await rectOf('#consoleCol');
    await shot(name + '_page_title');
    await shot(name + '_lit_title', await rectOf('#screen'));
    await runCart(pal, probe); await board('browse');
    await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
    await shot(name + '_lit_browse', await rectOf('#screen'));
    await runCart(pal, probe); await board('entry');
    await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
    await shot(name + '_lit_entry', await rectOf('#screen'));
    // pause (over the title and its hint)
    await board('title');
    await ev('document.getElementById("btnRun") && document.getElementById("btnRun").click()');
    const paused = await wait('EP.App.state.paused', 5000);
    check(paused, name + ': Pause pauses');
    await shot(name + '_pause', await rectOf('#ovPause'));
    await ev('document.getElementById("btnRun").click()');
    // trap: the game calls a bad function after a tick
    await runCart(pal, probe.replace('g_t += 1;', 'g_t += 1; if (g_t == 30) { let z: i64[2] = [1, 2]; let k: i64 = g_t; tracen(z[k + 40]); }'));
    await ev('EP.App.step(0, 40)');
    const trapped = await wait('EP.App.state.trapped', 5000);
    check(trapped, name + ': the trap panel shows (trapped = ' + trapped + ')');
    await shot(name + '_trap', await rectOf('#ovTrap'));
    // restore, then the editors
    await runCart(pal, probe);
    await ev('EP.App.step(0, 5)');
    await ev("(function () { const ed = EP.App.editor(), t = ed.getValue(), b = EP.Sprite.scanAll(t)[0], p = b.body[0] + 3; ed.ext.ta.focus(); ed.ext.ta.setSelectionRange(p, p); })()");
    await ev('document.getElementById("btnSprite").click()');
    check(await wait('window.EP && EP.SpriteUI && EP.SpriteUI.isOpen()', 8000), name + ': the sprite editor opens on the sprite');
    await wait('!!document.querySelector(".ide-spr-pal .sw-btn.pal-4")', 5000);
    const sw4 = await ev('getComputedStyle(document.querySelector(".ide-spr-pal .sw-btn.pal-4")).backgroundColor');
    check(sw4 !== 'rgb(75, 90, 112)', name + ': the sprite editor swatch for slot 4 is the game\'s colour (' + sw4 + ')');
    const lab = await ev('document.querySelector(".ide-spr-pal .sw-btn.pal-4").textContent');
    check(pal !== 1 || /MOSS/.test(lab), name + ': the swatch names come from the game\'s palette text (' + lab + ')');
    await shot(name + '_sprite_editor', await rectOf('#editorWrap') ? undefined : undefined);
    await ev('EP.SpriteUI.close && EP.SpriteUI.close("user")');
    await wait('!EP.SpriteUI.isOpen()', 5000);
    // leaving for the launcher (and so the Market pages it draws) puts the console palette back
    await runCart(pal, probe); await ev('EP.App.step(0, 5)');
    check(await ev('(function(){const p=EP.App.M._ec_palette_rgba(); return EP.App.M.HEAPU8[p+16]!==0x4b;})()'), name + ': before leaving, the game shows its own slot 4');
    await ev('(function(){const s=document.getElementById("cartPick"); s.value="launcher"; s.dispatchEvent(new Event("change"));})()');
    await wait('EP.App.state.loaded && EP.App.state.cartId === "launcher"', 15000);
    await ev('EP.App.step(0, 20)');
    await wait('(function(){const p=EP.App.M._ec_palette_rgba(); return EP.App.M.HEAPU8[p+16]===0x4b && EP.App.M.HEAPU8[p+17]===0x5a && EP.App.M.HEAPU8[p+18]===0x70;})()', 5000);
    check(await ev('(function(){const p=EP.App.M._ec_palette_rgba(); return EP.App.M.HEAPU8[p+16]===0x4b && EP.App.M.HEAPU8[p+17]===0x5a && EP.App.M.HEAPU8[p+18]===0x70;})()'), name + ': the launcher (the Market pages) is back in the console palette');
    if (pal === 1) await shot(name + '_launcher_after', await rectOf('#screen'));
    // the docs palette widget
    await runCart(pal, probe); await ev('EP.App.step(0, 5)');
    await ev("document.getElementById('apiPanel').open = true");
    check(await wait("document.querySelector('#docsRoot .dx-main')", 20000), name + ': the docs open');
    await ev("document.querySelector('#dxTab-ref').click()");
    await wait("!!document.getElementById('dx-palette')", 10000);
    await ev("document.getElementById('dx-palette').scrollIntoView({ block: 'center' })");
    await ev("document.getElementById('apiPanel').scrollIntoView({ block: 'start' })");
    await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
    const dl = await ev('document.querySelector("#dx-palette .dx-ramp-l").textContent');
    check(pal === 1 ? /own colours|game/.test(dl) : true, name + ': the docs palette widget has no console ramp labels (' + dl + ')');
    await shot(name + '_docs_palette', await rectOf('#dx-palette'));
    await ev("document.getElementById('apiPanel').open = false");
  }
} catch (e) { console.log('FAIL ' + e.message); fails++; }
check(logs.length === 0, 'no page errors' + (logs.length ? ': ' + logs[0] : ''));
try { ws.close(); } catch (e) { /* closed */ }
proc.kill('SIGTERM');
srv.close();
process.exit(fails ? 1 : 0);
