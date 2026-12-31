// node sprite_check.mjs : drives the REAL console page (web/console/index.html) in chrome-headless-shell over CDP and checks
// the sprite editor (docs/planning/plan_SPRITE_EDITOR.md 6.3), once on the main wasm EH module (the page) and once on the
// wasm2js fallback (index.html#js).
//   HS=/path/to/chrome-headless-shell OUT=/some/dir [PORT=9551 DBG=9553] node tools/page_check/sprite_check.mjs [repo_root]
// It starts its own node http server on PORT and a headless shell with remote debugging port DBG, keeps the shell's profile
// in OUT/.profile, and prints one line per check (ok / FAIL); it exits 1 on a failure. Timing numbers are printed as
// information and never fail a check, except the two 40-stroke frame checks (during and after the strokes) against
// about the quality ladder's threshold, max(20 ms, 1.25 x the idle frame time). Screenshots go to OUT/shots, the
// toolbar pictures for the user to judge to OUT/u4.
// Checks per module: the chip and the three ways in (chip, Alt+P, the Sprite button), the palette() getter on the real
// path, status(), a real mouse stroke is one undo step and hot-swaps (the chip goes back to LIVE), the close paths and
// where focus goes, the New form, 40 strokes on the largest HOMEFIRE sprite keep the presented frames under about the
// quality ladder's threshold, the 375 px phone sheet (44 px targets), the themes, no console errors. The rest of plan 6.3 (each in
// its own guarded section):
// every tool, mirror and key of 2.9 and the pickers, keyboard-only drawing, game keys staying off the pad (with a control),
// toolbar Undo, New (the default placement, the id note, the @on_tick note, Enter in W/H/Id and on Cancel and a preset, every
// placement option compiling, the HOMEFIRE layout, no signature card, Esc/Cancel closing the panel), a non-canonical block,
// read-only, ERRORS in the panel status, crossing 600 px with the panel open, Revert, a cart switch, and strokes on S_ICON,
// S_KINDLE and S_HILLS in LAST EMBER (only that block's bytes change, the console hot-swaps). Also scripted: every key and button of 2.9 (undo and
// redo chords, Ctrl+S, the colour keys, I, M, Shift+M, #, + = -, Enter, Shift+Space, Shift+Enter, Shift+click, the mirror, filled and shift buttons,
// Rotate on a non-square sprite, Esc in the footer W and H), Find and Go to with the panel open, "after this sprite" (the line below the open block)
// and "at the caret" (two options, the default is "with"), a spr() call that makes the console draw a new sprite (the framebuffer), real touch
// through CDP (a tap on the chip, a drag, long press, a second finger, pinch, two-finger pan, Close) and the #mock page. Bench S6
// (web/console/dev/ide_bench.html?rows=sprite) runs on the first module at 900 and 375 px; its numbers print as information (SE 4), only
// 'it finished and the text round-trips' is checked.
// ONLYEH=1 runs the wasm EH module only (a faster loop while editing this file). The toolbar pictures (375, 980, 1100, 1272, 1440 px) and the
// New-form timing on HOMEFIRE are made on the first module. Never the user's browser, never ports 8765-8768.
import http from 'node:http';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { launch, sleep, endBrowser } from '../display/gl/cdp.mjs';
import { makePress } from './press.mjs';

const root = path.resolve(process.argv[2] || path.join(path.dirname(new URL(import.meta.url).pathname), '..', '..'));
const OUT = process.env.OUT; if (!OUT) throw new Error('set OUT');
const PORT = +(process.env.PORT || 9551), DBG = +(process.env.DBG || 9553);
const shots = path.join(OUT, 'shots'), u4 = path.join(OUT, 'u4');
fs.mkdirSync(shots, { recursive: true }); fs.mkdirSync(u4, { recursive: true });

const MIME = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.json': 'application/json', '.md': 'text/markdown' };
const srv = http.createServer((q, r) => {
  let u = '/';
  try { u = decodeURIComponent(q.url.split('?')[0]); } catch (e) { r.writeHead(400); r.end(); return; }   // a malformed %-escape is a bad request, not a crash
  const f = path.join(root, u);
  if (!(f === root || f.startsWith(root + path.sep)) || !fs.existsSync(f) || fs.statSync(f).isDirectory()) { r.writeHead(404); r.end(); return; }
  r.writeHead(200, { 'content-type': MIME[path.extname(f)] || 'application/octet-stream', 'cache-control': 'no-store' });
  r.end(fs.readFileSync(f));
}).listen(PORT, '127.0.0.1');
const URL0 = 'http://127.0.0.1:' + PORT + '/web/console/index.html';

let fails = 0, checks = 0;
function check(cond, msg) { checks++; console.log((cond ? 'ok   ' : 'FAIL ') + msg); if (!cond) fails++; }
function info(msg) { console.log('     ' + msg); }
const pct = (a, p) => { const s = a.slice().sort((x, y) => x - y); return s[Math.min(s.length - 1, Math.floor(s.length * p))]; };
// the shell's process outlives g.close() for a moment (or for good): stop whatever still holds OUR debugging port, so the next
// launch cannot attach to a stale browser (a page left in another viewport) and no shell is leaked
const stopShell = () => endBrowser(DBG);
const load = () => os.loadavg().map((x) => x.toFixed(1)).join(' ');

async function runModule(tag, hash, first) {
  const g = await launch(path.join(OUT, '.profile'), DBG);
  const T = (s) => tag + ': ' + s;
  const ev = (e) => g.ev(e);
  const evj = async (e) => JSON.parse(await g.ev('JSON.stringify(' + e + ')'));
  const wait = async (expr, ms = 8000) => { for (let t = 0; t < ms; t += 50) { if (await ev('!!(' + expr + ')')) return true; await sleep(50); } return false; };
  const rect = (sel) => evj(`(function () { const e = document.querySelector(${JSON.stringify(sel)}); if (!e) return null; const r = e.getBoundingClientRect(); return { x: r.left, y: r.top, w: r.width, h: r.height, cx: r.left + r.width / 2, cy: r.top + r.height / 2 }; })()`);
  // a move between mousePressed and mouseReleased is a drag move: it must say the left button is down (button 'left', buttons 1), like a real
  // mouse. A move that says buttons 0 while the page holds a pointer capture makes Chrome drop the capture (lostpointercapture), which the
  // panel rightly takes as a cancelled stroke: under load the first stroke then wrote nothing.
  let held = false;
  // two frames of the page: what the input before it set going (an event handled on a busy two-core machine takes long) is done when this returns
  const flush = () => ev('new Promise((r) => requestAnimationFrame(() => requestAnimationFrame(r)))');
  const mouse = (type, x, y, extra) => {
    if (type === 'mousePressed') held = true;
    const drag = type === 'mouseMoved' && held;
    const p = g.send('Input.dispatchMouseEvent', Object.assign({ type, x, y, button: type === 'mouseMoved' && !drag ? 'none' : 'left', buttons: type === 'mouseReleased' || (type === 'mouseMoved' && !drag) ? 0 : 1, clickCount: 1, pointerType: 'mouse' }, extra || {}));
    if (type === 'mouseReleased') held = false;
    return p;
  };
  const click = async (x, y) => { await mouse('mouseMoved', x, y); await mouse('mousePressed', x, y); await mouse('mouseReleased', x, y); await flush(); await sleep(60); };
  // one press on a thing that lies still, proved to have arrived (press.mjs); a press that is lost fails the check, it is never given again
  const pressEl = makePress(g, { touch: () => false });
  const clickSel = async (sel) => { await pressEl(`document.querySelector(${JSON.stringify(sel)})`, sel); await flush(); };
  const keyDown = async (key, code, vk, modifiers) => {
    const base = { key, code, windowsVirtualKeyCode: vk, nativeVirtualKeyCode: vk, modifiers: modifiers || 0 };
    await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'rawKeyDown' }, base)); await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'keyUp' }, base)); await flush(); await sleep(80);
  };
  const text = () => ev('EP.App.editor().getValue()');
  // HOMEFIRE ships as several files and the editor tools work on the open one: open the part that holds the sprites
  const openPart = async (name) => {
    await ev(`(function () { const f = document.querySelector('#fileTabs .ft-files'); if (f && f.offsetParent) f.click(); const p = Array.prototype.filter.call(document.querySelectorAll('.ft-pick'), function (b) { return b.textContent.indexOf(${JSON.stringify(name)}) === 0; })[0]; if (p) p.click(); })()`);
    return wait(`EP.App.session().active === ${JSON.stringify(name)}`, 5000);
  };
  const errs = () => g.logs().filter((l) => /^(error|EXC)/.test(l));
  const hotCount = () => ev(`Array.prototype.filter.call(document.querySelectorAll('#logPanel li'), function (l) { return /^hot-swapped/.test(l.textContent); }).length`);
  const panelOpen = () => ev('!!(EP.SpriteUI && EP.SpriteUI.isOpen())');
  // the cell centre on the panel canvas (page pixels)
  const cellXY = (cx, cy) => evj(`(function () { const st = EP.SpriteUI._state(), r = st.els.cv.getBoundingClientRect(); return { x: r.left + st.ox + (${cx} + 0.5) * st.zoom, y: r.top + st.oy + (${cy} + 0.5) * st.zoom }; })()`);
  const stroke = async (cells) => {
    await ev("EP.SpriteUI._state().els.cv.scrollIntoView({ block: 'center' })");
    const pts = []; for (const c of cells) pts.push(await cellXY(c[0], c[1]));
    await mouse('mouseMoved', pts[0].x, pts[0].y); await mouse('mousePressed', pts[0].x, pts[0].y);
    for (let i = 1; i < pts.length; i++) await mouse('mouseMoved', pts[i].x, pts[i].y);
    await mouse('mouseReleased', pts[pts.length - 1].x, pts[pts.length - 1].y, { buttons: 0 });
    await flush(); await sleep(40);
  };
  // caret into a canonical block: the one nearest 16x16 ('mid') or the largest; returns { idx, w, h, blocks }
  const putCaret = (mode) => evj(`(function () {
    const ed = EP.App.editor(), ta = ed.ext.ta, S = EP.Sprite, t = ed.getValue(), bs = S.scanAll(t);
    let best = null;
    bs.forEach(function (b, i) { const p = S.parse(t.slice(b.body[0], b.body[1])); if (!p.ok || !p.canon) return;
      if (${JSON.stringify(mode)} === 'sq' && p.w !== p.h) return;
      if (${JSON.stringify(mode)} === 'nsq' && p.w === p.h) return;
      const key = ${JSON.stringify(mode)} === 'largest' ? p.w * p.h : -Math.abs(p.w * p.h - 16 * 16);
      if (!best || key > best.key) best = { key: key, i: i, w: p.w, h: p.h, at: b.body[0] + 3 }; });
    if (!best) return null;
    ta.focus(); ta.setSelectionRange(best.at, best.at); ed.ext.reveal(best.at);   // a programmatic caret does not scroll: the chip only shows on a visible block
    return { idx: best.i, w: best.w, h: best.h, blocks: bs.length };
  })()`);

  try {
    await g.nav(URL0 + '?first=1');
    await ev("localStorage.setItem('ember-pocket:v1:prefs', JSON.stringify({ cart: 'homefire', screen: 'soft', floor: 0 }))");
    await g.nav(URL0 + '?run=' + encodeURIComponent(tag) + '&cart=homefire' + hash);
    const loaded = await wait('window.EP && EP.App && EP.App.state.loaded', 90000);
    const st0 = await evj('EP.App.state');
    check(loaded && st0.cartId === 'homefire' && st0.usingJS === (hash === '#js'), T('HOMEFIRE loads on the ' + (hash === '#js' ? 'wasm2js fallback' : 'wasm EH module') + ' (usingJS ' + st0.usingJS + ')'));
    await flush();
    check(await openPart('sprites_wick_ui.ember'), T('the sprite part (sprites_wick_ui.ember) opens in the editor'));
    check(await ev("!!document.getElementById('btnSprite') && !!EP.Sprite && EP.IDE.parts.map(function (p) { return p.name; }).indexOf('sprite') >= 0"), T('the Sprite button, EP.Sprite and the sprite part are in the page'));
    check(await ev("!EP.SpriteUI && !Array.prototype.some.call(document.scripts, function (s) { return /ide_sprite_ui/.test(s.src); })"), T('the panel file is not loaded before first use'));

    // ---- the chip, and the ways in -------------------------------------------------------------------------------------
    const info1 = await putCaret('mid');
    await wait(`document.querySelector('.ide-spr-chip') && !document.querySelector('.ide-spr-chip').hidden`, 3000);
    const chip = await evj(`(function () { const c = document.querySelector('.ide-spr-chip'); return c ? { hidden: c.hidden, text: c.textContent, label: c.getAttribute('aria-label') } : null; })()`);
    check(chip && !chip.hidden && chip.text === 'Edit pixels' && /Edit sprite .* in the pixel editor \(Alt\+P\)/.test(chip.label), T('a caret in one of ' + info1.blocks + ' blocks shows the Edit pixels chip (' + (chip && chip.label) + ')'));
    await ev(`(function () { window.__cs = 0; const o = window.getComputedStyle; window.getComputedStyle = function (e) { if (e && e.classList && e.classList.contains('sw-btn')) window.__cs++; return o.apply(window, arguments); }; })()`);
    await clickSel('.ide-spr-chip');
    check(await wait('EP.SpriteUI && EP.SpriteUI.isOpen()', 6000), T('clicking the chip loads the panel file and opens the panel'));
    await wait('!!(EP.SpriteUI._state() && EP.SpriteUI._state().g)', 5000);
    const o1 = await evj(`(function () { const st = EP.SpriteUI._state(), M = EP.App.M, p = M._ec_palette_rgba(), b = M.HEAPU8.slice(p, p + 64), want = [];
      for (let i = 0; i < 16; i++) want.push('rgb(' + b[i * 4] + ',' + b[i * 4 + 1] + ',' + b[i * 4 + 2] + ')');
      const r = st.root.getBoundingClientRect(), wr = document.getElementById('editorWrap').getBoundingClientRect();
      return { pal: st.pal.slice(0, 16).join('|') === want.join('|'), names: st.names.slice(0, 3).join(), swatchCalls: window.__cs, title: st.els.title.textContent, g: !!st.g, w: st.g && st.g.w, h: st.g && st.g.h,
        inWrap: Math.abs(r.left - wr.left) < 2 && Math.abs(r.top - wr.top) < 2 && Math.abs(r.width - wr.width) < 2 && Math.abs(r.height - wr.height) < 2, focus: document.activeElement === st.els.cv, parent: st.root.parentNode.id }; })()`);
    check(o1.g && /^sprite .* line \d+/.test(o1.title) && o1.inWrap && o1.parent === 'editorWrap', T('the panel covers the editor area and shows the block: "' + o1.title + '"'));
    check(o1.names === 'VOID,NIGHT,DUSK' && o1.pal && o1.swatchCalls === 0, T('palette(): names from app.js, colours equal the module\'s ec_palette_rgba bytes, read without the swatch fallback (' + o1.swatchCalls + ' fallback reads)'));
    check(o1.focus, T('the panel puts focus on the canvas'));
    const chipTxt = await ev('EP.SpriteUI._state().chip');
    check(['LIVE', 'IDLE', 'ERRORS', 'PAUSED', 'TRAP', 'STOPPED'].indexOf(chipTxt) >= 0 && chipTxt === (await ev("document.getElementById('statusChip').textContent")), T('status(): the panel shows the page status chip (' + chipTxt + ')'));
    check(await ev('document.querySelector(".ide-spr-chip").hidden'), T('the chip is hidden while the panel is open'));

    // ---- one stroke: one undo step, hot swap -----------------------------------------------------------------------------
    const before = await text(), hot0 = await hotCount();
    const gp = await evj('(function () { const st = EP.SpriteUI._state(); return { w: st.g.w, h: st.g.h, v: EP.Sprite.get(st.g, 1, 1), l: st.line }; })()');
    await clickSel('.ide-spr-pal .pal-' + (gp.v === 12 ? 13 : 12));
    const cells = []; for (let x = 0; x < Math.min(gp.w, 6); x++) cells.push([x, 1]);
    await stroke(cells);
    await sleep(100);
    const afterStroke = await text();
    const pk = await evj('EP.App.editor().ext.peek(false)');
    check(afterStroke !== before && afterStroke.length === before.length && pk && pk.kind === 'sprite', T('a mouse stroke changes only pixels, as one history step of kind sprite (' + JSON.stringify(pk) + ')'));
    await wait(`Array.prototype.filter.call(document.querySelectorAll('#logPanel li'), function (l) { return /^hot-swapped/.test(l.textContent); }).length > ${hot0}`, 20000);   // the condition, not a sleep: the debounce and the compile take longer under load
    const chip2 = await ev("document.getElementById('statusChip').textContent"), st2 = await evj('EP.App.state');
    const hot1 = await hotCount();
    check(chip2 === 'LIVE' && st2.errCount === 0 && !st2.trapped && hot1 > hot0, T('hot swap: the cart recompiled after the stroke (' + hot0 + ' -> ' + hot1 + ' hot-swapped log lines) and is ' + chip2 + ' (' + st2.errCount + ' errors)'));
    await clickSel('.ide-spr-foot .ide-spr-btn[aria-label="Undo this sprite change"]'); await wait(`EP.App.editor().getValue() === ${JSON.stringify(before)}`, 10000);
    check((await text()) === before, T('one Undo of the panel restores the exact cart text'));
    check(await ev('EP.App.editor().ext.ta.value === EP.App.editor().getValue()'), T('the editor text and its model agree after the undo'));

    // ---- close paths and focus ------------------------------------------------------------------------------------------
    await keyDown('Escape', 'Escape', 27);
    check(!(await panelOpen()) && await ev('document.activeElement === EP.App.editor().ext.ta'), T('Escape closes the panel and focus returns to the editor'));
    await keyDown('p', 'KeyP', 80, 1);
    check(await wait('EP.SpriteUI.isOpen()', 3000), T('Alt+P opens the panel'));
    await clickSel('.ide-spr-head .ide-spr-btn[aria-label="Close the sprite editor"]');
    check(!(await panelOpen()) && await ev('document.activeElement === EP.App.editor().ext.ta'), T('the Close button closes it and focus returns to the editor (Alt+P opened it)'));
    await ev("document.getElementById('btnSprite').focus()");
    await clickSel('#btnSprite');
    check(await wait('EP.SpriteUI.isOpen()', 3000), T('the Sprite button opens the panel'));
    await keyDown('Escape', 'Escape', 27);
    check(!(await panelOpen()) && await ev("document.activeElement === document.getElementById('btnSprite')"), T('closing returns focus to the Sprite button that opened it'));

    // ---- 40 strokes on the largest HOMEFIRE sprite: the frames stay under about the ladder's threshold ------------------------
    const big = await putCaret('largest');
    await keyDown('p', 'KeyP', 80, 1);
    check(await wait('EP.SpriteUI.isOpen()', 3000), T('the largest HOMEFIRE sprite (' + big.w + 'x' + big.h + ') opens'));
    await sleep(300);
    const kept = async () => (await evj('EP.App.renderer().status()')).ladder.kept, level = () => ev('EP.App.renderer().ladder');
    const tx0 = await text(), LAD = await evj('EP.Render.LADDER');
    // The ladder's own numbers on the presented-frame intervals the page records, each with the look it was drawn at and the
    // wall time of a fixed CPU loop run at the start of the frame. The strokes are judged at the look they started at, because
    // a cheaper look hides a cost that only the first look pays; the loop says how much of the CPU the page is getting.
    const recordFrames = () => ev(`(function () { const r = EP.App.renderer(), f = r.frame, L = EP.Render.LADDER; let last = 0, lastLevel = 0, drew = false, sink = 0; window.__ivs = []; window.__lvs = []; window.__spins = [];
      window.__frame0 = f;
      r.frame = function (now, d) { const iv = now - last, t0 = performance.now(); for (let i = 0; i < 60000; i++) sink += Math.sqrt(i); const spin = performance.now() - t0;
        if (drew && iv > 0 && iv <= L.STALL_MS) { window.__ivs.push(iv); window.__lvs.push(lastLevel); window.__spins.push(spin); } last = now; lastLevel = r.ladder; drew = !!d; return f.apply(r, arguments); }; })()`);
    await recordFrames();
    const trimmedMean = (a) => {
      const t = a.slice().sort((x, y) => x - y), n = t.length, med = (t[(n - 1) >> 1] + t[n >> 1]) / 2;
      let k = n; while (k > n - LAD.TRIM && t[k - 1] > LAD.HITCH_X * med) k--;
      return t.slice(0, k).reduce((x, y) => x + y, 0) / k;
    };
    const windowsMean = (a) => {
      if (a.length < LAD.WINDOW) return a.length >= 10 ? trimmedMean(a) : NaN;
      const k = Math.ceil(a.length / LAD.WINDOW), w = [];
      for (let j = 0; j < k; j++) { const i = k > 1 ? Math.round(j * (a.length - LAD.WINDOW) / (k - 1)) : 0; w.push(trimmedMean(a.slice(i, i + LAD.WINDOW))); }
      return w.reduce((x, y) => x + y, 0) / k;
    };
    const median = (a) => { const t = a.slice().sort((x, y) => x - y); return (t[(t.length - 1) >> 1] + t[t.length >> 1]) / 2; };
    const ivCount = () => ev('window.__ivs.length');
    const windowAfter = async (from, level0) => {
      if (!(await wait('window.__ivs.length >= ' + (from + LAD.WINDOW), 60000))) throw new Error('no presented frames to measure (the display is not drawing)');
      const [frames, levels, spins] = await Promise.all(['__ivs', '__lvs', '__spins'].map((k) => evj('window.' + k + '.slice(' + from + ', ' + (from + LAD.WINDOW) + ')')));
      const kept = frames.map((v, j) => ({ v, s: spins[j], at: levels[j] })).filter((f) => level0 === undefined || f.at === level0);
      return { frames: windowsMean(kept.map((f) => f.v)), spin: trimmedMean(kept.map((f) => f.s)) };
    };
    const idleWindow = async () => windowAfter(await ivCount());
    // Intentional 3 s spacing between independent frame-time sampling windows
    const idleWindows = async (n) => { const w = []; for (let k = 0; k < n; k++) { if (k) await sleep(3000); w.push(await idleWindow()); } return w; };
    // after a reset the ladder's warm-up holds it at the starting look, so these frames are the starting look's, whatever the strokes left behind
    // Intentional 3 s spacing between independent post-stroke sampling windows
    const startLookWindows = async (n, level0) => { const w = []; for (let k = 0; k < n; k++) { if (k) await sleep(3000); await resetLadder(); w.push(await windowAfter(await ivCount(), level0)); } return w; };
    const threshold = (idle) => Math.max(LAD.MIN_MS, LAD.FLOOR_X * idle);
    const resetLadder = () => ev("(function () { const r = EP.App.renderer(), s = r.screen; r.setScreen(s === 'crisp' ? 'soft' : 'crisp'); r.setScreen(s); })()");
    const STARVED_X = 1.35, MAX_ROUNDS = 4, RETRY_PASSES = 2;   // starved: the fixed CPU loop ran this much slower during the strokes than when idle
    const strokeRound = async () => {
      await clickSel('.ide-spr-pal .pal-9');
      const before = await idleWindows(2), idleBefore = Math.min(...before.map((w) => w.frames)), spinIdle = Math.min(...before.map((w) => w.spin));
      await resetLadder();   // load during the idle windows may have stepped it down, and a step hides a cost only the first look pays
      const level0 = await level(), i0 = await ivCount(), t0 = Date.now(), h0 = await hotCount();
      for (let k = 0; k < 40; k++) {
        const y = k % big.h, x0 = (k * 3) % Math.max(1, big.w - 4);
        await stroke([[x0, y], [x0 + 1, y], [x0 + 2, y], [x0 + 3, y]]);
      }
      const ms = Date.now() - t0, atStart = await evj('(function () { const ivs = [], spins = []; window.__ivs.slice(' + i0 + ').forEach(function (v, j) { if (window.__lvs[' + i0 + ' + j] === ' + level0 + ') { ivs.push(v); spins.push(window.__spins[' + i0 + ' + j]); } }); return { ivs: ivs, spins: spins }; })()');
      const during = windowsMean(atStart.ivs), slowdown = trimmedMean(atStart.spins) / spinIdle;
      await wait(`Array.prototype.filter.call(document.querySelectorAll('#logPanel li'), function (l) { return /^hot-swapped/.test(l.textContent); }).length > ${h0}`, 20000);
      const levelAfter = await level(), keptAfter = await kept();
      const after = await startLookWindows(3, level0), idleAfter = median(after.map((w) => w.frames));
      const limit = threshold(idleBefore), strokesOk = during <= limit, afterOk = idleAfter <= limit;
      return { during, frames: atStart.ivs.length, idleBefore, idleAfter, after: after.map((w) => w.frames), limit, slowdown, starved: slowdown > STARVED_X, ms, level: levelAfter, kept: keptAfter, strokesOk, afterOk, passed: strokesOk && afterOk };
    };
    // round 1 passing decides; else up to MAX_ROUNDS - 1 more rounds on reloaded pages, and RETRY_PASSES of them must pass
    const rounds = [];
    const decided = () => { const more = rounds.slice(1), passes = more.filter((r) => r.passed).length; return rounds[0].passed || passes >= RETRY_PASSES || more.length - passes > MAX_ROUNDS - 1 - RETRY_PASSES; };
    for (let attempt = 1; attempt <= MAX_ROUNDS; attempt++) {
      if (attempt > 1) {
        for (let k = 0; k < 40; k++) await ev('EP.SpriteUI._state().els.undoBtn.click()');
        await sleep(300);
        await g.nav(URL0 + '?run=' + encodeURIComponent(tag + '-retry' + attempt) + '&cart=homefire' + hash);
        await wait('window.EP && EP.App && EP.App.state.loaded', 90000);
        await wait('!!(EP.Sprite && EP.App.renderer())', 5000);
        await flush();
        await putCaret('largest');
        await keyDown('p', 'KeyP', 80, 1);
        check(await wait('EP.SpriteUI && EP.SpriteUI.isOpen()', 6000), T('the retry reloads the page and the largest sprite opens again'));
        await sleep(300);
        await recordFrames();
      }
      rounds.push(await strokeRound());
      if (decided()) break;
    }
    const passed = rounds[0].passed || rounds.slice(1).filter((r) => r.passed).length >= RETRY_PASSES, failing = rounds.filter((r) => !r.passed);
    const tooLoaded = !passed && rounds.every((r) => r.starved), shown = passed ? rounds.find((r) => r.passed) : failing[failing.length - 1];
    await ev('(function () { const r = EP.App.renderer(); r.frame = window.__frame0; })()');
    const tx1 = await text();
    const roundText = (r) => r.during.toFixed(1) + ' vs ' + r.limit.toFixed(1) + ' ms (idle ' + r.idleBefore.toFixed(1) + (r.starved ? ', starved x' + r.slowdown.toFixed(2) : '') + ', after ' + r.after.map((v) => v.toFixed(1)).join('/') + ')';
    const roundsText = rounds.length > 1 ? ', ' + rounds.length + ' rounds run (the first on this page, the others on reloaded pages): ' + rounds.map(roundText).join('; ') : '';
    check(tx1 !== tx0 && tx1.length === tx0.length, T('40 strokes on the largest sprite changed pixels only'));
    // on a CI machine (drawn by software) or a starved one the number says nothing about the page: told, not judged
    const judge = tooLoaded || process.env.CI === 'true' ? (ok, m) => console.log((ok ? 'ok   ' : 'WARNING ') + m) : check;
    judge(!tooLoaded && (passed || failing.every((r) => r.strokesOk)), T('the ladder\'s statistic (trimmed window mean) over the ' + shown.frames + ' frames drawn at the starting look during 40 strokes stays under max(' + LAD.MIN_MS + ', ' + LAD.FLOOR_X + ' x idle before), the threshold of a ladder whose floor has learned the idle cadence (a freshly reset ladder trips at ' + LAD.MIN_MS + ' ms)' + (tooLoaded ? ': every round was starved, too loaded to judge' : '') + ' (strokes ' + shown.during.toFixed(1) + ' ms, idle ' + shown.idleBefore.toFixed(1) + ' ms, limit ' + shown.limit.toFixed(1) + ' ms, loop x' + shown.slowdown.toFixed(2) + ', level ' + shown.level + ' and kept ' + shown.kept + ' after' + roundsText + ', ~' + shown.ms + ' ms' + (passed ? '' : ', load ' + load() + ' on ' + os.cpus().length + ' cores') + ')'));
    check(passed || failing.every((r) => r.afterOk), T('the median idle frame window after 40 strokes, measured at the starting look, is under the same limit (idle ' + shown.idleBefore.toFixed(1) + ' ms before, ' + shown.idleAfter.toFixed(1) + ' ms after, limit ' + shown.limit.toFixed(1) + ' ms, windows ' + shown.after.map((v) => v.toFixed(1)).join(', ') + ' ms)'));
    check((await ev('EP.App.editor().ext.peek(false).kind')) === 'sprite', T('the last of them is a sprite history step'));
    for (let k = 0; k < 40; k++) await ev('EP.SpriteUI._state().els.undoBtn.click()');
    await sleep(100);
    check((await text()) === tx0, T('40 panel Undos restore the exact text (one step per stroke)'));

    // ---- the New form on HOMEFIRE (timing is information only) --------------------------------------------------------------
    if (first) {
      // EP.Sym.indexFor memoises per text, so every open after the first would be warm: time the cold path (the index rebuilt each open)
      const times = await evj(`(function () { const st = EP.SpriteUI._state(), out = [], E = st.els, keep = EP.Sym.indexFor; EP.Sym.indexFor = function (t) { return EP.Sym.index(t); }; for (let i = 0; i < 40; i++) {
        E.newBtn.click(); out.push(st.stats.formMs); const f = st.form.el; const cancel = Array.prototype.filter.call(f.querySelectorAll('button'), function (b) { return /^cancel$/i.test(b.textContent); })[0];
        if (cancel) cancel.click(); else { EP.SpriteUI.close('user'); EP.SpriteUI.open({ ext: st.ext, opts: st.opts, block: null, how: 'button', opener: null }); }
      } EP.Sym.indexFor = keep; return out; })()`);
      info('New form on HOMEFIRE (' + times.length + ' cold opens, load ' + load() + '): median ' + pct(times, 0.5).toFixed(1) + ' ms, p95 ' + pct(times, 0.95).toFixed(1) + ' ms, max ' + Math.max(...times).toFixed(1) + ' ms');
      check(times.length === 40 && times.every((x) => x >= 0), T('the New form opened 40 times on HOMEFIRE'));
    }
    if (await panelOpen()) { await keyDown('Escape', 'Escape', 27); await keyDown('Escape', 'Escape', 27); }
    if (await panelOpen()) await ev('EP.SpriteUI.close("user")');

    // ---- the rest of plan 6.3: tools, keys, New, read-only, resize, Revert, cart switch, LAST EMBER ------------------------------
    const hotN = hotCount;
    const sect = async (name, fn) => { try { await fn(); } catch (e) { check(false, T(name + ' threw ' + String(e && e.message).slice(0, 400))); try { await restore(); } catch (e2) { /* the next section starts from whatever is left */ } } };
    const orig = await text();
    const closePanel = async () => { if (await panelOpen()) await ev('EP.SpriteUI.close("user")'); };
    const restore = async (to) => { await closePanel(); const tgt = to === undefined ? orig : to; await ev('EP.App.editor().setValue(' + JSON.stringify(tgt) + ')'); await wait('EP.App.editor().getValue() === ' + JSON.stringify(tgt), 5000); await flush(); };
    const penTool = () => ev("EP.SpriteUI._state().tools['tool-pen'].click()");   // the tool and colour survive a close: start every test on the pen
    const openPanel = async (mode) => { const i = await putCaret(mode); await keyDown('p', 'KeyP', 80, 1); if (!(await wait('EP.SpriteUI.isOpen() && !!(EP.SpriteUI._state() && EP.SpriteUI._state().g)', 5000))) throw new Error('the panel did not open'); await penTool(); return i; };
    // a colour that differs from the pixels the stroke will cross, so the stroke always changes the text
    const freshColor = async (cells) => { const have = []; for (const c of cells) have.push(await gv(c[0], c[1])); for (const c of [13, 12, 11, 10]) if (have.indexOf(c) < 0) return c; return 9; };
    const pickCol = (c) => clickSel('.ide-spr-pal .pal-' + c);
    const key = (ch) => keyDown(ch, 'Key' + ch.toUpperCase(), ch.toUpperCase().charCodeAt(0));
    const enter = async () => { const b = { key: 'Enter', code: 'Enter', windowsVirtualKeyCode: 13, nativeVirtualKeyCode: 13, text: '\r' }; await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'keyDown' }, b)); await g.send('Input.dispatchKeyEvent', Object.assign({ type: 'keyUp' }, b)); await sleep(120); };
    const gv = (x, y) => ev(`EP.Sprite.get(EP.SpriteUI._state().g, ${x}, ${y})`);
    const dims = () => evj('(function () { const g = EP.SpriteUI._state().g; return { w: g.w, h: g.h }; })()');
    const panelUndo = async () => { await clickSel('.ide-spr-foot .ide-spr-btn[aria-label="Undo this sprite change"]'); await flush(); await sleep(80); };
    const gridMatchesText = () => ev(`(function () { const st = EP.SpriteUI._state(), b = st.block, t = EP.App.editor().getValue(), p = EP.Sprite.parse(t.slice(b.body[0], b.body[1]));
      if (!p.ok || p.w !== st.g.w || p.h !== st.g.h) return false; for (let y = 0; y < p.h; y++) for (let x = 0; x < p.w; x++) if (EP.Sprite.get(p, x, y) !== EP.Sprite.get(st.g, x, y)) return false; return true; })()`);
    const nBlocks = () => ev('EP.Sprite.scanAll(EP.App.editor().getValue()).length');
    const setCur = (x, y) => ev(`(function () { const c = EP.SpriteUI._state().cur; c.x = ${x}; c.y = ${y}; c.on = true; })()`);
    const formState = () => evj(`(function () { const st = EP.SpriteUI._state(), F = st.form; return { open: st.formOpen, where: F.where_, create: !F.create.disabled, id: F.id.value, w: F.w.value, notes: F.notes.textContent,
      opts: F.plan ? F.plan.options.map(function (o) { return { where: o.where, label: o.label, line: o.line, notes: o.notes }; }) : [] }; })()`);
    const caretAt = (pos) => ev(`(function () { const ed = EP.App.editor(), ta = ed.ext.ta; ta.focus(); ta.setSelectionRange(${pos}, ${pos}); ed.ext.reveal(${pos}); })()`);
    const sigCardShown = () => ev("(function () { const c = document.getElementById('ide-card'); return !!c && !c.hidden; })()");

    await sect('tools', async () => {
      const bi = await openPanel('sq');
      await pickCol(7); await stroke([[0, 0]]);
      const t1 = await text(), d = await dims();
      check(d.w === d.h && await ev('EP.SpriteUI._state().tools.rot.disabled === false'), T('tools: Rotate is enabled on a square sprite (' + d.w + 'x' + d.h + ')'));
      await key('h'); const t2 = await text();
      check(t2 !== t1 && t2.length === t1.length, T('tools: the H key flips horizontally and writes pixels only'));
      await key('h'); check((await text()) === t1, T('tools: a second H restores the exact text'));
      await key('v'); const t3 = await text(); check(t3 !== t1, T('tools: the V key flips vertically'));
      await panelUndo(); check((await text()) === t1, T('tools: one panel Undo takes back one flip'));
      await key('t'); check((await text()) !== t1, T('tools: the T key rotates'));
      await panelUndo(); check((await text()) === t1, T('tools: one panel Undo takes back one rotation'));
      await keyDown('ArrowRight', 'ArrowRight', 39, 8); check((await text()) !== t1, T('tools: Shift+Arrow shifts the pixels'));
      await panelUndo(); check((await text()) === t1, T('tools: one panel Undo takes back one shift'));
      await ev(`(function () { const E = EP.SpriteUI._state().els; E.wIn.value = String(${d.w + 1}); E.hIn.value = String(${d.h + 1}); })()`);
      await clickSel('.ide-spr-foot .ide-spr-btn[aria-label^="Resize"]'); await sleep(80);
      const d2 = await dims();
      check(d2.w === d.w + 1 && d2.h === d.h + 1 && (await text()) !== t1 && await gridMatchesText(), T('tools: Resize grows the sprite and the text (' + d2.w + 'x' + d2.h + ')'));
      await panelUndo(); check((await text()) === t1 && (await dims()).w === d.w, T('tools: one panel Undo takes back the resize'));
      await clickSel('.ide-spr-foot .ide-spr-btn[aria-label="Clear every pixel"]'); await flush(); await sleep(80);
      const clr = await gv(0, 0);
      check(await ev(`(function () { const g = EP.SpriteUI._state().g, c = EP.Sprite.get(g, 0, 0); for (let y = 0; y < g.h; y++) for (let x = 0; x < g.w; x++) if (EP.Sprite.get(g, x, y) !== c) return false; return true; })()`) && (await text()) !== t1, T('tools: Clear makes every pixel the same'));
      await key('g'); await pickCol(5); await stroke([[2, 2]]);
      check(await ev(`(function () { const g = EP.SpriteUI._state().g; for (let y = 0; y < g.h; y++) for (let x = 0; x < g.w; x++) if (EP.Sprite.get(g, x, y) !== 5) return false; return true; })()`), T('tools: Fill floods the cleared sprite with one click'));
      await panelUndo(); const one = await text(); if (one !== t1) await panelUndo();
      check((await text()) === t1 && one !== t1, T('tools: two panel Undos take back the fill and the clear' + (one === t1 ? ' (ONE took back both)' : '')));
      await key('x'); await stroke([[0, 0]]);
      check((await gv(0, 0)) === clr, T('tools: Erase makes the pixel transparent'));
      await panelUndo(); check((await text()) === t1, T('tools: ...as one undo step'));
      await key('p'); await pickCol(9);
      await clickSel('.ide-spr-tools .ide-spr-btn[aria-label^="Mirror drawing in x"]');
      await stroke([[1, 2]]);
      check((await gv(1, 2)) === 9 && (await gv(d.w - 2, 2)) === 9, T('tools: Mirror X paints both sides'));
      await panelUndo(); await clickSel('.ide-spr-tools .ide-spr-btn[aria-label^="Mirror drawing in x"]');
      check((await text()) === t1 && !(await ev('EP.SpriteUI._state().mx')), T('tools: mirror off, and the text is back'));
      // the picker: right click and Alt+click read the pixel; neither writes
      await key('3');
      const cp = await cellXY(0, 0);
      await mouse('mouseMoved', cp.x, cp.y); await mouse('mousePressed', cp.x, cp.y, { button: 'right', buttons: 2 }); await mouse('mouseReleased', cp.x, cp.y, { button: 'right', buttons: 0 }); await flush(); await sleep(60);
      check((await ev('EP.SpriteUI._state().color')) === 7 && (await text()) === t1, T('picker: a right click on a pixel picks its colour and writes nothing'));
      await key('3');
      await mouse('mousePressed', cp.x, cp.y, { modifiers: 1 }); await mouse('mouseReleased', cp.x, cp.y, { buttons: 0, modifiers: 1 }); await flush(); await sleep(60);
      check((await ev('EP.SpriteUI._state().color')) === 7 && (await text()) === t1, T('picker: Alt+click picks too'));
      // Tab reaches the canvas from the header; the keyboard line and rectangle; Esc cancels an open one, then closes
      await ev('EP.SpriteUI._state().els.newBtn.focus()');
      let tabs = 0; for (; tabs < 40 && !(await ev('document.activeElement === EP.SpriteUI._state().els.cv')); tabs++) await keyDown('Tab', 'Tab', 9);
      check(tabs < 40, T('keyboard: Tab from the header reaches the canvas (' + tabs + ' presses)'));
      await setCur(0, 0); await key('4'); await key('l'); await key(' ');
      for (let i = 0; i < 3; i++) await keyDown('ArrowRight', 'ArrowRight', 39);
      for (let i = 0; i < 2; i++) await keyDown('ArrowDown', 'ArrowDown', 40);
      await key(' ');
      check((await gv(0, 0)) === 4 && (await gv(3, 2)) === 4 && (await text()) !== t1, T('keyboard: Space, arrows, Space draw a line from (0,0) to (3,2)'));
      await panelUndo(); check((await text()) === t1, T('keyboard: the line is one undo step'));
      const inner = await gv(3, 3);
      await setCur(1, 1); await key('r'); await key(' ');
      for (let i = 0; i < 4; i++) await keyDown('ArrowRight', 'ArrowRight', 39);
      for (let i = 0; i < 4; i++) await keyDown('ArrowDown', 'ArrowDown', 40);
      await key(' ');
      check((await gv(1, 1)) === 4 && (await gv(5, 5)) === 4 && (await gv(1, 5)) === 4 && (await gv(5, 1)) === 4 && (await gv(3, 3)) === inner, T('keyboard: a rectangle outline from (1,1) to (5,5) leaves the inside alone'));
      await panelUndo(); check((await text()) === t1, T('keyboard: the rectangle is one undo step'));
      await key('l'); await setCur(2, 2); await key(' ');
      await keyDown('Escape', 'Escape', 27);
      check((await panelOpen()) && (await ev('EP.SpriteUI._state().op === null || !EP.SpriteUI._state().op')), T('keyboard: Esc cancels an unfinished line and the panel stays open'));
      await keyDown('Escape', 'Escape', 27);
      check(!(await panelOpen()), T('keyboard: the next Esc closes the panel'));
      await restore();
    });

    await sect('game keys', async () => {
      await openPanel('mid');
      await ev(`window.__pad = 0; const mo = new MutationObserver(function (m) { window.__pad += m.length; });
        document.querySelectorAll('#dpad, [data-bit]').forEach(function (n) { mo.observe(n, { attributes: true, attributeFilter: ['class'] }); });`);
      await ev('EP.SpriteUI._state().els.cv.focus()');
      for (const [k, c, v] of [['ArrowRight', 'ArrowRight', 39], ['ArrowDown', 'ArrowDown', 40], ['z', 'KeyZ', 90], ['x', 'KeyX', 88], [' ', 'Space', 32], ['Enter', 'Enter', 13], ['a', 'KeyA', 65]]) await keyDown(k, c, v);
      check((await ev('window.__pad')) === 0, T('game keys: arrows, Z, X, Space, Enter and A on the panel canvas move no pad button (' + (await ev('window.__pad')) + ' class changes)'));
      await closePanel();
      await ev("document.getElementById('shell').focus()"); await keyDown('ArrowRight', 'ArrowRight', 39);
      check((await ev('window.__pad')) > 0, T('game keys: the same observer does see an arrow key when the console has focus (control, ' + (await ev('window.__pad')) + ')'));
      await restore();
    });

    await sect('toolbar undo', async () => {
      await openPanel('mid');
      const t0 = await text(); await pickCol(await freshColor([[2, 2]])); await stroke([[2, 2]]);
      check((await text()) !== t0, T('toolbar Undo: a stroke was written'));
      await clickSel('#btnUndo'); await wait(`EP.App.editor().getValue() === ${JSON.stringify(t0)}`, 5000);
      check((await text()) === t0 && (await panelOpen()) && await gridMatchesText(), T('toolbar Undo with the panel open: the text is back and the canvas shows it again'));
      await restore();
    });

    await sect('New', async () => {
      // caret outside a block: the Sprite button opens the New form with "with the other sprites" chosen
      await caretAt(0);
      await clickSel('#btnSprite');
      check(await wait('EP.SpriteUI && EP.SpriteUI.isOpen() && EP.SpriteUI._state().formOpen', 5000), T('New: the Sprite button with the caret outside a block opens the panel'));
      let f = await formState(); const free = f.id;
      const def = f.opts.filter((o) => o.where === f.where)[0];
      check(f.open && def && /other sprites/.test(def.label) && f.opts.length >= 1, T('New: the form is open and the default placement is "with the other sprites" (' + (def && def.label) + '; ' + f.opts.map((o) => o.label).join(' | ') + ')'));
      await ev(`(function () { const F = EP.SpriteUI._state().form; F.id.value = '0'; F.id.dispatchEvent(new Event('input', { bubbles: true })); })()`);
      f = await formState();
      check(/id 0 is already defined at (?:[a-z0-9_-]+\.ember )?line \d+/.test(f.notes), T('New: a reused id shows the id note (' + f.notes.slice(0, 70) + ')'));
      await ev(`(function () { const F = EP.SpriteUI._state().form; F.id.value = ${JSON.stringify(free)}; F.id.dispatchEvent(new Event('input', { bubbles: true })); })()`);
      // Enter in W creates once, laid out like HOMEFIRE's own blocks
      const n0 = await nBlocks(), t0 = await text();
      await ev('EP.SpriteUI._state().form.w.focus()'); await enter();
      const t1 = await text(), pk = await evj('EP.App.editor().ext.peek(false)');
      check((await nBlocks()) === n0 + 1 && pk && pk.kind === 'sprite-new', T('New: Enter in W creates exactly one sprite as one sprite-new step (' + n0 + ' -> ' + (await nBlocks()) + ' blocks)'));
      let pre = 0; while (pre < t0.length && t0[pre] === t1[pre]) pre++;
      let suf = 0; while (suf < t0.length - pre && t0[t0.length - 1 - suf] === t1[t1.length - 1 - suf]) suf++;
      const ins = t1.slice(pre, t1.length - suf).split('\n');
      const ri = ins.findIndex((l) => /sprite\(r"""/.test(l)), ci = ins.findIndex((l, i) => i > ri && /^\s*"""/.test(l));
      const rows = ri >= 0 && ci > ri ? ins.slice(ri + 1, ci) : [];
      check(rows.length > 0 && rows.every((l) => /^[0-9a-f.]+$/.test(l)) && /^    """/.test(ins[ci] || ''), T('New: HOMEFIRE layout, rows at column 0 (' + rows.length + ' rows) and a 4-space closer'));
      check((await ev('EP.SpriteUI._state().els.undoBtn.disabled')) && !(await sigCardShown()), T('New: after Create the panel Undo is disabled and no signature card shows'));
      await wait("document.getElementById('statusChip').textContent === 'LIVE' && EP.App.state.errCount === 0", 15000);
      check((await ev("document.getElementById('statusChip').textContent")) === 'LIVE' && (await ev('EP.App.state.errCount')) === 0, T('New: the cart with the new sprite compiles'));
      await closePanel();
      check(!(await sigCardShown()), T('New: no signature card after Close either'));
      await clickSel('#btnUndo'); await wait(`EP.App.editor().getValue() === ${JSON.stringify(t0)}`, 5000);
      check((await text()) === t0, T('New: the toolbar Undo removes the block'));
      // Enter in H and in Id creates once each
      for (const fld of ['h', 'id']) {
        await caretAt(0); await keyDown('p', 'KeyP', 80, 1); await wait('EP.SpriteUI.isOpen() && EP.SpriteUI._state().formOpen', 5000);
        await ev(`EP.SpriteUI._state().form.${fld}.focus()`); await enter();
        check((await nBlocks()) === n0 + 1, T('New: Enter in ' + fld.toUpperCase() + ' creates exactly one sprite'));
        await clickSel('#btnUndo'); await wait(`EP.App.editor().getValue() === ${JSON.stringify(t0)}`, 5000); await closePanel();
        check((await text()) === t0, T('New: ...and one Undo removes it'));
      }
      // with the panel opened straight on the form, Esc and Cancel both close the panel
      await caretAt(0); await keyDown('p', 'KeyP', 80, 1); await wait('EP.SpriteUI.isOpen() && EP.SpriteUI._state().formOpen', 5000);
      await keyDown('Escape', 'Escape', 27);
      check(!(await panelOpen()), T('New: Esc on a form opened with no sprite behind it closes the panel'));
      await caretAt(0); await keyDown('p', 'KeyP', 80, 1); await wait('EP.SpriteUI.isOpen() && EP.SpriteUI._state().formOpen', 5000);
      await clickSel('.ide-spr-new .ide-spr-formbtns .ide-spr-btn:not(.ide-spr-create)');
      check(!(await panelOpen()), T('New: Cancel on that form closes the panel too'));
      // Enter on a preset applies it, Enter on Cancel closes the form; neither creates
      await openPanel('mid'); await clickSel('.ide-spr-head .ide-spr-btn[aria-label="New sprite"]'); await wait('EP.SpriteUI._state().formOpen', 5000);
      const nb = await nBlocks(), tb = await text();
      await ev(`(function () { const b = Array.prototype.filter.call(EP.SpriteUI._state().form.el.querySelectorAll('button'), function (x) { return x.textContent === '32x32'; })[0]; b.focus(); })()`); await enter();
      f = await formState();
      check(f.open && f.w === '32' && (await nBlocks()) === nb && (await text()) === tb, T('New: Enter on the 32x32 preset applies it and creates nothing'));
      await ev(`(function () { EP.SpriteUI._state().form.cancel.focus(); })()`); await enter();
      f = await formState();
      check(!f.open && (await panelOpen()) && (await nBlocks()) === nb && (await text()) === tb, T('New: Enter on Cancel closes the form (the sprite stays open) and creates nothing'));
      await closePanel();
      // every placement option inserts a block that compiles
      await openPanel('mid'); await clickSel('.ide-spr-head .ide-spr-btn[aria-label="New sprite"]'); await wait('EP.SpriteUI._state().formOpen', 5000);
      const labels = (await formState()).opts.map((o) => o.label); await keyDown('Escape', 'Escape', 27); await closePanel();
      check(labels.length === 2 && /after this sprite/.test(labels[0]) && /other sprites/.test(labels[1]), T('New: inside a block the form offers "after this sprite" and "with the other sprites" (' + labels.join(' | ') + ')'));
      for (let k = 0; k < labels.length; k++) {
        await openPanel('mid'); await clickSel('.ide-spr-head .ide-spr-btn[aria-label="New sprite"]'); await wait('EP.SpriteUI._state().formOpen', 5000);
        await ev(`(function () { const r = EP.SpriteUI._state().form.where.querySelectorAll('input[type=radio]')[${k}]; r.click(); })()`);
        const sel = (await formState()).where;
        await clickSel('.ide-spr-create'); await wait(`EP.Sprite.scanAll(EP.App.editor().getValue()).length === ${nb + 1}`, 5000);
        const ok = (await nBlocks()) === nb + 1;
        await wait("document.getElementById('statusChip').textContent === 'LIVE' && EP.App.state.errCount === 0", 15000);
        check(ok && (await ev("document.getElementById('statusChip').textContent")) === 'LIVE' && (await ev('EP.App.state.errCount')) === 0, T('New: placement "' + labels[k] + '" (' + sel + ') inserts one block and the cart compiles'));
        await clickSel('#btnUndo'); await wait(`EP.App.editor().getValue() === ${JSON.stringify(tb)}`, 5000); await closePanel();
        check((await text()) === tb, T('New: ...and one Undo removes it'));
      }
      // a caret inside @on_tick shows the @on_tick note on the option that would put the sprite there
      const tickAt = await ev(`(function () { const t = EP.App.editor().getValue(), ix = EP.Sym.indexFor(t); for (const s of ix.syms) if (s.kind === 'fn' && (s.anns || []).indexOf('@on_tick') >= 0) return s.body[0] + 2; return -1; })()`);
      if (tickAt >= 0) {
        // the caret must lie outside every block: move it to the end of the function's first line
        await caretAt(tickAt); await keyDown('p', 'KeyP', 80, 1); await wait('EP.SpriteUI.isOpen() && EP.SpriteUI._state().formOpen', 5000);
        f = await formState();
        check(f.open && f.opts.some((o) => o.notes.some((n) => /@on_tick/.test(n))), T('New: a caret inside @on_tick gets the @on_tick note (' + f.opts.length + ' options)'));
        await keyDown('Escape', 'Escape', 27); await closePanel();
      } else info('no @on_tick function in this cart: the @on_tick note is not checked');
      await restore();
    });

    await sect('non-canonical', async () => {
      // find a hand-made layout that parses but is not canonical, in a tiny cart
      const cand = ['fn tick() {\n    sprite(r"""..dd.. .dccd. dceecd""", 0);\n}\n', 'fn tick() {\n    sprite(r"""\n..dd..\n      .dccd.\n  dceecd\n""", 0);\n}\n', 'fn tick() {\n  sprite(r"""..dd..\n.dccd.\ndceecd\n""", 0);\n}\n'];
      let src = null;
      for (const c of cand) { if (await ev(`(function () { const t = ${JSON.stringify(c)}, b = EP.Sprite.scanAll(t)[0]; if (!b) return false; const p = EP.Sprite.parse(t.slice(b.body[0], b.body[1])); return p.ok && !p.canon; })()`)) { src = c; break; } }
      check(src !== null, T('non-canonical: a hand-made block that parses but is not canonical exists in the test cart'));
      if (!src) return;
      await ev('EP.App.editor().setValue(' + JSON.stringify(src) + ')'); await wait('EP.App.editor().getValue() === ' + JSON.stringify(src), 5000);
      await caretAt(await ev('EP.Sprite.scanAll(EP.App.editor().getValue())[0].body[0] + 3')); await keyDown('p', 'KeyP', 80, 1);
      if (!(await wait('EP.SpriteUI.isOpen()', 3000))) throw new Error('the panel did not open on the hand-made block');
      await wait('!!EP.SpriteUI._state().g', 5000); await penTool();
      const nt0 = await text(); await pickCol(await freshColor([[0, 0]])); await stroke([[0, 0]]);
      const nt1 = await text();
      const reform = await evj(`(function () { const b = EP.Sprite.scanAll(EP.App.editor().getValue())[0], p = EP.Sprite.parse(EP.App.editor().getValue().slice(b.body[0], b.body[1])); return { canon: p.canon, ok: p.ok }; })()`);
      check(nt1 !== nt0 && reform.ok && reform.canon, T('non-canonical: the first stroke reformats the block to one row per line'));
      check(/reformatted sprite/.test(await ev('EP.SpriteUI._state().els.status.textContent')), T('non-canonical: the panel status says it reformatted'));
      await panelUndo(); check((await text()) === nt0, T('non-canonical: one Undo restores the hand-made layout'));
      await restore();
    });

    await sect('read-only and errors', async () => {
      await closePanel();
      await ev('EP.App.editor().setReadOnly(true)');
      await openPanel('mid');
      const t0 = await text(); await pickCol(7); await stroke([[0, 0]]);
      check((await ev('EP.SpriteUI._state().ro')) === true && (await text()) === t0, T('read-only: the panel opens read-only and a stroke writes nothing'));
      await closePanel(); await ev('EP.App.editor().setReadOnly(false)');
      await openPanel('mid');
      await ev(`(function () { const ta = EP.App.editor().ext.ta; ta.value = ta.value + '\\n@@ not ember\\n'; ta.dispatchEvent(new Event('input', { bubbles: true })); })()`);
      await wait("EP.SpriteUI._state().chip === 'ERRORS'", 15000);
      const chipE = await ev('EP.SpriteUI._state().chip');
      check(chipE === 'ERRORS' && /ERRORS/.test(await ev('EP.SpriteUI._state().els.status.textContent')), T('errors: a cart that fails to compile shows ERRORS in the panel status (' + chipE + ')'));
      await restore(); await wait("document.getElementById('statusChip').textContent === 'LIVE'", 15000);
    });

    await sect('resize across 600 px', async () => {
      await g.send('Emulation.setDeviceMetricsOverride', { width: 900, height: 1000, deviceScaleFactor: 1, mobile: false }); await wait('innerWidth === 900 && innerHeight === 1000', 5000);
      await openPanel('mid');
      await ev('window.__rn = EP.SpriteUI._state().root; window.__rl = EP.SpriteUI._state().line');
      const pos = async () => evj(`(function () { const st = EP.SpriteUI._state(); return { same: st.root === window.__rn, pos: getComputedStyle(st.root).position, line: st.line, open: EP.SpriteUI.isOpen(), inside: st.root.contains(document.activeElement), inWork: document.getElementById('workCol').contains(document.activeElement) }; })()`);
      const p0 = await pos();
      for (const [w, want] of [[500, 'fixed'], [900, 'absolute']]) {
        await g.send('Emulation.setDeviceMetricsOverride', { width: w, height: 1000, deviceScaleFactor: 1, mobile: false });
        await wait(`getComputedStyle(EP.SpriteUI._state().root).position === ${JSON.stringify(want)}`, 8000);
        const p = await pos();
        check(p.same && p.open && p.pos === want && p.line === p0.line, T('600 px: at ' + w + ' px the same panel (same node, same sprite) is ' + p.pos + ' (was ' + p0.pos + ')'));
        check(p.inside && (w >= 600 || p.inWork), T('600 px: at ' + w + ' px focus stays ' + (w < 600 ? 'inside the panel and the editor sheet' : 'inside the panel')));
      }
      await restore();
    });

    await sect('revert and cart switch', async () => {
      await openPanel('mid'); await pickCol(7); await stroke([[0, 0]]);
      const l0 = await ev("document.getElementById('logPanel').textContent.split('sprite editor closed: the cart text was replaced').length - 1");
      await clickSel('#btnRevert'); await wait("!document.getElementById('confirmPop').hidden || !(EP.SpriteUI && EP.SpriteUI.isOpen())", 5000);
      if (await ev("!document.getElementById('confirmPop').hidden")) await clickSel('#confirmYes');
      await wait('!(EP.SpriteUI && EP.SpriteUI.isOpen())', 5000);
      const l1 = await ev("document.getElementById('logPanel').textContent.split('sprite editor closed: the cart text was replaced').length - 1");
      check(!(await panelOpen()) && l1 === l0 + 1, T('Revert: replaces the text, closes the panel and logs why'));
      await ev('EP.App.editor().setValue(' + JSON.stringify(orig) + ')'); await wait('EP.App.editor().getValue() === ' + JSON.stringify(orig), 5000);
      await openPanel('mid');
      await ev("(function () { const s = document.getElementById('cartPick'); s.value = 'hello'; s.dispatchEvent(new Event('change', { bubbles: true })); })()");
      await wait("!(EP.SpriteUI && EP.SpriteUI.isOpen()) && EP.App.state.cartId === 'hello'", 10000);
      check(!(await panelOpen()) && (await ev('EP.App.state.cartId')) === 'hello', T('cart switch: choosing another cart closes the panel (' + (await ev('EP.App.state.cartId')) + ')'));
    });

    await sect('LAST EMBER', async () => {
      await ev("(function () { const s = document.getElementById('cartPick'); s.value = 'last_ember'; s.dispatchEvent(new Event('change', { bubbles: true })); })()");
      check(await wait("EP.App.state.cartId === 'last_ember' && EP.App.state.loaded", 30000), T('LAST EMBER loads'));
      await flush();
      check(await openPart('sprites.ember'), T('LAST EMBER: its sprite part (sprites.ember) opens in the editor'));
      const lorig = await text();
      for (const name of ['S_ICON', 'S_KINDLE', 'S_HILLS']) {
        const at = await ev(`(function () { const t = EP.App.editor().getValue(), ix = EP.Sym.indexFor(t), bs = EP.Sprite.scanAll(t, ix.toks); for (const b of bs) if (EP.Sprite.resolveId(b, ix).name === ${JSON.stringify(name)}) return b.body[0] + 3; return -1; })()`);
        check(at > 0, T('LAST EMBER: the block of ' + name + ' is found'));
        if (at < 0) continue;
        await caretAt(at); await keyDown('p', 'KeyP', 80, 1);
        check(await wait('EP.SpriteUI && EP.SpriteUI.isOpen() && !!(EP.SpriteUI._state() && EP.SpriteUI._state().g)', 5000), T(name + ': Alt+P opens the panel'));
        await penTool();
        const bd = await evj('(function () { const b = EP.SpriteUI._state().block; return { a: b.body[0], b: b.body[1] }; })()');
        const before = await text(), h0 = await hotN();
        await pickCol(await freshColor([[0, 0], [1, 0], [2, 0]])); await stroke([[0, 0], [1, 0], [2, 0]]);
        const after = await text();
        check(after !== before && after.length === before.length && after.slice(0, bd.a) === before.slice(0, bd.a) && after.slice(bd.b) === before.slice(bd.b), T(name + ': the stroke changes only that block\'s rows (bytes ' + bd.a + '..' + bd.b + ')'));
        check((await ev('document.activeElement === EP.SpriteUI._state().els.cv')) && (await ev('EP.App.editor().ext.peek(false).kind')) === 'sprite', T(name + ': focus is still on the canvas and the step is a sprite step'));
        const cx0 = await ev('EP.SpriteUI._state().cur.x'); await keyDown('ArrowRight', 'ArrowRight', 39);
        check((await ev('EP.SpriteUI._state().cur.x')) === cx0 + 1, T(name + ': the next key still reaches the panel'));
        await wait(`Array.prototype.filter.call(document.querySelectorAll('#logPanel li'), function (l) { return /^hot-swapped/.test(l.textContent); }).length > ${h0} && document.getElementById('statusChip').textContent === 'LIVE'`, 20000);
        check((await hotN()) > h0 && (await ev("document.getElementById('statusChip').textContent")) === 'LIVE', T(name + ': the console hot-swapped the new art (' + h0 + ' -> ' + (await hotN()) + ' hot-swapped lines)'));
        if (name === 'S_ICON') {
          const blank = await evj(`(function () { const root = EP.SpriteUI._state().root, r = root.getBoundingClientRect(); for (let y = r.top + 3; y < r.bottom - 3; y += 6) for (let x = r.left + 3; x < r.right - 3; x += 6) if (document.elementFromPoint(x, y) === root) return { x: x, y: y }; return null; })()`);
          await ev('document.activeElement.blur()');
          if (blank) await click(blank.x, blank.y); else await ev('EP.SpriteUI._state().root.focus()');
          await wait('document.activeElement === EP.SpriteUI._state().els.cv', 3000);
          check(await ev('document.activeElement === EP.SpriteUI._state().els.cv'), T(name + ': ' + (blank ? 'a real mouse click on a blank panel spot' : 'focus() on the root (no blank spot found)') + ' hands the keyboard to the canvas'));
          await ev("(function () { const ed = EP.App.editor(); ed.ext.apply(0, 0, '// x\\n', 5, 5, 'edit'); ed.ext.flush(); })()");
          await wait('EP.SpriteUI._state().els.undoBtn.disabled === true', 5000);
          check((await ev('EP.SpriteUI._state().els.undoBtn.disabled')) === true, T(name + ': panel Undo is disabled once the top step is not one of its own'));
        }
        if (!(await ev('EP.SpriteUI._state().els.undoBtn.disabled'))) await panelUndo();
        await restore(lorig);
      }
      await ev("(function () { const s = document.getElementById('cartPick'); s.value = 'homefire'; s.dispatchEvent(new Event('change', { bubbles: true })); })()");
      await wait("EP.App.state.cartId === 'homefire' && EP.App.state.loaded", 30000); await flush();
    });

    // ---- round 3: every key and button of 2.9 the sections above do not send, Find / Go to, Esc in W/H, "at the caret", "after this sprite", spr() ----
    await sect('keys', async () => {
      const C = (c, m) => check(c, T(m));
      const st = (e) => ev('EP.SpriteUI._state().' + e);
      const k = (ch, mod) => keyDown(ch, /^[a-z]$/i.test(ch) ? 'Key' + ch.toUpperCase() : 'Digit' + ch, ch.toUpperCase().charCodeAt(0), mod || 0);
      const space = (mod) => keyDown(' ', 'Space', 32, mod || 0);
      const enterK = (mod) => keyDown('Enter', 'Enter', 13, mod || 0);
      const arrow = async (d, n, mod) => { const m = { r: ['ArrowRight', 39], l: ['ArrowLeft', 37], u: ['ArrowUp', 38], d: ['ArrowDown', 40] }[d]; for (let i = 0; i < n; i++) await keyDown(m[0], m[0], m[1], mod || 0); };
      const onCanvas = () => ev('document.activeElement === EP.SpriteUI._state().els.cv');
      const undoBtn = async () => { await ev('EP.SpriteUI._state().els.undoBtn.click()'); await sleep(70); };
      // A: keyboard undo / redo
      await openPanel('sq'); await ev('EP.SpriteUI._state().els.cv.focus()');
      let t0 = await text();
      await setCur(0, 0); const v00 = await gv(0, 0); await k(v00 === 7 ? '8' : '7'); await space();
      const t1 = await text();
      C(t1 !== t0, 'keys: Space paints at the cursor');
      for (const [name, mod, back] of [['Ctrl+Z', 2, true], ['Ctrl+Shift+Z', 10, false], ['Meta+Z', 4, true], ['Meta+Shift+Z', 12, false], ['Ctrl+Z again', 2, true]]) {
        await keyDown(name.indexOf('Shift') >= 0 ? 'Z' : 'z', 'KeyZ', 90, mod);
        C((await text()) === (back ? t0 : t1) && await onCanvas(), 'keys: ' + name + ' on the canvas ' + (back ? 'undoes' : 'redoes') + ' the stroke and focus stays on the canvas');
      }
      await keyDown('y', 'KeyY', 89, 2); C((await text()) === t1, 'keys: Ctrl+Y redoes');
      await undoBtn(); C((await text()) === t0 && !(await st('els.redoBtn.disabled')), 'keys: the panel Undo button, then Redo is enabled');
      await ev('EP.SpriteUI._state().els.redoBtn.click()'); await sleep(70);
      C((await text()) === t1, 'keys: the panel Redo button redoes');
      await ev('EP.SpriteUI._state().els.wIn.focus()'); await keyDown('z', 'KeyZ', 90, 2);
      C((await text()) === t1, 'keys: Ctrl+Z in the W input is not the sprite undo');
      await ev('EP.SpriteUI._state().els.cv.focus()');
      const hSave = await hotCount();
      await keyDown('s', 'KeyS', 83, 2);
      await wait(`Array.prototype.filter.call(document.querySelectorAll('#logPanel li'), function (l) { return /^hot-swapped/.test(l.textContent); }).length > ${hSave}`, 10000);
      C((await text()) === t1 && await panelOpen(), 'keys: Ctrl+S keeps the panel open and the text');
      // B: colour keys
      await k('.'); C((await st('color')) === 255, 'keys: . picks clear');
      await keyDown('[', 'BracketLeft', 219); C((await st('color')) === 15, 'keys: [ from clear wraps to f');
      await keyDown(']', 'BracketRight', 221); C((await st('color')) === 255, 'keys: ] from f goes to clear');
      await keyDown(']', 'BracketRight', 221); C((await st('color')) === 0, 'keys: ] from clear wraps to 0');
      await keyDown('A', 'KeyA', 65, 8); C((await st('color')) === 10, 'keys: an uppercase hex key (Shift+A) picks colour a');
      await k('f'); C((await st('color')) === 15, 'keys: f picks colour f');
      // C: tools and toggles
      await k('i'); C((await st('tool')) === 'pick', 'keys: I selects the picker');
      await setCur(0, 0); await space();
      C((await st('color')) === (await gv(0, 0)) && (await st('tool')) === 'pen', 'keys: Space with the picker picks the cursor colour and returns to the pen');
      await k('m'); C((await st('mx')) === true, 'keys: M turns mirror x on');
      await keyDown('M', 'KeyM', 77, 8); C((await st('my')) === true, 'keys: Shift+M turns mirror y on');
      await k('m'); await keyDown('M', 'KeyM', 77, 8); C((await st('mx')) === false && (await st('my')) === false, 'keys: M and Shift+M turn them off');
      await keyDown('#', 'Digit3', 51, 8); const gr = await st('gridOn');
      await keyDown('#', 'Digit3', 51, 8); C(gr === false && (await st('gridOn')) === true, 'keys: # toggles the grid');
      for (let i = 0; i < 3; i++) await keyDown('-', 'Minus', 189);
      const z0 = await st('zoom');
      await keyDown('+', 'Equal', 187, 8); const z1 = await st('zoom');
      await keyDown('=', 'Equal', 187); const z2 = await st('zoom');
      await keyDown('-', 'Minus', 189); const z3 = await st('zoom');
      C(z1 === z0 + 1 && z2 === z1 + 1 && z3 === z2 - 1, 'keys: + and = zoom in, - zooms out (' + [z0, z1, z2, z3].join(' ') + ')');
      // Enter on the canvas, Shift+Space (filled rectangle), Shift+Enter and Shift+click (global fill)
      await restore(); await openPanel('sq'); await ev('EP.SpriteUI._state().els.cv.focus()'); t0 = await text();
      await setCur(1, 1); await k((await gv(1, 1)) === 9 ? '8' : '9'); await enterK();
      C((await text()) !== t0 && (await gv(1, 1)) === (await st('color')), 'keys: Enter on the canvas paints the cursor pixel');
      await undoBtn();
      await setCur(1, 1); await k('r'); await space(); await arrow('r', 3); await arrow('d', 3); await k('4'); await space(8);
      C((await gv(2, 2)) === 4 && (await gv(1, 1)) === 4 && (await gv(4, 4)) === 4, 'keys: Shift+Space ends a filled rectangle (inside painted)');
      await undoBtn(); C((await text()) === t0, 'keys: ...as one step');
      const cnt = (v) => ev(`(function () { const g = EP.SpriteUI._state().g; let n = 0; for (let i = 0; i < g.px.length; i++) if (g.px[i] === ${v}) n++; return n; })()`);
      const vA = await gv(0, 0), nA = await cnt(vA);
      await k('g'); await k(vA === 3 ? '2' : '3'); const newc = await st('color'); const nNew0 = await cnt(newc);
      await setCur(0, 0); await enterK(8);
      C((await cnt(vA)) === 0 && (await cnt(newc)) === nA + nNew0, 'keys: Shift+Enter with Fill replaces every pixel of colour ' + vA + ' (' + nA + ' pixels)');
      await undoBtn();
      const cp = await cellXY(0, 0);
      await mouse('mouseMoved', cp.x, cp.y); await mouse('mousePressed', cp.x, cp.y, { modifiers: 8 }); await mouse('mouseReleased', cp.x, cp.y, { buttons: 0, modifiers: 8 }); await sleep(80);
      C((await cnt(vA)) === 0, 'keys: Shift+click with Fill replaces every pixel of that colour');
      await undoBtn(); C((await text()) === t0, 'keys: ...as one step');
      // D: buttons the other sections never click
      await k('p');
      const mY = '.ide-spr-tools .ide-spr-btn[aria-label^="Mirror drawing in y"]', fl = '.ide-spr-tools .ide-spr-btn[aria-label="Filled rectangle on or off"]';
      await clickSel(mY); C((await st('my')) === true, 'buttons: the Mirror Y button turns mirror y on'); await clickSel(mY);
      await clickSel(fl); C((await st('filled')) === true, 'buttons: the Filled button turns filled on'); await clickSel(fl);
      for (const lab of ['Shift left', 'Shift right', 'Shift up', 'Shift down']) {
        const a = await text(); await clickSel(`.ide-spr-tools .ide-spr-btn[aria-label="${lab}"]`);
        C((await text()) !== a, 'buttons: the ' + lab + ' button shifts the pixels'); await undoBtn();
      }
      C((await text()) === t0 && await onCanvas(), 'buttons: all undone, and button clicks left focus on the canvas');
      await closePanel();
      // E: rotate on a non-square sprite
      const ns = await openPanel('nsq');
      C(!!ns, 'keys: HOMEFIRE has a non-square canonical sprite to test Rotate on');
      if (ns) {
        const tn = await text();
        C((await st('tools.rot.disabled')) === true, 'buttons: Rotate is disabled on a non-square sprite (' + ns.w + 'x' + ns.h + ')');
        await ev('EP.SpriteUI._state().els.cv.focus()'); await k('t');
        C((await text()) === tn && /Rotate needs a square sprite/.test(await st('els.status.textContent')), 'keys: T on a non-square sprite writes nothing and says "Rotate needs a square sprite" (' + (await st('els.status.textContent')) + ')');
      }
      await closePanel();
      // F: Esc in the footer W and H inputs closes the panel (the Esc row of 2.9)
      for (const which of ['wIn', 'hIn']) {
        await openPanel('sq'); await ev(`EP.SpriteUI._state().els.${which}.focus()`); await keyDown('Escape', 'Escape', 27);
        await wait('!(EP.SpriteUI && EP.SpriteUI.isOpen())', 5000);
        C(!(await panelOpen()), 'keys: Esc in the footer ' + which.slice(0, 1).toUpperCase() + ' input closes the panel');
      }
      await restore();
    });

    await sect('find and go to', async () => {
      const C = (c, m) => check(c, T(m));
      const visible = (sel) => ev(`(function () { const a = ${sel}; if (!a) return false; const r = a.getBoundingClientRect(), t = document.elementFromPoint(r.left + Math.min(5, r.width / 2), r.top + Math.min(5, r.height / 2)); return !!t && (t === a || a.contains(t)); })()`);
      for (const [btn, name, inp] of [['#btnGoto', 'Go to', '.ide-pick-in'], ['#btnFind', 'Find', '.ide-find-in']]) {
        await openPanel('sq');
        await clickSel(btn); await wait(`!(EP.SpriteUI && EP.SpriteUI.isOpen()) && document.activeElement === document.querySelector('${inp}')`, 5000);
        C(!(await panelOpen()), 'find: ' + name + ' with the panel open closes the panel, so its input is not hidden under it');
        C(await ev(`document.activeElement === document.querySelector('${inp}')`) && await visible(`document.querySelector('${inp}')`), 'find: ' + name + ' puts the focus in its own visible input');
        const before = await text();
        const closedBefore = await ev("Array.prototype.filter.call(document.querySelectorAll('#logPanel li'), function (l) { return /sprite editor closed/.test(l.textContent); }).length");
        await keyDown('Escape', 'Escape', 27); await wait("document.activeElement === EP.App.editor().ext.ta", 5000);
        C(await ev("document.activeElement === EP.App.editor().ext.ta"), 'find: Esc from ' + name + ' returns the focus to the code');
        for (const ch of 'qq') { await g.send('Input.insertText', { text: ch }); await sleep(40); }
        await wait("EP.App.editor().getValue().indexOf('qq') >= 0", 5000);
        C((await text()) !== before && (await text()).indexOf('qq') >= 0, 'find: typing after ' + name + ' goes into the code');
        C(!(await panelOpen()) && (await ev("Array.prototype.filter.call(document.querySelectorAll('#logPanel li'), function (l) { return /sprite editor closed/.test(l.textContent); }).length")) === closedBefore, 'find: ...with no panel left open and no new "cart text was replaced" note');
        await restore();
      }
      // a bar that was open when the panel opens is closed, so nothing is hidden under the panel
      await ev('EP.Find.openBar(false)'); await wait("document.querySelector('.ide-find') && !document.querySelector('.ide-find').hidden", 5000);
      await openPanel('sq');
      C(await ev("(function () { const b = document.querySelector('.ide-find'); return !b || b.hidden; })()") && await panelOpen(), 'find: opening the panel closes an open Find bar');
      await restore();
    });

    await sect('at the caret and after', async () => {
      const C = (c, m) => check(c, T(m));
      const t0 = await text(), n0 = await nBlocks();
      // "after this sprite": the default inside a block, and the new block sits on the line below the open block
      await openPanel('mid');
      const exp = await ev(`(function () { const t = EP.App.editor().getValue(), b = EP.SpriteUI._state().block, nl = t.indexOf('\\n', b.call[1]); return nl < 0 ? -1 : nl + 1; })()`);
      await clickSel('.ide-spr-head .ide-spr-btn[aria-label="New sprite"]'); await wait('EP.SpriteUI._state().formOpen', 5000);
      let f = await formState();
      C(f.open && f.where === 'after' && f.opts.length === 2 && f.opts[0].where === 'after', 'after: inside a block the default placement is "after this sprite" (' + f.where + '; ' + f.opts.map((o) => o.where).join(',') + ')');
      await clickSel('.ide-spr-create'); await wait(`EP.Sprite.scanAll(EP.App.editor().getValue()).length === ${n0 + 1}`, 5000);
      const t1 = await text();
      const at = await ev(`(function () { const t = EP.App.editor().getValue(), b = EP.SpriteUI._state().block; return b ? t.lastIndexOf('\\n', b.call[0] - 1) + 1 : -1; })()`);
      C((await nBlocks()) === n0 + 1 && t1.slice(0, exp) === t0.slice(0, exp) && at === exp, 'after: "after this sprite" puts the new block on the line right below the open block (line start ' + at + ', expected ' + exp + ')');
      await wait("document.getElementById('statusChip').textContent === 'LIVE' && EP.App.state.errCount === 0", 15000);
      C((await ev("document.getElementById('statusChip').textContent")) === 'LIVE' && (await ev('EP.App.state.errCount')) === 0, 'after: ...and the cart compiles');
      await restore();
      // "at the caret": in a function body, with two options the default is "with"; choosing the caret creates one block and compiles
      const spots = await evj(`(function () { const t = EP.App.editor().getValue(), ix = EP.Sym.indexFor(t), out = [];
        ix.syms.forEach(function (s) { if (s.kind === 'fn') out.push({ name: s.name, at: s.body[0] + 2, tick: (s.anns || []).indexOf('@on_tick') >= 0 }); });
        out.sort(function (a, b) { return (b.tick ? 1 : 0) - (a.tick ? 1 : 0); }); return out.slice(0, 12); })()`);
      let did = false;
      for (const sp of spots) {
        await closePanel(); await caretAt(sp.at); await clickSel('#btnSprite');
        if (!(await wait('EP.SpriteUI && EP.SpriteUI.isOpen()', 4000))) continue;
        await wait('EP.SpriteUI._state() && EP.SpriteUI._state().formOpen', 5000);
        const ff = await evj(`(function () { const F = EP.SpriteUI._state().form; return { open: EP.SpriteUI._state().formOpen, where: F.where_, opts: F.plan ? F.plan.options.map(function (o) { return o.where; }) : [], checked: Array.prototype.map.call(F.where.querySelectorAll('input[type=radio]'), function (r) { return r.value + '=' + r.checked; }) }; })()`);
        const ci = ff.opts.indexOf('caret');
        if (ci < 0 || ff.opts.length < 2) continue;
        C(ff.open && ff.where === 'with' && ff.checked[0] === 'with=true' && ff.opts.indexOf('with') < ci, 'caret: with two options (caret in fn ' + sp.name + (sp.tick ? ', an @on_tick' : '') + ') the default is "with the other sprites", offered before "at the caret" (' + ff.opts.join(',') + ')');
        await ev(`EP.SpriteUI._state().form.where.querySelectorAll('input[type=radio]')[${ci}].click()`);
        const w2 = await ev('EP.SpriteUI._state().form.where_');
        const nb = await nBlocks();
        await clickSel('.ide-spr-create'); await wait(`EP.Sprite.scanAll(EP.App.editor().getValue()).length === ${nb + 1}`, 5000);
        await wait("document.getElementById('statusChip').textContent === 'LIVE' && EP.App.state.errCount === 0", 15000);
        C(w2 === 'caret' && (await nBlocks()) === nb + 1 && (await ev("document.getElementById('statusChip').textContent")) === 'LIVE' && (await ev('EP.App.state.errCount')) === 0, 'caret: "at the caret" inserts one block and the cart compiles (' + nb + ' -> ' + (await nBlocks()) + ')');
        C(await ev('EP.SpriteUI.isOpen() && !EP.SpriteUI._state().formOpen && !!EP.SpriteUI._state().g'), 'caret: the panel now edits the new sprite');
        await closePanel(); await clickSel('#btnUndo'); await wait(`EP.App.editor().getValue() === ${JSON.stringify(t0)}`, 5000);
        C((await text()) === t0, 'caret: one toolbar Undo removes it');
        did = true; break;
      }
      C(did, 'caret: found a function body where "at the caret" is offered');
      await restore();
    });

    await sect('spr() on the console', async () => {
      const C = (c, m) => check(c, T(m));
      const pick = async (id) => { await ev(`(function () { const s = document.getElementById('cartPick'); s.value = ${JSON.stringify(id)}; s.dispatchEvent(new Event('change', { bubbles: true })); })()`); await wait(`EP.App.state.cartId === ${JSON.stringify(id)} && EP.App.state.loaded`, 30000); await flush(); };
      await closePanel(); await pick('hello');
      const lorig = await text();
      const px = (x, y) => ev(`(function () { const M = EP.App.M, p = M._ec_framebuffer(); return M.HEAPU8[p + ${y} * 160 + ${x}]; })()`);   // the palette index the console drew
      const before = await px(103, 103);
      await caretAt(0); await clickSel('#btnSprite'); await wait('EP.SpriteUI && EP.SpriteUI.isOpen() && EP.SpriteUI._state().formOpen', 5000);
      const f = await formState(); const id = f.id;
      await clickSel('.ide-spr-create'); await wait('EP.SpriteUI.isOpen() && !EP.SpriteUI._state().formOpen && !!EP.SpriteUI._state().g', 5000);
      await key('g'); await pickCol(14); await ev('EP.SpriteUI._state().els.cv.focus()');
      const c0 = await cellXY(0, 0); await mouse('mouseMoved', c0.x, c0.y); await mouse('mousePressed', c0.x, c0.y); await mouse('mouseReleased', c0.x, c0.y, { buttons: 0 }); await flush();
      C(await ev(`(function () { const g = EP.SpriteUI._state().g; for (let i = 0; i < g.px.length; i++) if (g.px[i] !== 14) return false; return true; })()`), 'spr(): the new sprite (id ' + id + ') is filled with colour e');
      await closePanel();
      await ev(`(function () { const ed = EP.App.editor(), t = ed.getValue(), a = t.indexOf('    spr(0, x, y, 0);'); if (a < 0) throw new Error('no spr call in HELLO'); const at = a + '    spr(0, x, y, 0);'.length; ed.ext.apply(at, at, '\\n    spr(${id}, 100, 100, 0);', at, at, 'edit'); ed.ext.flush(); })()`);
      await wait("(function () { const M = EP.App.M, p = M._ec_framebuffer(); return M.HEAPU8[p + 103 * 160 + 103] === 14 && document.getElementById('statusChip').textContent === 'LIVE'; })()", 15000);
      const after = await px(103, 103);
      info('spr(): framebuffer index at (103,103): before ' + before + ', after ' + after);
      C(before !== 14 && after === 14 && (await ev("document.getElementById('statusChip').textContent")) === 'LIVE', 'spr(): after a spr(' + id + ', 100, 100, 0) call is added the console draws the new sprite (framebuffer index at (103,103) ' + before + ' -> ' + after + ', chip LIVE)');
      await restore(lorig); await pick('homefire');
    });

    // ---- themes -----------------------------------------------------------------------------------------------------------
    await putCaret('mid'); await keyDown('p', 'KeyP', 80, 1);
    await wait('EP.SpriteUI.isOpen()', 3000);
    for (const th of ['light', 'dark']) {
      await ev(`document.documentElement.setAttribute('data-theme', '${th}')`);
      await wait(`(function () { const st = EP.SpriteUI._state(), cs = getComputedStyle(st.root), tk = getComputedStyle(document.documentElement).getPropertyValue('--ed-bg').trim();
        const probe = document.createElement('i'); probe.style.color = tk; document.body.appendChild(probe); const want = getComputedStyle(probe).color; probe.remove();
        return cs.backgroundColor === want && cs.backgroundColor !== 'rgba(0, 0, 0, 0)'; })()`, 3000);
      await flush();
      const c = await evj(`(function () { const st = EP.SpriteUI._state(), cs = getComputedStyle(st.root), tk = getComputedStyle(document.documentElement).getPropertyValue('--ed-bg').trim();
        const probe = document.createElement('i'); probe.style.color = tk; document.body.appendChild(probe); const want = getComputedStyle(probe).color; probe.remove();
        return { bg: cs.backgroundColor, want: want }; })()`);
      check(c.bg === c.want && c.bg !== 'rgba(0, 0, 0, 0)', T('theme ' + th + ': the panel background is the editor background (' + c.bg + ')'));
      await g.shot(path.join(shots, 'sprite_' + (hash === '#js' ? 'js' : 'wasm') + '_theme_' + th + '.png'));
    }
    await ev("document.documentElement.removeAttribute('data-theme')");

    // ---- 375 px phone sheet ---------------------------------------------------------------------------------------------------
    await g.send('Emulation.setDeviceMetricsOverride', { width: 375, height: 800, deviceScaleFactor: 1, mobile: true });
    await wait("innerWidth === 375 && EP.App.phone && EP.App.phone.active()", 5000);
    await ev("EP.App.phone && EP.App.phone.open('code')");
    await wait("getComputedStyle(EP.SpriteUI._state().root).position === 'fixed'", 5000);     // below 600 px the editor is a sheet of the phone shell, and the panel is in it
    const ph = await evj(`(function () { const st = EP.SpriteUI._state(), r = st.root.getBoundingClientRect(), cs = getComputedStyle(st.root);
      return { open: EP.SpriteUI.isOpen(), pos: cs.position, z: cs.zIndex, x: r.left, w: r.width, h: r.height, vw: innerWidth, vh: innerHeight, docW: document.documentElement.scrollWidth, rootScroll: st.root.scrollWidth, rootClient: st.root.clientWidth }; })()`);
    check(ph.open && ph.pos === 'fixed' && ph.z === '45' && Math.abs(ph.w - ph.vw) < 2 && Math.abs(ph.h - ph.vh) < 2, T('375 px: the panel is a full-screen fixed sheet at z-index 45 (' + Math.round(ph.w) + 'x' + Math.round(ph.h) + ' of ' + ph.vw + 'x' + ph.vh + ')'));
    check(ph.docW <= ph.vw && ph.rootScroll <= ph.rootClient + 1, T('375 px: no horizontal overflow (document ' + ph.docW + ' of ' + ph.vw + ', panel ' + ph.rootScroll + ' of ' + ph.rootClient + ')'));
    const small = await evj(`(function () { const out = [], n = Array.prototype.filter.call(EP.SpriteUI._state().root.querySelectorAll('button, input, select, canvas'), function (c) { const r = c.getBoundingClientRect(); return r.width > 0 && r.height > 0 && getComputedStyle(c).visibility !== 'hidden'; });
      n.forEach(function (c) { const r = c.getBoundingClientRect(); if (c.tagName !== 'CANVAS' && (r.width < 43.5 || r.height < 43.5)) out.push(c.tagName + '.' + c.className + ' ' + Math.round(r.width) + 'x' + Math.round(r.height)); }); return { n: n.length, small: out }; })()`);
    check(small.n > 10 && small.small.length === 0, T('375 px: every one of the ' + small.n + ' panel controls is at least 44 px in both directions' + (small.small.length ? ' (small: ' + small.small.slice(0, 4).join(', ') + ')' : '')));
    await g.shot(path.join(shots, 'sprite_' + (hash === '#js' ? 'js' : 'wasm') + '_phone_375.png'));
    await ev('EP.SpriteUI.close("user")');
    await g.send('Emulation.setDeviceMetricsOverride', { width: 900, height: 1100, deviceScaleFactor: 1, mobile: false });
    await wait('innerWidth === 900 && innerHeight === 1100', 5000);

    // ---- the cart text was replaced: the panel closes --------------------------------------------------------------------------
    await putCaret('mid'); await keyDown('p', 'KeyP', 80, 1);
    await wait('EP.SpriteUI.isOpen()', 3000);
    await ev("EP.App.editor().setValue('fn tick() {\\n}\\n')");
    await wait('!(EP.SpriteUI && EP.SpriteUI.isOpen())', 5000);
    check(!(await panelOpen()), T('replacing the cart text closes the panel'));

    // ---- real touch (CDP touch events): the chip tap, drawing, long press, a second finger, pinch, two-finger pan, Close; and the #mock page ----
    await sect('touch', async () => {
      const C = (c, m) => check(c, T(m));
      await g.send('Emulation.setDeviceMetricsOverride', { width: 375, height: 800, deviceScaleFactor: 2, mobile: true });
      await g.send('Emulation.setTouchEmulationEnabled', { enabled: true, maxTouchPoints: 5 });
      await g.send('Emulation.setEmulatedMedia', { features: [{ name: 'pointer', value: 'coarse' }, { name: 'hover', value: 'none' }] });
      try {
        await g.nav(URL0 + '?touch=1&cart=homefire' + hash);
        await wait('window.EP && EP.App && EP.App.state.loaded', 90000);
        await ev("EP.App.phone && EP.App.phone.open('code')"); await wait("EP.App.phone && EP.App.phone.stack().slice(-1)[0] === 'code' && document.getAnimations().filter(function (a) { return a instanceof CSSTransition && a.playState === 'running'; }).length === 0", 5000);   // the editor is a sheet of the phone shell
        const touch = (type, pts) => g.send('Input.dispatchTouchEvent', { type, touchPoints: pts.map((p, i) => ({ x: p.x, y: p.y, id: p.id === undefined ? i : p.id, radiusX: 2, radiusY: 2, force: 1 })) });
        const st = (e) => ev('EP.SpriteUI._state().' + e);
        check(await openPart('sprites_items.ember'), T('touch: the part with the largest sprite (sprites_items.ember) opens'));   // the part with the largest sprite (24x32): the pan needs one larger than the stage
        await putCaret('largest');
        await wait("document.querySelector('.ide-spr-chip') && !document.querySelector('.ide-spr-chip').hidden", 3000);
        await ev('new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)))');
        const chipR = await evj("(function () { const c = document.querySelector('.ide-spr-chip'); if (!c || c.hidden) return null; const r = c.getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2 }; })()");
        if (chipR) { await touch('touchStart', [chipR]); await touch('touchEnd', []); }
        C(!!chipR && await wait('EP.SpriteUI && EP.SpriteUI.isOpen() && !!EP.SpriteUI._state().g', 6000), 'touch: a tap on the chip opens the panel');
        await ev('new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)))');
        const ae = await ev("document.activeElement.tagName + '.' + document.activeElement.className");
        C(!/INPUT|TEXTAREA/.test(ae), 'touch: opening on a phone leaves focus out of any text field (' + ae + ')');
        await penTool();
        const t0 = await text();
        await ev(`EP.SpriteUI._state().color = (EP.Sprite.get(EP.SpriteUI._state().g, 0, 2) === 12 ? 13 : 12)`);
        const p0 = await cellXY(0, 2), p1 = await cellXY(1, 2), p2 = await cellXY(2, 2), p3 = await cellXY(3, 2);
        await touch('touchStart', [p0]); for (const p of [p1, p2, p3]) { await touch('touchMove', [p]); await sleep(20); } await touch('touchEnd', []); await sleep(150);
        const pk = await evj('EP.App.editor().ext.peek(false)');
        C((await text()) !== t0 && (await gv(3, 2)) === (await st('color')) && pk && pk.kind === 'sprite', 'touch: a one-finger drag draws one sprite step');
        await ev('EP.SpriteUI._state().els.undoBtn.click()'); await sleep(80);
        C((await text()) === t0, 'touch: panel Undo takes it back');
        const c5 = await cellXY(5, 5), v55 = await gv(5, 5);
        await ev('EP.SpriteUI._state().color = ' + (v55 === 1 ? 2 : 1));
        // Wait for ide_sprite_ui.js's 450 ms long-press timer to fire
        await touch('touchStart', [c5]); await wait('EP.SpriteUI._state().color === ' + v55 + ' && EP.SpriteUI._state().lp === null', 2000); await touch('touchEnd', []); await sleep(120);
        C((await st('color')) === v55 && (await text()) === t0, 'touch: a long press picks the colour under the finger (' + v55 + ') and writes nothing');
        const a0 = await cellXY(0, 4), a1 = await cellXY(2, 4);
        await ev('EP.SpriteUI._state().color = ' + ((await gv(1, 4)) === 9 ? 8 : 9));
        await touch('touchStart', [{ x: a0.x, y: a0.y, id: 1 }]); await touch('touchMove', [{ x: a1.x, y: a1.y, id: 1 }]); await sleep(30);
        const opMid = (await st('op')) !== null;
        await touch('touchStart', [{ x: a1.x, y: a1.y, id: 1 }, { x: a1.x + 60, y: a1.y + 60, id: 2 }]);
        await touch('touchMove', [{ x: a1.x - 20, y: a1.y - 20, id: 1 }, { x: a1.x + 100, y: a1.y + 100, id: 2 }]); await sleep(30);
        await touch('touchEnd', []); await sleep(150);
        C(opMid && (await text()) === t0, 'touch: a second finger cancels the stroke the first finger started (nothing written)');
        // pinch: two fingers apart / together change the zoom; the same two fingers moving together pan the canvas; neither writes
        const cvc = await evj("(function () { const r = EP.SpriteUI._state().els.cv.getBoundingClientRect(); return { x: r.left + r.width / 2, y: r.top + r.height / 2 }; })()");
        const pinch = async (d0, d1) => {
          const f = (d) => [{ x: cvc.x - d / 2, y: cvc.y, id: 1 }, { x: cvc.x + d / 2, y: cvc.y, id: 2 }];
          await touch('touchStart', f(d0));
          for (let i = 1; i <= 6; i++) { await touch('touchMove', f(d0 + (d1 - d0) * i / 6)); await sleep(20); }
          await touch('touchEnd', []); await sleep(120);
        };
        const zA = await st('zoom');
        await pinch(150, 60); const zB = await st('zoom');
        await pinch(60, 150); const zC = await st('zoom');
        C(zB < zA && zC > zB && (await text()) === t0, 'touch: a pinch in zooms out and a pinch out zooms in, writing nothing (' + [zA, zB, zC].join(' ') + ')');
        const o0 = await evj('({ x: EP.SpriteUI._state().ox, y: EP.SpriteUI._state().oy })');
        const mv = async (dx, dy) => {
          const f = (k) => [{ x: cvc.x - 40 + dx * k, y: cvc.y + dy * k, id: 1 }, { x: cvc.x + 40 + dx * k, y: cvc.y + dy * k, id: 2 }];
          await touch('touchStart', f(0)); for (let i = 1; i <= 6; i++) { await touch('touchMove', f(i / 6)); await sleep(20); } await touch('touchEnd', []); await sleep(120);
        };
        const wide = await ev('(function () { const s = EP.SpriteUI._state(); return s.g.w * s.zoom > s.sw && s.g.h * s.zoom > s.sh; })()');
        await mv(-24, -18);
        const o1 = await evj('({ x: EP.SpriteUI._state().ox, y: EP.SpriteUI._state().oy })');
        C(wide && (o1.x !== o0.x || o1.y !== o0.y) && (await text()) === t0, 'touch: two fingers moving together pan a sprite larger than the stage (' + wide + '; offset ' + o0.x + ',' + o0.y + ' -> ' + o1.x + ',' + o1.y + ') and write nothing');
        await ev("EP.SpriteUI._state().els.closeBtn.click()"); await wait('!(EP.SpriteUI && EP.SpriteUI.isOpen()) && document.activeElement && document.activeElement !== document.body && document.activeElement.getBoundingClientRect().width > 0', 5000);
        await ev('new Promise(r => requestAnimationFrame(r))');
        const ae2 = await ev("document.activeElement.tagName + '#' + document.activeElement.id + (document.getElementById('workCol').contains(document.activeElement) ? ' in workCol' : '')");
        const onPhone = await ev("!!(EP.App.phone && EP.App.phone.active())");
        C(!(await panelOpen()) && (onPhone ? /^BUTTON#.* in workCol$/.test(ae2) : ae2 === 'BUTTON#btnSprite'), 'touch: Close returns the focus to ' + (onPhone ? 'a button of the editor sheet header' : '#btnSprite') + ', not the code (' + ae2 + ')');
        // the #mock page: the panel on the dev mock module (a cart with no sprite blocks: the New form)
        await g.send('Emulation.setTouchEmulationEnabled', { enabled: false });
        await g.send('Emulation.setEmulatedMedia', { features: [] });
        await g.send('Emulation.setDeviceMetricsOverride', { width: 900, height: 1100, deviceScaleFactor: 1, mobile: false });
        await g.nav(URL0 + '?mock=1#mock');
        await wait('window.EP && EP.App && EP.App.state.loaded', 30000);
        await caretAt(await ev("EP.App.editor().getValue().indexOf('cls(') + 1"));
        await clickSel('#btnSprite');
        C(await wait('EP.SpriteUI && EP.SpriteUI.isOpen() && EP.SpriteUI._state().formOpen', 6000), 'mock: on #mock the Sprite button opens the panel');
        const fm = await formState();
        C(fm.open && fm.opts.length >= 1 && fm.create, 'mock: with no sprite blocks the New form offers a placement (' + fm.opts.map((o) => o.label).join(' | ') + ')');
        const nbm = await nBlocks();
        await clickSel('.ide-spr-create'); await wait(`EP.Sprite.scanAll(EP.App.editor().getValue()).length === ${nbm + 1} && !!EP.SpriteUI._state().g`, 5000);
        C((await nBlocks()) === nbm + 1 && await ev('!!EP.SpriteUI._state().g'), 'mock: Create adds one block and the panel edits it');
        await pickCol(9); await stroke([[0, 0], [1, 0]]);
        C((await gv(0, 0)) === 9 && (await gv(1, 0)) === 9 && await gridMatchesText(), 'mock: a stroke on the mock page writes the pixels');
        await closePanel();
      } finally {
        await g.send('Emulation.setTouchEmulationEnabled', { enabled: false }).catch(() => {});
        await g.send('Emulation.setEmulatedMedia', { features: [] }).catch(() => {});
        await g.send('Emulation.setDeviceMetricsOverride', { width: 900, height: 1100, deviceScaleFactor: 1, mobile: false }).catch(() => {});
      }
    });

    // ---- the toolbar for decision U4 (pictures only; never judged here) -----------------------------------------------------------
    if (first) {
      await g.nav(URL0 + '?u4=1');
      await wait('window.EP && EP.App && EP.App.state.loaded', 90000);
      await ev('new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)))');
      for (const w of [375, 980, 1100, 1272, 1440]) {
        await g.send('Emulation.setDeviceMetricsOverride', { width: w, height: 900, deviceScaleFactor: 1, mobile: w < 600 });
        await wait('innerWidth === ' + w, 5000);
        await ev('new Promise(r => requestAnimationFrame(() => requestAnimationFrame(r)))');
        const r = await evj(`(function () { const t = document.getElementById('toolbar').getBoundingClientRect(), vis = Array.prototype.filter.call(document.querySelectorAll('#toolbar .tb-btn, #toolbar .tb-screen'), function (b) { const q = b.getBoundingClientRect(); return q.width > 0 && q.height > 0; }),   // the hidden Revert confirm buttons are not a row
            rowsOf = function (list) { return Array.from(new Set(list.map(function (b) { return Math.round(b.getBoundingClientRect().top); }))).length; };
          return { y: Math.max(0, t.top - 8), h: t.height + 16, rows: rowsOf(vis), rowsNoSprite: rowsOf(vis.filter(function (b) { return b.id !== 'btnSprite'; })), bw: document.getElementById('btnSprite').getBoundingClientRect().width, docW: document.documentElement.scrollWidth }; })()`);
        const file = path.join(u4, 'toolbar_' + w + '.png');
        await g.shot(file, { x: 0, y: 0, width: w, height: Math.min(900, Math.round(r.y + r.h + 60)) });
        info('toolbar at ' + w + ' px: ' + r.rows + ' visible row(s) of buttons (' + r.rowsNoSprite + ' without the Sprite button' + (r.rows > r.rowsNoSprite ? ', so the Sprite button alone adds a row' : '') + '), toolbar height ' + Math.round(r.h - 16) + ' px, Sprite button ' + Math.round(r.bw) + ' px wide, page scrollWidth ' + r.docW + ' -> ' + file);
        check(r.docW <= w, T('toolbar at ' + w + ' px: the page has no horizontal overflow (' + r.docW + ')'));
      }
      await g.send('Emulation.setDeviceMetricsOverride', { width: 900, height: 1100, deviceScaleFactor: 1, mobile: false });
    }

    // ---- bench S6 (plan 4): dev/ide_bench.html?rows=sprite, at desktop and phone width; the numbers are information, never a pass/fail ----
    if (first) {
      for (const bw of [900, 375]) {
        await g.send('Emulation.setDeviceMetricsOverride', { width: bw, height: 1000, deviceScaleFactor: bw < 600 ? 2 : 1, mobile: bw < 600 });
        info('bench S6 at ' + bw + ' px: starting, 1-minute load ' + load());
        await g.nav('http://127.0.0.1:' + PORT + '/web/console/dev/ide_bench.html?rows=sprite&auto=1&w=' + bw);
        const done = await wait("document.title === 'bench done'", 300000);
        const outText = String(await ev("document.getElementById('out').textContent") || '');
        const lines = outText.split('\n');
        for (const l of lines) if (/^(S6|   [A-Z]|   hook|   first)/.test(l)) info('bench S6 at ' + bw + ' px: ' + l.trim());
        info('bench S6 at ' + bw + ' px: finished, 1-minute load ' + load());
        check(done, T('bench S6 at ' + bw + ' px finishes'));
        check(/\nok  S6: every stroke changed the text, every panel undo took one back, the text is restored/.test(outText), T('bench S6 at ' + bw + ' px: 40 strokes changed the text, 40 panel undos took them back, the text is restored on all three sprites'));
        const hk = /hook samples: (\d+) caret moves/.exec(outText);
        check(hk && +hk[1] >= 30, T('bench S6 at ' + bw + ' px: the sprite hook was timed on ' + (hk ? hk[1] : 0) + ' caret moves'));
        // a ResizeObserver loop notice is the browser's own warning about the bench page's bare layout at phone width (the real page, checked above at 375 px, has none): shown, not failed
        const badLines = lines.filter((l) => /^(BAD|ERROR|FAILED|S6 SKIPPED)/.test(l) && !/^ERROR: ResizeObserver loop/.test(l));
        for (const l of lines) if (/^ERROR: ResizeObserver loop/.test(l)) info('bench S6 at ' + bw + ' px: ' + l.slice(0, 90));
        check(badLines.length === 0, T('bench S6 at ' + bw + ' px: no BAD, ERROR, FAILED or SKIPPED line' + (badLines.length ? ': ' + badLines[0].slice(0, 120) : '')));
        for (const key of ['S6 open, first', 'S6 open, later', 'S6 describe', 'S6 New form', 'S6 scanAll', 'S6 hook alone (caret)']) check(outText.indexOf(key) >= 0, T('bench S6 at ' + bw + ' px prints the row "' + key + '"'));
      }
      await g.send('Emulation.setDeviceMetricsOverride', { width: 900, height: 1100, deviceScaleFactor: 1, mobile: false });
    }

    const e = errs();
    check(e.length === 0, T('no console errors or exceptions' + (e.length ? ': ' + e[0] : '')));
  } catch (e) {
    check(false, T('threw ' + (e && e.message)));
  } finally { g.close(); await stopShell(); }
}

await stopShell();
console.log('sprite_check: load ' + load());
await runModule('wasm EH', '', true);
if (!process.env.ONLYEH) await runModule('wasm2js', '#js', false);
console.log('sprite_check: ' + checks + ' checks, ' + fails + ' failed, load ' + load());
srv.close();
console.log(fails ? 'sprite_check: FAIL' : 'sprite_check: PASS');
process.exit(fails ? 1 : 0);
