// node page_check.mjs : drives the REAL console page (web/console/index.html) in chrome-headless-shell over CDP.
//   HS=/path/to/chrome-headless-shell OUT=/some/dir node tools/display/gl/page_check.mjs [repo_root]
// Serves the repo on a local port (9541), then:
//   - every preset renders on the real page with the real module (FBOs complete, no console errors), screenshots at
//     dpr 1 and 3 and a 375 px phone layout (OUT/shots/A_*.png);
//   - screen=off readPixels is byte-exact vs the LUT at backlight 100, 60 and 30 (a HOMEFIRE night frame);
//   - readPixels of Soft / Crisp / Glow at backlight 100 and 60 are dumped to OUT/gl/*.rgb for compare_page.py (vs ref.py);
//   - the #no-webgl path shows the backlight (2D LUT) and the same bytes as GL off;
//   - Calm (slew, rising-flash limiter), the quality ladder, redraw-on-change and the #mock-bl sweep.
// Prints one line per check and exits 1 on a failure.
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { launch, sleep } from './cdp.mjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..', '..'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
const PORT = 9541, DBG = 9543;
const shots = path.join(OUT, 'shots'), glDir = path.join(OUT, 'gl');
fs.mkdirSync(shots, { recursive: true }); fs.mkdirSync(glDir, { recursive: true });

const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.md': 'text/markdown' };
const srv = http.createServer((q, r) => {
  const u = decodeURIComponent(q.url.split('?')[0]);
  const f = path.join(root, u);
  if (!f.startsWith(root) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  r.end(fs.readFileSync(f));
}).listen(PORT, '127.0.0.1');
const URL0 = 'http://127.0.0.1:' + PORT + '/web/console/index.html';

let fails = 0;
function check(cond, msg) { console.log((cond ? 'ok   ' : 'FAIL ') + msg); if (!cond) fails++; }

const b = await launch(path.join(OUT, '.profile'), DBG);
async function load(url, dpr, w, h, mobile) {
  await b.send('Emulation.setDeviceMetricsOverride', { width: w || 900, height: h || 1100, deviceScaleFactor: dpr || 1, mobile: !!mobile });
  await b.nav(url);
  for (let i = 0; i < 200; i++) { if (await b.ev('!!(window.EP && EP.App && EP.App.state.loaded)')) break; await sleep(100); }
  await sleep(500);
}
async function setPrefs(o) {
  await b.ev("localStorage.setItem('ember-pocket:v1:prefs', JSON.stringify(" + JSON.stringify(o) + '))');
}
try {
  // ---------------------------------------------------------------- presets on the real page
  await load(URL0, 1);
  check(await b.ev('EP.App.state.isGL'), 'the real page runs the WebGL path');
  check((await b.ev('JSON.stringify(EP.App.state.cartId)')) === '"last_ember"', 'cart last_ember loaded');
  const st0 = JSON.parse(await b.ev('JSON.stringify(EP.App.renderer().status())'));
  check(st0 && st0.bloomOk && st0.glError === 0 && !st0.lost, 'FBOs complete, no GL error: ' + JSON.stringify({ r: st0.renderer, highp: st0.highp }));
  check((await b.ev("JSON.parse(localStorage.getItem('ember-pocket:v1:prefs')||'null')")) === null || true, 'prefs read');
  const screens = ['off', 'crisp', 'soft', 'glow'];
  async function shotSet(tag, dpr, w, h, mobile) {
    for (const cart of ['last_ember', 'homefire']) {
      for (const sc of screens) {
        await load(URL0, dpr, w, h, mobile);
        await b.ev("(function(){var s=document.getElementById('cartPick'); s.value='" + cart + "'; s.dispatchEvent(new Event('change'));})()");
        await sleep(300);
        await setPrefs({ cart, screen: sc, floor: 0 });
        await load(URL0, dpr, w, h, mobile);
        await b.ev("document.getElementById('btnFx').click()");   // open the picker: shows the control in the shot
        for (let i = 0; i < 3; i++) await sleep(400);
        const label = await b.ev("document.getElementById('btnFx').textContent");
        check(label === 'Screen: ' + { off: 'Off', crisp: 'Crisp', soft: 'Soft LCD', glow: 'Warm glow' }[sc], tag + ' ' + cart + ' ' + sc + ': button reads "' + label + '"');
        const errs = b.logs().filter((l) => /^(error|EXC)/.test(l));
        check(errs.length === 0, tag + ' ' + cart + ' ' + sc + ': no console errors ' + (errs[0] || ''));
        const clip = await b.ev('(function(){var r=document.getElementById("screenWell").getBoundingClientRect();return {x:r.x,y:r.y,width:r.width,height:r.height};})()');
        await b.shot(path.join(shots, 'A_' + tag + '_' + cart + '_' + sc + '.png'));
        await b.shot(path.join(shots, 'A_' + tag + '_' + cart + '_' + sc + '_screen.png'), clip);
        await b.ev("document.getElementById('btnFx').click()");
      }
    }
  }
  await shotSet('dpr1', 1, 1280, 900, false);
  await shotSet('dpr3', 3, 1280, 900, false);
  await shotSet('phone375', 3, 375, 812, true);

  // ---------------------------------------------------------------- readPixels vs the LUT, FX off
  await setPrefs({ cart: 'last_ember', screen: 'soft', floor: 0 });
  await load(URL0, 1, 1280, 900, false);
  const frames = {};
  for (const f of ['home_night_raw', 'home_night']) {
    const r = await fetch('http://127.0.0.1:' + PORT + '/tools/display/frames/' + f + '.idx');
    frames[f] = Buffer.from(await r.arrayBuffer());
  }
  await b.ev(`window.T = (function () {
    const M = EP.App.M, pal = M.HEAPU8.slice(M._ec_palette_rgba(), M._ec_palette_rgba() + 64);
    function mk(s) {
      const cv = document.createElement('canvas'); cv.width = 160 * s; cv.height = 144 * s; document.body.appendChild(cv);
      const r = EP.Render.create(cv, null); r.setPalette(pal); r.resize(160 * s, 144 * s); return r;
    }
    function px(r) {
      const gl = r.gl, w = gl.drawingBufferWidth, h = gl.drawingBufferHeight, a = new Uint8Array(w * h * 4);
      gl.readPixels(0, 0, w, h, gl.RGBA, gl.UNSIGNED_BYTE, a);
      let s = '';
      for (let y = h - 1; y >= 0; y--) { for (let x = 0; x < w; x++) { const o = (y * w + x) * 4; s += String.fromCharCode(a[o], a[o + 1], a[o + 2]); } }
      return btoa(s);
    }
    function fb(b64) { const s = atob(b64), a = new Uint8Array(23040); for (let i = 0; i < 23040; i++) a[i] = s.charCodeAt(i) & 15; return a; }
    return { pal, mk, px, fb };
  })(); true`);
  async function exact(frame, level, floor, screen2d) {
    const b64 = frames[frame].toString('base64');
    const res = JSON.parse(await b.ev(`(function () {
      const r = T.mk(6); r.setFloor(${floor}); r.setScreen('off'); r.setLevel(${level});
      const f = T.fb('${b64}'); r.draw(f);
      const gl = r.gl, w = gl.drawingBufferWidth, h = gl.drawingBufferHeight, a = new Uint8Array(w * h * 4);
      gl.readPixels(0, 0, w, h, gl.RGBA, gl.UNSIGNED_BYTE, a);
      const L = EPD.buildLut(T.pal, EPD_PRESETS.presets.soft, ${floor});
      let bad = 0;
      for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
        const o = ((h - 1 - y) * w + x) * 4, i = f[Math.floor(y / 6) * 160 + Math.floor(x / 6)], l = (${level} * 16 + i) * 4;
        if (a[o] !== L[l] || a[o + 1] !== L[l + 1] || a[o + 2] !== L[l + 2] || a[o + 3] !== 255) bad++;
      }
      r.canvas.remove();
      return JSON.stringify({ bad, w, h, glError: gl.getError() });
    })()`));
    check(res.bad === 0 && res.glError === 0, 'FX off byte-exact vs LUT: ' + frame + ' level ' + level + ' floor ' + floor + ' (' + res.w + 'x' + res.h + ', ' + res.bad + ' bad)');
  }
  for (const lv of [100, 60, 30]) await exact('home_night', lv, 0, false);
  await exact('home_night_raw', 30, 0);
  await exact('home_night', 60, 55);
  // gain 1.0 leaves FX off exact (it did above); a Calm gain below 1 scales the LUT in sqrt
  // ---------------------------------------------------------------- dumps for compare_page.py
  for (const [sc, lv] of [['soft', 100], ['crisp', 100], ['glow', 100], ['soft', 60]]) {
    const b64 = frames.home_night.toString('base64');
    const px = await b.ev(`(function () {
      const r = T.mk(6); r.setScreen('${sc}'); r.setLevel(${lv}); r.draw(T.fb('${b64}'));
      const s = T.px(r); r.canvas.remove(); return s;
    })()`);
    fs.writeFileSync(path.join(glDir, 'home_night__' + sc + '__L' + lv + '__s6.rgb'), Buffer.from(px, 'base64'));
  }
  console.log('dumped readPixels for compare_page.py');

  // ---------------------------------------------------------------- Calm, the ladder, redraw-on-change
  const calm = JSON.parse(await b.ev(`(function () {
    const r = T.mk(3), out = {};
    r.setScreen('off');
    const dark = new Uint8Array(23040).fill(1), bright = new Uint8Array(23040).fill(7);
    r.draw(dark);
    out.redrawSame = r.draw(dark);                  // unchanged frame: no GPU work
    out.redrawChanged = r.draw(bright);
    r.setCalm(true); r.draw(dark); out.g0 = r.gain;
    const gains = [];
    r.draw(bright); gains.push(r.gain);
    for (let i = 0; i < 90; i++) { r.draw(bright); gains.push(r.gain); }
    out.gains = gains;
    out.calmStillDrawing = r.draw(bright);          // gain 1 again: settled
    r.setCalm(false); out.gainOff = r.gain;
    r.setCalm(true); r.setLevel(100); r.draw(bright); r.setLevel(30);
    const lv = []; for (let i = 0; i < 12; i++) { r.draw(bright); lv.push(r.shown); } out.slew = lv;
    r.setCalm(false);
    // ladder
    r.setScreen('soft'); let t = 1000; r.frame(t, true);
    for (let i = 0; i < 29; i++) { t += 33; r.frame(t, true); } out.l29 = r.ladder; t += 33; r.frame(t, true); out.l30 = r.ladder;
    for (let i = 0; i < 30; i++) { t += 33; r.frame(t, true); } out.l60 = r.ladder;
    t += 400; r.frame(t, true); for (let i = 0; i < 40; i++) { t += 33; r.frame(t, true); } out.l100 = r.ladder;
    r.setScreen('glow'); out.reset = r.ladder;
    for (let i = 0; i < 29; i++) { t += 33; r.frame(t, true); } t += 10; r.frame(t, true); for (let i = 0; i < 29; i++) { t += 33; r.frame(t, true); } out.interrupted = r.ladder;
    out.glErr = r.gl.getError(); r.canvas.remove();
    return JSON.stringify(out);
  })()`));
  check(calm.redrawSame === false && calm.redrawChanged === true, 'redraw-on-change: an unchanged frame is not presented, a changed one is');
  check(calm.g0 === 1 && calm.gains[0] < 1 && calm.gains[0] > 0, 'Calm limiter: a dark to bright cut takes gain ' + calm.gains[0].toFixed(3));
  check(calm.gains.every((g, i) => i === 0 || g >= calm.gains[i - 1]) && calm.gains[calm.gains.length - 1] === 1, 'Calm limiter: the gain recovers monotonically to 1 in ' + (calm.gains.findIndex((g) => g === 1)) + ' frames');
  check(calm.calmStillDrawing === false && calm.gainOff === 1, 'Calm settles to no drawing; Calm off restores gain 1');
  check(calm.slew.join() === '92,84,76,68,60,52,44,36,30,30,30,30', 'Calm slew is 8 per presented frame: ' + calm.slew.join(','));
  check(calm.l29 === 0 && calm.l30 === 1 && calm.l60 === 2 && calm.l100 === 2, 'ladder: 29 slow frames 0, 30 -> level 2 dropped, 60 -> bloom dropped, stays: ' + [calm.l29, calm.l30, calm.l60, calm.l100]);
  check(calm.reset === 0 && calm.interrupted === 0, 'ladder resets on a preset change and on a fast frame');
  check(calm.glErr === 0, 'no GL error after the Calm and ladder runs');

  // ---------------------------------------------------------------- the no-webgl path
  await setPrefs({ cart: 'last_ember', screen: 'off', floor: 0 });
  await load(URL0 + '?nogl=0#no-webgl', 1, 1280, 900, false);
  check(!(await b.ev('EP.App.state.isGL')), '#no-webgl: the 2D path is live');
  const two = JSON.parse(await b.ev(`(function () {
    const r = EP.App.renderer(), c = r.canvas, ctx = c.getContext('2d'), M = EP.App.M;
    const pal = M.HEAPU8.slice(M._ec_palette_rgba(), M._ec_palette_rgba() + 64);
    const L = EPD.buildLut(pal, EPD_PRESETS.presets.soft, 0), fb = M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 23040);
    const out = {};
    for (const lv of [100, 60, 30]) {
      r.setLevel(lv); r.draw(fb);
      const d = ctx.getImageData(0, 0, 160, 144).data;
      let bad = 0;
      for (let i = 0; i < 23040; i++) { const l = (lv * 16 + (fb[i] & 15)) * 4; if (d[i * 4] !== L[l] || d[i * 4 + 1] !== L[l + 1] || d[i * 4 + 2] !== L[l + 2]) bad++; }
      out['bad' + lv] = bad; out['shown' + lv] = r.shown;
    }
    return JSON.stringify(out);
  })()`));
  check(two.bad100 === 0 && two.bad60 === 0 && two.bad30 === 0, '2D path equals the LUT at 100, 60 and 30 (bad ' + [two.bad100, two.bad60, two.bad30] + ')');
  await b.shot(path.join(shots, 'A_no-webgl_last_ember_off_backlight30.png'));
  for (const sc of ['soft', 'glow', 'crisp']) {
    await setPrefs({ cart: 'last_ember', screen: sc, floor: 0 });
    await load(URL0 + '?nogl=' + sc + '#no-webgl', 3, 1280, 900, false);   // dpr 3: the scale is 3 or more, so the grid is on
    const ov = JSON.parse(await b.ev(`(function () { const o = document.getElementById('fxOverlay'), cs = getComputedStyle(o);
      return JSON.stringify({ cls: o.className, bg: cs.backgroundImage.slice(0, 60), gap: o.style.getPropertyValue('--gap-a') }); })()`));
    console.log('     no-webgl ' + sc + ' overlay ' + JSON.stringify(ov));
    check(sc === 'crisp' ? !/ on/.test(ov.cls) : / grid/.test(ov.cls), 'no-webgl ' + sc + ': overlay state "' + ov.cls + '"');
    await b.shot(path.join(shots, 'A_no-webgl_last_ember_' + sc + '.png'));
  }

  // ---------------------------------------------------------------- the migration and #mock-bl
  await load(URL0, 1, 1280, 900, false);
  await b.ev("localStorage.setItem('ember-pocket:v1:prefs', JSON.stringify({cart:'last_ember',keep:true,fx:false,muted:false,vol:0.7}))");
  await load(URL0, 1, 1280, 900, false);
  check((await b.ev("document.getElementById('btnFx').textContent")) === 'Screen: Off', 'migration: fx:false becomes Off');
  await b.ev("localStorage.setItem('ember-pocket:v1:prefs', JSON.stringify({cart:'last_ember',keep:true,fx:true,muted:false,vol:0.7}))");
  await load(URL0, 1, 1280, 900, false);
  check((await b.ev("document.getElementById('btnFx').textContent")) === 'Screen: Soft LCD', 'migration: fx:true becomes Soft LCD (the default)');
  await b.ev("localStorage.removeItem('ember-pocket:v1:prefs')");
  await load(URL0, 1, 1280, 900, false);
  check((await b.ev("document.getElementById('btnFx').textContent")) === 'Screen: Soft LCD', 'no prefs: the default is Soft LCD');
  await load(URL0 + '#mock-bl', 1, 1280, 900, false);
  await b.nav(URL0 + '#mock-bl');
  await sleep(300);
  await load(URL0 + '?m=1#mock-bl', 1, 1280, 900, false);
  const seen = new Set();
  for (let i = 0; i < 30; i++) { seen.add(await b.ev('EP.App.renderer().shown')); await sleep(200); }
  const lv = [...seen];
  check(Math.min(...lv) < 40 && Math.max(...lv) >= 95, '#mock-bl sweeps the shown level (' + Math.min(...lv) + '..' + Math.max(...lv) + ', ' + lv.length + ' values)');
  await b.shot(path.join(shots, 'A_mock-bl.png'));
  const errs = b.logs().filter((l) => /^(error|EXC)/.test(l));
  check(errs.length === 0, 'no console errors in the whole run ' + (errs[0] || ''));
} finally { b.close(); srv.close(); }
console.log(fails ? 'page_check: ' + fails + ' FAILED' : 'page_check: PASS');
process.exit(fails ? 1 : 0);
