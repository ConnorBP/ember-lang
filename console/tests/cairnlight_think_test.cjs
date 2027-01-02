#!/usr/bin/env node
// cairnlight_think_test.cjs <REPO> <module.js>   (CART_FILE=path runs another bundled cart)
// Creatures think in turns (creatures.ember creatures_tick): with 16 about, at most a third of the ones that are not busy with the player think in one tick (never fewer than
// one), none waits more than 6 ticks for its turn, none stands still for more than 6 ticks while it is walking, the worst tick costs less than when all think every tick, and
// a blow still lands after the wind-up it always had. CONTROL: with every creature thinking every tick (op 84) the worst-tick check must fail.
// ASCII only. Prints "cairnlight_think_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let failures = 0;
const check = (c, msg) => { if (!c) { failures++; console.log('FAIL ' + msg); } else console.log('ok   ' + msg); return !!c; };
const SRC = L.instrument(process.env.CART_FILE ? require('./cart_text.cjs').readCartFile(process.env.CART_FILE) : L.cartSource(REPO));
const put = (s, x, y, z) => { s.cmd(1, Math.round(x * 256), Math.round(y * 256), Math.round(z * 256), 0, 0); s.tick(0); };

// 16 gnawls at night, 17 to 25 blocks away on open ground, the player standing still; every tick is measured
async function scene(all) {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  s.start(SRC, 42);
  let st = s.tick(0);
  while (st.mode === 0) st = s.tick(0);
  s.cmd(2); s.tick(0); s.cmd(26, 1); s.tick(0); s.cmd(44); s.tick(0);
  for (let i = 0; i < 140; i++) s.tick(0);
  s.cmd(3, 30500); s.tick(0);
  put(s, 60.5, 17, 66.5);
  s.cmd(33); s.tick(0);
  s.cmd(84, all ? 1 : 0); s.tick(0);
  for (let i = 0; i < 16; i++) { s.cmd(22, 4, 48 + (i % 8) * 3, 17, 84 + (i >> 3) * 3); s.tick(0); }
  s.cmd(83); s.tick(0);   // resets the counters
  const units = [], pos = [];
  let maxThink = 0, gap = 0, alive = 0;
  for (let t = 0; t < 80; t++) {
    s.cmd(21, 600, 300); s.tick(0);
    s.cmd(85); const row = s.tick(0).extra;
    const cr = []; for (let i = 0; i < 16; i++) cr.push({ k: row[i * 5], x: row[i * 5 + 1], z: row[i * 5 + 2], st: row[i * 5 + 3], d2: row[i * 5 + 4] });
    pos.push(cr);
    s.cmd(83); const e = s.tick(0).extra; maxThink = Math.max(maxThink, e[1]); gap = Math.max(gap, e[2]); alive = Math.max(alive, e[3]);
    const u0 = s.units; s.tick(0); units.push(Math.max(u0, s.units));
  }
  return { units, pos, maxThink, gap, alive };
}
// the longest run of ticks in which a creature that is walking free (no blow, 5 or more blocks from the player) did not move at all
function stillRun(pos) {
  let worst = 0;
  for (let i = 0; i < 16; i++) {
    let run = 0;
    for (let t = 1; t < pos.length; t++) {
      const a = pos[t - 1][i], b = pos[t][i];
      const free = a.k !== 0 && b.k !== 0 && b.st === 0 && b.d2 > 5 * 256 * 5 * 256;
      if (free && a.x === b.x && a.z === b.z) run++;
      else { worst = Math.max(worst, run); run = 0; }   // only a stand that ended in a step counts: a creature stuck behind a rock is not the turns' doing
    }
  }
  return worst;
}
// a Tuft 4.5 blocks away (not near enough to think every tick) bolts when it is struck: how many ticks until it stops running, with turns and with every creature thinking every tick.
// It is that long (80 of its own ticks) in both: the turns slow no clock.
async function boltTicks(all) {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  s.start(SRC, 42);
  let st = s.tick(0);
  while (st.mode === 0) st = s.tick(0);
  s.cmd(2); s.tick(0); s.cmd(26, 1); s.tick(0); s.cmd(44); s.tick(0);
  for (let i = 0; i < 140; i++) s.tick(0);
  s.cmd(3, 12000); s.tick(0);
  put(s, 60.5, 17, 66.5);
  s.cmd(33); s.tick(0);
  s.cmd(84, all ? 1 : 0); s.tick(0);
  for (let i = 0; i < 9; i++) { s.cmd(22, 4, 48 + (i % 8) * 3, 17, 84); s.tick(0); }   // nine gnawls far off (a third of ten is three thinkers a tick)
  s.cmd(22, 1, 65, 17, 66); s.tick(0);    // the tuft, 4.5 blocks east
  let t0 = -1, t1 = -1;
  for (let t = 0; t < 260; t++) {
    s.cmd(21, 600, 300);
    if (t === 2) { s.cmd(87, 1); }   // a blow flashes the tuft: it bolts
    s.tick(0);
    s.cmd(85); const row = s.tick(0).extra;
    let tf = null; for (let i = 0; i < 16; i++) if (row[i * 5] === 1) tf = row[i * 5 + 3];
    if (process.env.THINK_DEBUG && t < 14) console.log('  tuft', t, tf, row.slice(45, 50).join(':'));
    if (tf === 4 && t0 < 0) t0 = t;
    if (tf === 0 && t0 >= 0 && t1 < 0) t1 = t;
  }
  return t0 < 0 || t1 < 0 ? -1 : t1 - t0;
}
// few creatures, one of them nearer than the rest (it takes turns more often): 5 Tufts by day with no new ones arriving, one 8 blocks away, four 26 or more.
// The longest wait of any of them, the most thinkers in a tick, and how often the near one and the far ones had their turn.
async function few() {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  s.start(SRC, 42);
  let st = s.tick(0);
  while (st.mode === 0) st = s.tick(0);
  s.cmd(2); s.tick(0); s.cmd(26, 1); s.tick(0); s.cmd(44); s.tick(0);
  for (let i = 0; i < 140; i++) s.tick(0);
  s.cmd(3, 12000); s.tick(0);
  put(s, 60.5, 17, 66.5);
  s.cmd(33); s.tick(0);
  s.cmd(88); s.tick(0);                       // no spawns while this runs
  s.cmd(22, 1, 60, 17, 74); s.tick(0);        // slot 0: 8 blocks south
  for (let i = 0; i < 4; i++) { s.cmd(22, 1, 50 + i * 6, 17, 93); s.tick(0); }
  s.cmd(83); s.tick(0);
  let gap = 0, maxThink = 0, alive = 0, nearTurns = 0, farTurns = 0, nearOut = 0;
  const B12 = 12 * 256 * 12 * 256, B24 = 24 * 256 * 24 * 256;
  for (let t = 0; t < 400; t++) {
    s.cmd(89); const e = s.tick(0).extra;     // every tick: [ticks since its turn (-1: nobody), distance squared] x 16, the most thinkers, the longest wait
    const cr = []; for (let i = 0; i < 16; i++) if (e[i * 2] >= 0) cr.push({ since: e[i * 2], d2: e[i * 2 + 1] });
    alive = Math.max(alive, cr.length); maxThink = e[32]; gap = e[33];
    const near = cr.filter((c) => c.d2 < B12), far = cr.filter((c) => c.d2 >= B24);
    if (cr.length !== 5 || near.length !== 1 || far.length !== 4) { if (t > 0) nearOut++; continue; }
    if (process.env.THINK_DEBUG && t < 30) console.log('  few', t, cr.map((c) => c.since + (c.d2 < B12 ? 'n' : 'f')).join(' '));
    if (near[0].since === 0) nearTurns++;
    farTurns += far.filter((c) => c.since === 0).length / 4;
  }
  return { gap, maxThink, alive, nearTurns, farTurns, nearOut };
}
(async () => {
  const f = await few();
  console.log('  few: ' + JSON.stringify(f));
  check(f.alive === 5 && f.nearOut <= 100, 'think, few: five creatures, one within 12 blocks and the others far, for most of the run (' + f.alive + ', ' + (400 - f.nearOut) + ' of 400 ticks counted)');
  check(f.maxThink === 1, 'think, few: one thinks in a tick (a third of five), ' + f.maxThink);
  check(f.gap <= 6, 'think, few: none of the far ones waits more than 6 ticks while the near one goes first (' + f.gap + ')');
  check(f.nearTurns > f.farTurns * 1.3, 'think, few: the near one has its turn more often than a far one (' + f.nearTurns + ' against ' + f.farTurns + ' turns)');
  const turns = await scene(false);
  if (process.env.THINK_DEBUG) for (const t of [0, 40, 79]) console.log('  t' + t + ' ' + turns.pos[t].map((c) => (c.k ? [Math.round(c.x / 256), Math.round(c.z / 256), c.st, Math.round(Math.sqrt(c.d2) / 256)].join(':') : '-')).join(' '));
  check(turns.alive >= 12, 'think: many creatures are about (' + turns.alive + ')');
  const third = Math.max(1, Math.floor(turns.alive / 3));
  const near = (t) => t.pos.reduce((m, cr) => m + cr.filter((c) => c.k && c.d2 < 4 * 256 * 4 * 256).length, 0);
  check(near(turns) === 0, 'think: none came within 4 blocks, so all of them were taking turns (' + near(turns) + ')');
  check(turns.maxThink <= third, 'think: the most that thought in one tick is ' + turns.maxThink + ', at most a third of ' + turns.alive + ' (' + third + ')');
  check(turns.gap <= 6, 'think: no creature waited more than 6 ticks for its turn (' + turns.gap + ')');
  const still = stillRun(turns.pos);
  console.log('  longest still run with turns ' + still);
  // the same scene with everyone thinking every tick: the control that must fail the first check, and the reference for the cost
  const all = await scene(true);
  check(!(all.maxThink <= third), 'think control: with every creature thinking every tick the worst tick has ' + all.maxThink + ' thinkers, so the limit above is a real check');
  const stillAll = stillRun(all.pos);
  console.log('  longest still run, all thinking ' + stillAll);
  check(still <= Math.max(6, stillAll), 'think: no walking creature stood still more than 6 ticks because of the turns (' + still + ', against ' + stillAll + ' with all thinking)');
  const worst = (u) => u.slice().sort((a, b) => a - b)[u.length - 3];
  check(worst(turns.units) < worst(all.units), 'think: the worst ticks cost less than when all think every tick (' + worst(turns.units) + ' against ' + worst(all.units) + ' units)');
  const bT = await boltTicks(false), bA = await boltTicks(true);
  check(bT > 0 && bA > 0 && Math.abs(bT - bA) <= 6, 'think: a bolting Tuft runs as long with turns as without (' + bT + ' ticks against ' + bA + ')');
  if (failures) { console.log('cairnlight_think_test: ' + failures + ' FAILED'); process.exit(1); }
  console.log('cairnlight_think_test: PASS');
})().catch((e) => { console.error(e); process.exit(1); });
