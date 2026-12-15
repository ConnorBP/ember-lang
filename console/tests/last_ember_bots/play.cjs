'use strict';
// Plays a cart through the console ABI with a bot and checks the model against the real cart every tick
// (player, heat, speed and every live hazard).
const fs = require('fs');
const H = require('./harness.cjs');
const Mo = require('./model.cjs');
const B = require('./bots.cjs');
const { FP, PX, K_NONE, K_KINDLE, A, DOWN } = Mo;

function predict(s, mask, ext, cfg) {
  const pu = s.pu ? { ...s.pu } : { kind: 0, x: 0, y: 0, t: 0, next: 0, slow: 0, slowAcc: 0, shield: 0, surge: 0, flaresLeft: 0, magnet: 0 };
  const p = { py: s.py, vy: s.vy, ground: s.ground, flared: s.flared, prevHeld: s._prevHeld, inv: s.inv, surge: pu.surge > 0, flaresLeft: pu.flaresLeft };
  const speed = Mo.nextSpeed(s.speed, s.t, cfg.cap, cfg.rampEvery, ext, s.score);
  const sc = (ext && ext.slowScale) ? ext.slowScale(pu.slow) : 16;
  const spd = Mo.div(speed * sc, 16);
  let hazStep = true;
  if (sc < 16) {
    pu.slowAcc += sc;
    if (pu.slowAcc >= 16) { pu.slowAcc -= 16; hazStep = true; }
    else hazStep = false;
  } else {
    pu.slowAcc = 0;
  }
  if (ext && ext.stepPlayerEx) ext.stepPlayerEx(p, (mask & A) !== 0, (mask & DOWN) !== 0);
  else Mo.stepPlayer(p, (mask & A) !== 0, (mask & DOWN) !== 0);
  let heat = s.heat, picked = 0;
  const fh = Mo.flameH(s.heat);
  const top = Mo.div(p.py, FP) - fh + 2, bot = Mo.div(p.py, FP);
  const hz = s.hz.map((h) => ({ ...h }));
  for (const h of hz) {
    if (h.kind === K_NONE) continue;
    const alive = (ext && ext.stepHazEx) ? ext.stepHazEx(h, spd, hazStep, pu.magnet, p.py, fh) : Mo.stepHaz(h, spd, ext);
    if (!alive) continue;
    if (Mo.hits(Mo.hazBox(h, ext), PX + 1, top, PX + 7, bot)) {
      if (h.kind === K_KINDLE) { h.kind = K_NONE; picked += 1; if (heat < 3) heat += 1; }
      else if (p.inv === 0) {
        if (pu.shield > 0) { pu.shield = 0; p.inv = 48; }
        else { heat -= 1; if (heat > 0) p.inv = 48; }
      }
    }
  }
  if (pu.slow > 0) pu.slow -= 1;
  if (pu.surge > 0) pu.surge -= 1;
  if (pu.magnet > 0) pu.magnet -= 1;
  if (ext && ext.stepPowerup) ext.stepPowerup(pu, spd, p, heat, hz);
  pu.flaresLeft = p.flaresLeft;
  return { p, heat, hz, speed, picked, pu };
}

function compare(pred, s, prev) {
  const bad = [];
  if (s.mode !== 1) return bad;
  const p = pred.p;
  if (p.py !== s.py || p.vy !== s.vy || p.ground !== s.ground || p.flared !== s.flared) bad.push('player ' + JSON.stringify(p) + ' vs ' + JSON.stringify({ py: s.py, vy: s.vy, ground: s.ground, flared: s.flared }));
  if (pred.heat !== s.heat) bad.push('heat ' + pred.heat + ' vs ' + s.heat);
  if (pred.speed !== s.speed) bad.push('speed ' + pred.speed + ' vs ' + s.speed);
  for (let i = 0; i < pred.hz.length; i++) {
    if (prev.hz[i].kind === K_NONE) continue;
    const a = pred.hz[i], b = s.hz[i];
    if (a.kind !== b.kind || (a.kind !== K_NONE && (a.x !== b.x || a.y !== b.y || a.w !== b.w))) bad.push('hz' + i + ' ' + JSON.stringify(a) + ' vs ' + JSON.stringify(b));
  }
  if (s.pu) {
    const a = pred.pu, b = s.pu;
    if (a.slow !== b.slow || a.slowAcc !== b.slowAcc || a.shield !== b.shield || a.surge !== b.surge || a.flaresLeft !== b.flaresLeft || a.magnet !== b.magnet) {
      bad.push('pu ' + JSON.stringify({ slow: a.slow, slowAcc: a.slowAcc, shield: a.shield, surge: a.surge, flaresLeft: a.flaresLeft, magnet: a.magnet }) + ' vs ' + JSON.stringify({ slow: b.slow, slowAcc: b.slowAcc, shield: b.shield, surge: b.surge, flaresLeft: b.flaresLeft, magnet: b.magnet }));
    }
    if (prev.pu && prev.pu.kind !== 0 && (a.kind !== b.kind || (a.kind !== 0 && (a.x !== b.x || a.y !== b.y)))) {
      bad.push('puOrb ' + JSON.stringify({ kind: a.kind, x: a.x, y: a.y }) + ' vs ' + JSON.stringify({ kind: b.kind, x: b.x, y: b.y }));
    }
  }
  return bad;
}

function newResult(seed, bot) {
  return { seed, bot, ticks: 0, score: 0, hits: 0, kindles: 0, pickups: 0, full: 0, modelErrors: 0, firstError: null, maxSpeed: 0, died: false, hitLog: [] };
}

// Plays from dump s with act(s) until death, maxScore or maxTicks; checks the model each tick. Returns the last dump.
function play(C, s, act, opts, r, stopScore) {
  const ext = opts.ext || null;
  const cfg = { cap: opts.cap ?? 768, rampEvery: 10 };
  const maxTicks = opts.maxTicks ?? 600000;
  while (r.ticks < maxTicks) {
    const mask = act(s);
    const pred = predict(s, mask, ext, cfg);
    const ns = C.tick(mask);
    r.ticks += 1;
    ns._prevHeld = (mask & A) !== 0;
    if (ns.mode === 1) {
      const bad = compare(pred, ns, s);
      if (bad.length) { r.modelErrors += 1; if (!r.firstError) r.firstError = { tick: r.ticks, score: ns.score, bad }; }
    }
    if (ns.heat < s.heat || ns.mode === 2) {
      r.hits += 1;
      const top = Mo.div(ns.py, FP) - Mo.flameH(s.heat) + 2, bot = Mo.div(ns.py, FP);
      const who = ns.hz.filter((h) => h.kind !== K_NONE && Mo.hits(Mo.hazBox(h, ext), PX + 1, top, PX + 7, bot)).map((h) => 'k' + h.kind);
      r.hitLog.push(ns.score + ':' + who.join('+') + (ns.ground ? 'g' : 'a'));
    }
    if (ns.heat > s.heat) r.kindles += 1;
    if (ns.mode === 1) r.pickups += pred.picked;
    r.full = ns.full;
    r.maxSpeed = Math.max(r.maxSpeed, ns.speed);
    if (opts.onTick) opts.onTick(ns, mask);
    s = ns;
    r.score = s.score;
    if (s.mode === 2) { r.died = true; break; }
    if (s.score >= stopScore && (!opts.handoffOnGround || s.ground)) break;
  }
  return s;
}

function begin(C, src, seed) {
  C.start(src, seed);
  let s = null;
  for (let t = 1; t < 30; t++) s = C.tick(0);
  s = C.tick(64);
  s._prevHeld = false;
  return s;
}

function solverCfg(opts) { return { cap: opts.cap ?? 768, rampEvery: 10, ...(opts.solver || {}) }; }

async function runOne(C, src, botName, seed, opts) {
  const ext = opts.ext || null;
  const r = newResult(seed, botName);
  const maxScore = opts.maxScore ?? 200000;
  let s = begin(C, src, seed);
  if (botName === 'cruise') {
    const lead = B.makeSolver(solverCfg(opts));
    s = play(C, s, (x) => lead.act(x, ext), { ...opts, handoffOnGround: true }, r, opts.handoff ?? 20000);
    if (!r.died) { const nv = B.makeNaive(opts.naive || {}); s = play(C, s, (x) => nv.act(x, ext), opts, r, maxScore); }
  } else {
    const bot = botName === 'naive' ? B.makeNaive(opts.naive || {}) : B.makeSolver(solverCfg(opts));
    s = play(C, s, (x) => bot.act(x, ext), opts, r, maxScore);
    if (bot.stats) r.stats = { ...bot.stats };
  }
  return r;
}

// the solver plays to `handoff` once; returns a snapshot to branch naive variants from
function leadSnapshot(C, src, seed, opts) {
  const ext = opts.ext || null;
  const r = newResult(seed, 'lead');
  const lead = B.makeSolver(solverCfg(opts));
  const s = play(C, begin(C, src, seed), (x) => lead.act(x, ext), { ...opts, handoffOnGround: true }, r, opts.handoff ?? 20000);
  return { heap: C.M.HEAPU8.slice(), s, r };
}

function fromSnapshot(C, snap, act, opts, maxScore, label) {
  C.M.HEAPU8.set(snap.heap);
  const r = { ...newResult(snap.r.seed, label), ticks: snap.r.ticks, hits: snap.r.hits, hitLog: [...snap.r.hitLog] };
  play(C, { ...snap.s }, act, opts, r, maxScore);
  return r;
}

module.exports = { runOne, predict, compare, play, begin, leadSnapshot, fromSnapshot, newResult };
