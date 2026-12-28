'use strict';
// player.cjs - a person with a pad in front of LANTERN CROSS, as a bot. It plays the game's own text on a console module and only knows
// what a person knows: the picture as it was one reaction ago (100 to 250 ms). It goes UP when the platform LOOKS right, and what its thumb
// then does to the pad goes through the console's own folding of a stick into the four directions.
//   hands:  clean   one short press of UP (a D-pad or a key pressed well)
//           dpad    a D-pad under a thumb that often rolls from UP to a side
//           stick   an analog stick pushed up to 30 degrees askew, with 3 % of noise on both axes
//           touch   a finger on the picture of a D-pad, a little beside the arm it wants
//   play(M, H, L, opts) -> { tries, tops, river (tries that came to the river), deaths: { cause: n }, rows: { row: n }, pushes, doubles }
//     opts: { root, src, hands, tries, seed, stage, fold, touchBits, look, reads, lit, eager, onDeath(why, state, before, entities), onDouble(state, before, wanted) }
//       fold(rawx, rawy, state) -> bits 0..3    the console's folding (state is an object of the caller's, for its memory)
//       touchBits(dx, dy, state) -> bits        the page's touch D-pad, dx and dy in -1..1 from its middle
//       look: 'eyes' (goes when it looks right, no lead) or 'lead' (a player who has learned to aim ahead)
//       reads: false for a player who does not understand what the blinking of the turtles means
//       lit: a mask of shrines that are lit already (the player does not mind them)
//       eager: the chance that a hop from the bank to the river is tapped twice
const BTN = { L: 1, R: 2, U: 4, D: 8, A: 16 };
const FP = 256, HOP = 6, NENT = 26;
const K_LOG = 3, K_TURTLE = 4;

function rng(seed) {
  let s = (seed >>> 0) || 1;
  const next = () => { s ^= s << 13; s >>>= 0; s ^= s >>> 17; s ^= s << 5; s >>>= 0; return s / 4294967296; };
  return { next, int: (a, b) => a + Math.floor(next() * (b - a + 1)), range: (a, b) => a + next() * (b - a), gauss: () => Math.sqrt(-2 * Math.log(1 - next())) * Math.cos(6.283185307 * next()) };
}

// the pinned value of a stick's axis (deadzone 4096), as a cart reads it
function axisValue(r) {
  const a = Math.min(32767, Math.abs(r));
  if (a <= 4096) return 0;
  const v = Math.floor(((a - 4096) * 127 + Math.floor((32767 - 4096) / 2)) / (32767 - 4096));
  return r < 0 ? -v : v;
}

const DIRS = { U: [0, -1], D: [0, 1], L: [-1, 0], R: [1, 0] };

// one press of a direction by a kind of hand: a list of ticks { bits, axes }
function press(hands, dir, R, o) {
  const out = [];
  const bit = BTN[dir];
  const side = R.next() < 0.5 ? -1 : 1;
  const v = DIRS[dir];
  if (hands === 'stick') {
    const askew = R.range(-30, 30) * Math.PI / 180, amp = R.range(0.75, 1.05);
    const dx = v[0] * Math.cos(askew) - v[1] * Math.sin(askew), dy = v[0] * Math.sin(askew) + v[1] * Math.cos(askew);
    const up = R.int(2, 5), hold = R.int(2, 8), down = R.int(2, 4), st = {};
    for (let i = 1; i <= up + hold + down + 6; i++) {
      const k = i <= up ? i / up : (i <= up + hold ? 1 : Math.max(0, 1 - (i - up - hold) / down));
      const raw = [dx, dy].map((d) => Math.max(-32768, Math.min(32767, Math.round((d * amp * k + 0.03 * R.gauss()) * 32767))));
      out.push({ bits: o.fold(raw[0], raw[1], st), axes: [axisValue(raw[0]), axisValue(raw[1]), 0, 0] });
    }
  } else if (hands === 'touch') {
    let fx = v[0] * 0.62 + 0.17 * R.gauss(), fy = v[1] * 0.62 + 0.17 * R.gauss();
    const n = R.int(5, 10), st = {};
    const sx = 0.015 * R.gauss(), sy = 0.015 * R.gauss();         // the finger slides a little
    for (let i = 0; i < n; i++) { out.push({ bits: o.touchBits(fx, fy, st) }); fx += sx; fy += sy; }
    out.push({ bits: 0 }, { bits: 0 });
  } else if (hands === 'dpad') {
    const n = R.int(5, 10), roll = R.next() < 0.3 ? R.int(1, 5) : 99, rl = R.int(2, 5);
    const across = v[0] === 0 ? (side < 0 ? BTN.L : BTN.R) : (side < 0 ? BTN.U : BTN.D);
    for (let i = 0; i < Math.max(n, roll < 99 ? roll + rl : 0); i++) out.push({ bits: (i < n ? bit : 0) | (i >= roll && i < roll + rl ? across : 0) });
    out.push({ bits: 0 }, { bits: 0 });
  } else {
    for (let i = R.int(3, 7); i > 0; i--) out.push({ bits: bit });
    out.push({ bits: 0 }, { bits: 0 });
  }
  return out;
}

const EXTRA = `
fn zz_ent(i: i64) -> i64 {
    if (i >= g_entities.len) { return -1; }
    let e: Marsh::Entity = g_entities[i];
    let st: i64 = (e.kind == K_TURTLE) ? turtle_state(e.phase) : 0;
    return (((((e.x + 262144) * 128 + e.w) * 16 + e.row) * 8 + e.kind) * 4) + st;
}
global zz_go: bool = false;
`;

const DRAW_HEAD = '    camera(cam_x, cam_y);\n    light(-1);\n    cls(1);\n';

function open(M, H, L, o) {
  const fields = { st: 'g_scene', row: 'g_row', fx: 'g_fx', hopt: 'g_hop_t', die: 'g_die_t', dir: 'g_dir', stage: 'g_stage', score: 'g_score', lit: 'count_lit(g_shrines[..])', time: 'g_time', lives: 'g_lives' };
  Object.assign(fields, o.more || {});
  for (let i = 0; i < NENT; i++) fields['e' + i] = 'zz_ent(' + i + ')';
  const inject = 'if (!zz_go && g_scene == 1) { zz_go = true; g_stage = ' + (o.stage || 1) + '; build_stage_lanes(); } ' +
    'if (g_lives < 3) { g_lives = 3; } if (g_scene == 1) { for (let mut zi: i64 = 0; zi < SHRINE_COUNT; zi += 1) { g_shrines[zi] = (' + (o.lit || 0) + ' >> zi) & 1; } }' + (o.inject || '');
  // the picture is not needed: the tick ends where the drawing would begin (nothing of the rules comes after it)
  let src = o.src || H.readCart(o.root, 'lantern_cross');
  if (!o.draw) src = src.replace(DRAW_HEAD, '    if (zz_go || true) { return; }\n' + DRAW_HEAD);
  const g = L.openGame(M, H, { root: o.root, id: 'lantern_cross', src, fields, extra: EXTRA + (o.extra || ''), inject, seed: o.seed || 1 });
  M._ec_shade_host(1);
  return g;
}

function entities(s) {
  const r = [];
  for (let i = 0; i < NENT; i++) {
    let v = s['e' + i];
    if (v < 0) continue;
    const st = v % 4; v = Math.floor(v / 4);
    const kind = v % 8; v = Math.floor(v / 8);
    const row = v % 16; v = Math.floor(v / 16);
    const w = v % 128; v = Math.floor(v / 128);
    r.push({ i, x: (v - 262144) / FP, w, row, kind, st });
  }
  return r;
}

function play(M, H, L, o) {
  const R = rng((o.seed || 1) * 7919 + 17);
  const g = open(M, H, L, o);
  g.run(3, 0);
  g.tick(BTN.A);
  g.run(5, 0);
  const res = { tries: 0, tops: 0, river: 0, deaths: {}, rows: {}, doubles: 0, pushes: 0, ticks: 0 };
  const past = [];
  let queue = [], react = R.int(6, 15), wanted = null, hopped = null, hopsOfPush = 0, prev = g.last, cool = 0;
  const speed = {};                                // what the eye knows of each platform's pace
  const maxTicks = (o.tries || 100) * 4000;
  let wet = false, top = -99;                      // top: the last tick on which he was at the shrines
  while (res.tries < (o.tries || 100) && res.ticks < maxTicks) {
    // ---- the picture of one reaction ago, and what the player makes of it ----
    past.push(prev);
    if (past.length > 40) past.shift();
    const seen = past[Math.max(0, past.length - 1 - react)];
    if (queue.length === 0 && cool > 0) cool--;
    if (queue.length === 0 && cool === 0 && seen.st === 1 && seen.die === 0 && seen.hopt === 0 && prev.die === 0) {
      const d = decide(seen, past, react, R, o, speed);
      if (d) {
        queue = press(o.hands, d, R, o);
        if (d === 'U' && seen.row === 5 && R.next() < (o.eager || 0)) { const t = R.int(6, 8); while (queue.length > t) queue.pop(); while (queue.length < t) queue.push({ bits: 0 }); queue = queue.concat(press(o.hands, 'U', R, o)); }
        wanted = d; hopsOfPush = 0; hopped = null; res.pushes++;
        react = R.int(6, 15);
        cool = react + HOP;                        // he looks where he landed before he goes on
      }
    }
    const k = queue.length ? queue.shift() : { bits: 0 };
    const s = g.tick(k.bits, k.axes);
    res.ticks++;
    if (s.row === 0) top = res.ticks;
    if (s.hopt === HOP && prev.hopt !== HOP) { hopsOfPush++; hopped = 'URDL'[s.dir]; if (hopsOfPush === 2) { res.doubles++; if (o.onDouble) o.onDouble(s, prev, wanted); } }
    if (s.row <= 4 && !wet && s.st === 1) { wet = true; res.river++; }
    // ---- the end of a try ----
    if (s.die > 0 && prev.die === 0) {
      const before = prev, landed = before.hopt === 1 || (before.hopt === 0 && s.row !== before.row);
      const x = s.fx / FP, under = entities(s).find((e) => e.row === s.row && e.kind === K_TURTLE && e.st === 2 && x >= e.x - 6 && x <= e.x + e.w + 6);
      let why;
      if (s.time <= 0) why = 'time';
      else if (s.row >= 6) why = 'road';
      else if (s.row === 0) why = 'pillar';
      else if (s.row === 1 && res.ticks - top < 3) why = 'put into the water by a lit shrine';
      else if (hopsOfPush >= 2 && hopped !== wanted) why = 'second hop to a side';
      else if (hopsOfPush >= 2) why = 'second hop onward';
      else if (hopped && hopped !== wanted) why = 'hop the wrong way';
      else if (under) why = landed ? 'landed on a dived turtle' : 'the turtle dived under him';
      else if (landed) why = 'missed the platform';
      else if (x < 6 || x > 154) why = 'carried off the edge';
      else why = 'fell off';
      res.deaths[why] = (res.deaths[why] || 0) + 1;
      res.rows[s.row] = (res.rows[s.row] || 0) + 1;
      res.tries++; queue = []; cool = 0; wet = false;
      if (o.onDeath) o.onDeath(why, s, prev, entities(s));
    } else if (s.row === 10 && prev.row <= 1 && s.die === 0 && prev.die === 0 && prev.row !== 10) {
      res.tops++; res.tries++; queue = []; cool = react; wet = false;
    }
    prev = s;
  }
  return res;
}

// what a person does with the picture `s`
function decide(s, past, react, R, o, speed) {
  const x = s.fx / FP, row = s.row, ents = entities(s);
  const at = past.indexOf(s), old = past[Math.max(0, at - 6)];
  const olds = entities(old);
  const pace = (e) => { const p = olds.find((q) => q.i === e.i); if (p && at - 6 >= 0 && Math.abs(p.x - e.x) < 12) speed[e.i] = (e.x - p.x) / 6; return speed[e.i] || 0; };
  for (const e of ents) pace(e);
  const next = row - 1;
  if (row >= 6) {
    // the road: may he stand in lane r from `from` to `to` ticks after this picture? (he likes 2 pixels of room)
    const clear = (r, fx, from, to) => {
      if (r === 5 || r === 10) return true;
      for (const e of ents) {
        if (e.row !== r || e.kind > 2) continue;
        const v = pace(e), a = e.x + Math.min(v * from, v * to), b = e.x + e.w + Math.max(v * from, v * to);
        if (fx + 5 > a && fx - 5 < b) return false;
      }
      return true;
    };
    const now = react, stay = react + HOP + 28;                 // by then he has looked and moved again
    if (clear(next, x, now, stay)) return 'U';
    if (row < 10 && !clear(row, x, now, now + 14)) {            // something comes in his own lane: out of its way, forward if at all possible
      if (clear(next, x, now, now + 16)) return 'U';
      if (clear(row + 1, x, now, now + 16)) return 'D';
      if (x > 30 && clear(row, x - 16, now, now + 14)) return 'L';
      if (x < 130 && clear(row, x + 16, now, now + 14)) return 'R';
    }
    return null;
  }
  if (next === 0) {
    for (let i = 0; i < 5; i++) {
      const lead = o.look === 'lead' && row >= 1 && row <= 4 ? own(ents, s, pace) * react : 0;
      if (Math.abs(x + lead - (16 + i * 32)) <= 7) return 'U';
    }
    return null;
  }
  // the river: go when the platform above looks right
  const under = row <= 4 && row >= 1 ? ents.find((e) => e.row === row && (e.kind === K_LOG || e.kind === K_TURTLE) && x >= e.x - 6 && x <= e.x + e.w + 6) : null;
  const mine = under ? pace(under) : 0, sinking = !!under && under.st === 1 && o.reads !== false;
  const looks = (r, hurry) => {
    for (const e of ents) {
      if (e.row !== r || (e.kind !== K_LOG && e.kind !== K_TURTLE) || e.st === 2 || (e.st === 1 && o.reads !== false)) continue;     // he sees what blinks
      let ex = e.x, fx = x;
      if (o.look === 'lead') { ex += pace(e) * (react + HOP); fx += mine * react; }
      const mid = ex + e.w / 2, room = hurry ? e.w / 2 : Math.max(3, e.w / 2 - 8);
      if (Math.abs(fx - mid) <= room && e.x > -4 && e.x + e.w < 164) return true;
    }
    return false;
  };
  if (looks(next, sinking)) return 'U';
  if (sinking && looks(row + 1, false)) return 'D';              // it blinks under him and there is nothing ahead: back
  // carried toward the edge of the picture: a step toward the middle while there is wood there, and at the very edge anything
  if (under) {
    if (x < 30 && mine < 0) return x + 16 < under.x + under.w - 3 ? 'R' : (x < 13 ? 'U' : null);
    if (x > 130 && mine > 0) return x - 16 > under.x + 3 ? 'L' : (x > 147 ? 'U' : null);
  }
  return null;
}
function own(ents, s, pace) {
  const x = s.fx / FP;
  const p = ents.find((e) => e.row === s.row && (e.kind === K_LOG || e.kind === K_TURTLE) && x >= e.x - 3 && x <= e.x + e.w + 3);
  return p ? pace(p) : 0;
}

// the page's folding of a stick, taken from its source, and the rule before it (each axis for itself); the touch D-pad of both
//   fold(rawx, rawy, state) and touch(dx, dy, state) -> bits 0..3
function folds(repo) {
  const app = require('fs').readFileSync(require('path').join(repo, 'web', 'console', 'app.js'), 'utf8');
  const a = app.indexOf('  function foldDirs('), b = app.indexOf('\n  }\n', a);
  if (a < 0 || b < 0) throw new Error('app.js has no foldDirs');
  const num = (n) => { const m = new RegExp('const ' + n + ' = (\\d+);').exec(app); if (!m) throw new Error('app.js has no ' + n); return +m[1]; };
  const foldDirs = require('vm').runInNewContext('(' + app.slice(a, b + 4).trim() + ')', { Math });
  const on = num('STICK_FOLD'), off = num('STICK_FOLD_OFF');
  const each = (x, y, t) => (x < -t ? 1 : 0) | (x > t ? 2 : 0) | (y < -t ? 4 : 0) | (y > t ? 8 : 0);
  return {
    fold: (x, y, st) => (st.b = foldDirs(x, y, st.b | 0, on, off)), touch: (x, y, st) => (st.b = foldDirs(x, y, st.b | 0, 0.25, 0.2)),
    foldBefore: (x, y) => each(x, y, 12000), touchBefore: (x, y) => each(x, y, 0.25),
  };
}

module.exports = { folds, play, open, entities, press, rng, axisValue, BTN, HOP };
