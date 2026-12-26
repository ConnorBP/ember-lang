#!/usr/bin/env node
// brawl_model.cjs - EMBER BRAWL in whole numbers, without pictures: the fight, the opponent's head, the ladder. The reference for the cart:
// port `step` and `think` line by line and compare (test 1 of the design). Writes nothing.
//   node brawl_model.cjs              every kind of player against the ladder (the balance table)
//   node brawl_model.cjs pairs        each fighter against each, both led by the opponent's head
//   node brawl_model.cjs data         the tables as Ember text (this is console/carts/ember_brawl/roster.ember)
//   node brawl_model.cjs trace F G L SEED    one round of a person (F) against the head (G at level L), a line every 30 ticks and every blow
'use strict';
const div = (a, b) => Math.trunc(a / b);
const FP = 16;                       // 16 steps to a pixel
const WALL_L = 12, WALL_R = 228;     // the feet stay between them (pixels)
const FAR = 128;                     // never further apart than this, so both are on the screen
const ROUND = 3600;                  // 60 seconds
const KEEP = 8;                      // a press is remembered this many ticks
const FRESH = 8;                     // back pressed at most this many ticks before the blow: a fresh guard
const FREE = 0, JUMP = 1, MOVE = 2, HURT = 3, GUARD = 4, FALL = 5, DOWN = 6, RISE = 7, HOLD = 8, HELD = 9, WIN = 10, OUT = 11;
const MID = 0, LOW = 1, OVER = 2, GRAB = 3;                                      // how a blow has to be answered
const BLOW = 0, SHOT = 1, DASH = 2, UP = 3, SLIP = 4, ROUNDABOUT = 5, TANK = 6;  // what a move does besides
const LEFT = 1, RIGHT = 2, UPB = 4, DN = 8, A = 16, B = 32;                      // button bits, as btn(0) to btn(5)
const FW = 64, BK = 128;             // the head says forward and back; `turn` makes LEFT and RIGHT of it at the moment they are pressed
const NAMES = ['FLINT', 'KETTLE', 'WICK', 'NIX', 'KING GRATE'];
const MOVE_NAMES = ['-', 'LIGHT', 'HEAVY', 'LOW LIGHT', 'SWEEP', 'AIR LIGHT', 'AIR HEAVY', 'THROW', 'SPECIAL 1', 'SPECIAL 2'];

//            health forward back jump along gravity half height crouched
const STAT = [
  [100, 29, 23, 92, 30, 5,  8, 38, 24],      // FLINT
  [116, 19, 15, 86, 20, 5, 11, 36, 26],      // KETTLE
  [ 96, 20, 19, 86, 22, 5,  8, 38, 26],      // WICK
  [100, 23, 23, 80, 26, 4,  9, 36, 22],      // NIX
  [122, 17, 13, 88, 20, 5, 12, 50, 38],      // KING GRATE
];
// wind act rec dmg | stun guard push | x0 x1 y0 y1 | how fall kind aux
const ROWS = [
  [ // FLINT, the hare: quick feet, short reach
    [ 4, 3, 10,  5, 16,  7, 26,  4, 24, 20, 32, MID, 0, BLOW, 0],
    [11, 4, 19, 10, 22, 14, 44,  4, 30, 16, 34, MID, 0, BLOW, 0],
    [ 4, 3, 10,  3, 15,  7, 26,  4, 22,  6, 18, MID, 0, BLOW, 0],
    [14, 4, 21,  8, 22, 14, 40,  4, 27,  0,  8, LOW, 1, BLOW, 0],
    [ 4, 9,  5,  4, 16, 10, 24, -4, 18,  2, 22, OVER, 0, BLOW, 0],
    [ 7, 8,  7,  8, 22, 13, 36, -2, 20,  0, 20, OVER, 0, BLOW, 0],
    [ 8, 2, 24, 11,  0,  0,  0,  0, 26,  0, 40, GRAB, 1, BLOW, 0],
    [13, 12, 20, 12, 24, 14, 60,  2, 25, 10, 30, MID, 1, DASH, 70],      // SKITTER KICK
    [ 4, 10, 16, 12, 24, 14, 50, -4, 15, 10, 46, MID, 1, UP, 84],        // STRIKE A LIGHT
  ],
  [ // KETTLE, the teapot: slow, heavy, grabs
    [ 7, 3, 12,  6, 18,  8, 34,  4, 28, 12, 26, MID, 0, BLOW, 0],
    [16, 4, 22, 14, 24, 16, 60,  4, 31, 12, 32, MID, 0, BLOW, 0],
    [ 7, 3, 12,  5, 18,  8, 34,  4, 26,  3, 14, MID, 0, BLOW, 0],
    [17, 4, 24, 11, 24, 15, 50,  4, 29,  0, 10, LOW, 1, BLOW, 0],
    [ 6, 9,  6,  6, 17, 11, 30, -4, 20,  2, 22, OVER, 0, BLOW, 0],
    [ 9, 8,  8, 11, 22, 14, 44, -4, 21,  0, 20, OVER, 0, BLOW, 0],
    [ 8, 3, 26, 14,  0,  0,  0,  0, 30,  0, 40, GRAB, 1, BLOW, 0],
    [19, 14, 32, 12, 24, 14, 70,  0, 20,  4, 34, MID, 1, TANK, 58],      // BOIL OVER
    [14, 3, 30, 18,  0,  0,  0,  0, 37,  0, 40, GRAB, 1, BLOW, 0],       // LID CLAMP
  ],
  [ // WICK, the candle: a long pole, a flame that flies
    [ 7, 3, 12,  4, 17,  8, 34, 10, 35, 12, 26, MID, 0, BLOW, 0],
    [15, 4, 21, 10, 22, 14, 60, 10, 43,  6, 24, MID, 0, BLOW, 0],
    [ 7, 3, 12,  4, 17,  8, 34, 10, 34,  3, 14, MID, 0, BLOW, 0],
    [17, 4, 24,  8, 22, 14, 50, 10, 43,  0,  9, LOW, 1, BLOW, 0],
    [ 5, 9,  6,  4, 16, 10, 28,  2, 26,  0, 20, OVER, 0, BLOW, 0],
    [ 8, 8,  8,  8, 22, 13, 40,  2, 28, -2, 20, OVER, 0, BLOW, 0],
    [ 8, 2, 26, 11,  0,  0,  0,  0, 28,  0, 40, GRAB, 1, BLOW, 0],
    [16, 1, 32,  8, 20, 12, 50, 14, 26, 28, 34, MID, 0, SHOT, 48],       // FLICKER: over the head of who crouches
    [ 8, 8, 24, 11, 24, 14, 100, -22, 22, 0, 44, MID, 1, ROUNDABOUT, 0], // FLARE
  ],
  [ // NIX, the ghost: comes out where you do not look
    [ 5, 3, 11,  5, 16,  8, 28,  4, 29, 16, 30, MID, 0, BLOW, 0],
    [13, 4, 20, 10, 22, 14, 50,  4, 36, 14, 34, MID, 0, BLOW, 0],
    [ 5, 3, 11,  3, 16,  8, 28,  4, 27,  3, 14, MID, 0, BLOW, 0],
    [15, 4, 22,  8, 22, 14, 44,  4, 30,  0,  8, LOW, 1, BLOW, 0],
    [ 5, 9,  6,  4, 16, 10, 26, -4, 20,  2, 22, OVER, 0, BLOW, 0],
    [ 8, 8,  8,  8, 22, 13, 40, -2, 22,  0, 22, OVER, 0, BLOW, 0],
    [ 8, 2, 24, 11,  0,  0,  0,  0, 28,  0, 40, GRAB, 1, BLOW, 0],
    [34, 6, 24, 11, 24, 13, 50, -2, 24,  4, 30, OVER, 1, SLIP, 24],      // SLIP: fades, comes out behind you, strikes from above
    [15, 1, 30,  8, 20, 12, 40, 12, 24,  0,  9, LOW, 0, SHOT, 32],       // LOST HAND: crawls over the floor
  ],
  [ // KING GRATE: slow, long, and his door
    [ 9, 3, 14,  6, 19,  9, 40,  6, 33, 18, 38, MID, 0, BLOW, 0],
    [22, 4, 26, 12, 24, 16, 70,  6, 38, 12, 34, MID, 0, BLOW, 0],
    [ 9, 3, 14,  6, 19,  9, 40,  6, 34,  4, 20, MID, 0, BLOW, 0],
    [24, 4, 28, 12, 24, 15, 60,  6, 37,  0, 12, LOW, 1, BLOW, 0],
    [ 8, 9,  8,  7, 17, 11, 34, -4, 24,  4, 30, OVER, 0, BLOW, 0],
    [12, 8, 10, 12, 22, 14, 50, -4, 25,  2, 30, OVER, 0, BLOW, 0],
    [14, 3, 30, 15,  0,  0,  0,  0, 34,  0, 50, GRAB, 1, BLOW, 0],
    [28, 1, 34, 11, 24, 14, 60, 14, 28,  4, 18, MID, 1, SHOT, 38],       // COAL SPILL: the coal hops
    [36, 1, 36, 13, 24, 15, 60, 10, 24,  0, 13, LOW, 1, SHOT, 64],       // STAMP: a wave along the floor
  ],
];
const W_WIND = 0, W_ACT = 1, W_REC = 2, W_DMG = 3, W_STUN = 4, W_GUARD = 5, W_PUSH = 6, W_X0 = 7, W_X1 = 8, W_Y0 = 9, W_Y1 = 10, W_HOW = 11, W_FALL = 12, W_KIND = 13, W_AUX = 14;
const STOP = [0, 4, 7, 4, 7, 4, 7, 5, 9, 9];         // ticks both stand still when a blow lands
const RANK = [0, 1, 2, 1, 2, 1, 2, 9, 3, 3];         // a blow that touched may turn into one of higher rank
const SCALE = [100, 100, 85, 70, 60, 50];            // worth of the 1st, 2nd ... blow of a chain
const DOOR_T = 80;                                    // ticks King Grate's door stays open after what opened it

// the opponent, by level: the WARM ladder is 0 1 2 3 4, the WILD one 3 4 5 6 7
const HEAD = [
// delay see wrong punish pause chain guess extra
  [28, 25, 45, 12, 46,  0,  8, 12],
  [24, 36, 34, 28, 36, 15, 12,  9],
  [21, 48, 25, 42, 28, 35, 16,  6],
  [19, 55, 20, 50, 25, 45, 19,  4],
  [18, 56, 18, 50, 26, 45, 20,  3],
  [15, 72, 10, 74, 15, 76, 26,  0],
  [14, 78,  7, 82, 12, 86, 28,  0],
  [13, 85,  4, 90, 10, 95, 30,  0],
];
const KNOWS = [7, 5, 2, 2, 2, 2, 2, 2];               // seen that often, a move is expected
const H_DELAY = 0, H_SEE = 1, H_WRONG = 2, H_PUNISH = 3, H_PAUSE = 4, H_CHAIN = 5, H_GUESS = 6, H_EXTRA = 7;
// what each likes: the distance it wants, then weights of light, heavy, sweep, throw, jump in, special 1, special 2 (near), and of special 1, special 2, jump (far)
const LIKES = [
  [24, 30, 16, 14, 12, 14,  8,  6, 34,  0, 26],
  [26, 22, 18, 12, 14,  6, 10, 18, 26,  0, 10],
  [42, 22, 22, 18,  6,  4, 10, 18, 60,  0,  4],
  [32, 24, 16, 14, 12, 12, 12, 10, 26, 34, 12],
  [38, 18, 26, 16, 10,  4, 12, 14, 34, 22,  4],
];
const LADDER = [[1, 2, 3, 0, 4], [2, 0, 3, 1, 4], [1, 0, 3, 2, 4], [1, 2, 0, 3, 4]];   // who waits on each step, by the player's fighter

// ---------------------------------------------------------------- the state (two sides, 0 the player, 1 the opponent)
const two = (v) => [v, v];
function fight(f0, f1, level, seed, opt) {
  const o = opt || {};
  const g = {
    f: [f0, f1], lv: level, r: seed * 7919 + 1, clock: ROUND, tick: 0, stop: 0, noguard: !!o.noguard, head0: o.head0 === undefined ? -1 : o.head0,
    x: two(0), y: two(0), vx: two(0), vy: two(0), face: [1, -1], hp: two(0), st: two(0), t: two(0), mv: two(0), hit: two(0), stun: two(0), low: two(0),
    safe: two(0), chain: two(0), want: two(0), wantT: two(0), pad: two(0), back: two(99), pressA: two(99), pressB: two(99), air: two(0), late: two(0), met: two(0), grown: two(0), lights: two(0),
    door: two(0), nid: two(0), goal: two(0),
    sOn: two(0), sx: two(0), sy: two(0), svx: two(0), smv: two(0), st2: two(0), sid: two(0),
    hs: [], ev: [], took: [0, 0, 0, 0, 0], fresh: 0, best: 0,
    aT: two(0), aM: two(0), aSeen: two(0), aShot: two(0), aWait: two(30), aTap: two(0), aPun: two(0), aGd: two(0), aMem: [new Array(10).fill(0), new Array(10).fill(0)], aStr: two(0),
  };
  start(g);
  return g;
}
function start(g) {                                                            // a round begins
  for (let p = 0; p < 2; p++) {
    g.x[p] = (p === 0 ? 84 : 156) * FP; g.y[p] = 0; g.vx[p] = 0; g.vy[p] = 0; g.face[p] = p === 0 ? 1 : -1; g.hp[p] = STAT[g.f[p]][0]; g.st[p] = FREE; g.t[p] = 0; g.mv[p] = 0;
    g.hit[p] = 0; g.stun[p] = 0; g.low[p] = 0; g.safe[p] = 0; g.chain[p] = 0; g.want[p] = 0; g.wantT[p] = 0; g.back[p] = 99; g.air[p] = 0; g.late[p] = 0; g.lights[p] = 0; g.door[p] = 0;
    g.sOn[p] = 0; g.aT[p] = 0; g.aTap[p] = 0; g.aWait[p] = 30; g.aPun[p] = 0; g.aGd[p] = 0; g.aStr[p] = 0;
  }
  g.clock = ROUND; g.stop = 0; g.hs = [];
  for (let i = 0; i < 64; i++) g.hs.push([0, 0, 0, g.x[0], 0, 0, g.x[1], 0, 0, 0, 0, 0]);
}
function rnd(g, n) { g.r = (g.r * 48271) % 2147483647; return div(g.r, 16) % n; }
const row = (g, p) => ROWS[g.f[p]][g.mv[p] - 1];
const px = (g, p) => div(g.x[p], FP);
// a blow that grew out of another skips a third of its wind-up; else the wind-up of an opponent is longer on the first steps of the ladder (a light
// blow gets half of that; a grab 8 more, always: nobody can jump what they cannot see coming)
function wind(g, p) { const w = row(g, p)[W_WIND]; if (g.grown[p]) return div(w * 2, 3); if (p === 0 && g.head0 < 0) return w; const e = HEAD[p === 0 ? g.head0 : g.lv][H_EXTRA]; return w + (row(g, p)[W_HOW] === GRAB ? e + 8 : RANK[g.mv[p]] === 1 ? div(e, 2) : e); }
const grounded = (g, p) => g.y[p] <= 0;

// ---------------------------------------------------------------- one tick
function step(g, m0, m1) {
  read(g, 0, m0); read(g, 1, m1);
  g.tick++;
  if (g.stop > 0) { g.stop--; return; }
  if (g.clock > 0) g.clock--;
  for (let p = 0; p < 2; p++) act(g, p);
  for (let p = 0; p < 2; p++) glide(g, p);
  apart(g);
  // both blows are looked at before either counts, so two that land together both count
  const h0 = touches(g, 0), h1 = touches(g, 1), w0 = g.mv[0], w1 = g.mv[1];
  if (h0) land(g, 0, 1, w0, g.x[0]);
  if (h1) land(g, 1, 0, w1, g.x[1]);
  shots(g);
}
function read(g, p, m) {
  const was = g.pad[p]; g.pad[p] = m;
  const fwd = g.face[p] > 0 ? RIGHT : LEFT, bck = g.face[p] > 0 ? LEFT : RIGHT;
  if (m & bck) { if (g.back[p] > 60) g.back[p] = 0; else if (g.back[p] < 60) g.back[p]++; } else g.back[p] = 99;    // ticks since back went down; 60 = long ago
  g.pressA[p] = (m & A) && !(was & A) ? 0 : Math.min(99, g.pressA[p] + 1);
  g.pressB[p] = (m & B) && !(was & B) ? 0 : Math.min(99, g.pressB[p] + 1);
  if (g.wantT[p] > 0) g.wantT[p]--;
  if (g.pressA[p] === 0 || g.pressB[p] === 0) {
    let w;
    const b = g.pressB[p] === 0;
    if (g.y[p] > 0) w = b ? 6 : 5;
    else if (g.pressA[p] <= 3 && g.pressB[p] <= 3) w = 7;
    else if (m & DN) w = b ? 4 : 3;
    else if (b && (m & fwd)) w = 8;
    else if (b && (m & bck)) w = 9;
    else w = b ? 2 : 1;
    g.want[p] = w; g.wantT[p] = KEEP;
  }
}
function begin(g, p, w, grown) {
  g.grown[p] = grown ? 1 : 0; g.st[p] = MOVE; g.t[p] = 0; g.mv[p] = w; g.hit[p] = 0; g.late[p] = 0; g.want[p] = 0; g.wantT[p] = 0; g.nid[p]++;
  g.low[p] = w === 3 || w === 4 ? 1 : 0;
  g.lights[p] = RANK[w] === 1 ? g.lights[p] + 1 : g.lights[p];
  if (g.y[p] <= 0) g.vx[p] = 0; else g.air[p] = 1;
}
function free(g, p) { g.st[p] = FREE; g.t[p] = 0; g.mv[p] = 0; g.low[p] = 0; g.lights[p] = 0; }
function act(g, p) {
  const s = g.st[p], o = 1 - p, S = STAT[g.f[p]], m = g.pad[p];
  if (g.safe[p] > 0) g.safe[p]--;
  if (g.door[p] > 0) g.door[p]--;
  if (s === FREE) {
    g.chain[p] = 0;
    if (g.x[o] !== g.x[p]) g.face[p] = g.x[o] > g.x[p] ? 1 : -1;
    const fwd = g.face[p] > 0 ? RIGHT : LEFT, bck = g.face[p] > 0 ? LEFT : RIGHT;
    if (g.wantT[p] > 0 && g.want[p] !== 5 && g.want[p] !== 6 && !(shoots(g, p, g.want[p]) && g.sOn[p])) { begin(g, p, g.want[p]); return; }
    if (m & UPB) { g.st[p] = JUMP; g.t[p] = 0; g.air[p] = 0; g.low[p] = 0; g.nid[p]++; g.vy[p] = S[3]; g.vx[p] = ((m & fwd) ? S[4] : (m & bck) ? -S[4] : 0) * g.face[p]; g.y[p] = 1; g.want[p] = 0; return; }
    g.low[p] = (m & DN) ? 1 : 0;
    g.vx[p] = g.low[p] ? 0 : (m & fwd) ? S[1] * g.face[p] : (m & bck) ? -S[2] * g.face[p] : 0;
    g.t[p]++;
  } else if (s === JUMP) {
    g.t[p]++;
    if (g.wantT[p] > 0 && !g.air[p] && (g.want[p] === 5 || g.want[p] === 6)) begin(g, p, g.want[p]);
  } else if (s === MOVE) moving(g, p);
  else if (s === HURT || s === GUARD) {
    g.stun[p]--; g.t[p]++; g.vx[p] = div(g.vx[p] * 7, 8);
    if (g.stun[p] <= 0) { if (s === HURT) g.safe[p] = 0; g.late[p] = 0; free(g, p); }
  } else if (s === DOWN) {
    g.t[p]++; g.vx[p] = div(g.vx[p] * 3, 4);
    if (g.t[p] >= 26) { g.st[p] = RISE; g.t[p] = 0; g.safe[p] = 24; g.chain[p] = 0; }
  } else if (s === RISE) { g.t[p]++; g.vx[p] = 0; if (g.t[p] >= 14) free(g, p); }
  else if (s === HOLD) hold(g, p);
  else g.t[p]++;
}
const shoots = (g, p, w) => ROWS[g.f[p]][w - 1][W_KIND] === SHOT;
function moving(g, p) {
  const r = row(g, p), w = wind(g, p), o = 1 - p, k = r[W_KIND], air = g.mv[p] === 5 || g.mv[p] === 6;
  const t = g.t[p];
  // a throw wins over the light or heavy blow that the first of the two buttons began
  if (t <= 3 && g.wantT[p] > 0 && g.want[p] === 7 && !air && g.mv[p] !== 7) { begin(g, p, 7); return; }
  // a blow that touched turns into the next one
  if (g.hit[p] > 0 && g.wantT[p] > 0 && g.want[p] > 0) {
    const n = g.want[p], up = RANK[n] > RANK[g.mv[p]] && RANK[n] < 9, again = RANK[n] === 1 && RANK[g.mv[p]] === 1 && g.lights[p] < 3 && g.met[p] === 1 && t > g.hit[p] + 3;     // light goes on to light only when it hit, twice
    if (!air && n !== 5 && n !== 6 && (up || again) && t <= g.hit[p] + 13 && !(shoots(g, p, n) && g.sOn[p])) { begin(g, p, n, true); return; }
  }
  if (g.y[p] <= 0) {
    if (k === DASH || k === TANK) { if (t === w) g.vx[p] = r[W_AUX] * g.face[p]; if (t >= w + r[W_ACT] || g.hit[p] > 0) g.vx[p] = div(g.vx[p] * 3, 4); }
    else g.vx[p] = div(g.vx[p] * 7, 8);
  }
  if (k === UP) { if (t === 0) g.safe[p] = w + 4; if (t === w) { g.vy[p] = r[W_AUX]; g.y[p] = 1; g.vx[p] = 14 * g.face[p]; } }
  if (k === SHOT && t === w) {
    g.sOn[p] = 1; g.smv[p] = g.mv[p]; g.sx[p] = g.x[p] + g.face[p] * div(r[W_X0] + r[W_X1], 2) * FP; g.svx[p] = r[W_AUX] * g.face[p]; g.st2[p] = 0; g.sid[p]++; g.hit[p] = 0;
  }
  if (k === SLIP) {
    if (t === 6) { const side = g.x[p] < g.x[o] ? 1 : -1; let q = px(g, o) + side * r[W_AUX]; if (q < WALL_L || q > WALL_R) q = px(g, o) - side * r[W_AUX]; g.goal[p] = q; g.safe[p] = w - 18; }     // the ring shows where
    if (t === w - 12) { g.x[p] = g.goal[p] * FP; g.face[p] = g.x[o] > g.x[p] ? 1 : -1; }
  }
  if (g.f[p] === 4) {                                                           // the king's door
    if (g.mv[p] === 8 && t === 8) g.door[p] = DOOR_T + w;                         // the coal is taken out of it
    if (g.mv[p] === 9 && t === w) g.door[p] = DOOR_T;
    if (k !== SHOT && RANK[g.mv[p]] >= 2 && t === w + r[W_ACT]) g.door[p] = DOOR_T - 20;
  }
  if (r[W_HOW] === GRAB && t >= w && t < w + r[W_ACT] && grab(g, p, r)) return;
  g.t[p]++;
  const all = w + r[W_ACT] + r[W_REC] + (g.late[p] === 1 ? 12 : 0) + (g.met[p] === 2 && g.hit[p] > 0 && RANK[g.mv[p]] === 1 ? 6 : 0);     // a light blow bounces off a guard
  if (air) { if (g.t[p] > w + r[W_ACT] + r[W_REC]) g.t[p] = w + r[W_ACT] + r[W_REC]; }
  else if (k === UP) { if (g.t[p] > w + r[W_ACT] && g.y[p] > 0) g.t[p] = w + r[W_ACT]; else if (g.t[p] >= all && g.y[p] <= 0) free(g, p); }
  else if (g.t[p] >= all) free(g, p);
}
function glide(g, p) {
  if (g.st[p] === HELD) return;
  if (g.y[p] > 0) {
    g.vy[p] -= g.st[p] === FALL ? 5 : STAT[g.f[p]][5]; g.y[p] += g.vy[p];
    if (g.y[p] <= 0 && g.vy[p] <= 0) {
      g.y[p] = 0; g.vy[p] = 0;
      if (g.st[p] === FALL) { g.st[p] = g.hp[p] <= 0 ? OUT : DOWN; g.t[p] = 0; }
      else if (g.st[p] === JUMP) { g.vx[p] = 0; free(g, p); }
      else if (g.st[p] === MOVE) { g.vx[p] = 0; if (g.mv[p] === 5 || g.mv[p] === 6) { if (g.hit[p] > 0 && g.met[p] === 1) free(g, p); else { g.st[p] = GUARD; g.stun[p] = row(g, p)[W_REC] + (g.hit[p] > 0 ? 12 : 0); g.late[p] = 3; } } }   // an air blow that missed or was guarded: a stumble (late 3)
    }
  }
  g.x[p] += g.vx[p];
}
function apart(g) {
  if (g.st[0] === HELD || g.st[1] === HELD) { clampx(g); return; }
  let d = g.x[1] - g.x[0], a = Math.abs(d);
  if (a > FAR * FP) { const e = div(a - FAR * FP, 2) + 1, s = d > 0 ? 1 : -1; g.x[0] += s * e; g.x[1] -= s * e; }
  const need = (STAT[g.f[0]][6] + STAT[g.f[1]][6]) * FP;
  if (a < need && g.y[0] < 20 * FP && g.y[1] < 20 * FP && gone(g, 0) + gone(g, 1) === 0 && g.st[0] < DOWN && g.st[1] < DOWN) {
    const e = div(need - a, 2) + 1, s = d > 0 ? 1 : d < 0 ? -1 : g.face[0];
    g.x[0] -= s * e; g.x[1] += s * e; clampx(g);
    d = Math.abs(g.x[1] - g.x[0]);
    if (d < need) { const q = s * (need - d); if (g.x[0] <= WALL_L * FP || g.x[0] >= WALL_R * FP) g.x[1] += q; else g.x[0] -= q; }
  }
  clampx(g);
}
function clampx(g) { for (let p = 0; p < 2; p++) g.x[p] = Math.max(WALL_L * FP, Math.min(WALL_R * FP, g.x[p])); }
// 1 while a slipping ghost is not there
function gone(g, p) { return g.st[p] === MOVE && row(g, p)[W_KIND] === SLIP && g.t[p] >= 6 && g.t[p] < wind(g, p) - 12 ? 1 : 0; }

function open(g, d) {                                                           // can d be touched at all?
  return !(g.safe[d] > 0 || g.st[d] === DOWN || g.st[d] === RISE || g.st[d] >= HOLD || gone(g, d) || g.st[d] === FALL);
}
const tall = (g, d) => (g.low[d] && g.y[d] <= 0 ? STAT[g.f[d]][8] : STAT[g.f[d]][7]);
function meets(g, d, x0, x1, y0, y1) {                                          // a box in pixels against the body of d
  const q = px(g, d), h = STAT[g.f[d]][6], b = div(g.y[d], FP);
  return x1 >= q - h && x0 <= q + h && y1 >= b && y0 <= b + tall(g, d);
}
function touches(g, a) {
  if (g.st[a] !== MOVE || g.hit[a] > 0) return false;
  const r = row(g, a), w = wind(g, a), t = g.t[a] - 1, d = 1 - a;               // t was counted up already
  if (r[W_HOW] === GRAB || r[W_KIND] === SHOT || t < w || t >= w + r[W_ACT] || !open(g, d)) return false;
  const f = g.face[a], q = px(g, a), b = div(g.y[a], FP);
  const u = q + f * r[W_X0], v = q + f * r[W_X1];
  return meets(g, d, Math.min(u, v), Math.max(u, v), b + r[W_Y0], b + r[W_Y1]);
}
function guards(g, d, how) {
  if (g.st[d] === GUARD && g.late[d] === 3) return false;                       // stumbling after a missed air blow
  if (g.st[d] !== FREE && g.st[d] !== GUARD) return false;
  if (g.noguard && d === 1) return false;
  if (g.back[d] >= 99) return false;
  const low = (g.pad[d] & DN) !== 0;
  return how === LOW ? low : how === OVER ? !low : true;
}
// a blow (move w of side a) reaches d; ox = where it comes from
function land(g, a, d, w, ox, shot) {
  const r = ROWS[g.f[a]][w - 1], how = r[W_HOW], from = g.x[d] >= ox ? 1 : -1, big = RANK[w] >= 2;
  if (!shot) { g.hit[a] = g.t[a]; g.met[a] = 1; }
  // the defender faces the blow, also one that comes from behind
  if (guards(g, d, how)) {
    const fresh = g.back[d] <= FRESH && (d === 0 || g.lv >= 5 || g.head0 >= 0);        // rivals know the fresh guard only on the upper WILD steps
    if (!shot) g.met[a] = 2;
    let c = RANK[w] === 3 ? Math.max(1, div(r[W_DMG], 5)) : 0;
    if (fresh) { c = 0; if (d === 0) g.fresh++; if (!shot) g.late[a] = 1; }
    g.hp[d] = Math.max(1, g.hp[d] - c);                                         // a guard never loses a round
    g.st[d] = GUARD; g.t[d] = 0; g.mv[d] = 0; g.late[d] = 0; g.stun[d] = fresh ? 5 : r[W_GUARD]; g.low[d] = (g.pad[d] & DN) ? 1 : 0;
    shove(g, a, d, from, fresh ? 10 : div(r[W_PUSH] * 2, 5), shot);
    g.stop = fresh ? 8 : 3; g.ev.push(['guard', a, w, fresh]);
    return;
  }
  // iron that has begun to run is not stopped by one blow
  const tank = g.st[d] === MOVE && row(g, d)[W_KIND] === TANK && g.t[d] >= 5 && g.t[d] < wind(g, d) + row(g, d)[W_ACT] && g.air[d] !== 7;
  let dm = r[W_DMG], shut = false;
  g.chain[d]++;
  dm = Math.max(1, div(dm * SCALE[Math.min(5, g.chain[d] - 1)], 100));
  if (g.f[d] === 4) { if (g.door[d] > 0) dm = div(dm * 3, 2); else { dm = Math.max(1, div(dm, 2)); shut = !big || shot; } }
  g.hp[d] = Math.max(0, g.hp[d] - dm);
  if (d === 0) g.took[shot ? 4 : how] += dm; else g.best = Math.max(g.best, g.chain[d]);
  g.stop = STOP[w]; g.ev.push(['hit', a, w, dm]);
  if (g.hp[d] > 0 && ((tank && dm < 12) || shut)) { if (tank) g.air[d] = 7; g.chain[d] = 0; return; }        // it goes on: the iron took it (once), or the door was shut
  const fall = r[W_FALL] || g.hp[d] <= 0 || g.y[d] > 0;
  if (fall) { g.st[d] = FALL; g.vy[d] = g.hp[d] <= 0 ? 74 : 56; g.y[d] = Math.max(1, g.y[d]); g.vx[d] = from * Math.max(28, div(r[W_PUSH] * 2, 3)); }
  else { g.st[d] = HURT; g.stun[d] = r[W_STUN]; shove(g, a, d, from, r[W_PUSH], shot); }
  g.t[d] = 0; g.mv[d] = 0; g.want[d] = 0; g.wantT[d] = 0; g.air[d] = 0; g.late[d] = 0;
}
function shove(g, a, d, from, v, shot) {                                        // at the wall the one who struck is pushed away instead
  const q = px(g, d);
  if (!shot && ((from < 0 && q <= WALL_L + 2) || (from > 0 && q >= WALL_R - 2))) { if (g.y[a] <= 0) g.vx[a] = -from * v; g.vx[d] = 0; } else g.vx[d] = from * v;
}
function grab(g, a, r) {
  const d = 1 - a, way = (px(g, d) - px(g, a)) * g.face[a];
  if (g.y[d] > 0 || !open(g, d) || g.st[d] === HURT || g.st[d] === GUARD || way < 0 || way > r[W_X1]) return false;
  g.st[a] = HOLD; g.t[a] = 0; g.st[d] = HELD; g.t[d] = 0; g.mv[d] = 0; g.vx[a] = 0; g.vx[d] = 0; g.stop = 4; g.hit[a] = 1; g.chain[d] = 1; g.ev.push(['grab', a, g.mv[a], 0]);
  return true;
}
function hold(g, a) {
  const d = 1 - a, r = row(g, a), t = g.t[a];
  if (t < 18) { g.x[d] = g.x[a] + g.face[a] * 16 * FP; g.y[d] = (t < 9 ? t * 2 : 18) * FP; g.face[d] = -g.face[a]; }
  if (t === 18) {
    let dm = r[W_DMG]; if (g.f[d] === 4) dm = g.door[d] > 0 ? div(dm * 3, 2) : div(dm, 2);
    g.hp[d] = Math.max(0, g.hp[d] - dm); if (d === 0) g.took[GRAB] += dm;
    g.st[d] = FALL; g.t[d] = 0; g.vy[d] = 30; g.vx[d] = g.face[a] * 46; g.stop = 6; g.ev.push(['hit', a, g.mv[a], dm]);
  }
  g.t[a]++;
  if (g.t[a] > 34) free(g, a);
}
function shots(g) {
  for (let p = 0; p < 2; p++) {
    if (!g.sOn[p]) continue;
    const d = 1 - p, r = ROWS[g.f[p]][g.smv[p] - 1];
    g.st2[p]++; g.sx[p] += g.svx[p];
    const c = g.st2[p] % 24, hop = g.f[p] === 4 && g.smv[p] === 8 ? div(c * (24 - c), 9) : 0;    // the king's coal hops 16 pixels high
    g.sy[p] = hop;
    const q = div(g.sx[p], FP);
    if (q < 0 || q > 240 || g.st2[p] > 150) { g.sOn[p] = 0; continue; }
    if (g.sOn[d] && Math.abs(g.sx[d] - g.sx[p]) < 10 * FP && ROWS[g.f[d]][g.smv[d] - 1][W_HOW] === r[W_HOW]) { g.sOn[p] = 0; g.sOn[d] = 0; g.ev.push(['clash', p, 0, 0]); continue; }
    if (open(g, d) && meets(g, d, q - 6, q + 6, r[W_Y0] + hop, r[W_Y1] + hop)) { g.sOn[p] = 0; land(g, p, d, g.smv[p], g.sx[p] - g.svx[p] * 2, true); }
  }
}

// ---------------------------------------------------------------- the opponent's head: it sees the fight `delay` ticks late and answers what it saw, never a button
// aM the buttons held for aT ticks; aTap a press for the next tick; aWait ticks until the next idea; aMem how often each move was seen
function note(g) {                                                              // at the end of every tick, for both sides: what can be seen
  const e = g.hs[g.tick & 63];
  for (let p = 0; p < 2; p++) { const k = p * 6; e[k] = g.st[p]; e[k + 1] = g.mv[p]; e[k + 2] = g.t[p]; e[k + 3] = g.x[p]; e[k + 4] = g.y[p]; e[k + 5] = g.nid[p]; }
}
const pct = (g, n) => rnd(g, 100) < n;
function say(g, p, m, t) { g.aM[p] = m; g.aT[p] = t; }
// what reaches over d pixels: 1 light, 2 heavy, 3 special 1 (who runs with it), 0 nothing
function reachFor(g, p, d) { const S = ROWS[g.f[p]], h = STAT[g.f[1 - p]][6]; return d <= S[0][W_X1] + h ? 1 : d <= S[1][W_X1] + h ? 2 : g.f[p] < 2 ? 3 : 0; }
function think(g, p, level) {
  const H = HEAD[level], o = 1 - p, S = ROWS[g.f[p]], K = LIKES[g.f[p]], M = g.aMem[p];
  const e = g.hs[(g.tick - H[H_DELAY] + 64) & 63], k = o * 6;
  const os = e[k], om = e[k + 1], ot = e[k + 2], oid = e[k + 5];
  const d = div(Math.abs(g.x[o] - g.x[p]), FP), s = g.st[p];
  if (g.tick % 240 === 0) for (let i = 0; i < 10; i++) if (M[i] > 0) M[i]--;
  // 1 a move it has not seen yet: does it answer, and right?
  if (oid !== g.aSeen[p] && os === MOVE && om > 0) {
    g.aSeen[p] = oid; if (M[om] < 8) M[om]++;
    const r = ROWS[g.f[o]][om - 1], reach = r[W_KIND] === SLIP || r[W_KIND] === DASH || r[W_KIND] === TANK ? 90 : r[W_X1] + STAT[g.f[p]][6] + 8;
    if (r[W_KIND] !== SHOT && d <= reach && pct(g, H[H_SEE] + M[om] * 5)) {
      const right = M[om] >= KNOWS[level] || !pct(g, H[H_WRONG]);
      if (r[W_HOW] === GRAB) { if (right) say(g, p, BK | UPB, 3); }
      else { const low = r[W_HOW] === LOW ? right : r[W_HOW] === OVER ? !right : rnd(g, 2) === 0; say(g, p, BK | (low ? DN : 0), Math.max(14, r[W_WIND] + r[W_ACT] - H[H_DELAY] + 12)); g.aPun[p] = 1; }
      g.aWait[p] = 4;
    }
  }
  // 2 somebody jumps at it
  if (oid !== g.aSeen[p] && os === JUMP && ot > 6 && d < 64) {
    g.aSeen[p] = oid; if (M[0] < 8) M[0]++;
    if (pct(g, H[H_SEE] + M[0] * 5)) {
      if (pct(g, H[H_PUNISH]) && g.f[p] !== 3 && s === FREE) { g.aTap[p] = g.f[p] === 0 || g.f[p] === 2 ? (BK | B) : B; g.aT[p] = 0; } else say(g, p, BK, 22);
      g.aWait[p] = 4;
    }
  }
  // 3 something flies
  if (g.sOn[o] && g.sid[o] !== g.aShot[p] && !(g.f[p] === 4 && g.door[p] === 0)) {       // the king walks through it while his door is shut
    const q = div(Math.abs(g.sx[o] - g.x[p]), FP);
    if (q < 26 + H[H_DELAY]) {
      g.aShot[p] = g.sid[o]; const r = ROWS[g.f[o]][g.smv[o] - 1], w = g.smv[o]; if (M[w] < 8) M[w]++;
      if (pct(g, H[H_SEE] + 10 + M[w] * 5)) {
        const right = M[w] >= KNOWS[level] || !pct(g, H[H_WRONG]);
        const duck = r[W_Y0] > STAT[g.f[p]][8];
        if (right && duck && M[w] >= KNOWS[level]) say(g, p, DN, div(q * FP, r[W_AUX]) + 5);   // it knows this one: under it or over it, and closer
        else if (right && M[w] >= KNOWS[level]) say(g, p, UPB | FW, 3);
        else if (r[W_HOW] === LOW) { if (right && rnd(g, 2) === 0) say(g, p, UPB | FW, 3); else say(g, p, BK | (right ? DN : 0), 26); }
        else if (right && duck) { if (rnd(g, 3) === 0) say(g, p, UPB | FW, 3); else say(g, p, DN, 22); }
        else say(g, p, BK, 26);
        g.aWait[p] = 2;
      }
    }
  }
  // 4 its own chain goes on when the blow touched
  if (s === MOVE && g.hit[p] > 0 && g.aStr[p] > 0 && g.stop === 0 && g.t[p] > g.hit[p] + 1) {
    const n = RANK[g.mv[p]] === 1 ? 2 : 3; g.aStr[p]--;
    if (n === 2) return B; return (g.f[p] === 2 ? BK : g.f[p] === 1 || g.f[p] === 0 || g.f[p] === 4 ? FW : BK) | B;
  }
  if (g.aTap[p] > 0) { const m = g.aTap[p]; g.aTap[p] = 0; g.aM[p] = 0; return m; }
  // 5 it guarded: strike back, once the other stands on the floor
  if (s === GUARD && g.late[p] !== 3) g.aGd[p] = 1;
  if (s === HURT || s === FALL) g.aGd[p] = 0;
  if (g.aGd[p] === 1 && s === FREE) {
    if (g.y[o] > 6 * FP && d < 50) return BK;
    g.aGd[p] = 0;
    if (d < 60 && !g.sOn[o] && pct(g, H[H_PUNISH] + M[g.mv[o]] * 6)) { g.aT[p] = 0; g.aStr[p] = M[g.mv[o]] >= KNOWS[level] || pct(g, H[H_CHAIN]) ? 2 : pct(g, H[H_CHAIN] + 20) ? 1 : 0; const q = reachFor(g, p, d); if (q) return q === 3 ? FW | B : q === 2 ? B : A; }
  }
  // it saw a miss: strike back
  if (s === FREE && d < 60) {
    const r = om > 0 && os === MOVE ? ROWS[g.f[o]][om - 1] : null;
    const left = r ? r[W_WIND] + r[W_ACT] + r[W_REC] - ot - H[H_DELAY] : 0;
    if (r && ot > r[W_WIND] + r[W_ACT] && left > 3 && g.aPun[p] !== 2) {
      g.aPun[p] = 2;
      if (pct(g, H[H_PUNISH])) {
        g.aT[p] = 0; g.aStr[p] = pct(g, H[H_CHAIN]) ? 2 : 0;
        const q = reachFor(g, p, d); if (q) return q === 3 ? FW | B : q === 2 ? B : A;
      }
    }
  }
  if (os !== MOVE) g.aPun[p] = 0;
  if (g.aT[p] > 0) { g.aT[p]--; return g.aM[p]; }
  if (s !== FREE) return g.aM[p] & (BK | DN);
  // 6 an idea of its own
  let top = 0; for (let i = 0; i < 10; i++) if (M[i] > M[top]) top = i;
  const flies = M[top] >= KNOWS[level] && top > 0 && ROWS[g.f[o]][top - 1][W_KIND] === SHOT;
  if (g.aWait[p] > 0) {
    g.aWait[p]--;
    if (M[top] >= KNOWS[level]) {                                               // it knows you by now: it waits on guard for the one move, walks up to who only throws
      const r = top === 0 ? null : ROWS[g.f[o]][top - 1], how = r ? r[W_HOW] : OVER, k = r ? r[W_KIND] : BLOW;
      if (k === SHOT) return d > K[0] + 10 || g.f[p] === 4 ? FW : BK | (how === LOW ? DN : 0);
      if (how !== GRAB && d < (k === BLOW ? 62 : 110)) return BK | (how === OVER ? 0 : DN);
    }
    return d > K[0] + 30 && g.aWait[p] % 3 !== 0 ? FW : 0;
  }
  g.aWait[p] = H[H_PAUSE] + rnd(g, H[H_PAUSE]);
  if (d < 56 && !flies && pct(g, H[H_GUESS] + M[top] * 7)) {                               // it waits for what it has seen most
    const how = top === 0 ? OVER : ROWS[g.f[o]][top - 1][W_HOW];
    if (how === GRAB) { if (rnd(g, 2) === 0) say(g, p, BK | UPB, 3); else g.aTap[p] = A; }
    else say(g, p, BK | (how === LOW || (how === MID && rnd(g, 2) === 0) ? DN : 0), 16 + rnd(g, 24));
    return 0;
  }
  if (flies && d > K[0] + 10) { say(g, p, FW, 10); return FW; }
  if (d > K[0] + 14) {
    const c = rnd(g, 100);
    if (c < K[8]) { g.aTap[p] = FW | B; return 0; }
    if (c < K[8] + K[9]) { g.aTap[p] = BK | B; return 0; }
    if (c < K[8] + K[9] + K[10]) { say(g, p, UPB | FW, 3); g.aStr[p] = 0; g.aWait[p] = 0; g.aTap[p] = 0; g.aM[p] = UPB | FW; return UPB | FW; }
    say(g, p, FW, 8 + rnd(g, 20)); return FW;
  }
  let sum = 0; for (let i = 1; i < 8; i++) sum += K[i];
  let c = rnd(g, sum), i = 1; while (c >= K[i]) { c -= K[i]; i++; }
  g.aStr[p] = pct(g, H[H_CHAIN]) ? (pct(g, H[H_CHAIN]) ? 2 : 1) : 0;
  if (i === 1) { if (rnd(g, 3) === 0) { say(g, p, DN, 2); return DN | A; } return A; }
  if (i === 2) return B;
  if (i === 3) return DN | B;
  if (i === 4) return A | B;
  if (i === 5) { say(g, p, UPB | FW, 3); return UPB | FW; }
  if (i === 6) return FW | B;
  return BK | B;
}
// in the air its head has one thought: strike on the way down
function turn(g, p, m) { const r = g.x[1 - p] > g.x[p]; return (m & 63) | (m & FW ? (r ? RIGHT : LEFT) : 0) | (m & BK ? (r ? LEFT : RIGHT) : 0); }
function thinkAir(g, p) { const o = 1 - p, d = Math.abs(g.x[o] - g.x[p]) / FP; return g.st[p] === JUMP && g.vy[p] < 0 && !g.air[p] && d < 34 ? (rnd(g, 2) ? A : B) : 0; }
function head(g, p, level) { const m = think(g, p, level); return g.st[p] === JUMP ? thinkAir(g, p) : turn(g, p, m); }

// ---------------------------------------------------------------- players to try the numbers with
function away(g) { return g.x[1] > g.x[0] ? [RIGHT, LEFT] : [LEFT, RIGHT]; }
const BOTS = {
  // stands there
  idle: () => 0,
  // one button, again and again, never moves
  mashA: (g) => (g.tick % 8 === 0 ? A : 0), mashB: (g) => (g.tick % 10 === 0 ? B : 0),
  left: () => LEFT, right: () => RIGHT, up: () => UPB, down: () => DN,
};
// one move again and again, but walks up to where it reaches
function only(w) {
  return (g) => {
    const [f, b] = away(g), r = ROWS[g.f[0]][w - 1], d = Math.abs(g.x[1] - g.x[0]) / FP;
    const reach = r[W_KIND] === SHOT || r[W_KIND] === SLIP ? 200 : r[W_KIND] === DASH || r[W_KIND] === TANK ? 60 : r[W_X1] + STAT[g.f[1]][6] - 2;
    if (g.st[0] === JUMP) return g.vy[0] < 0 && d < 34 && g.tick % 3 === 0 ? (w === 5 ? A : B) : 0;
    if (w === 5 || w === 6) return UPB | (d > 20 ? f : 0);
    if (d > reach) return f;
    if (g.tick % 6 !== 0) return 0;
    return [0, A, B, DN | A, DN | B, 0, 0, A | B, f | B, b | B][w];
  };
}
// a person: sees what is there `slow` ticks late (18 = 0.3 s), answers a share of it, right or wrong; stands on guard for a share of the time and
// strikes back after a guard; else does something bold
function person(o) {
  const c = Object.assign({ slow: 18, sees: 80, wrong: 15, strikes: 80, chain: 2, bold: 30, calm: 50, wait: 20 }, o);
  return (g) => turn(g, 0, personal(g, c));
}
function personal(g, c) {
  const q = g.bot || (g.bot = { id: -1, m: 0, t: 0, str: 0, wait: 20, sid: -1, gd: 0, r: g.r + 5 });
  const rn = (n) => { q.r = (q.r * 48271) % 2147483647; return div(q.r, 16) % n; };
  const d = div(Math.abs(g.x[1] - g.x[0]), FP), e = g.hs[(g.tick - c.slow + 64) & 63], h = STAT[g.f[1]][6], S = ROWS[g.f[0]], s = g.st[0], f = g.f[0];
  const special = (f >= 2 ? BK : FW) | B;
  if (e[6] === MOVE && e[11] !== q.id) {
    q.id = e[11]; const r = ROWS[g.f[1]][e[7] - 1], w = r[W_HOW];
    if (rn(100) < c.sees && r[W_KIND] !== SHOT) {
      const ok = rn(100) >= c.wrong;
      if (w === GRAB) { if (ok) { q.m = BK | UPB; q.t = 3; } } else { q.m = BK | ((w === LOW ? ok : w === OVER ? !ok : 0) ? DN : 0); q.t = Math.max(12, r[W_WIND] + HEAD[g.lv][H_EXTRA] - c.slow + r[W_ACT] + 6); }
    }
  }
  if (g.sOn[1] && g.sid[1] !== q.sid && Math.abs(g.sx[1] - g.x[0]) / FP < 46) { q.sid = g.sid[1]; if (rn(100) < c.sees) { q.m = BK | (ROWS[g.f[1]][g.smv[1] - 1][W_HOW] === LOW ? DN : 0); q.t = 26; } }
  if (s === MOVE) { if (g.hit[0] > 0 && q.str > 0 && g.stop === 0) { q.str--; return RANK[g.mv[0]] === 1 ? B : special; } return 0; }
  if (s === JUMP) return g.vy[0] < 0 && d < 34 && !g.air[0] ? B : 0;
  if (s === GUARD && g.late[0] !== 3) q.gd = 1;
  if (s === HURT || s === FALL) q.gd = 0;
  if (s !== FREE) return q.m & (BK | DN);
  const miss = g.st[1] === MOVE && g.t[1] > wind(g, 1) + row(g, 1)[W_ACT] + 4 && !g.sOn[1];
  if (q.gd || miss) {
    if (g.y[1] > 6 * FP && d < 50) return BK;
    const was = q.gd; q.gd = 0;
    if (rn(100) < (was ? c.strikes : div(c.strikes, 12))) { q.t = 0; q.str = c.chain; if (d <= S[0][W_X1] + h) return A; if (d <= S[1][W_X1] + h) return B; }
  }
  if (q.t > 0) { q.t--; return q.m; }
  if (q.wait > 0) { q.wait--; return d > 50 ? FW : q.idle ? BK : 0; }
  q.wait = div(c.wait, 2) + rn(c.wait); q.idle = rn(100) < c.calm;
  if (rn(100) < c.bold) {
    if (d > 50) return rn(3) === 0 ? special : FW | UPB;
    q.str = c.chain; const k = rn(10); return k < 4 ? A : k < 6 ? B : k < 8 ? DN | B : A | B;
  }
  return 0;
}

function round(g, bot) {
  start(g); g.bot = null;
  for (let i = 0; i < ROUND * 2; i++) {
    const m0 = g.head0 >= 0 ? head(g, 0, g.head0) : bot(g), m1 = head(g, 1, g.lv);
    step(g, m0, m1); note(g); g.ev.length = 0;
    if (g.hp[0] <= 0 || g.hp[1] <= 0 || g.clock <= 0) break;
  }
  const a = g.hp[0] * STAT[g.f[1]][0], b = g.hp[1] * STAT[g.f[0]][0];             // time: the larger share of the full bar wins
  return a > b ? 1 : a < b ? -1 : 0;
}
function match(f0, f1, lv, seed, bot, opt) {                                    // best of three; a draw counts for the opponent
  const g = fight(f0, f1, lv, seed, opt); let a = 0, b = 0, t = 0;
  while (a < 2 && b < 2) { const r = round(g, bot); t += ROUND - g.clock; if (r > 0) a++; else b++; }
  return { win: a === 2, ticks: t, rounds: a + b, g };
}
function ladder(f, seed, bot, wild, opt) { for (let i = 0; i < 5; i++) if (!match(f, LADDER[f][i], i + (wild ? 3 : 0), seed * 31 + i, bot, opt).win) return i; return 5; }

module.exports = { fight, start, step, note, head, think, match, ladder, round, BOTS, only, person, STAT, ROWS, HEAD, LIKES, LADDER, STOP, RANK, SCALE, NAMES, MOVE_NAMES };
if (require.main !== module) return;

const cmd = process.argv[2] || 'table', N = +(process.env.N || 40);
const mean = (a) => a.reduce((x, y) => x + y, 0) / a.length;
if (cmd === 'table') {
  const people = [['stands there', BOTS.idle], ['only A', BOTS.mashA], ['only B', BOTS.mashB], ['only LEFT', BOTS.left], ['only RIGHT', BOTS.right], ['only UP', BOTS.up], ['only DOWN', BOTS.down]];
  for (let w = 1; w < 10; w++) people.push(['walks, only ' + MOVE_NAMES[w], only(w)]);
  people.push(['first evening', person({ slow: 24, sees: 40, wrong: 35, strikes: 25, chain: 0, bold: 60, calm: 25 })], ['second evening', person({ slow: 20, sees: 65, wrong: 20, strikes: 60, chain: 1, bold: 45, calm: 50 })],
    ['guards and strikes', person({ slow: 16, sees: 90, wrong: 8, strikes: 95, chain: 2, bold: 25, calm: 85 })]);
  console.log('steps of the ladder won, of 5 (mean of ' + N + ' climbs; in brackets the share that wins it all)');
  console.log(''.padEnd(26) + NAMES.slice(0, 4).map((n) => n.padEnd(16)).join('') + 'WILD, FLINT');
  for (const [n, b] of people) {
    let s = n.padEnd(26);
    for (let f = 0; f < 4; f++) { const a = []; for (let i = 0; i < N; i++) a.push(ladder(f, i + 1, b)); s += (mean(a).toFixed(1) + ' max ' + Math.max(...a) + ' (' + Math.round(a.filter((x) => x === 5).length * 100 / N) + '%)').padEnd(16); }
    const a = []; for (let i = 0; i < N; i++) a.push(ladder(0, i + 1, b, true)); s += mean(a).toFixed(1) + ' (' + Math.round(a.filter((x) => x === 5).length * 100 / N) + '%)';
    console.log(s);
  }
} else if (cmd === 'pairs') {
  const L = +(process.argv[3] || 4);
  console.log('share of matches the left one wins, both heads at level ' + L);
  for (let a = 0; a < 5; a++) { let s = NAMES[a].padEnd(12); for (let b = 0; b < 5; b++) { let w = 0, t = 0, r = 0; for (let i = 0; i < N; i++) { const m = match(a, b, L, i + 1, null, { head0: L }); w += m.win; t += m.ticks; r += m.rounds; } s += (Math.round(w * 100 / N) + '% ' + (t / r / 60).toFixed(0) + 's').padEnd(12); } console.log(s); }
} else if (cmd === 'trace') {
  const g = fight(+process.argv[3], +process.argv[4], +process.argv[5], +process.argv[6] || 1), b = person({});
  for (let i = 0; i < ROUND; i++) { step(g, b(g), head(g, 1, g.lv)); note(g); for (const e of g.ev) console.log(g.tick, e[0], NAMES[g.f[e[1]]], MOVE_NAMES[e[2]], e[3]); g.ev.length = 0; if (i % 30 === 0) console.log(g.tick, g.hp.join('/'), 'x', px(g, 0), px(g, 1), 'st', g.st.join(' '), 'mv', g.mv.join(' ')); if (g.hp[0] <= 0 || g.hp[1] <= 0) break; }
}
if (cmd === 'data') {
  const o = [], rowsOf = (a, ind) => a.map((r) => ind + r.join(', ')).join(',\n');
  o.push('// EMBER BRAWL - the tables of the fight. GENERATED: node docs/planning/ember_brawl/brawl_model.cjs data > console/carts/ember_brawl/roster.ember');
  o.push('// Change the model and write this again, never by hand. What the numbers mean: docs/planning/design_EMBER_BRAWL.md, section 4.');
  o.push('const F_FLINT: i64 = 0;\nconst F_KETTLE: i64 = 1;\nconst F_WICK: i64 = 2;\nconst F_NIX: i64 = 3;\nconst F_GRATE: i64 = 4;');
  o.push('// how a blow has to be answered, and what a move does besides');
  o.push('const MID: i64 = 0;\nconst LOW: i64 = 1;\nconst OVER: i64 = 2;\nconst GRAB: i64 = 3;');
  o.push(['BLOW', 'SHOT', 'DASH', 'UP', 'SLIP', 'ROUNDABOUT', 'TANK'].map((n, i) => 'const K_' + n + ': i64 = ' + i + ';').join('\n'));
  o.push('// per fighter: health, forward, back, jump up, jump along (1/16 pixel a tick), gravity, half width, height, height crouched');
  o.push('const STAT: i64[' + STAT.length * 9 + '] = [\n' + rowsOf(STAT, '    ') + '\n];');
  o.push(['WIND', 'ACT', 'REC', 'DMG', 'STUN', 'GUARD', 'PUSH', 'X0', 'X1', 'Y0', 'Y1', 'HOW', 'FALL', 'KIND', 'AUX'].map((n, i) => 'const W_' + n + ': i64 = ' + i + ';').join('\n'));
  o.push('// per fighter nine moves: LIGHT, HEAVY, LOW LIGHT, SWEEP, AIR LIGHT, AIR HEAVY, THROW, SPECIAL 1 (forward and B), SPECIAL 2 (back and B)');
  o.push('const ROWS: i64[' + 5 * 9 * 15 + '] = [\n' + ROWS.map((m) => rowsOf(m, '    ')).join(',\n\n') + '\n];');
  o.push('fn row(f: i64, w: i64, k: i64) -> i64 { return ROWS[(f * 9 + w - 1) * 15 + k]; }');
  o.push('// by move 0 to 9: ticks of standing still when it lands; its rank (a blow that touched grows into one of higher rank)');
  o.push('const STOP: i64[10] = [' + STOP.join(', ') + '];\nconst RANK: i64[10] = [' + RANK.join(', ') + '];');
  o.push('const SCALE: i64[6] = [' + SCALE.join(', ') + '];     // worth of the 1st, 2nd ... blow of a chain, percent');
  o.push('// the opponent by level: delay see wrong punish pause chain guess extra. The WARM ladder is 0 to 4, the WILD one 3 to 7');
  o.push('const HEAD: i64[64] = [\n' + rowsOf(HEAD, '    ') + '\n];\nconst KNOWS: i64[8] = [' + KNOWS.join(', ') + '];');
  o.push('// what each likes: distance; near: light heavy sweep throw jump special1 special2; far: special1 special2 jump');
  o.push('const LIKES: i64[55] = [\n' + rowsOf(LIKES, '    ') + '\n];');
  o.push('// who waits on each step of the ladder, by the player\'s fighter\nconst LADDER: i64[20] = [\n' + rowsOf(LADDER, '    ') + '\n];');
  o.push('// the poses of a move while it winds up and while it lands (figures.ember)');
  o.push('const WIND_POSE: i64[10] = [0, 12, 14, 4, 17, 5, 5, 20, 21, 23];\nconst HIT_POSE: i64[10] = [0, 13, 15, 16, 18, 19, 19, 20, 22, 24];');
  console.log(o.join('\n\n'));
}
