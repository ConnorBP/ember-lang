// node page_check.mjs : drives the REAL console page (web/console/index.html) in chrome-headless-shell over CDP.
//   HS=/path/to/chrome-headless-shell OUT=/some/dir [PORT=9541 DBG=9543] node tools/display/gl/page_check.mjs [repo_root]
// Serves the repo on a local port (PORT, default 9541; the browser's debugging port is DBG), then:
//   - every preset renders on the real page with the real module (FBOs complete, no console errors), screenshots at
//     dpr 1 and 3 and a 375 px phone layout (OUT/shots/A_*.png);
//   - screen=off readPixels on the page's OWN canvas is byte-exact vs an independent (P * level + 50) / 100 formula over the
//     raw ec_palette_rgba bytes, at backlight 100, 60 and 30 (a HOMEFIRE night frame);
//   - flashes do not bloom: with every index that blooms replaced, bloom on and off are byte-identical;
//   - readPixels of Soft / Crisp / Glow at backlight 100 and 60 are dumped to OUT/gl/*.rgb for compare_page.py (vs ref.py);
//   - the #no-webgl path shows the backlight (2D LUT) and the same bytes as GL off;
//   - the cell grid (#no-webgl and GL), read back from screenshots in browsers started at a real dpr of 1, 2, 2.625 and 3:
//     every cell s device pixels wide and high, one line on its first device column and row, nowhere else; the same with
//     the screen on a half device pixel; and under DevTools' emulated dpr 3, the lines on the first column of each cell;
//   - C: the real module's backlight() and light() reach the block and the plane; FX off with the plane is byte-exact vs the
//     LUT (the real scene and a HOMEFIRE night frame at 100/60/30); the 2D path honours the plane; screenshots OUT/shots/C_*.png;
//   - Calm (slew, rising-flash limiter), the quality ladder, redraw-on-change and the #mock-bl sweep;
//   - the ladder's resets on a page renderer: a trial draws without bloom; a relayout at the same scale, the floor, Calm
//     and a new palette keep what it learned; a new scale, a preset change and a context loss (WEBGL_lose_context) reset it;
//   - the ladder on the real page, with a rAF hook that hands the app a virtual time (k vsyncs per callback, k by level):
//     a 30 Hz display with cheap GPU work stays at level 0 after one reverted trial over 60 s of frames, a cart switch
//     keeps that (and forgives a give-up), a tab hidden and shown again forgives, and a preset change resets it; a slow GPU with a flat bloom cost ends at level 2, one where level 1 is
//     enough at 1; 60 Hz never trials. The machine's own rAF is printed as an observation, not checked;
//   - three cold loads on the machine's own rAF (no virtual clock): 300 counted intervals each go to OUT/cold_N.json, the
//     ladder's tried count and trimmed-mean window are reported, and each recording is replayed through createLadder
//     (that replay is checked against an independent scan; the live numbers are not, the machine is loaded).
// Prints one line per check and exits 1 on a failure.
import http from 'node:http';
import fs from 'node:fs';
import path from 'node:path';
import { launch, sleep } from './cdp.mjs';
import { decodePng } from './png.mjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..', '..'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
const PORT = +(process.env.PORT || 9541), DBG = +(process.env.DBG || 9543);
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

// ---------------------------------------------------------------- the cell grid, read back on device pixels
// A cart of 1-game-pixel stripes (vertical, then horizontal), on the #no-webgl path and on GL. The screenshot (device
// pixels) with the grid hidden (2D: the grid canvas and the vignette hidden; GL: the look off) gives each cell's device
// columns (rows); with it shown, the grid must darken the first device column (row) of every cell by the shader's
// factor against its neighbours, and nothing else.
//   - Real dpr (a browser per ratio, --force-device-scale-factor): every cell exactly s device px. dpr 1 reaches scale
//     3 (the grid's minimum) only in a wider shell. 'half' puts the screen on a half device pixel (a stack margin).
//   - Emulated dpr 3 (Emulation.deviceScaleFactor, which the checks above use): it snaps boxes in CSS px and then
//     scales the page, so a canvas whose box is not whole CSS px is resampled (1120 device px drawn into 1122, cells
//     7 or 8 wide). No page can undo that; the grid must still sit on the first column (row) of each cell as drawn.
async function gridRun(g, dpr, w, h, sw, path2d, half, emulated) {
  const STRIPES = (dir) => '@on_tick\nfn tick() {\n    cls(15);\n    color(7);\n    let mut i: i64 = 1;\n    while (i < ' + (dir === 'v' ? 160 : 144) + ') {\n        ' +
    (dir === 'v' ? 'rect(i, 0, 1, 144);' : 'rect(0, i, 160, 1);') + '\n        i += 2;\n    }\n}\n';
  const lum = (im, x, y) => { const o = (y * im.w + x) * 3; return im.px[o] + im.px[o + 1] + im.px[o + 2]; };
  const grab = async () => decodePng(Buffer.from((await g.send('Page.captureScreenshot', { format: 'png' })).result.data, 'base64'));
  const tag = (path2d ? 'no-webgl' : 'GL') + ' grid at ' + (emulated ? 'emulated ' : '') + 'dpr ' + dpr + ' (' + w + 'x' + h + (sw ? ', shell ' + sw : '') + (half ? ', on a half pixel' : '');
  await g.send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: emulated ? dpr : 0, mobile: w < 600 });
  await g.nav(URL0 + '?first=1');
  await g.ev("localStorage.setItem('ember-pocket:v1:prefs', JSON.stringify({ cart: 'last_ember', screen: 'soft', floor: 0 }))");
  await g.nav(URL0 + '?grid=' + dpr + (path2d ? '#no-webgl' : ''));
  for (let i = 0; i < 200; i++) { if (await g.ev('!!(window.EP && EP.App && EP.App.state.loaded)')) break; await sleep(100); }
  await sleep(400);
  if (sw) { await g.ev("document.querySelector('.shell').style.setProperty('--sw', '" + sw + "px')"); await sleep(400); }
  if (half) {                       // the screen's device origin onto x.5, y.5 exactly (a margin moves a centred box by half)
    await g.ev(`(function () { const st = document.getElementById('stack'), d = devicePixelRatio; let mx = 0, my = 0;
      for (let i = 0; i < 6; i++) {
        const r = EP.App.renderer().canvas.getBoundingClientRect(), fx = r.left * d, fy = r.top * d;
        const ex = Math.floor(fx) + 0.5 - fx, ey = Math.floor(fy) + 0.5 - fy;
        if (Math.abs(ex) < 1e-6 && Math.abs(ey) < 1e-6) break;
        mx += 2 * (ex < 0 ? ex + 1 : ex); my += 2 * (ey < 0 ? ey + 1 : ey);
        st.style.marginLeft = (mx / d) + 'px'; st.style.marginTop = (my / d) + 'px';
      } })()`);
    await sleep(300);
  }
  const hide = (v) => g.ev(path2d ? "document.querySelectorAll('#stack .fx-grid, #fxOverlay').forEach(function (e) { e.style.visibility = '" + (v ? 'hidden' : '') + "'; })"
    : "EP.App.renderer().setScreen('" + (v ? 'off' : 'soft') + "')");
  for (const dir of ['v', 'h']) {
    const rc = await g.ev(`(function () { const M = EP.App.M, e = new TextEncoder().encode(${JSON.stringify(STRIPES(dir))});
      M.HEAPU8.set(e, M._ec_src_buffer(e.length)); return M._ec_load(e.length, 1); })()`);
    await sleep(700);
    const info = JSON.parse(await g.ev(`(function () { const r = EP.App.renderer(), c = r.canvas.getBoundingClientRect(), d = devicePixelRatio;
      return JSON.stringify({ x: c.left * d, y: c.top * d, w: c.width * d, isGL: r.isGL, dpr: d }); })()`));
    const B = await grab();
    await hide(true); await sleep(300);
    const A = await grab();
    await hide(false); await sleep(200);
    const s = Math.round(info.w / 160), N = dir === 'v' ? 160 : 144, ON = dir === 'v' ? 144 : 160;
    const ge = await g.ev('EPD.gapEff(EPD_PRESETS.presets.soft.gap, ' + s + ')'), want = Math.sqrt(1 - ge);
    const val = (im, a, o) => dir === 'v' ? lum(im, a, o) : lum(im, o, a);     // a: across the stripes, o: along them
    const lo = Math.round(dir === 'v' ? info.x : info.y), olo = Math.round(dir === 'v' ? info.y : info.x);
    const omid = olo + Math.floor((ON / 2) * s + s / 2);
    // the cells: the runs of the two stripe colours across the middle of the grid-hidden shot
    const c0 = val(A, lo + (s >> 1), omid), c1 = val(A, lo + s + (s >> 1), omid), runs = [];
    for (let a = lo - 4, st = -1; a <= lo + N * s + 6; a++) {
      const v = val(A, a, omid), inRun = v === c0 || v === c1;
      if (st >= 0 && (!inRun || v !== val(A, a - 1, omid))) { runs.push([st, a - st]); st = -1; }
      if (inRun && st < 0) st = a;
    }
    const starts = new Set(runs.map((r) => r[0])), first = runs.length ? runs[0][0] : lo, end = runs.length ? runs[runs.length - 1][0] + runs[runs.length - 1][1] : lo;
    // the lines: per device column (row), the median over the stripe of shown / hidden, against its on-screen
    // neighbours (the vignette changes slowly)
    const f = new Map();
    for (let a = first - 3; a < end + 3; a++) {
      const r = [];
      for (let o = olo + 2; o < olo + ON * s - 2; o++) r.push(val(B, a, o) / Math.max(1, val(A, a, o)));
      r.sort((p, q) => p - q);
      f.set(a, r[r.length >> 1]);
    }
    const ref = (a) => a >= first && a < end ? f.get(a) : 0;
    let onFirst = 0, elsewhere = 0, weak = 0;
    const away = [];
    for (let a = first - 2; a < end + 2; a++) {
      const q = f.get(a) / (Math.max(ref(a - 1), ref(a + 1)) || 1), dark = q < (1 + want) / 2;
      if (dark && starts.has(a)) { onFirst++; if (Math.abs(q - want) > 0.03) weak++; } else if (dark) { elsewhere++; away.push([a - first, +q.toFixed(3)]); }
    }
    const widths = new Set(runs.map((r) => r[1])), okW = [...widths].every((x) => x === s || (emulated && x === s + 1));
    const odd = runs.map((r, k) => [k, r[0] - first, r[1]]).filter((r) => r[2] !== s);
    if (odd.length || elsewhere) console.log('     cells not ' + s + ' wide [index, offset, width]: ' + JSON.stringify(odd.slice(0, 8)) + '; lines elsewhere at ' + JSON.stringify(away.slice(0, 8)));
    check(rc === 0 && info.dpr === dpr && info.isGL === !path2d && runs.length === N && okW && onFirst === N && elsewhere === 0 && weak === 0,
      tag + ', scale ' + s + ', origin ' + (+info.x.toFixed(3)) + ',' + (+info.y.toFixed(3)) + ') ' + (dir === 'v' ? 'columns' : 'rows') + ': ' + runs.length + ' cells ' +
      [...widths].join('/') + ' wide, a line on the first device ' + (dir === 'v' ? 'column' : 'row') + ' of ' + onFirst + ', ' + elsewhere + ' elsewhere, ' + weak + ' off the factor ' + want.toFixed(3));
  }
  if (dpr === 3 && !half) await g.shot(path.join(shots, 'A_grid_' + (path2d ? 'no-webgl' : 'gl') + (emulated ? '_emulated' : '') + '_dpr3_stripes.png'));
  const errs = g.logs().filter((l) => /^(error|EXC)/.test(l));
  check(errs.length === 0, tag + '): no console errors ' + (errs[0] || ''));
}
async function gridChecks() {
  const real = [[1, 2200, 1900, 1150], [2, 1280, 900], [2, 1100, 850], [2.625, 412, 915], [3, 1280, 900]];
  for (const [dpr, w, h, sw] of real) {
    const g = await launch(path.join(OUT, '.profile_grid'), DBG, ['--force-device-scale-factor=' + dpr]);
    try {
      for (const path2d of [true, false]) await gridRun(g, dpr, w, h, sw, path2d, false, false);
      if (dpr === 3 || dpr === 2.625) for (const path2d of [true, false]) await gridRun(g, dpr, w, h, sw, path2d, true, false);
    } finally { g.close(); await sleep(300); }
  }
  const g = await launch(path.join(OUT, '.profile_grid'), DBG);
  try { await gridRun(g, 3, 1280, 900, 0, true, false, true); } finally { g.close(); await sleep(300); }
}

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
        const label = await b.ev("document.getElementById('btnFx').getAttribute('aria-label')");
        const text = await b.ev("document.getElementById('btnFx').textContent");
        check(text === 'Screen' && label === 'Screen: ' + { off: 'Off', crisp: 'Crisp', soft: 'Soft LCD', glow: 'Warm glow' }[sc], tag + ' ' + cart + ' ' + sc + ': button reads "' + text + '", named "' + label + '"');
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
        let t = 1000; r.frame(t, true);                     // the ladder to its last step: 60 warm-up frames, a slow window, a fast trial,
        for (let i = 0; i < 60; i++) { t += 16.7; r.frame(t, true); }   // a slow check (kept), and a slow refine (level 1 gains nothing)
        for (const d of [50, 16.7, 50, 50]) for (let i = 0; i < 30; i++) { t += d; r.frame(t, true); }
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
    // the ladder (spec 8) on a page renderer, fed frame by frame; status().ladder shows its state. cost(level) is the
    // interval after a frame at that level, so the renderer's own level changes drive the trace.
    r.setScreen('soft'); let t = 1000; r.frame(t, true);
    const run = (n, cost, drew) => { for (let i = 0; i < n; i++) { t += typeof cost === 'function' ? cost(r.ladder) : cost; r.frame(t, drew === undefined ? true : drew); } return r.status().ladder; };
    out.fast = run(300, 16.7);
    out.l5 = run(5, 33.3); out.l6 = run(1, 33.3); out.l6gl = r.gl.getError();     // (the 300 fast frames were the warm-up) 33.3 ms is no hitch (under 2.5 x the median), so the mean passes 20 ms on the 6th slow frame
    out.rev = run(60, 33.3);                                       // the trial (30), then the check back at level 0 (30)
    out.skip = (run(100, 33.3, false), r.status().ladder);         // a frame's interval is the one up to the next rAF
    r.setScreen('glow'); out.reset = r.status().ladder;
    out.flat = run(400, (l) => [33.3, 33.3, 16.7][l]);
    r.setScreen('soft'); out.lvl1 = run(400, (l) => [33.3, 16.7, 16.7][l]);
    out.glErr = r.gl.getError(); r.canvas.remove();
    return JSON.stringify(out);
  })()`));
  check(calm.redrawSame === false && calm.redrawChanged === true, 'redraw-on-change: an unchanged frame is not presented, a changed one is');
  check(calm.g0 === 1 && calm.gains[0] < 1 && calm.gains[0] > 0, 'Calm limiter: a dark to bright cut takes gain ' + calm.gains[0].toFixed(3));
  check(calm.gains.every((g, i) => i === 0 || g >= calm.gains[i - 1]) && calm.gains[calm.gains.length - 1] === 1, 'Calm limiter: the gain recovers monotonically to 1 in ' + (calm.gains.findIndex((g) => g === 1)) + ' frames');
  check(calm.calmStillDrawing === false && calm.gainOff === 1, 'Calm settles to no drawing; Calm off restores gain 1');
  check(calm.slew.join() === '92,84,76,68,60,52,44,36,30,30,30,30', 'Calm slew is 8 per presented frame: ' + calm.slew.join(','));
  const L = calm;
  check(L.fast.level === 0 && L.fast.tried === 0 && L.fast.counted === 300 && L.l5.state === 'watch' && L.l6.state === 'trial' && L.l6.level === 2 && L.l6gl === 0,
    'ladder: 60 Hz never trials; after 300 fast frames the 30-frame mean (33.3 ms is no hitch, nothing dropped) passes 20 ms on the 6th 33.3 ms frame and a trial drops the bloom (level 2)');
  check(L.rev.level === 0 && L.rev.state === 'watch' && L.rev.reverted === 1 && Math.abs(L.rev.F - 33.3) < 1e-6 && L.l6.base > 20 && L.l6.base < 22 && L.rev.wait === 600 && L.rev.backoff === 1200 &&
    L.skip.counted === L.rev.counted + 1 && L.skip.wait === 599,
    'ladder: a trial without gain (b = c) is checked at level 0, restores it, learns F = the check mean (' + (+L.rev.F.toFixed(2)) + ' ms; the base was ' + (+L.l6.base.toFixed(2)) + ') and backs off 600 counted frames; of 100 frames not presented only the first counts (it closes the last presented one)');
  check(L.reset.level === 0 && L.reset.tried === 0 && L.reset.F === 0 && L.reset.wait === 0 && L.reset.counted === 0, 'ladder: a preset change resets it');
  check(L.flat.level === 2 && L.flat.state === 'watch' && L.flat.tried === 1 && L.flat.kept === 1 && L.flat.refined === 0 && L.lvl1.level === 1 && L.lvl1.tried === 1 && L.lvl1.refined === 1,
    'ladder: a slow GPU with a flat bloom cost ends at level 2 (refine goes back), one where level 1 is enough ends at 1: ' + JSON.stringify({ flat: L.flat.level, lvl1: L.lvl1.level }));
  check(calm.glErr === 0, 'no GL error after the Calm and ladder runs');

  // ---------------------------------------------------------------- the ladder's resets on a page renderer
  // A steady 30 Hz trace with cheap GPU work: one trial (whose frame shows bloom off), F learned, then what resets it.
  const rs = JSON.parse(await b.ev(`(async function () {
    const out = {}, f = T.fb('${frames.home_night.toString('base64')}'), q = T.mk(3);
    const wait = (ms) => new Promise((res) => setTimeout(res, ms));
    q.setScreen('soft'); q.draw(f);
    const p0 = T.px(q);
    let u = 5000; q.frame(u, true);
    const run = (n, d) => { for (let i = 0; i < n; i++) { u += d; q.frame(u, true); } return q.status().ladder; };
    out.w29 = run(60 + 29, 33.3); out.w30 = run(1, 33.3); out.trialPx = T.px(q) !== p0;
    out.mid = run(30, 33.3); out.midPx = T.px(q) === p0;           // the trial ends: the check runs at level 0 (the full look again)
    out.rev = run(30, 33.3); out.revPx = T.px(q) === p0;
    out.min1 = run(1650, 33.3);                                     // 60 s of 30 Hz frames in all
    q.resize(160 * 3 + 40, 144 * 3 + 40); q.setFloor(55); q.setFloor(0); q.setCalm(true); q.setCalm(false);
    q.setPalette(T.pal); q.draw(f); q.draw(f, { level: 60, plane: null }); q.setScreen('soft');
    out.kept = run(300, 33.3);                                      // a relayout at the same scale, floor, Calm, a cart switch's palette and frames
    q.resize(160 * 4, 144 * 4); out.scale = q.status().ladder;
    run(60, 33.3); q.setScreen('glow'); out.preset = q.status().ladder;
    run(150, 33.3);
    const gl = q.gl, ext = gl.getExtension('WEBGL_lose_context'), cv = q.canvas;
    // the event itself, after the renderer's own listener (added first, in create), resolved in the next task: Chrome
    // takes the lost event's preventDefault (which allows a restore) only once its dispatch is over. The 10 s race only
    // guards a hang.
    const on = (type) => Promise.race([new Promise((res) => cv.addEventListener(type, () => setTimeout(() => res(type), 0), { once: true })), wait(10000).then(() => 'none')]);
    out.learned = q.status().ladder;
    const lost = on('webglcontextlost'); ext.loseContext(); out.lostEvt = await lost;
    out.lost = Object.assign({ isGL: q.isGL }, q.status().ladder);
    run(60, 33.3); out.lost2d = q.status().ladder;                  // the 2D path does not feed it
    const back = on('webglcontextrestored'); ext.restoreContext(); out.restoredEvt = await back;
    out.restored = Object.assign({ isGL: q.isGL }, q.status().ladder);
    out.relearn = run(150, 33.3);
    out.glErr = q.gl ? q.gl.getError() : -1; q.canvas.remove();
    return JSON.stringify(out);
  })()`));
  const near = (a, x) => Math.abs(a - x) < 1e-6;
  check(rs.w29.state === 'watch' && rs.w30.state === 'trial' && rs.w30.level === 2 && rs.trialPx && rs.mid.state === 'check' && rs.mid.level === 0 && rs.midPx && rs.rev.level === 0 && rs.rev.state === 'watch' && rs.revPx && near(rs.rev.F, 33.3) && rs.rev.wait === 600,
    'ladder, 30 Hz: the trial starts on the 30th frame after the 60 of warm-up and draws without bloom, the check draws the full look again and, 30 frames later, learns F = 33.3 ms');
  check(rs.min1.counted === 1800 && rs.min1.tried === 1 && rs.min1.level === 0 && near(rs.min1.T, 1.25 * 33.3), 'ladder, 30 Hz: one trial in 60 s of frames, T = ' + (+rs.min1.T.toFixed(3)) + ' ms after it');
  check(rs.kept.tried === 1 && near(rs.kept.F, 33.3) && rs.kept.counted === 2100, 'ladder: a relayout at the same scale, the floor, Calm, a new palette and the same preset keep what it learned');
  check(rs.scale.F === 0 && rs.scale.tried === 0 && rs.scale.counted === 0 && rs.preset.F === 0 && rs.preset.tried === 0 && rs.preset.counted === 0,
    'ladder: a new scale and a preset change reset it');
  check(rs.lostEvt === 'webglcontextlost' && rs.restoredEvt === 'webglcontextrestored' && rs.learned.tried === 1 && rs.lost.isGL === false && rs.lost.F === 0 && rs.lost.tried === 0 && rs.lost2d.counted === 0 &&
    rs.restored.isGL === true && rs.restored.counted === 0 && rs.relearn.tried === 1 && near(rs.relearn.F, 33.3) && rs.glErr === 0,
    'ladder: a context loss resets it (and the 2D path does not feed it); after the restore it learns again: ' + JSON.stringify({ lost: rs.lost.isGL, restored: rs.restored.isGL }));

  // ---------------------------------------------------------------- the ladder on the real page
  // The real app loop and its real rAF, with a hook that hands the app a virtual rAF time: each callback is k vsyncs of
  // 1000/60 ms after the last, k = K[the renderer's ladder level]. So the trace the ladder sees is exact whatever the
  // machine's load ("the GPU" answers each level change at once). If real time gets 200 ms ahead of the virtual clock,
  // the clock jumps 300 ms past it: one interval over 250 ms, which the ladder does not count.
  //   hz30  [2, 2, 2]  a 30 Hz display, cheap GPU work       flat  [2, 2, 1]  a slow GPU with a flat bloom cost
  //   lvl1  [2, 1, 1]  a slow GPU where level 1 is enough      hz60  [1, 1, 1]  a 60 Hz display
  // 'real' (no hook) is an observation of this machine's own rAF, printed and not checked.
  {
    const HOOK = (K) => `(() => {
      const K = ${JSON.stringify(K)}, VS = 1000 / 60, raf = window.requestAnimationFrame.bind(window);
      let vt = 0;
      window.requestAnimationFrame = (cb) => {
        const r = window.EP && EP.App && EP.App.renderer && EP.App.renderer(), k = K[r && r.screen !== 'off' ? r.ladder : 0];
        return raf((now) => { vt = !vt || now - vt > 200 ? now + 300 : vt + k * VS; cb(vt); });
      };
    })();`;
    const MODES = { hz30: [[2, 2, 2], 1800], flat: [[2, 2, 1], 600], lvl1: [[2, 1, 1], 600], hz60: [[1, 1, 1], 1800], real: [null, 600] };
    const lad = async () => JSON.parse(await b.ev(`JSON.stringify(Object.assign({ isGL: EP.App.state.isGL, cart: EP.App.state.cartId, screen: EP.App.renderer().screen }, EP.App.renderer().status().ladder))`));
    const until = async (cond, secs) => { let st = await lad(); for (let i = 0; i < secs * 10 && !cond(st); i++) { await sleep(100); st = await lad(); } return st; };
    const real = {};
    for (const mode of Object.keys(MODES)) {
      const [K, need] = MODES[mode];
      await setPrefs({ cart: 'last_ember', screen: 'soft', floor: 0 });
      const id = K ? (await b.send('Page.addScriptToEvaluateOnNewDocument', { source: HOOK(K) })).result.identifier : null;
      await load(URL0 + '?ladder=' + mode, 1, 1280, 900, false);
      const seen = [];
      const st = await until((s) => { seen.push(s.level); return s.counted >= need; }, 240);
      real[mode] = st;
      if (mode === 'hz30') {                                         // then a cart switch (no reset), then a preset change (a reset)
        await b.ev("(function(){var s=document.getElementById('cartPick'); s.value='homefire'; s.dispatchEvent(new Event('change'));})()");
        real.hz30cart = await until((s) => s.counted >= st.counted + 300, 120);
        real.hz30vis = JSON.parse(await b.ev(`(function () {                // the tab hidden, then visible again (a faked visibilityState + the event)
          let vs = 'visible'; Object.defineProperty(document, 'visibilityState', { configurable: true, get: () => vs });
          vs = 'hidden'; document.dispatchEvent(new Event('visibilitychange'));
          const hid = EP.App.renderer().status().ladder.forgave;
          vs = 'visible'; document.dispatchEvent(new Event('visibilitychange'));
          return JSON.stringify(Object.assign({ whileHidden: hid }, EP.App.renderer().status().ladder)); })()`));
        real.hz30preset = JSON.parse(await b.ev(`(function () {
          const i = document.querySelector('input[name=scr][value=glow]'); i.click();
          return JSON.stringify(Object.assign({ screen: EP.App.renderer().screen }, EP.App.renderer().status().ladder)); })()`));
        real.hz30again = await until((s) => s.counted >= 300, 120);
      }
      real[mode].seen = seen.join('').replace(/(.)\1+/g, '$1');
      if (id) await b.send('Page.removeScriptToEvaluateOnNewDocument', { identifier: id });
      console.log('     ladder ' + mode + ': ' + JSON.stringify(real[mode]));
    }
    const brief = (s) => JSON.stringify({ level: s.level, state: s.state, F: +(+s.F).toFixed(2), tried: s.tried, kept: s.kept, reverted: s.reverted, refined: s.refined, counted: s.counted });
    const r30 = real.hz30, rc = real.hz30cart, rv = real.hz30vis, rp = real.hz30preset, ra = real.hz30again, rf = real.flat, r1 = real.lvl1, r60 = real.hz60;
    check(r30.isGL && r30.counted >= 1800 && r30.level === 0 && r30.tried === 1 && r30.reverted === 1 && r30.failedRun === 1 && near(r30.F, 2000 / 60),
      'real page, 30 Hz display, cheap GPU: level 0 after 60 s of frames (' + r30.counted + '), one reverted trial, F = ' + (+r30.F.toFixed(2)) + ' ms: ' + brief(r30));
    check(rc.cart === 'homefire' && rc.level === 0 && rc.tried === 1 && near(rc.F, 2000 / 60) && rc.counted >= r30.counted + 300,
      'real page, 30 Hz: a cart switch keeps what the ladder learned, and 300 more frames bring no trial: ' + brief(rc));
    check(rc.forgave === 'cart' && rc.failedRun === 0 && rv.whileHidden === 'cart' && rv.forgave === 'visible' && rv.failedRun === 0 && rv.tried === 1 && near(rv.F, 2000 / 60),
      'real page: the cart switch forgave (reason cart, failedRun 1 -> 0), hiding the tab does not, showing it again does (reason visible); nothing else changed: ' + brief(rv));
    check(rp.screen === 'glow' && rp.F === 0 && rp.tried === 0 && rp.counted === 0 && ra.tried === 1 && ra.level === 0 && near(ra.F, 2000 / 60),
      'real page, 30 Hz: a preset change in the picker resets it, and it learns the rate again with one trial: ' + brief(ra));
    check(rf.isGL && rf.level === 2 && rf.state === 'watch' && rf.tried === 1 && rf.kept === 1 && rf.refined === 0 && rf.probes === 0,
      'real page, a slow GPU with a flat bloom cost: one trial, refine goes back, ends at level 2 (levels polled: ' + rf.seen + '): ' + brief(rf));
    check(r1.isGL && r1.level === 1 && r1.state === 'watch' && r1.tried === 1 && r1.kept === 1 && r1.refined === 1 && r1.probes === 0,
      'real page, a slow GPU where level 1 is enough: one trial, refine keeps level 1 (levels polled: ' + r1.seen + '): ' + brief(r1));
    check(r60.isGL && r60.counted >= 1800 && r60.level === 0 && r60.tried === 0, 'real page, 60 Hz: never a trial in ' + r60.counted + ' frames');
    console.log('     (observation, not a check) real rAF, no hook: ' + brief(real.real) + ' mean ' + (+(+real.real.mean).toFixed(2)) + ' ms');
    const errs = b.logs().filter((l) => /^(error|EXC)/.test(l));
    check(errs.length === 0, 'ladder runs: no console errors ' + (errs[0] || ''));
  }

  // ---------------------------------------------------------------- the ladder on cold loads (the real rAF, no virtual clock)
  // Three loads of the real page with the machine's own timing. A hook on the renderer's frame() records the intervals the
  // ladder is fed (what it counts: the interval after a presented frame, 0 < d <= 250), 300 per load, into OUT/cold_N.json.
  // REPORTED, not checked, because the machine is loaded: ladder.tried and the trimmed-mean window (the 30 counted
  // intervals without up to 3 hitches: the largest, each over 2.5 x the median). What is checked is deterministic: each recording, replayed through a fresh
  // createLadder, trials exactly when an independent scan finds a post-warm-up window whose trimmed mean is over 20 ms.
  {
    const REC = `(() => {
      const raf = window.requestAnimationFrame.bind(window); window.__log = []; let wrapped = false;
      window.requestAnimationFrame = (cb) => raf((t) => {
        const r = window.EP && EP.App && EP.App.renderer && EP.App.renderer();
        if (r && !wrapped) { wrapped = true; const f = r.frame; r.frame = function (now, drew) { f(now, drew); const s = r.status().ladder; window.__log.push([now, s.counted]); }; }
        cb(t);
      });
    })();`;
    const trimmed = (a) => {                                      // the v3.1 statistic: drop up to 3 of the largest, each over 2.5 x the median
      const q = [...a].sort((x, y) => x - y), med = (q[(q.length - 1) >> 1] + q[q.length >> 1]) / 2;
      let k = q.length; while (k > q.length - 3 && q[k - 1] > 2.5 * med) k--;
      return q.slice(0, k).reduce((p, c) => p + c, 0) / k;
    };
    const lad = async () => JSON.parse(await b.ev(`JSON.stringify(Object.assign({ isGL: EP.App.state.isGL }, EP.App.renderer().status().ladder))`));
    const cold = [];
    for (let run = 1; run <= 3; run++) {
      await setPrefs({ cart: 'last_ember', screen: 'soft', floor: 0 });
      const id = (await b.send('Page.addScriptToEvaluateOnNewDocument', { source: REC })).result.identifier;
      await load(URL0 + '?cold=' + run, 1, 1280, 900, false);
      for (let i = 0; i < 1200 && (await b.ev('window.__log && window.__log.length ? window.__log[window.__log.length - 1][1] : 0')) < 300; i++) await sleep(100);
      const st = await lad();
      const log = JSON.parse(await b.ev('JSON.stringify(window.__log)'));
      await b.send('Page.removeScriptToEvaluateOnNewDocument', { identifier: id });
      let fed = [];                                                 // the counted intervals since the last reset of the ladder
      for (let i = 1; i < log.length; i++) {
        if (log[i][1] < log[i - 1][1]) fed = [];
        if (log[i][1] !== log[i - 1][1] && log[i][1] >= 1) fed.push(+(log[i][0] - log[i - 1][0]).toFixed(2));
      }
      fed = fed.slice(0, 300);
      fs.writeFileSync(path.join(OUT, 'cold_' + run + '.json'), JSON.stringify(fed));
      const rp = JSON.parse(await b.ev(`(function () {
        const L = EP.Render.createLadder(EP.Render.ladderLevels(EPD_PRESETS.presets.soft)), v = ${JSON.stringify(fed)}, first = [];
        for (let i = 0; i < v.length; i++) { const t = L.status().tried; L.frame(v[i], true); if (L.status().tried > t && !first.length) first.push(L.status().counted); }
        return JSON.stringify({ tried: L.status().tried, first: first[0] || 0 });
      })()`));
      let scan = 0;                                                 // the first counted index whose window (after 60 of warm-up) trims to over 20 ms
      for (let j = 60 + 29; j < fed.length && !scan; j++) if (trimmed(fed.slice(j - 29, j + 1)) > 20) scan = j + 1;
      cold.push({ run, st, fed: fed.length, scan, rp });
      console.log('     cold load ' + run + ' (reported): counted ' + st.counted + ', tried ' + st.tried + ', level ' + st.level + ', trimmed-mean window ' + (+(+st.mean).toFixed(2)) +
        ' ms, F ' + (+(+st.F).toFixed(2)) + '; max interval ' + Math.max(...fed) + ' ms; intervals over 20 ms ' + fed.filter((x) => x > 20).length + ' of ' + fed.length);
    }
    check(cold.every((c) => c.fed === 300 && c.st.isGL), 'cold loads: 3 loads of the real page, 300 counted intervals each recorded to OUT/cold_N.json');
    check(cold.every((c) => (c.scan === 0 && c.rp.tried === 0) || (c.scan > 0 && c.rp.first === c.scan)),
      'cold loads: replaying each recording through createLadder agrees with an independent trimmed-mean scan: ' + cold.map((c) => 'tried ' + c.rp.tried + (c.scan ? ' at ' + c.scan : '')).join(', '));
    const errs = b.logs().filter((l) => /^(error|EXC)/.test(l));
    check(errs.length === 0, 'cold loads: no console errors ' + (errs[0] || ''));
  }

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
    const ov = JSON.parse(await b.ev(`(function () { const o = document.getElementById('fxOverlay'), cs = getComputedStyle(o), g = document.querySelector('#stack .fx-grid');
      return JSON.stringify({ cls: o.className, bg: cs.backgroundImage.slice(0, 60), vig: o.style.getPropertyValue('--vig-a'),
        grid: g && g.style.display !== 'none' ? g.width + 'x' + g.height : 'off', screen: Math.round(EP.App.renderer().canvas.getBoundingClientRect().width * devicePixelRatio) }); })()`));
    console.log('     no-webgl ' + sc + ' overlay ' + JSON.stringify(ov));
    check(sc === 'crisp' ? !/ on/.test(ov.cls) && ov.grid === 'off' : / on/.test(ov.cls) && !/gradient\(to /.test(ov.bg) && ov.grid === ov.screen + 'x' + (ov.screen * 0.9),
      'no-webgl ' + sc + ': the vignette "' + ov.cls + '" and the grid canvas ' + ov.grid + ' on the ' + ov.screen + ' device px screen');
    await b.shot(path.join(shots, 'A_no-webgl_last_ember_' + sc + '.png'));
  }

  // ---------------------------------------------------------------- the migration and #mock-bl
  await load(URL0, 1, 1280, 900, false);
  await b.ev("localStorage.setItem('ember-pocket:v1:prefs', JSON.stringify({cart:'last_ember',keep:true,fx:false,muted:false,vol:0.7}))");
  await load(URL0, 1, 1280, 900, false);
  check((await b.ev("document.getElementById('btnFx').getAttribute('aria-label')")) === 'Screen: Off', 'migration: fx:false becomes Off');
  await b.ev("localStorage.setItem('ember-pocket:v1:prefs', JSON.stringify({cart:'last_ember',keep:true,fx:true,muted:false,vol:0.7}))");
  await load(URL0, 1, 1280, 900, false);
  check((await b.ev("document.getElementById('btnFx').getAttribute('aria-label')")) === 'Screen: Soft LCD', 'migration: fx:true becomes Soft LCD (the default)');
  await b.ev("localStorage.removeItem('ember-pocket:v1:prefs')");
  await load(URL0, 1, 1280, 900, false);
  check((await b.ev("document.getElementById('btnFx').getAttribute('aria-label')")) === 'Screen: Soft LCD', 'no prefs: the default is Soft LCD');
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
} finally { b.close(); }
await sleep(300);
try { await gridChecks(); } finally { srv.close(); }
console.log(fails ? 'page_check: ' + fails + ' FAILED' : 'page_check: PASS');
process.exit(fails ? 1 : 0);
