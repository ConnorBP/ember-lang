#!/usr/bin/env node
'use strict';
// console/tests/music_mix_web_test.cjs REPO: tests S3-S5 (pad lane 6-slot cap, EmberReverb & EmberGlue WASM AudioWorklet
// processors from web/console/filter_modules.js, SFX dry bypass, and mix-off byte-identical AudioContext calls).
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const assert = require('assert');
const F = require('./fake_audio.cjs');

const repo = path.resolve(process.argv[2] || '.');
let fail = 0;
async function check(name, fn) {
  try {
    const info = await fn();
    console.log('ok ' + name + (info ? ' ' + info : ''));
  } catch (e) {
    fail++;
    console.log('FAIL ' + name + ': ' + (e && e.message ? e.message : e));
  }
}

// Load real filter_modules.js + worklet classes
const fmSandbox = { window: {}, console };
fmSandbox.window.EP = {};
vm.createContext(fmSandbox);
vm.runInContext(fs.readFileSync(path.join(repo, 'web/console/filter_modules.js'), 'utf8'), fmSandbox, { filename: 'filter_modules.js' });
const FM = fmSandbox.window.EP.FilterModules;

const procs = {};
const wsb = {
  AudioWorkletProcessor: class { constructor() { this.port = { postMessage(m) { wsb.msgs.push(m); } }; } },
  registerProcessor(n, c) { procs[n] = c; },
  WebAssembly, Math, Float32Array, BigInt, DataView, Number, Error, Object, msgs: [],
};
vm.createContext(wsb);
vm.runInContext(FM.worklet, wsb, { filename: 'filter_worklet.js' });

function modBuf(m) {
  const v = new DataView(new ArrayBuffer(m.words.length * 4));
  m.words.forEach((w, i) => v.setUint32(i * 4, w, true));
  return v.buffer.slice(0, m.bytes);
}

const RATE = 48000;

(async () => {
await check('filter_modules_has_6_scripts_including_reverb_and_glue', () => {
  assert.deepStrictEqual(Array.from(FM.names), ['howl', 'cascade', 'prism', 'squelch', 'reverb_room', 'bus_glue']);
  assert.strictEqual(FM.wasm.length, 6);
  assert.strictEqual(FM.defaults.length, 6);
  assert(procs['ember-lane'] && procs['ember-reverb'] && procs['ember-glue']);
  return `(reverb=${FM.wasm[4].bytes}B, glue=${FM.wasm[5].bytes}B)`;
});

await check('ember_reverb_impulse_tail_decays_and_idle_skips', () => {
  const rev = new procs['ember-reverb']({
    processorOptions: { rate: RATE, quality: 1, module: modBuf(FM.wasm[4]), defaults: FM.defaults[4] },
  });
  let earlyPk = 0, latePk = 0, bad = 0;
  const total = RATE * 2;
  for (let q = 0; q < total; q += 128) {
    const inp = new Float32Array(128);
    if (q === 0) inp[0] = 0.8;
    const out = new Float32Array(128);
    rev.process([[inp]], [[out]], {
      size: new Float32Array([9]),
      damp: new Float32Array([6]),
      active: new Float32Array([q < 256 ? 1 : 0]),
    });
    for (let i = 0; i < 128; i++) {
      if (!Number.isFinite(out[i])) bad++;
      const a = Math.abs(out[i]);
      if (q >= 1024 && q < RATE / 2) earlyPk = Math.max(earlyPk, a);
      if (q >= RATE) latePk = Math.max(latePk, a);
    }
  }
  assert.strictEqual(bad, 0, 'non-finite reverb output');
  assert(earlyPk > 0.002, `expected audible reverb tail, earlyPk=${earlyPk}`);
  assert(latePk < earlyPk, `expected decay: latePk=${latePk} earlyPk=${earlyPk}`);
  // After tail decays past idle threshold, idle skip outputs exact zeros.
  const zOut = new Float32Array(128);
  const zIn = new Float32Array(128);
  rev.silent = RATE;
  rev.process([[zIn]], [[zOut]], { size: new Float32Array([9]), damp: new Float32Array([6]), active: new Float32Array([0]) });
  assert(zOut.every((v) => v === 0));
  return `(earlyPk=${earlyPk.toFixed(4)}, latePk=${latePk.toFixed(4)}, bad=${bad})`;
});

await check('ember_reverb_nan_inf_recovery', () => {
  const rev = new procs['ember-reverb']({
    processorOptions: { rate: RATE, quality: 0, module: modBuf(FM.wasm[4]), defaults: FM.defaults[4] },
  });
  const inp = new Float32Array(128);
  inp[0] = NaN; inp[1] = Infinity; inp[2] = -Infinity; inp[3] = 1e30; inp[4] = 0.25;
  const out = new Float32Array(128);
  rev.process([[inp]], [[out]], { size: new Float32Array([8]), damp: new Float32Array([7]), active: new Float32Array([1]) });
  let bad = 0;
  for (let i = 0; i < 128; i++) if (!Number.isFinite(out[i])) bad++;
  assert.strictEqual(bad, 0, 'reverb emitted NaN/Inf on poisoned input');
  assert.strictEqual(wsb.msgs.length, 0, 'reverb trapped');
  return '(clean recovery)';
});

await check('ember_glue_compresses_and_ducks_on_kick_trig', () => {
  const glue = new procs['ember-glue']({
    processorOptions: { rate: RATE, quality: 0, module: modBuf(FM.wasm[5]), defaults: FM.defaults[5] },
  });
  const runTone = (preset, amp, duckAmt, kt) => {
    let peak = 0;
    const out = new Float32Array(128);
    for (let q = 0; q < 2048; q += 128) {
      const inp = new Float32Array(128);
      for (let i = 0; i < 128; i++) inp[i] = amp * Math.sin((2 * Math.PI * 220 * (q + i)) / RATE);
      glue.process([[inp]], [[out]], {
        preset: new Float32Array([preset]),
        mix: new Float32Array([15]),
        duckAmt: new Float32Array([duckAmt]),
        duckRel: new Float32Array([140]),
        kickTrig: new Float32Array([kt]),
      });
      if (q >= 1024) for (let i = 0; i < 128; i++) peak = Math.max(peak, Math.abs(out[i]));
    }
    return peak;
  };
  const hotPk = runTone(3, 1.15, 0, 0);
  assert(Number.isFinite(hotPk) && hotPk <= 0.995, `glue failed to cap hot burst: ${hotPk}`);
  // Ducking test: kick trigger 0 -> 1 drops steady sine amplitude significantly.
  const prePk = runTone(0, 0.25, 12, 0);
  const duckPk = runTone(0, 0.25, 12, 1);
  assert(duckPk < prePk * 0.72, `expected kick ducking drop: pre=${prePk.toFixed(4)} duck=${duckPk.toFixed(4)}`);
  return `(hotPk=${hotPk.toFixed(3)}, pre=${prePk.toFixed(3)} -> duck=${duckPk.toFixed(3)})`;
});

await check('audio_js_mix_off_identical_and_pad_cap_and_sfx_bypass', async () => {
  const AUDIO_JS = path.join(repo, 'web/console/audio.js');
  const makePage = () => {
    const env = F.makeEnv({ keepLog: true });
    const nodes = [], logs = [];
    const sb = {
      console, Math, Float32Array, Int32Array, Promise,
      URL: { createObjectURL() { return 'blob:x'; }, revokeObjectURL() {} },
      Blob: function () {},
      atob: (s) => Buffer.from(s, 'base64').toString('binary'),
      AudioContext: function () { return env.ctx; },
      WebAssembly,
    };
    sb.window = sb;
    env.ctx.audioWorklet = { addModule() { return Promise.resolve(); } };
    sb.AudioWorkletNode = function (c, name, op) {
      const pmap = new Map();
      const paramNames = name === 'ember-reverb'
        ? ['size', 'damp', 'active']
        : name === 'ember-glue'
          ? ['preset', 'mix', 'duckAmt', 'duckRel', 'kickTrig']
          : ['trig', 'note', 'type', 'cut', 'res', 'env', 'dec', 'drive', 'key'];
      const n = { name, op, calls: [], port: {}, parameters: pmap, connect(d) { return d; }, disconnect() {} };
      for (const pn of paramNames) pmap.set(pn, { setValueAtTime(v, t) { n.calls.push([pn, v, t]); } });
      nodes.push(n);
      return n;
    };
    vm.createContext(sb);
    vm.runInContext(fs.readFileSync(AUDIO_JS, 'utf8'), sb, { filename: AUDIO_JS });
    const loadScript = () => { sb.EP.FilterModules = FM; return Promise.resolve(); };
    const A = sb.EP.Audio.create({ onLog: (s) => logs.push(s), loadScript, evenTicks: true, musicFirst: true });
    A.unlock();
    return { env, A, nodes, logs };
  };

  // 1. Mix off / omitted produces identical node-call hash and loads zero worklet nodes.
  const a = makePage(), b = makePage();
  const plain = Int32Array.from([3, 220, 220, 200, 8, 2, 110, 110, 200, 10]);
  a.A.play(plain, 5, 0);
  b.A.play(plain, 5, 0, undefined, new Int32Array(16));
  assert.strictEqual(a.env.hash, b.env.hash, 'mix-off call must be identical to no-mix call');
  assert.strictEqual(a.nodes.length, 0);

  // 2. Mix active creates ember-reverb + ember-glue + 3 ember-lane nodes; schedules kickTrig & reverb.
  const p = makePage();
  const mix = Int32Array.from([8, 6, 7, 5, 0, 4, 10, 2, 2, 12, 0, 10, 140, 1, 0, 0]);
  p.A.play(plain, 1, 0, undefined, mix);
  await p.A.prepareFilters();
  const revN = p.nodes.find((n) => n.name === 'ember-reverb');
  const glueN = p.nodes.find((n) => n.name === 'ember-glue');
  assert(revN && glueN, 'expected ember-reverb and ember-glue nodes');

  // 3. Pad voices (bit 11 = 2048) never steal SFX voices; SFX connects directly to master (gain#0).
  const PAD = 2048;
  const sfxAndPad = Int32Array.from([
    // 1 SFX record (index 0 < musicFrom=1)
    0, 660, 660, 500, 12,
    // 5 pad records (6 fit in the pad pool; must NOT kill SFX!)
    2 | PAD | (4 << 5), 131, 131, 800, 6,
    2 | PAD | (4 << 5), 165, 165, 800, 6,
    2 | PAD | (4 << 5), 196, 196, 800, 6,
    2 | PAD | (4 << 5), 262, 262, 800, 6,
    2 | PAD | (4 << 5), 330, 330, 800, 6,
  ]);
  p.env.log.length = 0;
  p.A.play(sfxAndPad, 10, 1, undefined, mix);
  // SFX gain connects directly to master (#gain1 in fake_audio.cjs), while pad voices go to musicBus (#gain7) + revSend (#gain8).
  const conns = p.env.log.filter((l) => /connect\(#gain\d+\)/.test(l));
  assert(conns.some((l) => l.includes('connect(#gain1)')), 'SFX must connect directly to master (#gain1): ' + conns.join('; '));
  const sfxConns = conns.filter((l) => l.startsWith('gain16.'));
  assert(sfxConns.length === 1 && sfxConns[0].endsWith('connect(#gain1)'), 'SFX must have no reverb send: ' + sfxConns.join('; '));
  assert(conns.some((l) => l.includes('connect(#gain7)')) && conns.some((l) => l.includes('connect(#gain8)')),
         'pad voices must route to musicBus and revSend: ' + conns.join('; '));
  assert(glueN.calls.some((c) => c[0] === 'kickTrig' && c[1] === 1), 'expected kickTrig=1 scheduled on glueNode');
  return '(mix-off identical, pad pool isolated, SFX->master bypass, kickTrig scheduled)';
});

await check('pad_chord_rings_out_under_the_next_one', async () => {
  const env = F.makeEnv({ keepLog: true });
  const sb = { console, Math, Float32Array, Int32Array, Promise, URL: { createObjectURL() { return 'blob:x'; }, revokeObjectURL() {} }, Blob: function () {},
    atob: (t) => Buffer.from(t, 'base64').toString('binary'), AudioContext: function () { return env.ctx; }, WebAssembly };
  sb.window = sb;
  vm.createContext(sb);
  vm.runInContext(fs.readFileSync(path.join(repo, 'web/console/audio.js'), 'utf8'), sb, { filename: 'audio.js' });
  const A = sb.EP.Audio.create({ onLog() {}, evenTicks: true, musicFirst: true });
  A.unlock();
  const chord = (fs3, ms) => Int32Array.from(fs3.flatMap((f) => [2 | 2048 | (4 << 5), f, f, ms, 6]));
  const cutNow = () => env.log.filter((l) => /\.stop\(\)$/.test(l)).length;      // a stop without a time: cut at once
  A.play(chord([131, 165, 196], 400), 1, 0);
  env.advance(0.4);
  A.play(chord([147, 175, 220], 400), 25, 0);
  assert.strictEqual(cutNow(), 0, 'the second chord cut the first one');
  A.play(chord([165, 196, 247], 400), 26, 0);
  assert.strictEqual(cutNow(), 3, 'a third chord at once takes the oldest three notes');
  // the detune spreads every triad: -6, 0 and +6 cents, also when the pool is full
  const f = env.log.filter((l) => /frequency\.setValueAtTime\(/.test(l)).map((l) => parseFloat(l.split('setValueAtTime(')[1]));
  const want = [131, 165, 196, 147, 175, 220, 165, 196, 247], c = [-6, 0, 6];
  assert.strictEqual(f.length, 9, 'nine pad notes: ' + f.join(' '));
  f.forEach((x, i) => assert(Math.abs(1200 * Math.log2(x / want[i]) - c[i % 3]) < 0.2, `note ${i}: ${x} is not ${want[i]} ${c[i % 3]} cents`));
  return '(two chords overlap, a third takes the oldest, detune -6/0/+6)';
});

  if (fail) { console.log(`music_mix_web_test: ${fail} FAILED`); process.exit(1); }
  console.log('music_mix_web_test: ok');
})();
