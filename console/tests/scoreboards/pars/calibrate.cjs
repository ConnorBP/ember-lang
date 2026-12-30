'use strict';
// node console/tests/scoreboards/pars/calibrate.cjs <repo root> <module.js> [ember_pong|mosskeep|tidewatch] [--workers n]
// Measures a cart's par constant from simulated play (docs/ROADMAP.md, "Global Scoreboards for Every Game") and writes
// console/tests/scoreboards/pars.json (the per-run rows, the rule, the models, the replay choice and the par). The runs
// are fixed by their seeds, so the result does not depend on the worker count. Not part of the gate (minutes of play).
const fs = require('fs');
const path = require('path');
const { Worker, isMainThread, parentPort, workerData } = require('worker_threads');
const Hm = require('./human.cjs');

const BOTS = { ember_pong: './pong_bot.cjs', mosskeep: './mosskeep_bot.cjs', tidewatch: './tidewatch_bot.cjs' };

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

(async () => {
  if (cart === 'ember_pong') await pongMain();
  else if (cart === 'tidewatch') await tidewatchMain();
  else if (cart === 'mosskeep') await mosskeepMain();
})();
