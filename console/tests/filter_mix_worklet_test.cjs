#!/usr/bin/env node
'use strict';
// filter_mix_worklet_test.cjs REPO: the worklet processors of web/console/filter_worklet.js (the lane filter, the shared reverb and the
// bus glue) running the committed filter_modules.js, i.e. the real Ember scripts as WebAssembly, on the faults of the audit:
//   H8  a lane that was idle (100 ms of silence) takes the filter type, cutoff and trigger that arrived in the silence
//   H5  the very first kick hit of a new glue ducks
//   H9  a tune after a bypassed stretch (mix off, counter back at 0) ducks on its first kick; its counter is not the old one
//   M13 a value that changes in the middle of a quantum takes effect at its sample (reverb size, glue kick counter)
//   H7  the glue keeps running after the music has stopped, until its envelopes have settled
//   M10 NaN parameters do not poison the reverb or the glue
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const repo = path.resolve(process.argv[2] || '.');
const sandbox = { window: {}, console };
sandbox.window.EP = {};
vm.createContext(sandbox);
vm.runInContext(fs.readFileSync(path.join(repo, 'web/console/filter_modules.js'), 'utf8'), sandbox, { filename: 'filter_modules.js' });
const FM = sandbox.window.EP.FilterModules;
const classes = {};
const wsb = { AudioWorkletProcessor: class { constructor() { this.port = { postMessage(m) { wsb.msgs.push(m); } }; } }, registerProcessor(n, c) { classes[n] = c; },
  WebAssembly, Math, Float32Array, BigInt, DataView, Number, Error, Object, Infinity, msgs: [] };
vm.createContext(wsb);
vm.runInContext(FM.worklet, wsb, { filename: 'filter_worklet.js' });
const modules = FM.wasm.map((m) => { const v = new DataView(new ArrayBuffer(m.words.length * 4)); m.words.forEach((w, i) => v.setUint32(i * 4, w, true)); return v.buffer.slice(0, m.bytes); });
const RATE = 48000;
let failures = 0;
function ok(n, x) { console.log('ok ' + n + (x ? ' ' + x : '')); }
function fail(n, d) { failures++; console.log('FAIL ' + n + ': ' + d); }
function check(name, cond, detail) { if (cond) ok(name, detail); else fail(name, detail); }

const mkLane = () => new classes['ember-lane']({ processorOptions: { rate: RATE, quality: 1, modules: modules.slice(0, 4), defaults: FM.defaults.slice(0, 4) } });
const mkRev = (q) => new classes['ember-reverb']({ processorOptions: { rate: RATE, quality: q === undefined ? 1 : q, module: modules[4], defaults: FM.defaults[4] } });
const mkGlue = () => new classes['ember-glue']({ processorOptions: { rate: RATE, quality: 1, module: modules[5], defaults: FM.defaults[5] } });
// one quantum: params = { name: number | Float32Array }; a number is a one-value (k-rate) array as the browser passes it
function run(proc, input, params, n) {
  const out = new Float32Array(n);
  const P = {};
  for (const k of Object.keys(params)) P[k] = typeof params[k] === 'number' ? Float32Array.of(params[k]) : params[k];
  proc.process([[input]], [[out]], P);
  return out;
}
const rms = (a, from, to) => { let s = 0; for (let i = from; i < to; i++) s += a[i] * a[i]; return Math.sqrt(s / (to - from)); };
const sine = (n, off, amp) => { const a = new Float32Array(n); for (let i = 0; i < n; i++) a[i] = (amp || 0.25) * Math.sin(2 * Math.PI * 220 * (i + (off || 0)) / RATE); return a; };
const arr = (n, f) => { const a = new Float32Array(n); for (let i = 0; i < n; i++) a[i] = f(i); return a; };
const same = (a, b) => { for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false; return a.length === b.length; };
const maxdiff = (a, b) => { let m = 0; for (let i = 0; i < a.length; i++) m = Math.max(m, Math.abs(a[i] - b[i])); return m; };

// ---- H8 ----
{
  const laneP = (type, cut, trig) => ({ trig, note: 110, type, cut, res: 6, env: 0, dec: 200, drive: 0, key: 0 });
  const proc = mkLane(), ref = mkLane();
  // both lanes play a note through type 1 at 400 Hz; then 100 ms+ of silence (the changed values arrive in it on `proc` only)
  for (let q = 0; q < 8; q++) { const x = sine(128, q * 128); run(proc, x, laneP(1, 400, 1), 128); run(ref, x, laneP(1, 400, 1), 128); }
  const quiet = new Float32Array(128);
  for (let q = 0; q < 80; q++) { run(proc, quiet, laneP(1, 400, 1), 128); run(ref, quiet, laneP(1, 400, 1), 128); }   // idle: 80 * 128 > 4800
  for (let q = 0; q < 4; q++) run(proc, quiet, laneP(6, 3000, 2), 128);   // the new settings come in the silence (type 6, 3 kHz, trigger 2)
  const a = [], b = [];
  const fresh = mkLane();   // what the new settings give from the start of a note
  for (let q = 0; q < 6; q++) {
    const x = sine(128, q * 128, 0.5);
    a.push(run(proc, x, laneP(6, 3000, 2), 128));
    b.push(run(fresh, x, laneP(6, 3000, 2), 128));
  }
  const d = Math.max(...a.map((v, i) => maxdiff(v, b[i])));
  check('H8 settings that came in a silence are applied when the sound returns', d < 1e-4, 'max difference to a fresh lane ' + d);
}

// ---- H5 / H9: the glue's first kick ----
const gp = (over) => Object.assign({ preset: 0, mix: 15, duckAmt: 15, duckRel: 140, kickTrig: 0 }, over || {});
const level = (proc, params, blocks) => { let last; for (let q = 0; q < blocks; q++) last = run(proc, sine(128, q * 128), params, 128); return rms(last, 0, 128); };
{
  const open = mkGlue(); const a = level(open, gp({ kickTrig: 0 }), 12);
  const first = mkGlue(); const b = level(first, gp({ kickTrig: 1 }), 12);
  check('H5 the first kick of a new glue ducks', b < a * 0.7, 'open ' + a.toFixed(4) + ' first ' + b.toFixed(4));
  // the next tune in the same game, ducking on all the time: the counter goes from 5 back to 0 and the first note is no kick
  const next = mkGlue(); level(next, gp({ kickTrig: 5 }), 400);   // the fifth kick, long over (400 quanta, about 1 s)
  const c = level(next, gp({ kickTrig: 0 }), 12);
  check('a kick counter that goes back to 0 does not duck', c > a * 0.95, 'open ' + a.toFixed(4) + ' after 5 -> 0 ' + c.toFixed(4));
  // a counter that arrives with no duck depth for a few frames (the page's first row of a new glue, and after an unmute) is learned, not a hit
  const late = mkGlue();
  run(late, sine(128, 0), gp({ kickTrig: 7, duckAmt: arr(128, (i) => (i < 64 ? 0 : 15)) }), 128);
  let lv; for (let q = 1; q < 12; q++) lv = run(late, sine(128, q * 128), gp({ kickTrig: 7 }), 128);
  check('a counter taught with no duck depth does not duck', rms(lv, 0, 128) > a * 0.95, 'open ' + a.toFixed(4) + ' taught ' + rms(lv, 0, 128).toFixed(4));
  // a counter that shows its 0 for two frames and comes back (the page's way to pass a kick whose counter did not move) is a hit
  const again = mkGlue(); level(again, gp({ kickTrig: 1 }), 400);
  run(again, sine(128, 0), gp({ kickTrig: arr(128, (i) => (i < 2 ? 0 : 1)) }), 128);
  let lg; for (let q = 1; q < 12; q++) lg = run(again, sine(128, q * 128), gp({ kickTrig: 1 }), 128);
  check('a kick whose counter did not move ducks (0 for two frames, then the counter)', rms(lg, 0, 128) < a * 0.7, 'open ' + a.toFixed(4) + ' kick ' + rms(lg, 0, 128).toFixed(4));
  const d = level(next, gp({ kickTrig: 1 }), 12);
  check('the first kick after the counter went back to 0 ducks', d < a * 0.7, 'open ' + a.toFixed(4) + ' kick ' + d.toFixed(4));
}
{
  const g = mkGlue();
  const duck1 = level(g, gp({ kickTrig: 1 }), 12);                     // tune A: its kick
  for (let q = 0; q < 30; q++) run(g, sine(128, q * 128), gp({ kickTrig: 1 }), 128);   // the duck has gone
  for (let q = 0; q < 30; q++) run(g, new Float32Array(128), gp({ preset: 0, duckAmt: 0, kickTrig: 0 }), 128);   // mix off: bypass, counter back at 0
  const duck2 = level(g, gp({ kickTrig: 1 }), 12);                     // tune B: its first kick, counter 1 again
  const open = level(mkGlue(), gp({ kickTrig: 0 }), 12);
  check('H9 the first kick of the next tune after a bypass ducks', duck2 < open * 0.7, 'open ' + open.toFixed(4) + ' second tune ' + duck2.toFixed(4) + ' first tune ' + duck1.toFixed(4));
}
// ---- M13: a counter that changes at sample 64 ducks from sample 64 ----
{
  const g = mkGlue();
  for (let q = 0; q < 4; q++) run(g, sine(128, q * 128), gp({ kickTrig: 0 }), 128);
  const kt = arr(128, (i) => (i < 64 ? 0 : 1));
  const x = sine(128, 512);
  const out = run(g, x, gp({ kickTrig: kt }), 128);
  const before = maxdiff(out.subarray(0, 64), x.subarray(0, 64));
  check('M13 the kick counter acts at its own sample', before < 1e-6 && rms(out, 100, 128) < rms(x, 100, 128) * 0.9, 'difference before sample 64: ' + before);
}
{
  // 20 quanta of 128 frames: an impulse in the first, the size changes from 3 to 12 at frame 64 of the 4th; the twin gets that quantum as
  // two runs of 64 frames (the pre-delay and the delay lines mean the effect shows in the quanta after)
  const x = mkRev(), y = mkRev();
  const imp = arr(128, (i) => 0.4 * Math.sin(0.3 * i));
  const quiet = new Float32Array(128);
  const P = (size) => ({ size, damp: 6, active: 1 });
  const ox = [], oy = [];
  for (let q = 0; q < 20; q++) {
    const inq = q === 0 ? imp : quiet;
    if (q === 3) {
      ox.push(run(x, inq, P(arr(128, (i) => (i < 64 ? 3 : 12))), 128));
      const h1 = run(y, inq.subarray(0, 64), P(3), 64), h2 = run(y, inq.subarray(64), P(12), 64);
      const o = new Float32Array(128); o.set(h1, 0); o.set(h2, 64); oy.push(o);
    } else {
      const sz = q < 3 ? 3 : 12;
      ox.push(run(x, inq, P(sz), 128)); oy.push(run(y, inq, P(sz), 128));
    }
  }
  const dd = Math.max(...ox.map((v, i) => maxdiff(v, oy[i])));
  const energy = ox.slice(12).reduce((s2, v) => s2 + rms(v, 0, 128), 0);
  check('M13 a reverb size that changes mid-quantum acts at its own sample', dd === 0 && energy > 0, 'max difference ' + dd + ', energy ' + energy);
}
// ---- H7: the glue runs on after the music (the duck envelope is still letting go) ----
{
  const g = mkGlue(), twin = mkGlue();
  for (const p of [g, twin]) for (let q = 0; q < 8; q++) run(p, sine(128, q * 128), gp({ kickTrig: 1, duckRel: 400 }), 128);
  // 1.2 s of silence on g (the duck release is 400 ms); twin has none, so its duck is where g's was
  for (let q = 0; q < 450; q++) run(g, new Float32Array(128), gp({ kickTrig: 1, duckRel: 400 }), 128);
  const after = level(g, gp({ kickTrig: 1, duckRel: 400 }), 4);
  const held = level(twin, gp({ kickTrig: 1, duckRel: 400 }), 4);
  const open = level(mkGlue(), gp({ kickTrig: 0, duckRel: 400 }), 12);
  check('H7 a note after 1.2 s of silence meets a duck that has let go', after > held * 1.5 && after > open * 0.85, 'after ' + after.toFixed(4) + ' held ' + held.toFixed(4) + ' open ' + open.toFixed(4));
}
// ---- M10: NaN parameters ----
{
  const g = mkGlue(), r = mkRev();
  const lv = level(g, gp({ kickTrig: NaN, duckAmt: NaN, preset: 1 }), 8);
  const rv = run(r, sine(128, 0), { size: NaN, damp: 5, active: 1 }, 128);
  const rv2 = run(r, sine(128, 128), { size: 5, damp: 5, active: 1 }, 128);
  const fin = (a) => a.every((v) => Number.isFinite(v));
  check('M10 NaN parameters leave the glue finite', Number.isFinite(lv) && lv > 0, String(lv));
  check('M10 NaN parameters leave the reverb finite', fin(rv) && fin(rv2), '');
}
// ---- Reset clears ringing reverb tail and active glue duck immediately (new game parity with native) ----
{
  const r = mkRev();
  const imp = arr(128, (i) => 0.4 * Math.sin(0.3 * i));
  for (let q = 0; q < 16; q++) run(r, q === 0 ? imp : new Float32Array(128), { size: 12, damp: 4, active: 1 }, 128);
  const ringing = rms(run(r, new Float32Array(128), { size: 12, damp: 4, active: 1 }, 128), 0, 128);
  r.port.onmessage({ data: { type: 'reset' } });
  const cleared = rms(run(r, new Float32Array(128), { size: 12, damp: 4, active: 1 }, 128), 0, 128);
  check('reset clears reverb tail immediately', ringing > 1e-4 && cleared === 0, 'ringing ' + ringing + ' cleared ' + cleared);

  const g = mkGlue();
  const open = level(mkGlue(), gp({ kickTrig: 0, duckRel: 400 }), 12);
  const ducked = level(g, gp({ kickTrig: 1, duckRel: 400 }), 4);
  g.port.onmessage({ data: { type: 'reset' } });
  const after = level(g, gp({ kickTrig: 0, duckRel: 400 }), 4);
  check('reset clears glue duck envelope immediately', ducked < open * 0.7 && after > open * 0.95, 'open ' + open + ' ducked ' + ducked + ' after ' + after);
}
console.log(failures ? 'filter_mix_worklet_test: ' + failures + ' FAILED' : 'filter_mix_worklet_test: ok');
process.exit(failures ? 1 : 0);
