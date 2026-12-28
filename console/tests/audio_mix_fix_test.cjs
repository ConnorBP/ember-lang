#!/usr/bin/env node
'use strict';
// audio_mix_fix_test.cjs REPO: the music mix of web/console/audio.js against a recording fake AudioContext, on the faults of the audit:
//   H9  the kick counter follows the console's, 0 included, also when the mix goes off and on again
//   M11 a reverb or glue processor that dies is taken out of the path (the glue sits in series on the music)
//   M12 a slide or slur lead note reaches the reverb send like every other note
//   M13 nodes made before a throw in the mix setup are disconnected
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const F = require('./fake_audio.cjs');
const repo = path.resolve(process.argv[2] || '.');
const AUDIO_JS = path.join(repo, 'web/console/audio.js');
let failures = 0;
function ok(n, x) { console.log('ok ' + n + (x ? ' ' + x : '')); }
function fail(n, d) { failures++; console.log('FAIL ' + n + ': ' + d); }
async function section(name, fn) { try { ok(name, await fn()); } catch (e) { fail(name, e && e.message ? e.message : e); } }
function assert(c, what) { if (!c) throw new Error(what); }

function page(opts) {
  const o = opts || {};
  const env = F.makeEnv({ keepLog: true });
  const nodes = [], logs = [];
  const sb = { console, Math, Float32Array, Int32Array, Promise, URL: { createObjectURL() { return 'blob:x'; }, revokeObjectURL() {} }, Blob: function () {},
    atob: (s) => Buffer.from(s, 'base64').toString('binary'), AudioContext: function () { return env.ctx; }, WebAssembly };
  sb.window = sb;
  env.ctx.audioWorklet = { addModule() { return Promise.resolve(); } };
  sb.AudioWorkletNode = function (c, name, op) {
    if (o.throwOn === name) throw new Error('no ' + name);
    const pmap = new Map();
    const names = name === 'ember-reverb' ? ['size', 'damp', 'active'] : name === 'ember-glue' ? ['preset', 'mix', 'duckAmt', 'duckRel', 'kickTrig']
      : ['trig', 'note', 'type', 'cut', 'res', 'env', 'dec', 'drive', 'key'];
    const n = { __id: 'wk' + nodes.length, name, op, calls: [], port: {}, parameters: pmap, connect(d) { env.log.push(n.__id + '.connect(' + (d && d.__id ? '#' + d.__id : '?') + ')'); return d; },
      disconnect() { env.log.push(n.__id + '.disconnect()'); } };
    for (const pn of names) pmap.set(pn, { setValueAtTime(v, t) { n.calls.push([pn, v, t]); } });
    nodes.push(n);
    return n;
  };
  vm.createContext(sb);
  vm.runInContext(fs.readFileSync(AUDIO_JS, 'utf8'), sb, { filename: AUDIO_JS });
  const FM = { worklet: '//', wasm: [0, 1, 2, 3, 4, 5].map(() => ({ bytes: 3, words: [0] })), defaults: [[], [], [], [], [], []] };
  const A = sb.EP.Audio.create({ onLog: (s) => logs.push(s), loadScript: () => { sb.EP.FilterModules = FM; return Promise.resolve(); }, evenTicks: true, musicFirst: true });
  A.unlock();
  return { env, A, nodes, logs };
}
const MIX = (over) => { const m = new Int32Array(16); m[0] = 8; m[1] = 6; m[2] = 7; m[3] = 5; m[4] = 0; m[5] = 4; m[6] = 10; m[7] = 2; m[8] = 2; m[9] = 12; m[11] = 10; m[12] = 140; m[13] = 0; Object.assign(m, over || {}); return m; };
const OFF = new Int32Array(16);
const NOTE = Int32Array.from([3 | (1 << 5), 220, 220, 200, 8]);                      // a lead note with a send
const KICKNOTE = Int32Array.from([2 | (5 << 5), 140, 45, 80, 12, 3 | (1 << 5), 220, 220, 200, 8]);   // a kick (mix lane 5) and a lead note
const LEAD = Int32Array.from([3 | 8 | (1 << 5), 220, 220, 200, 8]);                  // the same, held (HOLD: the lead's slur path)
const SLIDE = Int32Array.from([3 | 16 | 8 | (200 << 12) | (1 << 5), 220, 330, 200, 8]);

(async () => {
  await section('H9 the kick counter follows the console: mix off sends 0, the next tune sends its counter again', async () => {
    const p = page();
    p.A.play(NOTE, 1, 0, undefined, MIX({ m13: 0, 13: 1 }));
    await p.A.prepareFilters();
    const glue = p.nodes.find((n) => n.name === 'ember-glue');
    p.A.play(NOTE, 2, 0, undefined, MIX({ 13: 1 }));
    p.A.play(NOTE, 3, 0, undefined, OFF);
    p.A.play(NOTE, 4, 0, undefined, MIX({ 13: 1 }));
    const kt = glue.calls.filter((c) => c[0] === 'kickTrig').map((c) => c[1]);
    assert(JSON.stringify(kt) === JSON.stringify([1, 0, 1]), 'kickTrig values scheduled: ' + JSON.stringify(kt) + ', wanted 1, 0, 1');
    return JSON.stringify(kt);
  });
  await section('a counter that changes with no kick record is taught without a duck; with a kick record it is a hit', async () => {
    const p = page();
    p.A.play(NOTE, 1, 0, undefined, MIX({ 13: 3 }));           // the tune runs, the modules are not ready yet
    await p.A.prepareFilters();
    const glue = p.nodes.find((n) => n.name === 'ember-glue');
    const at = (from) => glue.calls.slice(from).filter((c) => c[0] === 'duckAmt' || c[0] === 'kickTrig');
    const taught = (c, kt) => c.length === 3 && c[0][0] === 'duckAmt' && c[0][1] === 0 && c[1][0] === 'duckAmt' && c[1][1] === 10 && c[1][2] > c[0][2] && c[1][2] < c[0][2] + 0.01 &&
      c[2][0] === 'kickTrig' && c[2][1] === kt && c[2][2] === c[0][2];
    const hit = (c, kt) => c.length === 2 && c[0][0] === 'duckAmt' && c[0][1] === 10 && c[1][0] === 'kickTrig' && c[1][1] === kt;
    p.A.play(NOTE, 2, 0, undefined, MIX({ 13: 4 }));           // the first row the glue gets: counter 4, no kick in this window
    let c = at(0);
    assert(taught(c, 4), 'first row, no kick: ' + JSON.stringify(c));
    let from = glue.calls.length;
    p.A.play(KICKNOTE, 3, 0, undefined, MIX({ 13: 5 }));       // a kick: the full depth at its own time
    c = at(from);
    assert(hit(c, 5), 'a kick: ' + JSON.stringify(c));
    p.A.setMuted(true);
    p.A.play(KICKNOTE, 4, 0, undefined, MIX({ 13: 7 }));
    p.A.setMuted(false);
    from = glue.calls.length;
    p.A.play(NOTE, 5, 0, undefined, MIX({ 13: 8 }));           // the counter went on while muted; no kick now
    c = at(from);
    assert(taught(c, 8), 'after the unmute: ' + JSON.stringify(c));
    // a section without ducking (the console sends counter 0), then one with ducking again and no kick in its first tick: no hit
    from = glue.calls.length;
    p.A.play(NOTE, 6, 0, undefined, MIX({ 11: 0, 13: 0 }));
    p.A.play(NOTE, 7, 0, undefined, MIX({ 13: 8 }));
    c = at(from).filter((x) => x[2] > 0).slice(-3);
    assert(taught(c, 8), 'ducking comes back: ' + JSON.stringify(at(from)));
    // a new glue whose very first row holds the tune's first kick: a hit (H5 on the page)
    const q = page();
    await q.A.prepareFilters();
    q.A.play(KICKNOTE, 1, 0, undefined, MIX({ 13: 1 }));
    await q.A.prepareFilters();
    const g2 = q.nodes.find((n) => n.name === 'ember-glue');
    q.A.play(KICKNOTE, 2, 0, undefined, MIX({ 13: 2 }));
    c = g2.calls.filter((x) => x[0] === 'duckAmt' || x[0] === 'kickTrig');
    assert(c.length >= 2 && c.every((x) => x[0] !== 'duckAmt' || x[1] === 10), 'the first kick of a new glue is taught, not a hit: ' + JSON.stringify(c));
    return '';
  });
  const sendId = async (mixOn) => {   // the node a plain lead note's send connects to (the reverb send)
    const p = page();
    p.A.play(NOTE, 1, 0, undefined, MIX());
    await p.A.prepareFilters();
    p.env.log.length = 0;
    p.A.play(NOTE, 2, 0, undefined, MIX());
    const m = p.env.log.map((l) => /^gain\d+\.connect\((#gain\d+)\)$/.exec(l)).filter(Boolean);
    return { p, ids: m.map((x) => x[1]) };
  };
  await section('M12 a slur and a slide lead note send to the reverb', async () => {
    const base = await sendId();
    const rev = base.ids[base.ids.length - 1];
    assert(base.ids.length >= 2 && rev, 'a plain note has no send? ' + base.ids.join());
    for (const [nm, rec] of [['hold', LEAD], ['slide', SLIDE]]) {
      const p = page();
      p.A.play(NOTE, 1, 0, undefined, MIX());
      await p.A.prepareFilters();
      p.env.log.length = 0;
      p.A.play(rec, 2, 0, undefined, MIX());
      const to = p.env.log.filter((l) => l.endsWith('.connect(' + rev + ')')).length;
      assert(to === 1, nm + ': the lead note has ' + to + ' connection(s) to the reverb send ' + rev + ', wanted 1');
    }
    return 'send ' + rev;
  });
  await section('M11 a dead glue or reverb processor is taken out of the path', async () => {
    const p = page();
    p.A.play(NOTE, 1, 0, undefined, MIX());
    await p.A.prepareFilters();
    const glue = p.nodes.find((n) => n.name === 'ember-glue'), rev = p.nodes.find((n) => n.name === 'ember-reverb');
    assert(typeof glue.onprocessorerror === 'function' && typeof rev.onprocessorerror === 'function', 'no onprocessorerror handler');
    p.env.log.length = 0;
    glue.onprocessorerror();
    const toMaster = p.env.log.filter((l) => /^gain\d+\.connect\(#gain1\)$/.test(l)).length;
    assert(toMaster === 1 && p.env.log.some((l) => /^gain\d+\.disconnect\(\)$/.test(l)), 'the music bus was not routed to the master: ' + p.env.log.join('; '));
    assert(p.logs.some((s) => /glue processor stopped/.test(s)), 'no log line');
    p.env.log.length = 0;
    rev.onprocessorerror();
    assert(p.env.log.some((l) => /disconnect\(\)/.test(l)), 'the reverb was not taken out');
    return '';
  });
  await section('M13 nodes made before a throw in the mix setup are disconnected', async () => {
    const p = page({ throwOn: 'ember-glue' });
    p.A.play(NOTE, 1, 0, undefined, MIX());
    await p.A.prepareFilters();
    const n = p.env.log.filter((l) => /^gain\d+\.disconnect\(\)$/.test(l)).length;
    assert(n >= 3, 'only ' + n + ' disconnect call(s) for the music bus, the send and the return');
    return String(n);
  });
  console.log(failures ? 'audio_mix_fix_test: ' + failures + ' FAILED' : 'audio_mix_fix_test: PASS');
  process.exit(failures ? 1 : 0);
})();
