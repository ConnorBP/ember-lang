#!/usr/bin/env node
// stick_input_test.cjs <REPO>  the web stick input block (plan_CONSOLE_STICKS 9.3): the deadzone vectors, a fake gamepad,
// the key sticks, pointer-lock mouse look and the static checks that the frame loop and stepTicks use _ec_tick_ex.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const APP = fs.readFileSync(path.join(REPO, 'web', 'console', 'app.js'), 'utf8');
const BEGIN = '// ---- stick input: begin ----';
const END = '// ---- stick input: end ----';
let checks = 0, failures = 0;
function check(cond, msg) { checks++; if (!cond) { failures++; console.log('FAIL: ' + msg); } }

const a = APP.indexOf(BEGIN), b = APP.indexOf(END);
if (a < 0 || b < a || APP.indexOf(BEGIN, a + 1) >= 0 || APP.indexOf(END, b + 1) >= 0) throw new Error('app.js lacks exactly one pair of stick input marker lines');
const ctx = vm.createContext({ Math, Object, Array });
const api = vm.runInContext(APP.slice(a, b + END.length) + '\n({ makeStickInput, stickAxisValue, foldDirs, STICK_DEADZONE, STICK_FOLD, STICK_FOLD_OFF, STICK_FOLD_V, STICK_FOLD_OFF_V, MOUSE_LOOK_GAIN });', ctx, { filename: 'app.js (stick input)' });

// every row of the shared vectors
const vec = JSON.parse(fs.readFileSync(path.join(REPO, 'console', 'tests', 'stick_vectors.json'), 'utf8'));
check(vec.rows.length >= 40, 'stick_vectors.json has the rows');
vec.rows.forEach(function (r) {
  const got = api.stickAxisValue(r.r, r.dz);
  check(got === r.v, 'axis_value(' + r.r + ', ' + r.dz + ') = ' + got + ', want ' + r.v);
});
check(api.STICK_DEADZONE === 4096, 'the web deadzone is the native default 4096');
// the left stick as the four directions: the same rows and pushes as the native pad map
check(vec.fold.length >= 40 && vec.fold_paths.length >= 5, 'stick_vectors.json has the fold rows and paths');
vec.fold.forEach(function (r) {
  const got = api.foldDirs(r.x, r.y, r.was, api.STICK_FOLD, api.STICK_FOLD_OFF);
  check(got === r.bits, 'fold(' + r.x + ', ' + r.y + ', was ' + r.was + ') = ' + got + ', want ' + r.bits);
});
function presses(bits) { const n = [0, 0, 0, 0]; let p = 0; bits.forEach(function (b) { for (let d = 0; d < 4; d++) if (b >> d & 1 && !(p >> d & 1)) n[d]++; p = b; }); return n; }
const perAxis = function (x, y) { return (x < -12000 ? 1 : 0) | (x > 12000 ? 2 : 0) | (y < -12000 ? 4 : 0) | (y > 12000 ? 8 : 0); };   // the rule before: each axis for itself
const before = {};
vec.fold_paths.forEach(function (p) {
  const one = pad(), si = make({ pads: [one] }).si;
  const got = p.xy.map(function (q) { one.axes = [q[0] / 32767, q[1] / 32767, 0, 0]; return si.poll().bits & 15; });
  check(JSON.stringify(got) === JSON.stringify(p.bits), 'the stick "' + p.name + '": the directions tick by tick');
  check(JSON.stringify(presses(got)) === JSON.stringify(p.presses), 'the stick "' + p.name + '": the presses ' + presses(got));
  before[p.name] = presses(p.xy.map(function (q) { return perAxis(q[0], q[1]); }));
});
// controls: each axis for itself, without a memory, makes two steps of an askew push and several of a slow one
check(before['up, 25 degrees to the right'].join() === '0,1,1,0', 'control: by the rule before, a push 25 degrees askew is two directions (' + before['up, 25 degrees to the right'] + ')');
check(before['up, slowly, 3 % of noise at the edge'][2] > 1, 'control: by the rule before, a slow push presses UP more than once (' + before['up, slowly, 3 % of noise at the edge'] + ')');
check(api.STICK_FOLD_V === 35 && api.STICK_FOLD_OFF_V === 21, 'the two edges as stick values, for the stick on the glass');
check(/plusDirs = ps\.axes \? foldDirs\(ps\.axes\[0\] \| 0, ps\.axes\[1\] \| 0, plusDirs, STICK_FOLD_V, STICK_FOLD_OFF_V\) : 0;\s*sf\.bits \|= plusDirs;/.test(APP), 'the Plus shell\'s left stick gives the directions too');

function pad(over) {
  const buttons = [];
  for (let i = 0; i < 17; i++) buttons.push({ pressed: false, value: 0 });
  return Object.assign({ connected: true, mapping: 'standard', id: 'fake pad', buttons: buttons, axes: [0, 0, 0, 0] }, over || {});
}
function make(opts) {
  opts = opts || {};
  const logs = [];
  const st = { pads: opts.pads || [], held: new Set(opts.held || []), latched: opts.latched || [], locked: !!opts.locked };
  const env = {
    getGamepads: function () { return st.pads; },
    keysHeld: function () { return st.held; },
    takeLatchedKeys: function () { const l = st.latched; st.latched = []; return l; },
    pointerLocked: function () { return st.locked; },
    log: function (m) { logs.push(m); }
  };
  return { si: api.makeStickInput(env), st: st, logs: logs };
}

// standard pad: axes [0.5, -1, 0.2, 0.9] give the vector values; axis 0 at 0.5 sets RIGHT
{
  const m = make({ pads: [pad({ axes: [0.5, -1, 0.2, 0.9] })] });
  const f = m.si.poll();
  const want = [0.5, -1, 0.2, 0.9].map(function (x) { return api.stickAxisValue(Math.round(x * 32767), 4096); });
  check(JSON.stringify(f.axes) === JSON.stringify(want), 'standard pad axes ' + JSON.stringify(f.axes) + ' = ' + JSON.stringify(want));
  check(f.axes[1] === -127, 'axis -1 gives -127');
  check((f.bits & 15) === 4, 'UP with half as much RIGHT is UP alone');
  const h = make({ pads: [pad({ axes: [0.5, 0, 0, 0] })] }).si.poll();
  check((h.bits & 15) === 2, 'axis 0 at 0.5 sets the RIGHT bit');
  check((f.bits & 8) === 0, 'the right stick never folds (rx 0.2, ry 0.9 set no DOWN)');
}
// the right stick never folds
{
  const f = make({ pads: [pad({ axes: [0, 0, -1, 1] })] }).si.poll();
  check(f.axes[2] === -127 && f.axes[3] === 127 && (f.bits & 15) === 0, 'right stick full travel: rx -127, ry 127, no D-pad bits');
}
// buttons 0..9, 12..15
{
  const p = pad();
  [2, 3, 4, 5].forEach(function (i) { p.buttons[i].pressed = true; });
  const f = make({ pads: [p] }).si.poll();
  check((f.bits & 0xF00) === (256 | 512 | 1024 | 2048), 'standard pad buttons 2..5 give bits 8..11');
  const p2 = pad();
  p2.buttons[0].pressed = true; p2.buttons[1].pressed = true; p2.buttons[8].pressed = true; p2.buttons[9].pressed = true;
  p2.buttons[12].pressed = true; p2.buttons[13].pressed = true; p2.buttons[14].pressed = true; p2.buttons[15].pressed = true;
  check(make({ pads: [p2] }).si.poll().bits === (16 | 32 | 128 | 64 | 4 | 8 | 1 | 2 | (1 << 14) | (1 << 15) | (1 << 16) | (1 << 17)), 'A B SELECT START and the D-pad buttons (the D-pad is also bits 14..17)');
  // the stick clicks (standard buttons 10 and 11) are bits 18 and 19, and the stick folds into 0..3 but never into 14..17
  const pc = pad(); pc.buttons[10].pressed = true;
  check(make({ pads: [pc] }).si.poll().bits === (1 << 18), 'the left stick click is bit 18');
  const pr = pad(); pr.buttons[11].pressed = true;
  check(make({ pads: [pr] }).si.poll().bits === (1 << 19), 'the right stick click is bit 19');
  const pf = make({ pads: [pad({ axes: [-1, 0, 0, 0] })] }).si.poll();
  check((pf.bits & 1) === 1 && (pf.bits & (0xF << 14)) === 0, 'a stick pushed left is button 0 and never the physical D-pad bits');
  const p3 = pad();
  p3.buttons[16].pressed = true;
  check(make({ pads: [p3] }).si.poll().bits === 0, 'the guide button (16) is ignored');
}
// triggers: pressed, or value > 0.5
{
  const p = pad(); p.buttons[6].value = 0.6; p.buttons[7].pressed = true;
  const f = make({ pads: [p] }).si.poll();
  check((f.bits & 4096) !== 0 && (f.bits & 8192) !== 0, 'trigger value 0.6 sets L2, pressed sets R2');
  const q = pad(); q.buttons[6].value = 0.4;
  check((make({ pads: [q] }).si.poll().bits & 4096) === 0, 'trigger value 0.4 does not');
}
// a non-standard pad is ignored and logged once
{
  const m = make({ pads: [pad({ mapping: '', id: 'odd pad', axes: [1, 1, 1, 1] })] });
  const f1 = m.si.poll(), f2 = m.si.poll();
  check(f1.bits === 0 && f1.axes.every(function (v) { return v === 0; }), 'a non-standard pad gives bits 0 and axes 0');
  check(m.logs.length === 1 && m.logs[0].indexOf('odd pad') >= 0 && f2.bits === 0, 'and is logged once, with its id');
}
// the first standard pad wins; a disconnected one is skipped
{
  const dead = pad({ connected: false, axes: [1, 0, 0, 0] });
  const live = pad({ axes: [0, 0, 0, 0.5] });
  const f = make({ pads: [null, dead, live] }).si.poll();
  check(f.axes[3] === api.stickAxisValue(Math.round(0.5 * 32767), 4096) && f.axes[0] === 0, 'a null and a disconnected pad are skipped');
}
// keys
{
  let f = make({ held: ['KeyW'] }).si.poll();
  check(f.axes[1] === -127 && f.axes[0] === 0, 'KeyW gives ly -127');
  f = make({ held: ['KeyA', 'KeyD'] }).si.poll();
  check(f.axes[0] === 0, 'A and D cancel');
  f = make({ held: ['ArrowLeft'] }).si.poll();
  check(f.axes[2] === -127 && f.axes[0] === 0, 'ArrowLeft gives rx -127, not lx');
  f = make({ held: ['ArrowDown', 'KeyD'] }).si.poll();
  check(f.axes[3] === 127 && f.axes[0] === 127, 'ArrowDown gives ry 127 and D lx 127');
  const m = make({ latched: ['KeyS'] });
  check(m.si.poll().axes[1] === 127 && m.si.poll().axes[1] === 0, 'a tap shorter than a tick reaches exactly one tick');
}
// pad + keys sum and clamp
{
  const f = make({ pads: [pad({ axes: [1, 0, 0, 0] })], held: ['KeyD'] }).si.poll();
  check(f.axes[0] === 127, 'pad and key add and clamp to 127');
}
// pointer lock and the mouse
{
  const m = make({ locked: true });
  m.si.mouseMove(10, -5);
  let f = m.si.poll();
  check(f.axes[2] === 40 && f.axes[3] === -20, 'locked: movementX 10, Y -5 gives rx 40, ry -20 on the first poll');
  f = m.si.poll();
  check(f.axes[2] === 0 && f.axes[3] === 0, 'and 0 on the second (the accumulator is consumed)');
  m.si.mouseMove(1000, 0);
  check(m.si.poll().axes[2] === 127, 'a huge flick clamps at 127');
  check(m.si.poll().axes[2] === 0, 'and never keeps turning after the mouse stops');
  const u = make({ locked: false });
  u.si.mouseMove(10, 10);
  u.st.locked = true;
  check(u.si.poll().axes[2] === 0, 'not locked: movement is not accumulated');
  const w = make({ locked: true });
  w.si.mouseButton(0, true);
  check((w.si.poll().bits & 8192) !== 0, 'the left mouse button while locked sets bit 13 (R2)');
  w.si.mouseButton(0, false); w.si.mouseButton(2, true);
  const g = w.si.poll();
  check((g.bits & 8192) === 0 && (g.bits & 4096) !== 0, 'the right button is L2 (bit 12)');
  const x = make({ locked: false });
  x.si.mouseButton(0, true);
  check(x.si.poll().bits === 0, 'not locked: a mouse button sets nothing');
}
// static checks on the source
check(/const KEYMAP = \{[^}]*KeyC: 8, KeyV: 9, KeyQ: 10, KeyE: 11, KeyR: 12, KeyF: 13,\s*KeyG: 18, KeyH: 19/.test(APP), 'KEYMAP has KeyC..KeyF on bits 8..13, G and H on the clicks 18 and 19');
check(/typeof M\._ec_tick_ex === 'function'/.test(APP), 'app.js feature-tests _ec_tick_ex');
check(/function tickCore\([^)]*\)[^]*?M\._ec_tick_ex\(bits & 0xFFFFF/.test(APP), 'tickCore calls _ec_tick_ex with a 0xFFFFF mask');
check(/function stepTicks\(bits, n, axes\)[^]*?tickCore\(bits, axes\)/.test(APP), 'stepTicks goes through tickCore with the axes');
check(/tickCore\(b, sf\.axes\)/.test(APP), 'the frame loop ticks through tickCore with the stick axes');
check(!/M\._ec_tick\(b\)/.test(APP) && (APP.match(/M\._ec_tick\(/g) || []).length === 1, '_ec_tick is called only inside tickCore');

console.log('stick_input_test: ' + (failures ? 'FAIL' : 'PASS') + ' (' + checks + ' checks, ' + failures + ' failed)');
process.exit(failures ? 1 : 0);
