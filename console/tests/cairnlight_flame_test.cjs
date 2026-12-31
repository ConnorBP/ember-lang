#!/usr/bin/env node
// cairnlight_flame_test.cjs <REPO> <module.js> [--quick]
// THE LONG LAND, "where do I find my second flame?" (the first question of its first player). A bot with the console's buttons and sticks plays the first minutes as newcomers do: the one who goes
// straight, the one who looks into the hut, the one who wanders off, the one whose pot dies on the way, the one who dies, the one who comes back the next day, one on the D-pad alone. The cart reads its own
// screen every second (cairnlight_reader.cjs), and whenever the pot is empty and no emberstone is in the satchel the words must name a way to a flame that is true: which place, how far, which way, a mark over it.
// Then the bot does what the screen says and nothing else, and has its flame. Also: the flame that leaps back into the pot, the emberstone and the bowl, the cave of the three old worlds, the bucket, and
// what the make page says of a thing one does not have. CONTROLS: the text of before fails. ASCII only. Prints "cairnlight_flame_test: PASS".
'use strict';
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const { Bot, Host, BTN, bit } = require('./cairnlight_bot.cjs');
const { readable, parse } = require('./cairnlight_reader.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const { K, CART, mutate, firstFire, toTop, light, openCrate, way, inv, block, die } = require('./cairnlight_first_test.cjs');
const QUICK = process.argv.includes('--quick'), ONLY = process.env.FLAME_ONLY ? process.env.FLAME_ONLY.split(',') : null;
let M, fails = 0, checks = 0; const t0 = Date.now();
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const EVERY = 60;          // ticks between two readings
const OPS = `
    if (op == 600) { fi_ps = FP_EMPTY; g_pot = 0; fi_pt_n = 0; fi_gdirty = 1; }
    if (op == 601) { cursor(0 - 400, 0); text("MISSING "); let e601: i64 = item_name(load(51)); text(": "); tracen(item_source(load(51)) + 400); tracen(item_source(load(51)) - e601); }
    if (op == 602) { for (let mut r602: i64 = 0; r602 < NREC; r602 += 1) { if (rec_here(r602)) { for (let mut j602: i64 = 0; j602 < 3; j602 += 1) { if (rec(r602, 3 + 2 * j602) != 0) { tracen(rec(r602, 3 + 2 * j602)); } } } } }
    if (op == 606) { hint_show(H_HURT); }
`;

// ---- what the screen says ----
const DIRS = ['NORTH', 'NORTH-EAST', 'EAST', 'SOUTH-EAST', 'SOUTH', 'SOUTH-WEST', 'WEST', 'NORTH-WEST'];
const sector = (dx, dz) => ((Math.atan2(dx, -dz) / (2 * Math.PI)) * 8 + 8) % 8;          // 0 north, 2 east
const rightWay = (w, dx, dz) => { let e = Math.abs(sector(dx, dz) - DIRS.indexOf(w)); e = Math.min(e, 8 - e); return DIRS.includes(w) && e < 1; };
const needs = (r) => r.mode === 2 && r.n > 0 && r.ps === 0 && r.stones === 0;
// '' when this reading names a true way to a flame, else what is wrong with it. opened: the huts whose crate this player has emptied
function wrong(r, opened) {
  const far = (p) => Math.hypot(p.x - r.x, p.z - r.z); const places = [...r.fires.map((f) => Object.assign({ hut: false }, f)), ...r.huts.filter((h) => !opened.has(h.i)).map((h) => Object.assign({ hut: true }, h))].map((p) => Object.assign(p, { d: far(p) }));
  const [a, b] = r.goal, said = '"' + a + ' / ' + b + '"'; let m;
  const fire = places.filter((p) => !p.hut).sort((p, q) => p.d - q.d)[0];
  if (/^FILL YOUR POT AT THE FIRE: \S+$/.test(a) || /^FILL YOUR POT AGAIN AT THE FIRE: \S+$/.test(b)) return fire.d < 15 ? '' : 'FILL at ' + fire.d.toFixed(0) + ' blocks from a fire ' + said;
  if (/A FIRE IS ABOVE/.test(a)) return !/^UP THE STAIR/.test(b) ? 'no way up ' + said : (fire.d > 15 || r.y >= fire.y ? 'no fire is above ' + said : '');
  if (r.night >= 2 && /DIG IN$|SAFE IN HERE/.test(a)) return Math.min(...places.filter((q) => !q.hut).map((q) => q.d)) > 255 || /SAFE/.test(a) ? '' : 'a flame lies near enough for the night ' + said;      // (by night nobody is sent 300 blocks through the cold for it, nor for a cold hut's stone)
  if (!/POT IS EMPTY/.test(a)) return 'no word of a flame ' + said;
  let p;
  if (/^IN THE HUT'S CRATE\. OPEN IT: \S+$/.test(b)) { p = places.filter((q) => q.hut).sort((q, s) => q.d - s.d)[0]; return p && p.d < 10 ? '' : 'no hut here ' + said; }
  if ((m = /^YOU WALK AWAY\. TURN ROUND: (\S+)$/.exec(b))) { p = places.find((q) => rightWay(m[1], q.x - r.x, q.z - r.z)); return p ? '' : 'nothing lies ' + m[1]; }
  if (!(m = /^(A FIRE BURNS|IN A HUT,) (\d+) BLOCKS? (\S+)$/.exec(b))) return 'no way to it ' + said;
  p = places.filter((q) => q.hut === (m[1] !== 'A FIRE BURNS')).sort((q, s) => q.d - s.d)[0];
  if (!p || Math.abs(p.d - +m[2]) > 6) return 'the distance is not true: ' + (p ? p.d.toFixed(0) : 'none') + ' ' + said;
  if (p.d > 8 && !rightWay(m[3], p.x - r.x, p.z - r.z)) return 'the direction is not true ' + said;
  const best = Math.min(...places.map((q) => q.d)); if (r.night < 8 && p.d > best + 6) return 'a nearer place is not named: ' + best.toFixed(0) + ' ' + said;
  if (!r.marks.some((k) => k.c === K.C_FLAME && Math.abs(k.x - p.x) <= 1 && Math.abs(k.z - p.z) <= 1)) return 'no mark over it ' + said;
  return '';
}

// ---- a newcomer: a bot whose screen is read ----
class Newcomer {
  constructor(src, o) { this.o = o || {}; this.every = this.o.every || EVERY; this.src = readable(src, this.every); this.b = new Bot(M, new Host(), K); this.runs = []; this.opens = []; if (this.o.dpad) this.b.dpad = true; }
  async boot(seed) { await this.b.boot(this.src, { seed, ops: OPS + (this.o.ops || ''), world: this.o.world }); this.runs.push(this.b.s.other); }
  readings() { return this.runs.flatMap((log, run) => parse(log).map((r) => Object.assign(r, { run }))); }
  open(i) { const l = parse(this.b.s.other); this.opens.push({ i, run: this.runs.length - 1, t: l[l.length - 1].t }); }          // the crate of hut i is empty from now on
  opened(r) { return new Set(this.opens.filter((o) => o.run < r.run || (o.run === r.run && o.t < r.t)).map((o) => o.i)); }
  async now() { await this.b.idle(this.every + 1); const l = parse(this.b.s.other); return l[l.length - 1]; }
  // up to the burning bowl of home
  async first(seed) {
    await this.boot(seed === undefined ? 42 : seed); const R = this.R = {}; this.b.maxUnits = 0;
    const ok = (await firstFire(this.b, R)) && (await toTop(this.b, R.home)) === 'ok' && (await light(this.b, R.home, 'pot')) === 1;
    R.lit = this.b.ticks; if (!ok) R.why = R.why || 'the bowl was not lit'; return ok;
  }
  async look() { for (const [x, z] of [[0, -1], [1, 0], [0, 1], [-1, 0]]) { await this.b.look(this.b.yawTo(x, z), 0); await this.b.idle(50); } }          // round about, at the smokes
  async walk(dx, dz, max) { const h = this.R.home; return this.b.go((x, y, z) => Math.hypot(x - h.x - dx, z - h.z - dz) < 10, h.x + dx, h.z + dz, { max: max || 4000, swim: true, limit: 25000 }); }
  async empty() { await this.b.cmd(600); await this.b.idle(12); }
  // the next day: saved, the program ended and begun again
  async nextDay() {
    const b = this.b; await b.press(BTN.START, 3); await b.press(BTN.B, 3); await b.flush(); for (let i = 0; i < 24; i++) b.host.saves.set(i, M.HEAP32[(M._ec_saves() >> 2) + i]);
    await this.boot(); await b.toTitle(); await b.press(BTN.A, 40); b.tiles.clear();
  }
  // does what the screen says and nothing else, until there is a flame in the pot or an emberstone in the satchel
  async obey() {
    const b = this.b, seen = [];
    for (let k = 0; k < 40; k++) {
      const r = await this.now(); if (r.ps === 1 || r.stones > 0) return { ok: true, seen, r };
      const s = r.goal.join(' / '); if (seen[seen.length - 1] !== s) seen.push(s);
      const near = (l) => l.slice().sort((p, q) => Math.hypot(p.x - r.x, p.z - r.z) - Math.hypot(q.x - r.x, q.z - r.z))[0];
      if (/UP THE STAIR|FILL YOUR POT/.test(s)) { const f = near(r.fires); const h = { x: f.x, y: f.y, z: f.z, foot: f.y - K.LL_BOWL }; const u = await toTop(b, h); if (u !== 'ok') return { ok: false, seen, why: 'up the stair: ' + u + ' ' + b.why }; await b.lookAt(h.x + 0.5, h.y + 0.5, h.z + 0.6); await b.press(BTN.L2, 3); continue; }
      if (/OPEN IT/.test(s)) { const h = near(r.huts); const u = await openCrate(b, h.x, h.y, h.z); this.open(h.i); if (u !== 'ok') return { ok: false, seen, why: 'the crate: ' + u }; continue; }
      const m = r.marks.find((q) => q.c === K.C_FLAME); if (!m) return { ok: false, seen, why: 'no mark in the colour of flames' };
      const u = await b.go((x, y, z) => Math.abs(x - m.x) + Math.abs(z - m.z) <= 6, m.x, m.z, { max: 9000, swim: true, limit: 25000 }); if (u !== 'ok') return { ok: false, seen, why: 'to the mark: ' + u + ' ' + b.why };
    }
    return { ok: false, seen, why: 'too long' };
  }
}
// every reading of a player that had no flame: how many, what was wrong
function judge(n) { const l = n.readings().filter(needs), bad = []; for (const r of l) { const w = wrong(r, n.opened(r)); if (w) bad.push(Math.round(r.t / 60) + ' s at ' + [r.x, r.y, r.z] + ': ' + w); } return { asked: l.length, bad }; }
const told = (n, what, least) => { const j = judge(n); return check(j.asked >= least && !j.bad.length, what + ': ' + j.asked + ' seconds with an empty pot and no emberstone, and in each the screen names a way to a flame' + (j.bad.length ? ' NOT in ' + j.bad.length + ': ' + j.bad.slice(0, 3).join(' | ') : '')); };
const says = (n, re) => n.readings().filter((r) => re.test(r.all));

async function playersSection() {
  section('six newcomers');
  // 1: he goes straight. The flame leaps back into the pot, he looks at the smokes, climbs down, opens the crate, walks to the Rime, and his first flame is still alive there
  let n = new Newcomer(CART), b = n.b, ok = await n.first(); check(ok, 'the first fire burns (' + (n.R.why || 'at ' + Math.round((n.R.lit - n.R.t0) / 60) + ' s') + ')'); let s = await b.state();
  check(s.ps === 1 && s.pot === K.FI_POT_MAX, 'the one who goes straight: the first bowl gives a flame back, the pot is full again (' + [s.ps, s.pot] + ')');
  await b.idle(240); check(says(n, /A FLAME LEAPS BACK INTO YOUR POT.*ANY FIRE THAT BURNS FILLS IT AGAIN/).length > 0, 'and the screen says where it came from, and that any fire has more');
  await n.look(); s = await b.state(); check(s.pot === K.FI_POT_MAX, 'looking round from the tower costs nothing of it: beside the fire it does not burn down');
  ok = await way(b, n.R, 'rime', 'pot'); check(ok && n.R.potLeft > 0, 'straight to the Rime: the second fire burns, lit with the flame that leapt back (' + (n.R.why || Math.round(n.R.potLeft / 60) + ' s of it were left') + ')');
  await b.idle(1200); check(says(n, /TWO FIRES\..*FILL YOUR POT AGAIN AT THE FIRE/).length > 0, 'beside the second fire: TWO FIRES, and how the pot is filled again'); told(n, 'beside the second fire', 15);
  // 2: he looks into the hut on the way
  if (!QUICK) {
    n = new Newcomer(CART); b = n.b; await n.first(); await n.look(); await n.walk(0, -60); await b.setPot(); const h = await b.hut(1); let o = await openCrate(b, h.x, h.y, h.z); n.open(1);
    check(o === 'ok' && (await inv(b, K.B_STONE)) === 1, 'the one who looks into the hut has an emberstone (' + o + ')'); await b.idle(900);
    const l = says(n, /EMBERSTONE: A FLAME THAT STAYS\..*SET IT IN A COLD BOWL/); check(l.length > 0, 'and is told once what it is for');
    check(/^SET THE EMBERSTONE IN THE NEXT BOWL$/.test((await n.now()).goal[0]), 'the goal says where it belongs ("' + (await n.now()).goal.join(' / ') + '")');
  }
  // 3: he wanders off, over hills and through water, until the pot is empty, and on
  n = new Newcomer(CART); b = n.b; await n.first(); await n.look();
  for (const [x, z] of QUICK ? [[70, -60], [150, 20]] : [[60, -60], [140, -80], [200, 0], [120, 90], [-60, 130], [-200, 60]]) await n.walk(x, z);
  await b.idle(9100); check((await b.state()).ps === 0, 'the one who wanders off stands somewhere with an empty pot');
  let o = await n.obey(); check(o.ok, 'he does what the screen says, nothing else, and has a flame (' + o.seen.join(' -> ') + (o.ok ? '' : ' BUT ' + o.why) + ')'); told(n, 'the one who wanders off', 20);
  // 4: his pot dies on the way: he runs into a river with it
  n = new Newcomer(CART); b = n.b; await n.first(); await n.walk(0, -70); await n.empty(); await b.idle(300); await n.walk(0, -160); await b.idle(200);
  o = await n.obey(); check(o.ok, 'the one whose pot is empty on the way to the Rime does what the screen says and has a flame (' + o.seen.join(' -> ') + (o.ok ? '' : ' BUT ' + o.why) + ')'); told(n, 'the one whose pot dies on the way', 8);
  // 5: he dies on the way, his pot was empty
  n = new Newcomer(CART); b = n.b; await n.first(); await n.walk(60, -70); await n.empty(); await b.idle(300); await die(b); s = await b.state();
  check(s.ps === 1 && s.pot > 8500, 'the one who dies wakes before the last tower, and its fire gives a flame again (' + [s.ps, s.pot] + ')'); await b.idle(300); check(says(n, /A FLAME LEAPS BACK INTO YOUR POT/).some((r) => r.t * 1 > 0 && r.y < n.R.home.y - 5), 'and the screen says so');
  told(n, 'the one who dies', 3);
  // 6: he comes back the next day: saved with an empty pot, in the middle of the way
  n = new Newcomer(CART); b = n.b; await n.first(); await n.walk(-70, 40); await n.empty(); await n.nextDay(); await b.idle(300); s = await b.state();
  check(s.n === 1 && s.ps === 0, 'the one who comes back the next day stands where he left, the pot empty'); o = await n.obey();
  check(o.ok, 'and the first screen he sees leads him to a flame (' + o.seen.join(' -> ') + (o.ok ? '' : ' BUT ' + o.why) + ')'); told(n, 'the next day', 5);
  // and one who leaves while the flame still flies
  n = new Newcomer(CART); await n.first(); await n.nextDay(); s = await n.b.state(); check(s.n === 1 && s.ps === 1 && s.pot > 8900, 'left while the flame was leaping: it is in the pot when he comes back (' + [s.ps, s.pot] + ')');
}
async function dpadSection() {
  section('the D-pad alone');
  const n = new Newcomer(CART, { dpad: true }), b = n.b; check(await n.first(), 'on the D-pad alone the first fire burns'); await n.walk(-12, -30); await n.empty(); const o = await n.obey(), r = n.readings();
  check(o.ok, 'and with an empty pot the words lead to a flame (' + o.seen.join(' -> ') + (o.ok ? '' : ' BUT ' + o.why) + ')'); told(n, 'the D-pad', 3);
  check(r.some((q) => /(FILL YOUR POT AT THE FIRE|FILL IT ON TOP): B$/m.test(q.lines.map((l) => l.s).join('\n'))) && !r.some((q) => /L2/.test(q.all)), 'they name the button of this pad, B');
}

// ---- anywhere on the land, by day and by night: the words are true ----
async function anywhereSection() {
  section('anywhere');
  const run = async (src, seeds, places) => {
    const bad = []; let asked = 0, dug = 0; const kinds = new Set();
    for (const seed of seeds) {
      const n = new Newcomer(src), b = n.b; await n.boot(seed); await b.toTitle(); await b.press(BTN.A, 5); await b.cmd(88); await b.cmd(152, 0, 0); await b.idle(140); await b.cmd(147, 0, 1); await n.empty(); const h = await b.bowl(0, 0);
      let q = seed * 7919 + 1; const rnd = (m) => { q = (q * 1103515245 + 12345) & 0x7fffffff; return (q >> 8) % m; };
      for (let i = 0; i < places; i++) {
        const far = [40, 120, 300, 700, 2500][i % 5], x = h.x + rnd(2 * far) - far, z = h.z + rnd(2 * far) - far; await b.cmd(41); await b.cmd(21, 600, 300); await b.cmd(3, i % 3 === 2 ? 30000 : 9000);
        for (let k = 0; k < 500; k++) { await b.cmd(120, x, 58, z, 0, 0); if (k > 4 && M._ec_vox_info(9) >= 64) break; }
        const top = (await b.cmd(121, x, z))[2]; await b.cmd(120, x, top + 1, z, rnd(65536), 0); await b.cmd(600); await b.idle(14); const r = await n.now(); if (!needs(r)) continue;
        asked++; kinds.add(r.goal[1].replace(/[0-9]+.*/, '')); const w = wrong(r, new Set()); if (!w && /DIG IN$|SAFE IN HERE/.test(r.goal[0])) dug++; if (w) bad.push('seed ' + seed + ' at ' + [r.x, r.y, r.z] + ': ' + w);
      }
    }
    return { asked, bad, dug, kinds: [...kinds] };
  };
  const r = await run(CART, QUICK ? [42] : [42, 7, 1234], QUICK ? 15 : 30);
  check(r.asked >= (QUICK ? 12 : 75) && !r.bad.length, 'at ' + r.asked + ' places up to 2,500 blocks from home, by day and by night, the nearest flame is named with its true distance, its direction and a mark (' + r.kinds.join(' | ') + ')' + (r.bad.length ? ' NOT: ' + r.bad.slice(0, 4).join(' | ') : ''));
  const old = mutate(CART, 'else if (fi_fs != FS_NONE && fi_gfill == 0 && !nt_first_word() && !(', 'else if (false && !('); const c = await run(old, [42], 10);
  control(c.bad.length + c.dug === c.asked && c.bad.length > 5, 'the text of before: the line names the next tower to one with an empty pot (' + c.bad.length + ' of ' + c.asked + ', by night ' + c.dug + ' told to dig in, the first ' + (c.bad[0] || '') + ')');
  const c2 = await run(mutate(CART, 'else if (fi_list_near()) {', 'else if (false) {'), [42], 15); control(c2.bad.length > 0, 'no fire within the 25 marches: nothing is named (' + c2.bad.length + ' of ' + c2.asked + ')');
}

// ---- the emberstone and the bowl; what a hut remembers ----
async function stoneSection() {
  section('the emberstone, the huts');
  const bowl = async (src) => {          // at the Rime's cold bowl with boards in the hand and the stone in the satchel: USE
    const n = new Newcomer(src), b = n.b; await n.boot(42); await b.toTitle(); await b.press(BTN.A, 5); await b.cmd(88); await b.cmd(152, 0, 0); await b.idle(140); await n.empty(); const h = await b.bowl(0, -1);
    for (let k = 0; k < 500; k++) { await b.cmd(120, h.x, h.foot + 12, h.z + 1, 0, 0); if (k > 4 && M._ec_vox_info(9) >= 64) break; }
    await b.cmd(4, 0, K.B_BOARDS, 9); await b.cmd(4, 11, K.B_STONE, 1); await b.cmd(6, 0); await b.cmd(21, 600, 300); await b.idle(20); await b.lookAt(h.x + 0.5, h.y + 0.02, h.z + 0.62); const r = await n.now(); await b.press(BTN.L2, 6); const s = await b.state();
    return { said: r.all, n: s.n, bowl: await block(b, h.x, h.y, h.z), boards: await inv(b, K.B_BOARDS), stones: await inv(b, K.B_STONE) };
  };
  let r = await bowl(CART); check(/POINT AT THE BOWL: L2/.test(r.said) && /L2: SET THE EMBERSTONE/.test(r.said) && r.n === 2 && r.bowl === K.B_FIRE && r.boards === 9 && r.stones === 0, 'boards in the hand, the emberstone in the satchel: the picture says L2: SET THE EMBERSTONE, and L2 does it: the bowl burns (' + JSON.stringify([r.n, r.bowl, r.boards, r.stones]) + ')');
  r = await bowl(mutate(CART, 'return fi_set_stone(b);', 'return false;')); control(r.n === 1 && r.boards === 8, 'the button puts the boards into the bowl (' + JSON.stringify([r.n, r.bowl, r.boards]) + ')');
  // the hut's crate dug up instead of opened: the emberstone is not lost. A crate of one's own that is dug gives itself and no more
  const dug = async (src) => {
    const n = new Newcomer(src), b = n.b; await n.boot(42); await b.toTitle(); await b.press(BTN.A, 5); await b.cmd(88); await b.cmd(152, 0, 0); await b.idle(140); await n.empty(); const h = await b.hut(1);
    for (let k = 0; k < 500; k++) { await b.cmd(120, h.x, h.y, h.z - 2, 0, 0); if (k > 4 && M._ec_vox_info(9) >= 64) break; } await b.idle(20); await b.dig(h.x, h.y, h.z, 400); await b.idle(60); const st = await inv(b, K.B_STONE);
    for (let i = 0; i < 24; i++) await b.cmd(4, i, 0, 0); await b.cmd(4, 0, K.B_CRATE, 1); await b.cmd(6, 0); await b.lookAt(h.x + 0.5, h.y + 0.02, h.z + 0.5); await b.press(BTN.L2, 12); const own = (await block(b, h.x, h.y, h.z)) === K.B_CRATE; await b.dig(h.x, h.y, h.z, 400); await b.idle(60);
    return { st, own, after: b.st.inv };
  };
  r = await dug(CART); check(r.st === 1 && r.own && r.after === 1, 'the hut\'s crate dug up gives what it holds, the emberstone too; one\'s own crate gives itself (' + JSON.stringify(r) + ')');
  r = await dug(mutate(CART, ' else if (!ll_cache_done(x, y, z)) { ll_cache_open(x, y, z); }', '')); control(r.st === 0, 'whoever digs the hut\'s crate loses the emberstone (' + JSON.stringify(r) + ')');
  // the pot left standing at home: near by it is named, and at another fire, too far for the land to know it, that fire gives a new one
  { const n = new Newcomer(CART), b = n.b; await n.boot(42); await b.toTitle(); await b.press(BTN.A, 5); await b.cmd(88); await b.cmd(152, 0, 0); await b.idle(200); await b.setPot(); const p = b.pot;
    await b.cmd(120, p.x - 30, 58, p.z, 0, 0); await b.idle(5); const y = (await b.cmd(121, p.x - 30, p.z))[2]; await b.cmd(120, p.x - 30, y + 1, p.z, 0, 0); const q = await n.now(); check(/^YOU LEFT YOUR POT BEHIND$/.test(q.goal[0]) && /^IT BURNS (29|30|31) BLOCKS EAST$/.test(q.goal[1]) && q.marks.some((k) => k.x === p.x && k.z === p.z), 'the pot left standing 30 blocks away is named and marked ("' + q.goal.join(' / ') + '")');
    const h = await b.bowl(-1, 0); for (let k = 0; k < 500; k++) { await b.cmd(120, h.x, h.foot + 12, h.z + 1, 0, 0); if (k > 4 && M._ec_vox_info(9) >= 64) break; } await b.cmd(152, -1, 0); await b.idle(500); await b.raw(0, 0, 20, 0, 0); await b.lookAt(h.x + 0.5, h.y + 0.5, h.z + 0.6); const f = await n.now(); await b.press(BTN.L2, 6); const s = await b.state();
    check(/^FILL YOUR POT AT THE FIRE: L2$/.test(f.goal[0]) && /L2: FILL THE POT/.test(f.all) && s.ps === 1 && s.pot > 8900, 'and a fire far from it gives a new one ("' + f.goal.join(' / ') + '", ' + [s.ps, s.pot] + ')'); }
  // at the foot of a cold tower the way to its bowl is said; and a blow is answered with free hands
  { const n = new Newcomer(CART), b = n.b; await n.boot(42); await b.toTitle(); await b.press(BTN.A, 5); await b.cmd(88); await b.cmd(152, 0, 0); await b.idle(200); const h = await b.bowl(-1, 0);
    for (let k = 0; k < 500; k++) { await b.cmd(120, h.x, h.foot + 1, h.z - 7, 0, 0); if (k > 4 && M._ec_vox_info(9) >= 64) break; } const q = await n.now();
    check(q.ps === 1 && /^INTO THE TOWER AND UP ITS STAIR$/.test(q.goal[1]), 'at the foot of the next tower: INTO THE TOWER AND UP ITS STAIR ("' + q.goal.join(' / ') + '")');
    await b.cmd(606); await b.idle(420); const l = says(n, /IT HIT YOU\. HIT BACK\. \/ SET THE POT DOWN\. AIM, HOLD (R2|A)/); check(l.length > 0, 'a blow while both hands hold the pot: the hint begins with the pot'); }
  // the pot in both hands, two steps from the water: the picture says what water does, and how the pot is set down; looking away from it, nothing
  const bank = async (src) => {
    const n = new Newcomer(src), b = n.b; await n.boot(42); await b.toTitle(); await b.press(BTN.A, 5); await b.cmd(88); await b.cmd(152, 0, 0); await b.idle(200); await b.raw(0, 0, 20, 0, 0); const c = await b.cell(), x = c.x, y = c.y + 6, z = c.z;
    for (let dz = -3; dz <= 5; dz++) for (let dx = -1; dx <= 1; dx++) { await b.cmd(16, x + dx, y - 2, z + dz, K.B_BRICKS); await b.cmd(16, x + dx, y - 1, z + dz, dz >= 2 && dx === 0 ? K.B_WATER : K.B_BRICKS); }
    await b.cmd(120, x, y, z, 0, 0); await b.idle(30); const at = (await n.now()).all; await b.look(32768, 0); const away = (await n.now()).all; return { at: /WATER PUTS THE FLAME OUT.*L2: SET THE POT DOWN/.test(at), away: /WATER PUTS/.test(away) };
  };
  r = await bank(CART); check(r.at && !r.away, 'before the water with the pot in both hands: WATER PUTS THE FLAME OUT, L2: SET THE POT DOWN; with the back to it nothing (' + JSON.stringify(r) + ')');
  r = await bank(mutate(CART, 'let wet: bool = g_ll_full <= 0 && fi_n > 0 && ll_water_ahead();', 'let wet: bool = false;')); control(!r.at, 'nobody says it');
  // a hut that was emptied is not named again, however far one is, and after a new start of the program neither
  const put = async (b, x, z) => { for (let k = 0; k < 500; k++) { await b.cmd(120, x, 58, z, 0, 0); if (k > 4 && M._ec_vox_info(9) >= 64) break; } const y = (await b.cmd(121, x, z))[2]; await b.cmd(120, x, y + 1, z, 0, 0); await b.idle(340); };          // (longer than TURN ROUND stands)
  const hut = async (src) => {
    const n = new Newcomer(src), b = n.b; await n.boot(42); await b.toTitle(); await b.press(BTN.A, 5); await b.cmd(88); await b.cmd(152, 0, 0); await b.idle(140); await n.empty(); const h = await b.hut(1);
    const go = (x, z) => put(b, x, z);
    await go(h.x, h.z - 95); const a = (await n.now()).goal[1]; await go(h.x, h.z - 4); await b.cmd(123, h.x, h.y, h.z); await b.cmd(4, 0, 0, 0); for (let i = 0; i < 24; i++) await b.cmd(4, i, 0, 0); await b.idle(20); await go(h.x, h.z - 95); const c = (await n.now()).goal[1]; await n.nextDay(); const d = (await n.now()).goal[1];
    return [a, c, d];
  };
  r = await hut(CART); check(/^IN A HUT, 9\d BLOCKS SOUTH$/.test(r[0]) && /^A FIRE BURNS/.test(r[1]) && /^A FIRE BURNS/.test(r[2]), 'a hut 95 blocks away is named while its crate is full, and when it is empty the fire, the next day as well (' + r.join(' | ') + ')');
  const c = await hut(mutate(CART, '| (g_ll_huts << 12)', '')); r = c; control(/^IN A HUT/.test(r[2]), 'the save forgets which huts are empty (' + r[2] + ')');
  // a save from before these bits: it loads, and a hut is named only where the land itself says that its crate is full
  const n = new Newcomer(mutate(CART, '| (g_ll_huts << 12) | (fi_hk << 15)', '')), b = n.b; await n.first(); const h = await b.hut(1); await put(b, h.x, h.z - 40); await n.empty(); await b.idle(20); n.src = readable(CART, EVERY); await n.nextDay(); await b.idle(100);
  const s = await b.state(), near = (await n.now()).goal[1]; await put(b, h.x, h.z - 95); const far = (await n.now()).goal[1];
  check(s.n === 1 && s.ps === 0 && /^IN A HUT, \d+ BLOCKS/.test(near) && /^A FIRE BURNS/.test(far), 'a save from before: loaded; a hut near by is named, one 95 blocks away is not (' + near + ' | ' + far + ')');
}

// ---- the three old worlds: the cave ----
async function islesSection() {
  section('the old worlds: where the emberstone is');
  const at = async (src, world, x, y, z, o) => {
    const n = new Newcomer(src, { world }), b = n.b; await n.boot(42); await b.toTitle(); await b.press(BTN.A, 5); await b.cmd(31); await b.cmd(88); await b.cmd(7, (o && o.done) || 127, 0); if (o && o.cairns) await b.cmd(63, o.cairns); await b.cmd(3, 50000); await b.cmd(1, x * 256 + 128, y * 256, z * 256 + 128, 0, 0); await b.idle(5);
    return n.now();
  };
  const MOUTH = { x: K.TUN_X0 - 1, z: K.MZ };
  for (const [w, name] of [[0, 'the small isle'], [1, 'the wide island']]) {
    let r = await at(CART, w, K.CX + 6, 26, K.CZ); const m = /^IT GLOWS IN A CAVE, (\d+) BLOCKS (\S+)$/.exec(r.goal[1]);
    check(r.goal[0] === 'FIND AN EMBERSTONE' && m && Math.abs(+m[1] - Math.hypot(MOUTH.x - r.x, MOUTH.z - r.z)) <= 2 && rightWay(m[2], MOUTH.x - r.x, MOUTH.z - r.z) && r.marks.some((k) => k.x === MOUTH.x && k.z === MOUTH.z), name + ': outside the words and the mark lead to the mouth of the cave (' + r.goal.join(' / ') + ')');
    r = await at(CART, w, K.TUN_X0 + 1, K.GROUND, K.MZ); check(/^GLOWING VEINS ARE EMBERSTONE: (R2|A)$/.test(r.goal[1]) && r.marks.some((k) => k.x === K.VEIN_NEAR_X && k.z === K.VEIN_NEAR_Z), name + ': in the cave they are about the veins, and the mark is on the nearest (' + r.goal[1] + ')');
  }
  let r = await at(CART, 1, K.CX + 6, 26, K.CZ, { cairns: 1 }); check(/^LIGHT THE OTHER CAIRNS 0\/3$/.test(r.goal[0]) && /^IT WANTS AN EMBERSTONE\. CAVE: EAST$/.test(r.goal[1]), 'the wide island, the first cairn lit, no emberstone left: the way to the next one (' + r.goal.join(' / ') + ')');
  r = await at(mutate(CART, 'if (!in_cave()) { return 4; }', ''), 0, K.CX + 6, 26, K.CZ); control(!r.marks.some((k) => k.x === MOUTH.x && k.z === MOUTH.z), 'the mark stands on a vein behind the rock');
}

// ---- the bucket, and where a thing comes from ----
async function makeSection() {
  section('the bucket and the make page');
  const make = async (src, dpad, world) => {
    const n = new Newcomer(src, { dpad, world }), b = n.b; await n.boot(42); await b.toTitle(); await b.press(BTN.A, 5); await b.cmd(88); await n.empty(); if (!dpad) await b.raw(0, 0, -40, 0, 0); await b.idle(5); const c = await b.cell();
    await b.cmd(4, 0, K.B_BOARDS, 4); await b.cmd(4, 1, K.I_RESIN, 1); await b.cmd(16, c.x + 2, c.y, c.z, K.B_WORKSTONE); await b.idle(3);
    if (dpad) { await b.raw(bit(BTN.START)); await b.idle(8); await b.raw(bit(BTN.A)); await b.idle(8); await b.raw(bit(BTN.SELECT)); await b.idle(3); } else { await b.press(BTN.Y, 8); await b.press(BTN.R1, 3); }
    const e = await b.cmd(81); return { n, b, page: e[2], group: e[0], order: e.slice(5) };
  };
  for (const dpad of [false, true]) {
    const { b, page, group, order } = await make(CART, dpad); const i = order.indexOf(32); const pad = dpad ? 'the D-pad' : 'the sticks';
    check(page === 1 && group === 0 && i >= 0, pad + ': the make page opens, and the bucket is among the tools (page ' + page + ', group ' + group + ', row ' + i + ')');
    for (let k = 0; k < i; k++) await b.press(BTN.DOWN, 2); await b.press(BTN.A, 4); check((await inv(b, K.I_BUCKET)) === 1 && (await inv(b, K.B_BOARDS)) === 0 && (await inv(b, K.I_RESIN)) === 0, pad + ': 4 boards and 1 resin make a bucket');
    if (dpad) { await b.raw(bit(BTN.RIGHT)); await b.idle(3); const g1 = (await b.cmd(81))[0]; await b.raw(bit(BTN.LEFT)); await b.idle(3); const g2 = (await b.cmd(81))[0]; await b.raw(bit(BTN.SELECT)); await b.idle(3); const p = (await b.cmd(81))[2]; check(g1 === 1 && g2 === 0 && p === 0, 'the D-pad: LEFT and RIGHT change the group, SELECT goes back to the satchel (' + [g1, g2, p] + ')'); }
  }
  {
    const n = new Newcomer(CART, { dpad: false }), b = n.b; await n.boot(42); await b.toTitle(); await b.press(BTN.A, 5); await b.cmd(88); await n.empty(); await b.raw(0, 0, -40, 0, 0); await b.idle(5);
    await b.press(BTN.Y, 8); await b.press(BTN.R1, 3);
    const e = await b.cmd(81), order = e.slice(5), bi = order.indexOf(32), br = order.indexOf(17);
    check(e[2] === 1 && e[0] === 0 && bi >= 0 && bi < 8 && br > bi, 'with nothing in the satchel, the bucket stands above bronze on the first screen of TOOLS (bucket row ' + bi + ', bronze row ' + br + ')');
  }
  const c = await make(mutate(CART, 'if (bag_select()) {', 'if (false) {'), true); control(c.page === 0, 'a D-pad cannot open the make page');
  const isle = await make(CART, false, 1); check(!isle.order.includes(32), 'on the islands, where no water runs, no bucket is offered');
  // every thing a recipe wants has a source in words, and the line fits the page
  const n = new Newcomer(CART), b = n.b; await n.boot(42); await b.toTitle(); await b.press(BTN.A, 5); const ids = [...new Set(await b.cmd(602))].filter((v) => v > 0); const wide = []; let made = 0;
  for (const id of ids) { const e = await b.cmd(601, id); if (e[0] > 150) wide.push(id + ': ' + e[0]); if (e[1] < 30) made++; }
  check(ids.length >= 20 && !wide.length && !made, 'the ' + ids.length + ' things recipes ask for: each says where it comes from, on one line of the page' + (wide.length ? ' TOO WIDE ' + wide.join(', ') : ''));
}

async function main() {
  M = await L.openModule(MODULE);
  const S = { players: playersSection, dpad: dpadSection, anywhere: anywhereSection, stone: stoneSection, isles: islesSection, make: makeSection };
  for (const [n, f] of Object.entries(S)) if (!ONLY || ONLY.includes(n)) await f();
  console.log('cairnlight_flame_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ')' : 'PASS (' + checks + ' checks)'));
}
module.exports = { Newcomer, wrong, needs, judge, says, setModule: (m) => { M = m; } };
if (require.main === module) main().then(() => process.exit(fails ? 1 : 0)).catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_flame_test: FAIL (exception)'); process.exit(1); });
