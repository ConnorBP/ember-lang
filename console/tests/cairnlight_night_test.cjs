#!/usr/bin/env node
// cairnlight_night_test.cjs <REPO> <module.js> [--quick]
// THE LONG LAND, the first evening: the longer first day (and a save from before it), what the cold takes in the first night and in later ones, what the goal says of the night in every place, sitting down
// beside a fire, a hearth or in a shut hole with the buttons of every pad, the hearth that fills the pot, the workstone with its worn pick at the huts, the mark over one's things after a death, and one text at a
// time in the first minute. The cart reads its own screen (cairnlight_reader.cjs). Each with a control. ASCII only. Prints "cairnlight_night_test: PASS".
'use strict';
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const { BTN, bit } = require('./cairnlight_bot.cjs');
const { readable, parse } = require('./cairnlight_reader.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const { K, CART, mutate, inv, block, openCrate } = require('./cairnlight_first_test.cjs');
const Flame = require('./cairnlight_flame_test.cjs');
const ONLY = process.env.NIGHT_ONLY ? process.env.NIGHT_ONLY.split(',') : null;
let M, fails = 0, checks = 0; const t0 = Date.now();
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const OPS = `
    if (op == 901) { tracen(g_time); tracen(g_t0); tracen(day_t()); tracen(day_index()); tracen(night_level()); tracen(st_on ? 1 : 0); tracen(st_low); tracen(g_where); tracen(g_warm); tracen(g_tool[0]); tracen(g_edge[0]); tracen(hb_bits()); tracen(g_pitch16); tracen(g_mode); }
    if (op == 902) { g_time = load(51); g_wnext = g_time + 60; }
    if (op == 903) { fi_ps = load(51); g_pot = load(52); fi_pt_n = 0; fi_gdirty = 1; }
    if (op == 904) { tracen(day_start(load(51))); tracen(rush_expiry(load(52))); }
    if (op == 905) { g_tool[load(51)] = 0; g_edge[load(51)] = 0; }
    if (op == 906) { fi_vil = 0; g_ll_keys = LL_KEYS; g_hint_seen = (0 - 1) ^ (1 << H_DEATH); g_hint_now = 0 - 1; g_hint_q = 0; fi_ban_t = 0; fi_m_t = 0; }
    if (op == 908) { nt_had = load(51) != 0; }
    if (op == 907) { g_hint_seen = g_hint_seen & ~(1 << load(51)); hint_show(load(51)); }
`;
// a player on his land with home's fire burning; put(dx, dz): on the ground there, counted from home's bowl
async function player(src, o) {
  const n = new Flame.Newcomer(src, Object.assign({ ops: OPS }, o || {})), b = n.b; await n.boot((o && o.seed) || 42); await b.toTitle(); await b.press(BTN.A, 5);
  if (o && o.sticks) await b.raw(0, 0, -40, 0, 0);
  if (!(o && o.creatures)) { await b.cmd(88); await b.cmd(33); }
  n.home = await b.bowl(0, 0); if (!(o && o.cold)) { await b.cmd(152, 0, 0); await b.idle(140); await b.cmd(906); await b.idle(5); }
  n.facts = async () => { const e = await b.cmd(901); return { time: e[0], t0: e[1], hour: e[2], day: e[3], night: e[4], sits: e[5] === 1, low: e[6], where: e[7], warm: e[8], pick: e[9], edge: e[10], bench: e[11] & 7, took: (e[11] >> 3) & 7, told: (e[11] >> 6) & 3, pitch: e[12], mode: e[13] }; };
  n.at = async (x, z, wait) => { for (let k = 0; k < 500; k++) { await b.cmd(120, x, 58, z, 0, 0); if (k > 4 && M._ec_vox_info(9) >= 64) break; } const y = (await b.cmd(121, x, z))[2]; await b.cmd(120, x, y + 1, z, 0, 0); await b.idle(wait === undefined ? 75 : wait); };
  n.put = (dx, dz, wait) => n.at(n.home.x + dx, n.home.z + dz, wait);
  n.hour = async (t) => { await b.cmd(3, t); await b.cmd(21, 600, 0); };          // the hour of the calendar's day (a day is 43,200)
  return n;
}

async function clockSection() {
  section('the first day');
  const dusks = async (n) => { const out = []; let was = 0, last = -1, jump = 0; const f0 = await n.facts(); for (let t = f0.time; t < f0.time + 3.4 * 43200; t += 300) { await n.b.cmd(902, t); const f = await n.facts(); if (f.night >= 1 && was === 0) out.push((t - 600) / 3600); was = f.night; if (last >= 0 && f.hour >= last) jump = Math.max(jump, f.hour - last); last = f.hour; } return { out, jump, t0: f0.t0 }; };
  let n = await player(CART), d = await dusks(n);
  check(d.out.length === 3 && Math.abs(d.out[0] - 12) < 0.25 && Math.abs(d.out[1] - d.out[0] - 12) < 0.1 && Math.abs(d.out[2] - d.out[1] - 12) < 0.1, 'the first dusk falls at minute ' + d.out[0].toFixed(1) + ', the later ones twelve minutes apart (' + d.out.map((v) => v.toFixed(1)) + ')');
  check(d.jump <= 310, 'and the hour never jumps (largest step ' + d.jump + ' for 300 ticks)');
  let e = await n.b.cmd(904, 1, 5000); check(e[0] === 43200 + d.t0 && e[1] === 39600 + d.t0, 'the next day and the end of a rushlight are counted on the same calendar (' + e + ')');
  n = await player(CART); await n.b.cmd(17); await n.nextDay(); let f = await n.facts(); check(f.t0 === d.t0 && f.t0 > 0, 'it is in the save');
  n = await player(mutate(CART, '| ((g_t0 != 0 ? 1 : 0) << 16)', '')); await n.b.cmd(17); n.src = readable(CART, n.every); await n.nextDay(); f = await n.facts(); d = await dusks(n);
  check(f.t0 === 0 && Math.abs(d.out[0] - 7) < 0.25, 'a save from before keeps its hours: its first dusk falls at minute ' + d.out[0].toFixed(1));
  n = await player(mutate(CART, 'const LL_FIRST_DAY: i64 = 18000;', 'const LL_FIRST_DAY: i64 = 0;')); d = await dusks(n); control(d.out[0] < 8, 'the first dusk at minute ' + d.out[0].toFixed(1) + ' as before');
}

async function coldSection() {
  section('what the cold takes');
  // points of warmth in sixty seconds in the open: far from any fire, and within 160 blocks of one
  const loss = async (src, day, near) => { const n = await player(src), b = n.b; await n.put(near ? 110 : 700, near ? 40 : -620); await b.cmd(41); await b.cmd(908, day > 0 ? 1 : 0); await n.hour(day * 43200 + 30000); await b.idle(61); const a = (await n.facts()).warm; await b.idle(3600); const f = await n.facts(); return { lost: a - f.warm, where: f.where, day: f.day }; };
  const first = await loss(CART, 0, false), near = await loss(CART, 0, true), second = await loss(CART, 1, false), near2 = await loss(CART, 1, true);
  check(Math.abs(first.lost - 150) <= 6 && first.where === 0, 'the first night, far from a fire: ' + first.lost + ' points a minute, four minutes for all of it');
  check(Math.abs(second.lost - 180) <= 6 && second.day === 1, 'every later night as before: ' + second.lost + ' a minute');
  check(Math.abs(near.lost - 60) <= 6 && Math.abs(near2.lost - 60) <= 6, 'within 160 blocks of a fire as before, in the gentle night and after it (' + near.lost + ', ' + near2.lost + ')');
  const c = await loss(mutate(CART, 'if (!nt_first()) { return (r * 3) / 2; }', 'if (r < 0) { return (r * 3) / 2; }'), 0, false); control(Math.abs(c.lost - 180) <= 6, 'the first night as cold as the others (' + c.lost + ')');
}

async function linesSection() {
  section('what the goal says of the night');
  const n = await player(CART, { sticks: true }), b = n.b, line = async () => (await n.now()).goal.join(' / ');
  await b.cmd(903, 1, 9000); await n.put(3, -6); await n.hour(23600); let s = await line(); check(s === 'THE NIGHT IS NEAR. STAY BY THE FIRE / IT WARMS YOU ALL NIGHT', 'before the dusk of the first day, beside the fire: ' + s);
  await n.hour(26000); s = await line(); check(s === 'THE NIGHT IS NEAR. STAY BY THE FIRE / SIT DOWN TILL DAWN: HOLD L2', 'at dusk: ' + s);
  await n.put(30, -6); s = await line(); check(/^THE NIGHT IS NEAR\. STAY BY THE FIRE \/ COME CLOSER: 3\d BLOCKS WEST$/.test(s), '30 blocks from it: ' + s);
  await b.cmd(903, 1, 9000); await n.put(20, -120); await n.hour(26000); let r = await n.now(); s = r.goal.join(' / '); check(/^THE NIGHT IS NEAR\. GO TO THE FIRE \/ IT BURNS 1[12]\d BLOCKS SOUTH$/.test(s) && r.marks.some((m) => m.c === K.C_FLAME && Math.abs(m.x - n.home.x) <= 1), '120 blocks from it, with its mark: ' + s);
  await n.hour(31000); s = await line(); check(/^IT IS NIGHT\. GO TO THE FIRE \/ IT BURNS/.test(s), 'and in the night: ' + s);
  await n.put(700, -620); await b.cmd(903, 1, 9000); await n.hour(26000); s = await line(); check(s === 'THE NIGHT IS NEAR. DIG IN / FIRST SET THE POT DOWN: L2', 'far from any fire, the pot in both hands: ' + s);
  await b.setPot(); s = await line(); check(s === 'THE NIGHT IS NEAR. DIG IN / INTO A HILL, AND SHUT IT: R2, L2', 'and with free hands: ' + s);
  const rime = await b.bowl(0, -1); await n.at(rime.x + 30, rime.z + 6); await b.cmd(903, 1, 9000); await n.hour(26000); s = await line(); check(/^THE NIGHT IS NEAR\. LIGHT THIS FIRE \/ THE RIME: 3\d BLOCKS WEST$/.test(s), 'a flame in the pot and a cold bowl near by: ' + s);
  await n.put(3, -6); await n.hour(43200 + 26000); await b.cmd(903, 1, 9000); s = await line(); check(!/NIGHT/.test(s), 'beside a fire a later night is no news: ' + s);
  await n.put(3, -6); await n.hour(43200 + 23600); s = await line(); check(!/NIGHT/.test(s), 'nor is it told before a later dusk');
}

// holds the button until one sits (or 90 ticks have gone)
const hold = async (n, btn, ticks) => { for (let i = 0; i < (ticks || 45); i++) await n.b.raw(bit(btn)); await n.b.idle(3); return n.facts(); };
async function sitSection() {
  section('sitting down');
  for (const [name, o, btn, said] of [['sticks, L2', { sticks: true }, BTN.L2, 'L2'], ['sticks, X', { sticks: true }, BTN.X, 'L2'], ['the D-pad, B', { dpad: true }, BTN.B, 'B']]) {
    const n = await player(CART, o), b = n.b; await b.cmd(903, 1, 9000); await n.put(3, -6); await n.hour(26000); const r = await n.now(); let f = await hold(n, btn); const k0 = b.ticks;
    check(new RegExp('HOLD ' + said + ': SIT TILL DAWN').test(r.all) && f.sits, name + ': the picture says HOLD ' + said + ', and holding it sits one down'); if (!f.sits) continue;
    const q = await n.now(); check(/^YOU SIT BY THE FIRE \/ ANY BUTTON: GET UP$/.test(q.goal.join(' / ')) && !/SIT TILL|MINE|PLACE/.test(q.all), name + ': and the words change (' + q.goal.join(' / ') + ')');
    let low = 0, up = 0; while (f.sits && b.ticks - k0 < 2400) { await b.idle(5); f = await n.facts(); low = Math.max(low, f.low); up = Math.max(up, f.pitch); }
    check((b.ticks - k0) / 60 < 20 && f.day === 0 && f.hour >= 41500 && f.warm === 600 && f.mode === 2, name + ': the night is over in ' + ((b.ticks - k0) / 60).toFixed(1) + ' seconds, one is warm (hour ' + f.hour + ')');
    check(low > 100 && up > 4000, name + ': the eye goes down and looks up at the sky (' + low + ', ' + up + ')'); const s = await n.now(); check(/THE SUN RISES/.test(n.readings().slice(-6).map((v) => v.all).join()) && (await b.state()).ps === 1, name + ': THE SUN RISES, and the pot is in the hands with its flame'); void s;
  }
  // a tap does what it always does
  let n = await player(CART, { sticks: true }), b = n.b; const h = n.home; await b.cmd(120, h.x, h.foot + 12, h.z + 1, 0, 0); await b.idle(80); await b.cmd(903, 0, 0); await n.hour(27000); await b.lookAt(h.x + 0.5, h.y + 0.5, h.z + 0.6); let r = await n.now(); await b.press(BTN.L2, 5); let s = await b.state();
  check(/L2: FILL THE POT.*HOLD L2: SIT TILL DAWN/.test(r.all) && s.ps === 1 && !(await n.facts()).sits, 'at the bowl by night: a tap fills the pot, holding sits one down, and both are said'); let f = await hold(n, BTN.L2); check(f.sits, 'and holding it there does');
  await b.press(BTN.A, 3); f = await n.facts(); check(!f.sits && f.mode === 2, 'any button gets one up');
  await b.cmd(903, 0, 0); await n.put(5, -7); await n.hour(27000); await b.cmd(4, 0, K.B_BOARDS, 5); await b.cmd(6, 0); await b.look(b.st.yaw16, -7000); await b.idle(5); await b.press(BTN.L2, 12); check((await inv(b, K.B_BOARDS)) === 4 && !(await n.facts()).sits, 'a block is set by a tap, by night beside the fire too');
  await b.cmd(905, 0); await n.hour(12000); f = await hold(n, BTN.X); check(!f.sits, 'by day one does not sit'); if (b.st.mode === 6) await b.press(BTN.B, 5);
  await n.put(60, -60); await n.hour(30000); f = await hold(n, BTN.X); check(!f.sits, 'nor in the open, away from the fire'); if (b.st.mode === 6) await b.press(BTN.B, 5);
  // an attack ends it
  const hit = async (src) => { const q = await player(src, { sticks: true }); await q.b.cmd(903, 1, 9000); await q.put(3, -7); await q.hour(29500); let g = await hold(q, BTN.L2); const sat = g.sits, c = await q.b.cell(); await q.b.cmd(22, K.K_RIMER, c.x + 5, c.y, c.z); await q.b.idle(6); g = await q.facts(); return [sat, g.sits]; };
  let a = await hit(CART); check(a[0] && !a[1], 'something cold comes near: one is on one\'s feet'); a = await hit(mutate(CART, 'if (g_hurt_t > 0 || (hostile_near(8) && !kp_sealed()) || g_mode != M_PLAY) {', 'if (false) {')); control(a[1], 'one sits on while it strikes');
  // the light of a watch fire falls round its tower: a Rimer that comes into it is gone in seconds
  const melt = async (src) => { const q = await player(src, { sticks: true }); await q.put(3, -7); await q.hour(29500); const c = await q.b.cell(); await q.b.cmd(22, K.K_RIMER, c.x + 4, c.y, c.z); await q.b.idle(260); const l = await q.b.cmd(23); let k = 0; for (let i = 0; i + 6 < l.length; i += 7) if (l[i] === K.K_RIMER) k++; return k; };
  check((await melt(CART)) === 0, 'a Rimer does not stand the light of the fire'); control((await melt(mutate(CART, '|| (g_world == 3 && ll_fire_dist(cx(c_x(i)), cx(c_z(i))) <= 12);', ';'))) > 0, 'it stays beside the fire all night');
  // beside a lit hearth, and in a hole that is shut
  n = await player(CART, { sticks: true }); b = n.b; await n.put(60, -50); await b.cmd(903, 0, 0); let c = await b.cell(); await b.cmd(16, c.x + 2, c.y, c.z, K.B_HEARTH); await b.cmd(4, 1, K.I_KINDLING, 3); await b.cmd(4, 2, K.B_BOARDS, 3); await n.hour(27000); await b.lookAt(c.x + 2.5, c.y + 0.5, c.z + 0.5); await b.press(BTN.L2, 6); await b.idle(65); f = await hold(n, BTN.L2); check(f.sits, 'beside a lit hearth one sits as well');
  n = await player(CART, { sticks: true }); b = n.b; await n.put(700, -620); await b.cmd(903, 0, 0); c = await b.cell(); for (let dx = -1; dx <= 1; dx++) for (let dz = -1; dz <= 1; dz++) for (let y = 0; y < 3; y++) if (dx || dz || y === 2) await b.cmd(16, c.x + dx, c.y + y, c.z + dz, K.B_LOAM); await n.hour(29000); await b.idle(130); r = await n.now(); f = await hold(n, BTN.L2);
  check(/^YOU ARE SAFE IN HERE \/ SIT DOWN TILL DAWN: HOLD L2$/.test(r.goal.join(' / ')) && f.sits && f.where === 2, 'in a hole that is shut: ' + r.goal.join(' / ') + ', and one sits (' + f.where + ')'); let k = 0; while (f.sits && k++ < 400) { await b.idle(5); f = await n.facts(); } check(f.mode === 2 && f.warm > 300 && f.hour >= 41500, 'and lives to see the dawn (warmth ' + f.warm + ' of 600, hour ' + f.hour + ', after ' + k * 5 + ' ticks)');
  const no = await player(mutate(CART, 'if (!(press || xp) || !st_may()) { return false; }', 'if (true || !(press || xp) || !st_may()) { return false; }'), { sticks: true }); await no.b.cmd(903, 1, 9000); await no.put(3, -6); await no.hour(26000); control(!(await hold(no, BTN.L2)).sits, 'nobody can sit down');
}

async function hearthSection() {
  section('the hearth fills the pot');
  const run = async (src) => { const n = await player(src, { sticks: true }), b = n.b; await n.put(60, -50); await b.cmd(903, 0, 0); const c = await b.cell(); await b.cmd(16, c.x + 2, c.y, c.z, K.B_HEARTH); await b.cmd(4, 1, K.I_KINDLING, 3); await b.cmd(4, 2, K.B_BOARDS, 3); await b.lookAt(c.x + 2.5, c.y + 0.5, c.z + 0.5); await b.press(BTN.L2, 30); const r = await n.now(); if (process.env.NIGHT_DEBUG) console.log(r.all, JSON.stringify(await b.state())); await b.press(BTN.L2, 5); const s = await b.state(); if (b.st.mode === 6) await b.press(BTN.B, 5); await b.cmd(903, 0, 0); await n.at(c.x + 40, c.z, 340); const far = await n.now(); return { near: r.goal.join(' / '), said: /L2: FILL THE POT/.test(r.all), ps: s.ps, pot: s.pot, far: far.goal.join(' / '), mark: far.marks.some((m) => m.c === K.C_FLAME && Math.abs(m.x - c.x - 2) <= 1) }; };
  const r = await run(CART); check(/^FILL YOUR POT AT THE HEARTH: L2/.test(r.near) && r.said && r.ps === 1 && r.pot > 8900, 'a lit hearth: ' + r.near + ', and USE fills the empty pot (' + [r.ps, r.pot] + ')');
  check(/A HEARTH BURNS (3[5-9]|4[0-2]) BLOCKS WEST$/.test(r.far) && r.mark, 'and 40 blocks away it is the nearest flame, with its mark (' + r.far + ')');
  const c = await run(mutate(CART, 'if (id == B_HEARTH_LIT && fi_ps == FP_EMPTY) {', 'if (false) {')); control(c.ps === 0, 'the hearth gives no flame');
}

async function benchSection() {
  section('the first tools');
  const land = async (src, prep) => { const n = await player(src, { sticks: true }), b = n.b; await b.cmd(903, 0, 0); const h = await b.hut(1); if (prep) { await n.at(h.x, h.z - 8, 5); await prep(n, h); } else { await n.at(h.x + 8, h.z - 50, 60); } const far = (await n.facts()).bench; await b.cmd(120, h.x + 1, h.y, h.z - 3, 16384, -7000); await b.idle(40); return { n, b, h, far }; };
  let { n, b, h, far } = await land(CART); const at = (dx, dy, dz) => block(b, h.x + dx, h.y + dy, h.z + dz);
  check((far & 2) !== 0 && (await at(2, 0, -3)) === K.B_WORKSTONE && (await at(-2, 0, -3)) === K.B_SLATE && (await at(-2, 1, -3)) === K.B_SLATE, 'from 50 blocks off the bench is set at the hut\'s door: a workstone, slate beside it');
  await b.lookAt(h.x + 2.5, h.y + 0.98, h.z - 2.5); let r = await n.now(); await b.press(BTN.L2, 8); let f = await n.facts(); check(/L2: TAKE THE PICK/.test(r.all) && f.pick === 1 && f.edge === K.HB_WORN && b.st.mode === 2, 'L2: TAKE THE PICK: it is on the belt, worn (' + [f.pick, f.edge] + ')');
  await b.idle(260); r = await n.now(); await b.press(BTN.L2, 8); const e = await b.cmd(81); check(!/TAKE THE PICK/.test(r.all) && b.st.mode === 6 && e[2] === 1 && e[0] === 0, 'the next press opens the making, at the tools'); await b.press(BTN.B, 5);
  await b.cmd(120, h.x - 1, h.y, h.z - 3, 49152, 0); await b.idle(10);
  for (const dy of [1, 0]) { await b.dig(h.x - 2, h.y + dy, h.z - 3, 200); await b.idle(40); } check((await inv(b, K.B_SLATE)) === 2, 'its slate is dug and picked up');
  await n.nextDay(); f = await n.facts(); await b.cmd(905, 0); await b.idle(5); r = await n.now(); check(f.pick === 1 && f.took === 2 && f.bench === 2 && !/TAKE THE PICK/.test(r.all), 'it is there once: after a restart the bench is empty (' + JSON.stringify([f.pick, f.took]) + ')');
  // where somebody has built nothing is set
  ({ n, b, h } = await land(CART, async (q, g) => { await q.b.cmd(16, g.x + 2, g.y, g.z - 3, K.B_BRICKS); await q.at(g.x + 8, g.z - 50, 60); })); check((await block(b, h.x + 2, h.y, h.z - 3)) === K.B_BRICKS && (await block(b, h.x - 2, h.y, h.z - 3)) !== K.B_SLATE, 'somebody has built at the door: nothing is set there');
  // the first bare-handed blow at slate says once what a pick is made of
  const blow = async (src) => { const q = await player(src, { sticks: true }), g = q.b; await q.put(20, -30); await g.cmd(903, 0, 0); const c = await g.cell(); for (let y = 0; y < 2; y++) await g.cmd(16, c.x, c.y + y, c.z + 2, K.B_SLATE); await g.lookAt(c.x + 0.5, c.y + 1.5, c.z + 2.1); for (let i = 0; i < 90; i++) await g.raw(bit(BTN.R2)); const one = Flame.says(q, /A PICK IS QUICK ON SLATE \/ 4 SLATE, 1 WOOD, AT A WORKSTONE/).length; await g.idle(300); const m = q.readings().length; for (let i = 0; i < 100; i++) await g.raw(bit(BTN.R2)); return [one, Flame.says(q, /A PICK IS QUICK/).filter((v, i, l) => l.indexOf(v) === i && q.readings().indexOf(v) >= m).length]; };
  r = await blow(CART); check(r[0] > 0 && r[1] === 0, 'the first blow of the bare hand at slate: what a pick is made of, and where; once (' + r + ')');
}

async function thingsSection() {
  section('one\'s things after a death');
  const run = async (src, empty) => { const n = await player(src, { sticks: true }), b = n.b; await n.put(260, 330); for (let i = 0; i < 24; i++) await b.cmd(4, i, 0, 0); if (!empty) await b.cmd(4, 0, K.B_BOARDS, 7); await b.cmd(903, 0, 0); const c = await b.cell(); await b.cmd(27, 1); await b.idle(100); await b.press(BTN.A, 2); let k = 0; while (b.st.mode === 7 && k++ < 1500) await b.idle(1); await b.idle(400); const r = await n.now(); const d = Math.hypot(c.x - r.x, c.z - r.z); if (process.env.NIGHT_DEBUG) console.log(JSON.stringify({ at: c.x + ',' + c.z, marks: r.marks, all: r.all })); return { d: Math.round(d), mark: r.marks.find((m) => m.c === K.C_FROST), at: c, hint: Flame.says(n, /YOUR THINGS LIE IN A BUNDLE/).length }; };
  let r = await run(CART); check(r.d > 300 && r.mark && Math.abs(r.mark.x - r.at.x) <= 3 && Math.abs(r.mark.z - r.at.z) <= 3 && r.hint > 0, r.d + ' blocks from where one died: a mark stands over one\'s things');
  r = await run(CART, true); check(!r.mark && r.hint === 0, 'who carried nothing is not told of a bundle');
  r = await run(mutate(CART, 'fn nearest_bundle() -> i64 {\n    let mut best: i64 = 0 - 1;\n    let mut bd: i64 = 1 << 60;', 'fn nearest_bundle() -> i64 {\n    let mut best: i64 = 0 - 1;\n    let mut bd: i64 = 1000000000;')); control(!r.mark, 'no mark beyond 123 blocks, as before');
}

// ---- the first minute after the first fire: one text at a time ----
const TEXTS = [['the message', /A FLAME LEAPS|ITS VILLAGE STILL|BOARDS AND FOOD/], ['the banner', /THE FIRE CATCHES/], ['a hint', /NIGHT IS COMING|A TUFT\.|YOUR THINGS LIE|EMBERSTONE: A FLAME/], ['the keys', /SPRINT/]];
async function textsSection() {
  section('one text at a time');
  const run = async (src) => {
    const n = await player(src, { every: 6, cold: true, sticks: true }), b = n.b, h = n.home; await b.cmd(120, h.x, h.foot + 12, h.z + 1, 0, 0); await b.idle(80); await b.lookAt(h.x + 0.5, h.y + 0.02, h.z + 0.62); await b.press(BTN.L2, 200); await b.idle(700);
    await b.cmd(120, h.x, h.foot, h.z - 8, 32768, 0); await b.idle(500); await n.put(4, -40, 900); const seen = new Set(); let most = 0, two = ''; for (const r of n.readings()) { const l = TEXTS.filter(([, q]) => q.test(r.all)).map(([m]) => m); l.forEach((m) => seen.add(r.all.match(TEXTS.find(([q]) => q === m)[1])[0])); if (l.length > most) { most = l.length; two = l.join(' and '); } } return { most, two, seen: [...seen] };
  };
  let r = await run(CART); check(r.most === 1 && r.seen.length >= 4, 'after the first fire each text has the picture to itself: ' + r.seen.join(', then ') + (r.most > 1 ? ' BUT ' + r.two + ' together' : ''));
  r = await run(mutate(mutate(CART, 'if (fi_ban_t > 0 && fi_jp <= 0 && fi_m_t <= 0 && !hint_danger()) {', 'if (fi_ban_t > 0) {'), 'if (fi_ban_t > 0 && fi_jp <= 0 && fi_m_t <= 0 && calm) { fi_ban_t -= 1; if', 'if (fi_ban_t > 0) { fi_ban_t -= 1; if')); control(r.most > 1, 'the banner under the message (' + r.two + ')');
  // danger does not wait: a blow, the breath, the cold in the middle of these texts. The hint stands there within ten ticks and alone, and what it put aside comes back
  const danger = async (src, h, words) => {
    const n = await player(src, { every: 6, cold: true, sticks: true }), b = n.b, c = n.home; await b.cmd(120, c.x, c.foot + 12, c.z + 1, 0, 0); await b.idle(80); await b.lookAt(c.x + 0.5, c.y + 0.02, c.z + 0.62); await b.press(BTN.L2, 200);
    let k = 0; while (!/A FLAME LEAPS/.test((await n.now()).all) && k++ < 60) await b.idle(6);
    const before = k < 60; await b.cmd(907, h); await b.idle(8); const at = (await n.now()).all, first = words.test(at), alone = !TEXTS.some(([m, q]) => m !== 'a hint' && q.test(at));
    let gone = 0; while (words.test((await n.now()).all) && gone++ < 90) await b.idle(6); await b.idle(6); return { before, first, alone, gone: gone * 6, back: /A FLAME LEAPS|THE FIRE CATCHES/.test((await n.now()).all) };
  };
  for (const [h, name, words] of [[4, 'a blow', /IT HIT YOU/], [13, 'the breath', /SWIM UP: HOLD A/], [1, 'the cold', /FIND A WALL, A ROOF OR A FIRE/]]) { const d = await danger(CART, h, words); check(d.before && d.first && d.alone && d.back && d.gone < 540, name + ' does not wait for the texts of the first fire: its hint stands there at once, alone, and they come back after it (' + JSON.stringify(d) + ')'); }
  const d = await danger(mutate(CART, 'return g_world == 3 && (h == H_HURT', 'return g_world == 9 && (h == H_HURT'), 4, /IT HIT YOU/); control(d.before && !d.first, 'the hint about the blow waits its turn (' + JSON.stringify(d) + ')');
}

async function main() {
  M = await L.openModule(MODULE); Flame.setModule(M); void parse; void openCrate;
  const S = { clock: clockSection, cold: coldSection, lines: linesSection, sit: sitSection, hearth: hearthSection, bench: benchSection, things: thingsSection, texts: textsSection };
  for (const [n, f] of Object.entries(S)) if (!ONLY || ONLY.includes(n)) await f();
  console.log('cairnlight_night_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ')' : 'PASS (' + checks + ' checks)'));
}
if (require.main === module) main().then(() => process.exit(fails ? 1 : 0)).catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_night_test: FAIL (exception)'); process.exit(1); });
