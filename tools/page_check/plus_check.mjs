// node plus_check.mjs : drives the REAL console page in a headless Chromium and checks the Ember Pocket Plus (EP-16+) shell against the classic Pocket shell.
//   HS=/path/to/chromium-or-headless-shell OUT=/some/dir [PORT=9873 DBG=9874] [ONLY=<regex on section names>] [SIZE=<regex on 'WxH@dpr name'>] [SHEET=1] node tools/page_check/plus_check.mjs [repo_root]
//   HS may need HEADLESS=new (adds --headless=new, for a full chromium binary) .
// Sections:
//   layout   at every size of MATRIX (phones both ways, tablets both ways, desktop; device ratios 1 to 3; safe-area insets left, right, bottom, top) the classic
//            and the Plus shell are photographed and measured: the game screen's CSS size (Plus never smaller than classic), every control's tap zone (the
//            element's box and its ::after extension), sizes of the zones, overlaps, the safe area, no scrolling, the Code and ? buttons clear of the controls
//   embed    ?embed=1&shell=1 with the Plus shell at three frames: nothing outside the frame, no overlap, sizes
//   sheet    (SHEET=1) CAIRNLIGHT and RIDGE RUN running in the Plus shell at the sideways sizes, laid out on OUT/sheet.png (the pictures are OUT/sheet/*.png)
//   play     two-thumb play through CDP touch events: left stick held, right stick moved, A tapped and L3 pressed at once, upright and sideways; the core's
//            _ec_tick_ex receives every one of them; a rotation in the middle of it keeps the game and releases what was held
// Pictures go to OUT/shots (with SHEET=1 also OUT/sheet.png); one line per check (ok / FAIL); exit 1 on a failure. Never the user's browser, never ports 8765-8768.
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { launch, sleep } from '../display/gl/cdp.mjs';
import { createRequire } from 'node:module';
import tidy from '../test_tmp/tidy.cjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const PlusShell = createRequire(import.meta.url)(path.join(root, 'web', 'console', 'plus_shell.js'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
const PORT = +(process.env.PORT || 9873), DBG = +(process.env.DBG || 9874);
const SIZE = process.env.SIZE ? new RegExp(process.env.SIZE) : null;
const ONLY = process.env.ONLY ? new RegExp(process.env.ONLY) : null;
const shots = path.join(OUT, 'shots');
fs.mkdirSync(shots, { recursive: true });
const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.md': 'text/markdown', '.wasm': 'application/wasm', '.png': 'image/png', '.svg': 'image/svg+xml' };
// the safe-area insets of the case being shown: the page's own test hook (--ph-inset-* read by the phone shell's probe in place of env()) is appended to its stylesheet;
// Emulation.setSafeAreaInsetsOverride is not in every Chromium, and the page reads the same numbers either way
const INS = { t: 0, r: 0, b: 0, l: 0 };
let sheetHtml = '';
const srv = http.createServer((q, r) => {
  let u = '/';
  if (q.url === '/__sheet.html') { r.writeHead(200, { 'content-type': 'text/html' }); r.end(sheetHtml); return; }
  if (q.url.startsWith('/__sheet/')) { const f = path.join(OUT, 'sheet', path.basename(q.url)); if (fs.existsSync(f)) { r.writeHead(200, { 'content-type': 'image/png' }); r.end(fs.readFileSync(f)); } else { r.writeHead(404); r.end(); } return; }
  try { u = decodeURIComponent(q.url.split('?')[0]); } catch (e) { r.writeHead(400); r.end(); return; }
  const f = path.join(root, u);
  if (!(f === root || f.startsWith(root + path.sep)) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  let body = fs.readFileSync(f);
  if (f.endsWith(path.join('web', 'console', 'console.css'))) body = Buffer.concat([body, Buffer.from(`\n:root { --ph-inset-t: ${INS.t}px; --ph-inset-r: ${INS.r}px; --ph-inset-b: ${INS.b}px; --ph-inset-l: ${INS.l}px; }\n`)]);
  r.end(body);
}).listen(PORT, '127.0.0.1');
const URL0 = 'http://127.0.0.1:' + PORT + '/web/console/index.html';

let fails = 0, checks = 0;
function check(cond, msg) { checks++; console.log((cond ? 'ok   ' : 'FAIL ') + msg); if (!cond) fails++; }
function info(msg) { console.log('     ' + msg); }
const prof = tidy.mk('plus-check-');
const extra = ['--hide-scrollbars'].concat(process.env.HEADLESS === 'new' || /chrom(e|ium)$/.test(process.env.HS || '') && !/headless/.test(process.env.HS || '') ? ['--headless=new'] : []);
const b = await launch(path.join(prof, 'profile'), DBG, extra);
const send = b.send, ev = b.ev;

const ZONE = `function zone(e) { const r = e.getBoundingClientRect(); let L = r.left, T = r.top, R = r.right, B = r.bottom;
  const cs = getComputedStyle(e, '::after');
  if (cs.content !== 'none' && cs.position === 'absolute') { const es = getComputedStyle(e), l = parseFloat(cs.left), t = parseFloat(cs.top), w = parseFloat(cs.width), h = parseFloat(cs.height);
    if ([l, t, w, h].every(isFinite) && w > 0 && h > 0) { const x0 = r.left + (parseFloat(es.borderLeftWidth) || 0) + l, y0 = r.top + (parseFloat(es.borderTopWidth) || 0) + t; L = Math.min(L, x0); T = Math.min(T, y0); R = Math.max(R, x0 + w); B = Math.max(B, y0 + h); } }
  return [L, T, R, B]; }`;
const GEO = `(() => { ${ZONE}
  const ids = 'stickL stickR dpad btnA btnB btnX btnY btnL1 btnL2 btnR1 btnR2 btnL3 btnR3 btnSelect btnStart infoBtn btnMute btnFx'.split(' ');
  const o = { w: innerWidth, h: innerHeight, sw: document.documentElement.scrollWidth, sh: document.documentElement.scrollHeight, c: {}, z: {} };
  for (const i of ids) { const e = document.getElementById(i); if (!e) continue; const r = e.getBoundingClientRect(); if (!r.width || !r.height) continue; o.c[i] = [r.left, r.top, r.right, r.bottom]; o.z[i] = zone(e); }
  const fab = document.querySelector('.ph-fab'); if (fab && fab.getBoundingClientRect().width) { const r = fab.getBoundingClientRect(); o.fab = [r.left, r.top, r.right, r.bottom]; }
  const s = document.getElementById('screen'), sr = s.getBoundingClientRect(); o.screen = [sr.left, sr.top, sr.width, sr.height];
  const sh = document.getElementById('shell').getBoundingClientRect(); o.shell = [sh.left, sh.top, sh.width, sh.height];
  o.mode = document.getElementById('shell').dataset.consoleShell; o.cls = document.documentElement.className; o.scroll = [scrollX, scrollY]; o.dpr = devicePixelRatio; o.tall = document.documentElement.hasAttribute('data-ph-tall');
  o.loaded = !!(window.EP && EP.App && EP.App.state.loaded);
  return o; })()`;

async function setup(w, h, dpr, mobile, ins) {
  Object.assign(INS, { t: 0, r: 0, b: 0, l: 0 }, ins || {});
  await send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: dpr, mobile: !!mobile });
  await send('Emulation.setTouchEmulationEnabled', { enabled: !!mobile, maxTouchPoints: mobile ? 5 : 1 });
  await send('Emulation.setEmulatedMedia', { features: [{ name: 'pointer', value: mobile ? 'coarse' : 'fine' }, { name: 'hover', value: mobile ? 'none' : 'hover' }] });
}
async function waitFor(expr, ms = 10000) {
  for (let t = 0; t < ms; t += 50) {
    try { if (await ev(`!!(${expr})`)) return true; } catch (e) { /* loading */ }
    await sleep(50);
  }
  return false;
}
async function open(query, wait) {
  await send('Page.navigate', { url: URL0 + '?' + query });
  await waitFor("window.EP && EP.App && EP.App.state.loaded && document.getElementById('shell') && document.getElementById('screen')", 30000);
  await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
  if (wait) await sleep(wait);
}
const ov2 = (a, c, tol) => Math.min(a[2], c[2]) - Math.max(a[0], c[0]) > (tol || 0.5) && Math.min(a[3], c[3]) - Math.max(a[1], c[1]) > (tol || 0.5);
const FACE = ['btnA', 'btnB', 'btnX', 'btnY'], STICKS = ['stickL', 'stickR'], ROUND = new Set(FACE.concat(STICKS));
// two zones overlap: boxes, but a round control (its box is a circle) against another one by centres, and against a box by the nearest point
function zonesOverlap(ia, a, ib, c) {
  if (!ov2(a, c)) return false;
  const ra = ROUND.has(ia), rb = ROUND.has(ib);
  const ctr = (z) => [(z[0] + z[2]) / 2, (z[1] + z[3]) / 2];
  if (ra && rb) { const p = ctr(a), q = ctr(c); return Math.hypot(p[0] - q[0], p[1] - q[1]) < (a[2] - a[0] + c[2] - c[0]) / 2 - 0.5; }
  if (ra || rb) { const [cz, bz] = ra ? [a, c] : [c, a], p = ctr(cz), r = (cz[2] - cz[0]) / 2; const nx = Math.max(bz[0], Math.min(p[0], bz[2])), ny = Math.max(bz[1], Math.min(p[1], bz[3])); return Math.hypot(nx - p[0], ny - p[1]) < r - 0.5; }
  return true;
}

// [w, h, dpr, mobile, insets {t,r,b,l}, name]
const P = (t, r, bb, l) => ({ t, r, b: bb, l });
const Z = P(0, 0, 0, 0);
const MATRIX = [
  [844, 390, 2, 1, Z, 'phone844'], [844, 390, 3, 1, Z, 'phone844'], [844, 390, 3, 1, P(0, 47, 21, 47), 'iphone14-both'], [844, 390, 3, 1, P(0, 0, 21, 47), 'island-left'], [844, 390, 3, 1, P(0, 47, 21, 0), 'island-right'],
  [667, 375, 2, 1, Z, 'iphone8'], [667, 375, 3, 1, Z, 'phone667'], [812, 375, 3, 1, P(0, 44, 21, 44), 'iphonex'], [736, 414, 3, 1, Z, 'iphone8plus'], [896, 414, 2, 1, Z, 'phone896'], [896, 414, 3, 1, P(0, 44, 21, 44), 'iphone11'],
  [915, 412, 2.625, 1, Z, 'pixel'], [932, 430, 3, 1, P(0, 59, 21, 59), 'iphone14pm'], [568, 320, 2, 1, Z, 'se1'], [640, 360, 3, 1, Z, 'phone640'],
  [390, 844, 3, 1, P(47, 0, 34, 0), 'iphone14-up'], [360, 640, 2, 1, Z, 'phone360'], [375, 667, 2, 1, Z, 'iphone8-up'], [320, 568, 2, 1, Z, 'se1-up'], [412, 915, 2.625, 1, Z, 'pixel-up'], [430, 932, 3, 1, P(59, 0, 34, 0), 'iphone14pm-up'], [393, 852, 3, 1, P(59, 0, 34, 0), 'iphone15-up'],
  [820, 1180, 2, 1, Z, 'tablet-up'], [1180, 820, 2, 1, Z, 'tablet-side'], [1024, 700, 1, 0, Z, 'desk1024'], [1280, 900, 1, 0, Z, 'desk1280']
];
const MIN_SIDE = { '844x390': [320, 288], '667x375': [320, 288] };   // CSS px, any device ratio from 2: the game screen at least this big sideways

const results = [];
async function layoutSection() {
  console.log('== layout');
  for (const [w, h, dpr, mob, ins, name] of MATRIX) {
    if (SIZE && !SIZE.test(`${w}x${h}@${dpr} ${name}`)) continue;
    const row = { name, w, h, dpr, ins };
    for (const mode of ['pocket', 'plus']) {
      await setup(w, h, dpr, mob, ins);
      await open('cart=ridge_run&console=' + mode);
      const g = await ev(GEO); row[mode] = g;
      const tag = `${w}x${h}@${dpr}${ins && (ins.l || ins.r || ins.b || ins.t) ? 'i' + [ins.t, ins.r, ins.b, ins.l].join('.') : ''}`;
      await b.shot(path.join(shots, `${tag}_${mode}.png`));
      g.tag = tag;
    }
    const pk = row.pocket, pl = row.plus, tag = pl.tag, side = w > h && h <= 500 && mob;
    const tail = `${tag} ${name}`;
    check(pl.mode === 'plus' && pl.loaded, `${tail}: Plus shell on and the cart loaded`);
    // a phone held upright gives the classic one all the height there is (data-ph-tall), and its picture goes past its usual frame: the Plus is held to that of its usual frame
    if (pk.tall) { const c = Math.floor(0.792 * pk.shell[2] * dpr / 160 + 1e-9) * 160 / dpr; pk.screen = [0, 0, c, c * 0.9]; }
    // held sideways both have the whole height for the picture. The Plus has two sticks, two triggers a side and four buttons beside it: it may be smaller than the classic one only
    // where a picture one device pixel a cell larger would leave these no room at their smallest
    const cells = Math.round(pl.screen[2] * dpr / 160), hand = (w - ins.l - ins.r - 12 - 8 - Math.ceil(160 * (cells + 1) / dpr)) / 2, room = side && !PlusShell.handsFit(Math.floor(hand), h - ins.t - ins.b - 8, true);
    if (side && pl.screen[2] < pk.screen[2] - 0.5) check(room, `${tail}: game screen Plus ${pl.screen[2].toFixed(0)}x${pl.screen[3].toFixed(0)} is smaller than classic ${pk.screen[2].toFixed(0)}x${pk.screen[3].toFixed(0)} because its buttons need the room (${Math.floor(hand)} px a hand with a larger one)`);
    else check(pl.screen[2] >= pk.screen[2] - 0.5 && pl.screen[3] >= pk.screen[3] - 0.5, `${tail}: game screen Plus ${pl.screen[2].toFixed(0)}x${pl.screen[3].toFixed(0)} not smaller than classic ${pk.screen[2].toFixed(0)}x${pk.screen[3].toFixed(0)}`);
    if (side && MIN_SIDE[w + 'x' + h]) check(pl.screen[2] >= MIN_SIDE[w + 'x' + h][0] - 0.01, `${tail}: sideways screen at least ${MIN_SIDE[w + 'x' + h].join('x')}`);
    if (mob) {
      // zones
      const k = Object.keys(pl.z), small = [];
      for (const i of k) { const z = pl.z[i], zw = z[2] - z[0], zh = z[3] - z[1]; const min = side ? (FACE.includes(i) ? 44 : STICKS.includes(i) ? 96 : 40) : (FACE.includes(i) || ['btnL3', 'btnR3', 'btnSelect', 'btnStart'].includes(i) ? 40 : i === 'infoBtn' || i === 'btnMute' ? 36 : STICKS.includes(i) ? 60 : i === 'dpad' ? 60 : w <= 330 ? 24 : 36); /* 320 wide: the shoulders give way to the game screen (26 px wide, full height) */ if (Math.min(zw, zh) < min - 0.5) small.push(`${i} ${zw.toFixed(0)}x${zh.toFixed(0)}<${min}`); }
      check(small.length === 0, `${tail}: tap zones big enough` + (small.length ? ' (' + small.join(', ') + ')' : ''));
      const hit = [], list = k.slice(); if (pl.fab) { list.push('fab'); pl.z.fab = pl.fab; }
      for (let a = 0; a < list.length; a++) for (let c = a + 1; c < list.length; c++) if (zonesOverlap(list[a], pl.z[list[a]], list[c], pl.z[list[c]])) hit.push(list[a] + '+' + list[c]);
      check(hit.length === 0, `${tail}: no tap zones overlap` + (hit.length ? ' (' + hit.join(', ') + ')' : ''));
      const out = [];
      for (const i of k) { const z = pl.z[i]; if (z[0] < ins.l - 0.5 || z[2] > w - ins.r + 0.5 || z[1] < ins.t - 0.5 || z[3] > h - ins.b + 0.5) out.push(i); }
      check(out.length === 0, `${tail}: every tap zone inside the safe area` + (out.length ? ' (' + out.join(', ') + ')' : ''));
      const smallest = Math.min(...k.map((i) => Math.min(pl.z[i][2] - pl.z[i][0], pl.z[i][3] - pl.z[i][1])));
      row.smallest = smallest;
    }
    check(pl.sh <= h + 0.5 && pl.sw <= w + 0.5 || !/\bph\b/.test(pl.cls), `${tail}: the page does not scroll (${pl.sw}x${pl.sh} in ${w}x${h})`);
    info(`${tail}: screen classic ${pk.screen[2].toFixed(0)}x${pk.screen[3].toFixed(0)} plus ${pl.screen[2].toFixed(0)}x${pl.screen[3].toFixed(0)}; smallest zone ${row.smallest != null ? row.smallest.toFixed(0) : '-'}; ${pl.cls}`);
    results.push(row);
  }
}


// ---- embed: ?embed=1&shell=1 with the Plus shell ----
const EMBED_FRAMES = [[844, 390, 2], [667, 375, 3], [390, 844, 3], [600, 400, 2], [900, 700, 1], [420, 560, 2]];
async function embedSection() {
  console.log('== embed');
  for (const [w, h, dpr] of EMBED_FRAMES) {
    await setup(w, h, dpr, 1, Z);
    await open('embed=1&shell=1&view=game&console=plus&cart=ridge_run');
    const g = await ev(GEO), tag = `embed ${w}x${h}@${dpr}`;
    await b.shot(path.join(shots, `embed_${w}x${h}@${dpr}_plus.png`));
    check(g.mode === 'plus' && g.loaded, `${tag}: Plus shell on and the cart loaded`);
    const k = Object.keys(g.z), out = k.filter((i) => g.z[i][0] < -0.5 || g.z[i][2] > w + 0.5 || g.z[i][1] < -0.5 || g.z[i][3] > h + 0.5);
    check(out.length === 0 && g.sw <= w + 0.5 && g.sh <= h + 0.5, `${tag}: nothing outside the frame` + (out.length ? ' (' + out.join(', ') + ')' : ''));
    const hit = []; for (let a = 0; a < k.length; a++) for (let c = a + 1; c < k.length; c++) if (zonesOverlap(k[a], g.z[k[a]], k[c], g.z[k[c]])) hit.push(k[a] + '+' + k[c]);
    check(hit.length === 0, `${tag}: no tap zones overlap` + (hit.length ? ' (' + hit.join(', ') + ')' : ''));
    const own = await ev(`['#btnSound', '.embed-open'].map((q) => { const e = document.querySelector(q), r = e && e.getBoundingClientRect(); return r && r.width ? [q, r.left, r.top, r.right, r.bottom] : null; }).filter(Boolean)`);
    const covered = []; own.forEach(([q, l, t, r, bt]) => k.forEach((i) => { const z = g.z[i]; if (Math.min(r, z[2]) - Math.max(l, z[0]) > 1 && Math.min(bt, z[3]) - Math.max(t, z[1]) > 1) covered.push(q + ' over ' + i); }));
    if (/plus-wide/.test(g.cls)) check(covered.length === 0, `${tag}: the frame's own buttons cover no control` + (covered.length ? ' (' + covered.join(', ') + ')' : ''));
    check(g.screen[2] >= 160 - 0.5, `${tag}: game screen ${g.screen[2].toFixed(0)}x${g.screen[3].toFixed(0)}`);
    info(`${tag}: ${g.cls}; screen ${g.screen[2].toFixed(0)}x${g.screen[3].toFixed(0)}; shell ${g.shell.map((x) => x.toFixed(0)).join('x')}`);
  }
}

// ---- play: two thumbs through CDP touch events; the core's _ec_tick_ex gets everything ----
const SPY = `(function () { const M = EP.App.M; if (M.__spied) return; M.__spied = true; window.__ticks = []; window.__caps = [];
  const t = M._ec_tick_ex; M._ec_tick_ex = function (bits, a0, a1, a2, a3) { window.__ticks.push([bits, a0, a1, a2, a3]); if (window.__ticks.length > 4000) window.__ticks.shift(); return t.apply(this, arguments); };
  const c = M._ec_set_pad_caps; if (c) M._ec_set_pad_caps = function (v) { window.__caps.push(v); if (window.__caps.length > 2000) window.__caps.shift(); return c.apply(this, arguments); }; })()`;
const centre = (z) => ({ x: (z[0] + z[2]) / 2, y: (z[1] + z[3]) / 2 });
// the last tick the core got once `want` (a test on a tick, as page code) holds: a tick comes every frame, and on a slow machine a fixed sleep read the one before
// (one question for the tick and the test: with two, a tick that came between them passed the test and the one before it was given back, about one run in seven on two busy cores)
async function tickWhere(want, ms = 5000) {
  let t = null;
  for (let k = 0; k < ms / 50; k++) {
    const r = await ev(`(() => { const t = window.__ticks[window.__ticks.length - 1] || null; return { t, ok: !!(t && (${want})) }; })()`);
    t = r.t; if (r.ok) return t;
    await sleep(50);
  }
  return t;
}
async function touch(type, pts) { await send('Input.dispatchTouchEvent', { type, touchPoints: pts.map((p) => ({ x: p.x, y: p.y, id: p.id, radiusX: 8, radiusY: 8, force: 1 })) }); }
async function playSection() {
  console.log('== play');
  for (const [w, h, dpr, label] of [[844, 390, 2, 'sideways'], [390, 844, 3, 'upright']]) {
    await setup(w, h, dpr, 1, Z);
    await open('cart=ridge_run&console=plus');
    await ev(SPY);
    const g = await ev(GEO), tag = `${label} ${w}x${h}`;
    const L = centre(g.z.stickL), R = centre(g.z.stickR), A = centre(g.z.btnA), L3 = centre(g.z.btnL3), X = centre(g.z.btnX);
    const rad = (g.z.stickL[2] - g.z.stickL[0]) / 2;
    await ev('window.__ticks.length = 0');
    const p1 = { id: 1, x: L.x, y: L.y }, p2 = { id: 2, x: R.x, y: R.y };
    await touch('touchStart', [p1]);                            // left stick: down, then pushed right
    p1.x = L.x + rad; await touch('touchMove', [p1]);
    await touch('touchStart', [p1, p2]);                        // right stick: down, then pushed up
    p2.y = R.y - rad; await touch('touchMove', [p1, p2]);
    await tickWhere('t && t[1] >= 120 && t[4] <= -120', 5000);
    const a = { id: 3, x: A.x, y: A.y }, l3 = { id: 4, x: L3.x, y: L3.y };
    await touch('touchStart', [p1, p2, a]); await touch('touchStart', [p1, p2, a, l3]);   // A tapped and L3 pressed, the sticks still held
    await tickWhere('t && ((t[0] >> 4) & 1) && ((t[0] >> 18) & 1) && t[1] >= 120 && t[4] <= -120', 5000);
    const held = await ev(`(() => { const t = window.__ticks[window.__ticks.length - 1] || []; return { last: t, n: window.__ticks.length, state: EP.App.state.buttons, ps: EP.App.plusShell.poll() }; })()`);
    await b.shot(path.join(shots, `play_${label}_${w}x${h}_held.png`));   // both sticks, A and L3 down
    await ev(`window.__pe = []; for (const t of ['pointerup', 'pointercancel', 'lostpointercapture', 'pointerdown']) addEventListener(t, (e) => __pe.push(t + ':' + e.pointerId), true);`);
    await touch('touchEnd', [a]); await touch('touchEnd', [l3]);   // A and L3 up, one finger after the other as fingers do (a touchEnd that lists two points can be taken for the first only), the sticks stay
    const afterTap = await tickWhere('t && !((t[0] >> 4) & 1) && !((t[0] >> 18) & 1)');
    await touch('touchEnd', [p1]); await touch('touchEnd', [p2]);
    const end = await tickWhere('t && t[0] === 0 && t[1] === 0 && t[4] === 0');
    const all = await ev('window.__ticks');
    const both = all.find((t) => ((t[0] >> 4) & 1) && ((t[0] >> 18) & 1) && t[1] >= 120 && t[4] <= -120);
    check(!!both, `${tag}: one tick carries A and L3 with the left stick at ${held.last[1]} and the right stick up (${both ? both.join(',') : 'none'})`);
    check(held.last[1] >= 120 && Math.abs(held.last[2]) <= 8 && held.last[4] <= -120, `${tag}: the sticks are held while A is tapped (last tick ${held.last.join(',')})`);
    check(afterTap && !((afterTap[0] >> 4) & 1) && !((afterTap[0] >> 18) & 1) && afterTap[1] >= 120, `${tag}: A and L3 let go, the left stick still held (${afterTap && afterTap.join(',')}; pointer events ${await ev('JSON.stringify(window.__pe)')}; now ${await ev('JSON.stringify({ b: EP.App.state.buttons, ps: EP.App.plusShell.poll(), n: window.__ticks.length })')})`);
    check(end && end[0] === 0 && end[1] === 0 && end[4] === 0, `${tag}: everything let go at the end (${end && end.join(',')})`);
    const xp = { id: 5, x: X.x, y: X.y }; await touch('touchStart', [xp]);
    const xt = await tickWhere('t && ((t[0] >> 8) & 1)', 10000); await touch('touchEnd', [xp]);
    check(xt && ((xt[0] >> 8) & 1), `${tag}: X reaches the core (bit 8) (last tick ${xt && xt.join(',')}; pointer events ${await ev('JSON.stringify(window.__pe.slice(-6))')}; ${await ev('JSON.stringify({ b: EP.App.state.buttons, ps: EP.App.plusShell.poll(), n: window.__ticks.length })')})`);
    await b.shot(path.join(shots, `play_${label}_${w}x${h}.png`));
  }
}

// ---- rotate: the layout switches while a game is running, what was held is released ----
async function rotateSection() {
  console.log('== rotate');
  await setup(844, 390, 2, 1, Z);
  await open('cart=ridge_run&console=plus');
  await ev(SPY);
  const g0 = await ev(GEO);
  check(/plus-wide/.test(g0.cls), 'rotate: starts sideways in the wide layout');
  const cart = await ev('EP.App.state.cartId');
  const A = centre(g0.z.btnA), L3 = centre(g0.z.btnL3), R = centre(g0.z.stickR);
  const pts = [{ id: 1, x: R.x, y: R.y }, { id: 2, x: A.x, y: A.y }, { id: 3, x: L3.x, y: L3.y }];
  await touch('touchStart', [pts[0]]); pts[0].x -= 30; await touch('touchMove', [pts[0]]); await touch('touchStart', [pts[0], pts[1]]); await touch('touchStart', pts);
  await waitFor('((EP.App.state.buttons >> 4) & 1) === 1 && ((EP.App.state.buttons >> 18) & 1) === 1 && EP.App.plusShell.poll().axes[2] !== 0', 5000);
  const held = await ev('({ b: EP.App.state.buttons, ps: EP.App.plusShell.poll() })');
  check(((held.b >> 4) & 1) === 1 && ((held.b >> 18) & 1) === 1 && held.ps.axes[2] !== 0, `rotate: A, L3 and the right stick are held (${held.b}, axes ${held.ps.axes.join(',')})`);
  await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
  await waitFor("innerWidth === 390 && innerHeight === 844 && !document.documentElement.classList.contains('plus-wide')", 5000);
  await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
  const g1 = await ev(GEO), st = await ev('({ s: EP.App.state, ps: EP.App.plusShell.poll() })');
  check(!/plus-wide/.test(g1.cls) && g1.mode === 'plus', 'rotate: turned upright, the Plus shell stays and leaves the wide layout (' + g1.cls + ')');
  check(st.s.cartId === cart && st.s.loaded && !st.s.crashed && !st.s.trapped, 'rotate: the game is still running (' + st.s.cartId + ')');
  check(st.s.buttons === 0 && st.ps.bits === 0 && st.ps.axes.every((v) => v === 0), `rotate: held buttons and sticks are released (buttons ${st.s.buttons}, axes ${st.ps.axes.join(',')})`);
  await ev('window.__ticks.length = 0'); const tt0 = Date.now(); let t1 = 0;
  while (t1 <= 5 && Date.now() - tt0 < 5000) { await sleep(50); t1 = await ev('window.__ticks.length'); }   // that it keeps ticking is judged; how fast is told
  check(t1 > 5, `rotate: the core keeps ticking after the turn (${t1} ticks in ${Date.now() - tt0} ms)`);
  for (const p of pts) await touch('touchEnd', [p]);   // one finger after the other: a touchEnd that lists several can be taken for the first only, and the others stay down
  await touch('touchEnd', []);
  await send('Emulation.setDeviceMetricsOverride', { width: 844, height: 390, deviceScaleFactor: 2, mobile: true });
  await waitFor("innerWidth === 844 && innerHeight === 390 && document.documentElement.classList.contains('plus-wide')", 5000);
  await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
  const g2 = await ev(GEO);
  check(/plus-wide/.test(g2.cls) && g2.screen[2] >= 399, 'rotate: back sideways, wide layout again with the screen ' + g2.screen[2].toFixed(0) + 'x' + g2.screen[3].toFixed(0));
  // the classic shell keeps its layout through a turn
  await open('cart=ridge_run&console=pocket');
  const c0 = await ev(GEO);
  await send('Emulation.setDeviceMetricsOverride', { width: 390, height: 844, deviceScaleFactor: 2, mobile: true });
  await waitFor('innerWidth === 390 && innerHeight === 844', 5000);
  await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
  await send('Emulation.setDeviceMetricsOverride', { width: 844, height: 390, deviceScaleFactor: 2, mobile: true });
  await waitFor('innerWidth === 844 && innerHeight === 390', 5000);
  await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
  const c1 = await ev(GEO);
  check(c0.shell.join() === c1.shell.join() && JSON.stringify(c0.c) === JSON.stringify(c1.c) && /plus-wide/.test(c0.cls) && /plus-wide/.test(c1.cls) && c1.mode === 'pocket', 'rotate: the classic shell comes back to the same box, and every button to its place (' + c1.shell.map((x) => x.toFixed(0)).join('x') + ')');
}

// ---- caps: what pad_caps says about the Plus shell (bits 0 1 2 3 4 6 are the sticks, X Y, shoulders, triggers, stick clicks) ----
const PLUS_BITS = 1 | 2 | 4 | 8 | 16 | 64;
async function capsSection() {
  console.log('== caps');
  const last = () => ev('(window.__caps || []).slice(-1)[0]');
  // the last capability word once `want` (a test on c, as page code) holds: a word is made when the page has settled, not at a fixed time
  const lastWhere = async (want, ms = 8000) => { let c; for (let k = 0; k < ms / 100; k++) { c = await last(); if (c !== undefined && await ev(`((c) => ${want})(${c})`)) return c; await sleep(100); } return c; };
  // a desktop with keyboard and mouse: the shell on (CAIRNLIGHT or ?console=plus) gives no stick hints
  await setup(1280, 900, 1, 0, Z);
  await open('cart=ridge_run&console=plus'); await ev(SPY);
  let c = await lastWhere('true');
  check(c !== undefined && (c & PLUS_BITS) === 0, `caps: desktop with the Plus shell on: no stick bits (${c})`);
  // a mouse drag on the right stick: really used
  const g = await ev(GEO), R = centre(g.z.stickR);
  await send('Input.dispatchMouseEvent', { type: 'mousePressed', x: R.x, y: R.y, button: 'left', clickCount: 1 });
  await send('Input.dispatchMouseEvent', { type: 'mouseMoved', x: R.x + 20, y: R.y, button: 'left' });
  await send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: R.x + 20, y: R.y, button: 'left', clickCount: 1 });
  c = await lastWhere(`(c & ${PLUS_BITS}) === ${PLUS_BITS}`);
  check((c & PLUS_BITS) === PLUS_BITS, `caps: after really using the stick the bits are there (${c})`);
  // a phone: touch only until a key is pressed
  await setup(844, 390, 2, 1, Z);
  await open('cart=ridge_run&console=plus'); await ev(SPY);
  c = await lastWhere(`(c & ${PLUS_BITS}) === ${PLUS_BITS}`);
  check((c & PLUS_BITS) === PLUS_BITS && (c & 128) === 0 && (c & 512) !== 0, `caps: a phone has the sticks, touch and no keyboard (${c})`);
  await send('Input.dispatchKeyEvent', { type: 'rawKeyDown', key: 'z', code: 'KeyZ', windowsVirtualKeyCode: 90 }); await send('Input.dispatchKeyEvent', { type: 'keyUp', key: 'z', code: 'KeyZ', windowsVirtualKeyCode: 90 });
  c = await lastWhere(`(c & ${PLUS_BITS}) === 0`);
  check((c & PLUS_BITS) === 0, `caps: after a key the stick hints go (${c})`);
  // the classic shell: never the Plus bits
  await open('cart=ridge_run&console=pocket'); await ev(SPY);
  c = await lastWhere('true');
  check((c & PLUS_BITS) === 0, `caps: the classic shell on a phone has no stick bits (${c})`);
}

// ---- keymap: the ? card sideways opens inside the screen, covers no Code button's tap, and closes again ----
let tapId = 100;   // a finger of its own for each tap: a touch id an earlier section left down would make the next touchStart with it no new finger
async function keymapSection() {
  console.log('== keymap');
  for (const [w, h, dpr, ins, standalone] of [[844, 390, 3, P(0, 47, 21, 47), false], [568, 320, 2, Z, false], [667, 375, 2, Z, false], [844, 390, 2, Z, true]]) {
    await setup(w, h, dpr, 1, ins);
    if (standalone) await send('Emulation.setEmulatedMedia', { features: [{ name: 'pointer', value: 'coarse' }, { name: 'display-mode', value: 'standalone' }] });
    await open('cart=ridge_run&console=plus');
    const tag = `keymap ${w}x${h}${standalone ? ' standalone' : ''}`;
    const g = await ev(GEO);
    check(g.mode === 'plus' && /plus-wide/.test(g.cls), `${tag}: wide Plus layout${standalone ? ' in the installed app' : ''}`);
    const c = centre(g.c.infoBtn || g.z.infoBtn);
    await ev(`window.__pe = []; for (const t of ['pointerdown', 'pointerup', 'pointercancel', 'touchstart', 'touchend', 'click']) addEventListener(t, (e) => __pe.push(t + '@' + Math.round(e.clientX) + ',' + Math.round(e.clientY) + ':' + (e.target.id || e.target.tagName)), true);`);
    await touch('touchStart', [{ x: c.x, y: c.y, id: ++tapId }]); await touch('touchEnd', []);
    await waitFor("document.getElementById('keymap') && !document.getElementById('keymap').hidden", 5000);
    const km = await ev(`(() => { const e = document.getElementById('keymap'); if (!e || e.hidden) return null; const r = e.getBoundingClientRect(); return [r.left, r.top, r.right, r.bottom]; })()`);
    check(!!km, `${tag}: tapping ? opens the card`);
    if (km) {
      check(km[0] >= INS.l - 0.5 && km[1] >= -0.5 && km[2] <= g.w - INS.r + 0.5 && km[3] <= g.h - INS.b + 0.5, `${tag}: the card is in the safe area (${km.map(Math.round).join(',')})`);
      await b.shot(path.join(shots, `keymap_${w}x${h}${standalone ? '_app' : ''}.png`));
      // a tap off the card, on the empty top edge between the shoulders
      await touch('touchStart', [{ x: g.w / 2, y: 4, id: ++tapId }]); await touch('touchEnd', []);
      for (let k = 0; k < 200 && !(await ev(`document.getElementById('keymap').hidden`)); k++) await sleep(50);
      check(await ev(`document.getElementById('keymap').hidden`), `${tag}: a tap elsewhere closes it (events ${await ev('JSON.stringify(window.__pe)')}; the tap met ${await ev(`(() => { const e = document.elementFromPoint(${g.w / 2}, 4); return e ? e.tagName + '#' + e.id + '.' + String(e.className).slice(0, 40) : 'nothing'; })()`)}, card ${km.map(Math.round).join(',')})`);
    }
  }
}

// ---- sheet: the sideways sizes with CAIRNLIGHT and RIDGE RUN running, on one picture ----
const SHEET_SIZES = [[844, 390, 3, P(0, 47, 21, 47), 'iPhone 14 notch both sides'], [844, 390, 2, Z, '844x390 at 2'], [915, 412, 2.625, Z, 'Pixel 915x412'], [667, 375, 2, Z, 'iPhone 8 667x375'], [932, 430, 3, P(0, 59, 21, 59), 'iPhone 14 Pro Max'], [568, 320, 2, Z, 'iPhone SE 568x320']];
async function sheetSection() {
  console.log('== sheet');
  fs.mkdirSync(path.join(OUT, 'sheet'), { recursive: true });
  const cells = [];
  for (const [w, h, dpr, ins, label] of SHEET_SIZES) for (const cart of ['cairnlight', 'ridge_run']) {
    await setup(w, h, dpr, 1, ins);
    await open('cart=' + cart + '&console=plus', 2200);
    if (cart === 'cairnlight') { for (let i = 0; i < 80; i++) { const loading = await ev(`(function(){var c=document.getElementById('screen'),x=c.getContext&&c.getContext('2d');return !!(window.EP&&EP.App&&EP.App.M._ec_stat(0)>900)})()`).catch(() => true); if (loading) break; await sleep(250); } }
    const g = await ev(GEO);
    const file = `${w}x${h}_${cart}.png`;
    await b.shot(path.join(OUT, 'sheet', file));
    check(g.loaded && g.mode === 'plus' && /plus-wide/.test(g.cls), `sheet: ${label} with ${cart}: wide Plus layout, screen ${g.screen[2].toFixed(0)}x${g.screen[3].toFixed(0)}`);
    cells.push({ file, w, h, label: `${label}  ${cart}  screen ${g.screen[2].toFixed(0)}x${g.screen[3].toFixed(0)}` });
  }
  sheetHtml = `<!DOCTYPE html><html><body style="margin:0;background:#15171c;font:14px sans-serif;color:#dde"><div style="display:grid;grid-template-columns:repeat(2,820px);gap:14px;padding:14px">` +
    cells.map((c) => `<figure style="margin:0"><img src="/__sheet/${c.file}" style="width:820px;display:block;border-radius:6px"><figcaption style="padding:4px 0">${c.label}</figcaption></figure>`).join('') + `</div></body></html>`;
  await setup(1700, 2800, 1, 0, Z);
  await send('Page.navigate', { url: 'http://127.0.0.1:' + PORT + '/__sheet.html' });
  await waitFor("Array.prototype.every.call(document.querySelectorAll('img'), (i) => i.complete && i.naturalWidth > 0)", 15000);
  const hh = await ev('document.documentElement.scrollHeight');
  await send('Emulation.setDeviceMetricsOverride', { width: 1700, height: hh, deviceScaleFactor: 1, mobile: false });
  await waitFor('innerHeight === ' + hh, 5000);
  await ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
  await b.shot(path.join(OUT, 'sheet.png'));
}

async function main() {
  try {
    if (!ONLY || ONLY.test('layout')) await layoutSection();
    if (!ONLY || ONLY.test('embed')) await embedSection();
    if (!ONLY || ONLY.test('play')) await playSection();
    if (!ONLY || ONLY.test('caps')) await capsSection();
    if (!ONLY || ONLY.test('keymap')) await keymapSection();
    // last: a turn of the screen with three fingers down leaves this Chrome (159) taking later touches for bare mouse clicks, with no pointer events
    if (!ONLY || ONLY.test('rotate')) await rotateSection();
    if (process.env.SHEET) await sheetSection();
  } finally {
    fs.writeFileSync(path.join(OUT, 'results.json'), JSON.stringify(results.map((r) => ({ name: r.name, w: r.w, h: r.h, dpr: r.dpr, pocket: r.pocket && r.pocket.screen, plus: r.plus && r.plus.screen, smallest: r.smallest })), null, 1));
  }
  console.log(`${checks - fails} of ${checks} checks passed` + (fails ? `, ${fails} FAILED` : ''));
}
await main();
b.close(); srv.close();
process.exit(fails ? 1 : 0);
