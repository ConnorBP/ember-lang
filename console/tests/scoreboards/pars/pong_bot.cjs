'use strict';
// A human-like Ember Pong player (the left paddle) for the par calibration. It plays through real button masks only:
// UP and DOWN to move, A with no direction to smash. It sees the balls `lat` ticks late, so it reacts to where a ball
// was, predicts the crossing at x = X_HIT from that, and errs by z * (S0 + K * px to go) with z drawn again at each
// bounce or new ball. See human.cjs for the two models and the seeds.
const Hm = require('./human.cjs');
const UP = 4, DOWN = 8, A = 16, RIGHT = 2;
const FP = 256, TOP = 18, BOT = 133, BALL_R = 2, X_HIT = 20, MID = 75;
const PARAMS = {
  FP, TOP, BOT, BALL_R, X_HIT, MID, WIN_SCORE: 7, CAP_TICKS: 216000, SMASH_TTC: 4, SMASH_ALIGN: 3,
  SMASH_ROLL: 'per approach: smash with chance smashP at believed ticks-to-contact 4 +- press, if within 3 px and p_cd[0] == 0',
  DRIFT: 'to y 75 when no ball comes', LAT_POOL: 'practiced: [6, 8, 10][(seed - 1) % 3]',
};
const FIELDS = {
  mode: 'g_mode', state: 'g_state', s0: 'g_score0', s1: 'g_score1', mt: 'g_match_ticks',
  py0: 'p_y[0]', py1: 'p_y[1]', ph0: 'p_h[0]', cd0: 'p_cd[0]',
  a0: 'b_act[0]', x0: 'b_x[0]', y0: 'b_y[0]', vx0: 'b_vx[0]', vy0: 'b_vy[0]', sp0: 'b_spin[0]',
  a1: 'b_act[1]', x1: 'b_x[1]', y1: 'b_y[1]', vx1: 'b_vx[1]', vy1: 'b_vy[1]', sp1: 'b_spin[1]',
};

// where a ball moving left crosses x = X_HIT: { y, ticks }, with the spin added each tick and the wall reflections
function predict(b, spin) {
  let x = b.x / FP, y = b.y / FP, vx = b.vx / FP, vy = b.vy / FP, sp = b.sp / FP;
  let n = 0;
  while (x > X_HIT && n < 200) {
    if (spin) vy += sp;
    x += vx; y += vy; n++;
    if (y < TOP + BALL_R) { y = 2 * (TOP + BALL_R) - y; vy = -vy; sp *= 0.7; }
    if (y > BOT - BALL_R) { y = 2 * (BOT - BALL_R) - y; vy = -vy; sp *= 0.7; }
  }
  return { y, ticks: n };
}

function latOf(model, seed) {
  const m = Hm.MODELS[model];
  return m.latPool ? m.latPool[(seed - 1) % m.latPool.length] : m.lat;
}

function makeBot(model, tier, seed) {
  const m = Hm.MODELS[model], r = Hm.rng(Hm.seedOf('ember_pong', model, tier, seed));
  const lat = latOf(model, seed);
  const hist = [];
  let z = 0, readKey = '', hold = 0, holdDir = 0, smashPlan = -99, decided = false;
  return function act(s) {
    hist.push(s);
    const d = hist[Math.max(0, hist.length - 1 - lat)];
    const dp = hist[Math.max(0, hist.length - 1 - m.latSelf)];
    const balls = [];
    if (d.a0 && d.vx0 < 0) balls.push({ x: d.x0, y: d.y0, vx: d.vx0, vy: d.vy0, sp: d.sp0, k: 0 });
    if (d.a1 && d.vx1 < 0) balls.push({ x: d.x1, y: d.y1, vx: d.vx1, vy: d.vy1, sp: d.sp1, k: 1 });
    balls.sort((p, q) => p.x - q.x);
    const pad = dp.py0 / FP;   // p_y is the paddle centre
    let target = MID, ttc = 999;
    if (balls.length) {
      const b = balls[0];
      const key = b.k + ':' + Math.sign(b.vx) + ':' + Math.sign(b.vy);
      if (key !== readKey) { readKey = key; z = Hm.normal(r); decided = false; }
      const p = predict(b, m.spin);
      const dist = b.x / FP - X_HIT;
      target = m.blend * p.y + (1 - m.blend) * (b.y / FP) + z * (m.predS0 + m.predK * dist);
      ttc = p.ticks - lat;
      if (!decided) {
        decided = true;
        smashPlan = (r() % 1000) < m.smashP * 1000 ? PARAMS.SMASH_TTC + (Hm.uniform(r, 0, 2 * m.press) - m.press) : -99;
      }
    }
    let dir = 0;
    if (hold > 0) { hold--; dir = holdDir; }
    else {
      const diff = target - pad;
      if (Math.abs(diff) > m.dead) { dir = Math.sign(diff); hold = m.minHold - 1; holdDir = dir; }
    }
    let mask = dir < 0 ? UP : dir > 0 ? DOWN : 0;
    if (smashPlan !== -99 && ttc === smashPlan && dp.cd0 === 0 && Math.abs(target - pad) <= PARAMS.SMASH_ALIGN) { mask = A; smashPlan = -99; }
    return mask;
  };
}

// one match from the title; returns { win, ticks, s0, s1, lat }
function runOne(M, H, src, o) {
  const c = H.loadCart(M, { src, online: false, seed: o.seed, fields: FIELDS, withLb: false });
  c.tick(0);
  for (let i = 0; i < o.tier; i++) { c.tick(RIGHT); c.tick(0); }
  let s = c.tick(A);
  const bot = makeBot(o.model, o.tier, o.seed);
  let n = 0;
  while (s.mode === 1 && n < PARAMS.CAP_TICKS) { s = c.tick(bot(s)); n++; }
  return { win: s.mode !== 1 && s.s0 >= PARAMS.WIN_SCORE ? 1 : 0, ticks: s.mt, s0: s.s0, s1: s.s1, lat: latOf(o.model, o.seed) };
}

module.exports = { PARAMS, FIELDS, runOne, makeBot, latOf };
