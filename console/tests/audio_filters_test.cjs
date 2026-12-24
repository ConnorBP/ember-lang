#!/usr/bin/env node
'use strict';
// audio_filters_test.cjs REPO: the lane routing of web/console/audio.js (plan_MUSIC_FILTERS 3) against a recording fake
// AudioContext with an AudioWorklet. What it pins: a call with no filters is untouched (same node calls as before the
// feature); lane bits alone never change the sound; a lane with a filter row goes through its lane node once the nodes are
// ready and plays dry before that; the node's parameters are set at the note's time and the trigger counter moves on a new
// note and not on a legato continuation; a page with no AudioWorklet, or modules that do not load, plays dry and says so once.
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const F = require('./fake_audio.cjs');
const repo = path.resolve(process.argv[2] || '.');
const AUDIO_JS = path.join(repo, 'web/console/audio.js');
let failures = 0;
function ok(n, x) { console.log('ok ' + n + (x ? ' ' + x : '')); }
function fail(n, d) { failures++; console.log('FAIL ' + n + ': ' + d); }
async function section(name, fn) { try { const r = await fn(); ok(name, r); } catch (e) { fail(name, e && e.message ? e.message : e); } }
function assert(c, what) { if (!c) throw new Error(what); }
function eq(a, b, what) { if (a !== b) throw new Error(what + ': got ' + JSON.stringify(a) + ' want ' + JSON.stringify(b)); }

// a page: env (the recording context), the audio object and the worklet bookkeeping
function page(opts) {
  const o = opts || {};
  const env = F.makeEnv({ keepLog: true });
  const logs = [], nodes = [];
  const sandbox = { console, Math, Float32Array, Promise, URL: { createObjectURL() { return 'blob:x'; }, revokeObjectURL() {} }, Blob: function () {},
    atob: (s) => Buffer.from(s, 'base64').toString('binary') };
  sandbox.window = sandbox;
  if (o.noWasm) sandbox.WebAssembly = undefined;
  sandbox.AudioContext = function () { return env.ctx; };
  if (!o.noWorklet) {
    env.ctx.audioWorklet = { addModule() { return Promise.resolve(); } };
    sandbox.AudioWorkletNode = function (c, name, op) {
      const n = { __id: 'wk' + nodes.length, name, op, calls: [], port: {}, parameters: new Map(), connect(d) { return d; }, disconnect() {} };
      for (const p of ['trig', 'note', 'type', 'cut', 'res', 'env', 'dec', 'drive', 'key'])
        n.parameters.set(p, { setValueAtTime(v, t) { n.calls.push([p, v, t]); } });
      nodes.push(n);
      return n;
    };
  }
  vm.createContext(sandbox);
  vm.runInContext(fs.readFileSync(AUDIO_JS, 'utf8'), sandbox, { filename: AUDIO_JS });
  const loadScript = () => (o.failLoad ? Promise.reject(new Error('404')) : (sandbox.EP.FilterModules = { worklet: '//', wasm: [0, 1, 2, 3].map(() => ({ bytes: 3, words: [0] })), defaults: {} }, Promise.resolve()));
  const A = sandbox.EP.Audio.create({ onLog: (s) => logs.push(s), loadScript });
  A.unlock();
  return { env, A, logs, nodes };
}
const W = (wave, lane, flags) => (wave | (flags || 0) | (lane << 22));
const REC = (w, f0, f1, ms, v) => [w, f0, f1, ms, v];
const ROW = (type, cut) => [type, cut, 6, 8, 220, 0, 6, 0];
const TABLE = (...rows) => { const t = new Array(24).fill(0); rows.forEach(([lane, row]) => row.forEach((v, i) => { t[lane * 8 + i] = v; })); return Int32Array.from(t); };
const conns = (env) => env.log.filter((l) => /connect\(/.test(l));

(async () => {
  await section('no_filters_no_change', async () => {
    const a = page(), b = page();
    const ev = Int32Array.from([].concat(REC(3, 220, 220, 200, 8), REC(2, 110, 110, 200, 10), REC(4, 1400, 500, 90, 9)));
    a.A.play(ev, 5, 0);
    b.A.play(ev, 5, 0, undefined);
    eq(a.env.hash, b.env.hash, 'the node calls of a call with and without a filters argument');
    eq(a.nodes.length, 0, 'no worklet node is made');
    const lanes = Int32Array.from([].concat(REC(W(3, 1), 220, 220, 200, 8), REC(2, 110, 110, 200, 10)));
    const c = page(); c.A.play(lanes, 5, 0);   // lane bits but no table
    const d = page(); d.A.play(Int32Array.from([].concat(REC(3, 220, 220, 200, 8), REC(2, 110, 110, 200, 10))), 5, 0);
    eq(c.env.hash, d.env.hash, 'lane bits without a filter table sound exactly like the plain records');
    eq(c.nodes.length, 0, 'and make no node');
    return '(same node calls with and without the argument; lane bits alone change nothing)';
  });

  await section('no_worklet_plays_dry_and_says_so_once', async () => {
    const p = page({ noWorklet: true }), q = page({ noWorklet: true });
    const ev = Int32Array.from([].concat(REC(W(3, 1), 220, 220, 200, 8), REC(W(3, 1), 247, 247, 200, 8)));
    const plain = Int32Array.from([].concat(REC(3, 220, 220, 200, 8), REC(3, 247, 247, 200, 8)));
    p.A.play(ev, 5, 0, TABLE([0, ROW(1, 900)]));
    q.A.play(plain, 5, 0);
    eq(p.env.hash, q.env.hash, 'the filtered lane sounds like the dry one');
    p.A.play(ev, 9, 0, TABLE([0, ROW(1, 900)]));
    eq(p.logs.length, 1, 'one log line');
    assert(/no AudioWorklet/.test(p.logs[0]), 'it says why: ' + p.logs[0]);
    return '(dry, one line)';
  });

  await section('routes_through_the_lane_node_when_ready', async () => {
    const p = page();
    const tab = TABLE([1, ROW(2, 300)]);
    const rec = (f, fl) => REC(W(3, 2, fl), f, f, 120, 9);
    p.A.play(Int32Array.from(rec(110, 0)), 1, 0, tab);       // before the nodes exist: dry, and it starts loading
    eq(p.nodes.length, 0, 'no node yet');
    await p.A.prepareFilters();
    eq(p.nodes.length, 3, 'three lane nodes after the load');
    eq(p.logs.length, 0, 'no log line on success');
    const n = p.nodes[1];
    p.env.log.length = 0;
    // a note, then a legato continuation (the departing one has HOLD 8, the arriving one SLIDE 16), then a new note
    p.A.play(Int32Array.from([].concat(rec(110, 8), rec(165, 16))), 20, 0, tab);
    const names = n.calls.map((c) => c[0]);
    assert(names.indexOf('type') >= 0 && names.indexOf('cut') >= 0 && names.indexOf('note') >= 0, 'the lane node got its settings: ' + names.join(','));
    eq(n.calls.filter((c) => c[0] === 'type')[0][1], 2, 'type 2');
    eq(n.calls.filter((c) => c[0] === 'cut')[0][1], 300, 'cut 300');
    eq(n.calls.filter((c) => c[0] === 'trig').length, 1, 'one trigger for a note and its legato continuation');
    p.A.play(Int32Array.from(rec(110, 0)), 40, 0, tab);
    eq(n.calls.filter((c) => c[0] === 'trig').map((c) => c[1]).join(','), '1,2', 'the trigger counter moves on a new note');
    eq(p.nodes[0].calls.length + p.nodes[2].calls.length, 0, 'the other lanes are untouched');
    assert(p.env.log.some((l) => /connect\(#gain\d+\)/.test(l)), 'voices connect somewhere');
    // a lane with no filter row in the table plays on the master
    const before = n.calls.length;
    p.A.play(Int32Array.from(REC(W(3, 2), 110, 110, 120, 9)), 60, 0, TABLE());
    eq(n.calls.length, before, 'a lane with no filter row is not routed');
    return '(3 nodes, settings at note time, trigger on new notes only)';
  });

  // the fallback of a filtered bass (field 0 bits 24-30: wave + 1, volume): a note that is not routed through a lane node plays that
  // wave at that volume, exactly as the plain record would; a routed one plays its own wave through the node
  await section('a_filtered_bass_without_its_filter_plays_its_fallback', async () => {
    const DRY = (wave, vol) => ((wave + 1) << 24) | (vol << 27);
    const saw = (f) => REC(W(3, 2) | DRY(2, 10), f, f, 120, 6);     // saw 6 on the bass lane, fallback triangle 10
    const old = (f) => REC(2, f, f, 120, 10);                       // the old triangle 10 bass
    const tab = TABLE([1, ROW(2, 300)]);
    const npage = page({ noWorklet: true }), oldp = page({ noWorklet: true }), sawp = page({ noWorklet: true });
    npage.A.play(Int32Array.from([].concat(saw(110), saw(165))), 5, 0, tab);
    oldp.A.play(Int32Array.from([].concat(old(110), old(165))), 5, 0);
    eq(npage.env.hash, oldp.env.hash, 'no AudioWorklet: the bass plays as the old triangle 10 bass, node call for node call');
    sawp.A.play(Int32Array.from([].concat(REC(3, 110, 110, 120, 6), REC(3, 165, 165, 120, 6))), 5, 0);
    assert(sawp.env.hash !== oldp.env.hash, 'control: a saw 6 bass is not the triangle 10 bass');
    // a page whose modules are not ready yet: the first note falls back, and loading starts
    const p = page(), o2 = page();
    p.A.play(Int32Array.from(saw(110)), 1, 0, tab);
    o2.A.play(Int32Array.from(old(110)), 1, 0);
    eq(p.env.hash, o2.env.hash, 'modules not ready: the first note is the fallback triangle');
    eq(p.nodes.length, 0, 'no node yet');
    await p.A.prepareFilters();
    eq(p.nodes.length, 3, 'three nodes after the load');
    p.env.log.length = 0;
    p.A.play(Int32Array.from(saw(110)), 20, 0, tab);
    eq(p.nodes[1].calls.filter((c) => c[0] === 'type').length, 1, 'ready: the note goes through the bass lane node');
    const q = page(); await q.A.prepareFilters(); q.env.log.length = 0;
    q.A.play(Int32Array.from(REC(W(3, 2), 110, 110, 120, 6)), 20, 0, tab);
    const norm = (l) => l.join('|').replace(/(gain|osc)\d+/g, '$1#');   // the node numbers differ: p played a note before
    eq(norm(p.env.log), norm(q.env.log), 'ready: the routed note is the plain saw 6 note (the fallback bits change nothing there)');
    assert(/sawtooth/.test(p.env.log.join('|')) && !/triangle/.test(p.env.log.join('|')), 'and it is a saw, not the triangle');
    // lane bits with no filter row in the table, or a record with no fallback bits, are untouched
    const r = page({ noWorklet: true }), r2 = page({ noWorklet: true });
    r.A.play(Int32Array.from(REC(W(3, 2), 110, 110, 120, 6)), 5, 0, tab);
    r2.A.play(Int32Array.from(REC(3, 110, 110, 120, 6)), 5, 0);
    eq(r.env.hash, r2.env.hash, 'no fallback bits: the record plays its own wave');
    return '(no worklet and not-ready notes equal the old triangle bass; a routed note is unchanged)';
  });

  await section('a_load_failure_plays_dry_and_says_so_once', async () => {
    const p = page({ failLoad: true });
    const tab = TABLE([0, ROW(1, 900)]);
    p.A.play(Int32Array.from(REC(W(3, 1), 220, 220, 200, 8)), 5, 0, tab);
    await p.A.prepareFilters();
    p.A.play(Int32Array.from(REC(W(3, 1), 220, 220, 200, 8)), 9, 0, tab);
    eq(p.logs.length, 1, 'one log line');
    assert(/could not start/.test(p.logs[0]), p.logs[0]);
    eq(p.nodes.length, 0, 'no node');
    return '(404 -> dry, one line)';
  });

  await section('no_webassembly_plays_dry_and_says_so_once', async () => {
    const p = page({ noWasm: true });
    const tab = TABLE([0, ROW(1, 900)]);
    p.A.play(Int32Array.from(REC(W(3, 1), 220, 220, 200, 8)), 5, 0, tab);
    await p.A.prepareFilters();
    p.A.play(Int32Array.from(REC(W(3, 1), 220, 220, 200, 8)), 9, 0, tab);
    eq(p.nodes.length, 0, 'no node is made');
    eq(p.logs.length, 1, 'one log line');
    assert(/no WebAssembly/.test(p.logs[0]), p.logs[0]);
    return '(wasm off -> dry, one line)';
  });

  await section('a_dead_processor_drops_the_lanes_to_dry', async () => {
    const p = page();
    const tab = TABLE([1, ROW(2, 300)]);
    const rec = () => REC(W(3, 2), 110, 110, 120, 9);
    p.A.play(Int32Array.from(rec()), 1, 0, tab);
    await p.A.prepareFilters();
    eq(p.nodes.length, 3, 'three nodes');
    assert(typeof p.nodes[1].onprocessorerror === 'function', 'the node listens for processorerror');
    p.A.play(Int32Array.from(rec()), 10, 0, tab);
    assert(p.nodes[1].calls.length > 0, 'routed while alive');
    const before = p.nodes[1].calls.length;
    p.nodes[1].onprocessorerror({}); p.nodes[0].onprocessorerror({}); p.nodes[2].onprocessorerror({});
    eq(p.logs.length, 1, 'one log line for three dead nodes');
    assert(/play dry/.test(p.logs[0]), p.logs[0]);
    p.A.play(Int32Array.from(rec()), 20, 0, tab);
    eq(p.nodes[1].calls.length, before, 'no note goes to the dead node');
    eq(p.nodes.length, 3, 'and no new nodes are made');
    return '(processorerror -> dry, one line)';
  });

  // the worklet itself: failures pass the input through and post the trap, they never throw
  await section('worklet_failures_pass_through', async () => {
    const make = (wasm) => {
      let Proc;
      const posted = [];
      const sb = { Float32Array, Math, DataView, BigInt, Error, String, Number, WebAssembly: wasm,
        AudioWorkletProcessor: class { constructor() { this.port = { postMessage: (m) => posted.push(m) }; } },
        registerProcessor: (n, c) => { if (n === 'ember-lane') Proc = c; } };
      vm.createContext(sb);
      vm.runInContext(fs.readFileSync(path.join(repo, 'web/console/filter_worklet.js'), 'utf8'), sb);
      return { Proc, posted };
    };
    const run = (Proc) => {
      const opts = { processorOptions: { rate: 48000, quality: 1, defaults: [[], [], [], []], modules: [{}, {}, {}, {}] } };
      const node = new Proc(opts);
      const inp = new Float32Array(128).fill(0.5), out = new Float32Array(128);
      const par = {}; ['trig', 'note', 'type', 'cut', 'res', 'env', 'dec', 'drive', 'key'].forEach((n) => { par[n] = new Float32Array([n === 'type' ? 2 : 1]); });
      const r = node.process([[inp]], [[out]], par);
      return { r, out };
    };
    // 1: compiling the modules throws in the constructor
    let m = make({ Module: function () { throw new Error('no wasm'); } });
    let x = run(m.Proc);
    eq(x.r, true, 'process returns'); eq(x.out[5], 0.5, 'input passes through'); eq(m.posted.length, 1, 'one trap message');
    // 2: instantiating throws inside process()
    const Mod = function () {}; Mod.imports = () => [{ name: 'bogus' }];
    m = make({ Module: Mod, Instance: function () { throw new Error('x'); } });
    x = run(m.Proc);
    eq(x.out[5], 0.5, 'input passes through when the instance cannot be made'); eq(m.posted.length, 1, 'one trap message');
    return '(constructor and instance failures pass through)';
  });

  console.log(failures ? 'audio_filters_test: FAIL' : 'audio_filters_test: PASS');
  process.exit(failures ? 1 : 0);
})();
