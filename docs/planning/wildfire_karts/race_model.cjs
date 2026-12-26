#!/usr/bin/env node
// race_model.cjs - the race of WILDFIRE KARTS in whole numbers, without pictures. The design's numbers were found and checked with it; the cart
// uses the same formulas (Ember divides like C: towards zero), so the builder can compare. Node only, writes nothing.
//   node race_model.cjs            every track: lap times of five ways to drive, and what each corner costs braking against drifting
//   node race_model.cjs cup [N]    N cups (default 40) of each kind of player against the seven rivals: places, points, trophies
//   node race_model.cjs test       the check the cart's test must repeat: the same driver with drift, without drift, and with drift but no push
//   node race_model.cjs lanes      hairpins entered from five lanes, braking against drifting: why the choice is real
//   node race_model.cjs data       the tables as Ember text: console/carts/wildfire_karts/tracks.ember is exactly this output
'use strict';
const T = (a, b) => Math.trunc(a / b);
const clamp = (v, a, b) => (v < a ? a : v > b ? b : v);

// ---- numbers of the design (section 3 of design_WILDFIRE_KARTS.md)
const N = {
  TOP: 3584,        // 14 units a tick, in 1/256 unit
  ACC: 44,          // pull away: (ACC * (4/3 target - speed)) / target a tick
  BRAKE: 64, COAST: 14,
  STEER: 30,        // sideways units a tick at top speed with full lock
  BITE: 10,         // that much more while the brake is down: braking turns the nose in
  PUSH: 16,         // tenths: a bend of 10 pushes 16 units a tick at top speed; grows with the square of the speed
  DR_IN: 27, DR_ST: 20,   // a drift turns in by 27, the d-pad adds or takes 20
  DR_TOP: 95,       // top speed while drifting, percent
  DR_SWING: 9,      // ticks the tail swings out before the drift bites
  DR_LOSS: 86,      // letting go without sparks: speed becomes this percent
  TIER: [0, 120, 210, 300], BOOST_T: [0, 32, 58, 92], BOOST: 124,
  GRASS: 45, EDGE: 1000, WALL: 1700,
};
const SEG = 200, LAPS = 3;

// ---- the tracks: [segments, bend] pairs; + bends right
const TRACKS = [
  { name: 'HEARTH LANE', runs: [[13, 0], [10, -14], [7, 0], [9, 24], [9, 0], [11, -13], [7, 0], [8, 32], [11, 0], [9, -23], [11, 0]] },
  { name: 'LOTUS PIER', runs: [[12, 0], [9, 25], [6, 0], [3, -42], [3, 42], [9, 0], [9, -31], [8, 0], [10, 15], [5, 0], [8, -25], [9, 0], [3, 42], [3, -42], [10, 0], [9, 32], [10, 0]] },
  { name: 'FROSTBELL PASS', runs: [[11, 0], [10, 32], [7, 0], [9, -24], [5, 0], [9, 24], [7, 0], [3, 43], [3, -43], [7, 0], [12, -15], [5, 0], [10, -33], [8, 0], [11, 32], [9, 0]] },
  { name: 'WILDFIRE RIM', runs: [[10, 0], [9, -33], [6, 0], [3, 43], [3, -43], [6, 0], [11, 33], [5, 0], [9, -26], [6, 0], [3, -44], [3, 44], [6, 0], [12, -33], [6, 0], [9, 25], [5, 0], [10, -34], [9, 0]] },
];
function build(t) {
  const cv = [], corners = [];
  const runs = t.runs;
  for (let i = 0; i < runs.length; i++) {
    const [n, c] = runs[i];
    if (c !== 0) {
      const a = Math.abs(c), z = n <= 3 ? 3 : a >= 30 ? 2 : a >= 20 ? 1 : 0;
      const prev = corners[corners.length - 1];
      if (!(z === 3 && prev && prev.kind === 3 && prev.seg + 3 === cv.length && !prev.second)) corners.push({ seg: cv.length, len: z === 3 ? 6 : n, bend: c, kind: z, right: c > 0 ? 1 : 0 });
      else prev.second = true;
    }
    for (let k = 0; k < n; k++) cv.push(c);
  }
  for (let p = 0; p < 2; p++) {                   // two rounds of smoothing, so a bend eases in and out
    const first = cv[0]; let prev = cv[cv.length - 1];
    for (let i = 0; i < cv.length; i++) { const cur = cv[i], nx = i === cv.length - 1 ? first : cv[i + 1]; cv[i] = T(prev + 2 * cur + nx, 4); prev = cur; }
  }
  return { name: t.name, cv, n: cv.length, len: cv.length * SEG, corners };
}
const BUILT = TRACKS.map(build);

function newKart(x) { return { acc: N.ACC, steer: N.STEER, spin: 0, safe: 0, bell: 0, big: 0, ice: 0, z: 0, x, spd: 0, st: 0, dr: 0, sw: 0, ch: 0, tier: 0, boost: 0, lap: 0, t: 0, grass: 0, turbos: [0, 0, 0, 0], stutter: 0 }; }
// one tick of a kart; inp = { dir -1..1, drift, brake }; opt.boostOff = the control (drift gives nothing)
function step(k, inp, trk, top, opt) {
  const o = opt || {};
  let target = top;
  if (k.spin > 0) { k.spin--; inp = { dir: 0, drift: false, brake: false }; target = T(top * 30, 100); }
  if (k.safe > 0) k.safe--;
  if (k.bell > 0) k.bell--;
  if (k.big > 0) k.big--;
  if (k.boost > 0) target = T(top * N.BOOST, 100);
  const off = Math.abs(k.x) > N.EDGE;
  if (off && k.big === 0) { target = T(top * N.GRASS, 100); k.grass++; k.boost = 0; }
  k.st = clamp(k.st + clamp(inp.dir * 16 - k.st, -4, 4), -16, 16);
  // drift
  if (k.dr === 0 && k.ice === 0 && inp.drift && inp.dir !== 0 && k.spd > T(top * 45, 100) && !off) { k.dr = inp.dir; k.sw = N.DR_SWING; k.ch = 0; k.tier = 0; k.boost = 0; }   // a drift ends a push
  const c = trk.cv[T(T(k.z, 256), SEG) % trk.n];
  if (k.dr !== 0) {
    target = T(target * N.DR_TOP, 100);
    if (k.sw > 0) k.sw--;
    else if (c * k.dr >= 18 && k.ice === 0) { k.ch += 3; while (k.tier < 3 && k.ch >= N.TIER[k.tier + 1]) k.tier++; }
    if (off || !inp.drift) {
      if (!off && k.tier > 0) { if (!o.boostOff) k.boost = N.BOOST_T[k.tier]; k.turbos[k.tier]++; }
      else if (!off && k.sw === 0) { k.spd = T(k.spd * N.DR_LOSS, 100); k.stutter++; }     // let go while the tail still swings out: nothing lost
      k.dr = 0; k.ch = 0; k.tier = 0;
    }
  }
  if (inp.brake) k.spd -= N.BRAKE;
  else if (k.spd < target) { k.spd += T(k.acc * (target + T(target, 3) - k.spd), target) + (k.boost > 0 ? 90 : 0); if (k.spd > target) k.spd = target; }
  if (k.spd > target) { k.spd -= off ? 36 : 14; if (k.spd < target) k.spd = target; }
  if (k.spd < 0) k.spd = 0;
  let side;
  if (k.dr !== 0) side = k.sw > 0 ? -k.dr * 10 : k.dr * N.DR_IN + T(k.st * N.DR_ST, 16);
  else side = T(k.st * (k.steer + (inp.brake ? N.BITE : 0)), 16);
  if (k.ice > 0) { side = T(side * 40, 100); k.ice--; }
  const s = T(k.spd * 100, N.TOP);                // percent of the common top speed
  const lat = T(side * s, 100) - T(T(c * N.PUSH * s, 100) * s, 1000);
  k.x = clamp(k.x + lat, -N.WALL, N.WALL);
  if (Math.abs(k.x) === N.WALL) k.spd = T(k.spd * 97, 100);
  if (k.boost > 0) k.boost--;
  k.z += k.spd + T(k.spd * T(k.x * c, 1000), 800); k.t++;          // the inside of a bend is the shorter way
  if (k.z >= trk.len * 256) { k.z -= trk.len * 256; k.lap++; }
}

// ---- ways to drive. A driver sees the next corner board (at most 1400 units ahead), like the player
function ahead(k, trk) {
  const z = T(k.z, 256); let best = null, bd = 1e9;
  for (const c of trk.corners) { let d = c.seg * SEG - z; const e = d + c.len * SEG; if (e < 0) d += trk.len; const st = d; if (st < bd && (st >= 0 || e > 0)) { bd = st; best = c; } }
  return { c: best, d: bd, end: bd + best.len * SEG };
}
function goto(k, x, dead) { const e = x - k.x; return e > dead ? 1 : e < -dead ? -1 : 0; }
function drive(style) {
  // style: drift = the kinds of corner it drifts; brake = brakes when it sees that it will run wide; line = moves to the inside before a corner
  return function (k, trk) {
    const a = ahead(k, trk), c = a.c, sg = c.bend > 0 ? 1 : -1, s = T(k.spd * 100, N.TOP);
    const inCorner = a.d <= 0 && a.end > 0;
    const drifts = style.drift && style.drift.has(c.kind);
    // a zigzag is two corners for the driver who looks at it: the half he is in
    const half2 = c.kind === 3 && a.d < -T(c.len * SEG, 2), sgn = half2 ? -sg : sg, end = c.kind === 3 && !half2 ? a.end - T(c.len * SEG, 2) : a.end;
    if (k.dr !== 0) return { dir: goto(k, k.dr * 300, 80), drift: !(end < 120 || (a.d > 100)), brake: false };
    if (drifts && k.boost === 0 && a.d < 60 && end > 450 && !half2) return { dir: sg, drift: true, brake: false };
    if (inCorner || a.d < 700) {
      let brake = false;
      if (style.brake && !(drifts && a.d > 0)) {
        const push = T(T(Math.abs(c.bend) * N.PUSH * s, 100) * s, 1000), out = push - T(28 * s, 100), ticks = T(Math.max(0, inCorner ? end : end - a.d) * 256, Math.max(k.spd, 900));
        brake = a.d < 40 && out > 0 && out * ticks > 850 + sgn * k.x;
      }
      const goal = inCorner ? sgn * 700 : (drifts ? sg * 100 : (style.line ? sg * 650 : 0));
      return { dir: goto(k, goal, 60), drift: false, brake };
    }
    return { dir: goto(k, 0, 200), drift: false, brake: false };
  };
}
const STYLES = {
  'flat out': drive({}),
  'flat out, good line': drive({ line: true }),
  'brake only': drive({ brake: true }),
  'brake, good line': drive({ brake: true, line: true }),
  'drift everything': drive({ drift: new Set([0, 1, 2, 3]) }),
  'drift 2+3, brake zigzag': drive({ drift: new Set([1, 2]), brake: true, line: true }),
  'drift 1+2+3, brake zigzag': drive({ drift: new Set([0, 1, 2]), brake: true, line: true }),
};
function solo(trk, style, opt, laps) {
  const k = newKart(0); let guard = 0;
  while (k.lap < (laps || LAPS) && guard++ < 60000) step(k, STYLES[style](k, trk, N.TOP), trk, N.TOP, opt);
  return k;
}
// seconds for one corner from 1000 units before it to 1600 after it, at top speed, one way of driving it
function cornerCost(trk, i, style) {
  const c = trk.corners[i], z0 = c.seg * SEG - 1000, z1 = c.seg * SEG + c.len * SEG + 1600;
  const k = newKart(0); k.z = ((z0 + trk.len) % trk.len) * 256; k.spd = N.TOP; let gone = 0, t = 0;
  while (gone < (z1 - z0) * 256 && t < 3000) { const b = k.spd; step(k, STYLES[style](k, trk, N.TOP), trk, N.TOP); gone += k.spd; t++; }
  return { t, k };
}
// ---- a whole race with items ------------------------------------------------------------------------------------------------------
// top speed %, pull, steer; then as a rival: the corners it drifts, whether it takes the inside line, its lane on a straight, how often in a
// hundred corners it gets one wrong, how well it uses items (percent), and
// its form: a few percent of speed it lacks as a rival, so the field spreads out (the player's own kart never has it)
const DRIVERS = [
  { name: 'ROMI',    top: 100, acc: 44, steer: 30, drift: [1, 2], line: true,  lane: 0,    err: 22, skill: 70, form: 0 },
  { name: 'WICK',    top: 99,  acc: 48, steer: 30, drift: [2],    line: true,  lane: -350, err: 20, skill: 50, form: -2 },
  { name: 'TUCK',    top: 98,  acc: 50, steer: 31, drift: [1],    line: true,  lane: 300,  err: 12, skill: 60, form: -3 },
  { name: 'COIL',    top: 100, acc: 42, steer: 31, drift: [0, 1, 2, 3], line: false, lane: 500, err: 20, skill: 55, form: 0 },
  { name: 'CLINKER', top: 101, acc: 44, steer: 29, drift: [1, 2], line: false, lane: -200, err: 30, skill: 90, form: 0 },
  { name: 'NIX',     top: 99,  acc: 52, steer: 30, drift: [1, 2], line: true,  lane: -600, err: 34, skill: 65, form: -1 },
  { name: 'KETTLE',  top: 102, acc: 40, steer: 29, drift: [],     line: true,  lane: 150,  err: 26, skill: 45, form: -3 },
  { name: 'CAIRN',   top: 103, acc: 36, steer: 28, drift: [2],    line: false, lane: 600,  err: 24, skill: 40, form: -5 },
];
const PTS = [10, 8, 6, 5, 4, 3, 2, 1];
const PEPPER = 1, BALL = 2, BRIAR = 3, BELL = 4;
// chance in a hundred by place 1..8: pepper, ball, briar, bell; then the chance that it is the BIG one
const ODDS = [[8, 12, 45, 35, 0], [18, 30, 27, 25, 0], [24, 36, 20, 20, 5], [30, 36, 14, 20, 15], [36, 34, 10, 20, 30], [42, 32, 6, 20, 45], [50, 30, 0, 20, 60], [56, 26, 0, 18, 75]];
const BOXROWS = [[9, 42, 62, 97], [7, 35, 71, 99, 119], [8, 39, 67, 85, 101], [7, 35, 65, 109, 125]];     // segment of each row, three lanterns side by side
// what lies on the road besides: [kind, segment, lane, a, b]
//   PAD   a strip that pushes: half width 220, 240 long, 40 ticks of boost
//   BARREL rolls from edge to edge and back; a = its start in the 300 tick round
//   ICE   a = its last segment, b = its right edge (lane = its left edge): steering 40 percent, a drift neither starts nor gathers sparks
//   FIRE  a = its start in the 180 tick round: 90 quiet, 45 glowing, 45 burning
const PAD = 1, BARREL = 2, ICE = 3, FIRE = 4;
const THINGS = [
  [[PAD, 26, -520], [PAD, 45, 0], [PAD, 79, 520]],
  [[BARREL, 39, 0, 0], [PAD, 53, 500], [BARREL, 65, 0, 150], [BARREL, 86, 0, 75], [BARREL, 103, 0, 225], [PAD, 122, -500]],
  [[ICE, 31, -1000, 35, -150], [ICE, 54, -1000, 56, 1000], [PAD, 104, 520], [ICE, 109, 150, 113, 1000], [PAD, 121, 0]],
  [[FIRE, 21, -420, 0], [FIRE, 21, 420, 90], [PAD, 34, 0], [FIRE, 50, 0, 45], [FIRE, 77, -420, 90], [FIRE, 77, 420, 0], [FIRE, 95, -450, 0], [FIRE, 95, 450, 0], [PAD, 128, 480]],
];
function barrelX(t, p) { const q = (t + p) % 300; return q < 150 ? -900 + 12 * q : 900 - 12 * (q - 150); }
function fireOn(t, p) { return (t + p) % 180 >= 135; }
const LANES = [-560, 0, 560];
const SPIN = 46, SAFE = 100;
const GRID = [[0, 400], [90, -400], [180, 400], [270, -400], [360, 400], [450, -400], [540, 400], [630, -400]];   // units behind the line, lane
function rng(seed) { let x = seed >>> 0 || 1; return (n) => { x ^= x << 13; x >>>= 0; x ^= x >>> 17; x ^= x << 5; x >>>= 0; return x % n; }; }

function race(ti, order, player, pstyle, rnd, opt) {
  const o = opt || {}, trk = BUILT[ti], ks = [];
  const L = trk.len * 256;
  order.forEach((d, i) => {
    const D = DRIVERS[d], k = newKart(GRID[i][1]);
    Object.assign(k, { d, acc: D.acc, steer: D.steer, item: 0, itemBig: 0, roll: 0, use: 0, err: 0, errc: null, seen: null, hits: 0, me: d === player, z: L - GRID[i][0] * 256 - 1, lap: -1, fin: 0, place: 0, prog: 0 });
    k.brain = k.me ? pstyle.brain : drive({ drift: new Set(D.drift), brake: true, line: D.line });
    k.errp = k.me ? pstyle.err : D.err + (o.errAdd || 0); k.skill = k.me ? pstyle.skill : D.skill; k.lag = [];
    ks.push(k);
  });
  const boxes = []; BOXROWS[ti].forEach((s) => LANES.forEach((x) => boxes.push({ z: s * SEG + 100, x, t: 0 })));
  const balls = [], briars = []; let t = 0, fin = 0, mercy = 480;
  const rel = (a, b) => { let d = (b - a) % trk.len; if (d < 0) d += trk.len; return d > trk.len / 2 ? d - trk.len : d; };
  const me = ks.find((k) => k.me);
  function hit(k) {
    if (k.spin > 0 || k.safe > 0) return false;
    if (k.bell > 0) { k.bell = 0; k.safe = 40; return true; }
    k.spin = SPIN; k.safe = SPIN + SAFE; k.spd = T(k.spd * 45, 100); k.boost = 0; k.big = 0; k.dr = 0; k.ch = 0; k.tier = 0; k.hits++; if (k.me) mercy = 360; return true;
  }
  while (fin < 8 && t++ < 60 * 60 * 4) {
    if (mercy > 0) mercy--;
    ks.forEach((k) => { k.prog = k.lap * trk.len + T(k.z, 256); });
    const live = ks.slice().sort((a, b) => (a.fin && b.fin ? a.fin - b.fin : a.fin ? -1 : b.fin ? 1 : b.prog - a.prog));
    live.forEach((k, i) => { k.place = i + 1; });
    if (me.fin && t > me.fin + 600) break;                       // the rest is settled by where they are
    for (const k of ks) {
      const z = T(k.z, 256);
      let top = T(N.TOP * DRIVERS[k.d].top, 100);
      if (!k.me) {
        const gap = k.prog - me.prog;                            // the band: at most a few percent, by the distance to the player
        top = T(top * ((o.rival || 100) + DRIVERS[k.d].form), 100);
        top = T(top * (1000 + clamp(T(-gap, 50), -(o.wait || 50), 30)), 1000);
      }
      const a = ahead(k, trk);
      if (a.c !== k.errc) { k.errc = a.c; k.err = rnd(100) < k.errp ? 1 + rnd(3) : 0; k.dodge = rnd(100) < k.skill + 25 ? 1 : 0; }
      let inp = k.brain(k, trk, top);
      if (a.d < 80 && a.end > 0) {
        if (k.err === 1 && a.d > -260) inp = { dir: 0, drift: false, brake: false };                       // late: runs wide
        if (k.err === 2 && k.dr !== 0 && a.end < a.c.len * 110) inp = { dir: inp.dir, drift: false, brake: false };   // lets go too early
        if (k.err === 3 && a.d > -500) inp = { dir: a.c.right ? 1 : -1, drift: false, brake: k.spd > 1500 };       // brakes far too much
      }
      if (!k.me && a.d > 700 && k.dr === 0) inp.dir = goto(k, DRIVERS[k.d].lane, 60);
      // answers to what is on the road: a briar ahead, a ball behind
      if (k.dr === 0) {
        for (const b of briars) { const d = rel(z, b.z); if (d > 0 && d < 420 && Math.abs(b.x - k.x) < 230 && rnd(100) < k.skill) { inp.dir = b.x > k.x ? -1 : 1; if (Math.abs(k.x) > 760) inp.dir = k.x > 0 ? -1 : 1; } }
        for (const b of balls) { const d = rel(b.z, z); if (b.own !== k && d > 0 && d < 260 && Math.abs(b.x - k.x) < 240 && rnd(200) < k.skill) inp.dir = b.x > k.x ? -1 : 1; }
      }
      if (k.dr === 0 && o.things !== false) for (const h of THINGS[ti]) if (h[0] === BARREL || h[0] === FIRE) {
        const d = rel(z, h[1] * SEG + 100); if (d < 40 || d > 620) continue;
        const when = t + T(d * 256, Math.max(k.spd, 1000)), x = h[0] === BARREL ? barrelX(when, h[3]) : h[2];
        if ((h[0] === BARREL || fireOn(when, h[3]) || fireOn(when + 20, h[3])) && Math.abs(x - k.x) < 300 && k.dodge !== 0) inp = { dir: Math.abs(k.x) > 700 ? (k.x > 0 ? -1 : 1) : (x > k.x ? -1 : 1), drift: false, brake: false };
      }
      if (k.fin) inp = { dir: goto(k, 0, 100), drift: false, brake: false };
      const before = k.lap;
      step(k, inp, trk, top, { boostOff: k.me && o.boostOff });
      if (k.lap > before && k.lap >= LAPS && !k.fin) { k.fin = t; fin++; }
      // pads, ice, barrels, fire
      if (o.things !== false) for (const h of THINGS[ti]) {
        const d = rel(h[1] * SEG + 100, z);
        if (h[0] === PAD) { if (Math.abs(d) < 120 && Math.abs(k.x - h[2]) < 220 && k.spin === 0 && k.boost < 40) k.boost = 40; }
        else if (h[0] === ICE) { if (z >= h[1] * SEG && z < (h[3] + 1) * SEG && k.x > h[2] && k.x < h[4]) k.ice = 2; }
        else if (Math.abs(d) < 50) { const x = h[0] === BARREL ? barrelX(t, h[3]) : h[2]; if ((h[0] === BARREL || fireOn(t, h[3])) && Math.abs(k.x - x) < 200) hit(k); }
      }
      // lanterns
      if (k.roll > 0) { if (--k.roll === 0) { const od = ODDS[k.place - 1]; let r = rnd(100), i = 0; while (r >= od[i]) { r -= od[i]; i++; } k.item = i + 1; k.itemBig = rnd(100) < od[4] ? 1 : 0; k.use = 30 + rnd(100); } }
      if (k.item === 0 && k.roll === 0 && !k.fin && o.items !== false) for (const b of boxes) if (b.t === 0 && Math.abs(rel(b.z, z)) < 60 && Math.abs(b.x - k.x) < 200) { b.t = 200; k.roll = 45; break; }
      if (k.use > 0) k.use--;
      if (k.item && k.use === 0 && k.spin === 0 && !k.fin) {
        let go = false; const kind = k.item, wait = 100 - k.skill;
        if (kind === PEPPER) go = a.d > 900 || a.end < 200 && a.d < 0;
        if (kind === BELL) go = balls.some((b) => b.own !== k && rel(b.z, z) > 0 && rel(b.z, z) < 700) || rnd(300) === 0;
        if (kind === BRIAR) go = ks.some((q) => q !== k && rel(T(q.z, 256), z) > 60 && rel(T(q.z, 256), z) < 700) || rnd(400) === 0;
        if (kind === BALL) { const q = ks.filter((q) => q !== k && !q.fin && rel(z, T(q.z, 256)) > 80 && rel(z, T(q.z, 256)) < (k.itemBig ? 1600 : 1000)); go = q.some((v) => (k.itemBig || Math.abs(v.x - k.x) < 220) && !(v.me && (mercy > 0 || balls.some((b) => b.prey === me)))); }
        // fair to the player: no ball from less than 600 units behind the player, no briar right in front of them, so there is always time to answer
        const md = rel(z, T(me.z, 256)), near = !k.me && Math.abs(me.x - k.x) < 400;
        if (near && kind === BALL && md > 0 && md < 600) go = false;
        if (near && kind === BRIAR && md < 0 && md > -600) go = false;
        if (go && rnd(100) >= wait * 0.9) {
          k.item = 0;
          if (kind === PEPPER) { k.boost = k.itemBig ? 120 : 60; k.big = k.itemBig ? 120 : 0; if (k.dr) { k.dr = 0; } }
          if (kind === BELL) k.bell = k.itemBig ? 480 : 300;
          if (kind === BRIAR) (k.itemBig ? [-330, 0, 330] : [0]).forEach((dx) => { briars.push({ z: (z - 110 + trk.len) % trk.len, x: clamp(k.x + dx, -900, 900), t }); if (briars.length > 8) briars.shift(); });
          if (kind === BALL) { let prey = null, bd = 1e9; for (const q of ks) { const d = rel(z, T(q.z, 256)); if (q !== k && !q.fin && d > 60 && d < bd) { bd = d; prey = q; } } balls.push({ own: k, prey, big: k.itemBig, z: (z + 90) % trk.len, x: k.x, t: k.itemBig ? 360 : 240 }); }
        } else k.use = 20;
      }
    }
    for (const b of boxes) if (b.t > 0) b.t--;
    for (const b of balls) {
      b.z = (b.z + 20) % trk.len; b.t--;
      if (b.big && b.prey) b.x += clamp(b.prey.x - b.x, -6, 6);
      for (const k of ks) if (k !== b.own && b.t > 0 && Math.abs(rel(b.z, T(k.z, 256))) < 45 && Math.abs(b.x - k.x) < 190) { if (hit(k)) b.t = 0; }
      for (const r of briars) if (b.t > 0 && Math.abs(rel(b.z, r.z)) < 40 && Math.abs(b.x - r.x) < 170) { b.t = 0; r.gone = 1; }
    }
    for (const r of briars) for (const k of ks) if (!r.gone && Math.abs(rel(r.z, T(k.z, 256))) < 45 && Math.abs(r.x - k.x) < 180) { if (hit(k)) r.gone = 1; }
    for (let i = balls.length - 1; i >= 0; i--) if (balls[i].t <= 0) balls.splice(i, 1);
    for (let i = briars.length - 1; i >= 0; i--) if (briars[i].gone) briars.splice(i, 1);
    for (let i = 0; i < 8; i++) for (let j = i + 1; j < 8; j++) {     // bumps: side by side they push apart; the one behind loses a little speed
      const p = ks[i], q = ks[j], dz = rel(T(p.z, 256), T(q.z, 256)), dx = q.x - p.x;
      if (Math.abs(dz) < 80 && Math.abs(dx) < 220) { const g = dx >= 0 ? 1 : -1, w = T(220 - Math.abs(dx), 12) + 2; p.x -= g * w; q.x += g * w; const b = dz > 0 ? p : q; b.spd = T(b.spd * 995, 1000); }
    }
  }
  return ks.slice().sort((a, b) => (a.fin && b.fin ? a.fin - b.fin : a.fin ? -1 : b.fin ? 1 : b.prog - a.prog));
}
// the four kinds of player the cup is balanced for
const PLAYERS = {
  'first day (never brakes, no drift)': { brain: drive({}), err: 30, skill: 25 },
  'careful (brakes, no drift)': { brain: drive({ brake: true, line: true }), err: 18, skill: 50 },
  'learning (drifts hairpins, misses some)': { brain: drive({ brake: true, line: true, drift: new Set([2]) }), err: 28, skill: 60 },
  'good (reads the boards)': { brain: drive({ brake: true, line: true, drift: new Set([1, 2]) }), err: 10, skill: 85 },
};
function cup(name, seed, opt) {
  const rnd = rng(seed * 7919 + 13), pts = new Array(8).fill(0), tm = new Array(8).fill(0); let order = [7, 6, 5, 4, 3, 2, 1, 0]; const places = [], times = [], hits = [], gaps = [];
  for (let r = 0; r < 4; r++) {
    const res = race(r, order, 0, PLAYERS[name], rnd, opt);
    res.forEach((k, i) => { pts[k.d] += PTS[i]; tm[k.d] += k.fin || 99999; });
    const m = res.findIndex((k) => k.d === 0); places.push(m + 1); times.push(res[m].fin / 60); hits.push(res[m].hits); gaps.push((res[m].fin - res[0].fin) / 60);
    order = res.map((k) => k.d).reverse();                         // the winner starts last
  }
  const rank = pts.map((p, d) => ({ p, d, t: tm[d] })).sort((a, b) => b.p - a.p || a.t - b.t).findIndex((x) => x.d === 0) + 1;
  return { rank, points: pts[0], places, times, hits, gaps };
}
// ---- the tables as Ember text
function mapOf(trk, n, w, h) {                    // a closed little map: the bends of the track plus a steady turn that closes the round
  const k = 0.0074, tot = trk.cv.reduce((a, c) => a + c * k, 0), bias = (2 * Math.PI - tot) / trk.n; let a = 0, x = 0, y = 0; const p = [[0, 0]];
  for (const c of trk.cv) { a += c * k + bias; x += Math.sin(a); y -= Math.cos(a); p.push([x, y]); }
  const ex = x, ey = y; p.forEach((q, i) => { q[0] -= ex * i / trk.n; q[1] -= ey * i / trk.n; });
  const xs = p.map((q) => q[0]), ys = p.map((q) => q[1]), x0 = Math.min(...xs), x1 = Math.max(...xs), y0 = Math.min(...ys), y1 = Math.max(...ys), s = Math.min(w / (x1 - x0), h / (y1 - y0));
  const out = []; for (let i = 0; i < n; i++) { const q = p[Math.round(i * trk.n / n)]; out.push(Math.round((q[0] - (x0 + x1) / 2) * s + w / 2), Math.round((q[1] - (y0 + y1) / 2) * s + h / 2)); }
  return out;
}
const PAR = [[4560, 21000], [5640, 0], [5460, 0], [6000, 0]];        // the time to beat on each track, in ticks
function data() {
  const o = [], arr = (name, v, per, cm) => { if (cm) o.push('// ' + cm); o.push('const ' + name + ': i64[' + v.length + '] = ['); for (let i = 0; i < v.length; i += per) o.push('    ' + v.slice(i, i + per).join(', ') + (i + per < v.length ? ',' : '')); o.push('];'); };
  const flat = (rows, n, fill) => rows.flatMap((r) => { const f = r.flat(); while (f.length < n) f.push(fill); if (f.length > n) throw new Error('row too long'); return f; });
  o.push('// WILDFIRE KARTS - the four tracks, the eight drivers and the item odds, as data. This file is the output of', '//   node docs/planning/wildfire_karts/race_model.cjs data', '// Change the numbers there, look at what they do to the races, and write the output here again.', '');
  o.push('const NTRK: i64 = 4;', 'const NDRV: i64 = 8;', 'const LAPS: i64 = 3;', '');
  arr('TRK_N', BUILT.map((t) => t.n), 4, 'segments of a lap (200 units each)');
  const RL = Math.max(...TRACKS.map((t) => t.runs.length)) * 2 + 2;
  o.push('const RUN_ROW: i64 = ' + RL + ';');
  arr('TRK_RUN', flat(TRACKS.map((t) => t.runs), RL, 0), RL, 'the road: (segments, bend) pairs from the start line on; + bends right; a length of 0 ends the row. Smooth it twice after loading');
  o.push('const NBOARD: i64 = 8;');
  arr('TRK_BOARD', flat(BUILT.map((t) => t.corners.map((c) => [c.seg, c.len, c.kind, c.right])), 32, -1), 32, 'the corner boards: segment where the corner begins, its length, kind (0 BEND 1 CORNER 2 HAIRPIN 3 ZIGZAG), 1 = right. -1 = none');
  o.push('const NROW: i64 = 5;');
  arr('TRK_LAMP', flat(BOXROWS, 5, -1), 5, 'item lanterns: the segments that carry a row of three, at the lanes -560, 0, 560. -1 = none');
  o.push('const NTHING: i64 = 9;', 'const TH_PAD: i64 = 1;', 'const TH_BARREL: i64 = 2;', 'const TH_ICE: i64 = 3;', 'const TH_FIRE: i64 = 4;');
  arr('TRK_THING', flat(THINGS.map((r) => r.map((h) => h.concat([0, 0, 0]).slice(0, 5))), 45, 0), 45, 'what else lies there: (kind, segment, lane, a, b). PAD: nothing more. BARREL: a = start in its 300 tick round. ICE: from segment to a, from\n// lane to lane b. FIRE: a = start in its 180 tick round. Kind 0 = none');
  arr('TRK_PAR', PAR.map((p) => p[0]), 4, 'the time to beat, in ticks (the TIME flame)');
  const NP = 36; o.push('const NMAP: i64 = ' + NP + ';');
  arr('TRK_MAP', BUILT.flatMap((t) => mapOf(t, NP, 48, 36)), NP * 2, 'the little maps: ' + NP + ' points (x, y) of a closed line in a 48 x 36 box, evenly along the lap; point 0 is the start line');
  o.push('', '// drivers: 0 ROMI 1 WICK 2 TUCK 3 COIL 4 CLINKER 5 NIX 6 KETTLE 7 CAIRN');
  const D = (k) => DRIVERS.map((d) => d[k]);
  arr('DRV_TOP', D('top'), 8, 'top speed, percent'); arr('DRV_ACC', D('acc'), 8, 'pull'); arr('DRV_TURN', D('steer'), 8, 'steering');
  arr('DRV_LANE', D('lane'), 8, 'as a rival: its lane on a straight'); arr('DRV_ERR', D('err'), 8, 'how many corners in a hundred it gets wrong');
  arr('DRV_SKILL', D('skill'), 8, 'how well it answers and uses items, percent'); arr('DRV_FORM', D('form'), 8, 'percent of speed added as a rival');
  arr('DRV_DRIFTS', DRIVERS.map((d) => d.drift.reduce((a, k) => a | (1 << k), 0) | (d.line ? 16 : 0)), 8, 'bit k: it drifts corners of kind k; 16: it goes to the inside before a corner');
  arr('PLACE_PTS', PTS, 8, 'points for places 1 to 8');
  arr('GRID_AT', GRID.flat(), 16, 'the grid: units behind the line, lane');
  arr('ITEM_ODDS', ODDS.flat(), 5, 'by place 1 to 8: pepper, ball, briar, bell (percent), then the chance that it is the BIG one');
  return o.join('\n') + '\n';
}
Object.assign(module.exports = {}, { N, SEG, LAPS, TRACKS, BUILT, DRIVERS, ODDS, BOXROWS, THINGS, barrelX, fireOn, step, newKart, STYLES, PLAYERS, drive, solo, ahead, race, cup, rng });

if (require.main === module) {
  const sec = (t) => (t / 60).toFixed(2).padStart(6);
  if (process.argv[2] === 'data') {
    process.stdout.write(data());
  } else if (process.argv[2] === 'test') {
    // one kart alone on every track, twice the same driver; the third column is the control: a drift that gives no push
    let sum = [0, 0, 0];
    for (const t of BUILT) {
      const r = [solo(t, 'drift 2+3, brake zigzag').t, solo(t, 'brake, good line').t, solo(t, 'drift 2+3, brake zigzag', { boostOff: true }).t]; r.forEach((x, i) => { sum[i] += x; });
      console.log(t.name.padEnd(16), 'with drift', sec(r[0]), '  brakes instead', sec(r[1]), '  drift without a push', sec(r[2]));
    }
    console.log('the cup'.padEnd(16), 'with drift', sec(sum[0]), '  brakes instead', sec(sum[1]), '  drift without a push', sec(sum[2]));
  } else if (process.argv[2] === 'lanes') {
    console.log('ticks lost against flat out, entered from the outer edge ... to the inner edge; g = ticks in the grass');
    for (const t of BUILT) for (const c of t.corners) if (c.kind === 2) {
      const o = [-900, -500, 0, 500, 850].map((lane) => ['brake, good line', 'drift 2+3, brake zigzag'].map((st) => {
        const k = newKart((c.right ? 1 : -1) * lane), L = (c.len * SEG + 1600) * 256; k.z = (c.seg * SEG - 60) * 256; k.spd = N.TOP; let g = 0, n = 0;
        while (g < L && n < 2000) { step(k, STYLES[st](k, t), t, N.TOP); g += k.spd; n++; }
        return Math.round(n - L / 256 / 14) + (k.grass ? 'g' + k.grass : '');
      }).join(' | '));
      console.log(t.name.padEnd(15), 'segment', String(c.seg).padStart(3), ' brake | drift: ', o.map((x) => x.padEnd(12)).join(' '));
    }
  } else if (process.argv[2] === 'cup') {
    const n = +(process.argv[3] || 40), opt = JSON.parse(process.argv[4] || '{}'), av = (a) => a.reduce((x, y) => x + y, 0) / a.length;
    for (const p of Object.keys(PLAYERS)) {
      const c = []; for (let i = 0; i < n; i++) c.push(cup(p, i + 1, opt));
      const by = [0, 1, 2, 3].map((r) => av(c.map((x) => x.places[r])).toFixed(1)), tr = [1, 2, 3].map((k) => Math.round(100 * c.filter((x) => x.rank === k).length / n));
      console.log(p.padEnd(42), 'cup place', av(c.map((x) => x.rank)).toFixed(1), ' trophies 1/2/3 %', tr.join('/').padEnd(9), 'points', av(c.map((x) => x.points)).toFixed(1), ' race places', by.join(' '), ' times', [0, 1, 2, 3].map((r) => av(c.map((x) => x.times[r])).toFixed(0)).join(' '), ' hits a race', av(c.map((x) => av(x.hits))).toFixed(1), ' behind first s', [0, 1, 2, 3].map((r) => av(c.map((x) => x.gaps[r])).toFixed(1)).join(' '));
    }
  } else {
    for (const t of BUILT) {
      console.log('\n' + t.name + ': ' + t.n + ' segments, flat out ' + sec(t.len / 14) + ' s a lap');
      for (const s of Object.keys(STYLES)) { const k = solo(t, s); console.log('  ' + s.padEnd(27), 'race', sec(k.t), ' grass', sec(k.grass), ' boosts', k.turbos.slice(1).join('/'), ' stutters', k.stutter); }
      console.log('  corner costs over flat out (ticks): brake / drift / flat');
      t.corners.forEach((c, i) => {
        const base = (c.len * SEG + 2600) / 14;
        const r = ['brake, good line', 'drift everything', 'flat out'].map((s) => Math.round(cornerCost(t, i, s).t - base));
        console.log('   seg ' + String(c.seg).padStart(3) + ' len ' + String(c.len).padStart(2) + ' bend ' + String(c.bend).padStart(3) + ' ' + ['BEND', 'CORNER', 'HAIRPIN', 'ZIGZAG'][c.kind].padEnd(8), r.map((x) => String(x).padStart(5)).join(' '));
      });
    }
  }
}
