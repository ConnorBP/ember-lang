#!/usr/bin/env node
'use strict';
// record_stream.cjs: the console's audio record stream of a LAST EMBER run, tick by tick, as JSON
// (docs/planning/plan_NATIVE_AUDIO_PARITY.md). The web module (web/console/ember_console.js) runs under node through
// the bot harness of console/tests/last_ember_bots; the solver bot plays. After every ec_tick the records the core
// queued (ec_audio_ptr / ec_audio_count, 5 int32 each: wave, f0, f1, ms, vol) and the index of the first music record
// (ec_audio_music) are read, exactly what web/console/app.js drainAudio() hands to audio.js play().
//
//   node record_stream.cjs [--repo R] [--module M] [--cart last_ember|before_storm] [--seed N] [--ticks N]
//                          [--start-score S] --out stream.json
//
// --cart last_ember   console/carts/last_ember.ember (the cart the user plays; default)
// --cart before_storm console/tests/fixtures/last_ember_before_storm.ember (the cart before the storm)
// --start-score S     patch the run's starting score to S (e.g. 19500: the storm rises within seconds)
//
// Output: { cart, seed, startScore, ticks, events: [[tick, frame, musicFrom, w,f0,f1,ms,vol, w,...], ...],
//           thunder: [ticks with the thunder record 4,70,40,900,*], summary: {...} }
// tick 0 is the @entry load window; ticks 1..N are ec_tick calls. Only ticks with records are listed.
const fs = require('fs');
const path = require('path');

const argv = process.argv.slice(2);
function opt(name, dflt) { const i = argv.indexOf(name); return i >= 0 ? argv[i + 1] : dflt; }
const repo = path.resolve(opt('--repo', path.join(__dirname, '..', '..', '..')));
const modulePath = path.resolve(opt('--module', path.join(repo, 'web/console/ember_console.js')));
const cartName = opt('--cart', 'last_ember');
const seed = +opt('--seed', '1');
const ticks = +opt('--ticks', '3600');
const startScore = opt('--start-score', null);
const out = opt('--out', null);
if (!out) { console.error('usage: record_stream.cjs [--cart last_ember|before_storm] [--seed N] [--ticks N] [--start-score S] --out stream.json'); process.exit(2); }

const BOTS = path.join(repo, 'console/tests/last_ember_bots');
const H = require(path.join(BOTS, 'harness.cjs'));
const B = require(path.join(BOTS, 'bots.cjs'));
const Storm = require(path.join(BOTS, 'storm_model.cjs'));

const cartFile = cartName === 'before_storm'
  ? path.join(repo, 'console/tests/fixtures/last_ember_before_storm.ember')
  : path.join(repo, 'console/carts/last_ember.ember');
let src = fs.readFileSync(cartFile, 'utf8');
if (startScore !== null) {
  const from = '    g_score = 0; g_sacc = 0;';
  if (src.split(from).length !== 2) throw new Error('cannot patch the start score');
  src = src.replace(from, `    g_score = ${+startScore}; g_sacc = 0;`);
}
const ext = cartName === 'before_storm' ? null : Storm;

(async () => {
  const C = await H.openConsole(modulePath);
  const M = C.M;
  const events = [];
  const thunder = [];
  const count = { cart: 0, music: 0 };
  const byWave = [0, 0, 0, 0, 0];
  function drain(tick) {
    const n = M._ec_audio_count();
    if (n <= 0) return;
    const p = M._ec_audio_ptr() >> 2;
    const mf = Math.min(M._ec_audio_music(), n);
    const row = [tick, M._ec_stat(0), mf];
    for (let i = 0; i < n * 5; i++) row.push(M.HEAP32[p + i]);
    for (let r = 0; r < n; r++) {
      const w = M.HEAP32[p + r * 5] & 7;   // field 0: bits 0-2 the wave, higher bits the lead's slide flags (plan_MUSIC_SLIDE 5.1)
      if (w >= 0 && w <= 4) byWave[w]++;
      if (r < mf) count.cart++; else count.music++;
      if (w === 4 && M.HEAP32[p + r * 5 + 1] === 70 && M.HEAP32[p + r * 5 + 2] === 40 && M.HEAP32[p + r * 5 + 3] === 900) thunder.push(tick);
    }
    events.push(row);
  }
  C.start(src, seed);
  drain(0);
  const bot = B.makeSolver({ react: 12 });
  let s = null, prevHeld = false, overAt = 0, firstScore = -1, lastScore = 0, deaths = 0;
  for (let t = 1; t <= ticks; t++) {
    let m = 0;
    if (t === 30) m = 64;
    else if (t > 30 && s.mode === 2) { if (!overAt) { overAt = t; deaths++; } m = t - overAt === 60 ? 16 : 0; }
    else if (t > 30) { overAt = 0; s._prevHeld = prevHeld; m = bot.act(s, ext); }
    s = C.tick(m);
    prevHeld = (m & 16) !== 0;
    drain(t);
    if (s.mode === 1 && firstScore < 0) firstScore = s.score;
    lastScore = s.score;
  }
  const summary = { records: count.cart + count.music, cart: count.cart, music: count.music, byWave, thunder: thunder.length, firstScore, lastScore, deaths };
  const doc = { cart: cartName, cartFile: path.relative(repo, cartFile), seed, startScore: startScore === null ? 0 : +startScore, ticks, events, thunder, summary };
  fs.writeFileSync(out, JSON.stringify(doc));
  console.log(`${cartName} seed ${seed}: ${ticks} ticks, ${events.length} ticks with records, ${JSON.stringify(summary)}, thunder at ticks ${thunder.join(',')}`);
})().catch((e) => { console.error(e); process.exit(1); });
