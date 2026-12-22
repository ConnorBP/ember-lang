#!/usr/bin/env node
// music_bench.cjs <REPO> <module.js> [<module.js> ...] [--measure]
// The local time bench of the console's music sequencer (docs/planning/plan_MUSIC_KIT.md 2.5). It is NOT part of
// tools/check_console_web.sh: times are never a pass/fail there. Run it by hand, on both modules, under both node
// versions, with nothing else heavy running:
//   PATH="$N26:$PATH" node console/tests/music_bench.cjs . web/console/ember_console.js web/console/ember_console_js.js
//   PATH="$N20:$PATH" node console/tests/music_bench.cjs . web/console/ember_console.js web/console/ember_console_js.js
// Cases (2.5): a = each preset's music() once in @entry, an empty @on_tick; b = the same with the call in @on_tick;
// c = the bare floor; d = each game with its music (its own, or Hearth inserted when it has none) against the muted
// copy of the same text (runs interleaved, so load drift hits both); e = ec_load of HOMEFIRE (cold and an identical hot
// swap): with Hearth against as shipped, or, when the cart has its own music, that music against its bare copy. Every
// figure is a warm minimum (best of 3 runs; best of 5 for case e). Output is one line per figure, with the 1-minute
// load average printed next to it. The exit code is 1 only when a figure is over its pinned limit
// (LIMITS below, which M1 filled in as 2x its own measurement); --measure prints the figures and never fails.
'use strict';
const fs = require('fs');
const os = require('os');
const path = require('path');

const args = process.argv.slice(2);
const measureOnly = args.includes('--measure');
const pos = args.filter((a) => !a.startsWith('--'));
if (pos.length < 2) { console.error('usage: music_bench.cjs <REPO> <module.js> [<module.js> ...] [--measure]'); process.exit(2); }
const repo = path.resolve(pos[0]);
const modules = pos.slice(1).map((p) => path.resolve(p));
const enc = new TextEncoder();

// Pinned limits in ms per tick (plan_MUSIC_KIT 2.5), set by M1 from its own warm minimums: 2x the measurement,
// rounded up to 0.001 ms (cases a and b: the mean over the six presets). The case d delta (with music minus the muted
// copy) is below this machine's noise on every module (it measured -0.06 .. +0.06 ms), so its limit is the larger of
// 2x the measurement and a noise floor: 0.010 ms on wasm EH (the MK 2.5 stop threshold) and 0.130 ms on wasm2js
// (2x the largest delta seen). eDelta is the case e allowance (the music side minus the bare side, FORCE_COLD and hot
// swap; measured up to 4.6 ms in the noise). Key: '<wasm|wasm2js>/node<major>'.
const LIMITS = {
  'wasm/node26': { a: 0.001, b: 0.006, dLast: 0.010, dHome: 0.010, eDelta: 10 },
  'wasm/node20': { a: 0.001, b: 0.008, dLast: 0.010, dHome: 0.010, eDelta: 10 },
  'wasm2js/node26': { a: 0.002, b: 0.012, dLast: 0.130, dHome: 0.130, eDelta: 10 },
  'wasm2js/node20': { a: 0.003, b: 0.053, dLast: 0.130, dHome: 0.130, eDelta: 10 },
};
// CART2 2.12 rows for the games and the load times (ms), checked when LIMITS has an entry for the module.
const GAME_ROWS = { wasm: { mean: 1.0, worst: null, load: 100 }, wasm2js: { mean: 4.0, worst: 100, load: 350 } };
// a cart over LARGE_CART_OPS compiled ops gets the larger load rows (CART2 2.12)
const LARGE_CART_OPS = 30000;
const LARGE_LOAD = { wasm: 130, wasm2js: 450 };

function readCart(rel) { return fs.readFileSync(path.join(repo, rel), 'utf8'); }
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
const lit = (text) => 'r"""' + text + '    """';
const tuneText = (n) => readCart('console/tests/music/' + n + '.tune');
const PRESETS = ['preset_1', 'preset_2', 'preset_3', 'preset_4', 'preset_5', 'preset_6'];
const KEY = '@entry\nfn boot() -> i64 {\n';
function withMusic(src, text, mute) {
  const at = src.indexOf(KEY);
  if (at < 0) throw new Error('no @entry boot()');
  const t = mute ? 'tunx' + text.slice(4) : text;
  return src.slice(0, at + KEY.length) + '    music(' + lit(t) + ');\n' + src.slice(at + KEY.length);
}
// A cart that carries its own music (LAST EMBER from G1, HOMEFIRE from G2) is measured as shipped: its muted copy has every
// `music(r"""tune ` made `music(r"""tunx ` (same length and charges, never plays) and its bare copy has the tune blocks, the
// tune calls and the music native calls removed. A cart without tune blocks gets Hearth in @entry as before (withMusic).
const ownMusic = (src) => src.indexOf('// @tune ') >= 0;
const mutedOf = (src) => src.split('music(r"""tune ').join('music(r"""tunx ');
function bareOf(src) {
  for (let b = src.indexOf('// @tune '); b >= 0; b = src.indexOf('// @tune ')) {
    const e = src.indexOf(' end\n', b);
    if (e < 0) throw new Error('a tune block has no end line');
    src = src.slice(0, b) + src.slice(e + 5);
  }
  return src.replace(/\btune_[a-z][a-z0-9_]*\(\);[ \t]*/g, '').replace(/\bmusic_(?:stop|pause|volume|duck)\((?:[^()]|\([^()]*\))*\);[ \t]*/g, '');
}
const upCeil = (x) => Math.ceil(x * 1000 - 1e-9) / 1000;
const load1 = () => os.loadavg()[0].toFixed(1);

async function bench(modulePath) {
  const kind = /_js\.js$/.test(modulePath) ? 'wasm2js' : 'wasm';
  const major = process.versions.node.split('.')[0];
  const key = kind + '/node' + major;
  const factory = require(modulePath);
  const M = await factory();
  const label = path.basename(modulePath) + ' node ' + process.versions.node;
  let bad = 0;
  const say = (s) => console.log('music_bench: ' + s + '  [load ' + load1() + ']');
  const lim = LIMITS[key] || null;
  function load(src, flags) {
    const bytes = enc.encode(src);
    const p = M._ec_src_buffer(bytes.length);
    M.HEAPU8.set(bytes, p);
    return M._ec_load(bytes.length, flags);
  }
  function fresh() { M._ec_set_limits(2000000, 10000000, 256); M._ec_set_seed(0xC0FFEE); }
  // mean ms per tick over `n` ticks of a loaded cart, plus the worst tick
  function ticks(mask, n) {
    let sum = 0, worst = 0;
    for (let t = 1; t <= n; t++) {
      const a = process.hrtime.bigint();
      M._ec_tick(mask ? mask[t] : 0);
      const d = Number(process.hrtime.bigint() - a) / 1e6;
      sum += d; if (d > worst) worst = d;
    }
    return { mean: sum / n, worst };
  }
  function runCart(src, mask, n) { fresh(); const rc = load(src, 1); if (rc !== 0) throw new Error('cart load rc ' + rc); return ticks(mask, n); }
  const best = (f, k) => { let b = null; for (let i = 0; i < k; i++) { const r = f(); if (b === null || r.mean < b.mean) b = r; } return b; };
  const cartSrc = (i) => new TextDecoder().decode(M.HEAPU8.slice(M._ec_cart_src_ptr(i), M._ec_cart_src_ptr(i) + M._ec_cart_src_len(i)));

  const emptyTick = '\n@on_tick\nfn tick() { }\n';
  const entry = (body) => '@entry\nfn boot() -> i64 {\n' + body + '    return 1;\n}\n';
  // c: the floor
  const c = best(() => runCart(entry('') + emptyTick, null, 3600), 3);
  say(label + ' case c (bare floor) ' + c.mean.toFixed(4) + ' ms per tick');
  // a and b: the six presets
  let aSum = 0, bSum = 0, aMax = 0, bMax = 0;
  for (const p of PRESETS) {
    const text = tuneText(p);
    const a = best(() => runCart(entry('    music(' + lit(text) + ');\n') + emptyTick, null, 3600), 3).mean;
    const b = best(() => runCart(entry('') + '\n@on_tick\nfn tick() {\n    music(' + lit(text) + ');\n}\n', null, 3600), 3).mean;
    aSum += a; bSum += b; aMax = Math.max(aMax, a); bMax = Math.max(bMax, b);
  }
  const aMean = aSum / PRESETS.length, bMean = bSum / PRESETS.length;
  say(label + ' case a (music once) mean over the presets ' + aMean.toFixed(4) + ' ms per tick, worst preset ' + aMax.toFixed(4) + '; over the floor ' + (aMean - c.mean).toFixed(4));
  say(label + ' case b (music every tick) mean over the presets ' + bMean.toFixed(4) + ' ms per tick, worst preset ' + bMax.toFixed(4) + '; over the floor ' + (bMean - c.mean).toFixed(4));
  say(label + ' pin: case a limit ' + upCeil(2 * aMean).toFixed(3) + ' ms, case b limit ' + upCeil(2 * bMean).toFixed(3) + ' ms (2x this run, rounded up to 0.001)');
  // d: each game with its music (its own, or Hearth inserted) against the muted copy (interleaved); the two games the pins of
  // plan_MUSIC_KIT were measured on, WARMLINGS carries its own music and has no pin there
  const hearth = tuneText('preset_1');
  const games = [['last_ember', 0, stdScript(), 3600], ['homefire', 2, homeScript(), 1300]];
  const deltas = {};
  const row = GAME_ROWS[kind];
  for (const [name, idx, mask, n] of games) {
    const src = cartSrc(idx);
    const own = ownMusic(src);
    const musicSrc = own ? src : withMusic(src, hearth, false), mutedSrc = own ? mutedOf(src) : withMusic(src, hearth, true);
    let mus = null, mut = null;
    for (let i = 0; i < 3; i++) {
      const a = runCart(mutedSrc, mask, n); if (mut === null || a.mean < mut.mean) mut = a;
      const b = runCart(musicSrc, mask, n); if (mus === null || b.mean < mus.mean) mus = b;
    }
    const delta = mus.mean - mut.mean;
    deltas[name] = delta;
    say(label + ' case d ' + name + ' muted ' + mut.mean.toFixed(4) + ' ms per tick, with ' + (own ? 'its own music' : 'Hearth') + ' ' + mus.mean.toFixed(4) + ' (delta ' + delta.toFixed(4) + ', worst tick ' + mus.worst.toFixed(2) + ' ms); CART2 row mean <= ' + row.mean + (row.worst ? ', worst <= ' + row.worst : ''));
    if (mus.mean > row.mean) { say('WARNING: ' + name + ' with music is over the CART2 2.12 mean row (' + row.mean + ' ms)'); bad++; }
    if (row.worst && mus.worst > row.worst) { say('WARNING: ' + name + ' worst tick over ' + row.worst + ' ms'); bad++; }
  }
  say(label + ' pin: case d delta limits last_ember ' + upCeil(2 * Math.max(deltas.last_ember, 0)).toFixed(3) + ' ms, homefire ' + upCeil(2 * Math.max(deltas.homefire, 0)).toFixed(3) + ' ms (2x this run, rounded up to 0.001)');
  // e: load times of HOMEFIRE, the music side against the bare side (see sideName)
  const home = cartSrc(2);
  const loads = {};
  const homeOwn = ownMusic(home);   // from G2 the shipped cart is the with-music side and its bare copy is the baseline
  const sideName = homeOwn ? { base: 'bare (no music)', music: 'with its own music' } : { base: 'as shipped', music: 'with Hearth' };
  const sideDelta = homeOwn ? 'own music minus bare' : 'with Hearth minus as shipped';
  fresh(); load(home, 1);
  const homeOps = M._ec_stat(14);
  const loadRow = homeOps > LARGE_CART_OPS ? LARGE_LOAD[kind] : row.load;
  for (const [what, src] of [['base', homeOwn ? bareOf(home) : home], ['music', homeOwn ? home : withMusic(home, hearth, false)]]) {
    let cold = Infinity, hot = Infinity;
    for (let i = 0; i < 5; i++) {
      fresh();
      let a = process.hrtime.bigint(); load(src, 1); cold = Math.min(cold, Number(process.hrtime.bigint() - a) / 1e6);
      ticks(homeScript(), 30);
      a = process.hrtime.bigint(); load(src, 0); hot = Math.min(hot, Number(process.hrtime.bigint() - a) / 1e6);
    }
    say(label + ' case e HOMEFIRE ' + sideName[what] + ': FORCE_COLD ' + cold.toFixed(1) + ' ms, identical hot swap ' + hot.toFixed(1) + ' ms (limit ' + loadRow + ' ms each, ' + homeOps + ' ops)');
    loads[what] = { cold, hot };
  }
  // The CART2 2.12 load rows gate the music side's loads, but only when the bare side's loads meet the row on this machine
  // and module (the row is a quiet-machine figure: wasm EH under node 20 is over 100 ms with no music at all).
  for (const what of ['cold', 'hot']) {
    const base = loads.base[what], musicLoad = loads.music[what];
    if (base > loadRow) say(label + ' case e ' + what + ': the ' + sideName.base + ' load (' + base.toFixed(1) + ' ms) is already over the ' + loadRow + ' ms row on this machine; the row is information here, the delta is gated');
    else if (musicLoad > loadRow) { say('WARNING: case e ' + what + ' load ' + sideName.music + ' ' + musicLoad.toFixed(1) + ' ms is over the CART2 2.12 row of ' + loadRow + ' ms'); bad++; }
  }
  say(label + ' case e delta (' + sideDelta + '): FORCE_COLD ' + (loads.music.cold - loads.base.cold).toFixed(1) + ' ms, hot swap ' + (loads.music.hot - loads.base.hot).toFixed(1) + ' ms');
  if (lim) {
    const over = (name, got, max) => { if (got > max) { say('WARNING: ' + name + ' ' + got.toFixed(4) + ' ms is over its limit ' + max.toFixed(3) + ' ms'); bad++; } };
    over('case a', aMean, lim.a); over('case b', bMean, lim.b);
    over('case d last_ember delta', deltas.last_ember, lim.dLast); over('case d homefire delta', deltas.homefire, lim.dHome);
    over('case e FORCE_COLD delta', loads.music.cold - loads.base.cold, lim.eDelta);
    over('case e hot swap delta', loads.music.hot - loads.base.hot, lim.eDelta);
  } else {
    say(label + ': no pinned limits for ' + key + '; figures only');
  }
  return bad;
}

(async () => {
  let bad = 0;
  for (const m of modules) bad += await bench(m);
  if (bad && !measureOnly) { console.log('music_bench: FAIL (' + bad + ' figure(s) over their limits; re-run once after uptime shows a load under 4)'); process.exit(1); }
  console.log('music_bench: done');
})().catch((e) => { console.error(e); process.exit(2); });
