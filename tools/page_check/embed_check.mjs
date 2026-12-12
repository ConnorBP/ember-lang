// node embed_check.mjs : drives the REAL console page (web/console/index.html) in chrome-headless-shell over CDP, framed the way the
// portfolio frames it, and checks the embed mode (web/console/embed.js, plan_RETRO_CONSOLE 4.B.15).
//   HS=/path/to/chrome-headless-shell OUT=/some/dir [PORT=9761 DBG=9763] [SHOTS=/dir for the pictures] [ONLY=<regex of section names>] node tools/page_check/embed_check.mjs [repo_root]
// It serves the repo on PORT, plus a same-origin parent page at /__parent that holds one iframe with the portfolio's attributes:
//   card     sandbox="allow-scripts allow-same-origin" tabindex="-1", at 1280x720 scaled down to a 320x180 card, and at the card's real
//            sizes (320x180, 400x225)
//   project  allow="clipboard-write; fullscreen", at several native sizes (game only, game and code, at device pixel ratio 1 and 2)
// Each frame is checked for: the cart asked for (or the notice for an unknown one), no phone shell class, no scrolling, every part inside
// the frame, whole device pixels per screen cell, sound on unless muted=1, the parent's focus left alone, and no change at all to
// localStorage (seeded beforehand with prefs and a draft that the page would otherwise use), even after typing in the editor.
// With shell=1 the whole handheld is checked too: its size and place, the stripe, brand and controls, the d-pad and the A, B, START and
// SELECT buttons pressing the console's input bits with a mouse and a touch, and the sound and link pills clear of the buttons.
// The 'sound' section frames the page from another origin (a second server on PORT+1: another origin, though the same site) in a
// sandboxed iframe, in a browser that lets sound start only after a click, and reads the page through CDP: sound is on after the first click and off with muted=1.
// Never the user's browser, never ports 8765-8768.
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import { execFileSync } from 'node:child_process';
import path from 'node:path';
import { launch, sleep } from '../display/gl/cdp.mjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
const PORT = +(process.env.PORT || 9761), DBG = +(process.env.DBG || 9763);
const SHOTS = process.env.SHOTS || path.join(OUT, 'shots');
fs.mkdirSync(SHOTS, { recursive: true });

const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.md': 'text/markdown' };
const ATTRS = {
  card: 'sandbox="allow-scripts allow-same-origin" tabindex="-1"',
  project: 'allow="clipboard-write; fullscreen"'
};
const srv = http.createServer((q, r) => {
  const url = new URL(q.url, 'http://x');
  if (url.pathname === '/__parent') {
    const p = url.searchParams, w = +p.get('w'), h = +p.get('h'), scale = +(p.get('scale') || 1);
    const box = scale === 1 ? '' : `width:${w * scale}px;height:${h * scale}px;overflow:hidden;`;
    const tf = scale === 1 ? '' : `transform:scale(${scale});transform-origin:0 0;`;
    r.writeHead(200, { 'content-type': 'text/html' });
    r.end(`<!DOCTYPE html><html><body style="margin:0;background:#ccd"><button id="parentButton">parent</button>` +
      `<div style="${box}"><iframe id="f" ${ATTRS[p.get('kind')]} src="${p.get('src')}" style="border:0;display:block;width:${w}px;height:${h}px;${tf}"></iframe></div></body></html>`);
    return;
  }
  let u = '/';
  try { u = decodeURIComponent(url.pathname); } catch (e) { r.writeHead(400); r.end(); return; }
  const f = path.join(root, u);
  if (!(f === root || f.startsWith(root + path.sep)) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  r.end(fs.readFileSync(f));
}).listen(PORT, '127.0.0.1');
const ORIGIN = 'http://127.0.0.1:' + PORT;
const PAGE = '/web/console/index.html';

let fails = 0, checks = 0;
function check(cond, msg) { checks++; console.log((cond ? 'ok   ' : 'FAIL ') + msg); if (!cond) fails++; }
const load = () => os.loadavg().map((x) => x.toFixed(1)).join(' ');
async function stopShell() {
  for (let i = 0; i < 50; i++) {
    try { execFileSync('pkill', ['-f', '--', '--remote-debugging-port=' + DBG]); } catch (e) { /* nothing left to stop */ }
    try { await fetch('http://127.0.0.1:' + DBG + '/json/version'); } catch (e) { return; }
    await sleep(100);
  }
}

const g = await launch(path.join(OUT, '.profile'), DBG);
const ev = (e) => g.ev(e);
const evj = async (e) => JSON.parse(await g.ev('JSON.stringify(' + e + ')'));
const wait = async (expr, ms = 90000) => { for (let t = 0; t < ms; t += 50) { if (await ev('!!(' + expr + ')')) return true; await sleep(50); } return false; };
const inFrame = (expr) => `(function () { const w = document.getElementById('f').contentWindow; return (function () { ${expr} }).call(w); })()`;
const errs = () => g.logs().filter((l) => /^(error|EXC)/.test(l));
const viewport = (width, height, dpr = 1) => g.send('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: dpr, mobile: false });
const shot = async (name) => { const r = await g.send('Page.captureScreenshot', { format: 'png' }); fs.writeFileSync(path.join(SHOTS, name + '.png'), Buffer.from(r.result.data, 'base64')); };

const SEED = { 'ember-pocket:v1:prefs': JSON.stringify({ cart: 'hello', keep: false, screen: 'off', muted: true, vol: 0.2 }), 'ember-pocket:v1:draft:last_ember': '// a draft the embed must never read\n' };
const storageNow = () => ev('JSON.stringify(Object.keys(localStorage).sort().map(function (k) { return [k, localStorage.getItem(k)]; }))');
const seedStorage = async () => {
  await g.nav(ORIGIN + '/web/console/README.md');
  await ev('localStorage.clear(); Object.entries(' + JSON.stringify(SEED) + ').forEach(function (e) { localStorage.setItem(e[0], e[1]); })');
};

const buttonsNow = () => evj(inFrame('return this.EP.App.state.buttons;'));
// parent-page coordinates of a point on an element of the frame; fx and fy are fractions of its box
const framePoint = (selector, fx, fy, scale) => evj(`(function () { const r = document.getElementById('f').getBoundingClientRect(), b = ${inFrame(`const r = this.document.querySelector(${JSON.stringify(selector)}).getBoundingClientRect(); return { x: r.left + r.width * ${fx}, y: r.top + r.height * ${fy} };`)}; return { x: r.left + b.x * ${scale}, y: r.top + b.y * ${scale} }; })()`);
async function pressButtons(name, o) {
  const scale = o.scale || 1;
  const wants = [['#btnA', 0.5, 0.5, 1 << 4, 'A'], ['#btnB', 0.5, 0.5, 1 << 5, 'B'], ['#btnStart', 0.5, 0.5, 1 << 6, 'START'], ['#btnSelect', 0.5, 0.5, 1 << 7, 'SELECT'],
    ['#dpad', 0.9, 0.5, 1 << 1, 'd-pad right'], ['#dpad', 0.1, 0.5, 1 << 0, 'd-pad left'], ['#dpad', 0.5, 0.1, 1 << 2, 'd-pad up'], ['#dpad', 0.5, 0.9, 1 << 3, 'd-pad down'], ['#dpad', 0.6, 0.95, 1 << 3, 'd-pad down at its tip, beside SELECT'], ['#dpad', 0.85, 0.85, (1 << 3) | (1 << 1), 'd-pad down-right corner, beside SELECT']];
  for (const [sel, fx, fy, bit, label] of wants) {
    const at = await framePoint(sel, fx, fy, scale);
    await g.send('Input.dispatchMouseEvent', { type: 'mousePressed', x: at.x, y: at.y, button: 'left', clickCount: 1 });
    await sleep(60);
    const down = await buttonsNow();
    await g.send('Input.dispatchMouseEvent', { type: 'mouseReleased', x: at.x, y: at.y, button: 'left', clickCount: 1 });
    await sleep(60);
    check(down === bit && (await buttonsNow()) === 0, name + ': a mouse press on ' + label + ' holds input mask ' + bit + ' and lets go (held ' + down + ')');
  }
  const at = await framePoint('#btnA', 0.5, 0.5, scale);
  await g.send('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [{ x: at.x, y: at.y }] });
  await sleep(60);
  const touched = await buttonsNow();
  await g.send('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] });
  await sleep(60);
  check(touched === 1 << 4 && (await buttonsNow()) === 0, name + ': a touch on A holds input bit 4 and lets go (held ' + touched + ')');
}

// one frame of the given kind; opts: w, h, dpr, scale, query, cart (the cart the page should run), layout, note (the unknown-cart notice),
// muted (true when the query says muted=1), shell (true when the whole handheld is expected), press (press the handheld's buttons), tiny, link, type (type in the editor)
async function frame(name, kind, o) {
  await viewport(o.vw || Math.ceil(o.w * (o.scale || 1)) + 40, o.vh || Math.ceil(o.h * (o.scale || 1)) + 60, o.dpr || 1);
  await seedStorage();
  const before = await storageNow();
  const src = PAGE + '?embed=1' + (o.query || '');
  await g.nav(ORIGIN + '/__parent?kind=' + kind + '&w=' + o.w + '&h=' + o.h + '&scale=' + (o.scale || 1) + '&src=' + encodeURIComponent(src));
  const up = await wait(inFrame('return !!(this.EP && this.EP.App && this.EP.App.state.loaded);'));
  check(up, name + ': the console loads in the frame (load ' + load() + ')');
  if (!up) return;
  await sleep(700);
  const s = await evj(inFrame(`
    const d = this.document, root = d.documentElement, EPA = this.EP.App, inner = { w: this.innerWidth, h: this.innerHeight };
    const box = function (e) { if (!e) return null; const r = e.getBoundingClientRect(); return { l: r.left, t: r.top, r: r.right, b: r.bottom, w: r.width, h: r.height }; };
    const shown = function (e) { return !!e && e.getClientRects().length > 0 && this.getComputedStyle(e).visibility !== 'hidden'; }.bind(this);
    const cv = d.getElementById('screen'), well = d.getElementById('screenWell');
    return { inner: inner, cls: root.className, cart: EPA.state.cartId, trapped: EPA.state.trapped, crashed: EPA.state.crashed,
      rsw: root.scrollWidth, sh: root.scrollHeight, bw: d.body.scrollWidth, bh: d.body.scrollHeight, scrollY: this.scrollY, scrollX: this.scrollX,
      canvas: box(cv), well: box(well), editor: shown(d.getElementById('editor')) ? box(d.getElementById('editor')) : null,
      toolbar: shown(d.getElementById('toolbar')) ? box(d.getElementById('toolbar')) : null,
      statusbar: shown(d.getElementById('statusbar')) ? box(d.getElementById('statusbar')) : null, ew: root.style.getPropertyValue('--ew'),
      sw: parseFloat(d.getElementById('shell').style.getPropertyValue('--sw')),
      open: (function () { const a = d.querySelector('a.embed-open'); return a ? { shown: shown(a), href: a.getAttribute('href'), target: a.target, rel: a.rel } : null; })(),
      muted: EPA.state.muted, soundText: d.getElementById('btnSound').textContent, soundShown: shown(d.getElementById('btnSound')),
      note: shown(d.getElementById('embedNote')) ? d.getElementById('embedNote').textContent : '',
      active: d.activeElement && d.activeElement.tagName, ed: EPA.editor().getValue().slice(0, 60), dpr: this.devicePixelRatio,
      codeChip: shown(d.getElementById('codeChip')), top: shown(d.querySelector('.top')), controls: shown(d.getElementById('controls')),
      shellBox: box(d.getElementById('shell')), stripe: shown(d.querySelector('.stripe')), brand: shown(d.querySelector('.brand')), grille: shown(d.querySelector('.grille')),
      info: shown(d.getElementById('infoBtn')), keymap: shown(d.getElementById('keymap')), soundBox: box(d.getElementById('btnSound')),
      linkBox: (function () { const a = d.querySelector('a.embed-open'); return a && shown(a) ? box(a) : null; })(),
      pads: Array.prototype.map.call(d.querySelectorAll('[data-bit]'), function (b) { return box(b); }).concat([box(d.getElementById('dpad'))]) };`));
  const inside = (b, tol = 0.6) => b && b.l >= -tol && b.t >= -tol && b.r <= s.inner.w + tol && b.b <= s.inner.h + tol;
  check(s.inner.w === o.w && s.inner.h === o.h, name + ': the frame is ' + o.w + 'x' + o.h + ' CSS px inside ' + JSON.stringify(s.inner));
  check(!/\bph\b|ph-bar|ph-float/.test(s.cls) && /\bembed\b/.test(s.cls), name + ': embed class on html and no phone shell class: "' + s.cls + '"');
  check(s.cls.indexOf('embed-' + o.layout) >= 0, name + ': the ' + o.layout + ' layout is chosen: "' + s.cls + '"');
  check(s.rsw <= s.inner.w && s.sh <= s.inner.h && s.bw <= s.inner.w && s.bh <= s.inner.h && s.scrollX === 0 && s.scrollY === 0, name + ': the page does not scroll ' + JSON.stringify({ sw: s.rsw, sh: s.sh, bw: s.bw, bh: s.bh }));
  check(!s.codeChip && !s.top, name + ': no page header or Code chip');
  check(s.controls === !!o.shell && s.stripe === !!o.shell && s.brand === !!o.shell, name + ': the stripe, brand and controls are ' + (o.shell ? 'shown' : 'hidden') + ' (controls ' + s.controls + ', stripe ' + s.stripe + ', brand ' + s.brand + ')');
  check(/\bembed-shell\b/.test(s.cls) === !!o.shell, name + ': the embed-shell class is ' + (o.shell ? 'on' : 'off') + ': "' + s.cls + '"');
  check(s.cart === o.cart && !s.trapped && !s.crashed, name + ': runs ' + o.cart + ' (is ' + s.cart + ')');
  check(inside(s.well) && inside(s.canvas), name + ': the screen is inside the frame ' + JSON.stringify(s.canvas));
  const cells = s.canvas.w * s.dpr / 160;
  check(Math.abs(cells - Math.round(cells)) < 0.01 && Math.round(cells) >= 1, name + ': whole device pixels per cell (' + cells.toFixed(3) + ' at dpr ' + s.dpr + ')');
  if (o.shell) {
    const sb = s.shellBox, ratio = sb.h / sb.w;
    check(inside(sb) && sb.w <= s.sw + 0.6 && sb.w >= s.sw - 0.6, name + ': the handheld is inside the frame and as wide as planned (' + sb.w.toFixed(1) + ' of ' + s.sw + ')');
    check(ratio > 1.55 && ratio < 1.62, name + ': the handheld keeps its proportions (' + ratio.toFixed(3) + ')');
    check(s.well.l >= sb.l && s.well.r <= sb.r && s.well.t >= sb.t && s.well.b <= sb.b && s.canvas.w >= 160 / s.dpr, name + ': the screen is inside the handheld');
    check(s.grille && !s.info && !s.keymap, name + ': the grille stays and the "?" keys button is gone');
    check(s.pads.length === 5 && s.pads.every((b) => b.w > 8 && b.h > 8 && b.l >= sb.l && b.r <= sb.r && b.t >= sb.t && b.b <= sb.b), name + ': the d-pad, A, B, START and SELECT are inside the handheld');
    const apart = (p) => !p || s.pads.every((b) => p.r <= b.l || p.l >= b.r || p.b <= b.t || p.t >= b.b);
    check(apart(s.soundBox) && apart(s.linkBox), name + ': the sound and link pills do not sit on a button');
    check(o.layout !== 'game' || (s.soundBox && s.soundBox.l >= sb.l && s.soundBox.r <= sb.r && s.soundBox.t >= sb.t && s.soundBox.b <= sb.b), name + ': ' + (o.layout === 'game' ? 'the sound button is on the handheld' : 'the sound button is in the toolbar'));
    if (o.layout === 'game') check(Math.abs((sb.l + sb.r) / 2 - s.inner.w / 2) <= 2 && Math.abs((sb.t + sb.b) / 2 - s.inner.h / 2) <= 2, name + ': the handheld is centred in the frame');
  }
  if (o.layout === 'game') {
    check(s.editor === null && s.toolbar === null, name + ': game only: no editor or toolbar');
    if (!o.shell) check(s.well.w >= s.inner.w - 1 && s.well.h >= s.inner.h - 1, name + ': the screen well fills the frame');
  } else {
    check(inside(s.editor) && inside(s.toolbar) && inside(s.statusbar), name + ': the toolbar, editor and status bar are inside the frame ' + JSON.stringify({ editor: s.editor, toolbar: s.toolbar, status: s.statusbar }));
    check(s.toolbar && s.toolbar.h < 50, name + ': the toolbar is one row (' + (s.toolbar && Math.round(s.toolbar.h)) + ' px)');
    check((o.shell || Math.floor(s.sw * s.dpr / 160) === Math.round(s.canvas.w * s.dpr / 160)) && s.canvas.l >= s.well.l - 0.6 && s.canvas.r <= s.well.r + 0.6, name + ': the screen has the cells planned for it, inside its box (--sw ' + s.sw + ', canvas ' + s.canvas.w.toFixed(2) + ')');
    check(s.editor && s.editor.h >= 100 && s.editor.w >= 200, name + ': the editor is big enough to use (' + (s.editor && Math.round(s.editor.w)) + 'x' + (s.editor && Math.round(s.editor.h)) + ')');
    check(o.layout === 'side' ? s.editor.l >= s.canvas.r - 1 : s.editor.t >= s.canvas.b - 1, name + ': the editor is ' + (o.layout === 'side' ? 'right of' : 'below') + ' the screen');
  }
  const wantLink = !o.tiny && o.link !== false;
  const wantMuted = o.muted === true;
  check(s.open && (s.open.shown === wantLink) && s.open.target === '_blank' && /noopener/.test(s.open.rel) && s.open.href === ORIGIN + '/web/console/index.html?cart=' + o.cart,
    name + ': the open-full-page link is ' + (wantLink ? 'shown' : 'hidden') + ' and names the cart: ' + JSON.stringify(s.open));
  check((s.soundText === 'Muted') === wantMuted && s.muted === wantMuted, name + ': sound is ' + (wantMuted ? 'off' : 'on') + ' (button says ' + s.soundText + ')');
  if (o.layout === 'game') check(s.soundShown === !o.tiny, name + ': the sound button is ' + (o.tiny ? 'hidden at this size' : 'shown over the screen'));
  check(o.note ? s.note.indexOf(o.note) >= 0 : s.note === '', name + ': ' + (o.note ? 'the notice names the missing cart: ' + s.note : 'no notice'));
  check(s.ed.indexOf('a draft the embed') < 0, name + ': the stored draft was not read');
  check(await ev('document.activeElement === document.body') && s.active === 'BODY', name + ': the page around the frame keeps the focus (inner ' + s.active + ')');

  if (o.layout !== 'game') {
    const at = await evj(`(function () { const r = document.getElementById('f').getBoundingClientRect(), b = ${inFrame("const r = this.document.getElementById('btnSound').getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2 };")}; return { x: r.left + b.x * ${o.scale || 1}, y: r.top + b.y * ${o.scale || 1} }; })()`);
    for (const type of ['mousePressed', 'mouseReleased']) await g.send('Input.dispatchMouseEvent', { type, x: at.x, y: at.y, button: 'left', clickCount: 1 });
    await sleep(200);
    const innerActive = await evj(inFrame("const a = this.document.activeElement; return a && (a.id || a.tagName);"));
    check(innerActive === 'shell', name + ': after clicking Sound the keys go to the console, not the page around it (' + innerActive + ')');
  }
  if (o.press) await pressButtons(name, o);
  if (o.type && o.layout !== 'game') {
    await ev(inFrame('const e = this.EP.App.editor(); e.focus(); e.selectAll();'));
    await g.send('Input.insertText', { text: '// typed in the embed\n' });
    await sleep(1800);
    check((await evj(inFrame('return this.EP.App.editor().getValue().indexOf("typed in the embed") >= 0;'))) === true, name + ': typing in the editor works');
  }
  check((await storageNow()) === before, name + ': localStorage is exactly as it was before the frame loaded');
  if (o.shot) await shot(o.shot);
  const e = errs();
  check(e.length === 0, name + ': no console errors or exceptions' + (e.length ? ': ' + e[0] : ''));
}

async function soundSection(first, second) {
  const parentPort = PORT + 1;
  const parentSrv = http.createServer((q, r) => {
    const src = new URL(q.url, 'http://x').searchParams.get('src');
    r.writeHead(200, { 'content-type': 'text/html' });
    r.end(`<!DOCTYPE html><html><body style="margin:0;background:#ccd"><iframe id="f" ${ATTRS.card} src="${ORIGIN}${src}" style="border:0;display:block;width:1280px;height:720px"></iframe></body></html>`);
  }).listen(parentPort, '127.0.0.1');
  const port2 = DBG + 1;
  const g2 = await launch(path.join(OUT, '.profile2'), port2, ['--autoplay-policy=user-gesture-required']);
  const stop2 = () => { try { execFileSync('pkill', ['-f', '--', '--remote-debugging-port=' + port2]); } catch (e) { /* already gone */ } };
  try {
    await g2.send('Emulation.setDeviceMetricsOverride', { width: 1300, height: 740, deviceScaleFactor: 1, mobile: false });
    for (const [label, query, muted] of [['default', '', false], ['muted=1', '&muted=1', true], ['muted=0', '&muted=0', false], ['shell and muted=1', '&shell=1&muted=1', true], ['shell', '&shell=1', false], ['the code view and shell', '&view=code&shell=1', false]]) {
      await g2.nav('http://127.0.0.1:' + parentPort + '/__parent?src=' + encodeURIComponent(PAGE + '?embed=1&cart=' + second + query));
      const frameId = (await g2.send('Page.getFrameTree')).result.frameTree.childFrames[0].frame.id;
      const context = () => { const c = g2.events.filter((e) => e.method === 'Runtime.executionContextCreated' && e.params.context.auxData && e.params.context.auxData.frameId === frameId && e.params.context.auxData.isDefault); return c.length ? c[c.length - 1].params.context.id : null; };
      const inside = async (expr) => { const r = await g2.send('Runtime.evaluate', { expression: expr, contextId: context(), returnByValue: true }); return r.result && r.result.result ? r.result.result.value : undefined; };
      const state = () => inside("JSON.stringify({ audio: EP.App.state.audio, muted: EP.App.state.muted, text: document.getElementById('btnSound').textContent, keys: Object.keys(localStorage), origin: location.origin, top: (function () { try { return window.top.location.href; } catch (e) { return 'blocked'; } })() })").then((t) => t && JSON.parse(t));
      let up = false;
      for (let t = 0; t < 90000 && !up; t += 100) { up = context() !== null && (await inside('!!(window.EP && EP.App && EP.App.state.loaded)')) === true; if (!up) await sleep(100); }
      check(up, 'sound ' + label + ': the page loads in the cross-origin frame');
      if (!up) continue;
      await sleep(400);
      const before = await state();
      check(before.top === 'blocked' && before.origin === ORIGIN, 'sound ' + label + ': the frame really is another origin than its parent (' + before.top + ')');
      check(before.audio !== 'running', 'sound ' + label + ': nothing is running before a click (audio ' + before.audio + ')');
      const probe = await inside("(function () { const c = new AudioContext(); const s = c.state; c.close(); return s; })()");
      check(probe === 'suspended', 'sound ' + label + ': the browser really holds sound back until a click (a new audio context is ' + probe + ')');
      check(before.muted === muted && before.text === (muted ? 'Muted' : 'Sound'), 'sound ' + label + ': before the click it is ' + (muted ? 'muted' : 'on') + ' (' + before.text + ')');
      const spot = await inside("JSON.stringify((function () { const e = document.getElementById('shell'), r = e.getBoundingClientRect(); return { x: r.left + r.width * 0.5, y: r.top + r.height * 0.3 }; })())");
      const p = JSON.parse(spot);
      for (const type of ['mousePressed', 'mouseReleased']) await g2.send('Input.dispatchMouseEvent', { type, x: p.x, y: p.y, button: 'left', clickCount: 1 });
      let after = await state();
      for (let t = 0; t < 3000 && !muted && after.audio !== 'running'; t += 100) { await sleep(100); after = await state(); }
      check(muted ? after.muted === true : after.audio === 'running' && after.muted === false, 'sound ' + label + ': after the first click on the screen ' + (muted ? 'it stays muted' : 'sound is running and not muted') + ' (audio ' + after.audio + ', muted ' + after.muted + ')');
      check(after.keys.length === 0, 'sound ' + label + ': nothing was written to localStorage (' + after.keys.join(',') + ')');
      if (!muted) {
        await inside("document.getElementById('btnSound').click()");
        await sleep(200);
        const off = await state();
        check(off.muted === true && off.text === 'Muted' && off.keys.length === 0, 'sound ' + label + ': the sound button mutes it and still writes nothing (' + off.text + ', keys ' + off.keys.length + ')');
        await inside("document.getElementById('btnSound').click()");
        await sleep(200);
        const on = await state();
        check(on.muted === false && on.text === 'Sound' && on.keys.length === 0, 'sound ' + label + ': the sound button turns it back on (' + on.text + ')');
      }
    }
    await g2.nav('http://127.0.0.1:' + parentPort + '/__parent?src=' + encodeURIComponent(PAGE + '?embed=1&shell=1&cart=' + second));
    {
      const frameId = (await g2.send('Page.getFrameTree')).result.frameTree.childFrames[0].frame.id;
      const context = () => { const c = g2.events.filter((e) => e.method === 'Runtime.executionContextCreated' && e.params.context.auxData && e.params.context.auxData.frameId === frameId && e.params.context.auxData.isDefault); return c.length ? c[c.length - 1].params.context.id : null; };
      const inside = async (expr) => { const r = await g2.send('Runtime.evaluate', { expression: expr, contextId: context(), returnByValue: true }); return r.result && r.result.result ? r.result.result.value : undefined; };
      const state = async () => JSON.parse(await inside("JSON.stringify({ audio: EP.App.state.audio, muted: EP.App.state.muted, text: document.getElementById('btnSound').textContent, keys: Object.keys(localStorage).length })"));
      let up = false;
      for (let t = 0; t < 90000 && !up; t += 100) { up = context() !== null && (await inside('!!(window.EP && EP.App && EP.App.state.loaded)')) === true; if (!up) await sleep(100); }
      check(up, 'sound pill: the handheld loads in the cross-origin frame');
      await sleep(400);
      const spot = JSON.parse(await inside("JSON.stringify((function () { const r = document.getElementById('btnSound').getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2 }; })())"));
      const press = async () => { for (const type of ['mousePressed', 'mouseReleased']) await g2.send('Input.dispatchMouseEvent', { type, x: spot.x, y: spot.y, button: 'left', clickCount: 1 }); await sleep(300); return state(); };
      const first = await press();
      check(first.muted === true && first.text === 'Muted' && first.keys === 0, 'sound pill: a real press on the pill in the handheld mutes it (' + first.text + ')');
      const second = await press();
      check(second.muted === false && second.text === 'Sound' && second.audio === 'running' && second.keys === 0, 'sound pill: a second press turns it back on and sound runs (' + second.text + ', ' + second.audio + ')');
    }
    const e = g2.logs().filter((l) => /^(error|EXC)/.test(l));
    check(e.length === 0, 'sound: no console errors in the cross-origin runs' + (e.length ? ': ' + e[0] : ''));
  } finally { g2.close(); stop2(); parentSrv.close(); }
}

const sect = async (name, fn) => { if (process.env.ONLY && !new RegExp(process.env.ONLY).test(name)) return; try { await fn(); } catch (e) { check(false, name + ' threw ' + String(e && e.message).slice(0, 300)); } };

try {
  console.log('== embed.js is loaded');
  await g.nav(ORIGIN + PAGE);
  check(await wait('window.EP && EP.Embed && EP.App && EP.App.state.loaded'), 'the plain page loads with EP.Embed (load ' + load() + ')');
  check(await ev("!document.documentElement.classList.contains('embed') && !!document.getElementById('toolbar').offsetParent"), 'the plain page is not in embed mode');
  const carts = await evj("Array.prototype.map.call(document.getElementById('cartPick').options, function (o) { return o.value; })");
  const first = carts[0], second = carts.find((c) => c !== first);
  console.log('carts: ' + carts.join(', '));

  await sect('card', async () => {
    console.log('== card: sandbox="allow-scripts allow-same-origin" tabindex=-1');
    await frame('card 1280x720 scaled', 'card', { w: 1280, h: 720, scale: 0.25, vw: 360, vh: 240, layout: 'game', query: '&link=0&muted=1', link: false, muted: true, cart: first, shot: 'card_scaled' });
    await frame('card named', 'card', { w: 1280, h: 720, scale: 0.25, vw: 360, vh: 240, layout: 'game', query: '&muted=1&cart=' + second, muted: true, cart: second });
    await frame('card 320x180', 'card', { w: 320, h: 180, layout: 'game', tiny: true, query: '&muted=1&cart=' + second, muted: true, cart: second, shot: 'card_320x180' });
    await frame('card 320x180 with sound on by default', 'card', { w: 320, h: 180, layout: 'game', tiny: true, query: '&cart=' + second, cart: second });
    await frame('card 320x180 asking for the handheld falls back to the bare screen', 'card', { w: 320, h: 180, layout: 'game', tiny: true, query: '&shell=1&muted=1&cart=' + second, muted: true, cart: second });
    await frame('card 400x225', 'card', { w: 400, h: 225, layout: 'game', tiny: true, query: '&muted=1&cart=' + second, muted: true, cart: second, shot: 'card_400x225' });
  });

  await sect('project', async () => {
    console.log('== project: allow="clipboard-write; fullscreen"');
    await frame('project game 640x360', 'project', { w: 640, h: 360, layout: 'game', query: '&cart=' + second, cart: second, shot: 'project_game_640x360' });
    await frame('project game 960x540 unmuted', 'project', { w: 960, h: 540, layout: 'game', query: '&muted=0&cart=' + second, cart: second });
    await frame('project game 640x360 at dpr 2', 'project', { w: 640, h: 360, dpr: 2, layout: 'game', cart: first });
    await frame('project code 1000x600', 'project', { w: 1000, h: 600, layout: 'side', query: '&view=code&cart=' + second, cart: second, type: true, shot: 'project_code_1000x600' });
    await frame('project code 700x520', 'project', { w: 700, h: 520, layout: 'side', query: '&view=code&cart=' + second, cart: second, type: true, shot: 'project_code_700x520' });
    await frame('project code 400x560', 'project', { w: 400, h: 560, layout: 'stack', query: '&view=code', cart: first, shot: 'project_code_400x560' });
    await frame('project code 640x360', 'project', { w: 640, h: 360, layout: 'side', query: '&view=code&cart=' + second, cart: second });
    await frame('project code 600x300', 'project', { w: 600, h: 300, layout: 'side', query: '&view=code&cart=' + second, cart: second, shot: 'project_code_600x300' });
    await frame('project code 480x360 at dpr 2', 'project', { w: 480, h: 360, dpr: 2, layout: 'side', query: '&view=code&cart=' + second, cart: second });
    await frame('project code 760x480', 'project', { w: 760, h: 480, layout: 'side', query: '&view=code&cart=' + second, cart: second });
    await frame('project code 1280x720 at dpr 1.5', 'project', { w: 1280, h: 720, dpr: 1.5, layout: 'side', query: '&view=code&cart=' + second, cart: second, shot: 'project_code_1280x720_dpr1.5' });
    await frame('project code 700x520 at dpr 1.5', 'project', { w: 700, h: 520, dpr: 1.5, layout: 'side', query: '&view=code&cart=' + second, cart: second });
    await frame('project code 1000x600 at dpr 3', 'project', { w: 1000, h: 600, dpr: 3, layout: 'side', query: '&view=code&cart=' + second, cart: second });
    await frame('project code 800x700 stacked', 'project', { w: 800, h: 700, layout: 'stack', query: '&view=code&cart=' + second, cart: second });
    await frame('project code 330x300 has no room', 'project', { w: 330, h: 300, layout: 'game', tiny: true, query: '&view=code', cart: first });
    await frame('project code 320x240 has no room', 'project', { w: 320, h: 240, layout: 'game', tiny: true, query: '&view=code', cart: first });
    await frame('project game 160x144, the smallest whole screen', 'project', { w: 160, h: 144, layout: 'game', tiny: true, cart: first });
    await frame('project game 80x72 at dpr 2', 'project', { w: 80, h: 72, dpr: 2, layout: 'game', tiny: true, cart: first });
    await frame('project link=0', 'project', { w: 640, h: 360, layout: 'game', link: false, query: '&link=0&cart=' + second, cart: second });
    await frame('project frame= is ignored in an iframe', 'project', { w: 640, h: 360, layout: 'game', query: '&frame=1280x720&cart=' + second, cart: second });
    await frame('project code frame= is ignored in an iframe', 'project', { w: 640, h: 360, layout: 'side', query: '&view=code&frame=1280x720&cart=' + second, cart: second });
    await frame('project game 1280x720 with frame=320x180', 'project', { w: 1280, h: 720, layout: 'game', query: '&frame=320x180&cart=' + second, cart: second });
    await frame('project code too small 300x200', 'project', { w: 300, h: 200, layout: 'game', tiny: true, query: '&view=code', cart: first });
  });

  await sect('shell', async () => {
    console.log('== shell=1: the whole handheld in the frame');
    const q = '&shell=1&cart=' + second;
    await frame('shell game 1280x720', 'project', { w: 1280, h: 720, layout: 'game', shell: true, press: true, query: q, cart: second, shot: 'shell_game_1280x720' });
    await frame('shell game 640x360', 'project', { w: 640, h: 360, layout: 'game', shell: true, press: true, query: q, cart: second, shot: 'shell_game_640x360' });
    await frame('shell game 375x667 at dpr 3', 'project', { w: 375, h: 667, dpr: 3, layout: 'game', shell: true, press: true, query: q, cart: second, shot: 'shell_game_375x667' });
    await frame('shell game 375x667 at dpr 1', 'project', { w: 375, h: 667, layout: 'game', shell: true, query: q, cart: second });
    await frame('shell game 640x360 at dpr 2', 'project', { w: 640, h: 360, dpr: 2, layout: 'game', shell: true, query: q, cart: second });
    await frame('shell game 640x360 at dpr 1.5 has no room for a handheld: the bare screen', 'project', { w: 640, h: 360, dpr: 1.5, layout: 'game', query: q, cart: second });
    await frame('shell game 640x360 at dpr 1.25 has no room for a handheld: the bare screen', 'project', { w: 640, h: 360, dpr: 1.25, layout: 'game', query: q, cart: second });
    await frame('shell game 960x540 at dpr 1.5', 'project', { w: 960, h: 540, dpr: 1.5, layout: 'game', shell: true, query: q, cart: second });
    await frame('shell game 228x348, the smallest handheld', 'project', { w: 228, h: 348, layout: 'game', shell: true, query: q, cart: second });
    await frame('shell game 1280x720 muted and no link', 'project', { w: 1280, h: 720, layout: 'game', shell: true, link: false, muted: true, query: '&shell=1&muted=1&link=0&cart=' + second, cart: second });
    await frame('shell=full is the same as shell=1', 'project', { w: 640, h: 360, layout: 'game', shell: true, query: '&shell=full&cart=' + second, cart: second });
    await frame('shell game 320x180 is too small: the bare screen', 'project', { w: 320, h: 180, layout: 'game', tiny: true, query: q, cart: second });
    await frame('shell game 639x339 is one pixel short: the bare screen', 'project', { w: 639, h: 339, layout: 'game', query: q, cart: second });
    await frame('shell=0 keeps the bare screen', 'project', { w: 640, h: 360, layout: 'game', query: '&shell=0&cart=' + second, cart: second });
    await frame('shell code 1280x720', 'project', { w: 1280, h: 720, layout: 'side', shell: true, query: '&shell=1&view=code&cart=' + second, cart: second, type: true, press: true, shot: 'shell_code_1280x720' });
    await frame('shell code 1000x600', 'project', { w: 1000, h: 600, layout: 'side', shell: true, query: '&shell=1&view=code&cart=' + second, cart: second, type: true, shot: 'shell_code_1000x600' });
    await frame('shell code 1000x600 at dpr 2', 'project', { w: 1000, h: 600, dpr: 2, layout: 'side', shell: true, query: '&shell=1&view=code&cart=' + second, cart: second });
    await frame('shell code 800x1000 stacked', 'project', { w: 800, h: 1000, layout: 'stack', shell: true, query: '&shell=1&view=code&cart=' + second, cart: second, shot: 'shell_code_800x1000' });
    await frame('shell code 700x520 is beside the editor', 'project', { w: 700, h: 520, layout: 'side', shell: true, query: '&shell=1&view=code&cart=' + second, cart: second });
    await frame('shell code 400x560 has no room: the bare screen over the editor', 'project', { w: 400, h: 560, layout: 'stack', query: '&shell=1&view=code&cart=' + second, cart: second });
    await frame('shell code 320x240 has no room: the bare screen', 'project', { w: 320, h: 240, layout: 'game', tiny: true, query: '&shell=1&view=code', cart: first });
  });

  await sect('sound', async () => {
    console.log('== sound: on after the first click, in a sandboxed iframe on another origin');
    await soundSection(first, second);
  });

  await sect('cart names', async () => {
    console.log('== the cart is looked up by name, in the runtime list');
    const upper = second.toUpperCase().replace(/_/g, '-');
    await frame('cart name in capitals with a dash', 'project', { w: 640, h: 360, layout: 'game', query: '&cart=' + upper, cart: second });
    await frame('unknown cart', 'project', { w: 640, h: 360, layout: 'game', query: '&cart=no_such_cart', cart: first, note: 'no_such_cart', shot: 'project_unknown_cart' });
    await frame('unknown cart in a card', 'card', { w: 320, h: 180, layout: 'game', tiny: true, query: '&cart=no_such_cart', cart: first, note: 'no_such_cart' });
  });

  await sect('plain page', async () => {
    console.log('== the plain page opens the cart a link names');
    await viewport(1100, 800, 1);
    await seedStorage();
    await g.nav(ORIGIN + PAGE + '?cart=' + second.toUpperCase());
    check(await wait('window.EP && EP.App && EP.App.state.loaded'), 'plain: the page loads');
    check(await ev('EP.App.state.cartId') === second, 'plain: ?cart= opens ' + second);
    check(await ev("!document.documentElement.classList.contains('embed')"), 'plain: not in embed mode');
  });

  await sect('frame', async () => {
    console.log('== frame=WxH lays a page out at that size outside an iframe');
    await viewport(900, 700, 1);
    await g.nav(ORIGIN + PAGE + '?embed=1&view=code&frame=500x400');
    check(await wait('window.EP && EP.App && EP.App.state.loaded'), 'frame: the page loads');
    const r = await evj(`{ body: document.body.getBoundingClientRect().toJSON(), well: document.getElementById('screenWell').getBoundingClientRect().toJSON(), editor: document.getElementById('editor').getBoundingClientRect().toJSON(), cls: document.documentElement.className }`);
    check(Math.round(r.body.width) === 500 && Math.round(r.body.height) === 400, 'frame: outside an iframe the body is 500x400 in a 900x700 window ' + JSON.stringify({ w: r.body.width, h: r.body.height }));
    check(r.editor.bottom <= 400.5 && r.editor.right <= 500.5 && r.well.right <= 500.5, 'frame: the screen and editor sit inside 500x400');
    await g.nav(ORIGIN + PAGE + '?embed=1&frame=10x10');
    check(await wait('window.EP && EP.App && EP.App.state.loaded'), 'frame: a bad size is ignored and the page loads');
    check(await ev("document.documentElement.style.getPropertyValue('--ew') === innerWidth + 'px'"), 'frame: a bad size falls back to the window');
  });

  const e = errs();
  check(e.length === 0, 'no console errors or exceptions overall' + (e.length ? ': ' + e[0] : ''));
} catch (e) {
  check(false, 'threw ' + (e && e.stack));
} finally { g.close(); await stopShell(); }

console.log('embed_check: ' + checks + ' checks, ' + fails + ' failed, load ' + load());
srv.close();
console.log(fails ? 'embed_check: FAIL' : 'embed_check: PASS');
process.exit(fails ? 1 : 0);
