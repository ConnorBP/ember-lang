'use strict';
// node console/tests/ridge_run_bots/measure.cjs [--cart ridge_run.ember] [--parity] [air|coins|mag|career ...]
// Prints the balance tables of docs/planning/plan_RIDGE_BALANCE.md for a bundled cart (default: the shipped one).
const path = require('path');
const { openSim } = require('./sim.cjs');
const root = path.join(__dirname, '..', '..', '..');
const argv = process.argv.slice(2);
const ci = argv.indexOf('--cart');
const cart = ci >= 0 ? path.resolve(argv.splice(ci, 2)[1]) : path.join(root, 'console/carts/ridge_run.ember');
const parity = argv.includes('--parity');
const parts = argv.filter((a) => !a.startsWith('--'));
const want = (p) => parts.length === 0 || parts.includes(p);
const STAGE = ['Alpine', 'Crater', 'Basalt'], DRV = ['gas only', 'fair', 'skilled'];
const RESTART = 60;      // frames from a wipeout to the next start for somebody who restarts at once
const BREAK = 240;       // and for a normal player, who also visits the garage
const all = (n) => Array(6).fill(n);
const mean = (a) => a.reduce((x, y) => x + y, 0) / a.length;
const row = (c, w) => c.map((x, i) => String(x).padEnd(w[i] || 9)).join(' ').trimEnd();

function air(S) {
  console.log('\n== seconds in the air for a backflip from rest, gas held (counts at 78% / full turn)');
  for (const stage of [0, 1, 2]) console.log(row([STAGE[stage], ...[1, 2, 3, 4, 5, 6, 7, 8].map((g) => { const s = S.spin(stage, [1, 1, 1, 1, 1, g]); return 'L' + g + ' ' + (s.credit / 60).toFixed(2) + '/' + (s.full / 60).toFixed(2); })], [8, 12, 12, 12, 12, 12, 12, 12, 12]));
  console.log('\n== gentle slopes at full speed with the gas held: seconds in the air and turns made (* = a flip counts)');
  for (const roll of [false, true]) for (const deg of roll ? [6, 10, 15] : [10, 20, 30]) for (const stage of [0, 1]) {
    const c = [STAGE[stage] + (roll ? ' small rise and fall ' : ' flat, then down ') + deg + ' deg'];
    for (const [e, g] of [[1, 1], [1, 8], [8, 1], [8, 8]]) for (const n of [false, true]) {
      const r = S.ramp(stage, [e, 4, 4, 4, e, g], deg, roll, n);
      c.push('E' + e + 'G' + g + (n ? 'N ' : ' ') + (r.air / 60).toFixed(2) + 's ' + Math.abs(r.rot).toFixed(2) + (Math.abs(r.rot) >= 0.78 ? '*' : ''));
    }
    console.log(row(c, [36, 17, 18, 17, 18, 17, 18, 17, 18]));
  }
}

// coins a minute for repeating the start of a run: the best place to stop within the first 12 s, over many runs
function restartRate(runs) {
  let best = { rate: 0 };
  for (const cut of Array.from({ length: 24 }, (_, i) => 30 + i * 30)) {
    // everybody stops at `cut` frames (or where the run ended)
    let c = 0, f = 0;
    for (const r of runs) { for (const e of r.line) if (e[0] <= cut) c += e[2]; f += Math.min(cut, r.frames) + RESTART; }
    const rate = c * 3600 / f;
    if (rate > best.rate) best = { rate, sec: cut / 60 };
  }
  return best;
}

function coins(S) {
  const N = 24;
  console.log('\n== coins a minute (metres, seconds, coins a run; flips a run); "restart" = the best rate from quitting early, over and over');
  for (const lv of [1, 3, 5, 6, 7, 8]) for (const stage of [0, 1, 2]) {
    const c = ['L' + lv + ' ' + STAGE[stage]];
    let quick = { rate: 0 }, split = '';
    for (const d of [0, 1, 2]) {
      const runs = [];
      for (let s = 1; s <= N; s++) runs.push(S.run({ stage, lv: all(lv), driver: d, seed: s * 31 + lv }));
      const rate = runs.reduce((a, r) => a + r.coins, 0) * 3600 / runs.reduce((a, r) => a + r.frames + (d === 0 ? RESTART : BREAK), 0);
      c.push(DRV[d] + ' ' + rate.toFixed(0).padStart(4) + '/min (' + mean(runs.map((r) => r.m)).toFixed(0) + 'm ' + mean(runs.map((r) => r.frames / 60)).toFixed(0) + 's ' + mean(runs.map((r) => r.coins)).toFixed(0) + 'c f' + mean(runs.map((r) => r.flips)).toFixed(1) + ')');
      if (d === 2) split = ['coin', 'mile', 'flip', 'air'].map((k) => k + ' ' + mean(runs.map((r) => r.by[k])).toFixed(0)).join(' ');
      const q = restartRate(runs);
      if (q.rate > quick.rate) quick = Object.assign(q, { d });
    }
    c.push('restart ' + quick.rate.toFixed(0) + '/min at ' + (quick.sec || 0).toFixed(1) + 's (' + DRV[quick.d || 0] + ')', split);
    console.log(row(c, [10, 42, 42, 44, 40]));
  }
}

// what the magnet wheels change, from the shipped levels of the other six
function magnets(S) {
  if (!S.table('MAG_PULL_TBL')) return;
  console.log('\n== MAGWHEELS: seconds in the air at full speed over a slope (maxed car, no nitro), off and levels 1 to 4');
  for (const stage of [0, 1, 2]) for (const [deg, roll] of [[20, false], [30, false], [60, false], [10, true], [15, true]]) {
    console.log(row([STAGE[stage] + (roll ? ' rise and fall ' : ' down ') + deg + ' deg', ...[0, 1, 2, 3, 4].map((m) => (S.ramp(stage, [8, 4, 4, 4, 8, 8], deg, roll, false, m).air / 60).toFixed(2))], [30, 5, 5, 5, 5, 5]));
  }
  console.log('\n== MAGWHEELS off and on (coins a minute, metres, share of the time in the air, flips a run, metres a second)');
  for (const lv of [6, 8]) for (const stage of [0, 1, 2]) for (const d of [1, 2]) {
    const c = ['L' + lv + ' ' + STAGE[stage] + ' ' + DRV[d]];
    for (const mag of [0, 1, 2, 4]) {
      const runs = [];
      for (let s = 1; s <= 48; s++) runs.push(S.run({ stage, lv: all(lv), mag, driver: d, seed: s * 17 }));
      const f = runs.reduce((a, r) => a + r.frames, 0);
      c.push((mag ? 'M' + mag : 'off') + ' ' + (runs.reduce((a, r) => a + r.coins, 0) * 3600 / (f + BREAK * runs.length)).toFixed(0) + '/min ' + mean(runs.map((r) => r.m)).toFixed(0) + 'm air ' + (100 * runs.reduce((a, r) => a + r.land.reduce((x, l) => x + l.f, 0), 0) / f).toFixed(0) + '% f' + mean(runs.map((r) => r.flips)).toFixed(1) + ' v' + (runs.reduce((a, r) => a + r.m, 0) * 60 / f).toFixed(1));
    }
    console.log(row(c, [18, 40, 40, 40, 40]));
  }
}

function prices(S) {
  const std = S.table('UPG_COST_STD'), bst = S.table('UPG_COST_BST'), mag = S.table('UPG_COST_MAG');
  return (i, lv) => (i === 6 ? (mag ? mag[lv] : Infinity) : (i === 4 ? bst : std)[lv - 1]);
}

// Plays a whole career: buys the cheapest next level after every run, opens the stages when they cost no more than the next
// level, and drives the stage that pays best (tries the others now and then).
function career(S, d, seed, maxMin) {
  const cost = prices(S), stagePrice = S.table('STAGE_PRICE');
  const lv = all(1); let bank = 0, frames = 0, runs = 0; const own = [true, false, false];
  const rate = [null, null, null], marks = [];
  let spent = 0;
  while (lv.some((l) => l < 8) && frames < maxMin * 3600) {
    let st = 0;
    const tried = [0, 1, 2].filter((i) => own[i]);
    const fresh = tried.find((i) => rate[i] === null);
    if (fresh !== undefined) st = fresh;
    else if (runs % 12 === 11) st = tried[(runs / 12 | 0) % tried.length];
    else st = tried.reduce((a, b) => (rate[b] > rate[a] ? b : a));
    const r = S.run({ stage: st, lv, driver: d, seed: seed * 1000 + runs });
    const f = r.frames + (d === 0 ? RESTART : BREAK);
    rate[st] = rate[st] === null ? r.coins / f : rate[st] * 0.7 + (r.coins / f) * 0.3;
    runs++; frames += f; bank += r.coins;
    for (;;) {
      let bi = -1, bc = Infinity;
      for (let i = 0; i < 6; i++) if (lv[i] < 8 && cost(i, lv[i]) < bc) { bc = cost(i, lv[i]); bi = i; }
      const s = own[1] ? (own[2] ? -1 : 2) : 1;
      if (s > 0 && stagePrice[s] <= Math.max(bc, 300) * 4) { if (bank >= stagePrice[s]) { bank -= stagePrice[s]; own[s] = true; marks.push(['stage ' + s, frames]); continue; } if (stagePrice[s] < bc) break; }
      if (bi < 0 || bank < bc) break;
      bank -= bc; spent += bc; lv[bi]++;
      const lo = Math.min(...lv);
      if (bi >= 0 && lv.filter((l) => l === lo).length === 6 && [2, 4, 6].includes(lo)) marks.push(['all L' + lo, frames]);
    }
  }
  const mag = S.table('UPG_COST_MAG'), best = Math.max(...rate.map((x) => x || 0)) * 3600;
  return { runs, magMin: mag ? mag.reduce((a, b) => a + b, 0) / best : 0, min: frames / 3600, done: lv.every((l) => l >= 8), spent, marks, lv };
}

function careers(S) {
  console.log('\n== from nothing to six maxed upgrades');
  for (const d of [0, 1, 2]) {
    const cap = d === 0 ? 1200 : 3000;
    const rs = [1, 2, 3].map((s) => career(S, d, s, cap));
    console.log(row([DRV[d], rs.map((r) => (r.done ? '' : 'NOT DONE ' + r.lv.join('') + ' ') + r.runs + ' runs ' + (r.min / 60).toFixed(1) + ' h' + (r.magMin ? ' (+' + (r.magMin / 60).toFixed(1) + ' h for all MAGWHEELS)' : '')).join(' | '), rs[0].marks.map((m) => m[0] + ' ' + (m[1] / 3600).toFixed(0) + ' min').join(', ')], [9, 110]));
  }
}

(async () => {
  const S = await openSim({ cart });
  if (parity) {
    const A = await openSim({ cart, module: path.join(root, 'web/console/ember_console.js') });
    let bad = 0, n = 0;
    for (const lv of [1, 4, 8]) for (const stage of [0, 1, 2]) for (const driver of [0, 1, 2]) {
      const c = { stage, lv: all(lv), driver, seed: 5 + lv, mag: lv >> 1 };
      n++; if (JSON.stringify(A.run(c)) !== JSON.stringify(S.run(c))) { bad++; console.log('DIFF ' + JSON.stringify(c)); }
    }
    console.log('parity with the console module: ' + n + ' runs, ' + bad + ' differ');
    if (bad) process.exit(1);
    if (!parts.length) return;
  }
  if (want('air')) air(S);
  if (want('coins')) coins(S);
  if (want('mag')) magnets(S);
  if (want('career')) careers(S);
})().catch((e) => { console.error(e); process.exit(1); });
