#!/usr/bin/env node
// audio_test.cjs <REPO> [module.js]            the pinned node calls of web/console/audio.js (plan_MUSIC_KIT 5.4)
// audio_test.cjs --voices <dump> ... [--accept <file>] [--repo <REPO>]   the voice report of console_run --audio dumps
//
// The real audio.js runs in a vm context against fake_audio.cjs, a recording AudioContext that folds every node
// call into a hash and a line count. Pinned here, on the file as it is: the hashes of the six presets played
// through the twin (music_kit.js) and of both games' own sound effects (from the module), and the harness check
// that reproduces the steal counts of the synth design's probe F. The clock model is pinned too: a run feeds
// ticks t = 1..T with K ticks per drain; before tick t's records are played the clock moves to
// floor((t - 1) / K) * K / 60 and every source whose stop time has passed gets its onended (audio.js's own
// killVoice); the clock never moves inside a drain; the load window (t = 0) is played at time 0 first.
// Time is never a verdict. The last line before PASS or FAIL is the heap in use, which must stay under 512 MB.
'use strict';
const fs = require('fs');
const path = require('path');
const vm = require('vm');
const F = require('./fake_audio.cjs');

const argv = process.argv.slice(2);
const T0 = Date.now();
const voicesMode = argv.includes('--voices');
const printPins = argv.includes('--print-pins');
let REPO = null;
if (voicesMode) {
  const ri = argv.indexOf('--repo');
  REPO = ri >= 0 ? path.resolve(argv[ri + 1]) : path.resolve(__dirname, '..', '..');
} else {
  const pos = argv.filter((a) => a !== '--print-pins');
  if (pos.length < 1) {
    console.error('usage: audio_test.cjs <REPO> [module.js] | audio_test.cjs --voices <dump> ... [--accept <file>] [--repo <REPO>]');
    process.exit(2);
  }
  REPO = path.resolve(pos[0]);
}
const WEB = path.join(REPO, 'web', 'console');
const AUDIO_JS = path.join(WEB, 'audio.js');

let failures = 0;
function ok(name, extra) { console.log('ok ' + name + (extra ? ' ' + extra : '')); }
function fail(name, detail) { failures++; const d = String(detail); console.log('FAIL ' + name + ': ' + (d.length > 900 ? d.slice(0, 900) + ' ...[cut]' : d)); }
async function section(name, fn) {
  try { const r = await fn(); ok(name, typeof r === 'string' ? r : ''); }
  catch (e) { fail(name, (e && e.message) || String(e)); }
}
function assert(c, what) { if (!c) throw new Error(what); }
const hex8 = (v) => (v >>> 0).toString(16).padStart(8, '0');
function fnv1a(s) {
  let h = 2166136261 >>> 0;
  for (let i = 0; i < s.length; i++) { h ^= s.charCodeAt(i) & 255; h = Math.imul(h, 16777619) >>> 0; }
  return h >>> 0;
}

// ---------------------------------------------------------------------------------------------------------------
// the session: one audio.js, one fake context, one clock, the record classes and the steal table
// ---------------------------------------------------------------------------------------------------------------
const PAIRS = ['C<-M', 'M<-C', 'C<-C', 'M<-M'];   // victim <- stealer
function session(K, unlock, opts) {
  const env = F.makeEnv();
  const audio = F.loadAudio(AUDIO_JS, env, opts || null, unlock);
  let cls = new Uint8Array(1024);          // class of the n-th source created: 1 cart, 2 music
  const tab = {};
  for (const p of PAIRS) tab[p] = { all: 0, audible: 0, ticks: [] };
  let curTick = 0, maxSounding = 0, played = 0;
  env.onSteal = function (victim, stealer, audible) {
    const p = (cls[victim] === 2 ? 'M' : 'C') + '<-' + (cls[stealer] === 2 ? 'M' : 'C');
    const e = tab[p];
    e.all++;
    if (audible) e.audible++;
    if (e.ticks.length < 200) e.ticks.push(curTick);
  };
  // drain(t, recs, kinds): the clock for tick t, then t's records as one Int32Array. kinds is a string with the
  // class ('C' cart or 'M' music) of each record, or one letter for all of them (none: music).
  function drain(t, recs, kinds) {
    curTick = t;
    env.advance(t >= 1 ? Math.floor((t - 1) / K) * K / 60 : 0);
    const n = recs ? recs.length / 5 : 0;
    if (n === 0) return;
    const base = env.created;
    while (cls.length < base + n) { const c = new Uint8Array(cls.length * 2); c.set(cls); cls = c; }
    const one = typeof kinds === 'string' && kinds.length === 1;
    for (let j = 0; j < n; j++) cls[base + j] = (one ? kinds : (kinds ? kinds[j] : 'M')) === 'C' ? 1 : 2;
    // the frame (option A) is always passed, as the page does when the option is on; audio.js ignores it while its option
    // is off, and that is part of what the sections below pin
    audio.play(recs instanceof Int32Array ? recs : Int32Array.from(recs), t >= 1 ? t : undefined);
    played += n;
    const s = env.sounding();
    if (s > maxSounding) maxSounding = s;
  }
  return { env, audio, drain, tab, get maxSounding() { return maxSounding; }, get played() { return played; },
    steals() { return env.steals; } };
}
function stealLine(tab) {
  return PAIRS.map((p) => p + ' ' + tab[p].all + ' (' + tab[p].audible + ' audible)').join(', ');
}

// ---------------------------------------------------------------------------------------------------------------
// the music through the twin
// ---------------------------------------------------------------------------------------------------------------
function loadKit() {
  const ctx = { console };
  ctx.window = ctx; ctx.self = ctx;
  vm.createContext(ctx);
  for (const f of ['ide_lex.js', 'ide_sym.js', 'music_kit.js']) vm.runInContext(fs.readFileSync(path.join(WEB, f), 'utf8'), ctx, { filename: f });
  return ctx.EP.Music;
}
// the 22 pinned tunes (plan_MUSIC_KIT 5.1): 16 goldens and the 6 presets (seed 1, rolls 0). name, mood, key, mode,
// bars, seed, tps (null = the mood's), drums, arp, eventsFnv
const MTPS = { calm: 10, tense: 7, upbeat: 6, wistful: 10 };
const GSETS = [
  ['g01', 'calm', 5, 6, 4, 1, null, 0, 1, '2fb99783'], ['g02', 'calm', 0, 0, 1, 42, 5, 1, 1, 'f4206566'],
  ['g03', 'calm', 9, 7, 8, 777, null, 1, 0, '56214cf7'], ['g04', 'calm', 2, 3, 2, 123456, 16, 0, 0, '1f962eb6'],
  ['g05', 'tense', 4, 2, 4, 777, null, 1, 0, '6b1532d5'], ['g06', 'tense', 9, 5, 8, 31337, null, 1, 1, 'e5bb8d25'],
  ['g07', 'tense', 1, 1, 1, 9, 16, 0, 1, '1401740c'], ['g08', 'tense', 11, 4, 2, 2024, null, 1, 0, '16460a29'],
  ['g09', 'upbeat', 7, 4, 4, 5, null, 1, 1, 'aaf93ed9'], ['g10', 'upbeat', 0, 0, 8, 64, null, 1, 1, 'da1fa944'],
  ['g11', 'upbeat', 6, 6, 2, 999999, 5, 0, 1, '8d0ab2c7'], ['g12', 'upbeat', 3, 5, 1, 0, null, 1, 0, '69b5c837'],
  ['g13', 'wistful', 2, 1, 4, 11, null, 1, 1, '088a0922'], ['g14', 'wistful', 9, 5, 8, 808, null, 0, 1, '52407849'],
  ['g15', 'wistful', 8, 7, 2, 3, null, 1, 0, '7de0fa86'], ['g16', 'wistful', 4, 2, 1, 65535, null, 0, 0, 'ba4afff3']
];
const PRESET_EVENTS = ['2fb99783', 'f36837b9', '9dc441b0', '4dd4b3a7', 'e6f4880c', 'ddf862d6'];
const TICKS = 3600;
const KS = [1, 2, 4];

// pinned at M3 on the unchanged audio.js: `<hash of every node call>:<number of node calls>`, preset by K
const PIN_PRESETS = {
  'hearth@1': 'ae7fb378:18042',
  'night_walk@1': '90c4763d:14720',
  'trailhead@1': '67094f17:45467',
  'danger@1': '06ad90dd:14734',
  'deep_cave@1': 'b0a31f1b:12402',
  'title_screen@1': '4a342583:39028',
  'hearth@2': '82e956a4:18042',
  'night_walk@2': '8bc1b7a4:14720',
  'trailhead@2': 'bee03f25:45464',
  'danger@2': '74e61a81:14728',
  'deep_cave@2': 'c9e30aa7:12402',
  'title_screen@2': 'b2df1d59:39022',
  'hearth@4': '7edaddc4:18042',
  'night_walk@4': '607f826a:14720',
  'trailhead@4': '407cde47:45464',
  'danger@4': 'e5bb0009:14728',
  'deep_cave@4': 'bda79d55:12402',
  'title_screen@4': 'c0335477:39022'
};
// pinned at M3: the games' own records (the cart window), K = 1, the load window played at time 0
const PIN_GAMES = {
  std: '254cc43b:2568',
  home: '0ad31ea5:635'
};
// probe F of the synth design: node-call lines of the unchanged audio.js for the presets at K = 1, and the steals
// over the 22 tunes (music alone) at K = 1, 2 and 4
// pinned at M6: the presets with option A on (even tick timing), `<hash>:<node calls>`
const PIN_EVEN = {
  'hearth@1': 'ae7fb378:18042',
  'night_walk@1': '90c4763d:14720',
  'trailhead@1': '67094f17:45467',
  'danger@1': '06ad90dd:14734',
  'deep_cave@1': 'b0a31f1b:12402',
  'title_screen@1': '4a342583:39028',
  'hearth@2': 'ae7fb378:18042',
  'night_walk@2': '90c4763d:14720',
  'trailhead@2': 'bee03f25:45464',
  'danger@2': 'a317b21d:14728',
  'deep_cave@2': 'b0a31f1b:12402',
  'title_screen@2': '8745eab5:39022',
  'hearth@4': '746b804e:18039',
  'night_walk@4': '60a13ddf:14717',
  'trailhead@4': 'bb1501b9:45461',
  'danger@4': 'a317b21d:14728',
  'deep_cave@4': '7e9e7eb3:12399',
  'title_screen@4': '18e0d0de:39019'
};
const PROBE_F_LINES = { hearth: 18042, night_walk: 14720, trailhead: 45467, danger: 14734, deep_cave: 12402, title_screen: 39028 };
const PROBE_F_STEALS = { 1: 18, 2: 18, 4: 0 };

function eventsText(kit, tune) {
  let s = '';
  for (const r of kit.simulate(tune, TICKS)) for (const e of r.ev) s += r.t + ',' + e[0] + ',' + e[1] + ',' + e[2] + ',' + e[3] + ',' + e[4] + '\n';
  return s;
}
function runTune(kit, tune, K, opts) {
  const per = new Array(TICKS + 1);
  for (const r of kit.simulate(tune, TICKS)) per[r.t] = r.ev;
  const S = session(K, true, opts);
  for (let t = 1; t <= TICKS; t++) {
    const ev = per[t];
    if (!ev) { S.drain(t, null); continue; }
    const flat = new Int32Array(ev.length * 5);
    for (let j = 0; j < ev.length; j++) for (let f = 0; f < 5; f++) flat[j * 5 + f] = ev[j][f];
    S.drain(t, flat, null);
  }
  return S;
}
const pin = (S) => hex8(S.env.hash) + ':' + S.env.lines;

// ---------------------------------------------------------------------------------------------------------------
// console_run --audio dumps: t,wave,f0,f1,ms,vol,M|C (5.3); t = 0 is the @entry window, t < 0 a swap window
// ---------------------------------------------------------------------------------------------------------------
function parseDump(text) {
  const byTick = new Map();
  let maxT = 0;
  for (const line of text.split('\n')) {
    const m = /^(-?\d+),(\d+),(\d+),(\d+),(\d+),(\d+),([MC])$/.exec(line.trim());
    if (!m) continue;
    const t = +m[1];
    let e = byTick.get(t);
    if (!e) { e = { recs: [], kinds: '' }; byTick.set(t, e); }
    e.recs.push(+m[2], +m[3], +m[4], +m[5], +m[6]);
    e.kinds += m[7];
    if (t > maxT) maxT = t;
  }
  return { byTick, maxT };
}
// playDump(parsed, K): the whole run; load and swap windows play at the clock of the tick they precede
function playDump(parsed, K, opts) {
  const S = session(K, true, opts);
  const w0 = parsed.byTick.get(0);
  if (w0) S.drain(0, w0.recs, w0.kinds);
  for (let t = 1; t <= parsed.maxT; t++) {
    const sw = parsed.byTick.get(-t);
    if (sw) S.drain(-t, sw.recs, sw.kinds);
    const e = parsed.byTick.get(t);
    if (e) S.drain(t, e.recs, e.kinds); else S.drain(t, null);
  }
  return S;
}
function voiceReport(name, parsed, out) {
  let cm = 0;
  for (const K of KS) {
    const S = playDump(parsed, K);
    out.push(name + ' K=' + K + ': ' + S.played + ' records, ' + parsed.maxT + ' ticks, max sounding ' + S.maxSounding);
    out.push('  steals: ' + stealLine(S.tab));
    if (S.tab['C<-M'].all) out.push('  C<-M at ticks: ' + S.tab['C<-M'].ticks.join(' ') + (S.tab['C<-M'].all > 200 ? ' ...' : ''));
    cm += S.tab['C<-M'].all;
  }
  return cm;
}

// ---------------------------------------------------------------------------------------------------------------
// --voices
// ---------------------------------------------------------------------------------------------------------------
if (voicesMode) {
  const files = [];
  let accept = null;
  for (let i = 0; i < argv.length; i++) {
    const a = argv[i];
    if (a === '--voices' || a === '--print-pins') continue;
    if (a === '--accept') { accept = argv[++i]; continue; }
    if (a === '--repo') { i++; continue; }
    files.push(a);
  }
  if (!files.length) { console.error('audio_test --voices: no dump files given'); process.exit(2); }
  const lines = [];
  let cm = 0;
  for (const f of files) {
    if (!fs.existsSync(f)) { console.error('audio_test --voices: ' + f + ' does not exist'); process.exit(2); }
    cm += voiceReport(path.basename(f), parseDump(fs.readFileSync(f, 'latin1')), lines);
  }
  console.log(lines.join('\n'));
  let verdict;
  if (cm === 0) verdict = 'audio_test --voices: PASS (no cart voice was killed by a music start)';
  else if (accept) {
    const note = fs.readFileSync(accept, 'utf8').trim();
    if (!note) { console.log('audio_test --voices: FAIL (' + cm + ' C<-M steals and the --accept file is empty)'); process.exit(1); }
    console.log('accepted by --accept ' + path.basename(accept) + ':\n' + note);
    verdict = 'audio_test --voices: PASS (' + cm + ' C<-M steals, accepted)';
  } else { console.log('audio_test --voices: FAIL (' + cm + ' cart voices killed by a music start; --accept <file> records a by-ear decision)'); process.exit(1); }
  console.log('heapUsed ' + Math.round(process.memoryUsage().heapUsed / 1048576) + ' MB');
  console.log(verdict);
  process.exit(0);
}

// ---------------------------------------------------------------------------------------------------------------
// the games' own records, from the module (the cart window of the std and home runs)
// ---------------------------------------------------------------------------------------------------------------
const enc = new TextEncoder();
// scripted inputs: the same pinned scripts as console_abi_test.cjs (2.20, 2.6)
function stdScript() {
  const m = new Array(3601).fill(0);
  const set = (from, mask) => { for (let t = from; t <= 3600; t++) m[t] = mask; };
  set(30, 64); set(31, 0);
  for (let t = 100; t <= 1450; t += 50) { set(t, 16); set(t + 12, 0); }
  set(2400, 16); set(2412, 0);
  for (let t = 2450; t <= 3550; t += 50) { set(t, 16); set(t + 12, 0); }
  return m;
}
function homeScript() {
  const m = new Array(3601).fill(0);
  const taps = [[30, 64], [90, 16], [100, 16], [400, 16], [430, 16], [460, 16], [490, 16], [520, 16], [550, 16],
    [580, 16], [640, 32], [700, 128], [720, 32], [740, 16], [760, 16], [780, 8], [800, 8], [820, 16], [840, 128]];
  for (const [t, mask] of taps) { m[t] = mask; m[t + 1] = 0; }
  return m;
}
async function gameRun(modulePath, cartIndex, ticks, mask, saves, opts) {
  const factory = require(modulePath);
  const M = await factory();
  function load(src, flags) {
    const bytes = enc.encode(src);
    const p = M._ec_src_buffer(bytes.length);
    M.HEAPU8.set(bytes, p);
    return M._ec_load(bytes.length, flags);
  }
  // the records the cart made: [0, ec_audio_music()) when the module has the export, else the whole window
  function cartWindow() {
    const p = M._ec_audio_ptr() >> 2, n = M._ec_audio_count();
    const c = typeof M._ec_audio_music === 'function' ? M._ec_audio_music() : n;
    return M.HEAP32.slice(p, p + Math.min(c, n) * 5);
  }
  const src = M.UTF8ToString(M._ec_cart_src_ptr(cartIndex), M._ec_cart_src_len(cartIndex));
  { const p = M._ec_saves() >> 2; const n = M._ec_save_count(); for (let i = 0; i < n; i++) M.HEAP32[p + i] = 0; M._ec_saves_dirty(); }
  M._ec_set_limits(1000000, 10000000, 256);
  M._ec_set_seed(0xC0FFEE);
  const rc = load(src, 1);
  if (rc !== 0) throw new Error('cart ' + cartIndex + ' did not load (rc ' + rc + ')');
  if (saves) M._ec_saves_dirty();
  const S = session(1, true, opts);
  S.drain(0, cartWindow(), 'C');            // the @entry window, at time 0
  for (let t = 1; t <= ticks; t++) {
    const rc2 = M._ec_tick(mask[t]);
    if (saves) M._ec_saves_dirty();         // drained after every tick, as the page does
    if (rc2 !== 0) throw new Error('cart ' + cartIndex + ': tick ' + t + ' returned ' + rc2);
    S.drain(t, cartWindow(), 'C');
  }
  return S;
}

// ---------------------------------------------------------------------------------------------------------------
(async function main() {
  const kit = loadKit();
  const modulePath = argv.filter((a) => !a.startsWith('--'))[1] ? path.resolve(argv.filter((a) => !a.startsWith('--'))[1]) : path.join(WEB, 'ember_console.js');
  const got = { presets: {}, games: {} };

  await section('inputs', () => {
    // the tunes are the contract with the twin: their event streams are pinned before anything is played
    for (let i = 0; i < GSETS.length; i++) {
      const g = GSETS[i];
      const t = kit.generate({ name: g[0], mood: g[1], key: g[2], mode: g[3], bars: g[4], seed: g[5], tps: g[6] === null ? MTPS[g[1]] : g[6], drums: !!g[7], arp: !!g[8] });
      const h = hex8(fnv1a(eventsText(kit, t)));
      assert(h === g[9], g[0] + ' eventsFnv ' + h + ' want ' + g[9]);
    }
    for (let i = 0; i < 6; i++) {
      const h = hex8(fnv1a(eventsText(kit, kit.generate(kit.presetParams(i, { name: 'town' })))));
      assert(h === PRESET_EVENTS[i], kit.PRESETS[i].slug + ' eventsFnv ' + h + ' want ' + PRESET_EVENTS[i]);
    }
    return '22 tunes';
  });

  await section('presets', () => {
    // the six presets through the twin and the real audio.js, K = 1, 2 and 4: 18 pinned logs
    const lines = [];
    for (const K of KS) {
      for (let i = 0; i < 6; i++) {
        const slug = kit.PRESETS[i].slug;
        const S = runTune(kit, kit.generate(kit.presetParams(i, { name: 'town' })), K);
        const key = slug + '@' + K;
        got.presets[key] = pin(S);
        if (printPins) { lines.push(key + ': ' + got.presets[key]); continue; }
        assert(PIN_PRESETS[key] !== undefined, key + ' is not pinned');
        assert(got.presets[key] === PIN_PRESETS[key], key + ' node calls ' + got.presets[key] + ' want ' + PIN_PRESETS[key]);
        if (K === 1) assert(S.env.lines === PROBE_F_LINES[slug], key + ' has ' + S.env.lines + ' node calls, probe F has ' + PROBE_F_LINES[slug]);
      }
    }
    if (printPins) { console.log(lines.join('\n')); return; }
    return '18 logs';
  });

  await section('steals', () => {
    // the harness check: probe F's music-alone steal counts over the 22 tunes (K = 1, 2, 4 -> 18, 18, 0)
    const tunes = [];
    for (const g of GSETS) tunes.push(kit.generate({ name: g[0], mood: g[1], key: g[2], mode: g[3], bars: g[4], seed: g[5], tps: g[6] === null ? MTPS[g[1]] : g[6], drums: !!g[7], arp: !!g[8] }));
    for (let i = 0; i < 6; i++) tunes.push(kit.generate(kit.presetParams(i, { name: 'town' })));
    const parts = [];
    for (const K of KS) {
      let steals = 0, mm = 0, audible = 0, maxv = 0;
      for (const t of tunes) {
        const S = runTune(kit, t, K);
        steals += S.steals();
        mm += S.tab['M<-M'].all; audible += S.tab['M<-M'].audible;
        if (S.maxSounding > maxv) maxv = S.maxSounding;
      }
      parts.push('K=' + K + ' ' + steals + ' (M<-M ' + mm + ', ' + audible + ' audible, max sounding ' + maxv + ')');
      assert(steals === PROBE_F_STEALS[K], 'K=' + K + ' steals ' + steals + ' want ' + PROBE_F_STEALS[K]);
      assert(mm === steals, 'every steal of a music-alone run is M<-M');
    }
    return parts.join(', ');
  });

  await section('games', async () => {
    // both games' own records (the cart window), K = 1, from the wasm EH module, the load window at time 0
    if (!fs.existsSync(modulePath)) throw new Error('the module ' + modulePath + ' does not exist');
    const runs = [['std', 0, 3600, stdScript(), false], ['home', 2, 1300, homeScript(), true]];
    const parts = [];
    for (const [key, idx, ticks, mask, sv] of runs) {
      const S = await gameRun(modulePath, idx, ticks, mask, sv);
      got.games[key] = pin(S);
      if (printPins) { console.log(key + ': ' + got.games[key]); continue; }
      assert(PIN_GAMES[key] !== undefined, key + ' is not pinned');
      assert(got.games[key] === PIN_GAMES[key], key + ' node calls ' + got.games[key] + ' want ' + PIN_GAMES[key]);
      parts.push(key + ' ' + S.played + ' records, ' + S.env.lines + ' node calls, steals ' + S.steals());
    }
    return parts.join('; ');
  });

  await section('silent', () => {
    // muted, locked and no context: audio.js makes no node call at all
    const rec = Int32Array.from([0, 440, 440, 100, 10, 1, 220, 220, 100, 10]);
    const S0 = session(1, true);
    const base = S0.env.lines;
    S0.audio.play(rec);
    assert(S0.env.lines > base, 'control: a running context makes node calls');
    const S1 = session(1, true);
    S1.audio.setMuted(true);
    const l1 = S1.env.lines;
    S1.audio.play(rec);
    assert(S1.env.lines === l1 && S1.env.created === 0, 'muted: ' + (S1.env.lines - l1) + ' node calls');
    const S2 = session(1, true);
    S2.env.ctx.state = 'suspended';
    const l2 = S2.env.lines;
    S2.audio.play(rec);
    assert(S2.env.lines === l2 && S2.env.created === 0, 'locked: ' + (S2.env.lines - l2) + ' node calls');
    const S3 = session(1, false);
    S3.audio.play(rec);
    assert(S3.env.lines === 0 && S3.env.created === 0, 'no context: ' + S3.env.lines + ' node calls');
    return 'muted, locked, none';
  });

  await section('voices_reader', () => {
    // the --voices reader on hand-made dumps: a cart note killed by the ninth voice, a music note killed by a cart
    // record, and a run with no steal
    const cartFirst = '1,0,300,300,2000,10,C\n' + Array.from({ length: 8 }, (_, j) => '1,2,' + (400 + j) + ',' + (400 + j) + ',2000,10,M').join('\n') + '\n';
    const a = playDump(parseDump(cartFirst), 1);
    assert(a.tab['C<-M'].all === 1 && a.tab['C<-M'].audible === 1 && a.steals() === 1, 'cart-first dump: ' + stealLine(a.tab));
    const musicFirst = Array.from({ length: 8 }, (_, j) => '1,2,' + (400 + j) + ',' + (400 + j) + ',2000,10,M').join('\n') + '\n1,0,300,300,100,10,C\n';
    const b = playDump(parseDump(musicFirst), 1);
    assert(b.tab['M<-C'].all === 1 && b.tab['C<-M'].all === 0 && b.steals() === 1, 'music-first dump: ' + stealLine(b.tab));
    const quiet = '1,0,300,300,100,10,C\n5,2,400,400,100,10,M\n';
    const c = playDump(parseDump(quiet), 4);
    assert(c.steals() === 0 && c.played === 2, 'quiet dump: ' + stealLine(c.tab));
    const out = [];
    assert(voiceReport('hand', parseDump(cartFirst), out) === 3, 'the report counts the C<-M steals of K = 1, 2 and 4');
    assert(parseDump('0,1,2,3,4,5,C\nnoise\naudio music=1\n-7,1,2,3,4,5,M\n').byTick.size === 2, 'the reader skips lines that are not records');
    return '3 dumps';
  });

  // ---- the options (plan_MUSIC_KIT 2.7): off in audio.js unless asked for by Audio.create({ evenTicks }) ----
  const OPT_A = { evenTicks: true };
  function tuneSet() {
    const tunes = [];
    for (const g of GSETS) tunes.push(kit.generate({ name: g[0], mood: g[1], key: g[2], mode: g[3], bars: g[4], seed: g[5], tps: g[6] === null ? MTPS[g[1]] : g[6], drums: !!g[7], arp: !!g[8] }));
    for (let i = 0; i < 6; i++) tunes.push(kit.generate(kit.presetParams(i, { name: 'town' })));
    return tunes;
  }
  const offHashes = {};          // the 22 tunes at K = 1, 2, 4 with both options off: the reference of the sections below

  await section('options_off', () => {
    // the option off, with the frame passed anyway (what the page passes when it is asked to): the
    // pinned logs of the six presets, K = 1, 2 and 4, and the two games' own records
    const tunes = tuneSet();
    for (const K of KS) {
      for (let i = 0; i < 22; i++) {
        const S = runTune(kit, tunes[i], K, { evenTicks: false });
        offHashes[i + '@' + K] = pin(S);
        if (i >= 16) {
          const key = kit.PRESETS[i - 16].slug + '@' + K;
          assert(pin(S) === PIN_PRESETS[key], key + ' with the option off and the frame passed: ' + pin(S) + ' want ' + PIN_PRESETS[key]);
        }
      }
    }
    return 'the 18 preset logs unchanged with the frame passed';
  });

  await section('option_a', () => {
    // option A, even tick timing: pinned logs of the presets; music alone steals no voice; how many of the 22 tunes keep
    // exactly today's node calls (the synth design's probe F: 21, 8 and 4 at K = 1, 2 and 4)
    const tunes = tuneSet();
    const parts = [];
    const want = { 1: 21, 2: 8, 4: 4 };
    for (const K of KS) {
      let same = 0, steals = 0;
      for (let i = 0; i < 22; i++) {
        const S = runTune(kit, tunes[i], K, OPT_A);
        const h = pin(S);
        if (h === offHashes[i + '@' + K]) same++;
        steals += S.steals();
        if (i >= 16) {
          const key = kit.PRESETS[i - 16].slug + '@' + K;
          got.even = got.even || {};
          got.even[key] = h;
          if (printPins) console.log('even ' + key + ': ' + h);
          else { assert(PIN_EVEN[key] !== undefined, key + ' is not pinned'); assert(h === PIN_EVEN[key], 'even ' + key + ' node calls ' + h + ' want ' + PIN_EVEN[key]); }
        }
      }
      parts.push('K=' + K + ' ' + same + ' of 22 keep today\'s calls, ' + steals + ' steals');
      assert(steals === 0, 'K=' + K + ': music alone steals ' + steals + ' voices with option A');
      if (!printPins) assert(same === want[K], 'K=' + K + ': ' + same + ' tunes keep today\'s node calls, probe F has ' + want[K]);
    }
    return parts.join(', ');
  });

  await section('option_a_clock', () => {
    // the anchor: ticks of one drain start on the 60 Hz grid; a tick far behind the clock, and a frame that goes back,
    // re-anchor; a load window (no frame) keeps now + 12 ms; the cap counts the voices still sounding at the start
    const E = F.makeEnv(), A = F.loadAudio(AUDIO_JS, E, OPT_A, true);
    const rec = (f) => Int32Array.from([0, 440, 440, 100, 10]);
    const starts = [];
    const origStart = E.ctx.createOscillator;
    E.ctx.createOscillator = function () { const n = origStart.call(E.ctx); const st = n.start; n.start = function (t) { starts.push(t); return st.call(n, t); }; return n; };
    E.ctx.currentTime = 1;
    A.play(rec(), 100); A.play(rec(), 101); A.play(rec(), 103);
    near(starts, [1.012, 1.012 + 1 / 60, 1.012 + 3 / 60], 'on the grid from the first frame');
    starts.length = 0;
    A.play(rec(), 99);                                         // a frame that goes back: new anchor
    near(starts, [1.012], 'a frame that goes back re-anchors');
    starts.length = 0;
    A.play(rec(), 99 + 7);                                     // 7 frames ahead = 116.7 ms: more than 100 ms: re-anchor
    near(starts, [1.012], 'more than 100 ms ahead re-anchors');
    starts.length = 0;
    E.ctx.currentTime = 2;
    A.play(rec(), 106);                                        // the anchor is a second old: t is in the past: re-anchor
    near(starts, [2.012], 'in the past re-anchors');
    starts.length = 0;
    A.play(rec());                                             // no frame: today's timing
    near(starts, [2.012], 'no frame keeps now + 12 ms');
    // the cap: eight short voices that end before the next start do not count
    const E2 = F.makeEnv(), A2 = F.loadAudio(AUDIO_JS, E2, OPT_A, true);
    E2.ctx.currentTime = 0;
    const burst = [];
    for (let j = 0; j < 8; j++) burst.push(0, 300 + j, 300 + j, 1, 10);
    A2.play(Int32Array.from(burst), 10);                       // eight 1 ms notes at 12 ms (they sound until 33 ms)
    A2.play(Int32Array.from([0, 500, 500, 100, 10]), 12);      // starts at 12 ms + 2/60 = 45 ms: they are over by then
    assert(E2.steals === 0, 'the voices that ended before the new start are not counted (' + E2.steals + ' steals)');
    const E3 = F.makeEnv(), A3 = F.loadAudio(AUDIO_JS, E3, null, true);
    A3.play(Int32Array.from(burst), 10);
    A3.play(Int32Array.from([0, 500, 500, 100, 10]), 12);
    assert(E3.steals === 1, 'control: the same two plays steal one voice with the option off (' + E3.steals + ')');
    return 'grid, re-anchors, no frame, cap';
    function near(got, want, what) {
      assert(got.length === want.length && got.every((x, i) => Math.abs(x - want[i]) < 1e-9), what + ': ' + JSON.stringify(got) + ' want ' + JSON.stringify(want));
    }
  });

  await section('drain_audio', () => {
    // app.js's drainAudio, cut out and run in a vm: what the page hands audio.play with the option off and on
    const app = fs.readFileSync(path.join(WEB, 'app.js'), 'utf8');
    const a = app.indexOf('  function drainAudio(');
    const b = app.indexOf('\n  }\n', a);
    assert(a >= 0 && b > a, 'app.js has no drainAudio');
    const text = app.slice(a, b + 4);
    function run(even, tick) {
      const calls = [];
      const heap = new Int32Array(64);
      for (let i = 0; i < 25; i++) heap[i] = i + 1;
      const M = { HEAP32: heap, _ec_audio_ptr: () => 0, _ec_audio_count: () => 5, _ec_stat: (k) => (k === 0 ? 777 : 0) };
      const g = { M, EVEN: even, audio: { play: function () { calls.push(Array.prototype.slice.call(arguments).map((x) => (x && x.length !== undefined ? Array.from(x).length : x))); } } };
      vm.createContext(g);
      vm.runInContext(text + '\n;drainAudio;', g);
      vm.runInContext('drainAudio(' + (tick ? 'true' : '') + ')', g);
      return JSON.stringify(calls);
    }
    assert(run(false, true) === '[[25]]', 'option off: records only: ' + run(false, true));
    assert(run(true, true) === '[[25,777]]', 'A, a tick: the frame: ' + run(true, true));
    assert(run(true, false) === '[[25]]', 'A, a load or reset window: no frame: ' + run(true, false));
    return 'flag, frame';
  });

  const used = Math.round(process.memoryUsage().heapUsed / 1048576);
  if (!printPins && used >= 512) fail('heap', 'heapUsed ' + used + ' MB is not under 512 MB');
  console.log('elapsed ' + ((Date.now() - T0) / 1000).toFixed(1) + ' s (not a verdict)');
  console.log('heapUsed ' + used + ' MB (limit 512)');
  console.log(failures ? 'audio_test: FAIL' : 'audio_test: PASS');
  process.exit(failures ? 1 : 0);
})().catch((e) => { console.log('FAIL audio_test: ' + ((e && e.stack) || e)); console.log('audio_test: FAIL'); process.exit(1); });
