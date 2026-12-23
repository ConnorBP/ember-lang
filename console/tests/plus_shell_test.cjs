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
      getPropertyValue: (k) => props[k] || ''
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

  // Destroy cleans up cleanly
  ctrl.destroy();
  assert.ok(btnEvents.length > 0);
});

if (failures) {
  console.log('plus_shell_test: ' + failures + ' FAILED');
  process.exit(1);
}
console.log('plus_shell_test: PASS');
