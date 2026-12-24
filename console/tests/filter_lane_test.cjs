#!/usr/bin/env node
'use strict';
// filter_lane_test.cjs REPO REFDIR: the web lane filter (web/console/filter_worklet.js running the committed filter_modules.js, i.e.
// the Ember filter scripts as WebAssembly) against the native one (console/native/pocket_filters.cpp, the same scripts on the JIT),
// on the same signal and the same settings at the same samples. REFDIR is written by pocket_filter_ref. The worklet's three libm
// functions are Math.tan/exp/log and the native ones glibc's, so a few samples can differ in the last bits of a float
// (docs/planning/plan_WASM_BACKEND.md 10.4): the test allows 6e-8 absolute, controls included below. Prints the counts per type.
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const repo = path.resolve(process.argv[2] || '.');
const ref = process.argv[3];
if (!ref) { console.error('usage: filter_lane_test.cjs REPO REFDIR'); process.exit(2); }
const meta = JSON.parse(fs.readFileSync(path.join(ref, 'ref.json'), 'utf8'));
const sandbox = { window: {}, console };
sandbox.window.EP = {};
vm.createContext(sandbox);
vm.runInContext(fs.readFileSync(path.join(repo, 'web/console/filter_modules.js'), 'utf8'), sandbox, { filename: 'filter_modules.js' });
const FM = sandbox.window.EP.FilterModules;
let ProcClass = null;
const wsb = { AudioWorkletProcessor: class { constructor() { this.port = { postMessage(m) { wsb.msgs.push(m); } }; } }, registerProcessor(n, c) { if (n === 'ember-lane') ProcClass = c; },
  WebAssembly, Math, Float32Array, BigInt, DataView, Number, Error, Object, msgs: [] };
vm.createContext(wsb);
vm.runInContext(FM.worklet, wsb, { filename: 'filter_worklet.js (from filter_modules.js)' });
const modules = FM.wasm.map((m) => { const v = new DataView(new ArrayBuffer(m.words.length * 4)); m.words.forEach((w, i) => v.setUint32(i * 4, w, true)); return v.buffer.slice(0, m.bytes); });
const NAMES = ['trig', 'note', 'type', 'cut', 'res', 'env', 'dec', 'drive', 'key'];
const EV = (type) => [
  { at: 0, row: [type, 400, 9, 8, 200, 3, 6], note: 110, retrig: true },
  { at: 8000, row: [type, 1500, 12, 12, 120, 6, 10], note: 220, retrig: true },
  { at: 16000, row: [type, 800, 5, 4, 300, 2, 0], note: 165, retrig: false }];

function runType(type, mutate) {   // mutate(vals): a deliberate fault for the controls
  const proc = new ProcClass({ processorOptions: { rate: meta.rate, quality: meta.quality, modules, defaults: FM.defaults } });
  const inp = new Float32Array(fs.readFileSync(path.join(ref, `t${type}.in.f32`)).buffer.slice(0));
  const out = new Float32Array(meta.frames);
  const evs = EV(type);
  let trig = 0;
  const vals = evs.map((e) => { if (e.retrig) trig++; return [trig, e.note, e.row[0], e.row[1], e.row[2], e.row[3], e.row[4], e.row[5], e.row[6]]; });
  if (mutate) mutate(vals);
  for (let q = 0; q < meta.frames; q += 128) {
    const n = Math.min(128, meta.frames - q);
    // the parameter arrays of this quantum: the value of the latest event at or before each sample
    const cur = (s) => { let k = -1; for (let e = 0; e < evs.length; e++) if (evs[e].at <= s) k = e; return k < 0 ? new Array(9).fill(0) : vals[k]; };
    const params = {};
    NAMES.forEach((nm, i) => {
      const a = new Float32Array(n);
      for (let j = 0; j < n; j++) a[j] = cur(q + j)[i];
      let same = true;
      for (let j = 1; j < n; j++) if (a[j] !== a[0]) same = false;
      params[nm] = same ? a.subarray(0, 1) : a;
    });
    const o = new Float32Array(n);
    proc.process([[inp.subarray(q, q + n)]], [[o]], params);
    out.set(o, q);
  }
  return out;
}

let bad = 0, total = 0;
for (let type = 1; type <= 8; type++) {
  const nat = new Float32Array(fs.readFileSync(path.join(ref, `t${type}.out.f32`)).buffer.slice(0));
  const web = runType(type);
  let diff = 0, maxAbs = 0, maxIn = 0;
  for (let i = 0; i < nat.length; i++) { if (web[i] !== nat[i]) { diff++; maxAbs = Math.max(maxAbs, Math.abs(web[i] - nat[i])); } maxIn = Math.max(maxIn, Math.abs(nat[i])); }
  const ok = maxAbs <= 6e-8 && Number.isFinite(maxAbs);
  console.log(`  type ${type}: ${nat.length} samples, ${diff} differ, max |diff| ${maxAbs.toExponential(2)}, peak ${maxIn.toFixed(3)}${ok ? '' : '  FAIL'}`);
  if (!ok) bad++;
  total++;
  // control: the filter really acted (the output is not the input)
  const inp = new Float32Array(fs.readFileSync(path.join(ref, `t${type}.in.f32`)).buffer.slice(0));
  let ch = 0; for (let i = 0; i < nat.length; i++) if (nat[i] !== inp[i]) ch++;
  if (ch < nat.length / 2) { console.log('  FAIL: the native output equals the input for type ' + type); bad++; }
}
// controls: a wrong cutoff, a dropped retrigger and an unfiltered pass-through must each be seen by the comparison above
for (const [name, mut] of [['cutoff 400 -> 1000 in event 0', (v) => { v[0][3] = 1000; }], ['no retrigger at 8000', (v) => { v[1][0] = v[0][0]; }],
  ['key tracking 10 -> 0 in event 1', (v) => { v[1][8] = 0; }]]) {
  const nat = new Float32Array(fs.readFileSync(path.join(ref, 't8.out.f32')).buffer.slice(0));
  const web = runType(8, mut);
  let d = 0; for (let i = 0; i < nat.length; i++) if (web[i] !== nat[i]) d++;
  console.log(`  control (${name}): ${d} samples differ`);
  if (d < 500) { console.log('  FAIL: the control was not detected'); bad++; }
}
if (bad) { console.log('filter_lane_test: ' + bad + ' FAILED'); process.exit(1); }
console.log('filter_lane_test: PASS');
