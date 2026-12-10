// node page_check.mjs : drives the REAL console page (web/console/index.html) in chrome-headless-shell over CDP.
//   HS=/path/to/chrome-headless-shell OUT=/some/dir node tools/display/gl/page_check.mjs [repo_root]
// Serves the repo on a local port (9541), then:
//   - every preset renders on the real page with the real module (FBOs complete, no console errors), screenshots at
//     dpr 1 and 3 and a 375 px phone layout (OUT/shots/A_*.png);
//   - screen=off readPixels on the page's OWN canvas is byte-exact vs an independent (P * level + 50) / 100 formula over the
//     raw ec_palette_rgba bytes, at backlight 100, 60 and 30 (a HOMEFIRE night frame);
//   - flashes do not bloom: with every index that blooms replaced, bloom on and off are byte-identical;
//   - readPixels of Soft / Crisp / Glow at backlight 100 and 60 are dumped to OUT/gl/*.rgb for compare_page.py (vs ref.py);
//   - the #no-webgl path shows the backlight (2D LUT) and the same bytes as GL off;
//   - C: the real module's backlight() and light() reach the block and the plane; FX off with the plane is byte-exact vs the
//     LUT (the real scene and a HOMEFIRE night frame at 100/60/30); the 2D path honours the plane; screenshots OUT/shots/C_*.png;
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
  check(await b.ev("(function(){try{JSON.parse(localStorage.getItem('ember-pocket:v1:prefs')||'null');return true;}catch(e){return false;}})()"), 'the saved prefs parse');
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
  const T_DEF = `window.T = (function () {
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
    // the shown colour, independent of EPD.buildLut: (P * eff + 50) / 100 with eff = floor + ((100 - floor) * level + 50) / 100
    function shown(i, lv, fl, c) { const e = fl + (((100 - fl) * lv + 50) / 100 | 0); return (pal[i * 4 + c] * e + 50) / 100 | 0; }
    return { pal, mk, px, fb, shown };
  })(); true`;
  await b.ev(T_DEF);
  async function exact(frame, level, floor, screen2d) {
    const b64 = frames[frame].toString('base64');
    const res = JSON.parse(await b.ev(`(function () {
      const r = EP.App.renderer(), keep = r.screen; r.setFloor(${floor}); r.setScreen('off'); r.setLevel(${level});
      const f = T.fb('${b64}'); r.draw(f);
      const gl = r.gl, w = gl.drawingBufferWidth, h = gl.drawingBufferHeight, a = new Uint8Array(w * h * 4);
      gl.readPixels(0, 0, w, h, gl.RGBA, gl.UNSIGNED_BYTE, a);
      let bad = 0;
      for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
        const o = ((h - 1 - y) * w + x) * 4, i = f[Math.floor(y * 144 / h) * 160 + Math.floor(x * 160 / w)];
        if (a[o] !== T.shown(i, ${level}, ${floor}, 0) || a[o + 1] !== T.shown(i, ${level}, ${floor}, 1) || a[o + 2] !== T.shown(i, ${level}, ${floor}, 2) || a[o + 3] !== 255) bad++;
      }
      const e = gl.getError(); r.setFloor(0); r.setScreen(keep);
      return JSON.stringify({ bad, w, h, glError: e, page: r === EP.App.renderer() });
    })()`));
    check(res.bad === 0 && res.glError === 0 && res.page, 'FX off byte-exact on the page canvas vs the formula: ' + frame + ' level ' + level + ' floor ' + floor + ' (' + res.w + 'x' + res.h + ', ' + res.bad + ' bad)');
  }
  for (const lv of [100, 60, 30]) await exact('home_night', lv, 0, false);
  await exact('home_night_raw', 30, 0);
  await exact('home_night', 60, 55);
  // gain 1.0 leaves FX off exact (it did above); a Calm gain below 1 scales the LUT in sqrt
  // ---------------------------------------------------------------- flashes do not bloom (spec 11.6)
  // The flash colours (SLATE, MIST, CINDER, ...) have w = 0 in every preset. With every index that does bloom replaced
  // by SLATE, bloom on (ladder 0) and bloom off (the ladder's last step) are byte-identical on the real flash frames.
  // (The halo of the flame itself legitimately reaches ~25 game px, so the check is on the colours, not on a radius.)
  for (const fr of ['last_ember_flash', 'last_ember_hit']) {
    frames[fr] = Buffer.from(await (await fetch('http://127.0.0.1:' + PORT + '/tools/display/frames/' + fr + '.idx')).arrayBuffer());
    for (const sc of ['crisp', 'soft', 'glow']) {
      const b64 = frames[fr].toString('base64');
      const res = JSON.parse(await b.ev(`(function () {
        const r = T.mk(3), P = EPD_PRESETS.presets['${sc}'], f = T.fb('${b64}');
        for (let i = 0; i < 23040; i++) if (P.w[f[i]] > 0) f[i] = 3;
        r.setScreen('${sc}'); r.draw(f);
        const on = T.px(r);
        let t = 1000; r.frame(t, true);
        for (let i = 0; i < 60; i++) { t += 16.7; r.frame(t, true); }
        for (let i = 0; i < 70; i++) { t += 40; r.frame(t, true); }
        const lad = r.ladder; r.draw(f); r.setLevel(100);
        const off = T.px(r); r.canvas.remove();
        return JSON.stringify({ same: on === off, lad });
      })()`));
      check(res.lad === 2 && res.same, fr + ' ' + sc + ': with the blooming colours removed, bloom on and off are identical');
    }
  }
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
    // a 60 Hz display with slow presented frames: 33 ms intervals, but only AFTER the display's 16.7 ms cadence is known
    r.setScreen('soft'); let t = 1000; r.frame(t, true);
    for (let i = 0; i < 60; i++) { t += 16.7; r.frame(t, true); } out.fastLadder = r.ladder;
    for (let i = 0; i < 29; i++) { t += 33; r.frame(t, true); } out.l29 = r.ladder; t += 33; r.frame(t, true); out.l30 = r.ladder;
    for (let i = 0; i < 30; i++) { t += 33; r.frame(t, true); } out.l60 = r.ladder;
    t += 400; r.frame(t, true); for (let i = 0; i < 40; i++) { t += 33; r.frame(t, true); } out.l100 = r.ladder;
    r.setScreen('glow'); out.reset = r.ladder;
    for (let i = 0; i < 29; i++) { t += 33; r.frame(t, true); } t += 10; r.frame(t, true); for (let i = 0; i < 29; i++) { t += 33; r.frame(t, true); } out.interrupted = r.ladder;
    out.glErr = r.gl.getError(); r.canvas.remove();
    // a steady 30 Hz display (every rAF interval 33.3 ms, the GPU cheap): the ladder must never trip
    const q = T.mk(3); q.setScreen('soft'); let u = 5000; q.frame(u, true);
    for (let i = 0; i < 400; i++) { u += 33.3; q.frame(u, true); }
    out.hz30 = q.ladder; out.hz30Screen = q.screen; q.canvas.remove();
    return JSON.stringify(out);
  })()`));
  check(calm.redrawSame === false && calm.redrawChanged === true, 'redraw-on-change: an unchanged frame is not presented, a changed one is');
  check(calm.g0 === 1 && calm.gains[0] < 1 && calm.gains[0] > 0, 'Calm limiter: a dark to bright cut takes gain ' + calm.gains[0].toFixed(3));
  check(calm.gains.every((g, i) => i === 0 || g >= calm.gains[i - 1]) && calm.gains[calm.gains.length - 1] === 1, 'Calm limiter: the gain recovers monotonically to 1 in ' + (calm.gains.findIndex((g) => g === 1)) + ' frames');
  check(calm.calmStillDrawing === false && calm.gainOff === 1, 'Calm settles to no drawing; Calm off restores gain 1');
  check(calm.slew.join() === '92,84,76,68,60,52,44,36,30,30,30,30', 'Calm slew is 8 per presented frame: ' + calm.slew.join(','));
  check(calm.l29 === 0 && calm.l30 === 1 && calm.l60 === 2 && calm.l100 === 2, 'ladder: 29 slow frames 0, 30 -> level 2 dropped, 60 -> bloom dropped, stays: ' + [calm.l29, calm.l30, calm.l60, calm.l100]);
  check(calm.fastLadder === 0 && calm.hz30 === 0, 'ladder: a steady 30 Hz display (33.3 ms rAF intervals) never counts as slow (ladder ' + calm.hz30 + ')');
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
  // ---------------------------------------------------------------- C: the real module's backlight() and light(), the plane
  await setPrefs({ cart: 'last_ember', screen: 'off', floor: 0 });
  await load(URL0, 1, 1280, 900, false);
  await b.ev(T_DEF);
  await b.ev(`window.T2 = (function () {
    const M = EP.App.M;
    function loadCart(src) {
      const bytes = new TextEncoder().encode(src), p = M._ec_src_buffer(bytes.length);
      M.HEAPU8.set(bytes, p);
      return M._ec_load(bytes.length, 1);
    }
    function blk() { const q = M._ec_display(); return M.HEAPU8.slice(q, q + 16); }
    function disp() {                              // what app.js display() builds
      const d = blk(), q = M._ec_light_plane();
      return { level: d[1], plane: d[2] ? M.HEAPU8.subarray(q, q + 23040) : null };
    }
    function fb() { const q = M._ec_framebuffer(); return M.HEAPU8.slice(q, q + 23040); }
    return { M, loadCart, blk, disp, fb };
  })(); true`);
  const cartSrc = [
    '@on_tick', 'fn tick() {',
    '    backlight(30);', '    light(-1);', '    cls(2);', '    color(5); rect(20, 40, 120, 60);',      // the room, follows the backlight
    '    light(100);', '    color(9); rect(70, 60, 20, 24);', '    color(13); circ(80, 50, 8);', '    color(14); pset(80, 50, 14);',   // a lamp, always lit
    '    light(60); color(10); rect(30, 100, 30, 12);',                                                  // half lit
    '    light(-1); color(8); rect(100, 100, 30, 12);', '}', ''].join('\n');
  const cres = JSON.parse(await b.ev(`(function () {
    const rc = T2.loadCart(${JSON.stringify(cartSrc)}); const tk = T2.M._ec_tick(0); const d = T2.blk();
    const dd = T2.disp(); const pl = dd.plane; let lit = 0, half = 0, amb = 0;
    for (let i = 0; i < 23040; i++) { if (pl[i] === 100) lit++; else if (pl[i] === 60) half++; else if (pl[i] === 255) amb++; }
    return JSON.stringify({ rc, tk, layout: d[0], level: d[1], on: d[2], lit, half, amb });
  })()`));
  check(cres.rc === 0 && cres.tk === 0 && cres.layout === 1 && cres.level === 30 && cres.on === 1, 'the real module: backlight(30) and light() reach the block: ' + JSON.stringify(cres));
  check(cres.lit > 0 && cres.half === 30 * 12 && cres.amb > 0, 'the real plane holds 100, 60 and ambient pixels (' + cres.lit + '/' + cres.half + '/' + cres.amb + ')');
  async function exactPlane(tag, fbExpr, dispExpr, floor) {
    const res = JSON.parse(await b.ev(`(function () {
      const r = EP.App.renderer(), keep = r.screen; r.setFloor(${floor}); r.setScreen('off');
      const f = ${fbExpr}, d = ${dispExpr}; r.draw(f, d);
      const gl = r.gl, w = gl.drawingBufferWidth, h = gl.drawingBufferHeight, a = new Uint8Array(w * h * 4);
      gl.readPixels(0, 0, w, h, gl.RGBA, gl.UNSIGNED_BYTE, a);
      let bad = 0;
      for (let y = 0; y < h; y++) for (let x = 0; x < w; x++) {
        const o = ((h - 1 - y) * w + x) * 4, ci = Math.floor(y * 144 / h) * 160 + Math.floor(x * 160 / w), i = f[ci];
        const pv = d.plane ? d.plane[ci] : 255, lv = pv > 100 ? d.level : pv;
        if (a[o] !== T.shown(i, lv, ${floor}, 0) || a[o + 1] !== T.shown(i, lv, ${floor}, 1) || a[o + 2] !== T.shown(i, lv, ${floor}, 2) || a[o + 3] !== 255) bad++;
      }
      const e = gl.getError(); r.setFloor(0); r.setScreen(keep);
      return JSON.stringify({ bad, w, h, e, planeOn: !!d.plane });
    })()`));
    check(res.bad === 0 && res.e === 0 && res.planeOn, 'FX off byte-exact on the page canvas with the plane: ' + tag + ' (' + res.w + 'x' + res.h + ', ' + res.bad + ' bad)');
  }
  await exactPlane('the real module scene, backlight 30', 'T2.fb()', 'T2.disp()', 0);
  await exactPlane('the real module scene, backlight 30, floor 55', 'T2.fb()', 'T2.disp()', 55);
  for (const lv of [100, 60, 30]) {
    const b64 = frames.home_night.toString('base64');
    await exactPlane('HOMEFIRE night + fire plane, backlight ' + lv, `T.fb('${b64}')`,
      `(function () { const f = T.fb('${b64}'), pl = new Uint8Array(23040).fill(255); for (let i = 0; i < 23040; i++) if (f[i] >= 9 && f[i] <= 14) pl[i] = 100; return { level: ${lv}, plane: pl }; })()`, 0);
  }
  // FX on with the plane: no GL error, and the 2D path equals the LUT with the plane
  const fxp = JSON.parse(await b.ev(`(function () {
    const out = {};
    for (const sc of ['soft', 'glow', 'crisp']) {
      const r = T.mk(3); r.setScreen(sc); r.draw(T2.fb(), T2.disp());
      out[sc] = r.gl.getError(); out['ok' + sc] = !!(r.status() && r.status().bloomOk); r.canvas.remove();
    }
    return JSON.stringify(out);
  })()`));
  check(fxp.soft === 0 && fxp.glow === 0 && fxp.crisp === 0 && fxp.oksoft && fxp.okglow, 'FX on with the plane: no GL error, FBOs complete (' + JSON.stringify(fxp) + ')');
  // screenshots of the real page running that cart: each look, dpr 1 and 3, and a 375 px phone
  async function shotC(tag, dpr, w, h, mobile) {
    for (const sc of ['off', 'soft', 'glow']) {
      await setPrefs({ cart: 'last_ember', screen: sc, floor: 0 });
      await load(URL0, dpr, w, h, mobile);
      await b.ev(`(function () { const M = EP.App.M, bytes = new TextEncoder().encode(${JSON.stringify(cartSrc)}), p = M._ec_src_buffer(bytes.length); M.HEAPU8.set(bytes, p); M._ec_load(bytes.length, 1); })()`);
      await sleep(900);
      const lvl = await b.ev('EP.App.renderer().shown');
      check(lvl === 30, tag + ' ' + sc + ': the page shows the cart\'s backlight (' + lvl + ')');
      check(await b.ev("!document.getElementById('blChip').hidden") === false, tag + ' ' + sc + ': no backlight chip at 30');
      const errs2 = b.logs().filter((l) => /^(error|EXC)/.test(l));
      check(errs2.length === 0, tag + ' ' + sc + ': no console errors ' + (errs2[0] || ''));
      const clip = await b.ev('(function(){var r=document.getElementById("screenWell").getBoundingClientRect();return {x:r.x,y:r.y,width:r.width,height:r.height};})()');
      await b.shot(path.join(shots, 'C_' + tag + '_lamp_' + sc + '.png'));
      await b.shot(path.join(shots, 'C_' + tag + '_lamp_' + sc + '_screen.png'), clip);
    }
  }
  await shotC('dpr1', 1, 1280, 900, false);
  await shotC('dpr3', 3, 1280, 900, false);
  await shotC('phone375', 3, 375, 812, true);
  // the same cart without the plane (backlight only), for the before/after
  await setPrefs({ cart: 'last_ember', screen: 'soft', floor: 0 });
  await load(URL0, 3, 1280, 900, false);
  await b.ev(`(function () { const M = EP.App.M, src = ${JSON.stringify(cartSrc.replace(/light\(100\);|light\(60\);/g, 'light(-1);'))}, bytes = new TextEncoder().encode(src), p = M._ec_src_buffer(bytes.length); M.HEAPU8.set(bytes, p); M._ec_load(bytes.length, 1); })()`);
  await sleep(900);
  {
    const clip = await b.ev('(function(){var r=document.getElementById("screenWell").getBoundingClientRect();return {x:r.x,y:r.y,width:r.width,height:r.height};})()');
    await b.shot(path.join(shots, 'C_dpr3_lamp_soft_noplane_screen.png'), clip);
  }
  // the no-webgl 2D path with the plane
  await setPrefs({ cart: 'last_ember', screen: 'off', floor: 0 });
  await load(URL0 + '?nogl=c#no-webgl', 1, 1280, 900, false);
  const two2 = JSON.parse(await b.ev(`(function () {
    const M = EP.App.M, bytes = new TextEncoder().encode(${JSON.stringify(cartSrc)}), p = M._ec_src_buffer(bytes.length); M.HEAPU8.set(bytes, p); M._ec_load(bytes.length, 1); M._ec_tick(0);
    const r = EP.App.renderer(), c = r.canvas, ctx = c.getContext('2d');
    const q = M._ec_display(), lv = M.HEAPU8[q + 1], on = M.HEAPU8[q + 2], lq = M._ec_light_plane();
    const plane = M.HEAPU8.slice(lq, lq + 23040), fbq = M._ec_framebuffer(), fb = M.HEAPU8.slice(fbq, fbq + 23040);
    const pal = M.HEAPU8.slice(M._ec_palette_rgba(), M._ec_palette_rgba() + 64);
    const L = EPD.buildLut(pal, EPD_PRESETS.presets.soft, 0);
    r.draw(fb, { level: lv, plane: on ? plane : null });
    const d = ctx.getImageData(0, 0, 160, 144).data;
    let bad = 0;
    for (let i = 0; i < 23040; i++) { const l = ((plane[i] > 100 ? lv : plane[i]) * 16 + (fb[i] & 15)) * 4; if (d[i * 4] !== L[l] || d[i * 4 + 1] !== L[l + 1] || d[i * 4 + 2] !== L[l + 2]) bad++; }
    return JSON.stringify({ bad, lv, on });
  })()`));
  check(!(await b.ev('EP.App.state.isGL')) && two2.bad === 0 && two2.on === 1, '2D path with the plane equals the LUT at each pixel\'s own level (bad ' + two2.bad + ', level ' + two2.lv + ')');
  await b.shot(path.join(shots, 'C_no-webgl_lamp_off.png'));
  const errs = b.logs().filter((l) => /^(error|EXC)/.test(l));
  check(errs.length === 0, 'no console errors in the whole run ' + (errs[0] || ''));
} finally { b.close(); srv.close(); }
console.log(fails ? 'page_check: ' + fails + ' FAILED' : 'page_check: PASS');
process.exit(fails ? 1 : 0);
