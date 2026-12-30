'use strict';
const assert = require('assert');
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const src = fs.readFileSync(path.join(__dirname, '..', '..', 'web', 'console', 'app.js'), 'utf8');
const m = src.match(/\/\/ ---- log hold: begin ----([\s\S]*?)\/\/ ---- log hold: end ----/);
assert(m, 'log hold block not found in web/console/app.js');
const sandbox = {};
vm.runInNewContext(m[1], sandbox);
const makeLogHold = sandbox.makeLogHold;
assert.strictEqual(typeof makeLogHold, 'function');

function mkTarget() {
  const listeners = {};
  return {
    addEventListener(ev, fn) { (listeners[ev] = listeners[ev] || []).push(fn); },
    fire(ev, e) { for (const fn of (listeners[ev] || [])) fn(e || {}); }
  };
}

function mkList(rowH) {
  const ul = mkTarget();
  ul.children = [];
  ul.scrollTop = 0;
  ul.clientHeight = 100;
  Object.defineProperty(ul, 'scrollHeight', { get: () => ul.children.length * rowH });
  Object.defineProperty(ul, 'firstChild', { get: () => ul.children[0] || null });
  ul.querySelector = (sel) => (sel === 'button.link' ? ul.children.find((c) => c.hasLink) || null : null);
  ul.removeChild = (node) => {
    const idx = ul.children.indexOf(node);
    if (idx >= 0) ul.children.splice(idx, 1);
  };
  ul.pushRow = (hasLink) => {
    ul.children.push({ offsetHeight: rowH, hasLink: !!hasLink });
  };
  return ul;
}

const linkEl = { closest: (sel) => (sel === 'button.link' ? linkEl : null) };
const textEl = { closest: () => null };

// 1. Auto-scroll and trim to 200 when not held
{
  const ul = mkList(20);
  const win = mkTarget();
  const h = makeLogHold(ul, null, win, 200, 600);
  for (let i = 0; i < 250; i++) {
    const was = h.atBottom();
    ul.pushRow(false);
    const stick = h.trim(was);
    if (stick) ul.scrollTop = ul.scrollHeight;
  }
  assert.strictEqual(ul.children.length, 200);
  assert.strictEqual(h.held(), false);
  assert.strictEqual(ul.scrollTop, 4000);
}

// 2. While holding pointer on a link, stick is suppressed and eviction is deferred
{
  const ul = mkList(20);
  const win = mkTarget();
  const h = makeLogHold(ul, null, win, 200, 600);
  for (let i = 0; i < 199; i++) ul.pushRow(false);
  ul.pushRow(true);
  ul.scrollTop = ul.scrollHeight - ul.clientHeight;
  const savedTop = ul.scrollTop;
  ul.fire('pointerdown', { target: linkEl });
  assert.strictEqual(h.held(), true);
  for (let i = 0; i < 50; i++) {
    const was = h.atBottom();
    ul.pushRow(false);
    const stick = h.trim(was);
    assert.strictEqual(stick, false);
  }
  assert.strictEqual(ul.children.length, 250);
  assert.strictEqual(ul.scrollTop, savedTop);
  // Release trims back down to 200 while keeping scrollTop shifted cleanly
  win.fire('pointerup');
  assert.strictEqual(h.held(), false);
  assert.strictEqual(ul.children.length, 200);
  assert.strictEqual(ul.scrollTop, savedTop - 50 * 20);
}

// 3. Hard cap during a long hold adjusts scrollTop by dropped row heights
{
  const ul = mkList(20);
  const win = mkTarget();
  const h = makeLogHold(ul, null, win, 200, 220);
  for (let i = 0; i < 200; i++) ul.pushRow(true);
  ul.scrollTop = 3000;
  ul.fire('pointerover', { target: linkEl });
  for (let i = 0; i < 30; i++) {
    ul.pushRow(false);
    assert.strictEqual(h.trim(true), false);
  }
  assert.strictEqual(ul.children.length, 220);
  assert.strictEqual(ul.scrollTop, 3000 - 10 * 20);
  ul.fire('pointerout', { target: linkEl, relatedTarget: textEl });
  assert.strictEqual(ul.children.length, 200);
  assert.strictEqual(ul.scrollTop, 3000 - 30 * 20);
}

// 4. Focus on a link holds and moving focus to another link stays held
{
  const ul = mkList(20);
  const win = mkTarget();
  const h = makeLogHold(ul, null, win, 200, 600);
  ul.fire('focusin', { target: linkEl });
  assert.strictEqual(h.held(), true);
  ul.fire('focusout', { target: linkEl, relatedTarget: linkEl });
  assert.strictEqual(h.held(), true);
  ul.fire('focusout', { target: linkEl, relatedTarget: textEl });
  assert.strictEqual(h.held(), false);
}

console.log('log_hold_test: PASS');
