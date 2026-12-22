// fake_audio.cjs: a recording stand-in for AudioContext, for console/tests/audio_test.cjs (plan_MUSIC_KIT 5.4).
// Every WebAudio node call that web/console/audio.js makes is turned into one text line (numbers rounded to 1e-9)
// and folded into a running FNV-1a 32 hash plus a line count; the lines themselves are not kept, so memory stays
// bounded however long a run is. `advance(T)` moves the clock and fires `onended` of every source whose stop time
// is at or before T, earliest stop first (ties in creation order), and then forgets those sources. A `stop()` with
// no argument on a source that is still scheduled to sound is a steal; it is reported through `env.onSteal`.
'use strict';
const vm = require('vm');
const fs = require('fs');

// opts.noCancelAndHold: the params lack cancelAndHoldAtTime (Firefox); opts.keepLog: env.log keeps every line (the slide tests)
function makeEnv(opts) {
  const o = opts || {};
  const logLines = [];
  let nid = 0;
  let h = 2166136261 >>> 0;     // FNV-1a 32 of every log line plus its LF
  let lines = 0;
  let created = 0;               // sources created so far (oscillators and buffer sources), in order
  const live = [];               // sources not yet ended, in creation order
  function put(line) {
    lines++;
    if (o.keepLog) logLines.push(line);
    for (let i = 0; i < line.length; i++) { h ^= line.charCodeAt(i) & 255; h = Math.imul(h, 16777619) >>> 0; }
    h ^= 10; h = Math.imul(h, 16777619) >>> 0;
  }
  const r = (x) => typeof x === 'number' ? (Math.round(x * 1e9) / 1e9) : (x && x.__id ? '#' + x.__id : JSON.stringify(x));
  function param(owner, name, v0) {
    const p = { __id: owner.__id + '.' + name, _v: v0 };
    const methods = ['setValueAtTime', 'linearRampToValueAtTime', 'exponentialRampToValueAtTime', 'setTargetAtTime', 'cancelScheduledValues'];
    if (!o.noCancelAndHold) methods.push('cancelAndHoldAtTime');
    for (const m of methods) {
      p[m] = function () { put(p.__id + '.' + m + '(' + Array.from(arguments).map(r).join(',') + ')'); return p; };
    }
    Object.defineProperty(p, 'value', { get() { return p._v; }, set(v) { p._v = v; put(p.__id + '.value=' + r(v)); } });
    return p;
  }
  function node(kind, params) {
    const n = { __id: kind + (++nid) };
    put('new ' + n.__id);
    for (const [k, v] of params || []) n[k] = param(n, k, v);
    n.connect = function (d) { put(n.__id + '.connect(' + (d.__id ? '#' + d.__id : '?') + ')'); return d; };
    n.disconnect = function () { put(n.__id + '.disconnect()'); };
    return n;
  }
  let env;
  function source(n) {
    n._stop = null; n._ended = false; n.idx = created++;
    live.push(n);
    n.start = function (t) { put(n.__id + '.start(' + r(t) + ')'); n._start = t; };
    n.stop = function (t) {
      const tt = t === undefined ? ctx.currentTime : t;
      if (t === undefined && n._stop !== null && ctx.currentTime < n._stop) {
        env.steals++;
        // audible: the note itself (stop time minus its 20 ms tail) is still sounding
        const audible = n._stop - 0.02 > ctx.currentTime;
        if (env.onSteal) env.onSteal(n.idx, created - 1, audible, ctx.currentTime);
      }
      put(n.__id + '.stop(' + (t === undefined ? '' : r(t)) + ')');
      n._stop = tt;
    };
    return n;
  }
  const ctx = {
    currentTime: 0, sampleRate: 48000, state: 'running', destination: { __id: 'dest' },
    createGain() { return node('gain', [['gain', 1]]); },
    createDynamicsCompressor() { return node('comp'); },
    createBiquadFilter() {
      const n = node('biquad', [['frequency', 350]]);
      let ty = 'lowpass';
      Object.defineProperty(n, 'type', { get() { return ty; }, set(v) { ty = v; put(n.__id + '.type=' + v); } });
      return n;
    },
    createOscillator() {
      const n = source(node('osc', [['frequency', 440], ['detune', 0]]));
      let ty = 'sine';
      Object.defineProperty(n, 'type', { get() { return ty; }, set(v) { ty = v; put(n.__id + '.type=' + v); } });
      n.setPeriodicWave = function (w) { put(n.__id + '.setPeriodicWave(#' + w.__id + ')'); };
      return n;
    },
    createBufferSource() { const n = source(node('buf', [['playbackRate', 1], ['detune', 0]])); n.buffer = null; n.loop = false; return n; },
    createBuffer(ch, len) { const d = new Float32Array(len); return { __id: 'buffer', getChannelData() { return d; } }; },
    createPeriodicWave(re, im) {
      const w = { __id: 'pw' + (++nid) };
      put('new ' + w.__id + ' imag=' + Array.from(im).slice(0, 5).map(r).join(','));
      return w;
    },
    resume() { return Promise.resolve(); }, suspend() { return Promise.resolve(); }, addEventListener() {}
  };
  // advance(T): the clock moves to T; every source whose stop time is at or before T ends, earliest stop first
  function advance(T) {
    ctx.currentTime = T;
    for (;;) {
      let best = -1;
      for (let i = 0; i < live.length; i++) {
        const s = live[i];
        if (s._stop !== null && s._stop <= T && (best < 0 || s._stop < live[best]._stop)) best = i;
      }
      if (best < 0) break;
      const s = live[best];
      live.splice(best, 1);           // order-preserving: later sources keep their creation order
      s._ended = true;
      if (s.onended) s.onended();     // audio.js's own killVoice
    }
  }
  // sounding(): sources that are still scheduled to make sound at the current time
  function sounding() {
    let n = 0;
    for (const s of live) if (s._start !== undefined && (s._stop === null || s._stop > ctx.currentTime)) n++;
    return n;
  }
  env = {
    ctx, advance, sounding, steals: 0, onSteal: null,
    get lines() { return lines; },
    get hash() { return h >>> 0; },
    get created() { return created; },
    get log() { return logLines; },
    get liveCount() { return live.length; },
  };
  return env;
}

// loadAudio(file, env, opts, unlock): runs the real audio.js in a vm context whose window holds a seeded
// Math.random (as the design's probes did) and AudioContext; unlock defaults to true.
function loadAudio(file, env, opts, unlock) {
  const sandbox = { console, Math: Object.create(Math), Float32Array, Promise };
  let seed = 1;
  sandbox.Math.random = () => { seed = (seed * 16807) % 2147483647; return seed / 2147483647; };
  sandbox.window = sandbox;
  sandbox.AudioContext = function () { return env.ctx; };
  vm.createContext(sandbox);
  vm.runInContext(fs.readFileSync(file, 'utf8'), sandbox, { filename: file });
  const A = sandbox.EP.Audio.create(opts || {});
  if (unlock !== false) A.unlock();
  return A;
}

module.exports = { makeEnv, loadAudio };
