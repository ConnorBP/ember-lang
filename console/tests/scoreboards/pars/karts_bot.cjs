'use strict';
// Wildfire Karts for the par measurement (calibrate.cjs, pin.cjs): kinds of players in the cart itself, by buttons: one race on a track, or a whole cup.
// The driving is the reference model's (docs/planning/wildfire_karts/race_model.cjs: the cart's own rivals drive by it too), seen `lat` ticks late, with
// the mistakes of its rivals: too late into a corner, let go too early, braked far too much. What a run gives is the time on the clock, in ticks.
const path = require('path');
const Hm = require('./human.cjs');
const model = require(path.join(__dirname, '..', '..', '..', '..', 'docs', 'planning', 'wildfire_karts', 'race_model.cjs'));
const L = 1, R = 2, D = 8, A = 16, B = 32, DOWN = 8;
const SEG = 200, BARREL = 2, FIRE = 4;

// lat: ticks a thing is seen late; err: percent of the corners driven wrongly; dodge: percent of the barrels and fires answered; start: percent of the starts with a push
const PARAMS = {
  kinds: {
    first: { what: 'the first day: steers, never brakes, never drifts', style: {}, lat: 14, err: 30, dodge: 50, start: 0 },
    careful: { what: 'brakes for the red boards, does not drift', style: { brake: true, line: true }, lat: 10, err: 18, dodge: 75, start: 30 },
    learning: { what: 'drifts the hairpins, gets one corner in four wrong', style: { brake: true, line: true, drift: new Set([2]) }, lat: 8, err: 26, dodge: 85, start: 60 },
    good: { what: 'reads the boards', style: { brake: true, line: true, drift: new Set([1, 2]) }, lat: 5, err: 8, dodge: 100, start: 90 },
  },
  races: 6, cups: 3,
};
const M = { TITLE: 0, DRIVER: 1, NEXT: 2, RACE: 3, RESULT: 4, FLAMES: 5, CUP: 6, PODIUM: 7 };

// the hands of one player: from the state of the cart to the buttons, for one race
function hands(kind, r) {
  const K = PARAMS.kinds[kind], drive = model.drive(K.style), seen = [], pct = (n) => r() % 100 < n;
  let corner = null, err = 0, dodge = false, press = -1, item = 0;
  const push = pct(K.start) ? 168 + r() % 20 : 999;
  return (s, track) => {
    if (s.rs === 0) return s.pre >= push && s.pre < push + 4 ? B : 0;
    if (s.rs !== 1) return 0;
    const trk = model.BUILT[track];
    seen.push({ x: s.me.x, z: s.me.z, spd: s.me.spd, dr: s.me.dr, boost: s.me.boost });
    if (seen.length > K.lat + 1) seen.shift();
    // where the kart is now, in the lane it had `lat` ticks ago: the road is read ahead, the own kart is felt late
    const old = seen[0], k = { x: old.x, z: s.me.z, spd: old.spd, dr: s.me.dr, boost: s.me.boost };
    const a = model.ahead(k, trk);
    if (a.c !== corner) { corner = a.c; err = pct(K.err) ? 1 + r() % 3 : 0; dodge = pct(K.dodge); }
    let i = drive(k, trk, model.N.TOP);
    if (a.d < 80 && a.end > 0) {
      if (err === 1 && a.d > -260) i = { dir: 0, drift: false, brake: false };
      if (err === 2 && k.dr !== 0 && a.end < a.c.len * 110) i = { dir: i.dir, drift: false, brake: false };
      if (err === 3 && a.d > -500) i = { dir: a.c.right ? 1 : -1, drift: false, brake: k.spd > 1500 };
    }
    if (k.dr === 0 && dodge) for (const h of model.THINGS[track]) {
      if (h[0] !== BARREL && h[0] !== FIRE) continue;
      let d = (h[1] * SEG + 100 - Math.trunc(k.z / 256)) % trk.len; if (d < 0) d += trk.len;
      if (d < 40 || d > 620) continue;
      const when = s.t + Math.trunc(d * 256 / Math.max(k.spd, 1000)), x = h[0] === BARREL ? model.barrelX(when, h[3]) : h[2];
      if ((h[0] === BARREL || model.fireOn(when, h[3]) || model.fireOn(when + 20, h[3])) && Math.abs(x - k.x) < 300) i = { dir: Math.abs(k.x) > 700 ? (k.x > 0 ? -1 : 1) : (x > k.x ? -1 : 1), drift: false, brake: false };
    }
    let m = (i.dir < 0 ? L : i.dir > 0 ? R : 0) | (i.drift ? B : 0) | (i.brake ? D : 0);
    if (s.me.item > 0 && item === 0) press = s.t + 20 + r() % 60;
    item = s.me.item;
    if (item > 0 && s.t >= press && s.t % 8 === 0) m |= A;
    return m;
  };
}

// a save in which every track was driven once (slowly) and the WILD cup is open, so that any race can be chosen from the title
function openSave(over) {
  const v = new Array(45).fill(0);
  v[0] = 0x574B31; v[1] = 1; v[4] = 1;
  for (let t = 0; t < 4; t++) { v[28 + t] = 99998; v[32 + t] = 33332; }
  Object.assign(v, over || {});
  let h = 7771n;
  for (let i = 0; i < 44; i++) h = ((h ^ BigInt(v[i] & 0x7fffffff)) * 16777619n) & 0x7fffffffn;
  v[44] = Number(h);
  return v.map((x, i) => [i, x]);
}

// from the title to the end: S is a session of wildfire_karts_bots/lib.cjs that has just been started with openSave(). o: { kind, seed, track } one
// race, up to its result; { kind, seed, heat } a cup, up to the podium
function play(S, o) {
  const cup = o.track === undefined, r = Hm.rng(Hm.seedOf('wildfire_karts', o.kind, cup ? 10 + o.heat : o.track, o.seed)), driver = (o.seed + (cup ? 0 : o.track)) % 8;
  S.op(12, 1);                                          // the races run without drawing
  let s = S.st(0), t = 0, h = null, races = [];
  const tap = (m) => { s = S.st(m); s = S.st(0); s = S.st(0); };
  tap(0);
  if (cup && o.heat) tap(R);
  if (!cup) tap(DOWN);
  tap(A);
  for (let i = 0; i < 20 && s.me0 !== driver; i++) tap(R);
  tap(A);
  for (let i = 0; !cup && i < o.track; i++) tap(R);
  while (t++ < 120000) {
    let m = 0;
    if (s.mode === M.RACE) {
      if (!h) h = hands(o.kind, r);
      m = s.rs === 2 ? (t % 12 === 0 ? A : 0) : h(s, cup ? s.cupRace : o.track);
      if (s.rs === 2 && s.me.fin > 0 && races.length < (cup ? s.cupRace + 1 : 1)) races.push({ ticks: s.me.fin, place: s.me.place, grass: s.me.grass, hits: s.me.hits, push: s.me.push });
    } else {
      h = null;
      if ((!cup && s.mode === M.RESULT) || s.mode === M.PODIUM) break;
      m = t % 12 === 0 ? A : 0;
    }
    s = S.st(m);
  }
  const sl = S.slots(), me = driver;
  return { races, ticks: cup ? sl[14 + me] : races[0].ticks, place: cup ? s.cupPlace : races[0].place, driver, s };
}
// the row of one run for pars.json: [cup?, track or heat, kind, seed, driver, ticks, place, ticks in the grass]
function runOne(mod, H, src, o) {
  const lib = require('../../wildfire_karts_bots/lib.cjs');
  const S = mod.wkSess || (mod.wkSess = new lib.Sess(mod));
  if (!mod.wkSrc) mod.wkSrc = lib.instrument(src);
  S.start(mod.wkSrc, { saves: openSave(), seed: 1000 + o.seed });
  const r = play(S, o), cup = o.track === undefined;
  return { row: [cup ? 1 : 0, cup ? o.heat : o.track, o.kind, o.seed, r.driver, r.ticks, r.place, r.races.reduce((a, x) => a + x.grass, 0)] };
}
module.exports = { PARAMS, M, hands, play, runOne, openSave, model };
