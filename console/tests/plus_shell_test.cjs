#!/usr/bin/env node
// plus_shell_test.cjs [REPO]
// Unit tests for web/console/plus_shell.js (EP.PlusShell pure helpers & mock-DOM multi-touch controller).
'use strict';
const assert = require('assert');
const path = require('path');
const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const PlusShell = require(path.join(REPO, 'web/console/plus_shell.js'));

let failures = 0;
function test(name, fn) {
  try { fn(); console.log('ok   ' + name); }
  catch (e) { failures++; console.log('FAIL ' + name + ': ' + e.message); }
}

// Reference copy of app.js stickAxisValue(r, dz)
function refStickAxisValue(r, dz) {
  let a = Math.abs(r);
  if (a > 32767) a = 32767;
  if (a <= dz) return 0;
  const v = Math.floor(((a - dz) * 127 + Math.floor((32767 - dz) / 2)) / (32767 - dz));
  return r < 0 ? -v : v;
}

test('normalizeShell is strict, case-insensitive, trimmed, defaults to pocket', () => {
  assert.strictEqual(PlusShell.normalizeShell('plus'), 'plus');
  assert.strictEqual(PlusShell.normalizeShell('  PLUS  '), 'plus');
  assert.strictEqual(PlusShell.normalizeShell('Plus\n'), 'plus');
  assert.strictEqual(PlusShell.normalizeShell('pocket'), 'pocket');
  assert.strictEqual(PlusShell.normalizeShell(' POCKET '), 'pocket');
  assert.strictEqual(PlusShell.normalizeShell(''), 'pocket');
  assert.strictEqual(PlusShell.normalizeShell('pro'), 'pocket');
  assert.strictEqual(PlusShell.normalizeShell('ep-16+'), 'pocket');
  assert.strictEqual(PlusShell.normalizeShell(null), 'pocket');
  assert.strictEqual(PlusShell.normalizeShell(undefined), 'pocket');
  assert.strictEqual(PlusShell.normalizeShell(123), 'pocket');
});

test('parseShellHeader scans first 32 lines for // @cart.shell:', () => {
  assert.strictEqual(PlusShell.parseShellHeader('// @cart.shell: plus\nfunc init() {}\n'), 'plus');
  assert.strictEqual(PlusShell.parseShellHeader('  //   @cart.shell :  PLUS  \r\n'), 'plus');
  assert.strictEqual(PlusShell.parseShellHeader('// @cart.shell: pocket\n'), 'pocket');
  assert.strictEqual(PlusShell.parseShellHeader('// @cart.title: Cairnlight\n// @cart.shell: Plus\n'), 'plus');
  assert.strictEqual(PlusShell.parseShellHeader('// @cart.shell: invalid\n'), '');
  assert.strictEqual(PlusShell.parseShellHeader('// @cart.shell: \n'), '');
  assert.strictEqual(PlusShell.parseShellHeader('// @cart.title: plus\n'), '');
  assert.strictEqual(PlusShell.parseShellHeader(''), '');
  assert.strictEqual(PlusShell.parseShellHeader(null), '');

  // Exactly line 32 (index 31) is scanned
  const at32 = Array(31).fill('// comment').concat(['// @cart.shell: plus']).join('\n');
  assert.strictEqual(PlusShell.parseShellHeader(at32), 'plus');

  // Line 33 (index 32) is NOT scanned
  const at33 = Array(32).fill('// comment').concat(['// @cart.shell: plus']).join('\n');
  assert.strictEqual(PlusShell.parseShellHeader(at33), '');
});

test('resolveShell precedence: override > marketShell > header > pocket', () => {
  const plusSrc = '// @cart.shell: plus\n';
  const pocketSrc = '// @cart.shell: pocket\n';
  const plainSrc = '// plain cart\n';

  assert.strictEqual(PlusShell.resolveShell({ override: 'pocket', marketShell: 'plus', sourceText: plusSrc }), 'pocket');
  assert.strictEqual(PlusShell.resolveShell({ override: 'plus', marketShell: 'pocket', sourceText: pocketSrc }), 'plus');
  assert.strictEqual(PlusShell.resolveShell({ override: 'auto', marketShell: 'plus', sourceText: pocketSrc }), 'plus');
  assert.strictEqual(PlusShell.resolveShell({ override: '', marketShell: 'pocket', sourceText: plusSrc }), 'pocket');
  assert.strictEqual(PlusShell.resolveShell({ override: 'bogus', marketShell: 'plus', sourceText: pocketSrc }), 'plus');
  assert.strictEqual(PlusShell.resolveShell({ override: 'auto', marketShell: '', sourceText: plusSrc }), 'plus');
  assert.strictEqual(PlusShell.resolveShell({ override: 'auto', marketShell: 'invalid', sourceText: plusSrc }), 'plus');
  assert.strictEqual(PlusShell.resolveShell({ override: '', marketShell: '', sourceText: plainSrc }), 'pocket');
  assert.strictEqual(PlusShell.resolveShell({}), 'pocket');
});

test('stickVec handles degenerate inputs safely', () => {
  assert.deepStrictEqual(PlusShell.stickVec(10, 10, 0), { nx: 0, ny: 0, x: 0, y: 0 });
  assert.deepStrictEqual(PlusShell.stickVec(10, 10, -5), { nx: 0, ny: 0, x: 0, y: 0 });
  assert.deepStrictEqual(PlusShell.stickVec(NaN, 10, 20), { nx: 0, ny: 0, x: 0, y: 0 });
  assert.deepStrictEqual(PlusShell.stickVec(0, 0, 20), { nx: 0, ny: 0, x: 0, y: 0 });
});

test('stickVec clamps circularly and matches app.js stickAxisValue deadzone formula', () => {
  const R = 40;
  // Full travel cardinal axes = +-127
  assert.deepStrictEqual(PlusShell.stickVec(R, 0, R), { nx: 1, ny: 0, x: 127, y: 0 });
  assert.deepStrictEqual(PlusShell.stickVec(-R, 0, R), { nx: -1, ny: 0, x: -127, y: 0 });
  assert.deepStrictEqual(PlusShell.stickVec(0, R, R), { nx: 0, ny: 1, x: 0, y: 127 });
  assert.deepStrictEqual(PlusShell.stickVec(0, -R, R), { nx: 0, ny: -1, x: 0, y: -127 });

  // Beyond radius clamps to unit circle
  const over = PlusShell.stickVec(R * 2, R * 2, R);
  const mag = Math.hypot(over.nx, over.ny);
  assert.ok(Math.abs(mag - 1) < 1e-12, 'expected circular unit clamp, got ' + mag);
  const expDiag = refStickAxisValue(Math.round(Math.SQRT1_2 * 32767), 4096);
  assert.strictEqual(over.x, expDiag);
  assert.strictEqual(over.y, expDiag);

  // Inside default deadzone (4096 / 32767 ~= 0.125)
  const inner = PlusShell.stickVec(R * 0.10, -R * 0.12, R);
  assert.strictEqual(inner.x, 0);
  assert.strictEqual(inner.y, 0);
  assert.ok(Math.abs(inner.nx - 0.10) < 1e-12);
  assert.ok(Math.abs(inner.ny + 0.12) < 1e-12);

  // Deadzone boundary -> 0
  const edge = PlusShell.stickVec(R * (4096 / 32767), 0, R);
  assert.strictEqual(edge.x, 0);

  // Half travel -> deadzone-rescaled match
  const half = PlusShell.stickVec(R * 0.5, 0, R);
  assert.strictEqual(half.x, refStickAxisValue(Math.round(0.5 * 32767), 4096));

  // Explicit zero deadzone
  const noDz = PlusShell.stickVec(R * 0.1, 0, R, 0);
  assert.strictEqual(noDz.x, refStickAxisValue(Math.round(0.1 * 32767), 0));
  assert.ok(noDz.x > 0);
});

// Minimal mock DOM element for testing EP.PlusShell.create()
function makeEl(id, rect) {
  const listeners = Object.create(null);
  const classes = new Set();
  const attrs = Object.create(null);
  const props = Object.create(null);
  const children = Object.create(null);
  return {
    id: id || '',
    textContent: '',
    style: {
      setProperty: (k, v) => { props[k] = v; },
      getPropertyValue: (k) => props[k] || '',
      removeProperty: (k) => { delete props[k]; }
    },
    classList: {
      add: (c) => classes.add(c),
      remove: (c) => classes.delete(c),
      contains: (c) => classes.has(c),
      toggle: (c, force) => {
        const on = force === undefined ? !classes.has(c) : !!force;
        if (on) classes.add(c); else classes.delete(c);
        return on;
      }
    },
    setAttribute: (k, v) => { attrs[k] = String(v); },
    getAttribute: (k) => attrs[k],
    addEventListener: (t, fn) => { (listeners[t] = listeners[t] || []).push(fn); },
    removeEventListener: (t, fn) => { if (listeners[t]) listeners[t] = listeners[t].filter((f) => f !== fn); },
    dispatch: (t, ev) => {
      ev = Object.assign({ cancelable: false, preventDefault: () => {}, pointerType: 'touch', button: 0 }, ev);
      (listeners[t] || []).slice().forEach((fn) => fn(ev));
    },
    setPointerCapture: () => {},
    focus: () => {},
    getBoundingClientRect: () => rect || { left: 0, top: 0, width: 100, height: 100 },
    querySelector: (sel) => children[sel] || null,
    _setChild: (sel, el) => { children[sel] = el; }
  };
}

test('create() manages shell state, brand labels, multi-touch sticks, and button bits', () => {
  const els = Object.create(null);
  const shellEl = makeEl('shell');
  const wmModel = makeEl('wmModel');
  const wmPocket = makeEl('wmPocket');
  const stripeSub = makeEl('stripeSub');
  shellEl._setChild('.wm-model', wmModel);
  shellEl._setChild('.wm-pocket', wmPocket);
  shellEl._setChild('.stripe-name span', stripeSub);

  const stickL = makeEl('stickL', { left: 0, top: 0, width: 100, height: 100 });
  const wellL = makeEl('wellL', { left: 0, top: 0, width: 100, height: 100 });
  const puckL = makeEl('puckL', { left: 21, top: 21, width: 58, height: 58 });
  stickL._setChild('.stick-well', wellL);
  stickL._setChild('.stick-puck', puckL);

  const stickR = makeEl('stickR', { left: 200, top: 0, width: 100, height: 100 });
  const wellR = makeEl('wellR', { left: 200, top: 0, width: 100, height: 100 });
  const puckR = makeEl('puckR', { left: 221, top: 21, width: 58, height: 58 });
  stickR._setChild('.stick-well', wellR);
  stickR._setChild('.stick-puck', puckR);

  const ids = ['btnX', 'btnY', 'btnL1', 'btnR1', 'btnL2', 'btnR2', 'btnL3', 'btnR3'];
  ids.forEach((id) => { els[id] = makeEl(id); shellEl._setChild('#' + id, els[id]); });

  const win = makeEl('win');
  const doc = { getElementById: (id) => (id === 'shell' ? shellEl : els[id] || null) };
  const shellEvents = [];
  const btnEvents = [];

  const ctrl = PlusShell.create({
    document: doc,
    window: win,
    shellEl: shellEl,
    stickLEl: stickL,
    stickREl: stickR,
    onShellChange: (m) => shellEvents.push(m),
    onButtonChange: (bits, bit, down) => btnEvents.push([bits, bit, down])
  });

  // Starts in pocket mode
  assert.strictEqual(ctrl.getShell(), 'pocket');
  assert.strictEqual(shellEl.classList.contains('shell-plus'), false);
  assert.strictEqual(shellEl.getAttribute('data-console-shell'), 'pocket');
  assert.strictEqual(wmModel.textContent, 'EP-16');
  assert.strictEqual(wmPocket.textContent, 'POCKET');
  assert.strictEqual(stripeSub.textContent, 'POCKET');

  // Switch to plus mode
  assert.strictEqual(ctrl.setShell('plus'), 'plus');
  assert.strictEqual(shellEl.classList.contains('shell-plus'), true);
  assert.strictEqual(shellEl.getAttribute('data-console-shell'), 'plus');
  assert.strictEqual(wmModel.textContent, 'EP-16+');
  assert.strictEqual(wmPocket.textContent, 'PLUS');
  assert.strictEqual(stripeSub.textContent, 'PLUS');
  assert.deepStrictEqual(shellEvents, ['plus']);

  // Multi-touch drag BOTH sticks simultaneously (left full right, right full up)
  stickL.dispatch('pointerdown', { pointerId: 1, clientX: 50, clientY: 50 });
  stickL.dispatch('pointermove', { pointerId: 1, clientX: 150, clientY: 50 });
  stickR.dispatch('pointerdown', { pointerId: 2, clientX: 250, clientY: 50 });
  stickR.dispatch('pointermove', { pointerId: 2, clientX: 250, clientY: -50 });
  assert.strictEqual(stickL.classList.contains('is-active'), true);
  assert.strictEqual(stickR.classList.contains('is-active'), true);
  const s1 = ctrl.poll();
  assert.deepStrictEqual(s1.axes, [127, 0, 0, -127]);

  // Press L1 (10), R2 (13), X (8), Y (9), L3 (18), R3 (19) simultaneously
  els.btnL1.dispatch('pointerdown', { pointerId: 3 });
  els.btnR2.dispatch('pointerdown', { pointerId: 4 });
  els.btnX.dispatch('pointerdown', { pointerId: 5 });
  els.btnY.dispatch('pointerdown', { pointerId: 6 });
  els.btnL3.dispatch('pointerdown', { pointerId: 7 });
  els.btnR3.dispatch('pointerdown', { pointerId: 8 });
  const expected = (1 << 10) | (1 << 13) | (1 << 8) | (1 << 9) | (1 << 18) | (1 << 19);
  assert.strictEqual(ctrl.poll().bits, expected);
  assert.strictEqual(els.btnL1.classList.contains('is-active'), true);
  assert.strictEqual(els.btnR2.classList.contains('is-active'), true);

  // Release L1 and stickL only; R2 and stickR stay held
  els.btnL1.dispatch('pointerup', { pointerId: 3 });
  stickL.dispatch('pointerup', { pointerId: 1 });
  const s2 = ctrl.poll();
  assert.strictEqual(s2.bits, expected & ~(1 << 10));
  assert.deepStrictEqual(s2.axes, [0, 0, 0, -127]);
  assert.strictEqual(stickL.classList.contains('is-active'), false);
  assert.strictEqual(stickR.classList.contains('is-active'), true);

  // poll() returns a fresh copy
  s2.axes[3] = 99;
  assert.strictEqual(ctrl.poll().axes[3], -127);

  // Switching back to pocket clears everything
  ctrl.setShell('pocket');
  assert.deepStrictEqual(ctrl.poll(), { bits: 0, axes: [0, 0, 0, 0] });
  assert.strictEqual(stickR.classList.contains('is-active'), false);
  assert.strictEqual(els.btnR2.classList.contains('is-active'), false);
  assert.strictEqual(wmModel.textContent, 'EP-16');

  // Fingers whose pointerup the browser lost: held while another finger is on the glass, let go when none is; what a mouse holds stays
  ctrl.setShell('plus');
  stickL.dispatch('pointerdown', { pointerId: 21, clientX: 50, clientY: 50 });
  stickL.dispatch('pointermove', { pointerId: 21, clientX: 150, clientY: 50 });
  els.btnL1.dispatch('pointerdown', { pointerId: 22 });
  els.btnR2.dispatch('pointerdown', { pointerId: 23, pointerType: 'mouse' });
  win.dispatch('touchend', { touches: [{ identifier: 0 }] });
  assert.deepStrictEqual(ctrl.poll(), { bits: (1 << 10) | (1 << 13), axes: [127, 0, 0, 0] });
  win.dispatch('touchend', { touches: [] });
  assert.deepStrictEqual(ctrl.poll(), { bits: 1 << 13, axes: [0, 0, 0, 0] });
  assert.strictEqual(stickL.classList.contains('is-active'), false);
  assert.strictEqual(els.btnL1.classList.contains('is-active'), false);
  els.btnR2.dispatch('pointerup', { pointerId: 23, pointerType: 'mouse' });
  assert.strictEqual(ctrl.poll().bits, 0);

  // Destroy cleans up cleanly
  ctrl.destroy();
  assert.ok(btnEvents.length > 0);
});

test('a window that loses focus lets go of the sticks and tells the page', () => {
  const shellEl = makeEl('shell');
  const stickL = makeEl('stickL', { left: 0, top: 0, width: 100, height: 100 });
  const stickR = makeEl('stickR', { left: 200, top: 0, width: 100, height: 100 });
  const win = makeEl('win');
  const doc = { getElementById: (id) => (id === 'shell' ? shellEl : null) };
  const sticks = [];
  const ctrl = PlusShell.create({ document: doc, window: win, shellEl, stickLEl: stickL, stickREl: stickR, onStickChange: (i, v) => sticks.push(i) });
  ctrl.setShell('plus');
  stickL.dispatch('pointerdown', { pointerId: 1, clientX: 50, clientY: 50 });
  stickL.dispatch('pointermove', { pointerId: 1, clientX: 150, clientY: 50 });
  assert.deepStrictEqual(ctrl.poll().axes, [127, 0, 0, 0]);
  const before = sticks.length;
  win.dispatch('blur', {});
  assert.deepStrictEqual(ctrl.poll().axes, [0, 0, 0, 0]);
  assert.ok(sticks.length > before && sticks[sticks.length - 1] === -1, 'onStickChange(-1) after the blur: ' + sticks.join(','));
});

// ---- the sideways layout, the upright wings, the pad caps, the release on rotation ----
const rectOverlap = (a, b) => Math.min(a.x + a.w, b.x + b.w) - Math.max(a.x, b.x) > 0.5 && Math.min(a.y + a.h, b.y + b.h) - Math.max(a.y, b.y) > 0.5;
const ROUND = new Set(['stickL', 'stickR', 'btnA', 'btnB', 'btnX', 'btnY']);
function overlaps(ia, a, ib, b) {   // round controls (their box is a circle) by centres, a round one against a box by its nearest point
  if (!rectOverlap(a, b)) return false;
  const c = (r) => [r.x + r.w / 2, r.y + r.h / 2];
  if (ROUND.has(ia) && ROUND.has(ib)) { const p = c(a), q = c(b); return Math.hypot(p[0] - q[0], p[1] - q[1]) < (a.w + b.w) / 2 - 0.5; }
  if (ROUND.has(ia) || ROUND.has(ib)) {
    const [ci, bx, id] = ROUND.has(ia) ? [a, b, ia] : [b, a, ib]; void id;
    const p = c(ci), nx = Math.max(bx.x, Math.min(p[0], bx.x + bx.w)), ny = Math.max(bx.y, Math.min(p[1], bx.y + bx.h));
    return Math.hypot(nx - p[0], ny - p[1]) < ci.w / 2 - 0.5;
  }
  return true;
}
// what a sideways layout must satisfy: returns a list of problems (empty: fine)
function wideProblems(L, v) {
  const bad = [];
  const ids = Object.keys(L.rects);
  ['stickL', 'stickR', 'dpad', 'btnA', 'btnB', 'btnX', 'btnY', 'btnL1', 'btnL2', 'btnR1', 'btnR2', 'btnL3', 'btnR3', 'btnSelect', 'btnStart', 'infoBtn', 'btnMute'].forEach((id) => { if (!L.rects[id]) bad.push('missing ' + id); });
  ids.forEach((id) => {
    const r = L.rects[id], min = /^btn[ABXY]$/.test(id) ? 44 : /^stick/.test(id) ? 96 : 40;
    if (Math.min(r.w, r.h) < min - 0.01) bad.push(id + ' zone ' + r.w + 'x' + r.h + ' under ' + min);
    if (r.x < 0 || r.y < 0 || r.x + r.w > L.area.w + 0.01 || r.y + r.h > L.area.h + 0.01) bad.push(id + ' outside the safe area');
    if (rectOverlap(r, L.bezel)) bad.push(id + ' over the screen');
  });
  for (let i = 0; i < ids.length; i++) for (let j = i + 1; j < ids.length; j++) if (overlaps(ids[i], L.rects[ids[i]], ids[j], L.rects[ids[j]])) bad.push(ids[i] + ' overlaps ' + ids[j]);
  if (L.fab && !L.rects.btnFx) bad.push('no btnFx');
  if (L.fab) ids.concat('stickR').forEach((id) => { if (rectOverlap(L.rects[id], L.fab)) bad.push(id + ' under the Code button'); if (L.line && rectOverlap(L.rects[id], L.line)) bad.push(id + ' under the line'); });
  if (L.fab && (L.fab.x < 0 || L.fab.y + L.fab.h > L.area.h || rectOverlap(L.fab, L.bezel) || (L.line && (L.line.x < 0 || L.line.y + L.line.h > L.area.h)))) bad.push('the Code button or the line is cut');
  if (L.brand) ids.forEach((id) => { if (rectOverlap(L.rects[id], L.brand)) bad.push(id + ' over the brand'); });
  const d = v.dpr;
  if (Math.floor(L.screen.w * d / 160 + 1e-9) !== L.screen.cells || Math.floor(L.screen.h * d / 144 + 1e-9) !== L.screen.cells) bad.push('screen is not whole device pixels per cell');
  if (L.bezel.y < L.body.y || L.bezel.y + L.bezel.h > L.body.y + L.body.h) bad.push('screen outside the body');
  // the diamond is the upright one: X on top, Y left, A right, B below; L2 and R2 on the outside
  const c = (id) => ({ x: L.rects[id].x + L.rects[id].w / 2, y: L.rects[id].y + L.rects[id].h / 2 });
  if (!(c('btnY').x < c('btnX').x && c('btnX').x < c('btnA').x)) bad.push('Y is not left of A');
  if (!(c('btnX').y < c('btnA').y && c('btnA').y < c('btnB').y)) bad.push('X is not above B');
  if (!(c('btnL2').x < c('btnL1').x && c('btnR1').x < c('btnR2').x)) bad.push('L2 or R2 is not on the outside');
  return bad;
}
const SIDE_VIEWS = [
  { w: 844, h: 390, dpr: 2 }, { w: 844, h: 390, dpr: 3 }, { w: 844, h: 390, dpr: 3, l: 47, r: 47, b: 21 }, { w: 844, h: 390, dpr: 3, l: 47, b: 21 }, { w: 844, h: 390, dpr: 3, r: 47, b: 21 },
  { w: 667, h: 375, dpr: 2 }, { w: 667, h: 375, dpr: 3 }, { w: 812, h: 375, dpr: 3, l: 44, r: 44, b: 21 }, { w: 736, h: 414, dpr: 3 }, { w: 896, h: 414, dpr: 2 }, { w: 915, h: 412, dpr: 2.625 },
  { w: 932, h: 430, dpr: 3, l: 59, r: 59, b: 21 }, { w: 568, h: 320, dpr: 2 }, { w: 640, h: 360, dpr: 3 }, { w: 1024, h: 500, dpr: 1 }
];

test('wideLayout, the classic handheld: picture in the middle, every button beside it, big enough, none over another, the Code button over A, at every size a phone has sideways', () => {
  const hit = (a, b, gap) => a.x < b.x + b.w + gap && b.x < a.x + a.w + gap && a.y < b.y + b.h + gap && b.y < a.y + a.h + gap;
  const IDS = ['dpad', 'btnA', 'btnB', 'btnStart', 'btnSelect', 'btnMute', 'btnFx', 'infoBtn'];
  let n = 0, pictures = {};
  for (let w = 560; w <= 960; w += 4) for (let h = 300; h <= 499; h += 7) for (const dpr of [2, 2.625, 3]) for (const ins of [{}, { l: 32 }, { l: 47, r: 47, b: 21 }, { l: 59, b: 21 }]) {
    if (w < h * 1.5 || (ins.b && w < 740) || (ins.l === 32 && w < 640)) continue;      // the phones with an island are 780 px wide and more
    const L = PlusShell.wideLayout(Object.assign({ w, h, dpr, fab: true, plain: true }, ins)), at = w + 'x' + h + '@' + dpr + ' ' + JSON.stringify(ins);
    assert.ok(L, at + ': there is a layout');
    n++;
    assert.deepStrictEqual(Object.keys(L.rects).sort(), IDS.slice().sort(), at + ': the buttons of the classic handheld and no others');
    const scr = { x: L.bezel.x, y: L.bezel.y, w: L.bezel.w, h: L.bezel.h };
    assert.ok(Math.abs((scr.x + scr.w / 2) - L.area.w / 2) <= 1, at + ': the picture is in the middle');
    if (L.brand) assert.ok(L.brand.y + L.brand.h <= L.body.y + L.body.h && !hit(L.brand, scr, 0), at + ': the name is on the handheld, clear of the picture');
    assert.ok(Math.abs(L.screen.w * dpr - 160 * L.screen.cells) < dpr + 1e-6, at + ': whole device pixels to a cell');
    IDS.forEach((a, i) => {
      const r = L.rects[a];
      assert.ok(r.x >= 0 && r.y >= 0 && r.x + r.w <= L.area.w && r.y + r.h <= L.area.h, at + ': ' + a + ' is inside ' + JSON.stringify(r));
      assert.ok(!hit(r, scr, 4), at + ': ' + a + ' leaves the picture free');
      assert.ok(!hit(r, L.fab, 0) && !(L.line && hit(r, L.line, 4)), at + ': ' + a + ' leaves the Code button and the line of a link\'s game free');
      if (a !== 'btnStart') assert.ok(!(r.x > L.area.w / 2 && r.y > L.rects.btnB.y + L.rects.btnB.h), at + ': nothing but START under A and B: ' + a);
      assert.ok(r.w >= 44 && r.h >= 44, at + ': ' + a + ' is big enough for a thumb');
      IDS.slice(i + 1).forEach((b) => assert.ok(!hit(r, L.rects[b], a === 'btnFx' || b === 'btnFx' || (a === 'btnA' && b === 'btnB') ? 0 : 4), at + ': ' + a + ' and ' + b + ' do not touch'));
    });
    assert.ok(L.fab.y + L.fab.h < L.rects.btnA.y && L.fab.w >= 44 && L.fab.h >= 44, at + ': the Code button is over A');
    assert.ok(L.rects.dpad.w >= 104 && L.rects.btnA.w >= 54, at + ': the D-pad and A are not small');
    assert.ok(L.rects.dpad.x + L.rects.dpad.w < L.area.w / 2 && L.rects.btnB.x > L.area.w / 2, at + ': the D-pad is at the left hand, A and B at the right');
    pictures[w + 'x' + h + '@' + dpr] = L.screen.w;
  }
  assert.ok(n > 3000, 'many sizes: ' + n);
  const size = (w, h, dpr) => PlusShell.wideLayout({ w, h, dpr, fab: true, plain: true }).screen;
  assert.ok(size(844, 390, 3).w >= 320 && size(740, 360, 2).w >= 320 && size(932, 430, 3).w >= 373 && size(568, 320, 2).w >= 240, 'the picture is large: ' + [size(844, 390, 3).w, size(740, 360, 2).w, size(932, 430, 3).w].join(', '));
  [[844, 390, 3], [740, 360, 2], [932, 430, 3]].forEach(([w, h, dpr]) => assert.ok(PlusShell.wideLayout({ w, h, dpr, fab: true, plain: true }).line.w >= 90, w + 'x' + h + ': the line of a linked game has room'));
  assert.strictEqual(PlusShell.wideLayout({ w: 390, h: 844, dpr: 3, plain: true }), null);      // upright: not this layout
  // the control: the same measure finds a button that was moved over the picture
  const bad = PlusShell.wideLayout({ w: 844, h: 390, dpr: 3, fab: true, plain: true }); bad.rects.btnB.x = bad.bezel.x + 10;
  assert.ok(hit(bad.rects.btnB, bad.bezel, 4), 'control: a button over the picture is found');
});
test('wideLayout: not for an upright viewport; whole-device-pixel screen as large as the height allows', () => {
  assert.strictEqual(PlusShell.wideLayout({ w: 390, h: 844, dpr: 3 }), null);
  assert.strictEqual(PlusShell.wideLayout({ w: 500, h: 500, dpr: 2 }), null);
  assert.strictEqual(PlusShell.wideLayout(null), null);
  const a = PlusShell.wideLayout({ w: 844, h: 390, dpr: 2, fab: true });
  assert.deepStrictEqual([a.screen.w, a.screen.h, a.screen.cells], [400, 360, 5]);
  const b3 = PlusShell.wideLayout({ w: 844, h: 390, dpr: 3, fab: true });
  assert.deepStrictEqual([b3.screen.w, b3.screen.h, b3.screen.cells], [374, 336, 7]);
  const c = PlusShell.wideLayout({ w: 667, h: 375, dpr: 2, fab: true });
  assert.ok(c.screen.w >= 320 && c.screen.h >= 288, '667x375 screen ' + c.screen.w + 'x' + c.screen.h);
  const taller = PlusShell.wideLayout({ w: 896, h: 414, dpr: 2, fab: true });
  assert.ok(taller.screen.w > a.screen.w || taller.screen.cells >= a.screen.cells);
});

test('wideLayout: every size has all controls, zones of 44 / 96 / 40 px, no overlap, nothing outside the safe area, the Code button kept free', () => {
  SIDE_VIEWS.forEach((v) => {
    const L = PlusShell.wideLayout({ w: v.w, h: v.h, t: 0, r: v.r || 0, b: v.b || 0, l: v.l || 0, dpr: v.dpr, fab: true });
    assert.ok(L, 'a layout at ' + JSON.stringify(v));
    const bad = wideProblems(L, v);
    assert.deepStrictEqual(bad, [], JSON.stringify(v) + ': ' + bad.join('; '));
    assert.ok(L.area.w === v.w - (v.l || 0) - (v.r || 0) && L.area.h === v.h - (v.b || 0));
  });
  // the same checks catch a wrong layout: two buttons moved onto each other, a stick that is too small, a control under the Code button
  const good = PlusShell.wideLayout({ w: 844, h: 390, dpr: 2, fab: true });
  const clone = () => JSON.parse(JSON.stringify(good));
  const swapped = clone(); [swapped.rects.btnA, swapped.rects.btnY] = [swapped.rects.btnY, swapped.rects.btnA];
  assert.ok(wideProblems(swapped, { dpr: 2 }).includes('Y is not left of A'), 'the check must see A and Y swapped');
  const bad1 = clone(); bad1.rects.btnA.x = bad1.rects.btnB.x; bad1.rects.btnA.y = bad1.rects.btnB.y;
  assert.ok(wideProblems(bad1, { dpr: 2 }).some((m) => /overlaps/.test(m)));
  const bad2 = clone(); bad2.rects.stickL.w = bad2.rects.stickL.h = 80;
  assert.ok(wideProblems(bad2, { dpr: 2 }).some((m) => /under 96/.test(m)));
  const bad3 = clone(); bad3.rects.btnR3.x = good.fab.x; bad3.rects.btnR3.y = good.fab.y;
  assert.ok(wideProblems(bad3, { dpr: 2 }).some((m) => /Code button/.test(m)));
  const bad4 = clone(); bad4.rects.btnL1.x = -4;
  assert.ok(wideProblems(bad4, { dpr: 2 }).some((m) => /outside the safe area/.test(m)));
});

test('wideLayout: the safe area (notch left or right, home indicator) moves the box and shrinks the room, the hands keep their sizes', () => {
  const both = PlusShell.wideLayout({ w: 844, h: 390, l: 47, r: 47, b: 21, dpr: 3, fab: true });
  assert.deepStrictEqual([both.area.w, both.area.h], [750, 369]);
  assert.ok(both.screen.cells >= 6 && both.screen.w >= 320);
  const left = PlusShell.wideLayout({ w: 844, h: 390, l: 47, b: 21, dpr: 3, fab: true });
  assert.strictEqual(left.area.w, 797);
  // a bottom inset takes height: the screen never grows when the room shrinks
  const none = PlusShell.wideLayout({ w: 844, h: 390, dpr: 3, fab: true });
  assert.ok(both.screen.h <= none.screen.h);
});

test('wideLayout: the Code button room is left only when asked for (embed has none)', () => {
  const withFab = PlusShell.wideLayout({ w: 667, h: 375, dpr: 2, fab: true });
  const noFab = PlusShell.wideLayout({ w: 667, h: 375, dpr: 2, fab: false });
  assert.ok(withFab.fab && !noFab.fab);
  assert.ok(noFab.rects.stickR.y >= withFab.rects.stickR.y - 0.01 || noFab.screen.cells >= withFab.screen.cells);
});

test('uprightWing: the Plus well keeps the classic screen\'s whole device pixels at every phone width', () => {
  const classicCells = (sw, d) => Math.floor(Math.round(sw * 0.792) * d / 160 + 1e-9);
  const plusCells = (sw, wing, d) => Math.floor(Math.round((sw - 2 * wing) * 0.88) * d / 160 + 1e-9);
  [[348, 2], [378, 3], [400, 2.625], [308, 2], [414, 3], [460, 2], [560, 1], [365, 1], [492, 2], [348, 3]].forEach(([sw, d]) => {
    const r = PlusShell.uprightWing(sw, d);
    assert.ok(r.wing >= 16 && r.wing <= 46, 'wing ' + r.wing);
    assert.ok(plusCells(sw, r.wing, d) >= classicCells(sw, d), sw + '@' + d + ': plus ' + plusCells(sw, r.wing, d) + ' cells, classic ' + classicCells(sw, d));
    assert.ok(r.cells === classicCells(sw, d));
  });
  // what the stylesheet did before (wings a tenth of the width, 5.5u and 3.8u padding) gave 360x640 a 160x144 screen against the classic 240x216
  assert.ok(Math.floor(Math.round((348 - 2 * 30.6) * 0.814) * 2 / 160) < classicCells(348, 2));
  assert.ok(PlusShell.uprightWing(348, 2).wing >= 30);   // and the wings stay wide enough to tap
  assert.deepStrictEqual(PlusShell.uprightWing(0, 2).ok, false);
});

test('plusPadCaps: the shell adds its sticks and buttons only for a player who can only touch or has used them', () => {
  const C = PlusShell.PLUS_CAPS;
  assert.strictEqual(C, 1 | 2 | 4 | 8 | 16 | 64);
  const caps = (o) => PlusShell.plusPadCaps(o);
  assert.strictEqual(caps({ shell: 'pocket', coarse: true, keySeen: false, used: true }), 0);   // no Plus shell: nothing, whatever was used
  assert.strictEqual(caps({ shell: 'plus', coarse: true, keySeen: false, used: false }), C);    // a phone: touch only
  assert.strictEqual(caps({ shell: 'plus', coarse: false, keySeen: false, used: false }), 0);   // a desktop with CAIRNLIGHT switching the shell on: no stick hints
  assert.strictEqual(caps({ shell: 'plus', coarse: true, keySeen: true, used: false }), 0);     // a tablet once a key was pressed
  assert.strictEqual(caps({ shell: 'plus', coarse: false, keySeen: true, used: false }), 0);
  assert.strictEqual(caps({ shell: 'plus', coarse: false, keySeen: true, used: true }), C);     // really used a stick or an extra button, keys after or not
  assert.strictEqual(caps({ shell: 'plus', coarse: true, keySeen: true, used: true }), C);
  assert.strictEqual(caps({ shell: 'plus', coarse: false, keySeen: false, used: true }), C);
  assert.strictEqual(caps(null), 0);
  assert.strictEqual(caps({}), 0);
});

test('setWide: boxes go onto the elements; a rotation releases what was held; the same layout again does not', () => {
  const shellEl = makeEl('shell');
  const els = Object.create(null);
  const ids = ['btnX', 'btnY', 'btnL1', 'btnR1', 'btnL2', 'btnR2', 'btnL3', 'btnR3', 'btnA', 'btnB', 'btnSelect', 'btnStart', 'dpad', 'infoBtn', 'btnMute'];
  ids.forEach((id) => { els[id] = makeEl(id); shellEl._setChild('#' + id, els[id]); });
  const stickL = makeEl('stickL', { left: 0, top: 0, width: 100, height: 100 }), stickR = makeEl('stickR', { left: 200, top: 0, width: 100, height: 100 });
  stickL._setChild('.stick-well', makeEl('wl', { left: 0, top: 0, width: 100, height: 100 })); stickR._setChild('.stick-well', makeEl('wr', { left: 200, top: 0, width: 100, height: 100 }));
  els.stickL = stickL; els.stickR = stickR; shellEl._setChild('#stickL', stickL); shellEl._setChild('#stickR', stickR);
  const bezel = makeEl('bezel'), well = makeEl('well'), brand = makeEl('brand');
  shellEl._setChild('.bezel', bezel); shellEl._setChild('.well', well); shellEl._setChild('.brand', brand);
  const doc = { getElementById: (id) => (id === 'shell' ? shellEl : els[id] || null) };
  const changes = [];
  const ctrl = PlusShell.create({ document: doc, window: makeEl('win'), shellEl, stickLEl: stickL, stickREl: stickR, initialShell: 'plus', onButtonChange: (b, bit, down) => changes.push([b, bit, down]) });
  const L = PlusShell.wideLayout({ w: 844, h: 390, dpr: 2, fab: true });
  assert.strictEqual(ctrl.setWide(L, { l: 0, t: 0 }), true);
  assert.strictEqual(ctrl.isWide(), true);
  assert.ok(shellEl.classList.contains('pw'));
  assert.strictEqual(els.btnA.style.left, L.rects.btnA.x + 'px');
  assert.strictEqual(els.btnA.style.width, L.rects.btnA.w + 'px');
  assert.strictEqual(well.style.width, L.screen.w + 'px');
  // hold L1 and the left stick, then the same layout again: still held
  els.btnL1.dispatch('pointerdown', { pointerId: 3 });
  stickL.dispatch('pointerdown', { pointerId: 1, clientX: 50, clientY: 50 });
  stickL.dispatch('pointermove', { pointerId: 1, clientX: 150, clientY: 50 });
  ctrl.setWide(PlusShell.wideLayout({ w: 844, h: 390, dpr: 2, fab: true }), { l: 0, t: 0 });
  assert.strictEqual(ctrl.poll().bits, 1 << 10);
  assert.strictEqual(ctrl.poll().axes[0], 127);
  // the phone turns upright: the layout goes, and so does what was held
  assert.strictEqual(ctrl.setWide(null), false);
  assert.deepStrictEqual(ctrl.poll(), { bits: 0, axes: [0, 0, 0, 0] });
  assert.strictEqual(els.btnL1.classList.contains('is-active'), false);
  assert.strictEqual(shellEl.classList.contains('pw'), false);
  assert.ok(!els.btnA.style.left);
  assert.ok(changes.some((c) => c[2] === false));
  // and turning sideways again releases too
  els.btnR2.dispatch('pointerdown', { pointerId: 9 });
  assert.strictEqual(ctrl.poll().bits, 1 << 13);
  ctrl.setWide(L, { l: 0, t: 0 });
  assert.strictEqual(ctrl.poll().bits, 0);
  ctrl.destroy();
});

if (failures) {
  console.log('plus_shell_test: ' + failures + ' FAILED');
  process.exit(1);
}
console.log('plus_shell_test: PASS');
