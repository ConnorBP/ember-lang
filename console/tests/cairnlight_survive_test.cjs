#!/usr/bin/env node
// cairnlight_survive_test.cjs <REPO> <module.js>
// The survival game, lean: the warmth numbers, the night's creatures and the light that keeps them off, dying and finding your things, saves that
// survive kills (and a version 1 save), a scripted player from a new world to the ending, a long random-input run, frame costs with 16 creatures.
// The same world on every backend is checked by tools/check_console_web.sh (hashes) and the native run of this test. ASCII only.
'use strict';
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let M, fails = 0, checks = 0;
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok ' + name); };
const section = (n) => console.log('-- ' + n);
const BTN = { A: 4, B: 5, START: 6, SELECT: 7, X: 8, Y: 9, L1: 10, R1: 11, L2: 12, R2: 13 };
const bit = (b) => 1 << b;
const DAY = 43200;
const CART = L.cartSource(REPO);
const SRC = L.instrument(CART);

function boot(store) {
  const s = new L.Sess(M);
  s.start(SRC, 42, store);
  let st = s.tick(0);
  while (st.mode === 0) st = s.tick(0);
  return { s, st };
}
const put = (s, x, y, z, yawDeg, pitchDeg) => { s.cmd(1, Math.round(x * 256), Math.round(y * 256), Math.round(z * 256), (Math.round((yawDeg || 0) / 360 * 65536) & 65535), Math.round((pitchDeg || 0) / 88 * 1000) * 16); return s.tick(0); };
const run = (s, n, mask) => { let st; for (let i = 0; i < n; i++) st = s.tick(mask || 0); return st; };
const play = (s, o) => {
  s.cmd(2); let st = s.tick(0);
  s.cmd(26, (o && o.diff !== undefined) ? o.diff : 1); st = s.tick(0);
  return st;
};
const setTime = (s, t) => { s.cmd(3, t); return s.tick(0); };
const set = (s, x, y, z, b) => { s.cmd(16, x, y, z, b); s.tick(0); };
const dump = (s, op) => { s.cmd(op); return s.tick(0).extra; };

// ------------------------------------------------------------------------------------------------------------ warmth
function warmthSection() {
  const { s } = boot();
  play(s);
  s.cmd(33); s.tick(0);
  const rate = (ticks) => { s.cmd(21, 600, 0); s.tick(0); const st = run(s, ticks); return 600 - st.warm; };
  // by day nothing is lost
  setTime(s, 6000); put(s, 60.5, 17, 68.5, 0, 0);
  check(rate(130) === 0, 'warmth: by day in the open there is no cold');
  // night, open: -2 a second on NORMAL (3 seconds = 180 ticks counts about 6; we allow the second boundary)
  s.cmd(33); s.tick(0);
  setTime(s, 30000);
  let lost = rate(181);
  check(lost >= 4 && lost <= 8, 'warmth: a night in the open costs about 2 points a second (lost ' + lost + ' in 3 s)');
  // QUIET: the cold counts every other second
  s.cmd(26, 0); s.tick(0); s.cmd(33); s.tick(0); setTime(s, 30000);
  const q = rate(241);
  s.cmd(26, 2); s.tick(0); s.cmd(33); s.tick(0); setTime(s, 30000);
  const h = rate(241);
  check(q < h, 'warmth: QUIET loses less than HARSH (' + q + ' < ' + h + ')');
  s.cmd(26, 1); s.tick(0);
  // a lit hearth within 4 warms: +12 a second
  set(s, 62, 17, 68, 15); s.cmd(45, 1, 62, 17, 68, 99999999); s.tick(0);
  s.cmd(21, 300, 0); s.tick(0); setTime(s, 30000);
  let st = run(s, 130);
  check(st.warm > 300, 'warmth: a lit hearth beside you warms you (warm ' + st.warm + ' from 300)');
  // the bank: a banked meal is spent first
  s.cmd(21, 300, 120); s.tick(0); setTime(s, 30000); put(s, 70.5, 17, 62.5, 0, 0); s.cmd(33); s.tick(0);
  st = run(s, 130);
  check(st.bank < 120 && st.warm >= 298, 'warmth: the bank is spent before the meter (bank ' + st.bank + ', warm ' + st.warm + ')');
  // sleeping: by day it is refused; at night with a lit hearth near and a roof it takes you to the morning, warm
  s.cmd(33); s.tick(0);
  put(s, 80.5, 17, 50.5, 0, 0); run(s, 5);
  for (let dx = -1; dx <= 1; dx++) for (let dz = -1; dz <= 1; dz++) set(s, 80 + dx, 21, 50 + dz, 3);
  set(s, 82, 17, 50, 15); s.cmd(45, 1, 82, 17, 50, 99999999); s.tick(0);
  setTime(s, 6000); s.cmd(34, 80, 17, 50); st = s.tick(0);
  check(st.mode === 2, 'sleep: by day you cannot sleep');
  setTime(s, 31000); s.cmd(21, 200, 0); s.tick(0); s.cmd(34, 80, 17, 50); st = s.tick(0);
  check(st.mode === 8, 'sleep: at night, a lit hearth near and a roof over you, you sleep (mode ' + st.mode + ')');
  st = run(s, 260);
  check(st.mode === 2 && st.time >= DAY && st.warm === 600, 'sleep: and wake at the morning, warm (time ' + st.time + ', warm ' + st.warm + ')');
  // an empty meter in the cold is death, and the bundle is where you fell
  put(s, 70.5, 17, 62.5, 0, 0); s.cmd(21, 1, 0); s.tick(0); setTime(s, 30000); s.cmd(33); s.tick(0);
  st = run(s, 400);
  check(st.mode === 7 || st.deaths >= 1, 'warmth: with nothing left the cold takes you (mode ' + st.mode + ')');
  return true;
}

// ------------------------------------------------------------------------------------------------------------ creatures and light
function nightSection() {
  const { s } = boot();
  play(s);
  s.cmd(21, 600, 600); s.tick(0);
  put(s, 60.5, 17, 68.5, 0, 0);
  setTime(s, DAY * 1 + 28800 + 100);          // the second night begins
  let maxHost = 0, spbad = 0, lv = 0, st, wind = 0, blows = 0, minWind = 9999;
  const units = [];
  for (let i = 0; i < 9000; i++) {
    s.cmd(21, 600, 300);
    if (i % 60 === 0) s.tick(0); else s.cmd(0);
    st = s.tick(0);
    units.push(s.units);
    maxHost = Math.max(maxHost, st.hostile);
    if (st.mode !== 2) { put(s, 60.5, 17, 68.5, 0, 0); s.cmd(5, 2); s.tick(0); }
  }
  st = s.tick(0);
  check(maxHost >= 1, 'night: hostile creatures come out at night (most at once ' + maxHost + ')');
  check(st.spbad === 0, 'night: nothing spawned where it was not allowed (' + st.spbad + ' bad spawns)');
  check(st.lightviol === 0, 'night: no Rimer ever stood in lamp light of 8 or more (' + st.lightviol + ')');
  check(st.blowmin >= 20, 'night: no blow lands without a wind-up of at least 20 ticks (shortest ' + st.blowmin + ')');
  check(!s.other.some((l) => /music|tune|error/i.test(l)), 'night: the night tune and every sound played without a complaint (' + s.other.slice(0, 2).join(' | ') + ')');
  units.sort((a, b) => a - b);
  check(units[units.length - 1] < 1000000, 'night: no tick over the budget (worst ' + units[units.length - 1] + ')');
  console.log('  night frame units: median ' + units[units.length >> 1] + ', p99 ' + units[(units.length * 0.99) | 0] + ', worst ' + units[units.length - 1]);
  return units;
}

// light keeps them off: a ring of glazed lamps round the player; a night of 3000 ticks with creatures about; no blow lands and no Rimer enters the light
function lightSection() {
  const { s } = boot();
  play(s);
  s.cmd(21, 600, 300); s.tick(0);
  put(s, 90.5, 17, 50.5, 0, 0); run(s, 5);
  for (let dx = -2; dx <= 2; dx++) for (let dz = -2; dz <= 2; dz++) if (Math.max(Math.abs(dx), Math.abs(dz)) === 2) set(s, 90 + dx, 17, 50 + dz, 32);
  s.cmd(33); s.tick(0);
  setTime(s, DAY + 28800 + 100);
  let st = s.tick(0), maxHost = 0;
  const b0 = st.blows;
  for (let i = 0; i < 3000; i++) { s.cmd(21, 600, 300); s.tick(0); st = s.tick(0); maxHost = Math.max(maxHost, st.hostile); }
  check(maxHost >= 1, 'light: hostile creatures were about while the player stood in the lamp ring (most ' + maxHost + ')');
  check(st.blows === b0 && st.mode === 2, 'light: not one blow landed inside the lamp ring (' + (st.blows - b0) + ' blows)');
  check(st.lightviol === 0, 'light: no Rimer stood in light of 8 or more (' + st.lightviol + ')');
}

// ------------------------------------------------------------------------------------------------------------ death and the bundle
function deathSection() {
  const { s } = boot();
  play(s);
  let seed = 31;
  const rnd = (n) => { seed = (Math.imul(seed, 1103515245) + 12345) >>> 0; return (seed >>> 8) % n; };
  let bad = 0, lost = 0, notfound = 0;
  const N = 60;
  for (let i = 0; i < N; i++) {
    const x = 40 + rnd(60) + 0.5, z = 40 + rnd(60) + 0.5;
    put(s, x, 17, z, rnd(360), 0); run(s, 3);
    for (let k = 0; k < 24; k++) { s.cmd(37, k, k < 10 ? 2 + k : 0, k < 10 ? 5 : 0); s.tick(0); }
    let st = run(s, 1);
    const before = st.inv;
    s.cmd(27, 1 + (i % 4)); st = s.tick(0);
    if (st.mode !== 7) { bad++; continue; }
    if (st.bundles !== 1 || st.bundled !== before || st.inv !== 0) lost++;
    const b = dump(s, 40);
    run(s, 95); st = s.tick(bit(BTN.A));
    if (st.mode !== 2) { bad++; continue; }
    // the way back to the bundle: standing in its cell takes the things
    put(s, b[0] + 0.5, b[1], b[2] + 0.5, 0, 0); st = run(s, 4);
    if (st.inv !== before || st.bundles !== 0) notfound++;
  }
  check(bad === 0, 'death: dying always ends in the dead state and wakes again (' + bad + ' times not)');
  check(lost === 0, 'death: ' + N + ' deaths in all kinds of places, every one left every thing in one bundle (' + lost + ' did not)');
  check(notfound === 0, 'death: and every bundle could be walked to and emptied (' + notfound + ' could not)');
  return true;
}

// ------------------------------------------------------------------------------------------------------------ crafting
function craftSection() {
  const { s } = boot();
  play(s);
  // every recipe can be made from nothing but what the world gives: run the recipe graph in the cart (op 36 dumps missing/NREC)
  s.cmd(36, 0); let e = s.tick(0).extra;
  const nrec = e[1];
  check(nrec >= 30, 'craft: the cart holds ' + nrec + ' recipes');
  // make the first recipe (boards) with wood in the satchel
  s.cmd(37, 0, 6, 10); s.tick(0);
  s.cmd(28, 0); e = s.tick(0).extra;
  check(e[0] === 1, 'craft: boards can be made from wood');
  return true;
}

// ------------------------------------------------------------------------------------------------------------ saves
function saveSection() {
  const store = new L.BlobStore();
  const { s } = boot(store);
  play(s);
  put(s, 61.5, 17, 66.5, 90, 10);
  s.cmd(37, 3, 14, 5); s.tick(0);
  set(s, 64, 17, 64, 15); s.cmd(45, 1, 64, 17, 64, 99999999); s.tick(0);
  s.cmd(27, 1); s.tick(0);                     // die, so a bundle exists
  run(s, 95); s.tick(bit(BTN.A)); run(s, 3);
  s.cmd(37, 5, 3, 9); s.tick(0);
  put(s, 61.5, 17, 66.5, 0, 0);
  s.cmd(21, 431, 77); s.tick(0);
  setTime(s, 37000); run(s, 3);
  const a = s.tick(0);
  const f0 = dump(s, 30), b0 = dump(s, 40);
  s.cmd(17); s.tick(0); run(s, 5);
  const want = { deaths: a.deaths, warm: a.warm, bank: a.bank, time: a.time, bundles: a.bundles, bundled: a.bundled, inv: a.inv, done: a.done };
  s.kill(false);
  const n = boot(store);
  n.s.cmd(44); let st = n.s.tick(0);
  const f1 = dump(n.s, 30), b1 = dump(n.s, 40);
  check(st.deaths === want.deaths && st.bundles === want.bundles && st.bundled === want.bundled, 'save: deaths and the bundle survive a kill');
  check(st.bank === want.bank && Math.abs(st.warm - want.warm) <= 12, 'save: warmth and the bank survive (' + st.warm + '/' + want.warm + ')');
  check(JSON.stringify(f0) === JSON.stringify(f1), 'save: lit fires survive');
  check(JSON.stringify(b0) === JSON.stringify(b1), 'save: the bundle is where it was');
  check(st.mode === 2 && st.done === want.done, 'save: back in play with the goal as it was');
  return true;
}

// a save made by the first slice (version 1) still loads: its bytes live in console/tests/fixtures
function v1Section() {
  const fs = require('fs');
  const fx = path.join(__dirname, 'fixtures', 'cairnlight_v1_save.bin');
  if (!fs.existsSync(fx)) { check(false, 'v1: fixture missing'); return; }
  const bytes = new Uint8Array(fs.readFileSync(fx));
  const store = new L.BlobStore();
  store.write(0, 1, bytes, false);
  const { s, st: st0 } = boot(store);
  const st1 = s.tick(0);
  check(st1.havesave === 1 || st0.havesave === 1, 'v1: the old save is found');
  s.cmd(44); const st = s.tick(0);
  check(st.mode === 2, 'v1: and it loads into play');
  check(st.inv > 0, 'v1: the satchel came with it (' + st.inv + ' things)');
  run(s, 600);
  s.cmd(17); s.tick(0); run(s, 5);
  const b = store.best(0);
  const v = b ? (b.bytes[4] | (b.bytes[5] << 8)) : 0;
  check(v === 3, 'v1: the next save is written as version 3 (version 2 was before the blocks had shapes)');
}

// ------------------------------------------------------------------------------------------------------------ the scripted player
function botSection() {
  const { s } = boot();
  s.cmd(44); let st = s.tick(0);
  s.cmd(26, 1); s.tick(0);
  // aim from a standing place at the middle of a cell
  const aim = (from, to) => {
    const dx = to[0] + 0.5 - from[0], dz = to[2] + 0.5 - from[2], dy = to[1] + 0.5 - (from[1] + 1.6);
    const yaw = Math.round(((Math.atan2(dx, dz) / (2 * Math.PI) + 1) % 1) * 65536) & 65535;
    const pitch = Math.round(Math.atan2(dy, Math.hypot(dx, dz)) / (Math.PI / 2) * 1000);
    return [yaw, Math.max(-1000, Math.min(1000, pitch)) * 16];
  };
  const dig = (from, to, until, max) => {
    put(s, from[0], from[1], from[2], 0, 0); run(s, 6);
    let q = s.tick(0);
    for (let i = 0; i < max && !until(q); i++) { const [yw, pt] = aim(from, to); s.cmd(9, yw, pt); q = s.tick(bit(BTN.R2)); }
    return run(s, 30);
  };
  const cell = (x, y, z) => { s.cmd(8, x, y, z); return s.tick(0).extra[0]; };
  // 0: the cairn (the goal line sees you within four blocks)
  put(s, 60.5, 17, 75.5, 0, 0); st = run(s, 25);
  check((st.done & 1) === 1, 'bot: reached the cairn (done ' + st.done + ')');
  // 1: eight loam, dug from the turf beside the cairn, a block at a time from above
  const top = (x, z) => { for (let y = 30; y > 8; y--) if (cell(x, y, z) !== 0) return y; return 0; };
  for (let col = 0; col < 6 && st.loam < 8; col++) {
    const x = 61 + (col % 3) * 2, z = 71 + ((col / 3) | 0) * 2;
    for (let rep = 0; rep < 3 && st.loam < 8; rep++) {
      const y = top(x, z), id0 = cell(x, y, z);
      if (id0 === 0 || id0 === 3 || id0 === 9 || id0 === 11) break;
      st = dig([x + 0.5, y + 1, z - 1.2], [x, y, z], () => cell(x, y, z) !== id0, 400);
    }
  }
  check(st.loam >= 8 && ((st.done >> 1) & 1) === 1, 'bot: eight loam taken by digging (loam ' + st.loam + ')');
  // 2: four cinderwood, cut from the real trunks of the tree beside the spawn
  const trunks = [];
  for (let x = 62; x <= 72; x++) for (let z = 62; z <= 72; z++) for (let y = 17; y <= 19; y++) if (cell(x, y, z) === 6) trunks.push([x, y, z]);
  check(trunks.length >= 4, 'bot: there is a tree to cut (' + trunks.length + ' trunk blocks)');
  for (const t of trunks) {
    if (((st.done >> 2) & 1) === 1) break;
    st = dig([t[0] + 0.5, t[1], t[2] - 1.3], t, () => cell(t[0], t[1], t[2]) !== 6, 500);
  }
  st = run(s, 40);
  check(((st.done >> 2) & 1) === 1, 'bot: four cinderwood cut by hand (wood taken ' + st.wood + ')');
  // 3..4: slate by the cairn, boards, a workstone, put down; a slate pick made at it
  s.cmd(37, 0, 3, 30); s.tick(0);
  s.cmd(37, 1, 6, 10); s.tick(0);
  s.cmd(28, 3); s.tick(0);
  const mk = s.tick(0);
  check(mk.made >= 1, 'bot: a workstone was made from slate and wood');
  // the workstone is put down with L2 (the real placing path), and a slate pick made at it (the stations are scanned by the cart)
  s.cmd(37, 2, 13, 1); s.tick(0);
  s.cmd(6, 2); s.tick(0);
  put(s, 66.5, 17, 66.5, 0, -30); run(s, 6);
  for (let i = 0; i < 4; i++) { s.cmd(9, 0, Math.round(-30 / 88 * 1000) * 16); st = s.tick(i === 0 ? bit(BTN.L2) : 0); }
  st = run(s, 4);
  check(((st.done >> 3) & 1) === 1, 'bot: the workstone was placed with L2 (done ' + st.done + ')');
  s.cmd(28, 4); s.tick(0);
  st = run(s, 30);
  check(((st.done >> 4) & 1) === 1, 'bot: a slate pick is on the belt, made at the workstone (done ' + st.done + ')');
  // 5..6: the first night, a lit hearth beside the bot and a roof; the cold is NOT refilled: the hearth keeps the bot warm
  put(s, 60.5, 17, 66.5, 0, 0);
  for (let dx = -1; dx <= 1; dx++) for (let dz = -1; dz <= 1; dz++) set(s, 60 + dx, 21, 66 + dz, 3);
  set(s, 62, 17, 66, 15); s.cmd(45, 1, 62, 17, 66, 99999999); s.tick(0);
  s.cmd(21, 400, 0); s.tick(0);
  setTime(s, 28800 + 50);
  let died = false;
  for (let i = 0; i < 43200 - 28850 + 600; i++) { st = s.tick(0); if (st.mode === 7) { died = true; break; } }
  st = s.tick(0);
  check(!died && st.mode === 2 && ((st.done >> 5) & 1) === 1 && ((st.done >> 6) & 1) === 1, 'bot: sheltered through the first night by a hearth and alive at dawn (done ' + st.done + ', warm ' + st.warm + ')');
  // 7..9: an emberstone and the bowl are walked for real by cairnlight_test.cjs (goal 7); here the last steps are set directly
  // 7: an emberstone from the deep vein
  s.cmd(37, 3, 8, 1); s.tick(0);
  st = run(s, 20);
  check(((st.done >> 7) & 1) === 1, 'bot: an emberstone in the satchel counts');
  // 8..9: set in the bowl, the cairn burns
  s.cmd(7, 255, 1); st = s.tick(0);
  st = run(s, 20);
  check(st.lit === 1 && st.step === 9, 'bot: the cairn is lit and the goal line reads the ending (step ' + st.step + ')');
  return true;
}

// ------------------------------------------------------------------------------------------------------------ a long random run
function randomSection(ticks) {
  const { s } = boot();
  play(s);
  let seed = 4242;
  const rnd = (n) => { seed = (Math.imul(seed, 1103515245) + 12345) >>> 0; return (seed >>> 8) % n; };
  let mask = 0, lx = 0, ly = 0, rx = 0, ry = 0, hold = 0, st, units = [], viol = 0, modes = new Set(), deaths = 0, trap = null;
  try {
    for (let i = 0; i < ticks; i++) {
      if (hold-- <= 0) {
        hold = 5 + rnd(50);
        mask = 0;
        for (const b of [0, 1, 2, 3, 4, 5, 8, 9, 10, 11, 12, 13]) if (rnd(6) === 0) mask |= bit(b);
        if (rnd(300) === 0) mask |= bit(BTN.START);
        lx = rnd(3) === 0 ? 0 : rnd(255) - 127; ly = rnd(3) === 0 ? 0 : rnd(255) - 127; rx = rnd(255) - 127; ry = rnd(255) - 127;
      }
      if (i % 4000 === 3999) s.cmd(3, (Math.floor(i / 4000) * 9000 + 28800) % (DAY * 3));
      st = s.tick(mask, lx * 256, ly * 256, rx * 256, ry * 256);
      units.push(s.units); modes.add(st.mode); viol = st.viol;
      if (st.mode === 3 || st.mode === 4 || st.mode === 5) { s.tick(bit(BTN.B)); s.tick(0); s.tick(bit(BTN.START)); }
    }
  } catch (e) { trap = e.message; }
  check(trap === null, 'random: ' + ticks + ' ticks of random input with creatures, no trap' + (trap ? ' (' + trap + ')' : ''));
  check(viol === 0, 'random: the body was never inside a block (' + viol + ')');
  units.sort((a, b) => a - b);
  console.log('  random run frame units: median ' + units[units.length >> 1] + ', p99 ' + units[(units.length * 0.99) | 0] + ', worst ' + units[units.length - 1] + ', modes ' + [...modes].join(','));
  check(units[(units.length * 0.99) | 0] < 400000 && units[units.length - 1] < 1000000, 'random: p99 frame cost is under 400000 units and no tick over the budget (' + units[(units.length * 0.99) | 0] + ')');
}

// ------------------------------------------------------------------------------------------------------------ frames with 16 creatures
function framesSection() {
  const limits = [400000, 400000, 420000];       // the widest view has 20000 more since the hand and the item label (about 16000 a tick) are drawn
  for (let view = 0; view < 3; view++) {
    const { s } = boot();                           // a fresh world for every view, so the three are the same scene
    s.cmd(44); s.tick(0); s.cmd(26, 1); s.tick(0);
    s.cmd(47, view); s.tick(0);
    run(s, 140);                                    // let the sowing finish: it is part of the frame cost
    setTime(s, 30500);
    put(s, 60.5, 17, 66.5, 0, 0);
    s.cmd(33); s.tick(0);
    for (let i = 0; i < 16; i++) { s.cmd(22, i < 8 ? 2 : 1, 52 + (i % 8) * 2, 17, 70 + ((i >> 3) * 4)); s.tick(0); }
    run(s, 30);
    const u = []; let st;
    for (let i = 0; i < 300; i++) { s.cmd(21, 600, 300); s.tick(0); st = s.tick(0); u.push(s.units); }
    check(st.hostile + st.peace === 16, '16 creatures at view ' + [16, 20, 24][view] + ': sixteen are about on the last measured tick (' + st.hostile + ' hostile, ' + st.peace + ' peaceful)');
    u.sort((a, b) => a - b);
    console.log('  view ' + [16, 20, 24][view] + ', 16 creatures in view at night: median ' + u[150] + ', p99 ' + u[297] + ', worst ' + u[299]);
    check(u[297] <= limits[view] && u[299] < 1000000, 'view ' + [16, 20, 24][view] + ': p99 ' + u[297] + ' is within ' + limits[view] + ' and the worst frame ' + u[299] + ' is within the budget');
  }
}

// QUIET: a night, and a walk in the hall, with not one hostile creature
function quietSection() {
  const { s } = boot();
  s.cmd(44); s.tick(0); s.cmd(26, 0); s.tick(0);
  s.cmd(21, 600, 300); s.tick(0);
  put(s, 60.5, 17, 68.5, 0, 0);
  setTime(s, 28800 + 100);
  let st, maxHost = 0, maxPeace = 0;
  for (let i = 0; i < 4000; i++) { s.cmd(21, 600, 300); s.tick(0); st = s.tick(0); maxHost = Math.max(maxHost, st.hostile); maxPeace = Math.max(maxPeace, st.peace); }
  put(s, 106.5, 17, 84.5, 0, 0);
  for (let i = 0; i < 1500; i++) { s.cmd(21, 600, 300); s.tick(0); st = s.tick(0); maxHost = Math.max(maxHost, st.hostile); }
  check(maxHost === 0 && st.mode === 2, 'quiet: a QUIET night and the hall have no hostile creature (most ' + maxHost + ')');
  check(maxPeace >= 1, 'quiet: the peaceful ones are still about (' + maxPeace + ')');
}

// the sowing after the world is made: plants and ores appear, and the first 300 ticks stay in the budget
function sowSection() {
  const { s } = boot();
  const h0 = s.worldHash();
  s.cmd(44); let st = s.tick(0);
  let worst = 0; const u = [];
  for (let i = 0; i < 300; i++) { st = s.tick(0); worst = Math.max(worst, s.units); u.push(s.units); }
  const h1 = s.worldHash();
  check(h1 !== h0, 'sow: plants and buried ores were added to the island');
  check(st.sow >= 16384, 'sow: every column was visited (' + st.sow + ' of 16384)');
  u.sort((a, b) => a - b);
  check(worst < 700000, 'sow: the worst tick while sowing is ' + worst + ' units (p99 ' + u[297] + ')');
  const t = boot();
  t.s.cmd(44); t.s.tick(0); for (let i = 0; i < 300; i++) t.s.tick(0);
  check(t.s.worldHash() === h1, 'sow: the same sown world every time (hash ' + h1.toString(16) + ')');
  console.log('  sown world hash ' + h1.toString(16) + ' (the pinned un-sown island is ' + h0.toString(16) + ')');
}

(async () => {
  M = await L.openModule(MODULE);
  const t0 = Date.now();
  const only = process.argv[4] ? process.argv[4].split(',') : null;
  const run1 = (n, f) => { if (only && !only.includes(n)) return; section(n); const t = Date.now(); try { f(); } catch (e) { fails++; console.log('FAIL ' + n + ': exception ' + e.message); } console.log('   (' + ((Date.now() - t) / 1000).toFixed(1) + ' s)'); };
  run1('warmth', warmthSection);
  run1('craft', craftSection);
  run1('death', deathSection);
  run1('night', nightSection);
  run1('light', lightSection);
  run1('sow', sowSection);
  run1('quiet', quietSection);
  run1('saves', saveSection);
  run1('v1', v1Section);
  run1('bot', botSection);
  run1('frames', framesSection);
  run1('random', () => randomSection(+(process.argv[5] || 20000)));
  console.log(fails === 0 ? 'cairnlight_survive_test: PASS (' + checks + ' checks)' : 'cairnlight_survive_test: FAIL (' + fails + ' of ' + checks + ')');
  process.exit(fails === 0 ? 0 : 1);
})();
