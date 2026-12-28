#!/usr/bin/env node
// pad_input_test.cjs <REPO>  virtual controller pointer & touch reconciliation tests
// Slices the real virtual pad input block from web/console/app.js and runs it in a vm against a minimal fake DOM
// to guarantee that mobile edge swipes, failed pointer capture, dropped pointerup/pointercancel events, and
// multi-touch lifts can never leave D-pad directions (especially LEFT / DOWN) or buttons stuck down.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const WEB = path.join(REPO, 'web', 'console');
const APP = fs.readFileSync(path.join(WEB, 'app.js'), 'utf8');
const CSS = fs.readFileSync(path.join(WEB, 'console.css'), 'utf8');
const BEGIN = '// ---- virtual pad input: begin ----';
const END = '// ---- virtual pad input: end ----';

let checks = 0;
let failures = 0;
function check(cond, msg) {
  checks++;
  if (!cond) {
    failures++;
    console.log('FAIL: ' + msg);
  }
}

function loadMakePadInput() {
  const a = APP.indexOf(BEGIN);
  const b = APP.indexOf(END);
  if (a < 0 || b < a || APP.indexOf(BEGIN, a + 1) >= 0 || APP.indexOf(END, b + 1) >= 0) {
    throw new Error('app.js lacks exactly one pair of virtual pad input marker lines');
  }
  const f = APP.indexOf('  function foldDirs('), g = APP.indexOf('  function makeStickInput(');   // the folding of a stick, which the D-pad shares
  if (f < 0 || g < f) throw new Error('app.js lacks foldDirs before makeStickInput');
  const src = APP.slice(f, APP.indexOf('\n  }\n', f) + 5) + APP.slice(a, b + END.length) + '\n({ makePadInput, foldDirs });\n';
  const ctx = vm.createContext({ Map });
  return vm.runInContext(src, ctx, { filename: 'app.js (virtual pad input)' });
}

function makeTarget(opts) {
  const listeners = new Map();
  const children = new Set();
  const el = {
    id: (opts && opts.id) || '',
    dataset: (opts && opts.dataset) || {},
    rect: (opts && opts.rect) || { left: 0, top: 0, width: 100, height: 100 },
    captureFails: !!(opts && opts.captureFails),
    captured: new Set(),
    focused: 0,
    addEventListener(type, fn, o) {
      const cap = !!(o && (o === true || o.capture));
      const list = listeners.get(type) || [];
      list.push({ fn, cap });
      listeners.set(type, list);
    },
    dispatch(type, ev) {
      const e = Object.assign({
        preventDefault() { this.defaultPrevented = true; },
        defaultPrevented: false,
        cancelable: true
      }, ev || {});
      const list = listeners.get(type) || [];
      for (const entry of list) entry.fn(e);
      return e;
    },
    getBoundingClientRect() { return this.rect; },
    setPointerCapture(id) {
      if (this.captureFails) throw new Error('InvalidStateError');
      this.captured.add(id);
    },
    focus() { this.focused++; },
    addChild(child) { children.add(child); return child; },
    contains(node) { return node === el || children.has(node); }
  };
  return el;
}

function createHarness(opts) {
  const { makePadInput, foldDirs } = loadMakePadInput();
  const win = makeTarget({ id: 'window' });
  const shell = makeTarget({ id: 'shell' });
  const dpad = makeTarget({
    id: 'dpad',
    rect: { left: 10, top: 400, width: 100, height: 100 },
    captureFails: !!(opts && opts.captureFails)
  });
  const armL = dpad.addChild({ id: 'arm-l' });
  const armD = dpad.addChild({ id: 'arm-d' });
  const btnA = makeTarget({ id: 'btnA', dataset: { bit: '4' } });
  const btnB = makeTarget({ id: 'btnB', dataset: { bit: '5' } });
  const doc = { activeElement: null };
  let latched = 0;
  let updates = 0;
  const pad = makePadInput({
    win, doc, shell, dpad, padBtns: [btnA, btnB], fold: foldDirs,
    onLatch(bits) { latched |= bits; },
    onUpdate() { updates++; }
  });
  return {
    win, doc, shell, dpad, armL, armD, btnA, btnB, pad,
    getLatched() { return latched; },
    clearLatched() { latched = 0; },
    getUpdates() { return updates; }
  };
}

// D-pad rect is left=10..110 (center 60), top=400..500 (center 450)
const PT_LEFT = { clientX: 20, clientY: 450 };
const PT_RIGHT = { clientX: 100, clientY: 450 };
const PT_UP = { clientX: 60, clientY: 410 };
const PT_DOWN = { clientX: 60, clientY: 490 };
const PT_LEFT_DOWN = { clientX: 15, clientY: 495 };
const PT_CENTER = { clientX: 60, clientY: 450 };

// 1. Normal touch directions and face button press/release
{
  const h = createHarness();
  h.dpad.dispatch('pointerdown', Object.assign({ pointerId: 1, pointerType: 'touch' }, PT_LEFT));
  check(h.pad.ptrBits() === 1, 'dpad LEFT sets bit 0');
  check(h.getLatched() === 1, 'dpad LEFT latches bit 0');

  h.win.dispatch('pointermove', Object.assign({ pointerId: 1, pointerType: 'touch' }, PT_LEFT_DOWN));
  check(h.pad.ptrBits() === (1 | 8), 'dpad roll to LEFT+DOWN sets bits 0 and 3');
  check(h.getLatched() === (1 | 8), 'dpad roll latches newly entered DOWN bit');

  h.win.dispatch('pointermove', Object.assign({ pointerId: 1, pointerType: 'touch' }, PT_CENTER));
  check(h.pad.ptrBits() === 0, 'dpad center deadzone clears direction bits');

  h.btnA.dispatch('pointerdown', { pointerId: 2, pointerType: 'touch' });
  check(h.pad.ptrBits() === 16, 'button A sets bit 4');

  h.dpad.dispatch('pointerup', { pointerId: 1, pointerType: 'touch' });
  h.btnA.dispatch('pointerup', { pointerId: 2, pointerType: 'touch' });
  check(h.pad.ptrBits() === 0 && h.pad.size() === 0, 'normal pointerup clears all pointers');
}

// 1b. A finger a little beside the arm means the arm; a diagonal needs a finger well between two arms, and then does not flicker
{
  const h = createHarness();
  const at = (dx, dy) => ({ pointerId: 1, pointerType: 'touch', buttons: 1, clientX: 60 + dx * 50, clientY: 450 + dy * 50 });
  h.dpad.dispatch('pointerdown', at(0.32, -0.62));
  check(h.pad.ptrBits() === 4, 'a finger on the UP arm, a little to the right, is UP alone (' + h.pad.ptrBits() + ')');
  check(h.getLatched() === 4, 'and latches UP alone');
  h.win.dispatch('pointermove', at(0.36, -0.62));
  check(h.pad.ptrBits() === 4, 'a small slide of the finger is still UP alone');
  h.win.dispatch('pointermove', at(0.45, -0.6));
  check(h.pad.ptrBits() === (4 | 2), 'between the two arms it is UP and RIGHT');
  h.clearLatched();
  for (const dx of [0.36, 0.33, 0.37, 0.31]) h.win.dispatch('pointermove', at(dx, -0.62));
  check(h.pad.ptrBits() === (4 | 2) && h.getLatched() === 0, 'a finger that trembles at the edge of the diagonal does not press again');
  h.win.dispatch('pointermove', at(0.21, -0.62));
  check(h.pad.ptrBits() === 4, 'and back on the arm it is UP alone');
}

// 2. Failed setPointerCapture + thumb dragged off left/bottom edge and released on window
{
  const h = createHarness({ captureFails: true });
  h.dpad.dispatch('pointerdown', Object.assign({ pointerId: 10, pointerType: 'touch' }, PT_LEFT));
  check(h.pad.ptrBits() === 1, 'capture-fail: LEFT still registers');
  // Thumb drags outside left+bottom edge of dpad
  h.win.dispatch('pointermove', { pointerId: 10, pointerType: 'touch', clientX: 0, clientY: 540 });
  check(h.pad.ptrBits() === (1 | 8), 'capture-fail: window pointermove still tracks LEFT+DOWN');
  // Finger lifts outside dpad -> pointerup only fires on window, never on dpad
  h.win.dispatch('pointerup', { pointerId: 10, pointerType: 'touch' });
  check(h.pad.ptrBits() === 0 && h.pad.size() === 0, 'capture-fail: window pointerup releases LEFT+DOWN');
}

// 3. Mobile Safari/Chrome dropped pointerup & pointercancel on left/bottom edge swipe
{
  const h = createHarness();
  h.dpad.dispatch('pointerdown', Object.assign({ pointerId: 21, pointerType: 'touch' }, PT_LEFT_DOWN));
  check(h.pad.ptrBits() === (1 | 8), 'edge-swipe: LEFT+DOWN active');
  // OS edge gesture swallows pointerup/pointercancel and only emits touchcancel (empty touches)
  h.win.dispatch('touchcancel', { touches: [] });
  check(h.pad.ptrBits() === 0 && h.pad.size() === 0, 'edge-swipe: touchcancel with empty touches clears stuck LEFT+DOWN');

  // Same for touchend with empty touches when pointerup is dropped
  h.dpad.dispatch('pointerdown', Object.assign({ pointerId: 22, pointerType: 'touch' }, PT_DOWN));
  check(h.pad.ptrBits() === 8, 'dropped-pointerup: DOWN active');
  h.win.dispatch('touchend', { touches: [] });
  check(h.pad.ptrBits() === 0 && h.pad.size() === 0, 'dropped-pointerup: touchend with empty touches clears stuck DOWN');
}

// 4. Multi-touch: left thumb on D-pad (child .arm-l) drops pointerup while right thumb keeps holding A
{
  const h = createHarness();
  h.dpad.dispatch('pointerdown', Object.assign({ pointerId: 31, pointerType: 'touch' }, PT_LEFT));
  h.win.dispatch('touchstart', { touches: [{ target: h.armL }] });
  h.btnA.dispatch('pointerdown', { pointerId: 32, pointerType: 'touch' });
  h.win.dispatch('touchstart', { touches: [{ target: h.armL }, { target: h.btnA }] });
  check(h.pad.ptrBits() === (1 | 16), 'multi-touch: LEFT + A both held');

  // Left thumb lifts from D-pad, browser drops pointerup for id=31, only touchend fires with A still down
  h.win.dispatch('touchend', { touches: [{ target: h.btnA }] });
  check(h.pad.ptrBits() === 16, 'multi-touch: LEFT released via touchend reconciliation while A stays held');
  check(h.pad.size() === 1, 'multi-touch: only A pointer remains tracked');

  // Right thumb lifts
  h.win.dispatch('touchend', { touches: [] });
  check(h.pad.ptrBits() === 0 && h.pad.size() === 0, 'multi-touch: lifting A clears remaining touch');
}

// 5. Complete OS swallow (no up/cancel at all) recovered on next touchstart anywhere
{
  const h = createHarness();
  // Ghost LEFT+DOWN left behind with zero up/cancel events
  h.dpad.dispatch('pointerdown', Object.assign({ pointerId: 41, pointerType: 'touch' }, PT_LEFT_DOWN));
  check(h.pad.ptrBits() === (1 | 8), 'ghost: LEFT+DOWN active');

  // Player taps D-pad UP with a new pointerId -> touchstart has only 1 live finger on dpad
  h.dpad.dispatch('pointerdown', Object.assign({ pointerId: 42, pointerType: 'touch' }, PT_UP));
  h.win.dispatch('touchstart', { touches: [{ target: h.dpad }] });
  check(h.pad.ptrBits() === 4, 'ghost: next dpad touchstart evicts stale LEFT+DOWN ghost and keeps live UP');
  check(h.pad.size() === 1, 'ghost: only 1 live pointer remains on dpad');

  // Suppose id=42 also gets swallowed, then player taps button B -> ghost on dpad evicted too
  h.btnB.dispatch('pointerdown', { pointerId: 43, pointerType: 'touch' });
  h.win.dispatch('touchstart', { touches: [{ target: h.btnB }] });
  check(h.pad.ptrBits() === 32 && h.pad.size() === 1, 'ghost: touchstart on B evicts stale dpad ghost');
}

// 6. Desktop mouse release outside browser window (buttons === 0 on re-entry) + no false release on touch
{
  const h = createHarness();
  h.dpad.dispatch('pointerdown', Object.assign({ pointerId: 51, pointerType: 'mouse' }, PT_RIGHT));
  check(h.pad.ptrBits() === 2, 'mouse: RIGHT active');
  // Synthetic move without buttons property does not falsely drop
  h.win.dispatch('pointermove', Object.assign({ pointerId: 51, pointerType: 'mouse' }, PT_DOWN));
  check(h.pad.ptrBits() === 8, 'mouse: move without buttons field keeps tracking');
  // Re-entering window with mouse button already released (buttons === 0) clears it
  h.win.dispatch('pointermove', Object.assign({ pointerId: 51, pointerType: 'mouse', buttons: 0 }, PT_DOWN));
  check(h.pad.ptrBits() === 0 && h.pad.size() === 0, 'mouse: pointermove with buttons===0 releases stuck mouse drag');

  // Touch move with buttons === 0 must NOT drop an active touch pointer
  h.dpad.dispatch('pointerdown', Object.assign({ pointerId: 52, pointerType: 'touch' }, PT_LEFT));
  h.win.dispatch('pointermove', Object.assign({ pointerId: 52, pointerType: 'touch', buttons: 0 }, PT_LEFT));
  check(h.pad.ptrBits() === 1, 'touch: pointermove with buttons===0 does not falsely drop touch');
  // Touch reconciliation does not clear an active mouse pointer
  h.btnA.dispatch('pointerdown', { pointerId: 53, pointerType: 'mouse' });
  h.win.dispatch('touchend', { touches: [] });
  check(h.pad.ptrBits() === 16 && h.pad.size() === 1, 'touchend clears touch pointer but preserves mouse pointer');
}

// 7. Zero-size rect guard & clear() & touchstart/touchmove preventDefault
{
  const h = createHarness();
  h.dpad.rect = { left: 0, top: 0, width: 0, height: 0 };
  h.dpad.dispatch('pointerdown', { pointerId: 61, pointerType: 'touch', clientX: 0, clientY: 0 });
  check(h.pad.ptrBits() === 0, 'zero-size rect safely produces 0 bits');
  const ts = h.dpad.dispatch('touchstart', { cancelable: true });
  const tm = h.dpad.dispatch('touchmove', { cancelable: true });
  check(ts.defaultPrevented && tm.defaultPrevented, 'dpad cancels touchstart and touchmove to stop mobile gestures');
  h.pad.clear();
  check(h.pad.size() === 0, 'clear() empties all tracked pointers');
}

// 8. Static wiring & CSS hygiene checks
{
  check(APP.indexOf("window.addEventListener('blur', clearAllInput)") >= 0, 'app.js clears input on window blur');
  check(APP.indexOf("window.addEventListener('pagehide', clearAllInput)") >= 0, 'app.js clears input on window pagehide');
  check(APP.indexOf("document.addEventListener('visibilitychange', function () { if (document.hidden) clearAllInput(); })") >= 0,
    'app.js clears input on document hidden');
  check(/\.controls\s*\{[^}]*touch-action:\s*none;/.test(CSS), 'console.css sets touch-action: none on .controls');
  check(/\.dpad \.hub\s*\{[^}]*pointer-events:\s*none;/.test(CSS), 'console.css sets pointer-events: none on .dpad .hub');
  check(/\.dpad \.arm\s*\{[^}]*pointer-events:\s*none;/.test(CSS), 'console.css sets pointer-events: none on .dpad .arm');
  check(/\.abtn span\s*\{[^}]*pointer-events:\s*none;/.test(CSS), 'console.css sets pointer-events: none on .abtn span');
  check(/\.pill i\s*\{[^}]*pointer-events:\s*none;/.test(CSS), 'console.css sets pointer-events: none on .pill i');
}

console.log('checks: ' + checks + ', failures: ' + failures);
if (failures > 0) process.exit(1);
console.log('pad_input_test: PASS');
