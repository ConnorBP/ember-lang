#!/usr/bin/env node
// web_pad_caps_test.cjs <REPO>  what the web page tells a cart through pad_caps() (bits 0..9), in app.js's webPadCaps: standard pads only,
// a keyboard, a mouse or a touch screen by the page's media queries and by input seen at work, and a pad that comes and goes.
'use strict';
const fs = require('fs'), path = require('path'), vm = require('vm');
const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const APP = fs.readFileSync(path.join(REPO, 'web', 'console', 'app.js'), 'utf8');
let checks = 0, failures = 0;
function check(c, m) { checks++; if (!c) { failures++; console.log('FAIL: ' + m); } }
const PlusShell = require(path.join(REPO, 'web', 'console', 'plus_shell.js'));
const a = APP.indexOf('  const seenIn = {'), b = APP.indexOf('  // ---- save files and persistent storage');
if (a < 0 || b < a) throw new Error('app.js: webPadCaps block not found');
const code = APP.slice(a, b);
function world(o) {
  const listeners = {};
  const win = { matchMedia: o.noMq ? undefined : function (q) { return { matches: !!(o.mq && o.mq[q]) }; } };
  const nav = { maxTouchPoints: o.touch || 0, getGamepads: function () { return o.pads || []; } };
  const doc = { addEventListener: function (t, f) { (listeners[t] = listeners[t] || []).push(f); } };
  const ctx = vm.createContext({ window: win, navigator: nav, document: doc, EP: { PlusShell: PlusShell }, activeShell: o.shell || 'pocket' });
  const caps = vm.runInContext(code + '\nwebPadCaps', ctx);
  return { caps: caps, fire: function (t, e) { (listeners[t] || []).forEach(function (f) { f(e); }); } };
}
function pad(nb, na, mapping) {
  const buttons = []; for (let i = 0; i < nb; i++) buttons.push({ pressed: false, value: 0 });
  return { connected: true, mapping: mapping === undefined ? 'standard' : mapping, buttons: buttons, axes: new Array(na).fill(0) };
}
const FINE = { '(any-pointer: fine)': 1, '(pointer: fine)': 1 }, COARSE = { '(pointer: coarse)': 1, '(any-pointer: coarse)': 1 };
let w = world({ mq: FINE });                                   // a desktop, no pad
check(w.caps() === 128 + 256, 'desktop without a pad: keyboard and mouse, got ' + w.caps());
w = world({ mq: COARSE, touch: 5 });                           // a phone
check(w.caps() === 512, 'phone: touch only, got ' + w.caps());
w.fire('keydown', { isTrusted: true, target: { tagName: 'TEXTAREA' } });
check(w.caps() === 512, 'phone: a key typed into the editor is not a keyboard at the game, got ' + w.caps());
w.fire('keydown', { isTrusted: true, keyCode: 229, target: { tagName: 'BODY' } });
check(w.caps() === 512, 'phone: a soft keyboard key (229) is not a keyboard, got ' + w.caps());
w.fire('keydown', { isTrusted: true, keyCode: 87, target: { tagName: 'BODY' } });
check(w.caps() === 512 + 128, 'phone after a key: touch and keyboard, got ' + w.caps());
w.fire('pointerdown', { pointerType: 'mouse' });
check(w.caps() === 512 + 128 + 256, 'phone after a mouse click: and mouse, got ' + w.caps());
w = world({ mq: Object.assign({ '(any-pointer: fine)': 1 }, COARSE), touch: 5 });   // a tablet with a mouse
check(w.caps() === 512, 'tablet whose main pointer is coarse and any-pointer fine (a pen, a mouse not yet used): touch only, got ' + w.caps());
w.fire('pointermove', { pointerType: 'mouse' });
check(w.caps() === 512 + 256, 'tablet after the mouse moved: touch and mouse, got ' + w.caps());
w = world({ mq: Object.assign({ '(any-pointer: fine)': 1 }, COARSE), touch: 5 });
w.fire('pointerdown', { pointerType: 'pen' });
check(w.caps() === 512, 'a pen is no mouse, got ' + w.caps());
w = world({ mq: FINE, touch: 5 });                           // a touch laptop: fine main pointer
check(w.caps() === 128 + 256 + 512, 'laptop with a touch screen: keyboard, mouse and touch, got ' + w.caps());
w = world({ noMq: true });                                     // no media queries: a desktop
check(w.caps() === 128 + 256, 'no matchMedia: keyboard and mouse, got ' + w.caps());
// the Plus shell's own sticks and buttons (plus_shell.js plusPadCaps) are added only for a player who can only touch, or who has used them
const PLUS = 1 | 2 | 4 | 8 | 16 | 64;
w = world({ mq: COARSE, touch: 5, shell: 'plus' });
check(w.caps() === 512 + PLUS, 'phone in the Plus shell: touch and the shell\'s sticks and buttons, got ' + w.caps());
w.fire('keydown', { isTrusted: true, keyCode: 87, target: { tagName: 'BODY' } });
check(w.caps() === 512 + 128 + (w.caps() & 127) && (w.caps() & 127) === 0, 'phone in the Plus shell after a key: the shell adds nothing, got ' + w.caps());
w = world({ mq: FINE, shell: 'plus' });
check(w.caps() === 128 + 256, 'desktop with the Plus shell on (a cart can switch it on): keyboard and mouse, no sticks, got ' + w.caps());
w = world({ mq: Object.assign({ '(any-pointer: fine)': 1 }, COARSE), touch: 5, shell: 'plus' });
check(w.caps() === 512 + PLUS, 'tablet with a pen in the Plus shell: touch and the shell, no mouse bit, got ' + w.caps());
// a pad that comes and goes
const pads = [];
w = world({ mq: FINE, pads: pads });
check(w.caps() === 384, 'no pad yet');
pads[0] = pad(17, 4);
check(w.caps() === 384 + 1 + 2 + 4 + 24 + 32 + 64, 'standard pad: every stick, button group and click, got ' + w.caps());
pads[0] = pad(17, 2);
check((w.caps() & 3) === 1, 'a pad with two axes: left stick only');
pads[0] = pad(17, 4, ''); 
check((w.caps() & 127) === 0, 'a pad without the standard mapping is not counted (the sticks are not read from it)');
pads[0] = Object.assign(pad(17, 4), { connected: false });
check((w.caps() & 127) === 0, 'a disconnected pad is not counted');
pads[0] = pad(6, 4);
check((w.caps() & 127) === (1 | 2 | 4), 'a small pad: sticks and X Y only, got ' + (w.caps() & 127));
pads.length = 0; pads[1] = pad(17, 4);
check((w.caps() & 127) === 127, 'a pad in the second slot');
pads.length = 0;
check((w.caps() & 127) === 0, 'unplugged again');
check(/_ec_set_pad_caps\(webPadCaps\(\)\);\s*\/\/ the cart's start-up[\s\S]{0,300}?_ec_load\(/.test(APP), 'caps are told to the core before ec_load');
console.log(failures ? 'FAIL web_pad_caps_test: ' + failures + ' of ' + checks : 'PASS web_pad_caps_test: ' + checks + ' checks');
process.exit(failures ? 1 : 0);
