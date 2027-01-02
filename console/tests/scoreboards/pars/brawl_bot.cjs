'use strict';
// Ember Brawl for the par measurement (calibrate.cjs, pin.cjs): kinds of players on the ladder, and what a ladder of theirs is worth on the scoreboard.
// The fight is the reference model (docs/planning/ember_brawl/brawl_model.cjs: the cart's step and the rival's head equal it at every tick, ember_brawl_test);
// around it stands the game's own flow (game.ember: the walk in of 50 ticks, best of three, the bell, one draw played again, the points, a lost try that
// halves them). replay() plays a climb in the cart itself, button for button, and compares every fight.
const path = require('path');
const Hm = require('./human.cjs');
const model = require(path.join(__dirname, '..', '..', '..', '..', 'docs', 'planning', 'ember_brawl', 'brawl_model.cjs'));
const { STAT, ROWS, LADDER } = model;
const L = 1, R = 2, U = 4, D = 8, A = 16, B = 32, FREE_MOVE = L | R | D;
const ROUND = 3600, WALK_IN = 50, BELL = 130, MOVE = 2, LOW = 1, GRAB = 3, HOW = 11;

// The players. slow: ticks until something is seen; sees: percent of the blows answered; wrong: of these, answered wrongly; strikes: percent of the guards after
// which they strike back; chain: blows that grow; bold: percent of the ideas that are an attack; calm: percent of the waiting spent on guard
const PARAMS = {
  kinds: {
    anything: { what: 'presses anything: a new direction and new buttons every 3 to 16 ticks' },
    first: { what: 'the first evening', person: { slow: 24, sees: 40, wrong: 35, strikes: 25, chain: 0, bold: 60, calm: 25 } },
    reader: { what: 'reads the signs, strikes back more often than not', person: { slow: 20, sees: 65, wrong: 20, strikes: 60, chain: 1, bold: 45, calm: 50 } },
    good: { what: 'guards and strikes back', person: { slow: 16, sees: 90, wrong: 8, strikes: 95, chain: 2, bold: 25, calm: 85 } },
    master: { what: 'answers nearly everything, at once', person: { slow: 12, sees: 97, wrong: 3, strikes: 100, chain: 2, bold: 35, calm: 90 } },
    tapper: { what: 'the good player who taps the guard until the time runs out, as soon as he is ahead (for the fresh guards)', person: { slow: 16, sees: 90, wrong: 8, strikes: 95, chain: 2, bold: 25, calm: 85 }, tap: 10 },
  },
  seeds: 15, fighters: 4, again: ['first', 'reader', 'good'], tries: 20,
};

function player(kind, r) {
  const K = PARAMS.kinds[kind];
  if (!K.person) {
    let m = 0, hold = 0;
    return () => { if (hold-- <= 0) { hold = 3 + r() % 14; m = [0, L, R, L, R, R | U, L | U, D][r() % 8]; if (r() % 3) m |= [A, B, A | B][r() % 3]; } return m; };
  }
  const p = model.person(K.person);
  if (!K.tap) return p;
  return (g) => {
    const m = p(g);
    if (g.hp[0] * STAT[g.f[1]][0] <= g.hp[1] * STAT[g.f[0]][0]) return m;            // not ahead: he fights
    const back = g.x[1] > g.x[0] ? L : R, blow = g.st[1] === MOVE ? ROWS[g.f[1]][g.mv[1] - 1] : null;
    if (blow && blow[HOW] === GRAB && g.t[1] > 10) return U | back;
    const low = (blow && blow[HOW] === LOW) || (g.sOn[1] && ROWS[g.f[1]][g.smv[1] - 1][HOW] === LOW) ? D : 0;
    return (g.tick % K.tap === 0 ? 0 : back) | low;
  };
}

// one fight of the ladder; masks: what the player pressed in every tick of it (for the replay), the 70 ticks of YOU WIN not included
function fight(f, step, heat, seed, bot) {
  const g = model.fight(f, LADDER[f][step], step + heat * 3, seed), rw = [0, 0], full = STAT[f][0], masks = [];
  let drawn = 0, health = 0, secs = 0, flawless = 0, rounds = 0, struck = 0;
  const tick = (m, m1) => { model.step(g, m, m1); model.note(g); g.ev.length = 0; };
  while (rw[0] < 2 && rw[1] < 2) {
    model.start(g); g.bot = null; rounds++;
    for (let i = 0; i < WALK_IN; i++) { const m = bot(g) & FREE_MOVE; masks.push(m); tick(m, 0); }
    g.clock = ROUND;
    do { const m = bot(g); masks.push(m); tick(m, model.head(g, 1, g.lv)); struck++; } while (g.hp[0] > 0 && g.hp[1] > 0 && g.clock > 0);
    const mine = g.hp[0] * STAT[g.f[1]][0], his = g.hp[1] * full, hp = g.hp[0], ko = g.hp[0] <= 0 || g.hp[1] <= 0, took = g.took.slice();
    g.sOn = [0, 0]; g.safe = [250, 250];
    for (let i = 1; i <= BELL; i++) { masks.push(0); if (!(ko && (i < 14 || (i < 54 && i % 2)))) tick(0, 0); }
    g.took = took;                                                          // (the clock runs on until the next round: the card counts the seconds then)
    let res = Math.sign(mine - his);
    if (res === 0) { if (!drawn) { drawn = 1; continue; } res = -1; }
    if (res > 0) { rw[0]++; health += hp; secs += Math.trunc(g.clock / 60); if (hp >= full) flawless++; } else rw[1]++;
  }
  const n = g.best, points = health * 5 + secs * 5 + (n > 1 ? (n - 1) * (n - 1) * 50 : 0) + g.fresh * 50 + flawless * 500;
  return { won: rw[0] === 2, points, fresh: g.fresh, chain: n, flawless, rounds, struck, ticks: masks.length + 70, took: g.took, masks };
}

const FIGHT = 100000, TOP = 99999;
// what the board counts of a won fight (board.ember, eb_win): the points of the card, with at most freshMax fresh guards
function counted(x, freshMax) { return x.points - Math.max(0, x.fresh - freshMax) * 50; }

// a ladder. o: { f, heat, kind, seed, tries: how many lost fights are tried once more, freshMax }. seedOf(i): the seed of the i-th fight (the replay gives the cart's own)
function climb(o, seedOf, onFight) {
  const r = Hm.rng(Hm.seedOf('ember_brawl', o.kind, o.heat * 4 + o.f, o.seed)), bot = player(o.kind, r);
  let step = 0, score = 0, pts = 0, value = 0, lost = 0, ticks = 0, n = 0;
  const fights = [];
  while (step < 5) {
    const x = fight(o.f, step, o.heat, seedOf ? seedOf(n) : 1 + r() % 100000, bot);
    n++; ticks += x.ticks; x.step = step; fights.push(x);
    if (x.won) {
      score = Math.min(TOP, score + x.points); pts = Math.min(TOP, pts + counted(x, o.freshMax));
      step++; value = step * FIGHT + pts;
    } else lost++;
    if (onFight) onFight(x, { step, score, value });
    if (!x.won) { if (lost > o.tries) break; score = Math.trunc(score / 2); pts = Math.trunc(pts / 2); }
    delete x.masks;
  }
  return { step, score, value, lost, ticks, fights };
}

// the same climb in the cart, by buttons: S is a session of ember_brawl_bots/lib.cjs that has just been started. Returns what differed (empty: nothing)
function replay(S, o) {
  const M_TITLE = 0, M_PICK = 1, M_NEXT = 2, M_FIGHT = 3, M_POINTS = 4, M_WHY = 5;
  const bad = [];
  let c = S.st(0), t = 0, since = 0;                                            // since: fights lost after the last one won
  const go = (want, mask) => { for (let i = 0; i < 2000 && c.mode !== want; i++) c = S.st(typeof mask === 'function' ? mask(c, t++) : (t++ % 12 === 0 ? mask : 0)); if (c.mode !== want) throw new Error('the cart did not reach screen ' + want + ' (' + c.mode + ')'); };
  go(M_PICK, (s, i) => (s.ask === 0 ? (i % 12 === 3 ? (s.asel === 1 ? A : D) : 0) : (i % 12 === 0 ? A : 0)));
  for (let i = 0; i < 40 && c.me !== o.f; i++) c = S.st(i % 2 ? 0 : R);
  go(M_NEXT, A);
  const seedOf = () => { if (c.mode === M_WHY) { c = S.st(0); c = S.st(A); } else go(M_FIGHT, A); return (c.r - 1) / 7919; };
  const end = climb(o, seedOf, (x, at) => {
    for (const m of x.masks) c = S.st(m);
    for (let i = 0; i < 80 && c.mode === M_FIGHT; i++) c = S.st(0);
    const sl = S.slots(), say = (k, got, want) => { if (got !== want) bad.push('fight ' + (x.step + 1) + ' ' + k + ': cart ' + got + ', model ' + want); };
    say('ends on', c.mode, x.won ? M_POINTS : M_WHY);
    say('score', c.score, at.score);
    if (at.step < 5) say('value', sl[7] & 0xFFFFF, at.value);
    since = x.won ? 0 : since + 1;
    if (at.step < 5) say('tries lost since', sl[7] >> 20, since);
  });
  return { bad, end, c, M_TITLE };
}

module.exports = { PARAMS, FIGHT, TOP, player, fight, counted, climb, replay, model };
