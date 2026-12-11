// node embed_check.mjs : drives the REAL console page (web/console/index.html) in chrome-headless-shell over CDP, framed the way the
// portfolio frames it, and checks the embed mode (web/console/embed.js, plan_RETRO_CONSOLE 4.B.15).
//   HS=/path/to/chrome-headless-shell OUT=/some/dir [PORT=9761 DBG=9763] [SHOTS=/dir for the pictures] [ONLY=<regex of section names>] node tools/page_check/embed_check.mjs [repo_root]
// It serves the repo on PORT, plus a same-origin parent page at /__parent that holds one iframe with the portfolio's attributes:
//   card     sandbox="allow-scripts allow-same-origin" tabindex="-1", at 1280x720 scaled down to a 320x180 card, and at the card's real
//            sizes (320x180, 400x225)
//   project  allow="clipboard-write; fullscreen", at several native sizes (game only, game and code, at device pixel ratio 1 and 2)
// Each frame is checked for: the cart asked for (or the notice for an unknown one), no phone shell class, no scrolling, every part inside
// the frame, whole device pixels per screen cell, sound off unless muted=0, the parent's focus left alone, and no change at all to
// localStorage (seeded beforehand with prefs and a draft that the page would otherwise use), even after typing in the editor.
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

const SEED = { 'ember-pocket:v1:prefs': JSON.stringify({ cart: 'hello', keep: false, screen: 'off', muted: false, vol: 0.2 }), 'ember-pocket:v1:draft:last_ember': '// a draft the embed must never read\n' };
const storageNow = () => ev('JSON.stringify(Object.keys(localStorage).sort().map(function (k) { return [k, localStorage.getItem(k)]; }))');
const seedStorage = async () => {
  await g.nav(ORIGIN + '/web/console/README.md');
  await ev('localStorage.clear(); Object.entries(' + JSON.stringify(SEED) + ').forEach(function (e) { localStorage.setItem(e[0], e[1]); })');
};

// one frame of the given kind; opts: w, h, dpr, scale, query, cart (the cart the page should run), note (the unknown-cart notice), muted, view, type (type in the editor)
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
      soundText: d.getElementById('btnSound').textContent, soundShown: shown(d.getElementById('btnSound')),
      note: shown(d.getElementById('embedNote')) ? d.getElementById('embedNote').textContent : '',
      active: d.activeElement && d.activeElement.tagName, ed: EPA.editor().getValue().slice(0, 60), dpr: this.devicePixelRatio,
      codeChip: shown(d.getElementById('codeChip')), top: shown(d.querySelector('.top')), controls: shown(d.getElementById('controls')) };`));
  const inside = (b, tol = 0.6) => b && b.l >= -tol && b.t >= -tol && b.r <= s.inner.w + tol && b.b <= s.inner.h + tol;
  check(s.inner.w === o.w && s.inner.h === o.h, name + ': the frame is ' + o.w + 'x' + o.h + ' CSS px inside ' + JSON.stringify(s.inner));
  check(!/\bph\b|ph-bar|ph-float/.test(s.cls) && /\bembed\b/.test(s.cls), name + ': embed class on html and no phone shell class: "' + s.cls + '"');
  check(s.cls.indexOf('embed-' + o.layout) >= 0, name + ': the ' + o.layout + ' layout is chosen: "' + s.cls + '"');
  check(s.rsw <= s.inner.w && s.sh <= s.inner.h && s.bw <= s.inner.w && s.bh <= s.inner.h && s.scrollX === 0 && s.scrollY === 0, name + ': the page does not scroll ' + JSON.stringify({ sw: s.rsw, sh: s.sh, bw: s.bw, bh: s.bh }));
  check(!s.codeChip && !s.top && !s.controls, name + ': no page header, console controls or Code chip');
  check(s.cart === o.cart && !s.trapped && !s.crashed, name + ': runs ' + o.cart + ' (is ' + s.cart + ')');
  check(inside(s.well) && inside(s.canvas), name + ': the screen is inside the frame ' + JSON.stringify(s.canvas));
  const cells = s.canvas.w * s.dpr / 160;
  check(Math.abs(cells - Math.round(cells)) < 0.01 && Math.round(cells) >= 1, name + ': whole device pixels per cell (' + cells.toFixed(3) + ' at dpr ' + s.dpr + ')');
  if (o.layout === 'game') {
    check(s.editor === null && s.toolbar === null, name + ': game only: no editor or toolbar');
    check(s.well.w >= s.inner.w - 1 && s.well.h >= s.inner.h - 1, name + ': the screen well fills the frame');
  } else {
    check(inside(s.editor) && inside(s.toolbar) && inside(s.statusbar), name + ': the toolbar, editor and status bar are inside the frame ' + JSON.stringify({ editor: s.editor, toolbar: s.toolbar, status: s.statusbar }));
    check(s.toolbar && s.toolbar.h < 50, name + ': the toolbar is one row (' + (s.toolbar && Math.round(s.toolbar.h)) + ' px)');
    check(Math.floor(s.sw * s.dpr / 160) === Math.round(s.canvas.w * s.dpr / 160) && s.canvas.l >= s.well.l - 0.6 && s.canvas.r <= s.well.r + 0.6, name + ': the screen has the cells planned for it, inside its box (--sw ' + s.sw + ', canvas ' + s.canvas.w.toFixed(2) + ')');
    check(s.editor && s.editor.h >= 100 && s.editor.w >= 200, name + ': the editor is big enough to use (' + (s.editor && Math.round(s.editor.w)) + 'x' + (s.editor && Math.round(s.editor.h)) + ')');
    check(o.layout === 'side' ? s.editor.l >= s.canvas.r - 1 : s.editor.t >= s.canvas.b - 1, name + ': the editor is ' + (o.layout === 'side' ? 'right of' : 'below') + ' the screen');
  }
  const wantLink = !o.tiny && o.link !== false;
  check(s.open && (s.open.shown === wantLink) && s.open.target === '_blank' && /noopener/.test(s.open.rel) && s.open.href === ORIGIN + '/web/console/index.html?cart=' + o.cart,
    name + ': the open-full-page link is ' + (wantLink ? 'shown' : 'hidden') + ' and names the cart: ' + JSON.stringify(s.open));
  check((s.soundText === 'Muted') === (o.muted !== false), name + ': sound is ' + (o.muted === false ? 'on' : 'off') + ' (button says ' + s.soundText + ')');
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
    await frame('card 1280x720 scaled', 'card', { w: 1280, h: 720, scale: 0.25, vw: 360, vh: 240, layout: 'game', cart: first, shot: 'card_scaled' });
    await frame('card named', 'card', { w: 1280, h: 720, scale: 0.25, vw: 360, vh: 240, layout: 'game', query: '&cart=' + second, cart: second });
    await frame('card 320x180', 'card', { w: 320, h: 180, layout: 'game', tiny: true, query: '&cart=' + second, cart: second, shot: 'card_320x180' });
    await frame('card 400x225', 'card', { w: 400, h: 225, layout: 'game', tiny: true, query: '&cart=' + second, cart: second, shot: 'card_400x225' });
  });

  await sect('project', async () => {
    console.log('== project: allow="clipboard-write; fullscreen"');
    await frame('project game 640x360', 'project', { w: 640, h: 360, layout: 'game', query: '&cart=' + second, cart: second, shot: 'project_game_640x360' });
    await frame('project game 960x540 unmuted', 'project', { w: 960, h: 540, layout: 'game', query: '&muted=0&cart=' + second, cart: second, muted: false });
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
