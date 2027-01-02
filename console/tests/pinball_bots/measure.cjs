'use strict';
// measure.cjs - loop, score and time statistics of simulated players on a cart. Run by hand, not by the gate.
//   node console/tests/pinball_bots/measure.cjs [--cart FILE] [--games N] [--players idle,casual] [--seed0 S] [--json FILE]
// Uses the translated cart (ember_js.cjs), split over worker threads. ASCII only.
const { Worker, isMainThread, parentPort, workerData } = require('worker_threads');
const fs = require('fs'), os = require('os'), path = require('path');
const L = require('./lib.cjs');
const NORENDER = [['fn render_table_world(frozen: bool) {', 'fn render_table_world(frozen: bool) { if (g_t >= 0) { return; }']];

function one(src, player, seed, opts) {
  const o = opts || {};
  const g = L.playGame(L.jsCart(src, seed, { patches: NORENDER.concat(o.patches || []) }), player, seed, { maxTicks: o.maxTicks || 30000 });
  const balls = g.balls.map((b, i) => {
    const loops = L.findLoops(b.path);
    return { ticks: b.path.length / 2, loops: loops.map((l) => ({ laps: l.laps, lag: l.lag, from: l.from, end: l.end, lap: l.lap })), routine: L.hitRoutine(b.events), still: L.longestStill(b.path, b.lock), chain: Math.max(0, ...L.slingChains(b.events)), hits: b.events.length, alone: b.path.length / 2 - b.events.reduce((a, e) => (e.k === 'flip' ? e.t : a), 0),
      slings: b.events.filter((e) => e.k[0] === 's').length, bumps: b.events.filter((e) => e.k === 'bump').length, runes: b.events.filter((e) => e.k === 'rune').length, drops: b.events.filter((e) => e.k === 'drop').length, i };
  });
  return { player, seed, score: g.score, last: g.last, ticks: g.ticks, mbs: g.mbs, balls };
}

function pct(a, q) { if (!a.length) return NaN; const s = a.slice().sort((x, y) => x - y); return s[Math.min(s.length - 1, Math.max(0, Math.ceil(q * s.length) - 1))]; }

function runAll(src, players, games, seed0, opts) {
  const jobs = [];
  for (const p of players) for (let i = 0; i < games; i++) jobs.push([p, seed0 + i]);
  const n = Math.min(Math.max(1, (opts && opts.workers) || os.cpus().length - 3), jobs.length);
  return Promise.all(Array.from({ length: n }, (_, w) => new Promise((res, rej) => {
    const k = new Worker(__filename, { workerData: { src, jobs: jobs.filter((_, i) => i % n === w), opts } });
    k.on('message', res); k.on('error', rej);
  }))).then((r) => r.flat().sort((a, b) => a.player < b.player ? -1 : a.player > b.player ? 1 : a.seed - b.seed));
}

function summary(rows) {
  const balls = rows.flatMap((r) => r.balls), f = (x) => (100 * x / balls.length).toFixed(1) + '%';
  const best = balls.map((b) => Math.max(0, ...b.loops.map((l) => l.laps)));
  const loopT = balls.map((b) => b.loops.reduce((a, l) => a + l.end - l.from, 0)), T = balls.reduce((a, b) => a + b.ticks, 0);
  const scores = rows.filter((r) => r.score !== null).map((r) => r.score);
  const hung = rows.filter((r) => r.score === null), lastBall = (r) => r.balls[r.balls.length - 1];
  // a game that never ends: its last ball went on for a minute or more (the run was cut) without meeting a moving flipper, or lay still
  const trapped = hung.filter((r) => lastBall(r).alone > 3600 || lastBall(r).still.ticks > 1200), dead = trapped.filter((r) => lastBall(r).still.ticks > 1200).length;
  const rep = balls.map((b) => b.routine.reps);
  const longest = balls.flatMap((b) => b.loops).reduce((a, l) => Math.max(a, l.end - l.from), 0);
  return {
    games: rows.length, trappedStill: dead, trappedMoving: trapped.length - dead, capped: hung.length - trapped.length, stillBalls: f(balls.filter((b) => b.still.ticks > 180).length), balls: balls.length,
    ballSecs: { p10: pct(balls.map((b) => b.ticks), 0.1) / 60, p50: pct(balls.map((b) => b.ticks), 0.5) / 60, p90: pct(balls.map((b) => b.ticks), 0.9) / 60 },
    loops1: f(best.filter((x) => x >= 1).length), loops2: f(best.filter((x) => x >= 2).length), loops3: f(best.filter((x) => x >= 3).length), loops5: f(best.filter((x) => x >= 5).length),
    maxLaps: +Math.max(...best).toFixed(1), longestLoopSecs: +(longest / 60).toFixed(1), loopTime: (100 * loopT.reduce((a, b) => a + b, 0) / T).toFixed(1) + '%',
    routine: { r3: f(rep.filter((x) => x >= 3).length), r4: f(rep.filter((x) => x >= 4).length), r6: f(rep.filter((x) => x >= 6).length), max: +Math.max(...rep).toFixed(1) },
    chain: { p90: pct(balls.map((b) => b.chain), 0.9), p99: pct(balls.map((b) => b.chain), 0.99), max: Math.max(...balls.map((b) => b.chain)) },
    perMin: { sling: +(balls.reduce((a, b) => a + b.slings, 0) / T * 3600).toFixed(1), bump: +(balls.reduce((a, b) => a + b.bumps, 0) / T * 3600).toFixed(1), rune: +(balls.reduce((a, b) => a + b.runes, 0) / T * 3600).toFixed(1), drop: +(balls.reduce((a, b) => a + b.drops, 0) / T * 3600).toFixed(1) },
    score: { p10: pct(scores, 0.1), p25: pct(scores, 0.25), p50: pct(scores, 0.5), p75: pct(scores, 0.75), p90: pct(scores, 0.9), max: Math.max(...scores) },
    gameSecs: { p50: pct(rows.map((r) => r.ticks), 0.5) / 60, max: Math.max(...rows.map((r) => r.ticks)) / 60 },
  };
}

module.exports = { one, runAll, summary, pct, NORENDER };

if (!isMainThread && workerData && workerData.jobs) {
  parentPort.postMessage(workerData.jobs.map(([p, s]) => one(workerData.src, p, s, workerData.opts)));
} else if (require.main === module) {
  const arg = (n, d) => { const i = process.argv.indexOf(n); return i > 0 ? process.argv[i + 1] : d; };
  const src = require('../cart_text.cjs').readCartFile(arg('--cart', path.join(__dirname, '..', '..', 'carts', 'ember_pinball.ember')));
  const players = arg('--players', 'idle,casual,practiced').split(',');
  const t0 = Date.now();
  runAll(src, players, +arg('--games', 100), +arg('--seed0', 1)).then((rows) => {
    for (const p of players) console.log(p, JSON.stringify(summary(rows.filter((r) => r.player === p))));
    if (arg('--json')) fs.writeFileSync(arg('--json'), JSON.stringify(rows));
    console.log(((Date.now() - t0) / 1000).toFixed(1) + ' s');
  });
}
