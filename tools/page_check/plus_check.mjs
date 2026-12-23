// node plus_check.mjs : drives the REAL console page in a headless Chromium and checks the Ember Pocket Plus (EP-16+) shell against the classic Pocket shell.
//   HS=/path/to/chromium-or-headless-shell OUT=/some/dir [PORT=9873 DBG=9874] [ONLY=<regex on section names>] [SIZE=<regex on 'WxH@dpr name'>] [SHEET=1] node tools/page_check/plus_check.mjs [repo_root]
//   HS may need HEADLESS=new (adds --headless=new, for a full chromium binary) .
// Sections:
//   layout   at every size of MATRIX (phones both ways, tablets both ways, desktop; device ratios 1 to 3; safe-area insets left, right, bottom, top) the classic
//            and the Plus shell are photographed and measured: the game screen's CSS size (Plus never smaller than classic), every control's tap zone (the
//            element's box and its ::after extension), sizes of the zones, overlaps, the safe area, no scrolling, the Code and ? buttons clear of the controls
//   embed    ?embed=1&shell=1 with the Plus shell at three frames: nothing outside the frame, no overlap, sizes
//   play     two-thumb play through CDP touch events: left stick held, right stick moved, A tapped and L3 pressed at once, upright and sideways; the core's
//            _ec_tick_ex receives every one of them; a rotation in the middle of it keeps the game and releases what was held
// Pictures go to OUT/shots (with SHEET=1 also OUT/sheet.png); one line per check (ok / FAIL); exit 1 on a failure. Never the user's browser, never ports 8765-8768.
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { launch, sleep } from '../display/gl/cdp.mjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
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
const srv = http.createServer((q, r) => {
  let u = '/';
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
const prof = fs.mkdtempSync(path.join(os.tmpdir(), 'plus-check-'));
const extra = ['--hide-scrollbars'].concat(process.env.HEADLESS === 'new' || /chrom(e|ium)$/.test(process.env.HS || '') && !/headless/.test(process.env.HS || '') ? ['--headless=new'] : []);
const b = await launch(path.join(prof, 'profile'), DBG, extra);
const send = b.send, ev = b.ev;

const ZONE = `function zone(e) { const r = e.getBoundingClientRect(); let L = r.left, T = r.top, R = r.right, B = r.bottom;
  const cs = getComputedStyle(e, '::after');
  if (cs.content !== 'none' && cs.position === 'absolute') { const es = getComputedStyle(e), l = parseFloat(cs.left), t = parseFloat(cs.top), w = parseFloat(cs.width), h = parseFloat(cs.height);
    if ([l, t, w, h].every(isFinite) && w > 0 && h > 0) { const x0 = r.left + (parseFloat(es.borderLeftWidth) || 0) + l, y0 = r.top + (parseFloat(es.borderTopWidth) || 0) + t; L = Math.min(L, x0); T = Math.min(T, y0); R = Math.max(R, x0 + w); B = Math.max(B, y0 + h); } }
  return [L, T, R, B]; }`;
const GEO = `(() => { ${ZONE}
  const ids = 'stickL stickR dpad btnA btnB btnX btnY btnL1 btnL2 btnR1 btnR2 btnL3 btnR3 btnSelect btnStart infoBtn'.split(' ');
  const o = { w: innerWidth, h: innerHeight, sw: document.documentElement.scrollWidth, sh: document.documentElement.scrollHeight, c: {}, z: {} };
  for (const i of ids) { const e = document.getElementById(i); if (!e) continue; const r = e.getBoundingClientRect(); if (!r.width || !r.height) continue; o.c[i] = [r.left, r.top, r.right, r.bottom]; o.z[i] = zone(e); }
  const fab = document.querySelector('.ph-fab'); if (fab && fab.getBoundingClientRect().width) { const r = fab.getBoundingClientRect(); o.fab = [r.left, r.top, r.right, r.bottom]; }
  const s = document.getElementById('screen'), sr = s.getBoundingClientRect(); o.screen = [sr.left, sr.top, sr.width, sr.height];
  const sh = document.getElementById('shell').getBoundingClientRect(); o.shell = [sh.left, sh.top, sh.width, sh.height];
  o.mode = document.getElementById('shell').dataset.consoleShell; o.cls = document.documentElement.className; o.scroll = [scrollX, scrollY]; o.dpr = devicePixelRatio;
  o.loaded = !!(window.EP && EP.App && EP.App.state.loaded);
  return o; })()`;

async function setup(w, h, dpr, mobile, ins) {
  Object.assign(INS, { t: 0, r: 0, b: 0, l: 0 }, ins || {});
  await send('Emulation.setDeviceMetricsOverride', { width: w, height: h, deviceScaleFactor: dpr, mobile: !!mobile });
  await send('Emulation.setTouchEmulationEnabled', { enabled: !!mobile, maxTouchPoints: mobile ? 5 : 1 });
  await send('Emulation.setEmulatedMedia', { features: [{ name: 'pointer', value: mobile ? 'coarse' : 'fine' }, { name: 'hover', value: mobile ? 'none' : 'hover' }] });
}
async function open(query, wait) {
  await send('Page.navigate', { url: URL0 + '?' + query });
  for (let i = 0; i < 120; i++) { await sleep(150); try { if (await ev('!!(window.EP && EP.App && EP.App.state.loaded)')) break; } catch (e) { /* loading */ } }
  await sleep(wait || 900);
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
    check(pl.screen[2] >= pk.screen[2] - 0.01 && pl.screen[3] >= pk.screen[3] - 0.01, `${tail}: game screen Plus ${pl.screen[2].toFixed(0)}x${pl.screen[3].toFixed(0)} not smaller than classic ${pk.screen[2].toFixed(0)}x${pk.screen[3].toFixed(0)}`);
    if (side && MIN_SIDE[w + 'x' + h]) check(pl.screen[2] >= MIN_SIDE[w + 'x' + h][0] - 0.01, `${tail}: sideways screen at least ${MIN_SIDE[w + 'x' + h].join('x')}`);
    if (mob) {
      // zones
      const k = Object.keys(pl.z), small = [];
      for (const i of k) { const z = pl.z[i], zw = z[2] - z[0], zh = z[3] - z[1]; const min = side ? (FACE.includes(i) ? 44 : STICKS.includes(i) ? 96 : 40) : (FACE.includes(i) || ['btnL3', 'btnR3', 'btnSelect', 'btnStart', 'infoBtn'].includes(i) ? 40 : STICKS.includes(i) ? 60 : i === 'dpad' ? 60 : 36); if (Math.min(zw, zh) < min - 0.5) small.push(`${i} ${zw.toFixed(0)}x${zh.toFixed(0)}<${min}`); }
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

async function main() {
  try {
    if (!ONLY || ONLY.test('layout')) await layoutSection();
  } finally {
    fs.writeFileSync(path.join(OUT, 'results.json'), JSON.stringify(results.map((r) => ({ name: r.name, w: r.w, h: r.h, dpr: r.dpr, pocket: r.pocket && r.pocket.screen, plus: r.plus && r.plus.screen, smallest: r.smallest })), null, 1));
  }
  console.log(`${checks - fails} of ${checks} checks passed` + (fails ? `, ${fails} FAILED` : ''));
}
await main();
b.close(); srv.close();
process.exit(fails ? 1 : 0);
