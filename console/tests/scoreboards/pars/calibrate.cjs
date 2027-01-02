'use strict';
// node console/tests/scoreboards/pars/calibrate.cjs <repo root> <module.js> [ember_pong|mosskeep|tidewatch|ember_brawl|wildfire_karts] [--workers n]
// Measures a cart's par constant from simulated play (docs/ROADMAP.md, "Global Scoreboards for Every Game") and writes
// console/tests/scoreboards/pars.json (the per-run rows, the rule, the models, the replay choice and the par). The runs
// are fixed by their seeds, so the result does not depend on the worker count. Not part of the gate (minutes of play).
const fs = require('fs');
const path = require('path');
const { Worker, isMainThread, parentPort, workerData } = require('worker_threads');
const Hm = require('./human.cjs');

const BOTS = { ember_pong: './pong_bot.cjs', mosskeep: './mosskeep_bot.cjs', tidewatch: './tidewatch_bot.cjs', ember_brawl: './brawl_bot.cjs', wildfire_karts: './karts_bot.cjs' };

if (!isMainThread) {
  // a worker: one module, many runs
  const { root, modulePath, cart } = workerData;
  const H = require(path.join(root, 'console/tests/scoreboards/harness.cjs'));
  const bot = require(BOTS[cart]);
  const src = H.readCart(root, cart);
  H.openModule(modulePath).then((M) => {
    parentPort.on('message', (t) => {
      if (t === 'exit') { process.exit(0); }
      let r;
      try { r = bot.runOne(M, H, src, t); } catch (e) { r = { error: String(e && e.stack || e) }; }
      parentPort.postMessage({ task: t, result: r });
    });
    parentPort.postMessage('ready');
  });
  return;
}

const args = process.argv.slice(2);
const wi = args.indexOf('--workers');
const WORKERS = wi >= 0 ? +args[wi + 1] : Math.max(1, Math.min(15, require('os').cpus().length - 1));
if (wi >= 0) args.splice(wi, 2);
const root = path.resolve(args[0]);
const modulePath = path.resolve(args[1]);
const cart = args[2] || 'ember_pong';
if (!BOTS[cart]) { console.error('unknown cart ' + cart); process.exit(2); }
const OUT = path.join(root, 'console/tests/scoreboards/pars.json');

// a pool that runs tasks (in any order) and calls back with the results
function pool(n, tasks, onResult) {
  return new Promise((resolve) => {
    let next = 0, running = 0, ready = 0;
    const workers = [];
    const feed = (w) => {
      if (next >= tasks.length) { w.postMessage('exit'); return; }
      running++; w.postMessage(tasks[next++]);
    };
    let done = 0;
    for (let i = 0; i < n; i++) {
      const w = new Worker(__filename, { workerData: { root, modulePath, cart } });
      workers.push(w);
      w.on('message', (m) => {
        if (m === 'ready') { feed(w); return; }
        running--; done++;
        onResult(m.task, m.result);
        if (done === tasks.length) { workers.forEach((x) => x.terminate()); resolve(); } else feed(w);
      });
      w.on('error', (e) => { console.error('worker error', e); process.exit(1); });
    }
    if (!tasks.length) resolve();
  });
}

const WINS = +(process.env.PONG_WINS || 36), MAXSEEDS = 5 * WINS;
const fmt = (x) => (x === null || x === undefined ? '-' : String(x));

async function pongMain() {
  const bot = require('./pong_bot.cjs');
  const rows = { practiced: [], first: [] };
  const log = (s) => console.log(s);
  // practiced: seeds in order until WINS wins per tier (at most 5 x WINS seeds); a prefix rule, so worker count never matters
  for (const tier of [0, 1, 2]) {
    const got = new Map();
    let from = 1;
    const winsOfPrefix = () => { let w = 0, last = 0; for (let s = 1; got.has(s); s++) { last = s; if (got.get(s).win) w++; if (w >= WINS) return { w, last, full: true }; } return { w, last, full: false }; };
    while (from <= MAXSEEDS) {
      const tasks = [];
      for (let s = from; s < from + 30 && s <= MAXSEEDS; s++) tasks.push({ model: 'practiced', tier, seed: s });
      await pool(WORKERS, tasks, (t, r) => { if (r.error) { console.error(r.error); process.exit(1); } got.set(t.seed, r); });
      from += 30;
      if (winsOfPrefix().full) break;
    }
    const pre = winsOfPrefix();
    for (let s = 1; s <= pre.last; s++) { const r = got.get(s); rows.practiced.push([tier, s, r.lat, r.win, r.ticks, r.s0, r.s1]); }
    log('practiced tier ' + tier + ': ' + pre.w + ' wins in ' + pre.last + ' seeds');
    if (pre.w < 24) { log('STOP: fewer than 24 practiced wins on tier ' + tier + ': report the table, set no pars'); process.exitCode = 3; }
  }
  // first-time: 32 seeds per tier, reported only
  const tasks = [];
  for (const tier of [0, 1, 2]) for (let s = 1; s <= 32; s++) tasks.push({ model: 'first', tier, seed: s });
  const gotF = new Map();
  await pool(WORKERS, tasks, (t, r) => { if (r.error) { console.error(r.error); process.exit(1); } gotF.set(t.tier + ':' + t.seed, r); });
  for (const tier of [0, 1, 2]) for (let s = 1; s <= 32; s++) { const r = gotF.get(tier + ':' + s); rows.first.push([tier, s, r.lat, r.win, r.ticks, r.s0, r.s1]); }

  const out = { rule: 'C', tiers: [] };
  const stat = (tier) => Hm.pongTierStats(rows.practiced, tier);
  // rule C (owner's choice 2026-12-21): the par is the plain P75 and the cart caps the speed term below the tier step
  const SPEED_CAP = 995;
  const score = (tier, secs, s1, par) => (tier + 1) * 1000 + (7 - s1) * 150 + Math.min(SPEED_CAP, 5 * Math.max(0, par - secs));
  const parB = [0, 1, 2].map((t) => (stat(t).n >= 24 ? Hm.pongPar(rows.practiced, t, 'B') : null));
  const parA = [0, 1, 2].map((t) => (stat(t).n >= 24 ? Hm.pongPar(rows.practiced, t, 'A') : null));
  const parC = parA;
  log('tier  n   wins  P10  P50  P75  P90  fastest  slowest  parC(=A)  parB  first-time wins');
  for (const tier of [0, 1, 2]) {
    const st = stat(tier), w = st.wins;
    const fw = rows.first.filter((x) => x[0] === tier && x[3] === 1).map((x) => Math.floor(x[4] / 60)).sort((a, b) => a - b);
    const p = (q) => Hm.nearestRank(w, q);
    log([tier, rows.practiced.filter((x) => x[0] === tier).length, st.n, p(0.1), p(0.5), p(0.75), p(0.9), w[0], w[w.length - 1], parA[tier], parB[tier], fw.length + '/32'].join('  '));
    const earn = w.filter((x) => x < parC[tier]).length;
    const capped = w.filter((x) => 5 * (parC[tier] - x) > SPEED_CAP).length;
    log('  tier ' + tier + ': ' + earn + ' of ' + st.n + ' wins earn a speed bonus, ' + capped + ' are held to the cap');
    out.tiers.push({ tier, n: st.n, p10: p(0.1), p50: p(0.5), p75: p(0.75), p90: p(0.9), fastest: w[0], slowest: w[w.length - 1], parA: parA[tier], parB: parB[tier], winsEarningBonus: earn, winsAtCap: capped, firstWins: fw.length, firstP50: fw.length ? Hm.nearestRank(fw, 0.5) : null });
  }
  // guard: the median practiced win score (cap applied) rises strictly with the tier
  const medScore = [0, 1, 2].map((t) => {
    const ws = rows.practiced.filter((x) => x[0] === t && x[3] === 1).map((x) => score(t, Math.floor(x[4] / 60), x[6], parC[t])).sort((a, b) => a - b);
    return ws.length ? Hm.nearestRank(ws, 0.5) : null;
  });
  log('median practiced win score per tier at parC: ' + medScore.join(', '));
  const g2 = medScore[0] < medScore[1] && medScore[1] < medScore[2];
  log('guard: medians rise strictly = ' + g2);
  const replay = [0, 1, 2].map((t) => {
    const w = rows.practiced.filter((x) => x[0] === t && x[3] === 1).sort((a, b) => a[4] - b[4] || a[1] - b[1])[0];
    return w ? { tier: t, seed: w[1], ticks: w[4], s0: w[5], s1: w[6] } : null;
  });
  if (!g2 || parC.some((x) => x === null)) { log('STOP: a guard failed or a tier has too few wins: no par is written'); process.exitCode = 3; return; }
  const store = fs.existsSync(OUT) ? JSON.parse(fs.readFileSync(OUT, 'utf8')) : {};
  store.ember_pong = {
    constant: 'LB_TIME_PAR_SECS', file: 'console/carts/ember_pong/constants.ember',
    rule: 'practiced wins only: par_t = ceilTo(P75_t, 5), the plain P75; P75 is nearest rank over the win times in whole seconds (g_match_ticks / 60); the cart caps the speed term at speedCap (below the 1000 step between tiers)',
    ruleId: 'C', speedCap: SPEED_CAP, alternatives: { B: parB },
    PARAMS: bot.PARAMS, MODELS: Hm.MODELS, date: new Date().toISOString().slice(0, 10),
    module: path.relative(root, modulePath), moduleShaInformational: require('crypto').createHash('sha256').update(fs.readFileSync(modulePath)).digest('hex'),
    stats: out.tiers, medianWinScore: medScore, replay, par: parC,
    rowsFormat: '[tier, seed, lat, win, ticks, s0, s1]', rows: rows.practiced, firstRows: rows.first,
  };
  fs.writeFileSync(OUT, JSON.stringify(store, null, 1) + '\n');
  log('wrote ' + path.relative(root, OUT) + ' (ember_pong par ' + JSON.stringify(parC) + ')');
}

async function tidewatchMain() {
  const bot = require('./tidewatch_bot.cjs');
  const N = +(process.env.TW_SEEDS || 12);
  const tasks = [];
  for (let s = 1; s <= N; s++) tasks.push({ model: 'first', seed: s });
  const got = new Map();
  await pool(WORKERS, tasks, (t, r) => {
    if (r.error) { console.error(r.error); process.exit(1); }
    got.set(t.seed, r.row);
  });
  const rows = [];
  for (let s = 1; s <= N; s++) rows.push(got.get(s));
  const doneN = rows.filter((x) => x[1] === 1).length;
  const par = Hm.parOf('tidewatch', rows);
  console.log('tidewatch first-time: ' + doneN + '/' + N + ' completed, P90 par = ' + fmt(par) + ' s');
  if (par === null) { console.log('STOP: P90 landed on a failure: no par is written'); process.exitCode = 3; return; }
  const replayRow = rows.filter((x) => x[1] === 1).sort((a, b) => a[3] - b[3] || a[0] - b[0])[0];
  const store = fs.existsSync(OUT) ? JSON.parse(fs.readFileSync(OUT, 'utf8')) : {};
  store.tidewatch = {
    constant: 'TW_PAR_SECS',
    file: 'console/carts/tidewatch/constants.ember',
    rule: 'first-time model across fixed seeds: par = ceilTo(P90, 60) over completion times in whole seconds (failed runs ranked slowest)',
    PARAMS: bot.PARAMS,
    MODELS: Hm.MODELS,
    date: new Date().toISOString().slice(0, 10),
    module: path.relative(root, modulePath),
    moduleShaInformational: require('crypto').createHash('sha256').update(fs.readFileSync(modulePath)).digest('hex'),
    replay: replayRow ? { seed: replayRow[0], secs: replayRow[2], ticks: replayRow[3], deaths: replayRow[5] } : null,
    par,
    rowsFormat: '[seed, done, secs, ticks, penalty, deaths, splits]',
    rows,
  };
  fs.writeFileSync(OUT, JSON.stringify(store, null, 1) + '\n');
  console.log('wrote ' + path.relative(root, OUT) + ' (tidewatch par ' + par + ')');
}

async function mosskeepMain() {
  const bot = require('./mosskeep_bot.cjs');
  const N = +(process.env.MK_SEEDS || 12);
  const tasks = [];
  for (let s = 1; s <= N; s++) tasks.push({ model: 'first', seed: s });
  const got = new Map();
  await pool(WORKERS, tasks, (t, r) => {
    if (r.error) { console.error(r.error); process.exit(1); }
    got.set(t.seed, r.row);
  });
  const rows = [];
  for (let s = 1; s <= N; s++) rows.push(got.get(s));
  const doneN = rows.filter((x) => x[1] === 1).length;
  const par = Hm.parOf('mosskeep', rows);
  console.log('mosskeep first-time: ' + doneN + '/' + N + ' completed, P90 par = ' + fmt(par) + ' s');
  if (par === null) { console.log('STOP: P90 landed on a failure: no par is written'); process.exitCode = 3; return; }
  const replayRow = rows.filter((x) => x[1] === 1).sort((a, b) => a[3] - b[3] || a[0] - b[0])[0];
  const store = fs.existsSync(OUT) ? JSON.parse(fs.readFileSync(OUT, 'utf8')) : {};
  store.mosskeep = {
    constant: 'MK_PAR_SECS',
    file: 'console/carts/mosskeep/tiles_art.ember',
    rule: 'first-time model across fixed seeds: par = ceilTo(P90, 60) over completion times in whole seconds (failed runs ranked slowest)',
    PARAMS: bot.PARAMS,
    MODELS: Hm.MODELS,
    date: new Date().toISOString().slice(0, 10),
    module: path.relative(root, modulePath),
    moduleShaInformational: require('crypto').createHash('sha256').update(fs.readFileSync(modulePath)).digest('hex'),
    replay: replayRow ? { seed: replayRow[0], secs: replayRow[2], ticks: replayRow[3], deaths: replayRow[5] } : null,
    par,
    rowsFormat: '[seed, done, secs, ticks, penalty, deaths, splits]',
    rows,
  };
  fs.writeFileSync(OUT, JSON.stringify(store, null, 1) + '\n');
  console.log('wrote ' + path.relative(root, OUT) + ' (mosskeep par ' + par + ')');
}

const pct = (a, n) => Math.round(a * 100 / Math.max(1, n));
const ranks = (list) => { const s = list.slice().sort((a, b) => a - b); return [0.1, 0.5, 0.9].map((q) => Hm.nearestRank(s, q)).concat(s[s.length - 1]); };

// Ember Brawl has no par in its formula: what is measured is whether the number of the board is fair. Every kind of player climbs by the model (the cart plays
// the same fights, pin.cjs replays some), once without a second try and once with as many as it takes.
function brawlMain() {
  const bot = require('./brawl_bot.cjs'), P = bot.PARAMS;
  const freshMax = +/^const EB_FRESH_MAX: i64 = (\d+);/m.exec(require('../harness.cjs').readCart(root, cart))[1];
  const rows = [], again = [], stats = [];
  for (const heat of [0, 1]) for (const kind of Object.keys(P.kinds)) {
    const runs = [];
    for (let f = 0; f < P.fighters; f++) for (let seed = 1; seed <= P.seeds; seed++) {
      const r = bot.climb({ f, heat, kind, seed, tries: 0, freshMax });
      runs.push(r); rows.push([heat, kind, f, seed, r.value, r.score, Math.round(r.ticks / 60)].join(' '));
    }
    const fights = runs.flatMap((r) => r.fights), took = [0, 1, 2, 3, 4].map((i) => fights.reduce((a, x) => a + x.took[i], 0)), all = took.reduce((a, b) => a + b, 0);
    const lost = [0, 1, 2, 3, 4].map((k) => runs.filter((r) => r.step === k).length);
    const s = {
      heat, kind, climbs: runs.length, value: ranks(runs.map((r) => r.value)), fightsWon: +(runs.reduce((a, r) => a + r.step, 0) / runs.length).toFixed(1), king: pct(runs.filter((r) => r.step === 5).length, runs.length),
      wonAtStep: [0, 1, 2, 3, 4].map((k) => { const t = fights.filter((x) => x.step === k); return t.length ? pct(t.filter((x) => x.won).length, t.length) : null; }), endsAtStep: lost,
      fightSeconds: ranks(fights.map((x) => Math.round(x.struck / 60))), ladderMinutes: +(Hm.nearestRank(runs.map((r) => r.ticks / 3600).sort((a, b) => a - b), 0.5)).toFixed(1),
      healthLostTo: took.map((x) => pct(x, all)), freshPerFight: ranks(fights.map((x) => x.fresh)), fightsOverTheCap: pct(fights.filter((x) => x.fresh > freshMax).length, fights.length),
    };
    stats.push(s);
    console.log((heat ? 'WILD ' : 'WARM ') + kind.padEnd(9) + ' value ' + s.value.join('/') + '  won at step % ' + s.wonAtStep.map(fmt).join(' ') + '  fight s ' + s.fightSeconds.join('/') + '  ladder ' + s.ladderMinutes + ' min  took % ' + s.healthLostTo.join(' ') + '  fresh ' + s.freshPerFight.join('/'));
  }
  for (const heat of [0, 1]) for (const kind of P.again) {
    const runs = [];
    for (let f = 0; f < P.fighters; f++) for (let seed = 1; seed <= 5; seed++) runs.push(bot.climb({ f, heat, kind, seed, tries: P.tries, freshMax }));
    const s = { heat, kind, climbs: runs.length, king: pct(runs.filter((r) => r.step === 5).length, runs.length), fightsLost: ranks(runs.map((r) => r.lost)), minutes: ranks(runs.map((r) => Math.round(r.ticks / 3600))), value: ranks(runs.map((r) => r.value)) };
    again.push(s);
    console.log((heat ? 'WILD ' : 'WARM ') + kind.padEnd(9) + ' with up to ' + P.tries + ' tries more: king ' + s.king + ' %, lost ' + s.fightsLost.join('/') + ', minutes ' + s.minutes.join('/') + ', value ' + s.value.join('/'));
  }
  const store = fs.existsSync(OUT) ? JSON.parse(fs.readFileSync(OUT, 'utf8')) : {};
  store.ember_brawl = {
    constant: 'EB_PAR_MEASURED', file: 'console/carts/ember_brawl/board.ember',
    rule: 'no par is in the formula; the measurement shows that the number of the board is fair: it rises with the kind of player, a fight more beats any points, and tapping the guard until the time is over does not pay (at most freshMax fresh guards of a fight count)',
    freshMax, PARAMS: P, date: new Date().toISOString().slice(0, 10),
    percentiles: '10, 50, 90 percent, highest', stats, again, rowsFormat: 'heat kind fighter seed value score seconds', rows,
  };
  fs.writeFileSync(OUT, JSON.stringify(store, null, 1) + '\n');
  console.log('wrote ' + path.relative(root, OUT) + ' (ember_brawl, ' + rows.length + ' climbs)');
}

// Wildfire Karts: the number is a time, so there is no par in it either. Measured is what kinds of players drive, in the cart, and that none comes near the time nobody can beat
async function kartsMain() {
  const bot = require('./karts_bot.cjs'), P = bot.PARAMS, kinds = Object.keys(P.kinds), tasks = [];
  for (const kind of kinds) {
    for (let track = 0; track < 4; track++) for (let seed = 1; seed <= P.races; seed++) tasks.push({ kind, track, seed });
    for (const heat of [0, 1]) for (let seed = 1; seed <= P.cups; seed++) tasks.push({ kind, heat, seed });
  }
  const got = new Map(), key = (t) => JSON.stringify(t);
  await pool(WORKERS, tasks, (t, r) => { if (r.error) { console.error(r.error); process.exit(1); } got.set(key(t), r.row); });
  const rows = tasks.map((t) => got.get(key(t))), stats = [];
  for (const [cup, n] of [[0, 4], [1, 2]]) for (let i = 0; i < n; i++) for (const kind of kinds) {
    const t = rows.filter((x) => x[0] === cup && x[1] === i && x[2] === kind), s = { board: cup ? (i ? 'wild' : 'main') : 'track' + (i + 1), kind, runs: t.length, ticks: ranks(t.map((x) => x[5])), fastest: Math.min(...t.map((x) => x[5])), place: +(t.reduce((a, x) => a + x[6], 0) / t.length).toFixed(1) };
    stats.push(s);
    console.log(s.board.padEnd(7) + kind.padEnd(9) + ' seconds fastest ' + (s.fastest / 60).toFixed(1) + ', 10/50/90 %/slowest ' + s.ticks.map((x) => (x / 60).toFixed(1)).join('/') + ', place ' + s.place);
  }
  const store = fs.existsSync(OUT) ? JSON.parse(fs.readFileSync(OUT, 'utf8')) : {};
  store.wildfire_karts = {
    rule: 'the number is the time on the clock; the measurement shows that it rises with every kind of player that drives worse and stays above the least time of tools/market/boards.json',
    PARAMS: JSON.parse(JSON.stringify(P, (k, v) => (v instanceof Set ? [...v] : v))), date: new Date().toISOString().slice(0, 10), module: path.relative(root, modulePath),
    percentiles: '10, 50, 90 percent, slowest', stats, rowsFormat: 'cup track-or-heat kind seed driver ticks place grass', rows: rows.map((r) => r.join(' ')),
  };
  fs.writeFileSync(OUT, JSON.stringify(store, null, 1) + '\n');
  console.log('wrote ' + path.relative(root, OUT) + ' (wildfire_karts, ' + rows.length + ' runs)');
}

(async () => {
  if (cart === 'ember_pong') await pongMain();
  else if (cart === 'tidewatch') await tidewatchMain();
  else if (cart === 'mosskeep') await mosskeepMain();
  else if (cart === 'ember_brawl') brawlMain();
  else if (cart === 'wildfire_karts') await kartsMain();
})();
