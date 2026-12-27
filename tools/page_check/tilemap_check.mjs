// node tilemap_check.mjs : drives the REAL console page (web/console/index.html) in headless Chromium /
// chrome-headless-shell over CDP and smoke-checks the Visual Tilemap Editor (#btnMap / Alt+M / #tilemapPanel).
//   HS=/usr/bin/chromium OUT=/some/dir [PORT=9571 DBG=9573] [ONLYEH=1] node tools/page_check/tilemap_check.mjs [repo_root]
// Starts its own local node HTTP server on PORT and a headless browser with remote debugging port DBG,
// keeps the browser profile in OUT/.profile, prints one line per check (ok / FAIL), and exits 1 on failure.
// Never uses the user's browser, never uses ports 8765-8768. Pure 7-bit ASCII.
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import { execFileSync } from 'node:child_process';
import path from 'node:path';
import { launch, sleep } from '../display/gl/cdp.mjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
const PORT = +(process.env.PORT || 9571), DBG = +(process.env.DBG || 9573);
const shots = path.join(OUT, 'shots');
fs.mkdirSync(shots, { recursive: true });
const EXTRA_FLAGS = /headless-shell/.test(process.env.HS || '') ? [] : ['--headless=new'];

const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.md': 'text/markdown' };
const srv = http.createServer((q, r) => {
  let u = '/';
  try { u = decodeURIComponent(q.url.split('?')[0]); } catch (e) { r.writeHead(400); r.end(); return; }
  const f = path.join(root, u);
  if (!(f === root || f.startsWith(root + path.sep)) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  r.end(fs.readFileSync(f));
}).listen(PORT, '127.0.0.1');
const URL0 = 'http://127.0.0.1:' + PORT + '/web/console/index.html';

let fails = 0, checks = 0;
function check(cond, msg) { checks++; console.log((cond ? 'ok   ' : 'FAIL ') + msg); if (!cond) fails++; }
function info(msg) { console.log('     ' + msg); }
const load = () => os.loadavg().map((x) => x.toFixed(1)).join(' ');

async function stopShell() {
  for (let i = 0; i < 50; i++) {
    try { execFileSync('pkill', ['-f', '--', '--remote-debugging-port=' + DBG]); } catch (e) { /* nothing left to stop */ }
    try { await fetch('http://127.0.0.1:' + DBG + '/json/version'); } catch (e) { return; }
    await sleep(100);
  }
}

async function runModule(tag, hash) {
  const g = await launch(path.join(OUT, '.profile'), DBG, EXTRA_FLAGS);
  const T = (s) => tag + ': ' + s;
  const ev = (e) => g.ev(e);
  const evj = async (e) => JSON.parse(await g.ev('JSON.stringify(' + e + ')'));
  const wait = async (expr, ms = 12000) => { for (let t = 0; t < ms; t += 50) { if (await ev('!!(' + expr + ')')) return true; await sleep(50); } return false; };
  const rect = (sel) => evj(`(function () { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null; const r = e.getBoundingClientRect(); return { x: r.left, y: r.top, w: r.width, h: r.height, cx: r.left + r.width / 2, cy: r.top + r.height / 2 }; })()`);
  const mouse = (type, x, y, extra) => g.send('Input.dispatchMouseEvent', Object.assign({ type, x, y, button: type === 'mouseMoved' ? 'none' : 'left', buttons: type === 'mousePressed' ? 1 : 0, clickCount: 1, pointerType: 'mouse' }, extra || {}));
  const click = async (x, y) => { await mouse('mouseMoved', x, y); await mouse('mousePressed', x, y); await mouse('mouseReleased', x, y); await sleep(80); };
  const clickSel = async (sel) => { await ev(`(function () { const e = document.querySelector(${JSON.stringify(sel)}); if (e && e.scrollIntoView) e.scrollIntoView({ block: 'center', inline: 'center' }); })()`); await sleep(30); const r = await rect(sel); if (!r) throw new Error('no element ' + sel); await click(r.cx, r.cy); };
  const keyDown = async (key, code, vk, modifiers) => {
    const base = { key, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk, modifiers: modifiers || 0 };
    await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'rawKeyDown' }, base));
    await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'keyUp' }, base));
    await sleep(80);
  };
  const text = () => ev('EP.App.editor().getValue()');
  const errs = () => g.logs().filter((l) => /^(error|EXC)/.test(l));
  const hotCount = () => ev(`Array.prototype.filter.call(document.querySelectorAll('#logPanel li'), function (l) { return /^hot-swapped/.test(l.textContent); }).length`);
  const pickCart = async (id) => {
    await ev(`(function () { const s = document.getElementById('cartPick'); s.value = ${JSON.stringify(id)}; s.dispatchEvent(new Event('change', { bubbles: true })); })()`);
    return wait(`EP.App.state.cartId === ${JSON.stringify(id)} && EP.App.state.loaded`, 30000);
  };
  const shot = async (name) => { try { await g.shot(path.join(shots, 'tilemap_' + (hash === '#js' ? 'js' : 'wasm') + '_' + name + '.png')); } catch (e) { /* info only */ } };

  try {
    // ---- 1. boot on hello, switch to tidewatch ----
    await g.nav(URL0 + '?first=1&embed=1');
    await ev("localStorage.clear(); localStorage.setItem('ember-pocket:v1:prefs', JSON.stringify({ cart: 'hello', screen: 'soft', floor: 0 }))");
    await g.nav(URL0 + '?run=' + encodeURIComponent(tag) + '&cart=hello' + hash);
    const loaded = await wait('window.EP && EP.App && EP.App.state.loaded', 90000);
    const st0 = await evj('EP.App.state');
    check(loaded && st0.usingJS === (hash === '#js'), T('console boots on ' + (hash === '#js' ? 'wasm2js' : 'wasm EH') + ' (load ' + load() + ')'));
    await sleep(400);

    // Lazy-load check before opening Map panel
    const pre = await evj(`({
      btn: !!document.getElementById('btnMap'),
      panel: !!document.getElementById('tilemapPanel'),
      open: !!(document.getElementById('tilemapPanel') && document.getElementById('tilemapPanel').open),
      tm: !!window.EP.Tilemap,
      ui: !!window.EP.TilemapUI
    })`);
    check(pre.btn && pre.panel && !pre.open && !pre.tm && !pre.ui, T('boot: #btnMap and closed #tilemapPanel present, EP.Tilemap/EP.TilemapUI not loaded yet'));

    check(await pickCart('tidewatch'), T('switched to tidewatch cart'));
    await sleep(400);

    // ---- 2. open via #btnMap, verify 4 Tidewatch maps ----
    await clickSel('#btnMap');
    check(await wait('document.getElementById("tilemapPanel").open && EP.Tilemap && EP.TilemapUI && !!document.querySelector("#tilemapBody .tm-canvas")', 10000), T('#btnMap opens #tilemapPanel and lazy-loads EP.Tilemap + EP.TilemapUI'));
    await sleep(300);

    const mapOpts = await evj(`Array.prototype.map.call(document.querySelectorAll('#tilemapBody select[aria-label="Map"] option'), function (o) { return o.textContent; })`);
    const wantNames = ['kelp_shelf', 'sunken_locks', 'thermal_rift', 'hadal_vault'];
    const allFour = mapOpts.length === 4 && wantNames.every((n, i) => mapOpts[i].indexOf(n + ' (32x24)') === 0);
    check(allFour, T('Tidewatch lists all 4 maps in #tilemapPanel (' + mapOpts.join(', ') + ')'));
    info('maps: ' + mapOpts.join(' | '));

    // Select kelp_shelf (opens zones.ember in multi-file cart)
    await ev(`(function () { const s = document.querySelector('#tilemapBody select[aria-label="Map"]'); s.value = '0'; s.dispatchEvent(new Event('change', { bubbles: true })); })()`);
    check(await wait('EP.App.session().active === "zones.ember"', 8000), T('selecting kelp_shelf opens zones.ember in editor'));
    await sleep(400);

    const badge = await ev("document.querySelector('#tilemapBody .tm-badge').textContent");
    const chipsN = await ev("document.querySelectorAll('#tilemapBody .tm-chip').length");
    const nonBlank = await ev(`(function () { const c = document.querySelector('#tilemapBody .tm-canvas'), d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data; for (let i = 3; i < d.length; i += 4) if (d[i]) return true; return false; })()`);
    check(badge === '32x24 (10px)' && chipsN >= 10 && nonBlank, T('kelp_shelf renders on canvas (' + badge + ', ' + chipsN + ' legend tiles, non-blank pixels)'));
    await shot('tidewatch_open');

    // ---- 3. paint a tile, verify lossless round-trip & hot-swap, then undo ----
    const before = await text();
    const hot0 = await hotCount();
    const blkBefore = await evj(`(function () { const bs = EP.Tilemap.scanAll(EP.App.editor().getValue()); return bs.map(function (b) { return { name: b.name, range: b.range, bodyRange: b.bodyRange }; }); })()`);
    check(blkBefore.length === 4 && blkBefore[0].name === 'kelp_shelf', T('EP.Tilemap.scanAll finds all 4 blocks in zones.ember'));

    // Pick a tile chip (e.g. Kelp 'K' or Rock '#') and paint via keyboard at (2, 2)
    await ev(`(function () { const c = document.querySelectorAll('#tilemapBody .tm-chip')[2]; if (c) c.click(); })()`);
    await sleep(100);
    await ev("document.querySelector('#tilemapBody .tm-canvas').scrollIntoView({ block: 'center' }); document.querySelector('#tilemapBody .tm-canvas').focus()");
    await keyDown('ArrowRight', 'ArrowRight', 39);
    await keyDown('ArrowRight', 'ArrowRight', 39);
    await keyDown('ArrowDown', 'ArrowDown', 40);
    await keyDown('ArrowDown', 'ArrowDown', 40);
    await keyDown(' ', 'Space', 32);
    await sleep(150);

    const afterPaint = await text();
    const pk = await evj('EP.App.editor().ext.peek(false)');
    const b0 = blkBefore[0];
    const onlyBodyChanged = afterPaint !== before &&
      afterPaint.length === before.length &&
      afterPaint.slice(0, b0.bodyRange[0]) === before.slice(0, b0.bodyRange[0]) &&
      afterPaint.slice(b0.bodyRange[1]) === before.slice(b0.bodyRange[1]);
    check(onlyBodyChanged && pk && pk.kind === 'tilemap', T('painting a tile modifies only kelp_shelf body bytes as one tilemap history step (' + JSON.stringify(pk) + ')'));

    const swapped = await wait(`Array.prototype.filter.call(document.querySelectorAll('#logPanel li'), function (l) { return /^hot-swapped/.test(l.textContent); }).length > ${hot0}`, 20000);
    const st1 = await evj('EP.App.state');
    const chip1 = await ev("document.getElementById('statusChip').textContent");
    check(swapped && chip1 === 'LIVE' && st1.errCount === 0 && !st1.trapped, T('hot-swap after tile paint succeeded (chip ' + chip1 + ', errors ' + st1.errCount + ')'));

    // Undo via panel Undo button
    // the click goes where the button was a moment before: a click that undid nothing is given again (one Undo only: it stops when the text is back)
    for (let k = 0; k < 3; k++) { await clickSel('#tilemapBody button[aria-label="Undo tilemap edit"]'); if (await wait(`EP.App.editor().getValue() === ${JSON.stringify(before)}`, 3000)) break; }
    const afterUndo = await text();
    check(afterUndo === before, T('panel Undo restores exact zones.ember source byte-for-byte'));

    // Switch to another map (hadal_vault) and verify canvas/badge update
    await ev(`(function () { const s = document.querySelector('#tilemapBody select[aria-label="Map"]'); s.value = '3'; s.dispatchEvent(new Event('change', { bubbles: true })); })()`);
    await sleep(200);
    const ariaAfter = await ev("document.querySelector('#tilemapBody .tm-canvas').getAttribute('aria-label')");
    check(/^Tilemap hadal_vault, 32 by 24 tiles/.test(ariaAfter || ''), T('switching map selector loads hadal_vault (' + ariaAfter + ')'));

    // ---- 4. close cleanly & reopen with Alt+M ----
    // a click goes to the place the element had a moment before: on a busy machine it may have moved, so a click that did nothing is given again
    const clickShut = async () => { for (let k = 0; k < 3; k++) { await clickSel('#tilemapPanel > summary'); if (await wait("!document.getElementById('tilemapPanel').open", 3000)) return; } };
    await clickShut();
    check(!(await ev("document.getElementById('tilemapPanel').open")), T('clicking panel summary closes #tilemapPanel cleanly'));

    await ev('EP.App.editor().ext.ta.focus()');
    await keyDown('m', 'KeyM', 77, 1);
    check(await wait('document.getElementById("tilemapPanel").open', 4000), T('Alt+M reopens #tilemapPanel'));
    await clickShut();
    check(!(await ev("document.getElementById('tilemapPanel').open")), T('final close leaves #tilemapPanel closed'));

    const e = errs();
    check(e.length === 0, T('no console errors or exceptions' + (e.length ? ': ' + e[0] : '')));
  } catch (e) {
    check(false, T('threw ' + (e && e.message)));
  } finally {
    g.close();
    await stopShell();
  }
}

await stopShell();
console.log('tilemap_check: load ' + load());
await runModule('wasm EH', '');
if (!process.env.ONLYEH) await runModule('wasm2js', '#js');
console.log('tilemap_check: ' + checks + ' checks, ' + fails + ' failed, load ' + load());
srv.close();
console.log(fails ? 'tilemap_check: FAIL' : 'tilemap_check: PASS');
process.exit(fails ? 1 : 0);
