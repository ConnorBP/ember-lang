// guard_family.cjs - the Thimble Guard invariants (plan 2.5, 8.1, 16 "Step 2a redesign"), measured on the cart with real masks.
//   I1  a bolt damages a guard only while its spear is stuck (state 3), from any Romi position, at any height, for bolts in flight
//   I3  no ratchet: after a lunge the guard is back inside its patrol within N ticks
//   I4  its facing never flickers (a minimum number of ticks between two facing changes)
//   Mash  no input of the plan 8.1 family (toggled A+B, A and B on different periods, held buttons, hop-casts, seeded legal walkers, stateful plays)
//         kills a guard, each run starting from a walked-in door; the intended play (human()) does
// Every run is a fresh boot of the instrumented bundle. ASCII only.
'use strict';
const path = require('path');
const lib = require('./lib.cjs');
const HM = require('./hub_model.cjs');
const { L, R, U, D, A, B } = lib;
const DIRS = { none: 0, L, R, U, D, LU: L | U, RU: R | U, LD: L | D, RD: R | D };

// a session on the instrumented bundle: begin(prog) boots with Flutter etc. and walks the title into the hub
function mk(S, INSTR) {
  const X = { S, INSTR };
  X.begin = (prog) => { S.start(INSTR, { saves: lib.validBlock({ 1: (1 << 10) | (prog || 0) }) }); S.idle(4); S.st(A); S.idle(70); return S.st(0); };
  return X;
}
const ents = (s) => { const o = []; for (let i = 0; i < 6; i++) if (s['e' + i + 'k']) o.push({ i, k: s['e' + i + 'k'], x: s['e' + i + 'x'], y: s['e' + i + 'y'], v: s['e' + i + 'v'], t: s['e' + i + 't'], z: s['e' + i + 'z'], hp: s['e' + i + 'hp'], f: s['e' + i + 'yf'], p: s['e' + i + 'p'] }); return o; };

// the two guard rooms, each entered by walking in at its door
const SPECS = [
  { name: 'H2', prog: 1, from: 4, fx: 6, room: 5, pick: () => true, win: 8 },
  { name: 'L4safeDoor', prog: 1, from: 9, fx: 6, room: 10, pick: (e) => e.x > 80, glide: true, doorOnly: true },      // layout g: walked in at L4's door (east), the safe stack's guard at the far east end of the stack; the way on is under the stacks and a Flutter climb past it
  { name: 'H2west', prog: 1, from: 8, fx: 140, fy: 80, dir: R, room: 5, pick: () => true, win: 4 },        // the same guard from the west door: walked in from L1's east door, onto the shelf, then down the shaft
  { name: 'L4unsafeDoor', prog: 1, from: 9, fx: 6, room: 10, pick: (e) => e.x < 60, glide: true, doorOnly: true },      // the same walk-in, the unsafe (west) stack's guard
  { name: 'L4safe', prog: 1, start: [10, 84, 80], room: 10, pick: (e) => e.x > 80 },      // Romi on the safe stack's top at the landing band (x 68..92)
  { name: 'L4unsafe', prog: 1, start: [10, 50, 80], room: 10, pick: (e) => e.x < 60, leave: true },      // the unsafe stack: Romi on its top at the landing band (x 27..39), 8..15 px from its guard
];
// walk LEFT from (from, fx) until the room is `room`
function enter(X, spec) {
  if (spec.start) { X.begin(spec.prog); return X.S.tp(spec.start[0], spec.start[1], spec.start[2]); }
  let s = X.begin(spec.prog); s = X.S.tp(spec.from, spec.fx, spec.fy || 120); let k = 0;
  while (s.room !== spec.room && k++ < 200) s = X.S.st(spec.dir || L);
  return s;
}

// the input families. Each member: { name, f(t, s, ctx), pre }
function family(full) {
  const out = [];
  for (const [dn, dm] of Object.entries(DIRS)) for (const P of [2, 4, 8, 16]) out.push({ name: 'tog AB P' + P + ' ' + dn, f: (t) => dm | ((Math.floor(t / (P / 2)) % 2 === 0) ? A | B : 0) });
  for (const [dn, dm] of Object.entries(DIRS)) for (const [pa, pb] of [[2, 8], [4, 16], [8, 2], [16, 4], [8, 38], [14, 19], [40, 19]]) out.push({ name: 'A' + pa + ' B' + pb + ' ' + dn, f: (t) => dm | ((Math.floor(t / Math.max(1, pa / 2)) % 2 === 0) ? A : 0) | ((Math.floor(t / Math.max(1, pb / 2)) % 2 === 0) ? B : 0) });
  for (const [dn, dm] of Object.entries(DIRS)) for (const extra of [0, A, B, A | B]) out.push({ name: 'held ' + dn + '+' + extra, f: () => dm | extra });
  // the tank: the walk-toward direction held, A in a rhythm (a bunny hop), B on a period or never: it tanks the thrusts and hops on, and must never get past the guard
  for (const P of [16, 20, 24, 30, 40]) for (const h of [8, 12, 16]) for (const BP of [0, 19, 30]) if (h < P) out.push({ name: 'tank A' + h + '/' + P + ' B' + BP, f: (t, s, c) => (c.dir || L) | (t % P < h ? A : 0) | (BP && t % BP === 0 ? B : 0) });
  out.push({ name: 'rv2 t%8<4 AB', f: (t) => (t % 8 < 4 ? A | B : 0) });      // review 2's no-direction mash
  for (const pre of [0, 4, 8, 12]) out.push({ name: 'rv2 A40/14 B19 pre' + pre, pre, f: (t) => (t % 40 < 14 ? A : 0) | (t % 19 === 0 ? B : 0) });
  out.push({ name: 'rv2 B@0 A2..15 per 40', f: (t) => ((t % 40) === 0 ? B : 0) | ((t % 40) >= 2 && (t % 40) <= 15 ? A : 0) });
  for (const per of [20, 24, 30, 40, 52]) for (const ct of [6, 10, 14]) out.push({ name: 'hopcast per' + per + ' c' + ct, f: (t) => ((t % per) < 12 ? A : 0) | ((t % per) === ct ? B : 0) });
  for (const N of [4, 15, 60]) for (let seed = 1; seed <= (full ? 16 : 4); seed++) {
    const rnd = HM.lcg(seed * 7919 + N); let mk2 = 0;
    out.push({ name: 'walker N' + N + ' s' + seed, f: (t) => { if (t % N === 0) { const r = rnd(); mk2 = ([0, L, R, L | U, R | U, D, L | D, R | D, U][r % 9]) | ((r >> 4) & 1 ? A : 0) | ((((r >> 5) & 1) === 0) ? B : 0); } return mk2; } });
  }
  return out;
}
// stateful plays: review 2's ratchet loop; walk to x then a B metronome of period P (a fixed period meets an opening if nothing stops it: the spent rule does);
// walk to x then a hop every H and B every P
// the x of Romi measured from the door the walk starts at (WEST-FAMILY-VACUOUS): the east-door members walk LEFT and compare px; the west-door members walk RIGHT and compare the mirrored px (154 - px), so the same
// 'walk to x, then B / hop' plays run from the west door instead of standing on the shelf
const mx = (s, c) => (c.dir === R ? 154 - s.x / 256 : s.x / 256);
function stateful(xs) {
  const out = [];
  out.push({ name: 'rv2 ratchet loop', f: (t, s, c) => {
    const gx = s['e' + c.gi + 'x'], z = s['e' + c.gi + 'z'], x = s.x / 256;
    if (c.ph === undefined) { c.ph = 0; c.n = 0; }
    if (c.ph === 0) { if (z === 1) { c.ph = 1; c.n = 0; return 0; } return x > gx + 12 ? L : 0; }
    c.n++; if (c.n >= 90) c.ph = 0; return x < 146 ? R : 0; } });
  for (const x of xs) for (const P of [19, 23, 27, 31, 37, 45, 52, 60, 68, 74, 78, 82, 86, 92, 100, 110, 120]) out.push({ name: 'walk to ' + x + ' then B/' + P, f: (t, s, c) => {
    if (!c.at) { if (mx(s, c) > x) return c.dir; c.at = t; return c.dir; }
    return ((t - c.at) % P === 0) ? B : 0; } });
  for (const x of xs.filter((v, i) => i % 2 === 0)) for (const H of [24, 40]) for (const P of [60, 68, 74, 78, 82, 86, 92, 110]) out.push({ name: 'walk to ' + x + ' then hop/' + H + ' B/' + P, f: (t, s, c) => {
    if (!c.at) { if (mx(s, c) > x) return c.dir; c.at = t; return c.dir; }
    const u = t - c.at; return ((u % H === 0) ? A : 0) | ((u % P === 0) ? B : 0); } });
  return out;
}
// the default-mode members: chosen from the mutation kill lists (plan 16, Step 2a redesign) so that every guard rule fails a control when it is removed:
// the spent rule (walk-in then B on a fixed period), the hop reset (walk-in then hops and B), the facing/damage gate (the legal walkers N4), the wariness (hits of the mash members)
const DEFAULT_NAMES = new Set([
  'tog AB P4 none', 'tog AB P8 none', 'tog AB P4 L', 'tog AB P8 L', 'tog AB P4 R', 'tog AB P8 R', 'tog AB P2 LU', 'tog AB P16 RU',
  'tog AB P2 none', 'tog AB P2 L', 'tog AB P2 R', 'tog AB P8 LU', 'tog AB P16 none', 'tog AB P16 L',      // round 6 (CARRIED-MINOR): the P2 and P8 variants plan 8.1 names
  'A8 B38 none', 'A14 B19 none', 'A14 B19 L', 'A40 B19 L', 'held none+48', 'held none+16', 'held L+48', 'held L+32',
  'tank A12/16 B0', 'tank A12/20 B0', 'tank A16/20 B0', 'tank A12/20 B30', 'tank A8/16 B19', 'tank A12/30 B19',
  'rv2 t%8<4 AB', 'rv2 A40/14 B19 pre0', 'rv2 A40/14 B19 pre8', 'rv2 B@0 A2..15 per 40', 'rv2 ratchet loop',
  'hopcast per40 c6', 'hopcast per40 c10', 'hopcast per24 c10', 'hopcast per20 c14',
  'walker N4 s1', 'walker N4 s2', 'walker N4 s3', 'walker N4 s4', 'walker N15 s1', 'walker N15 s2', 'walker N60 s1', 'walker N60 s2',
  'walk to 150 then B/68', 'walk to 150 then B/74', 'walk to 150 then B/78', 'walk to 138 then B/68', 'walk to 138 then B/74', 'walk to 138 then B/78', 'walk to 138 then B/82',
  'walk to 126 then B/74', 'walk to 126 then B/78', 'walk to 126 then B/82', 'walk to 114 then B/78',
  'walk to 150 then hop/40 B/78', 'walk to 138 then hop/40 B/74', 'walk to 138 then hop/40 B/78', 'walk to 138 then hop/24 B/78', 'walk to 126 then hop/40 B/74', 'walk to 126 then hop/40 B/78', 'walk to 114 then hop/40 B/82',
]);
// the members that only press buttons (no walking about, no seeded randomness): each must earn no hit at all (the wariness control)
const isMash = (name) => /^(tog|A\d|held|rv2 t|rv2 A|rv2 B|hopcast|tank)/.test(name);
const allMembers = (full) => { const xs = []; for (let x = 150; x >= 40; x -= 6) xs.push(x); const all = family(full).concat(stateful(xs)); return full ? all : all.filter((g) => DEFAULT_NAMES.has(g.name)); };
const everyMember = () => { const xs = []; for (let x = 150; x >= 40; x -= 6) xs.push(x); return family(false).concat(stateful(xs)); };

// one run: from a walked-in door, `ticks` ticks of the generator; the result counts kills, I1 violations, windows, hits, hurts, facing flips and time outside the patrol
function runOne(X, spec, gen, ticks) {
  const S = X.S;
  let s = enter(X, spec);
  for (let i = 0; i < (gen.pre || 0); i++) s = S.st(spec.dir || L);
  const gi = ents(s).filter((e) => e.k === 7 && spec.pick(e))[0].i;
  const lo = s['e' + gi + 'p'] >> 8, hi = s['e' + gi + 'p'] & 255;
  const ctx = { gi, lo, hi, room: spec.room, dir: spec.dir || L };
  const ab0 = S.slot(1) & 15; let won = false;
  let prev = s, flips = [], minFlip = 999, i1bad = 0, hits = 0, dead = -1, outRun = 0, outMax = 0, windows = 0, hurt = 0, t = 0;
  const sec0 = S.slot(4), u0 = S.units.length;      // the secrets saved (hearts, motes, chalk) and the units of this run
  let secretUnhurt = 0, away = 0, thrusts = 0, rode = 0, stackTop = 0; const hpAt = [];
  for (; t < ticks; t++) {
    let m = gen.f(t, s, ctx);
    if (spec.glide && s.ground) {      // the Glide shrine specs: a member that stands on a stack top is counted, and one that stands at the shrine kneels (walk to its centre, stop, hold UP), so the pass check can fire
      const feet = s.y / 256 + 10, cx = s.x / 256 + 3;
      if (Math.abs(feet - 80) < 1) stackTop++;
      const sh = ents(s).find((e) => e.k === 13);
      if (sh && Math.abs(feet - (sh.y + 16)) <= 2 && Math.abs(cx - (sh.x + 8)) < 9) { rode++; m = cx < sh.x + 7 ? R : (cx > sh.x + 9 ? L : U); }
    }
    s = S.st(m);
    hpAt.push(s.mode === 1 ? s.hp : 0);
    if (s.mode === 1 && s.room === spec.win) won = true;
    if (spec.glide && (S.slot(1) & 15) !== ab0) won = true;
    if (s.mode !== 1 || s.room !== spec.room) break;
    if (s.hp < prev.hp) hurt++;
    if ((S.slot(4) & ~8) !== (sec0 & ~8) && hurt === 0 && !secretUnhurt) secretUnhurt = 1;      // heart 3 (bit 3) is not counted: it is the L4 west stack's prize past its guard (user option A, 2026-12), taken at a risk by design; motes, chalk and the other hearts still are      // the room's secret taken with no heart lost
    if (s['e' + gi + 'k'] === 7 && s['e' + gi + 'z'] === 2 && prev['e' + gi + 'z'] !== 2) {      // a thrust starts: it must be aimed at Romi (a hop over it is met by a turn)
      thrusts++;
      const dxr = (s.x / 256 + 3) - (s['e' + gi + 'x'] + 5);
      if (Math.abs(dxr) >= 6 && (dxr < 0 ? -1 : 1) !== s['e' + gi + 'v']) away++;
    }
    const k = s['e' + gi + 'k'];
    const phpv = prev['e' + gi + 'hp'], hpv = k === 7 ? s['e' + gi + 'hp'] : 0;
    if (hpv < phpv) { hits++; if (prev['e' + gi + 'z'] !== 3) i1bad++; }
    if (k !== 7) { dead = t; break; }
    if (s['e' + gi + 'z'] === 3 && prev['e' + gi + 'z'] !== 3) windows++;
    if (s['e' + gi + 'v'] !== prev['e' + gi + 'v']) { flips.push(t); if (flips.length >= 3) minFlip = Math.min(minFlip, flips[flips.length - 1] - flips[flips.length - 3]); }
    const x = s['e' + gi + 'x'];
    if (x < lo || (hi > 0 && x >= hi)) { outRun++; outMax = Math.max(outMax, outRun); } else outRun = 0;
    prev = s;
  }
  let maxUnits = 0; for (let i = u0 + 8; i < S.units.length; i++) if (S.units[i] > maxUnits && hpAt[i - u0] > 0 && hpAt[i - u0 - 1] > 0) maxUnits = S.units[i];      // play ticks only: the first ticks after the walk-in and the wake after a death load a whole room (a hub entry, bounded separately)
  return { dead, hits, i1bad, windows, minFlip, outMax, hurt, ticks: t, secretUnhurt, away, thrusts, maxUnits, won, rode, stackTop };
}

// the human model of I5: it acts on what it saw `react` ticks ago, its inputs reach the cart `lag` ticks late. It plays the row of the plan: walk toward the guard and
// hold a standing spot 28..48 px away (the bolt flies 48 px, the lunge and spear reach 30), read the white shield, and throw so that the sparkle leaves while the spear is
// out or stuck (the tell is 20 ticks, so a player who has seen the shield go up throws at about 22 ticks after it; a throw on seeing the stuck spear also lands: the spear
// stays stuck 60 ticks). A red shield (alarmed: it saw a cast, or was hit; it wears off by itself) means hold the throw; this model also backs off out of its tell range,
// or (against a wall) up to another floor with a jump and a Flutter, and comes back.
// A player stops early by what the latency will cost (about 1.3 px a tick of walking): `lead`. bk > 0 is the careless player: when the shield goes up inside the lunge
// (closer than 36 px) it first steps back bk ticks (a player who arrives inside the reach, as from H2's west door); bk 0 backs off only to the standing spot.
function human(X, s, gi, room, react, lag, bk, maxT) {
  const S = X.S;
  const q = new Array(lag).fill(0), seen = [];
  const lat = react + lag, lead = Math.round(1.3 * lat);
  let lastHp = s.hp, hurts = 0, dead = -1, t, hits = 0, lastGhp = s['e' + gi + 'hp'];
  let myDir = s.face === 0 ? R : L, lastTurn = -99, stepped = 0, tellAt = -1, castDone = false, prevZ = -1, climb = -1, backLeft = 0, prevW = 0;
  for (t = 0; t < (maxT || 1500); t++) {
    seen.push({ off: Math.abs(s.y / 256 + 10 - (s['e' + gi + 'y'] + 12)) > 8, w: s['e' + gi + 'yf'], z: s['e' + gi + 'k'] === 7 ? s['e' + gi + 'z'] : -1, gx: s['e' + gi + 'x'], rx: s.x / 256, face: s.face, k: s['e' + gi + 'k'], gnd: s.ground, ry: s.y / 256 });
    if (s['e' + gi + 'k'] !== 7) { dead = t; break; }
    const idx = Math.max(0, seen.length - 1 - react), p = seen[idx];
    const dx = (p.rx + 3) - (p.gx + 5), dist = Math.abs(dx);
    const toward = dx < 0 ? R : L, away = toward === L ? R : L;
    const facingToward = myDir === toward;      // what it knows it pressed last, not what the late picture shows
    const pinned = (away === R && p.rx > 146) || (away === L && p.rx < 34);
    let m = 0;
    if (p.z !== prevZ) { if (p.z === 1 && prevZ !== 1) { tellAt = idx; castDone = false; stepped = 0; if (bk > 0 && dist < 36) backLeft = bk; } if (p.z === 0) { castDone = false; tellAt = -1; } prevZ = p.z; }
    if (p.w !== 0 && prevW === 0) climb = -1;
    prevW = p.w;
    if (p.w !== 0 && p.z !== 2) {
      // red shield (alarmed: it saw a cast or was hit; the alarm wears off by itself and nothing depends on where Romi stands, so retreating farther buys nothing): hold the standing spot and throw nothing,
      // stepping away only from inside the reach. (Before the stuck-spear rule a red shield meant 'spent' and this branch backed off to 76 px or climbed to another floor: that exit is gone with the rule.)
      m = dist < 36 ? away : 0;
    } else if (p.z === 2) { m = 0; }
    else if (p.off && (p.z === 0 || p.z === 4) && (p.rx < 34 || (!p.gnd && p.rx < 60))) {      // patrol, or recovering (state 4): it is not attacking
      // on a shelf above the guard's floor (H2's west door): it sees nothing yet; walk to the edge, step off, and hold back toward the wall while falling
      m = p.gnd ? (p.rx < 29 || stepped < 2 ? toward : 0) : away;
      if (p.gnd && p.rx >= 29) stepped++;
    } else {
      if (backLeft > 0 && dist < 40) { m = away; backLeft--; }
      else if (dist - lead > 42 || (p.off && (p.z === 0 || p.z === 4))) m = toward;
      else if (dist < 28) m = away;
      else if (!facingToward) { if (t - lastTurn > lat + 4) { m = toward; lastTurn = t; } }      // a turn is a one-tick tap (a held press would walk into the spear)
      // the throw: timed from the shield. It must leave while the spear is out or the shield is down (a cast earlier makes the guard wary)
      if (p.z === 1 && tellAt >= 0 && !castDone) {
        const due = tellAt + Math.max(22, lat + 2) - lag;      // the tick this input is made (it reaches the cart `lag` ticks later)
        if (t >= due && facingToward) { m = B; castDone = true; }
      }
    }
    if (p.z === 3 && !castDone && facingToward) { m = B; castDone = true; }
    if (m & R) myDir = R; else if (m & L) myDir = L;
    q.push(m); s = S.st(q.shift());
    if (s.mode !== 1 || s.room !== room) break;
    if (s.hp < lastHp) hurts++; lastHp = s.hp;
    if (s['e' + gi + 'k'] === 7 && s['e' + gi + 'hp'] < lastGhp) { hits++; lastGhp = s['e' + gi + 'hp']; }
  }
  return { dead, hurts, hits, t, s };
}

// the I5 players that read the guard's cue rather than count from the shield (plan 8.1, review 5: the intended play must work for a player who throws on what they SEE):
// cue 'spear' throws when it sees the spear come out (an unalarmed thrust), cue 'open' when it sees the spear stuck; both wait out a red shield without throwing. Same positioning, latency and
// step-back (bk) as human().
function humanCue(X, s, gi, room, react, lag, bk, cue, maxT) {
  const S = X.S;
  const q = new Array(lag).fill(0), seen = [];
  const lat = react + lag, lead = Math.round(1.3 * lat);
  let lastHp = s.hp, hurts = 0, dead = -1, t, hits = 0, lastGhp = s['e' + gi + 'hp'];
  let myDir = s.face === 0 ? R : L, lastTurn = -99, stepped = 0, tellAt = -1, castDone = false, prevZ = -1, climb = -1, backLeft = 0, prevW = 0;
  for (t = 0; t < (maxT || 1500); t++) {
    seen.push({ off: Math.abs(s.y / 256 + 10 - (s['e' + gi + 'y'] + 12)) > 8, w: s['e' + gi + 'yf'], z: s['e' + gi + 'k'] === 7 ? s['e' + gi + 'z'] : -1, gx: s['e' + gi + 'x'], rx: s.x / 256, face: s.face, k: s['e' + gi + 'k'], gnd: s.ground, ry: s.y / 256 });
    if (s['e' + gi + 'k'] !== 7) { dead = t; break; }
    const idx = Math.max(0, seen.length - 1 - react), p = seen[idx];
    const dx = (p.rx + 3) - (p.gx + 5), dist = Math.abs(dx);
    const toward = dx < 0 ? R : L, away = toward === L ? R : L;
    const facingToward = myDir === toward;      // what it knows it pressed last, not what the late picture shows
    const pinned = (away === R && p.rx > 146) || (away === L && p.rx < 34);
    let m = 0;
    if (p.z !== prevZ) { if (p.z === 1 && prevZ !== 1) { tellAt = idx; castDone = false; stepped = 0; if (bk > 0 && dist < 36) backLeft = bk; } if (p.z === 0 || p.z === 4) { castDone = false; tellAt = -1; } prevZ = p.z; }
    if (p.w !== 0 && prevW === 0) climb = -1;
    prevW = p.w;
    if (p.w !== 0) {
      // a red shield: the guard is alarmed and wears it off by itself (nothing depends on where Romi stands). Hold the standing spot, throw nothing; only a step away from inside the reach
      m = dist < 36 ? away : 0;
    } else if (p.z === 2) { m = 0; if (cue === 'spear' && !castDone && facingToward) { m = B; castDone = true; } }
    else if (p.off && (p.z === 0 || p.z === 4) && (p.rx < 34 || (!p.gnd && p.rx < 60))) {      // patrol, or recovering (state 4): it is not attacking
      // on a shelf above the guard's floor (H2's west door): it sees nothing yet; walk to the edge, step off, and hold back toward the wall while falling
      m = p.gnd ? (p.rx < 29 || stepped < 2 ? toward : 0) : away;
      if (p.gnd && p.rx >= 29) stepped++;
    } else {
      if (backLeft > 0 && dist < 40) { m = away; backLeft--; }
      else if (dist - lead > 42 || (p.off && (p.z === 0 || p.z === 4))) m = toward;
      else if (dist < 28) m = away;
      else if (!facingToward) { if (t - lastTurn > lat + 4) { m = toward; lastTurn = t; } }      // a turn is a one-tick tap (a held press would walk into the spear)
    }
    if (p.z === 3 && cue !== 'none' && !castDone && facingToward) { m = B; castDone = true; }
    if (m & R) myDir = R; else if (m & L) myDir = L;
    q.push(m); s = S.st(q.shift());
    if (s.mode !== 1 || s.room !== room) break;
    if (s.hp < lastHp) hurts++; lastHp = s.hp;
    if (s['e' + gi + 'k'] === 7 && s['e' + gi + 'hp'] < lastGhp) { hits++; lastGhp = s['e' + gi + 'hp']; }
  }
  return { dead, hurts, hits, t, s };
}

const spec = (name) => { const r = SPECS.find((x) => x.name === name); if (!r) throw new Error('no guard spec ' + name); return r; };
module.exports = { spec, mk, ents, SPECS, enter, family, stateful, allMembers, everyMember, isMash, DEFAULT_NAMES, runOne, human, humanCue, DIRS };
