#!/usr/bin/env node
// cairnlight_test.cjs <REPO> <module.js> [--hashes] [--random N]
// CAIRNLIGHT (console/carts/cairnlight.ember), the first playable slice of the block game, played through the real module with real
// button masks and stick axes. A small driver is appended to the cart source in memory (console/tests/cairnlight_lib.cjs): it can put the
// player somewhere, hand over blocks and report the state, and it checks the body on its OWN code (never the cart's collision functions).
//
// What is proven:
//   island   the world builds inside the unit budget, the same world every time; the spawn is dry and free; a walkable way exists from the
//            spawn to the cave on land alone, and another across the lake (swimming), the swim way is much shorter; all three emberstone
//            veins can be reached; on both ways no stretch of 14 blocks is without one of the authored places
//   play     walk, mine (a block leaves the world and reaches the satchel), place (a block enters the world and leaves the satchel), the
//            goal line is never empty, the marker points at the goal from 100 random places, a bot finishes the whole goal with real
//            input (to the cairn, eight loam, a pillar up to the bowl, the cave by the walk-round way, a vein, back across the lake, a second
//            pillar, the emberstone in the bowl) and every step ticks off, the bowl turns into cairnfire
//   safety   a long run of random input (all 14 buttons and both sticks): the body is never in a solid cell or outside the world, blocks are
//            conserved (made + found = carried + used + stored + bundled + lying), nothing traps; the world's edge holds
//   budget   units a tick over the bot run, with and without the view
// Then CONTROLS: the cart source is broken in memory in a known way and the named check must fail (so the checks can fail).
// ASCII only. Prints "cairnlight_test: PASS". --hashes: only the quick part and the hash lines the gate compares across modules.
'use strict';
const fs = require('fs');
const path = require('path');
const L = require('./cairnlight_lib.cjs');

const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const HASHES = process.argv.includes('--hashes');
const ri = process.argv.indexOf('--random');
const IS_JS = /_js\.js$/.test(MODULE);
const RANDOM_TICKS = ri > 0 ? +process.argv[ri + 1] : (IS_JS ? 3000 : 30000);
const t0 = Date.now();
let failures = 0;
let muted = false;   // while a control runs, its checks may fail without counting
const check = (c, msg) => { if (!c && !muted) { failures++; console.log('FAIL ' + msg); } return !!c; };
const section = (name) => console.log('-- ' + name + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const CART = L.cartSource(REPO);

function mutate(src, from, to) {
  const n = src.split(from).length - 1;
  if (n !== 1) throw new Error('control: "' + from.slice(0, 50) + '" occurs ' + n + ' times, need exactly 1');
  return src.replace(from, to);
}

let M = null;
const fnv = (a) => { let h = 2166136261 >>> 0; for (let i = 0; i < a.length; i++) { h ^= a[i]; h = Math.imul(h, 16777619) >>> 0; } return h >>> 0; };

// a fresh run of a cart source: the world built and the title showing; returns the session and the last state
function boot(src, store) {
  const s = new L.Sess(M);
  s.start(L.instrument(src), undefined, store);
  let st = s.tick(0), n = 0, worst = 0;
  while (st.mode === 0) { st = s.tick(0); worst = Math.max(worst, s.units); if (++n > 200) throw new Error('the island never finished'); }
  s.buildTicks = n; s.buildWorst = worst;
  return { s, st };
}
const startPlay = (s) => { s.cmd(2); return s.tick(0); };
const put = (s, x, y, z, yawDeg, pitchDeg) => {
  s.cmd(1, Math.round(x * 256), Math.round(y * 256), Math.round(z * 256), (Math.round(yawDeg / 360 * 65536) & 65535), Math.round(pitchDeg / 88 * 1000) * 16);
  return s.tick(0);
};
const settle = (s, n) => { let st; for (let i = 0; i < (n || 10); i++) st = s.tick(0); return st; };
const BTN = { A: 4, B: 5, START: 6, SELECT: 7, X: 8, Y: 9, L1: 10, R1: 11, L2: 12, R2: 13 };
const bit = (b) => 1 << b;

// ---------------------------------------------------------------------------------------------------------------- island
function readWorld(s) {
  // per column: stand masks (lo: y 0..23, hi: y 24..47) and water masks
  const S = new Int32Array(128 * 128 * 2), W = new Int32Array(128 * 128 * 2);
  for (let z = 0; z < 128; z++) {
    s.cmd(12, z);
    const st = s.tick(0);
    const e = st.extra;
    if (e.length !== 512) throw new Error('row dump has ' + e.length + ' numbers');
    for (let x = 0; x < 128; x++) {
      const k = (z * 128 + x) * 2;
      S[k] = e[x * 4]; S[k + 1] = e[x * 4 + 1]; W[k] = e[x * 4 + 2]; W[k + 1] = e[x * 4 + 3];
    }
  }
  const has = (a, x, y, z) => { if (x < 0 || x > 127 || z < 0 || z > 127 || y < 1 || y > 45) return false; const k = (z * 128 + x) * 2 + (y < 24 ? 0 : 1); return ((a[k] >> (y % 24)) & 1) === 1; };
  return { stand: (x, y, z) => has(S, x, y, z), water: (x, y, z) => has(W, x, y, z) };
}
// breadth-first search over standing places; moves are four-way, up one block (a step) or down up to three; swim allows nodes in water
function bfs(w, start, goal, swim) {
  const key = (x, y, z) => (z * 128 + x) * 64 + y;
  const prev = new Map();
  prev.set(key(...start), null);
  let q = [start];
  for (let qi = 0; qi < q.length; qi++) {
    const [x, y, z] = q[qi];
    if (goal(x, y, z)) { const path = []; let k = key(x, y, z); let cur = [x, y, z]; while (cur) { path.push(cur); cur = prev.get(key(...cur)); } return path.reverse(); }
    for (const [dx, dz] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) {
      for (let dy = 1; dy >= -3; dy--) {
        const nx = x + dx, ny = y + dy, nz = z + dz;
        if (!w.stand(nx, ny, nz)) continue;
        if (!swim && w.water(nx, ny, nz)) continue;
        if (prev.has(key(nx, ny, nz))) continue;
        prev.set(key(nx, ny, nz), [x, y, z]);
        q.push([nx, ny, nz]);
        break;
      }
    }
  }
  return null;
}
const PLACES = [[60, 78], [70, 72], [73, 82], [86, 84], [97, 83], [109, 84], [76, 62], [89, 59], [93, 70]];
const dist = (ax, az, bx, bz) => Math.hypot(ax - bx, az - bz);
function maxGap(path) {
  let worst = 0;
  for (const [x, , z] of path) { let best = 1e9; for (const [px, pz] of PLACES) best = Math.min(best, dist(x + 0.5, z + 0.5, px, pz)); worst = Math.max(worst, best); }
  return worst;
}
let ROUTES = null;   // { world, out, back } computed once on the real cart

function islandSection() {
  section('island');
  const { s } = boot(CART);
  check(s.buildWorst < 1000000, 'island: a build tick used ' + s.buildWorst + ' units (limit 1,000,000)');
  check(s.buildWorst < 700000, 'island: a build tick used ' + s.buildWorst + ' units, over the 700,000 margin');
  check(s.buildTicks >= 30 && s.buildTicks <= 60, 'island: built in ' + s.buildTicks + ' ticks');
  const h1 = s.worldHash();
  check(h1 !== 0, 'island: the world hash is not 0');
  const { s: s2 } = boot(CART);
  check(s2.worldHash() === h1, 'island: the same world every time');
  console.log('ok world hash ' + h1.toString(16) + ' (built in ' + s.buildTicks + ' ticks, worst tick ' + s.buildWorst + ' units)');
  const w = readWorld(s);
  const spawn = [60, 17, 68];
  check(w.stand(60, 17, 68) && !w.water(60, 17, 68), 'island: the spawn is dry ground');
  const isMouth = (x, y, z) => y === 17 && Math.abs(x - 97) <= 1 && Math.abs(z - 83) <= 1;
  const walk = bfs(w, spawn, isMouth, false);
  const swim = bfs(w, spawn, isMouth, true);
  check(!!walk, 'island: a way from the spawn to the cave mouth on land');
  check(!!swim, 'island: a way from the spawn to the cave mouth by swimming');
  if (walk && swim) {
    if (process.env.CL_DEBUG) console.log('walk', walk.filter((_, i) => i % 3 === 0).map((p) => p.join(',')).join(' '), '\nswim', swim.filter((_, i) => i % 3 === 0).map((p) => p.join(',')).join(' '));
    console.log('ok ways to the cave: ' + walk.length + ' blocks round the lake, ' + swim.length + ' across it');
    check(swim.length * 1.2 <= walk.length, 'island: crossing the lake is a real shortcut (' + swim.length + ' against ' + walk.length + ')');
    check(maxGap(walk) <= 14.01, 'island: on the walk-round way a place is always within 14 blocks (worst ' + maxGap(walk).toFixed(1) + ')');
    check(maxGap(swim) <= 14.01, 'island: on the swim way a place is always within 14 blocks (worst ' + maxGap(swim).toFixed(1) + ')');
    const wet = swim.filter((p) => w.water(...p)).length;
    check(wet >= 8 && wet <= 22, 'island: the swim way is ' + wet + ' blocks of water, between 8 and 22 (a bridge of that many blocks stays possible)');
  }
  for (const [name, vx, vz] of [['near', 103, 81], ['middle', 107, 79], ['deep', 114, 84]]) {
    const p = bfs(w, spawn, (x, y, z) => y >= 16 && y <= 18 && dist(x + 0.5, z + 0.5, vx + 0.5, vz + 0.5) <= 2.1, true);
    check(!!p, 'island: the ' + name + ' vein can be reached');
  }
  const first = bfs(w, spawn, (x, y, z) => x === 60 && z === 75 && y === 17, false);
  check(!!first, 'island: a way from the spawn to the foot of the cairn');
  const cairnToCave = bfs(w, [60, 17, 75], isMouth, false);
  const caveToCairn = bfs(w, [103, 17, 83], (x, y, z) => x === 61 && z === 75 && y === 17, true);
  check(!!cairnToCave && !!caveToCairn, 'island: the bot can go from the cairn to the cave and back');
  ROUTES = { first, out: cairnToCave && cairnToCave.concat([[103, 17, 83]]), back: caveToCairn };
  return { w };
}


// ---------------------------------------------------------------------------------------------------------------- feel
// the body has weight and momentum: full speed in about 6 ticks and a stop in 5, a run, a jump of 1.27 blocks, a jump allowed just after
// leaving an edge (and not long after), a landing that is remembered
function feelCheck(src) {
  const { s } = boot(src);
  startPlay(s);
  put(s, 62.5, 17, 70.5, 0, 0);
  settle(s, 10);
  const speeds = [];
  let st = s.tick(0, 0, -127, 0, 0), z0 = st.pz;
  for (let i = 0; i < 14; i++) { s.cmd(9, 0, 0); st = s.tick(0, 0, -127, 0, 0); speeds.push(st.pz - z0); z0 = st.pz; }
  const full = speeds[speeds.length - 1];
  const t1 = speeds.findIndex((v) => v >= full - 1) + 1;
  const accel = full >= 17 && full <= 19 && speeds[0] < full / 2 && t1 >= 5 && t1 <= 8;
  const stops = [];
  for (let i = 0; i < 9; i++) { st = s.tick(0, 0, 0, 0, 0); stops.push(st.pz - z0); z0 = st.pz; }
  const stopT = stops.findIndex((v) => v === 0) + 1;
  const stop = stops[0] > 0 && stopT >= 4 && stopT <= 7;
  // a sprint (a click of the left stick) is faster; the plain run on X is gone
  put(s, 62.5, 17, 70.5, 0, 0); settle(s, 10);
  z0 = s.tick(0).pz;
  s.cmd(9, 0, 0); st = s.tick(bit(18), 0, -127, 0, 0);
  for (let i = 0; i < 14; i++) { s.cmd(9, 0, 0); st = s.tick(0, 0, -127, 0, 0); }
  const a1 = st.pz; st = s.tick(0, 0, -127, 0, 0);
  const run = st.sprint === 2 && st.pz - a1 >= 27 && st.pz - a1 <= 31;
  // a jump: 1.27 blocks
  put(s, 62.5, 17, 70.5, 0, 0); settle(s, 10);
  const y0 = s.tick(0).py;
  let top = y0;
  st = s.tick(bit(BTN.A), 0, 0, 0, 0);
  for (let i = 0; i < 60; i++) { st = s.tick(0, 0, 0, 0, 0); top = Math.max(top, st.py); }
  const jump = top - y0 >= 316 && top - y0 <= 334 && st.ground === 1 && st.py === y0;
  // a long fall is remembered (the console reports the height fallen)
  s.cmd(19); s.tick(0);
  put(s, 62.5, 22, 70.5, 0, 0);
  for (let i = 0; i < 60; i++) st = s.tick(0);
  const fall = st.fall >= 16 && st.ground === 1;
  return { accel, stop, run, jump, fall, speeds, stops, t1, stopT, full };
}
// the ledge: a stone block to stand on, walked off the end; a jump 3 ticks later works, one 12 ticks later does not
function coyoteCheck(src) {
  const out = {};
  for (const late of [3, 12]) {
    const { s } = boot(src);
    startPlay(s);
    for (let y = 17; y <= 20; y++) { s.cmd(16, 62, y, 70, 8); s.tick(0); s.cmd(16, 62, y, 69, 8); s.tick(0); }   // a tower: the fall is long
    put(s, 62.5, 21, 69.2, 0, 0);
    settle(s, 8);
    let st = s.tick(0), n = -1, jumped = false;
    for (let i = 0; i < 80 && n < 40; i++) {
      s.cmd(9, 0, 0);
      const holdA = n === late;
      const before = st;
      st = s.tick(holdA ? bit(BTN.A) : 0, 0, -127, 0, 0);
      if (n >= 0) n++;
      else if (st.ground === 0 && before.ground === 1) n = 0;
      if (n > late && st.vy > 0) jumped = true;
    }
    out[late] = jumped;
  }
  return out[3] === true && out[12] === false;
}

// sprint: one click starts it and it goes on with the stick held forward; letting go, stopping, water or a second click end it; a sprinting
// jump is higher; the right stick's click levels the view; on a D-pad alone a double tap of UP starts it and a single tap does not
function sprintCheck(src) {
  const out = {};
  const { s } = boot(src);
  startPlay(s);
  put(s, 62.5, 17, 66.5, 0, 0); settle(s, 10);
  let st;
  // click while pushing forward: sprinting, and it stays on with no further click
  s.cmd(9, 0, 0); st = s.tick(bit(18), 0, -127, 0, 0);
  out.starts = st.sprint === 2;
  for (let i = 0; i < 20; i++) { s.cmd(9, 0, 0); st = s.tick(0, 0, -127, 0, 0); }
  out.stays = st.sprint === 2;
  // let go: it ends
  for (let i = 0; i < 4; i++) st = s.tick(0, 0, 0, 0, 0);
  out.letGo = st.sprint === 0;
  // a second click ends it
  put(s, 62.5, 17, 66.5, 0, 0); settle(s, 6);
  s.cmd(9, 0, 0); st = s.tick(bit(18), 0, -127, 0, 0);
  s.cmd(9, 0, 0); st = s.tick(0, 0, -127, 0, 0);
  st = s.tick(bit(18), 0, -127, 0, 0);
  out.secondClick = st.sprint === 0;
  // a click while standing waits for the stick (armed), then sprints
  put(s, 62.5, 17, 66.5, 0, 0); settle(s, 6);
  st = s.tick(bit(18), 0, 0, 0, 0);
  const armed = st.sprint === 1;
  s.cmd(9, 0, 0); st = s.tick(0, 0, -127, 0, 0);
  out.armed = armed && st.sprint === 2;
  // stopping against a wall ends it
  put(s, 62.5, 17, 66.5, 0, 0); settle(s, 6);
  s.cmd(16, 62, 17, 70, 8); s.tick(0); s.cmd(16, 62, 18, 70, 8); s.tick(0); s.cmd(16, 62, 19, 70, 8); s.tick(0);
  s.cmd(16, 61, 17, 70, 8); s.tick(0); s.cmd(16, 61, 18, 70, 8); s.tick(0); s.cmd(16, 61, 19, 70, 8); s.tick(0);
  s.cmd(16, 63, 17, 70, 8); s.tick(0); s.cmd(16, 63, 18, 70, 8); s.tick(0); s.cmd(16, 63, 19, 70, 8); s.tick(0);
  s.cmd(9, 0, 0); st = s.tick(bit(18), 0, -127, 0, 0);
  for (let i = 0; i < 60; i++) { s.cmd(9, 0, 0); st = s.tick(0, 0, -127, 0, 0); }
  out.wall = st.sprint === 0;
  // a sprinting jump is higher than a walking one
  const jumpTop = (sprinting) => {
    put(s, 62.5, 17, 60.5, 0, 0); settle(s, 8);
    if (sprinting) { s.cmd(9, 0, 0); s.tick(bit(18), 0, -127, 0, 0); for (let i = 0; i < 8; i++) { s.cmd(9, 0, 0); s.tick(0, 0, -127, 0, 0); } }
    const y0 = s.tick(0, 0, sprinting ? -127 : 0, 0, 0).py;
    let top = y0;
    st = s.tick(bit(BTN.A), 0, sprinting ? -127 : 0, 0, 0);
    for (let i = 0; i < 40; i++) { st = s.tick(0, 0, sprinting ? -127 : 0, 0, 0); top = Math.max(top, st.py); }
    return top - y0;
  };
  const jw = jumpTop(false), jsp = jumpTop(true);
  out.jump = jsp > jw + 15;
  // the right stick's click levels the view
  s.cmd(9, 0, 700 * 16); s.tick(0);
  st = s.tick(bit(19), 0, 0, 0, 0);
  out.level = st.pitch16 === 0;
  // a D-pad alone: a double tap of UP sprints, a single tap does not
  {
    const b = boot(src);
    startPlay(b.s);
    put(b.s, 62.5, 17, 60.5, 0, 0); settle(b.s, 8);
    let q = b.s.tick(bit(2), 0, 0, 0, 0);
    for (let i = 0; i < 3; i++) q = b.s.tick(0, 0, 0, 0, 0);
    const single = q.sprint === 0;
    q = b.s.tick(bit(2), 0, 0, 0, 0);
    const dbl = q.sprint === 2;
    for (let i = 0; i < 40; i++) q = b.s.tick(bit(2), 0, 0, 0, 0);
    out.dpad = single && dbl && q.sprint === 2;
  }
  return out;
}
// sand falls: one set in the air drops to the ground; taking the block from under another sets it falling too
function sandCheck(src) {
  const { s } = boot(src);
  startPlay(s);
  put(s, 50.5, 17, 50.5, 0, 0);
  s.cmd(16, 65, 21, 65, 4); s.tick(0);
  s.cmd(18, 65, 21, 65); s.tick(0);
  for (let i = 0; i < 80; i++) s.tick(0);
  s.cmd(14, 65, 17, 65, 4); let a = s.tick(0).extra[0];
  s.cmd(14, 65, 21, 65, 4); let b = s.tick(0).extra[0];
  const dropped = a === 4 && b === 0;
  // a column of two on a stone, the stone taken away
  s.cmd(16, 70, 17, 65, 8); s.tick(0);
  s.cmd(16, 70, 18, 65, 4); s.tick(0);
  s.cmd(16, 70, 17, 65, 0); s.tick(0);
  s.cmd(18, 70, 18, 65); s.tick(0);
  for (let i = 0; i < 80; i++) s.tick(0);
  s.cmd(14, 70, 17, 65, 4); a = s.tick(0).extra[0];
  s.cmd(14, 70, 18, 65, 4); b = s.tick(0).extra[0];
  const chain = a === 4 && b === 0;
  s.cmd(14, 70, 16, 65, 4); const under = s.tick(0).extra[0];
  return dropped && chain && under > 0;
}

// ---------------------------------------------------------------------------------------------------------------- saves
// the host's side is the BlobStore of the lib (two copies a slot, the older overwritten, a kill tears a write). A world is saved, the
// process "killed", and the next run must start from a whole save: the last one finished, or the one before it. Never from nothing,
// never from a half.
function playTo(s, n) { let st; for (let i = 0; i < n; i++) st = s.tick(0); return st; }
function saveCheck(src, rounds) {
  const res = { roundTrip: false, kills: 0, bad: 0, damaged: false, stateAfterLoad: false };
  const store = new L.BlobStore();
  // 1. a round trip: change the world, save, a new run finds it, the state is the same
  {
    const { s } = boot(src, store);
    let st = startPlay(s);
    put(s, 61.5, 17, 66.5, 90, 10);
    s.cmd(4, 2, 2, 17); s.tick(0);
    s.cmd(16, 64, 17, 64, 8); s.tick(0);
    s.cmd(16, 64, 18, 64, 4); s.tick(0);
    const h = s.worldHash();
    s.cmd(17); st = s.tick(0);
    check(st.svstate === 1, 'save: a save began (SAVING)');
    st = playTo(s, 4);
    check(st.svstate === 2 && st.svok === 1, 'save: the host\'s answer makes it SAVED');
    const want = { px: st.px, py: st.py, pz: st.pz, yaw16: st.yaw16, inv: st.inv, done: st.done };
    s.kill(false);
    const b = boot(src, store);
    check(b.st.havesave === 1 || b.s.tick(0).havesave === 1, 'save: the next run finds the save');
    const st2 = startPlay(b.s);
    res.roundTrip = b.s.worldHash() === h;
    res.stateAfterLoad = st2.px === want.px && st2.py === want.py && st2.pz === want.pz && st2.yaw16 === want.yaw16 && st2.inv === want.inv;
    check(res.roundTrip, 'save: the world after a kill and a new run is the world that was saved');
    check(res.stateAfterLoad, 'save: the player and the satchel are as they were');
    // a save of a loaded world saves again (the changes made before are not lost)
    b.s.cmd(16, 66, 17, 64, 8); b.s.tick(0);
    const h2 = b.s.worldHash();
    b.s.cmd(17); b.s.tick(0); playTo(b.s, 4);
    b.s.kill(false);
    const c = boot(src, store);
    startPlay(c.s);
    check(c.s.worldHash() === h2, 'save: a world that was loaded and changed saves again');
  }
  // 2. kills: a run of changes, saves and kills at random moments (a write still in flight is torn)
  {
    let seed = 99;
    const rnd = (n) => { seed = (Math.imul(seed, 1103515245) + 12345) >>> 0; return (seed >>> 8) % n; };
    let cur = boot(src, store).s;
    startPlay(cur);
    let lastGood = cur.worldHash();       // the world the last finished save holds
    for (let r = 0; r < rounds; r++) {
      cur.delay = 1 + rnd(4);              // how many ticks the host takes to write
      const x = 40 + rnd(40), z = 40 + rnd(40);
      cur.cmd(16, x, 17, z, 1 + rnd(11)); cur.tick(0);
      const h = cur.worldHash();
      cur.cmd(17); cur.tick(0);
      for (let i = 0, w = rnd(6); i < w; i++) cur.tick(0);
      const inflight = cur.queue.length > 0;
      // a save that finished (or was still being written when the process died, which tears it) decides what the next run sees
      cur.kill(true);
      const expect = inflight ? lastGood : h;
      cur = boot(src, store).s;
      const st = startPlay(cur);
      res.kills++;
      if (st.mode !== 2 || cur.worldHash() !== expect) { res.bad++; console.log('  kill round ' + r + ': expected ' + expect.toString(16) + ' got ' + cur.worldHash().toString(16) + ' (in flight ' + inflight + ')'); }
      lastGood = cur.worldHash();
    }
  }
  // 3. both copies bad: a new world, and the cart says it cannot save (the host will not write over it)
  {
    const dmg = new L.BlobStore();
    dmg.damaged[0] = true;
    const b = boot(src, dmg);
    let st = startPlay(b.s);
    b.s.cmd(17); st = b.s.tick(0);
    st = playTo(b.s, 4);
    res.damaged = st.havesave === 0 && st.svstate === 3;
    check(res.damaged, 'save: a damaged save is not read, not written over, and the corner says NOT SAVED (state ' + st.svstate + ')');
  }
  return res;
}

// ---------------------------------------------------------------------------------------------------------------- bot
// walks a list of cells with real input: the heading is set by the driver, the walking by the left stick, A is held in water
function follow(s, path, opts) {
  opts = opts || {};
  const wp = path.map(([x, , z]) => [x + 0.5, z + 0.5]);
  let st = s.tick(0), i = 0, stuck = 0, last = [st.px, st.pz], ticks = 0, jump = 0;
  while (i < wp.length) {
    const px = st.px / 256, pz = st.pz / 256;
    while (i < wp.length && dist(px, pz, wp[i][0], wp[i][1]) < (opts.tol || 0.55)) i++;
    if (i >= wp.length) break;
    // skip ahead when a later cell is already close (cut corners that are free)
    const yaw = Math.atan2(wp[i][0] - px, wp[i][1] - pz) * 65536 / (2 * Math.PI);
    s.cmd(9, (Math.round(yaw) & 65535), 0);
    const wet = st.wet > 0;
    const mask = (wet || jump > 0) ? bit(BTN.A) : 0;
    if (jump > 0) jump--;
    st = s.tick(mask, 0, -127, 0, 0);
    ticks++;
    if (Math.abs(st.px - last[0]) + Math.abs(st.pz - last[1]) < 40) stuck++; else { stuck = 0; last = [st.px, st.pz]; }
    if (stuck > 25 && stuck % 25 === 0) jump = 14;       // a jump gets over what the auto-step does not
    if (stuck > 400) { check(false, 'bot: stuck at ' + (px).toFixed(1) + ',' + (pz).toFixed(1) + ' going to cell ' + path[i]); return { st, ticks, ok: false }; }
    if (ticks > 6000) { check(false, 'bot: path too long'); return { st, ticks, ok: false }; }
  }
  return { st, ticks, ok: true };
}
const aimAt = (s, ax, ay, az, tx, ty, tz) => {
  const dx = tx - ax, dy = ty - ay, dz = tz - az;
  const yaw = Math.atan2(dx, dz) * 65536 / (2 * Math.PI);
  const pitch = Math.atan2(dy, Math.hypot(dx, dz)) / (Math.PI / 2) * 1000;
  s.cmd(9, Math.round(yaw) & 65535, Math.round(pitch) * 16);
};
// hold buttons until cond(state) or a tick limit; returns the final state and the ticks used
function holdUntil(s, mask, cond, limit, aim) {
  let st = s.tick(0), n = 0;
  while (!cond(st) && n < limit) { if (aim) aim(st); st = s.tick(mask, 0, 0, 0, 0); n++; }
  return { st, n };
}

// the whole goal, with real input. Returns { ok, ticks, units[] }
function goalRun(src, routes, log) {
  const { s } = boot(src);
  let st = startPlay(s);
  const units = [];
  const tickUnits = () => units.push(s.units);
  const origTick = s.tick.bind(s);
  s.tick = (...a) => { const r = origTick(...a); tickUnits(); return r; };
  const steps = [];
  const stepIs = (n) => st.step === n;
  // 1: walk to the cairn
  let r = follow(s, routes.first);
  st = r.st;
  settle(s, 2);
  st = s.tick(0);
  check((st.done & 1) === 1, 'goal 1: reaching the cairn ticks off (done=' + st.done + ')');
  check(st.step === 1, 'goal 1: the line moves on to taking loam (step ' + st.step + ')');
  // 2: dig loam: stand on the plain west of the path, look down and ahead, and turn a little when the reachable ground has been dug
  st = put(s, 56.5, 17, 71.5, 270, -42);
  settle(s, 5);
  let yawD = 270, nDig = 0;
  while (st.loam < 16 && nDig < 40) {
    const res0 = holdUntil(s, bit(BTN.R2), (q) => q.loam >= 16, 220, () => s.cmd(9, Math.round(yawD / 360 * 65536) & 65535, Math.round(-42 / 88 * 1000) * 16));
    st = res0.st;
    yawD = (yawD + 35) % 360;
    nDig++;
  }
  check(st.loam >= 16, 'goal 2: sixteen loam taken (got ' + st.loam + ')');
  settle(s, 40);
  st = s.tick(0);
  check((st.done & 2) === 2, 'goal 2: taking eight loam ticks off');
  check(st.made + st.found === st.inv + st.used + st.crated + st.bundled + st.flying, 'things: made ' + st.made + ' + found ' + st.found + ' = carried ' + st.inv + ' + used ' + st.used + ' + stored ' + st.crated + ' + bundled ' + st.bundled + ' + lying ' + st.flying);
  // 3: a pillar up beside the bowl: stand at (60, 76), look down, jump and place under the feet
  const pillar = (cx0, cz0) => {
    st = put(s, cx0 + 0.5, 17, cz0 + 0.5, 0, -88);
    settle(s, 4);
    const down = () => s.cmd(9, 0, -15900);
    const gotUp = holdUntil(s, bit(BTN.A) | bit(BTN.L2), (q) => q.py >= 22 * 256, 900, down);
    st = gotUp.st;
    return gotUp.n;
  };
  // walk there first: the cell in front of the tower, from where the dig left the player
  r = follow(s, [[62, 17, 73], [61, 17, 74], [60, 17, 75], [60, 17, 76]]);
  s.tick(0);
  const n1 = pillar(60, 76);
  settle(s, 3);
  st = s.tick(0);
  check(st.py >= 22 * 256, 'goal 3: a pillar of loam carries the player up to the bowl\'s rim (y ' + (st.py / 256).toFixed(2) + ', ' + n1 + ' ticks)');
  check(st.step === 2, 'goal 3: the line now asks for cinderwood (step ' + st.step + ')');
  // 4: the cave, the long way round
  st = s.tick(0, 0, 0, 0, 0);
  r = follow(s, routes.out);
  st = r.st;
  check(r.ok, 'goal 4: the bot walked round the lake to the cave (' + r.ticks + ' ticks)');
  settle(s, 2);
  st = s.tick(0);
  check(st.px > 96 * 256, 'goal 4: the player is at the cave mouth');
  // 5: dig out an emberstone from the near vein: stand at (103,17,82) and face north
  r = follow(s, [[103, 17, 83], [103, 17, 82]]);
  st = put(s, 103.5, 17, 82.5, 180, 0);
  settle(s, 3);
  const res = holdUntil(s, bit(BTN.R2), (q) => q.done & 128, 900, () => s.cmd(9, Math.round(180 / 360 * 65536) & 65535, 0));
  st = res.st;
  check((st.done & 128) === 128, 'goal 5: an emberstone was dug out of the near vein by hand (' + res.n + ' ticks)');
  // 6: back across the lake
  r = follow(s, routes.back, { tol: 0.6 });
  st = r.st;
  check(r.ok, 'goal 6: the bot swam back across the lake (' + r.ticks + ' ticks)');
  // a second pillar, in front of the tower's south-east corner
  const sx = 61, sz = 76;
  r = follow(s, [[61, 17, 75]]);
  st = put(s, sx + 0.5, 17, sz + 0.5, 0, -88);
  settle(s, 4);
  const down2 = () => s.cmd(9, 0, -15900);
  holdUntil(s, bit(BTN.A) | bit(BTN.L2), (q) => q.py >= 22 * 256, 900, down2);
  st = settle(s, 6);
  check(st.py >= 22 * 256, 'goal 6: the second pillar carries the player up (y ' + (st.py / 256).toFixed(2) + ')');
  // step forward onto the rim (the pillar's top is level with it), then aim into the bowl, select the emberstone's slot, place it
  for (let i = 0; i < 14; i++) { s.cmd(9, 0, 0); st = s.tick(0, 0, -127, 0, 0); }
  st = settle(s, 4);
  s.cmd(14, 60, 21, 78, 8); st = s.tick(0);
  if (process.env.CL_DEBUG) console.log('before placing: stone in satchel ' + st.extra[1] + ' loam-slot sel ' + st.sel + ' inv ' + st.inv + ' pos ' + (st.px / 256).toFixed(2) + ',' + (st.py / 256).toFixed(2) + ',' + (st.pz / 256).toFixed(2));
  s.cmd(6, 1); s.tick(0);       // the satchel holds the loam in slot 0 and the emberstone in slot 1
  const ex = st.px / 256, ey = st.py / 256 + 1.5, ez = st.pz / 256;
  aimAt(s, ex, ey, ez, 60.5, 21.0, 78.5);
  st = s.tick(0);
  aimAt(s, ex, ey, ez, 60.5, 21.0, 78.5);
  s.cmd(15); st = s.tick(0);
  if (process.env.CL_DEBUG) console.log('aim: hit ' + st.extra[0] + ' (cell ' + (st.extra[0] & 255) + ',' + ((st.extra[0] >> 8) & 255) + ',' + ((st.extra[0] >> 16) & 255) + ' face ' + (st.extra[0] >> 24) + ') target ' + st.extra[1] + ' sel ' + st.extra[2] + ' yaw ' + st.extra[3] + ' pitch ' + st.extra[4]);
  aimAt(s, ex, ey, ez, 60.5, 21.0, 78.5);
  st = s.tick(bit(BTN.L2), 0, 0, 0, 0);
  st = settle(s, 3);
  check(st.lit === 1, 'goal 7: setting the emberstone in the bowl lights the cairn');
  check(st.done === 511, 'goal 7: every step is ticked off (done=' + st.done + ')');
  s.cmd(14, 60, 21, 78, 8); st = s.tick(0);
  check(st.extra[0] === 10, 'goal 7: the bowl holds cairnfire (cell is ' + st.extra[0] + ')');
  check(st.step === 9, 'goal 7: the line reads that the first cairn burns');
  check(st.viol === 0, 'bot: the body was never inside a block (' + st.viol + ' ticks)');
  check(st.made + st.found === st.inv + st.used + st.crated + st.bundled + st.flying, 'things: conserved at the end');
  return { s, units, ok: failures === 0 };
}
const pct = (a, p) => { const b = a.slice().sort((x, y) => x - y); return b[Math.min(b.length - 1, Math.floor(b.length * p))]; };

// ---------------------------------------------------------------------------------------------------------------- small checks (each has a control)
function walkCheck(src) {
  const { s } = boot(src);
  startPlay(s);
  let st = settle(s, 8);
  const z0 = st.pz;
  for (let i = 0; i < 90; i++) { s.cmd(9, 0, 0); st = s.tick(0, 0, -127, 0, 0); }
  return st.pz - z0 >= 3 * 256 && st.viol === 0;
}
function mineCheck(src) {
  const { s } = boot(src);
  startPlay(s);
  put(s, 62.5, 17, 70.5, 0, -45);
  settle(s, 8);
  const h0 = s.worldHash();
  let st;
  for (let i = 0; i < 110; i++) { s.cmd(9, 0, Math.round(-45 / 88 * 1000) * 16); st = s.tick(bit(BTN.R2), 0, 0, 0, 0); }
  st = settle(s, 150);   // the broken block falls to the ground and then flies to the player
  s.cmd(14, 0, 0, 0, 2); st = s.tick(0);
  return s.worldHash() !== h0 && st.mined >= 1 && st.picked >= 1 && st.extra[1] >= 1;
}
function placeCheck(src) {
  const { s } = boot(src);
  startPlay(s);
  s.cmd(4, 0, 2, 8); s.tick(0);
  put(s, 62.5, 17, 70.5, 0, -30);
  settle(s, 6);
  const h0 = s.worldHash();
  let st;
  for (let i = 0; i < 4; i++) { s.cmd(9, 0, Math.round(-30 / 88 * 1000) * 16); st = s.tick(i === 0 ? bit(BTN.L2) : 0, 0, 0, 0, 0); }
  st = settle(s, 2);
  s.cmd(14, 0, 0, 0, 2); st = s.tick(0);
  return s.worldHash() !== h0 && st.placed === 1 && st.extra[1] === 7;
}
function goalTickCheck(src) {
  // the first two goals: reach the cairn, take eight loam
  const { s } = boot(src);
  let st = startPlay(s);
  const r = follow(s, ROUTES.first);
  put(s, 62.5, 17, 72.5, 0, -42);
  settle(s, 5);
  const res1 = holdUntil(s, bit(BTN.R2), (q) => q.loam >= 8, 1500, () => s.cmd(9, 0, Math.round(-42 / 88 * 1000) * 16));
  st = settle(s, 40);
  return (st.done & 3) === 3 && st.step >= 2;
}
function edgeCheck(src) {
  const { s } = boot(src);
  startPlay(s);
  let st = put(s, 4.5, 13.0, 64.5, 270, 0);
  settle(s, 5);
  for (let i = 0; i < 220; i++) { s.cmd(9, Math.round(270 / 360 * 65536) & 65535, 0); st = s.tick(bit(BTN.A), 0, -127, 0, 0); }
  return st.viol === 0 && st.px - 77 >= 0;
}
function lostCheck(src) {
  const { s } = boot(src);
  startPlay(s);
  for (let k = 0; k < 24; k++) { s.cmd(4, k, 3, 50); s.tick(0); }
  put(s, 62.5, 17, 70.5, 0, -45);
  settle(s, 8);
  let ok = true, st = s.tick(0);
  const bal = (q) => q.made + q.found - (q.inv + q.used + q.crated + q.bundled + q.flying);
  const d0 = bal(st);      // the satchel was filled by the test itself: the balance starts there
  for (let i = 0; i < 400; i++) { s.cmd(9, 0, Math.round(-45 / 88 * 1000) * 16); st = s.tick(bit(BTN.R2), 0, 0, 0, 0); if (bal(st) !== d0) ok = false; }
  // then walk over what lies there: with no room in the satchel every item must stay on the ground
  for (let i = 0; i < 160; i++) { s.cmd(9, 0, 0); st = s.tick(0, 0, -127, 0, 0); if (bal(st) !== d0) ok = false; }
  return ok && st.mined >= 1 && st.flying >= 1;
}
function lineCheck(src) {
  const { s } = boot(src);
  startPlay(s);
  s.cmd(10); const st = s.tick(0);
  return st.extra.length === 10 && st.extra.every((v) => v > 20);
}
function markerCheck(src) {
  const { s } = boot(src);
  startPlay(s);
  let seed = 12345;
  const rnd = (n) => { seed = (Math.imul(seed, 1103515245) + 12345) >>> 0; return (seed >>> 8) % n; };
  const target = [[60, 78], 0, 0, 0, 0, 0, 0, [101, 83], [60, 78]];      // (from outside the cave its mark is the mouth, not the vein behind the rock: cairnlight_flame_test asks both)
  let good = 0, n = 0;
  for (let i = 0; i < 100; i++) {
    const x = 40 + rnd(40) + 0.5, z = 55 + rnd(40) + 0.5, yaw = rnd(65536);
    put(s, x, 17, z, 0, 0);
    s.cmd(9, yaw, 0); s.tick(0);
    for (const step of [0, 7, 8]) {
      s.cmd(11, step); const st = s.tick(0);
      const sx = st.extra[0];
      const [tx, tz] = target[step];
      const dx = tx + 0.5 - st.px / 256, dz = tz + 0.5 - st.pz / 256;
      const yawr = ((yaw >> 4) / 4096) * 2 * Math.PI;
      const f = dx * Math.sin(yawr) + dz * Math.cos(yawr), r = dx * Math.cos(yawr) - dz * Math.sin(yawr);
      const want = f > 0.01 ? Math.max(-999, Math.min(999, 80 + 114 * r / f)) : (r >= 0 ? 999 : -999);
      if (Math.hypot(dx, dz) < 3 || f < 3) continue;      // too close: a pixel of rounding is a long way on screen
      n++;
      if (Math.abs(sx - want) <= 3 || (Math.abs(want) >= 999 && Math.abs(sx) >= 999 && Math.sign(sx) === Math.sign(want))) good++;
    }
  }
  return good === n;
}
// a long run of random input. Returns { ok, ticks, units: [], viol, lost, pauses }
function randomRun(src, ticks, seed0) {
  const { s } = boot(src);
  startPlay(s);
  let seed = seed0 || 777;
  const rnd = (n) => { seed = (Math.imul(seed, 1103515245) + 12345) >>> 0; return (seed >>> 8) % n; };
  let mask = 0, lx = 0, ly = 0, rx = 0, ry = 0, hold = 0, st, units = [], pauses = 0, lost = 0, maxViol = 0;
  const modes = new Set();
  for (let i = 0; i < ticks; i++) {
    if (hold-- <= 0) {
      hold = 5 + rnd(60);
      const kind = rnd(5);
      mask = 0;
      for (const b of [0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13]) if (rnd(6) === 0) mask |= bit(b);
      if (rnd(500) === 0) mask |= bit(BTN.START);
      if (rnd(40) === 0) mask |= bit(BTN.SELECT);
      lx = kind === 0 ? 0 : rnd(255) - 127; ly = kind === 1 ? -127 : rnd(255) - 127; rx = rnd(255) - 127; ry = rnd(160) - 80;
      if (kind === 2) { lx = 0; ly = -127; }
      if (rnd(3) === 0) { mask |= bit(BTN.R2); }
    }
    st = s.tick(mask, lx, ly, rx, ry);
    units.push(s.units);
    modes.add(st.mode);
    if (st.mode === 3) pauses++;
    if (st.made + st.found !== st.inv + st.used + st.crated + st.bundled + st.flying) lost++;
    maxViol = Math.max(maxViol, st.viol);
    if (st.mode === 3 && rnd(30) === 0) { mask |= bit(BTN.START); }
  }
  return { ok: maxViol === 0 && lost === 0, ticks, units, viol: maxViol, lost, pauses, modes, s };
}
function trapCheck(src) {
  try { const r = randomRun(src, 2500, 99); return r.ok; } catch (e) { return false; }
}


// ---------------------------------------------------------------------------------------------------------------- controls: each input path with real input
// The D-pad layout, the right stick and L1/R1 are driven with real button masks and axes only. The yaw and pitch are NOT set through the
// driver here, and the player is not teleported once play has begun, except to stand at a dig site or in the lake.
const D = { LEFT: 0, RIGHT: 1, UP: 2, DOWN: 3 };
const dpadStart = (s) => { startPlay(s); return settle(s, 8); };
const yawDelta = (a, b) => ((b - a + 98304) & 65535) - 32768;   // signed, in 1/65536 turn
function dpadWalkCheck(src) {
  const { s } = boot(src);
  let st = dpadStart(s);
  const z0 = st.pz;
  for (let i = 0; i < 90; i++) st = s.tick(bit(D.UP), 0, 0, 0, 0);
  const fwd = st.pz - z0 >= 3 * 256 && st.viol === 0;
  const z1 = st.pz;
  for (let i = 0; i < 30; i++) st = s.tick(bit(D.DOWN), 0, 0, 0, 0);
  return fwd && st.pz < z1 - 256;
}
function dpadTurnCheck(src) {
  const { s } = boot(src);
  let st = dpadStart(s);
  const y0 = st.yaw16;
  for (let i = 0; i < 20; i++) st = s.tick(bit(D.RIGHT), 0, 0, 0, 0);
  const right = yawDelta(y0, st.yaw16) >= 20 * 300;
  const y1 = st.yaw16;
  for (let i = 0; i < 40; i++) st = s.tick(bit(D.LEFT), 0, 0, 0, 0);
  return right && yawDelta(y1, st.yaw16) <= -40 * 300 && st.pz < 80 * 256;
}
function dpadTiltCheck(src) {
  const { s } = boot(src);
  let st = dpadStart(s);
  const p0 = st.pitch16, z0 = st.pz;
  for (let i = 0; i < 10; i++) st = s.tick(bit(BTN.SELECT) | bit(D.UP), 0, 0, 0, 0);
  const up = st.pitch16 > p0 + 10 * 200;
  for (let i = 0; i < 30; i++) st = s.tick(bit(BTN.SELECT) | bit(D.DOWN), 0, 0, 0, 0);
  return up && st.pitch16 < p0 - 10 * 200 && Math.abs(st.pz - z0) < 64;    // tilting does not walk
}
function dpadMineCheck(src) {
  const { s } = boot(src);
  startPlay(s);
  put(s, 62.5, 17, 70.5, 0, 0);
  settle(s, 8);
  let st;
  for (let i = 0; i < 45; i++) st = s.tick(bit(BTN.SELECT) | bit(D.DOWN), 0, 0, 0, 0);      // tilt right down to the ground
  const h0 = s.worldHash();
  for (let i = 0; i < 110; i++) st = s.tick(bit(BTN.A), 0, 0, 0, 0);
  st = settle(s, 30);
  return s.worldHash() !== h0 && st.mined >= 1 && st.picked >= 1;
}
function dpadPlaceCheck(src) {
  const { s } = boot(src);
  startPlay(s);
  s.cmd(4, 0, 2, 8); s.tick(0);
  put(s, 62.5, 17, 70.5, 0, 0);
  settle(s, 8);
  let st;
  for (let i = 0; i < 20; i++) st = s.tick(bit(BTN.SELECT) | bit(D.DOWN), 0, 0, 0, 0);
  for (let i = 0; i < 4; i++) st = s.tick(i === 0 ? bit(BTN.B) : 0, 0, 0, 0, 0);
  st = settle(s, 2);
  return st.placed >= 1 && st.inv === 7;
}
function dpadJumpCheck(src) {
  const { s } = boot(src);
  let st = dpadStart(s);
  const j0 = st.jumps, y0 = st.py;
  for (let i = 0; i < 3; i++) st = s.tick(bit(BTN.A), 0, 0, 0, 0);      // A alone does not jump
  const none = st.jumps === j0 && st.py === y0;
  let top = y0;
  for (let i = 0; i < 20; i++) { st = s.tick(bit(BTN.SELECT) | bit(BTN.A), 0, 0, 0, 0); top = Math.max(top, st.py); }
  return none && st.jumps > j0 && top > y0 + 128;
}
function dpadSlotCheck(src) {
  const { s } = boot(src);
  let st = dpadStart(s);
  s.cmd(6, 2); st = s.tick(0);
  st = s.tick(bit(BTN.SELECT) | bit(D.RIGHT), 0, 0, 0, 0); st = s.tick(0);
  const r = st.sel === 3;
  st = s.tick(bit(BTN.SELECT) | bit(D.LEFT), 0, 0, 0, 0); st = s.tick(0); st = s.tick(bit(BTN.SELECT) | bit(D.LEFT), 0, 0, 0, 0); st = s.tick(0);
  return r && st.sel === 1 && st.mode === 2;     // still playing: SELECT with a chord does not open the ledger
}
function dpadSwimCheck(src) {
  const { s } = boot(src);
  startPlay(s);
  let st = put(s, 86.5, 12, 78.5, 0, 0);
  for (let i = 0; i < 80; i++) st = s.tick(0, 0, 0, 0, 0);     // sinks to the bed
  const bed = st.py, wet = st.wet === 2 && bed <= 11 * 256;
  for (let i = 0; i < 90; i++) st = s.tick(bit(BTN.A) | bit(D.UP), 0, 0, 0, 0);
  // A rose to the surface and UP kept walking at the same time (the body moved on the ground plane too)
  return wet && st.py > bed + 3 * 256 && Math.abs(st.pz - 78.5 * 256) > 2 * 256 && st.viol === 0;
}
function stickLookCheck(src) {
  const { s } = boot(src);
  let st = dpadStart(s);
  const y0 = st.yaw16, p0 = st.pitch16;
  for (let i = 0; i < 20; i++) st = s.tick(0, 0, 0, 100, 0);
  const yr = yawDelta(y0, st.yaw16) > 20 * 100;
  const y1 = st.yaw16;
  for (let i = 0; i < 20; i++) st = s.tick(0, 0, 0, -100, 0);
  const yl = yawDelta(y1, st.yaw16) < -20 * 100;
  for (let i = 0; i < 20; i++) st = s.tick(0, 0, 0, 0, -100);      // stick up looks up
  const up = st.pitch16 > p0 + 20 * 100;
  const p1 = st.pitch16;
  for (let i = 0; i < 20; i++) st = s.tick(0, 0, 0, 0, 100);
  return yr && yl && up && st.pitch16 < p1 - 20 * 100;
}
function shoulderCheck(src) {
  const { s } = boot(src);
  let st = dpadStart(s);
  s.cmd(6, 0); st = s.tick(0);
  st = s.tick(bit(BTN.R1), 0, 0, 0, 0); st = s.tick(0);
  const a = st.sel === 1;
  st = s.tick(bit(BTN.R1), 0, 0, 0, 0); st = s.tick(0);
  const b = st.sel === 2;
  st = s.tick(bit(BTN.L1), 0, 0, 0, 0); st = s.tick(0);
  const c = st.sel === 1;
  st = s.tick(bit(BTN.L1), 0, 0, 0, 0); st = s.tick(0); st = s.tick(bit(BTN.L1), 0, 0, 0, 0); st = s.tick(0);
  return a && b && c && st.sel === 7;      // wraps round the eight slots
}
// every hint and title line fits on the 160 pixel screen, and the lines for the D-pad name the SELECT chords the goal needs
function textFitCheck(src) {
  const title = /fn draw_title\(\) \{[^]*?\n\}\n/.exec(src);
  if (!title) return false;
  const lines = [...title[0].matchAll(/cursor\((\d+), \d+\); text\("([^"]*)"\)/g)].map((m) => [+m[1], m[2]]);
  if (lines.length < 6) return false;
  const body = title[0].replace(/\n    panel\(/, '\n    tracen(0);\n    panel(');
  // widths measured by the cart itself: trace textw of every title line from the top of draw_title
  const probe = src.replace('fn draw_title() {\n', 'fn draw_title() {\n' + lines.map(([, t]) => '    tracen(textw("' + t + '"));\n').join(''));
  const { s } = boot(probe);
  let st = s.tick(0);
  const w = st.extra.slice(0, lines.length);
  if (w.length !== lines.length) return false;
  let ok = true;
  lines.forEach(([x, t], i) => { if (x + w[i] > 151) { ok = false; console.log('  title line too wide: "' + t + '" ends at ' + (x + w[i]) + ', the panel ends at 151'); } });
  const all = lines.map((l) => l[1]).join(' | ');
  ok = ok && /SELECT\+A JUMP/.test(all) && /TILT/.test(all) && /CHOOSE BLOCK/.test(all) && /L1 R1/.test(all);
  // the goal lines, both layouts, steps 0..9
  const g = boot(src).s;
  g.cmd(20); st = g.tick(0);
  if (st.extra.length !== 20) return false;
  st.extra.forEach((e, i) => { if (e > 157 || e < 20) { ok = false; console.log('  goal line 2 (layout ' + Math.floor(i / 10) + ', step ' + (i % 10) + ') ends at ' + e); } });
  const dp = /if \(g_stk == 0\) \{ return text\("([^"]*)"\); \}/g;
  const hints = [...src.matchAll(dp)].map((m) => m[1]).join(' | ');
  ok = ok && /SELECT\+DOWN AIMS DOWN/.test(hints) && /SELECT\+DOWN AIMS/.test(hints) && /HOLD A/.test(hints);
  return ok;
}

// ---------------------------------------------------------------------------------------------------------------- main
(async () => {
  M = await L.openModule(MODULE);
  const { w } = islandSection();
  const ROUTES_OK = !!(ROUTES && ROUTES.first && ROUTES.out && ROUTES.back);

  section('play: walk, mine, place, the goal line, the marker, the edge');
  check(walkCheck(CART), 'walk: holding the stick forward moves the player (and never into a block)');
  check(mineCheck(CART), 'mine: holding R2 removes a block from the world and puts it in the satchel');
  check(placeCheck(CART), 'place: L2 puts a block into the world and takes one from the satchel');
  check(lineCheck(CART), 'goal line: every one of the ten states has a line on screen');
  check(markerCheck(CART), 'marker: it points at the goal from 100 random places (steps 0, 7 and 8)');
  check(edgeCheck(CART), 'edge: walking into the world\'s west wall from the sea stays inside');
  check(lostCheck(CART), 'blocks: with a full satchel nothing is thrown away (made + found = carried + used + stored + bundled + lying)');
  {
    const f = feelCheck(CART);
    check(f.accel, 'feel: full speed in about 6 ticks, not at once (speeds ' + f.speeds.slice(0, 9).join(',') + ')');
    check(f.stop, 'feel: a stop takes about 5 ticks (' + f.stops.join(',') + ')');
    check(f.run, 'feel: a click of the left stick sprints, faster than walking');
    check(f.jump, 'feel: a jump rises 1.27 blocks and lands where it began');
    check(f.fall, 'feel: a fall of four blocks is reported to the cart');
    const sp = sprintCheck(CART);
    for (const k of Object.keys(sp)) check(sp[k], 'sprint: ' + ({ starts: 'a click of the left stick while pushing forward starts it', stays: 'it goes on with the stick held, no further click', letGo: 'letting go of the stick ends it', secondClick: 'a second click ends it', armed: 'a click while standing waits for the stick', wall: 'stopping against a wall ends it', jump: 'a sprinting jump is higher', level: 'the right stick\'s click levels the view', dpad: 'on a D-pad alone a double tap of UP starts it and a single tap does not' }[k] || k));
    check(coyoteCheck(CART), 'feel: a jump just after leaving an edge works, one long after does not');
    check(sandCheck(CART), 'sand: sand falls, a column of it follows a block taken from under it');
  }
  section('saves: a world that saves itself');
  {
    const r = saveCheck(CART, IS_JS ? 6 : 14);
    console.log('ok saves: ' + r.kills + ' kills, ' + r.bad + ' bad starts');
    check(r.bad === 0, 'save: after every kill the world loaded is a whole save');
  }
  section('input: the D-pad layout, the right stick and L1 / R1, with real input');
  check(dpadWalkCheck(CART), 'D-pad: UP walks forward and DOWN back');
  check(dpadTurnCheck(CART), 'D-pad: LEFT and RIGHT turn');
  check(dpadTiltCheck(CART), 'D-pad: SELECT + UP and DOWN tilt the view without walking');
  check(dpadMineCheck(CART), 'D-pad: tilt down, then holding A mines');
  check(dpadPlaceCheck(CART), 'D-pad: B places a block');
  check(dpadJumpCheck(CART), 'D-pad: SELECT + A jumps and A alone does not');
  check(dpadSlotCheck(CART), 'D-pad: SELECT + LEFT and RIGHT choose a slot (and do not open the ledger)');
  check(dpadSwimCheck(CART), 'D-pad: in the lake A swims up while UP keeps walking');
  check(stickLookCheck(CART), 'sticks: the right stick turns and tilts (up looks up)');
  check(shoulderCheck(CART), 'sticks: R1 and L1 choose the next and the last slot (wrapping)');
  check(textFitCheck(CART), 'text: the title and the goal lines fit on screen and name the SELECT chords');

  if (HASHES) {
    // the frame hashes the gate compares across the two modules: the title, and a scripted walk
    const { s } = boot(CART);
    for (let i = 0; i < 60; i++) s.tick(0);
    const hTitle = fnv(s.fb());
    startPlay(s);
    for (let i = 0; i < 80; i++) { s.cmd(9, 0, 0); s.tick(0, 0, -127, 0, 0); }
    const hPlay = fnv(s.fb());
    console.log('ok frame hashes title ' + hTitle.toString(16) + ' play ' + hPlay.toString(16) + ' world ' + s.worldHash().toString(16));
  } else if (ROUTES_OK) {
    section('the whole goal, with real input');
    const run = goalRun(CART, ROUTES);
    if (run.units.length) {
      const u = run.units;
      console.log('ok bot run: ' + u.length + ' ticks, units a tick p50 ' + pct(u, 0.5) + ' p99 ' + pct(u, 0.99) + ' max ' + Math.max(...u));
      check(Math.max(...u) < 1000000, 'budget: the bot run stays under 1,000,000 units a tick');
      check(pct(u, 0.99) < 400000, 'budget: p99 units a tick ' + pct(u, 0.99) + ' is under 400,000');
    }
    section('a long run of random input (' + RANDOM_TICKS + ' ticks)');
    const rr = randomRun(CART, RANDOM_TICKS, 4242);
    check(rr.viol === 0, 'random: the body was never inside a solid cell or outside the world (' + rr.viol + ')');
    check(rr.lost === 0, 'random: things conserved (' + rr.lost + ' ticks out of balance)');
    check(rr.modes.has(1) || rr.modes.has(2), 'random: the run played');
    const u = rr.units;
    console.log('ok random run: ' + rr.ticks + ' ticks, no trap, pauses ' + rr.pauses + ', units a tick p50 ' + pct(u, 0.5) + ' p99 ' + pct(u, 0.99) + ' max ' + Math.max(...u));
    section('units without the view (what the cart itself costs)');
    const noDraw = mutate(mutate(CART, '    vox_draw();\n', '    0;\n'), '    if (gl_on != 0) { gl_draw(); }\n', '    if (gl_on != 0) { 0; }\n');   // neither renderer
    const nd = randomRun(noDraw, Math.min(RANDOM_TICKS, 4000), 4242);
    const un = nd.units;
    console.log('ok cart only (vox_draw and the shaders stubbed): ' + nd.ticks + ' ticks, units a tick p50 ' + pct(un, 0.5) + ' p99 ' + pct(un, 0.99) + ' max ' + Math.max(...un));
    check(pct(un, 0.99) < 180000, 'budget: the cart without the view stays under 180,000 units at p99 (' + pct(un, 0.99) + ')');
  }

  if (!HASHES) section('controls: break the cart in a known way, the named check must fail');
  const ctl = (name, from, to, fn) => {
    let broken;
    try { broken = Array.isArray(from) ? from.reduce((acc, [a, b]) => mutate(acc, a, b), CART) : mutate(CART, from, to); } catch (e) { check(false, 'control ' + name + ': ' + e.message); return; }
    let r;
    muted = true;
    try { r = fn(broken); } catch (e) { r = false; }
    muted = false;
    check(r === false, 'control "' + name + '" was NOT caught (the check still passed)');
    console.log('ok control: ' + name + ' fails its check');
  };
  const CONTROLS = !HASHES;
  if (CONTROLS) {
  ctl('player cannot move (full speed = 0)', 'const WALK16: i64 = 288;', 'const WALK16: i64 = 0;', walkCheck);
  ctl('turf cannot be mined', 'const HARD: i64[48] = [0, 36,', 'const HARD: i64[48] = [0, 0,', (c) => { const ok = mineCheck(c); return ok; });
  ctl('placing changes nothing in the world', '    vox_set(x, y, z, !is_none(m) && !cd_is(id) ? (id == B_SLAB ? B_BOARDS : B_SLATE) : placed_id(id, x, y, z));\n    if (g_world != 2) { g_inv_n[g_sel] -= 1; }', '    if (g_world != 2) { g_inv_n[g_sel] -= 1; }', placeCheck);
  ctl('the goal never ticks off the loam step', 'g_loam_taken >= NEED_LOAM) { g_done = g_done | 2;', 'g_loam_taken >= 1000) { g_done = g_done | 2;', goalTickCheck);
  // the console's collision is replaced by plain movement (the body is put where the stick says, through anything)
  const NOCOLL = [['g_px = body_get(PB, 0);', 'g_px = g_px + vx / 16;'], ['g_pz = body_get(PB, 2);', 'g_pz = g_pz + vz / 16;']];
  ctl('the body is moved without the console\'s collision', NOCOLL, null, (c) => { const r = randomRun(c, 2500, 31); return r.viol === 0; });
  ctl('an item is thrown away when the satchel is full', '                g_it_n[i] = left;\n                if (left == 0) { g_it_id[i] = 0; }', '                g_it_n[i] = 0;\n                if (true) { g_it_id[i] = 0; }', lostCheck);
  ctl('the goal line is empty at step 4', 'MAKE A SLATE PICK||||||||||||', '|'.repeat(29), lineCheck);          // (the lines are the rows of one list: this one empty)
  ctl('the marker points at the cairn for the cave', '    if (step == 7) { return vein_cx(vein_pick()) * 256 + 128; }', '    if (step == 7) { return CX * 256 + 128; }', markerCheck);
  ctl('sand does not fall', 'fn falls(id: i64) -> bool { return id == B_SAND || id == B_ASH; }', 'fn falls(id: i64) -> bool { return false; }', sandCheck);
  ctl('the player starts at full speed at once', 'let mut acc: i64 = full / 6;', 'let mut acc: i64 = full;', (c) => feelCheck(c).accel);
  ctl('the jump is too low', 'const JUMP_V: i64 = 848;', 'const JUMP_V: i64 = 700;', (c) => feelCheck(c).jump);
  ctl('there is no jump after leaving an edge', 'if (g_ground != 0) { g_coy = 6; }', 'if (g_ground != 0) { g_coy = 1; }', coyoteCheck);
  ctl('the click does not sprint', 'else if (bp(18)) {', 'else if (bp(17)) {', (c) => sprintCheck(c).starts);
  ctl('the sprint never ends', 'if (g_sprint_idle >= 3 || g_wet > 0 ||', 'if (g_sprint_idle >= 3000 || g_wet > 0 ||', (c) => sprintCheck(c).letGo);
  ctl('the world is not saved', 'if (blob_save(a, g_world + 16 * r) == 0) {', 'if (r == r + 1) {', (c) => { const r = saveCheck(c, 2); return r.roundTrip && r.bad === 0; });
  ctl('the saved world is not read back', 'if (vox_unpack(a, HDR_BYTES) < 0) { return 0; }', 'if (n > 0) { return 0; }', (c) => { const r = saveCheck(c, 2); return r.roundTrip && r.bad === 0; });
  ctl('the cart traps (a loop with no end)', 'fn check_under() {\n', 'fn check_under() {\n    for (let mut q: i64 = 0; q < 2000000; q += 1) { g_under += 0; }\n', trapCheck);
  ctl('the D-pad does not walk', '            if (bt(2)) { fwd = 127; }', '            if (false) { fwd = 127; }', dpadWalkCheck);
  ctl('the D-pad does not turn right', '            if (bt(1)) { g_yaw16 += 600; }', '            if (bt(1)) { g_yaw16 += 0; }', dpadTurnCheck);
  ctl('SELECT + UP does not tilt', '            if (bt(2)) { g_pitch16 += 400; }', '            if (bt(2)) { g_pitch16 += 0; }', dpadTiltCheck);
  ctl('A does not mine on the D-pad', '(btn(4) && !btn(7) && g_wet < 2)', 'false', dpadMineCheck);
  ctl('B does not place on the D-pad', 'let place_held: bool = g_stk != 0 ? btn(12) : btn(5);\n        let place_press: bool = g_stk != 0 ? btnp(12) : btnp(5);', 'let place_held: bool = g_stk != 0 ? btn(12) : false;\n        let place_press: bool = g_stk != 0 ? btnp(12) : false;', dpadPlaceCheck);
  ctl('SELECT + A does not jump', '            jump_press = bp(4);\n        } else {', '            jump_press = false; jump_held = false;\n        } else {', dpadJumpCheck);
  ctl('SELECT + RIGHT does not choose a slot', '        } else if (btn(7)) {\n            if (btnp(0)) { select_slot(0 - 1); }\n            if (btnp(1)) { select_slot(1); }', '        } else if (btn(7)) {\n            if (btnp(0)) { select_slot(0 - 1); }', dpadSlotCheck);
  ctl('A does not swim up on the D-pad', '            if (g_wet > 0) { jump_held = bt(4); }', '            0;', dpadSwimCheck);
  ctl('the right stick does not turn', '(shape(rx) * 5 * g_set_look) / 3', '(shape(0) * 5 * g_set_look) / 3', stickLookCheck);
  ctl('the right stick does not tilt', '(shape(g_set_inv != 0 ? ry : 0 - ry) * 3 * g_set_look) / 3', '(shape(0) * 3 * g_set_look) / 3', stickLookCheck);
  ctl('R1 does not choose the next slot', '            if (btnp(11)) { select_slot(1); }\n            if (sk(0, 0)', '            if (sk(0, 0)', shoulderCheck);
  ctl('L1 does not choose the last slot', '            if (btnp(10)) { select_slot(0 - 1); }', '            0;', shoulderCheck);
  ctl('the title is cut off at the panel edge', 'text("SELECT+LEFT RIGHT CHOOSE BLOCK");', 'text("SELECT+LEFT RIGHT CHOOSE BLOCK AND MORE");', textFitCheck);
  ctl('the D-pad hint for the dig step drops the tilt chord', 'text("HOLD A TO DIG. SELECT+DOWN AIMS DOWN")', 'text("HOLD A TO DIG")', textFitCheck);
  }

  console.log(failures === 0 ? 'cairnlight_test: PASS' : 'cairnlight_test: FAIL (' + failures + ' failures)');
  process.exit(failures === 0 ? 0 : 1);
})().catch((e) => { console.error(e); console.log('cairnlight_test: FAIL (exception)'); process.exit(1); });
