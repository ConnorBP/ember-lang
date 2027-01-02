#!/usr/bin/env node
'use strict';
// tools/music_balance.cjs - Deterministic offline music mix & balance analyzer (PR #108, S2).
//
// Extracts tunes from shipped carts (console/carts/*.ember), sequences every section via the repo's
// JS sequencer twin (web/console/music_kit.js), renders PCM via an offline JS twin synth matching
// console/native/pocket_audio_dsp.hpp (band-limited Chromium wavetables, Mulberry32 noise + RBJ
// lowpass, exact gain/legato envelopes, Chromium DynamicsCompressor), and runs the REAL compiled
// Ember lane filter WebAssembly modules from web/console/filter_modules.js (howl/cascade/prism/squelch).
//
// Zero external binaries required; runs cleanly under Node 22 in CI.
//
// Usage:
//   node tools/music_balance.cjs [options]
//     --cart <name>     Only analyze matching cart (repeatable)
//     --tune <name>     Only analyze matching tune (repeatable)
//     --bars <n>        Override bars rendered per section (default: section's own bars)
//     --rate <hz>       Sample rate (default: 44100)
//     --fq <0|1>        Ember filter quality: 1 = 2x oversampling (default), 0 = handheld 1x
//     --dry             Disable lane filters (compare dry vs filtered)
//     --no-comp         Skip master DynamicsCompressor
//     --include-cues    Include short music_cue stingers in the main table (default: separate count)
//     --sort <key>      Sort order: score (default), low, bass, hp200, mask, clash, crest, rms, name
//     --limit <n>       Limit printed rows (default: all)
//     --json <path>     Write full structured JSON report
//     --md <path>       Write Markdown summary report
//     --quiet           Suppress stdout table (when writing --json/--md)

const fs = require('fs');
const path = require('path');
const vm = require('vm');

const REPO = path.resolve(__dirname, '..');
const WEB_DIR = path.join(REPO, 'web', 'console');
const CARTS_DIR = path.join(REPO, 'console', 'carts');
const dsp = require(path.join(REPO, 'console', 'tools', 'audio_parity', 'dsp.cjs'));

const LANE_NAMES = ['lead', 'bass', 'arp', 'drums'];
const K_MASTER = 0.7 * 0.6;      // web/console/audio.js & pocket_audio.hpp
const K_MAX_VOICES = 8;
const K_WAVE_MASK = 7;
const K_HOLD = 8;
const K_SLIDE = 16;
const K_GLIDE_SHIFT = 12;
const K_LANE_SHIFT = 22;
const K_LANE_MASK = 3;
const K_DRY_SHIFT = 24;
const K_DRY_VOL_SHIFT = 27;
const K_FILTER_TYPES = [
  null,
  [0, 0, 0],  // 1 howl
  [0, 1, 0],  // 2 howl_hp
  [0, 0, 1],  // 3 howl_late
  [1, 0, 0],  // 4 cascade
  [1, 1, 0],  // 5 cascade12
  [2, 0, 0],  // 6 prism
  [2, 1, 0],  // 7 prism_bp
  [3, 0, -1], // 8 squelch
];
const N_PARAM = 16;
const FILTER_CHUNK = 128;

// ---- CLI parsing ----
function parseArgs(argv) {
  const opts = {
    carts: [],
    tunes: [],
    bars: 0,
    rate: 44100,
    fq: 1,
    dry: false,
    noComp: false,
    includeCues: false,
    sort: 'score',
    limit: 0,
    json: '',
    md: '',
    quiet: false,
    cartsDir: CARTS_DIR,
  };
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    const next = () => {
      if (i + 1 >= argv.length) {
        console.error(`missing value for ${a}`);
        process.exit(2);
      }
      return argv[++i];
    };
    if (a === '--cart') opts.carts.push(next());
    else if (a === '--tune') opts.tunes.push(next());
    else if (a === '--bars') opts.bars = Math.max(1, parseInt(next(), 10) || 1);
    else if (a === '--rate') opts.rate = Math.max(11025, Math.min(96000, parseInt(next(), 10) || 44100));
    else if (a === '--fq') opts.fq = parseInt(next(), 10) ? 1 : 0;
    else if (a === '--dry') opts.dry = true;
    else if (a === '--no-comp') opts.noComp = true;
    else if (a === '--include-cues') opts.includeCues = true;
    else if (a === '--sort') opts.sort = next();
    else if (a === '--limit') opts.limit = Math.max(0, parseInt(next(), 10) || 0);
    else if (a === '--json') opts.json = next();
    else if (a === '--md') opts.md = next();
    else if (a === '--quiet') opts.quiet = true;
    else if (a === '--carts-dir') opts.cartsDir = path.resolve(next());
    else if (a === '-h' || a === '--help') {
      console.log(fs.readFileSync(__filename, 'utf8').split('\n').slice(1, 26).map(l => l.replace(/^\/\/ ?/, '')).join('\n'));
      process.exit(0);
    } else {
      console.error(`unknown option: ${a}`);
      process.exit(2);
    }
  }
  return opts;
}

// ---- Load repo's pure JS modules (music_kit.js + filter_modules.js) ----
function loadMusicKit() {
  const ctx = { console };
  ctx.window = ctx;
  ctx.self = ctx;
  vm.createContext(ctx);
  for (const f of ['ide_lex.js', 'ide_sym.js', 'music_kit.js']) {
    vm.runInContext(fs.readFileSync(path.join(WEB_DIR, f), 'utf8'), ctx, { filename: f });
  }
  return ctx.EP.Music;
}

function loadFilterModules() {
  const fmPath = path.join(WEB_DIR, 'filter_modules.js');
  if (!fs.existsSync(fmPath)) return null;
  const ctx = { console };
  ctx.window = ctx;
  ctx.self = ctx;
  vm.createContext(ctx);
  vm.runInContext(fs.readFileSync(fmPath, 'utf8'), ctx, { filename: 'filter_modules.js' });
  const FM = ctx.EP && ctx.EP.FilterModules;
  if (!FM || !Array.isArray(FM.wasm)) return null;
  const modules = FM.wasm.map((m) => {
    const ab = new ArrayBuffer(m.words.length * 4);
    const dv = new DataView(ab);
    for (let i = 0; i < m.words.length; i++) dv.setUint32(i * 4, m.words[i], true);
    return new WebAssembly.Module(ab.slice(0, m.bytes));
  });
  return { names: FM.names, defaults: FM.defaults, modules };
}

// ---- Deterministic DSP building blocks matching console/native/pocket_audio_dsp.hpp ----
function makeNoiseBuffer(sr, seed = 0x45424d52) {
  const out = new Float32Array(sr);
  let a = seed >>> 0;
  for (let i = 0; i < sr; i++) {
    a = (a + 0x6d2b79f5) >>> 0;
    let t = Math.imul(a ^ (a >>> 15), 1 | a) >>> 0;
    t = ((t + (Math.imul(t ^ (t >>> 7), 61 | t) >>> 0)) ^ t) >>> 0;
    out[i] = ((t ^ (t >>> 14)) >>> 0) / 4294967296.0 * 2 - 1;
  }
  return out;
}

function ifftInPlace(re, im) {
  const n = re.length;
  for (let i = 0; i < n; i++) im[i] = -im[i];
  dsp.fft(re, im);
  for (let i = 0; i < n; i++) im[i] = -im[i];
}

function buildWaveTables(sr) {
  const size = sr <= 24000 ? 2048 : sr <= 88200 ? 4096 : 16384;
  const ranges = Math.floor(0.5 + 3 * Math.log2(size));
  const lowest = 0.5 * sr / (size / 2);
  const rateScale = size / sr;
  const half = size / 2;
  const data = new Float32Array(4 * ranges * size);
  const b = new Float64Array(half);
  const re = new Float64Array(size);
  const im = new Float64Array(size);

  for (let shape = 0; shape < 4; shape++) {
    let ncomp = half;
    b.fill(0);
    if (shape === 1) {
      ncomp = 33;
      for (let n = 1; n < 33; n++) b[n] = Math.fround((2.0 / (n * Math.PI)) * Math.sin(n * Math.PI * 0.25));
    } else {
      for (let n = 1; n < half; n++) {
        const pf = 2.0 / (n * Math.PI);
        if (shape === 0) b[n] = (n & 1) ? 2 * pf : 0;
        else if (shape === 2) b[n] = (n & 1) ? 2 * pf * pf * ((((n - 1) >> 1) & 1) ? -1 : 1) : 0;
        else if (shape === 3) b[n] = pf * ((n & 1) ? 1 : -1);
      }
    }
    let norm = 0.5;
    for (let r = 0; r < ranges; r++) {
      const np = Math.floor(Math.pow(2.0, -(r * 400.0) / 1200.0) * half);
      const keepTo = Math.min(ncomp, np + 1);
      re.fill(0);
      im.fill(0);
      for (let n = 1; n < keepTo && n < half; n++) {
        const bn = Math.fround(b[n]);
        im[n] = -bn;
        im[size - n] = bn;
      }
      ifftInPlace(re, im);
      const base = (shape * ranges + r) * size;
      if (r === 0) {
        let mx = 0;
        for (let k = 0; k < size; k++) {
          const av = Math.abs(Math.fround(re[k]));
          if (av > mx) mx = av;
        }
        if (mx > 0) norm = 1.0 / mx;
      }
      for (let k = 0; k < size; k++) data[base + k] = Math.fround(re[k]) * norm;
    }
  }
  return {
    size,
    mask: size - 1,
    ranges,
    lowest,
    rateScale,
    data,
    pitch(f) {
      const ratio = f > 0 ? f / lowest : 0.5;
      const p = 1 + Math.log2(ratio) * 3.0;
      return p < 0 ? 0 : p > ranges - 1 ? ranges - 1 : p;
    },
  };
}

function lowpassCoeffs(fcHz, sr, qDb = 1.0) {
  const fc = fcHz / (0.5 * sr);
  if (fc >= 1.0) return { b0: 1, b1: 0, b2: 0, a1: 0, a2: 0 };
  if (fc <= 0.0) return { b0: 0, b1: 0, b2: 0, a1: 0, a2: 0 };
  const res = Math.pow(10.0, qDb / 20.0);
  const w0 = Math.PI * fc;
  const alpha = Math.sin(w0) / (2 * res);
  const cw = Math.cos(w0);
  const beta = (1 - cw) / 2;
  const a0 = 1 + alpha;
  return { b0: beta / a0, b1: (2 * beta) / a0, b2: beta / a0, a1: (-2 * cw) / a0, a2: (1 - alpha) / a0 };
}

// 2nd-order Butterworth highpass at fcHz (handheld speaker roll-off simulation)
function highpass2(buf, fcHz, sr) {
  const w0 = (2 * Math.PI * fcHz) / sr;
  const cw = Math.cos(w0);
  const alpha = Math.sin(w0) / Math.SQRT2;
  const a0 = 1 + alpha;
  const b0 = ((1 + cw) / 2) / a0;
  const b1 = -(1 + cw) / a0;
  const b2 = b0;
  const a1 = (-2 * cw) / a0;
  const a2 = (1 - alpha) / a0;
  const out = new Float32Array(buf.length);
  let x1 = 0, x2 = 0, y1 = 0, y2 = 0;
  for (let i = 0; i < buf.length; i++) {
    const x = buf[i];
    const y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1; x1 = x; y2 = y1; y1 = y;
    out[i] = y;
  }
  return out;
}

// Chromium DynamicsCompressor port (matches pocket_audio_dsp.hpp::Compressor)
class Compressor {
  constructor(sr) {
    this.sr = sr;
    this.dbThreshold = -24;
    this.dbKnee = 30;
    this.ratio = 12;
    this.attack = 0.003;
    this.release = 0.25;
    this.linearThreshold = Compressor.db2lin(this.dbThreshold);
    this.slope = 1 / this.ratio;
    this.k = this.kAtSlope(this.slope);
    this.dbKneeThreshold = this.dbThreshold + this.dbKnee;
    this.kneeThreshold = Compressor.db2lin(this.dbKneeThreshold);
    this.dbYkneeThreshold = Compressor.lin2db(this.kneeCurve(this.kneeThreshold, this.k));
    this.postGain = Math.pow(1 / this.saturate(1, this.k), 0.6);
    this.attackFrames = Math.max(0.001, this.attack) * sr;
    const relFrames = sr * this.release;
    this.satReleaseFrames = 0.0025 * sr;
    const z1 = 0.09, z2 = 0.16, z3 = 0.42, z4 = 0.98;
    this.a = relFrames * z1;
    this.b = relFrames * (-1.5788320352845888 * z1 + 2.3305837032074286 * z2 - 0.9141194204840429 * z3 + 0.1623677525612032 * z4);
    this.c = relFrames * (0.5334142869106424 * z1 - 1.272736789213631 * z2 + 0.9258856042207512 * z3 - 0.18656310191776226 * z4);
    this.d = relFrames * (0.08783463138207234 * z1 - 0.1694162967925622 * z2 + 0.08588057951595272 * z3 - 0.00429891410546283 * z4);
    this.e = relFrames * (-0.042416883008123074 * z1 + 0.1115693827987602 * z2 - 0.09764676325265872 * z3 + 0.028494263462021576 * z4);
    this.satRateFloor = Compressor.db2lin(2.0 / this.satReleaseFrames) - 1;
    this.predelay = Math.min(1023, Math.floor(0.006 * sr));
    this.delay = new Float32Array(1024);
    this.read = 0;
    this.write = this.predelay;
    this.detectorAvg = 0;
    this.compGain = 1;
    this.maxAttackDiffDb = -1;
    this.scaledDesired = 1;
    this.envRate = 1;
    this.frame = 0;
  }
  static db2lin(db) { return Math.pow(10, 0.05 * db); }
  static lin2db(x) { return x > 0 ? 20 * Math.log10(x) : -1000; }
  kneeCurve(x, k) {
    if (x < this.linearThreshold) return x;
    return this.linearThreshold + (1 - Math.exp(-k * (x - this.linearThreshold))) / k;
  }
  saturate(x, k) {
    if (x < this.kneeThreshold) return this.kneeCurve(x, k);
    return Compressor.db2lin(this.dbYkneeThreshold + this.slope * (Compressor.lin2db(x) - this.dbKneeThreshold));
  }
  kAtSlope(desired) {
    const dbX = this.dbThreshold + this.dbKnee;
    const x = Compressor.db2lin(dbX);
    let x2 = 1, dbX2 = 0;
    if (!(x < this.linearThreshold)) { x2 = x * 1.001; dbX2 = Compressor.lin2db(x2); }
    let minK = 0.1, maxK = 10000, k = 5, slope = 1;
    for (let i = 0; i < 15; i++) {
      if (!(x < this.linearThreshold)) {
        const dbY = Compressor.lin2db(this.kneeCurve(x, k));
        const dbY2 = Compressor.lin2db(this.kneeCurve(x2, k));
        slope = (dbY2 - dbY) / (dbX2 - dbX);
      }
      if (slope < desired) maxK = k; else minK = k;
      k = Math.sqrt(minK * maxK);
    }
    return k;
  }
  beginDivision() {
    this.scaledDesired = Math.asin(this.detectorAvg) / (Math.PI * 0.5);
    const releasing = this.scaledDesired > this.compGain;
    let diff = this.scaledDesired === 0 ? (releasing ? -1 : 1) : Compressor.lin2db(this.compGain / this.scaledDesired);
    if (releasing) {
      this.maxAttackDiffDb = -1;
      if (!Number.isFinite(diff)) diff = -1;
      const x = 0.25 * (Math.max(-12, Math.min(0, diff)) + 12);
      const x2 = x * x;
      const frames = this.a + this.b * x + this.c * x2 + this.d * x2 * x + this.e * x2 * x2;
      this.envRate = Compressor.db2lin(5 / frames);
    } else {
      if (!Number.isFinite(diff)) diff = 1;
      if (this.maxAttackDiffDb === -1 || this.maxAttackDiffDb < diff) this.maxAttackDiffDb = diff;
      const eff = Math.max(0.5, this.maxAttackDiffDb);
      this.envRate = 1 - Math.pow(0.25 / eff, 1 / this.attackFrames);
    }
  }
  process(src) {
    const out = new Float32Array(src.length);
    for (let i = 0; i < src.length; i++) {
      const x = src[i];
      if ((this.frame & 31) === 0) this.beginDivision();
      this.frame++;
      this.delay[this.write] = x;
      const absIn = Math.abs(x);
      let att, rate;
      if (absIn < this.linearThreshold) {
        att = 1;
        rate = att > this.detectorAvg ? this.satRateFloor : 1;
      } else {
        const shaped = this.saturate(absIn, this.k);
        att = absIn <= 0.0001 ? 1 : shaped / absIn;
        const dbAtt = Math.max(2, -Compressor.lin2db(att));
        rate = att > this.detectorAvg ? Compressor.db2lin(dbAtt / this.satReleaseFrames) - 1 : 1;
      }
      this.detectorAvg += (att - this.detectorAvg) * rate;
      if (this.detectorAvg > 1 || !Number.isFinite(this.detectorAvg)) this.detectorAvg = 1;
      if (this.envRate < 1) this.compGain += (this.scaledDesired - this.compGain) * this.envRate;
      else {
        this.compGain *= this.envRate;
        if (this.compGain > 1) this.compGain = 1;
      }
      const warp = this.compGain === 1 ? 1 : Math.sin(Math.PI * 0.5 * this.compGain);
      const y = this.delay[this.read] * (this.postGain * warp);
      out[i] = y < -1 ? -1 : y > 1 ? 1 : y;
      this.read = (this.read + 1) & 1023;
      this.write = (this.write + 1) & 1023;
    }
    return out;
  }
}

// ---- Ember Lane Filter WASM runner (exact match to filter_worklet.js / pocket_filters.cpp) ----
class LaneFilterRunner {
  constructor(fm, sr, quality) {
    this.fm = fm;
    this.sr = sr;
    this.quality = quality ? 1 : 0;
    this.lanes = [0, 1, 2].map(() => ({
      script: -1,
      init: false,
      trig: 0,
      inst: [null, null, null, null],
      params: new Float32Array(N_PARAM),
      dead: [false, false, false, false],
    }));
  }
  getInst(laneIdx, s) {
    const L = this.lanes[laneIdx];
    if (L.inst[s]) return L.inst[s];
    if (L.dead[s]) return null;
    try {
      const mod = this.fm.modules[s];
      const imports = { ember: {} };
      for (const imp of WebAssembly.Module.imports(mod)) {
        const fn = { tan_f64: Math.tan, exp_f64: Math.exp, log_f64: Math.log }[imp.name];
        if (!fn) throw new Error(`unexpected import ${imp.name}`);
        imports.ember[imp.name] = fn;
      }
      const ex = new WebAssembly.Instance(mod, imports).exports;
      const ctx = ex.ember_ctx.value;
      const dv = new DataView(ex.memory.buffer);
      const set64 = (off, v) => dv.setBigInt64(ctx + off, BigInt(v), true);
      set64(0, this.sr);
      set64(16, 1);
      set64(24, 1);
      set64(48, 32);
      set64(80, N_PARAM);
      set64(96, 0);
      set64(112, 0);
      dv.setBigInt64(Number(dv.getBigInt64(ctx + 32, true)), BigInt(ex.ember_in.value), true);
      dv.setBigInt64(Number(dv.getBigInt64(ctx + 40, true)), BigInt(ex.ember_out.value), true);
      L.inst[s] = ex;
      return ex;
    } catch (_) {
      L.dead[s] = true;
      return null;
    }
  }
  start(laneIdx, fset, noteHz, retrigger) {
    if (laneIdx < 0 || laneIdx > 2 || !fset) return false;
    const ty = fset[0];
    if (ty < 1 || ty > 8) return false;
    const tm = K_FILTER_TYPES[ty];
    const L = this.lanes[laneIdx];
    const ex = this.getInst(laneIdx, tm[0]);
    if (!ex) return false;
    if (L.script !== tm[0] || !L.init) {
      L.script = tm[0];
      L.init = true;
      L.params.set(this.fm.defaults[tm[0]]);
    }
    const p = L.params;
    p[0] = Math.max(20, Math.min(20000, fset[1]));
    p[1] = Math.fround(Math.max(0, Math.min(15, fset[2])) / 15);
    p[2] = Math.fround(Math.max(0, Math.min(15, fset[5])) / 15);
    p[3] = tm[1];
    if (tm[2] >= 0) p[4] = tm[2];
    p[5] = this.quality;
    p[7] = 0;
    p[8] = 0;
    p[11] = Math.fround((Math.max(0, Math.min(15, fset[3])) * 6) / 15);
    p[12] = Math.max(1, Math.min(5000, fset[4]));
    p[13] = Math.fround(Math.max(0, Math.min(15, fset[6])) / 15);
    p[14] = noteHz;
    if (retrigger) {
      L.trig = L.trig >= 8388608 ? 1 : L.trig + 1;
    }
    p[15] = L.trig;
    return true;
  }
  process(laneIdx, buf, from, len) {
    const L = this.lanes[laneIdx];
    if (!L || L.script < 0 || len <= 0) return;
    const ex = L.inst[L.script];
    if (!ex || L.dead[L.script]) return;
    let pos = 0;
    while (pos < len) {
      const n = Math.min(FILTER_CHUNK, len - pos);
      const mem = ex.memory.buffer;
      new Float32Array(mem, ex.ember_params.value, N_PARAM).set(L.params);
      new Float32Array(mem, ex.ember_in.value, n).set(buf.subarray(from + pos, from + pos + n));
      try {
        ex.ember_block(n);
        buf.set(new Float32Array(ex.memory.buffer, ex.ember_out.value, n), from + pos);
      } catch (_) {
        L.dead[L.script] = true;
        return;
      }
      pos += n;
    }
  }
}

// ---- Envelope matching pocket_audio_dsp.hpp ----
function makeEnv(peak, ms, sr) {
  const d = Math.max(0.001, ms / 1000.0) * sr;
  const h = 0.7 * d;
  const a = 0.003 * sr;
  const emul = Math.pow(0.0001 / peak, 1.0 / (d - h));
  let stop = Math.ceil((d < a ? d + 0.02 * sr : d) - 1e-9);
  if (stop < 1) stop = 1;
  return { ext: false, hold: false, peak, d, h, a, e: 0, emul, inExp: false, stop };
}

function makeEnvExt(peak, fromVal, ms, hold, linMs, sr) {
  const d = Math.max(0.001, ms / 1000.0) * sr;
  const h = 0.7 * d;
  const linN = Math.min(linMs * 0.001 * sr, d);
  const holdEnd = d + 0.060 * sr;
  const relN = 0.030 * sr;
  let stop = Math.ceil((hold ? holdEnd + relN : d) - 1e-9);
  if (stop < 1) stop = 1;
  return { ext: true, hold, peak, from: fromVal, d, h, linN, holdEnd, relN, stop };
}

function nextEnv(env, t) {
  if (env.ext) {
    if (t < env.linN) return env.from + ((env.peak - env.from) * t) / env.linN;
    if (env.hold) {
      if (t < env.holdEnd) return env.peak;
      if (t < env.holdEnd + env.relN) return env.peak * Math.pow(0.0001 / env.peak, (t - env.holdEnd) / env.relN);
      return 0.0001;
    }
    if (t < env.h) return env.peak;
    if (t < env.d) return env.peak * Math.pow(0.0001 / env.peak, (t - env.h) / (env.d - env.h));
    return 0.0001;
  }
  if (env.h >= env.a) {
    if (t < env.a) return (env.peak * t) / env.a;
    if (t < env.h) return env.peak;
    if (t < env.d) {
      if (!env.inExp) {
        env.inExp = true;
        env.e = env.peak * Math.pow(0.0001 / env.peak, (t - env.h) / (env.d - env.h));
      } else {
        env.e *= env.emul;
      }
      return env.e;
    }
    return 0.0001;
  }
  if (t < env.h) return 0;
  if (env.d >= env.a) {
    if (t < env.a) return env.peak;
    if (t < env.d) return env.peak * Math.pow(0.0001 / env.peak, (t - env.a) / (env.d - env.a));
    return 0.0001;
  }
  if (t < env.d) return env.peak * Math.pow(0.0001 / env.peak, (t - env.h) / (env.d - env.h));
  if (t < env.a) return 0.0001 + ((env.peak - 0.0001) * (t - env.d)) / (env.a - env.d);
  return env.peak;
}

// ---- Render a tune section into per-lane PCM + mix ----
function renderSectionEvents(eventsByTick, totalTicks, shared, opts) {
  const sr = opts.rate;
  const tailFrames = Math.ceil(0.35 * sr);
  const bodyFrames = Math.ceil((totalTicks * sr) / 60);
  const totalFrames = bodyFrames + tailFrames;

  const laneBufs = [
    new Float32Array(totalFrames),
    new Float32Array(totalFrames),
    new Float32Array(totalFrames),
    new Float32Array(totalFrames),
  ];

  // Collect note starts sorted by frame offset
  const starts = [];
  for (const row of eventsByTick) {
    const startFrame = Math.floor((row.tick * sr + 59) / 60);
    for (const e of row.ev) {
      starts.push({ frame: startFrame, w: e[0], f0: e[1], f1: e[2], ms: e[3], vol: e[4], lane: e[5], filters: row.filters });
    }
  }

  const voices = new Array(K_MAX_VOICES).fill(null);
  let seq = 0;
  let tie = -1;
  let tieBorn = 0;

  const fltRunner = !opts.dry && shared.fm ? new LaneFilterRunner(shared.fm, sr, opts.fq) : null;
  const laneRinging = [false, false, false];
  const tb = shared.tables;
  const noise = shared.noise;
  const noiseLen = noise.length;

  function pickSlot() {
    for (let v = 0; v < K_MAX_VOICES; v++) {
      if (!voices[v] || !voices[v].active || voices[v].n >= voices[v].env.stop) return v;
    }
    let oldest = 0;
    for (let v = 1; v < K_MAX_VOICES; v++) {
      if (voices[v].born < voices[oldest].born) oldest = v;
    }
    return oldest;
  }

  function startNote(ev) {
    const vol = Math.max(0, Math.min(15, ev.vol));
    if (vol <= 0) return;
    const rawW = ev.w;
    let wave = rawW & K_WAVE_MASK;
    const hold = (rawW & K_HOLD) !== 0;
    const slide = (rawW & K_SLIDE) !== 0;
    const glideMs = (rawW >> K_GLIDE_SHIFT) & 1023;
    const f0 = Math.max(20, Math.min(20000, ev.f0));
    const f1 = Math.max(20, Math.min(20000, ev.f1));
    const ms = Math.max(1, Math.min(2000, ev.ms));
    const peak = Math.max(0.0002, (vol / 15.0) * 0.25);
    const fltLane = (rawW >> K_LANE_SHIFT) & K_LANE_MASK; // 1..3
    const dryW = (rawW >> K_DRY_SHIFT) & 7;
    const laneIdx = Math.max(0, Math.min(3, ev.lane));

    // Check if filter runs on this note
    let filtered = false;
    let fset = null;
    if (fltRunner && fltLane >= 1 && fltLane <= 3 && ev.filters && ev.filters.length >= 24) {
      const r = (fltLane - 1) * 8;
      if (ev.filters[r] >= 1 && ev.filters[r] <= 8) {
        fset = ev.filters.slice(r, r + 8);
        filtered = true;
      }
    }

    if ((hold || slide) && wave >= 0 && wave <= 3) {
      const glideFrames = slide ? glideMs * 0.001 * sr : 0;
      const cont =
        slide &&
        tie >= 0 &&
        voices[tie] &&
        voices[tie].active &&
        voices[tie].born === tieBorn &&
        voices[tie].wave === wave &&
        voices[tie].env.hold &&
        voices[tie].n < voices[tie].env.holdEnd;
      let slot;
      if (cont) {
        slot = tie;
        const vc = voices[slot];
        if (vc.filtered && filtered) fltRunner.start(fltLane - 1, fset, f1, false);
        vc.env = makeEnvExt(peak, vc.level, ms, hold, 5.0, sr);
        vc.n = 0;
        vc.d = vc.env.d;
      } else {
        slot = pickSlot();
        if (filtered) {
          filtered = fltRunner.start(fltLane - 1, fset, f1, true);
          if (filtered) laneRinging[fltLane - 1] = true;
        }
        const env = makeEnvExt(peak, 0, ms, hold, 3.0, sr);
        voices[slot] = {
          active: true,
          lane: laneIdx,
          fltLane: filtered ? fltLane - 1 : -1,
          filtered,
          wave,
          f0, f1, f: f0,
          fmul: 1, sweepEnd: env.d,
          pitch: tb.pitch(f0), pstep: 0,
          vri: 0, n: 0, d: env.d,
          env, level: 0, born: 0,
        };
      }
      const vc = voices[slot];
      vc.born = ++seq;
      vc.f0 = f0;
      vc.f1 = f1;
      if (!slide || f1 === f0) {
        vc.f = f0; vc.fmul = 1; vc.sweepEnd = vc.d; vc.pstep = 0;
      } else if (glideFrames < 1) {
        vc.f = f1; vc.fmul = 1; vc.sweepEnd = vc.d; vc.pstep = 0;
      } else {
        vc.f = f0;
        vc.fmul = Math.pow(f1 / f0, 1.0 / glideFrames);
        vc.sweepEnd = glideFrames;
        vc.pstep = 3.0 * Math.log2(vc.fmul);
      }
      vc.pitch = tb.pitch(vc.f);
      tie = hold ? slot : -1;
      tieBorn = vc.born;
      return;
    }

    const slot = pickSlot();
    if (filtered) {
      filtered = fltRunner.start(fltLane - 1, fset, f1, true);
      if (filtered) laneRinging[fltLane - 1] = true;
    }
    let usePeak = peak;
    if (!filtered && dryW > 0 && dryW <= 4) {
      wave = dryW - 1;
      usePeak = Math.max(0.0002, (((rawW >> K_DRY_VOL_SHIFT) & 15) / 15.0) * 0.25);
    }
    const env = makeEnv(usePeak, ms, sr);
    const vc = {
      active: true,
      lane: laneIdx,
      fltLane: filtered ? fltLane - 1 : -1,
      filtered,
      wave,
      f0, f1, f: f0,
      fmul: 1, sweepEnd: env.d,
      pitch: 0, pstep: 0,
      vri: 0, n: 0, d: env.d,
      env, level: 0, born: ++seq,
      rate: 1, bq: null, x1: 0, x2: 0, y1: 0, y2: 0,
    };
    if (wave === 4) {
      vc.bq = lowpassCoeffs(Math.min(f0 * 6.0, 12000.0), sr, 1.0);
      vc.rate = Math.min(4.0, Math.max(0.05, f0 / 440.0));
    } else {
      vc.fmul = f1 === f0 ? 1.0 : Math.pow(f1 / f0, 1.0 / env.d);
      vc.pitch = tb.pitch(f0);
      vc.pstep = f1 === f0 ? 0.0 : 3.0 * Math.log2(vc.fmul);
    }
    voices[slot] = vc;
  }

  function renderSegment(from, to) {
    if (to <= from) return;
    const len = to - from;
    const td = tb.data;
    const sz = tb.size;
    const mask = tb.mask;
    const ranges = tb.ranges;
    const rscale = tb.rateScale;
    const halfSr = 0.5 * sr;

    for (let v = 0; v < K_MAX_VOICES; v++) {
      const vc = voices[v];
      if (!vc || !vc.active) continue;
      const out = laneBufs[vc.lane];
      const env = vc.env;
      const stop = env.stop;
      if (vc.wave === 4) {
        const bq = vc.bq;
        const b0 = bq.b0, b1 = bq.b1, b2 = bq.b2, a1 = bq.a1, a2 = bq.a2;
        const f0 = vc.f0, f1 = vc.f1, d = vc.d;
        const fRatio = f1 === f0 ? 1 : Math.min(4, Math.max(0.05, f1 / 440)) / Math.min(4, Math.max(0.05, f0 / 440));
        const r0 = Math.min(4, Math.max(0.05, f0 / 440));
        const r1 = Math.min(4, Math.max(0.05, f1 / 440));
        for (let i = from; i < to; i++) {
          if (vc.n >= stop) { vc.active = false; break; }
          if ((vc.n & 127) === 0) {
            if (f1 === f0) vc.rate = r0;
            else if (vc.n >= d) vc.rate = r1;
            else vc.rate = r0 * Math.pow(fRatio, vc.n / d);
          }
          const i0 = vc.vri | 0;
          const fr = vc.vri - i0;
          const i1 = i0 + 1 >= noiseLen ? 0 : i0 + 1;
          const xin = (1 - fr) * noise[i0] + fr * noise[i1];
          vc.vri += vc.rate;
          if (vc.vri >= noiseLen) vc.vri -= noiseLen;
          const y = b0 * xin + b1 * vc.x1 + b2 * vc.x2 - a1 * vc.y1 - a2 * vc.y2;
          vc.x2 = vc.x1; vc.x1 = xin; vc.y2 = vc.y1; vc.y1 = y;
          const ev = nextEnv(env, vc.n++);
          vc.level = ev;
          out[i] += y * ev;
        }
      } else {
        const shape = vc.wave >= 1 && vc.wave <= 3 ? vc.wave : 0;
        const sOff = shape * ranges * sz;
        for (let i = from; i < to; i++) {
          if (vc.n >= stop) { vc.active = false; break; }
          const p = vc.pitch < 0 ? 0 : vc.pitch > ranges - 1 ? ranges - 1 : vc.pitch;
          const r1 = p | 0;
          const r2 = r1 < ranges - 1 ? r1 + 1 : r1;
          const tf = p - r1;
          const hiOff = sOff + r1 * sz;
          const loOff = sOff + r2 * sz;
          const i0raw = vc.vri | 0;
          const fr = vc.vri - i0raw;
          const i0 = i0raw & mask;
          const i1 = (i0raw + 1) & mask;
          const sh = (1 - fr) * td[hiOff + i0] + fr * td[hiOff + i1];
          const sl = (1 - fr) * td[loOff + i0] + fr * td[loOff + i1];
          const x = (1 - tf) * sh + tf * sl;
          const inc = (vc.f < halfSr ? vc.f : halfSr) * rscale;
          vc.vri += inc;
          if (vc.vri >= sz) vc.vri -= Math.floor(vc.vri / sz) * sz;
          if (vc.fmul !== 1.0) {
            if (vc.n + 1 >= vc.sweepEnd) {
              vc.f = vc.f1;
              vc.pitch = tb.pitch(vc.f1);
              vc.fmul = 1.0;
            } else {
              vc.f *= vc.fmul;
              vc.pitch += vc.pstep;
            }
          }
          const ev = nextEnv(env, vc.n++);
          vc.level = ev;
          out[i] += x * ev;
        }
      }
    }

    // Run each ringing lane's Ember WASM filter on this exact sample segment
    if (fltRunner) {
      for (let l = 0; l < 3; l++) {
        if (laneRinging[l]) fltRunner.process(l, laneBufs[l], from, len);
      }
    }
  }

  let cur = 0;
  let si = 0;
  while (si < starts.length) {
    const f = starts[si].frame;
    if (f >= totalFrames) break;
    if (f > cur) {
      renderSegment(cur, f);
      cur = f;
    }
    while (si < starts.length && starts[si].frame <= cur) {
      startNote(starts[si]);
      si++;
    }
  }
  renderSegment(cur, totalFrames);

  // Apply master gain (exact linear lane decomposition: sum(rawLanes) === rawMix)
  const rawMix = new Float32Array(bodyFrames);
  const rawLanes = laneBufs.map((buf) => {
    const out = new Float32Array(bodyFrames);
    for (let i = 0; i < bodyFrames; i++) {
      const y = buf[i] * K_MASTER;
      out[i] = y;
      rawMix[i] += y;
    }
    return out;
  });

  const outMix = opts.noComp ? rawMix : new Compressor(sr).process(rawMix);
  return { rawLanes, rawMix, outMix, bodyFrames, filtersUsed: laneRinging.map((r, l) => r && fltRunner ? fltRunner.lanes[l].script : -1) };
}

// ---- Extract all tunes from shipped carts ----
function extractTunes(M, opts) {
  const files = fs.readdirSync(opts.cartsDir).filter((f) => f.endsWith('.ember')).sort();
  const tunes = [];
  const errors = [];
  const re = /(music_cue\s*\(\s*)?r"""(tune\s[\s\S]*?)"""/g;

  for (const file of files) {
    const cart = file.replace(/\.ember$/, '');
    if (opts.carts.length && !opts.carts.includes(cart)) continue;
    const src = require('../console/tests/cart_text.cjs').readCartFile(path.join(opts.cartsDir, file));
    const seen = new Set();
    let m;
    re.lastIndex = 0;
    while ((m = re.exec(src))) {
      const isCue = !!m[1];
      const text = m[2];
      const r = M.parseText(text);
      if (r.error) {
        errors.push({ cart, error: r.error, snippet: text.split('\n')[0].slice(0, 60) });
        continue;
      }
      const tune = r.tune;
      if (seen.has(tune.name)) continue;
      seen.add(tune.name);
      if (opts.tunes.length && !opts.tunes.includes(tune.name)) continue;
      tunes.push({ cart, name: tune.name, isCue, tune });
    }
  }
  return { tunes, errors };
}

// ---- Sequence one section of a tune using the exact JS twin ----
function sequenceSection(M, tune, secIdx, barsOverride) {
  const sec = secIdx === 0 ? null : tune.sections[secIdx - 1];
  const secName = sec ? sec.name : 'main';
  const sv = sec || tune;
  const bars = barsOverride > 0 ? barsOverride : sv.chords.length;
  const tps = sv.tps || tune.tps;
  const totalTicks = bars * 16 * tps;

  // Build a clean clone without order auto-switching so we measure this exact section cleanly
  const work = JSON.parse(JSON.stringify(tune));
  delete work.order;
  const P = M.createVaryPlayer();
  P.volume(15);
  // Prime on tick 0 if alt section: call section(work, secName, false) right after first init
  if (secIdx > 0) P.section(work, secName, false);

  const eventsByTick = [];
  for (let t = 0; t < totalTicks; t++) {
    const ev = P.call(t + 1, work);
    if (ev.length > 0) {
      eventsByTick.push({ tick: t, ev, filters: P.filters(true) });
    }
  }
  const bassWaveNames = ['square', 'pulse', 'triangle', 'saw'];
  const bw = sec && sec.bw !== undefined ? sec.bw : (tune.bw !== undefined ? tune.bw : 2);
  const bv = sec && sec.bv !== undefined ? sec.bv : (tune.bv !== undefined ? tune.bv : 10);
  const lw = sv.lw !== undefined ? sv.lw : tune.lw;
  const lv = sv.lv !== undefined ? sv.lv : tune.lv;
  const flt = sec && sec.flt ? sec.flt : tune.flt;
  const bassFlt = flt && flt[1] ? flt[1] : null;
  const fltTypeNames = ['', 'howl', 'howl_hp', 'howl_late', 'cascade', 'cascade12', 'prism', 'prism_bp', 'squelch'];

  return {
    secName,
    bars,
    tps,
    bpm: Math.round(900 / tps),
    totalTicks,
    eventsByTick,
    meta: {
      lw: bassWaveNames[lw] || 'square',
      lv,
      bw: bassWaveNames[bw] || 'triangle',
      bv,
      bassFilter: bassFlt && bassFlt.type
        ? `${fltTypeNames[bassFlt.type]}(cut=${bassFlt.cut},res=${bassFlt.res},env=${bassFlt.env},dec=${bassFlt.dec},drv=${bassFlt.drive})`
        : 'none',
      hasFilter: !!(flt && flt.some(f => f && f.type > 0)),
    },
  };
}

// ---- Spectral & loudness measurements ----
function aWeightDb(f) {
  if (f <= 0) return -200;
  const f2 = f * f;
  const c1 = 12194 * 12194;
  const ra = (c1 * f2 * f2) / ((f2 + 20.6 * 20.6) * Math.sqrt((f2 + 107.7 * 107.7) * (f2 + 737.9 * 737.9)) * (f2 + c1));
  return 20 * Math.log10(ra) + 2.0;
}

function aLevelDb(P, sr, nfft) {
  const df = sr / nfft;
  let s = 0;
  for (let k = 1; k < P.length; k++) {
    s += P[k] * Math.pow(10, aWeightDb(k * df) / 10);
  }
  return dsp.dbp(s);
}

function bandShares(P, sr, nfft) {
  const df = sr / nfft;
  let low = 0, lowMid = 0, mid = 0, high = 0, total = 0;
  for (let k = 0; k < P.length; k++) {
    const f = k * df;
    const p = P[k];
    total += p;
    if (f < 200) low += p;
    else if (f < 2000) {
      mid += p;
      if (f < 500) lowMid += p;
    } else {
      high += p;
    }
  }
  const safe = total > 0 ? total : 1;
  return {
    total,
    low, lowMid, mid, high,
    lowPct: (100 * low) / safe,
    lowMidPct: (100 * lowMid) / safe,
    midPct: (100 * mid) / safe,
    highPct: (100 * high) / safe,
  };
}

function round1(x) { return Number.isFinite(x) ? Math.round(x * 10) / 10 : -300; }
function round2(x) { return Number.isFinite(x) ? Math.round(x * 100) / 100 : -300; }

function analyzeRender(rendered, sr) {
  const { rawLanes, rawMix, outMix, bodyFrames } = rendered;
  const nfft = sr <= 24000 ? 2048 : 4096;
  const rmsMix = dsp.rms(outMix, 0, bodyFrames);
  const peakMix = dsp.peak(outMix, 0, bodyFrames);
  const rmsDb = dsp.db(rmsMix);
  const peakDb = dsp.db(peakMix);
  const crestDb = peakDb - rmsDb;

  const Pmix = dsp.welch(outMix, 0, bodyFrames, nfft);
  const mixBands = bandShares(Pmix, sr, nfft);
  const mixDba = aLevelDb(Pmix, sr, nfft);

  // Per-lane raw stats + spectral decomposition
  const lanes = {};
  const laneP = [];
  const laneE = [];
  const laneDba = [];
  let sumLaneE = 0;
  for (let l = 0; l < 4; l++) {
    const buf = rawLanes[l];
    const r = dsp.rms(buf, 0, bodyFrames);
    const e = r * r;
    const p = dsp.welch(buf, 0, bodyFrames, nfft);
    const bs = bandShares(p, sr, nfft);
    const dba = aLevelDb(p, sr, nfft);
    laneP.push(p);
    laneE.push(e);
    laneDba.push(dba);
    sumLaneE += e;
    lanes[LANE_NAMES[l]] = {
      rmsDb: round1(dsp.db(r)),
      dba: round1(dba),
      lowPct: round1(bs.lowPct),
      lowMidPct: round1(bs.lowMidPct),
      midPct: round1(bs.midPct),
      highPct: round1(bs.highPct),
      _rawE: e,
      _bs: bs,
    };
  }
  for (let l = 0; l < 4; l++) {
    lanes[LANE_NAMES[l]].sharePct = round1(sumLaneE > 0 ? (100 * laneE[l]) / sumLaneE : 0);
  }

  // Handheld speaker simulation (200 Hz 2nd-order Butterworth HPF)
  const bassBuf = rawLanes[1];
  const otherBuf = new Float32Array(bodyFrames);
  for (let i = 0; i < bodyFrames; i++) otherBuf[i] = rawLanes[0][i] + rawLanes[2][i] + rawLanes[3][i];

  const bassHp = highpass2(bassBuf, 200, sr);
  const mixHp = highpass2(rawMix, 200, sr);
  const bassHpRms = dsp.rms(bassHp, 0, bodyFrames);
  const mixHpRms = dsp.rms(mixHp, 0, bodyFrames);
  const bassHp200Db = bassHpRms > 0 && mixHpRms > 0 ? dsp.db(bassHpRms / mixHpRms) : -60;
  const bassHp200SharePct = mixHpRms > 0 ? (100 * (bassHpRms * bassHpRms)) / (mixHpRms * mixHpRms) : 0;

  // Raw + perceptual (A-weighted) ratios
  const rawMixRms = dsp.rms(rawMix, 0, bodyFrames);
  const bassRms = dsp.rms(bassBuf, 0, bodyFrames);
  const leadRms = dsp.rms(rawLanes[0], 0, bodyFrames);
  const hasBass = bassRms > 1e-5;
  const hasLead = leadRms > 1e-5;

  const Pother = dsp.welch(otherBuf, 0, bodyFrames, nfft);
  const PrawMix = dsp.welch(rawMix, 0, bodyFrames, nfft);
  const rawMixDba = aLevelDb(PrawMix, sr, nfft);

  const bassVsMixDb = hasBass && rawMixRms > 0 ? dsp.db(bassRms / rawMixRms) : -60;
  const bassVsLeadDb = hasBass && hasLead ? dsp.db(bassRms / leadRms) : hasBass ? 40 : -60;
  const bassVsMixDba = hasBass ? laneDba[1] - rawMixDba : -60;
  const bassVsLeadDba = hasBass && hasLead ? laneDba[1] - laneDba[0] : hasBass ? 40 : -60;

  // Bass overtone share (>= 200 Hz)
  const bassBs = lanes.bass._bs;
  const bassOvertonePct = hasBass ? Math.max(0, 100 - bassBs.lowPct) : 0;

  // Bass masking across 1/3-octave bands 50 Hz .. 1.6 kHz (weighted by bass band power)
  const bBass = dsp.bands(laneP[1], sr, nfft);
  const bOther = dsp.bands(Pother, sr, nfft);
  let bassBandSum = 0;
  let maskedSum = 0;
  for (let b = 0; b < dsp.BANDS.length; b++) {
    const fc = dsp.BANDS[b];
    if (fc < 50 || fc > 1600) continue;
    const eb = bBass[b];
    const eo = bOther[b];
    bassBandSum += eb;
    if (eb > 0 && eo > eb) maskedSum += eb;
  }
  const maskFrac = hasBass && bassBandSum > 0 ? maskedSum / bassBandSum : 1;

  // Critical handheld-speaker low-mid (200-500 Hz) clash: other / bass
  const otherBs = bandShares(Pother, sr, nfft);
  const lowMidClashDb =
    hasBass && bassBs.lowMid > 1e-12
      ? dsp.dbp(Math.max(1e-12, otherBs.lowMid) / bassBs.lowMid)
      : hasBass
        ? 40
        : 60;

  // Strip private fields
  for (const name of LANE_NAMES) {
    delete lanes[name]._rawE;
    delete lanes[name]._bs;
  }

  // Actionable notes + imbalance score (higher = worse bass audibility / handheld translation / masking)
  const notes = [];
  let score = 0;
  if (!hasBass) {
    notes.push('no-bass');
  } else {
    // Perceived bass loudness in mix (A-weighted)
    if (bassVsMixDba < -10) {
      notes.push('bass-quiet-dBA');
      score += Math.min(35, (-10 - bassVsMixDba) * 4.0);
    } else if (bassVsMixDba < -8) {
      notes.push('bass-soft-dBA');
      score += (-8 - bassVsMixDba) * 3.0;
    }
    // Handheld speaker survival (>200 Hz HPF relative to full HPF mix)
    if (bassHp200Db < -10) {
      notes.push('weak>200Hz');
      score += Math.min(30, (-10 - bassHp200Db) * 3.5);
    } else if (bassHp200Db < -6) {
      notes.push('thin>200Hz');
      score += (-6 - bassHp200Db) * 2.5;
    }
    // Overtones check: sub-heavy bass (<15% energy above 200 Hz) vanishes on small speakers
    if (bassOvertonePct < 10) {
      notes.push('sub-only(<10%>200)');
      score += 22;
    } else if (bassOvertonePct < 20) {
      notes.push('low-overtones');
      score += 10;
    }
    // Spectral masking & 200-500 Hz clash
    if (maskFrac >= 0.5) {
      notes.push('heavily-masked');
      score += 20;
    } else if (maskFrac >= 0.25) {
      notes.push('masked');
      score += 10;
    }
    if (lowMidClashDb > 10) {
      notes.push('low-mid-clash');
      score += Math.min(20, (lowMidClashDb - 10) * 1.5);
    }
    // Lead/arp/drums dominance in perceptual loudness (dBA)
    if (hasLead && bassVsLeadDba < -7) {
      notes.push('lead-buries-bass');
      score += Math.min(20, (-7 - bassVsLeadDba) * 2.5);
    }
  }
  if (mixBands.lowPct < 25) {
    notes.push('thin-low');
    score += 10;
  } else if (mixBands.lowPct > 75) {
    notes.push('boomy');
    score += 8;
  }
  if (mixBands.highPct > 30) notes.push('bright');

  return {
    durationS: round2(bodyFrames / sr),
    lowPct: round1(mixBands.lowPct),
    lowMidPct: round1(mixBands.lowMidPct),
    midPct: round1(mixBands.midPct),
    highPct: round1(mixBands.highPct),
    rmsDb: round1(rmsDb),
    mixDba: round1(mixDba),
    peakDb: round1(peakDb),
    crestDb: round1(crestDb),
    hasBass,
    bassSharePct: lanes.bass.sharePct,
    bassVsMixDb: round1(bassVsMixDb),
    bassVsLeadDb: round1(bassVsLeadDb),
    bassVsMixDba: round1(bassVsMixDba),
    bassVsLeadDba: round1(bassVsLeadDba),
    bassOvertonePct: round1(bassOvertonePct),
    bassHp200Db: round1(bassHp200Db),
    bassHp200SharePct: round1(bassHp200SharePct),
    maskFrac: round2(maskFrac),
    lowMidClashDb: round1(lowMidClashDb),
    score: round1(score),
    notes,
    lanes,
  };
}

// ---- Formatting ----
function pad(s, w, right = false) {
  const str = String(s);
  if (str.length >= w) return str;
  return right ? ' '.repeat(w - str.length) + str : str + ' '.repeat(w - str.length);
}

function sortRows(rows, key) {
  const copy = rows.slice();
  const cmp = {
    score: (a, b) => b.score - a.score || a.bassVsMixDba - b.bassVsMixDba,
    low: (a, b) => a.lowPct - b.lowPct,
    bass: (a, b) => a.bassVsMixDba - b.bassVsMixDba,
    hp200: (a, b) => a.bassHp200Db - b.bassHp200Db,
    over: (a, b) => a.bassOvertonePct - b.bassOvertonePct,
    mask: (a, b) => b.maskFrac - a.maskFrac || b.lowMidClashDb - a.lowMidClashDb,
    clash: (a, b) => b.lowMidClashDb - a.lowMidClashDb,
    crest: (a, b) => b.crestDb - a.crestDb,
    rms: (a, b) => a.rmsDb - b.rmsDb,
    name: (a, b) => `${a.cart}:${a.tune}:${a.section}`.localeCompare(`${b.cart}:${b.tune}:${b.section}`),
  }[key];
  if (!cmp) {
    console.error(`unknown --sort key: ${key}`);
    process.exit(2);
  }
  return copy.sort(cmp);
}

function formatTable(rows) {
  const header = [
    pad('cart/tune/sec', 30),
    pad('low%', 5, true),
    pad('mid%', 5, true),
    pad('hi%', 5, true),
    pad('rms', 6, true),
    pad('crst', 5, true),
    pad('b/mixA', 6, true),
    pad('hp200', 6, true),
    pad('b>200', 5, true),
    pad('mask', 5, true),
    pad('clsh', 5, true),
    pad('scr', 5, true),
    'bass & filter / notes',
  ].join(' ');
  const sep = '-'.repeat(header.length + 14);
  const lines = [header, sep];
  for (const r of rows) {
    const id = `${r.cart}/${r.tune}:${r.section}`.slice(0, 30);
    const fltShort = r.meta.hasFilter ? ` ${r.meta.bassFilter}` : '';
    const noteStr = r.notes.length ? ` [${r.notes.join(', ')}]` : '';
    lines.push([
      pad(id, 30),
      pad(r.lowPct.toFixed(1), 5, true),
      pad(r.midPct.toFixed(1), 5, true),
      pad(r.highPct.toFixed(1), 5, true),
      pad(r.rmsDb.toFixed(1), 6, true),
      pad(r.crestDb.toFixed(1), 5, true),
      pad(r.bassVsMixDba.toFixed(1), 6, true),
      pad(r.bassHp200Db.toFixed(1), 6, true),
      pad(r.bassOvertonePct.toFixed(0) + '%', 5, true),
      pad(r.maskFrac.toFixed(2), 5, true),
      pad(r.lowMidClashDb.toFixed(1), 5, true),
      pad(r.score.toFixed(1), 5, true),
      `${r.meta.bw}:${r.meta.bv}${fltShort}${noteStr}`,
    ].join(' '));
  }
  return lines.join('\n');
}

function formatMarkdown(report) {
  const { meta, rows, errors } = report;
  const out = [];
  out.push('# Music Balance Report (S2)');
  out.push('');
  out.push(`- Engine: JS twin synth matching \`pocket_audio_dsp.hpp\` + real \`filter_modules.js\` WASM filters (${meta.dry ? 'dry/filters off' : `fq=${meta.fq}`}, ${meta.noComp ? 'no comp' : 'Chromium DynamicsCompressor'}, ${meta.rate} Hz)`);
  out.push(`- Analyzed: **${rows.length}** sections across **${meta.tuneCount}** tunes in **${meta.cartCount}** carts`);
  out.push('- Columns: `b/mixA` = A-weighted bass vs full mix (dBA); `hp200` = bass vs mix after 200 Hz Butterworth HPF (handheld speaker sim); `b>200%` = % of bass energy >= 200 Hz (overtones); `mask` = bass-energy-weighted fraction of 1/3-oct bands 50 Hz–1.6 kHz exceeded by lead+arp+drums; `clsh` = (other - bass) dB in 200–500 Hz.');
  if (errors.length) {
    out.push(`- Parse warnings: ${errors.map(e => `\`${e.cart}\`: ${e.error}`).join('; ')}`);
  }
  out.push('');
  out.push('| Cart / Tune / Section | Low% | Mid% | Hi% | RMS dB | Crest | b/mixA | HP200 dB | b>200% | Mask | Clash dB | Score | Bass & Notes |');
  out.push('|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|');
  for (const r of rows) {
    const flt = r.meta.hasFilter ? ` \`${r.meta.bassFilter}\`` : '';
    const notes = r.notes.length ? ` ${r.notes.join(', ')}` : '';
    out.push(`| \`${r.cart}/${r.tune}:${r.section}\` | ${r.lowPct.toFixed(1)} | ${r.midPct.toFixed(1)} | ${r.highPct.toFixed(1)} | ${r.rmsDb.toFixed(1)} | ${r.crestDb.toFixed(1)} | ${r.bassVsMixDba.toFixed(1)} | ${r.bassHp200Db.toFixed(1)} | ${r.bassOvertonePct.toFixed(1)} | ${r.maskFrac.toFixed(2)} | ${r.lowMidClashDb.toFixed(1)} | ${r.score.toFixed(1)} | \`${r.meta.bw}:${r.meta.bv}\`${flt}${notes} |`);
  }
  out.push('');
  return out.join('\n');
}

// ---- Main ----
function analyzeAll(opts) {
  const M = loadMusicKit();
  const fm = opts.dry ? null : loadFilterModules();
  const shared = {
    tables: buildWaveTables(opts.rate),
    noise: makeNoiseBuffer(opts.rate),
    fm,
  };
  const { tunes, errors } = extractTunes(M, opts);
  const rows = [];
  const cartsSet = new Set();

  for (const item of tunes) {
    if (item.isCue && !opts.includeCues) continue;
    cartsSet.add(item.cart);
    const secCount = 1 + (item.tune.sections ? item.tune.sections.length : 0);
    for (let si = 0; si < secCount; si++) {
      const seq = sequenceSection(M, item.tune, si, opts.bars);
      const rendered = renderSectionEvents(seq.eventsByTick, seq.totalTicks, shared, opts);
      const metrics = analyzeRender(rendered, opts.rate);
      rows.push(Object.assign({
        cart: item.cart,
        tune: item.name,
        section: seq.secName,
        isCue: item.isCue,
        bars: seq.bars,
        bpm: seq.bpm,
        tps: seq.tps,
        meta: seq.meta,
      }, metrics));
    }
  }

  const sorted = sortRows(rows, opts.sort);
  return {
    meta: {
      engine: 'js-twin-pocket-audio-dsp+filter-modules-wasm',
      rate: opts.rate,
      fq: opts.fq,
      dry: opts.dry,
      noComp: opts.noComp,
      cartCount: cartsSet.size,
      tuneCount: new Set(rows.map(r => `${r.cart}/${r.tune}`)).size,
      sectionCount: rows.length,
      sort: opts.sort,
    },
    errors,
    rows: sorted,
  };
}

function main() {
  const opts = parseArgs(process.argv.slice(2));
  const report = analyzeAll(opts);
  if (opts.json) {
    fs.mkdirSync(path.dirname(path.resolve(opts.json)), { recursive: true });
    fs.writeFileSync(opts.json, JSON.stringify(report, null, 2) + '\n');
  }
  if (opts.md) {
    fs.mkdirSync(path.dirname(path.resolve(opts.md)), { recursive: true });
    fs.writeFileSync(opts.md, formatMarkdown(report));
  }
  if (!opts.quiet) {
    const shown = opts.limit > 0 ? report.rows.slice(0, opts.limit) : report.rows;
    console.log(
      `music_balance: ${report.rows.length} sections (${report.meta.tuneCount} tunes, ${report.meta.cartCount} carts) ` +
      `| ${opts.rate} Hz | ${opts.dry ? 'dry (filters off)' : `real WASM filters fq=${opts.fq}`} | ${opts.noComp ? 'no comp' : 'Chromium comp'} | sort=${opts.sort}` +
      (opts.limit > 0 && opts.limit < report.rows.length ? ` | top ${opts.limit}` : '')
    );
    if (report.errors.length) {
      for (const e of report.errors) console.log(`  WARN parse ${e.cart}: ${e.error}`);
    }
    console.log('');
    console.log(formatTable(shown));
  }
}

if (require.main === module) main();

module.exports = { analyzeAll, loadMusicKit, loadFilterModules, buildWaveTables, makeNoiseBuffer, renderSectionEvents, analyzeRender, sequenceSection, extractTunes, highpass2, Compressor };
