#!/usr/bin/env node
// cairnlight_own_test.cjs <REPO> <module.js>
// THE LONG LAND, many worlds and the first night together: what one world keeps to itself. The hours (a longer first day, the calendar), the gentle night, the worn pick at the huts, sitting down, the
// things one left where one fell, the flame that leaps: each belongs to ONE world. From world to world through the title and its list with the buttons, as a player does, on a host that keeps what a
// machine keeps (cairnlight_worlds_test.cjs lends the helpers). Sections:
//   clean     left in the middle of a night, sitting, with things lying about: a new world begins with its own first day; the old one goes on where it was left, one stands
//   dead      dead in one world, the window closes, back again; the things lie in that world alone, however far
//   gentle    the gentle night is the first one a player lives through: after a death on the first day, after a death in it, slept through, sat through; saves from before it was kept
//   erase     a rename, an erase and a new world in the same slot, the first world erased and begun again; a run begun again on the land of a damaged save finds a pick
//   list      the day the list shows is the calendar's, also when the list was lost and is made from the blocks
//   first     a newcomer: title, one press, play. The D-pad alone: SELECT is the settings on the title, the way out of the list, the make page in the satchel
//   huts      on forty lands the workstone of each hut is set, with its pick, and the way to the door stays open (WORLDS=n for more)
// A control for each guard. ASCII only. Prints "cairnlight_own_test: PASS".
'use strict';
const path = require('path');
const H = require('./cairnlight_worlds_test.cjs');
const { K, BTN, bit, CART, mutate, Host, boot, tk, run, cmd, press, untilMode, flush, worlds, openList, toTitle, newWorld, leaveToTitle, playWorld, listPlay, listChoose, holdA, reboot, leaving, blockOf, cur, ui, rowTo } = H;
const ONLY = process.env.OWN_ONLY ? process.env.OWN_ONLY.split(',') : null, DAY = 43200, FIRST = K.LL_FIRST_DAY, M_PLAY = 2, M_DEAD = 7;
let M, fails = 0, checks = 0; const t0 = Date.now();
const check = (ok, name) => { checks++; if (ok) console.log('ok ' + name); else { fails++; console.log('FAIL ' + name); } return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
H.setOps(`
    if (op == 950) { tracen(g_time); tracen(g_t0); tracen(day_index()); tracen(day_t()); tracen(nt_had ? 1 : 0); tracen(nt_first() ? 1 : 0); tracen(st_on ? 1 : 0); tracen(st_low); tracen(hb_put); tracen(hb_took); tracen(g_tool[0]); tracen(g_edge[0]);
        tracen(fi_jp); tracen(fi_m_t > 0 ? fi_m : 0); tracen(fi_ps); tracen(fi_burn_n()); tracen(ck_on ? 1 : 0); tracen(fw_on); tracen(tk_have ? 1 : 0); tracen(tk_hn); tracen(night_level()); tracen(g_mode); tracen(g_warm); tracen(nearest_bundle()); tracen(g_msg_t > 0 ? g_msg : 0); tracen(g_bag); tracen(g_deaths); tracen(g_have_save); }
    if (op == 951) { home_hut(load(51)); hb_put = hb_put | (1 << load(51)); hb_take(load(51)); }
    if (op == 952) { st_sit(); }
    if (op == 953) { fi_jp = load(51); ck_on = true; fw_on = 1; tk_have = true; tk_hn = 3; tk_ex = 5; }
    if (op == 954) { lk_put_bundle(B_SLATE, 7, (g_px >> 8) + 12, g_py >> 8, g_pz >> 8); }
    if (op == 955) { fi_sync(); let t955: i64 = fi_ti(0, 0); if (t955 >= 0) { fi_catch(t955, false); } }
    if (op == 956) { home_hut(load(51)); tracen(g_hh_x); tracen(g_hh_y); tracen(g_hh_z); tracen((hb_put >> load(51)) & 1); tracen((hb_took >> load(51)) & 1); tracen(vox_get(g_hh_x + 2, g_hh_y, g_hh_z - 3)); let mut free: i64 = 1; for (let mut z: i64 = g_hh_z - 5; z < g_hh_z - 2; z += 1) { for (let mut x: i64 = g_hh_x - 1; x <= g_hh_x + 1; x += 1) { let l: i64 = hb_level(x, g_hh_y, z); if (x == g_hh_x && (vox_get(x, l, z) != B_AIR || vox_get(x, l + 1, z) != B_AIR)) { free = 0; } } } tracen(free); }
    if (op == 957) { g_time += load(51); }
    if (op == 958) { g_mode = M_SLEEP; g_mt = 0; }
    if (op == 960) { hb_bits_set(0); }
    if (op == 959) { fires_home(); player_place(); g_lag = 0; }
`);
const st = async (s) => { s.cmd(950); const e = (await tk(s, 0)).extra; const k = ['time', 't0', 'day', 'hour', 'had', 'gentle', 'sits', 'low', 'put', 'took', 'pick', 'edge', 'leap', 'said', 'ps', 'fires', 'call', 'folk', 'track', 'undo', 'night', 'mode', 'warm', 'bundle', 'msg', 'bag', 'deaths', 'have']; const o = {}; k.forEach((n, i) => { o[n] = e[i]; }); return o; };
const short = (o, ks) => JSON.stringify(ks.map((k) => o[k]));

const HOME = async (s) => { await cmd(s, 955); await run(s, 30, 0); await cmd(s, 959); await cmd(s, 88); await cmd(s, 33); await run(s, 40, 0); };      // home's fire burns, one stands before its door, nothing cold is about
const hour = async (s, day, h) => { await cmd(s, 3, day * DAY + h); await cmd(s, 21, 600, 0); await run(s, 3, 0); };
const back = async (s, i) => { await leaveToTitle(s); return listPlay(s, i); };
const fresh = (o) => o.day === 0 && o.hour < 2500 && o.t0 === FIRST && o.had === 0 && o.gentle === 1 && o.sits === 0 && o.low === 0 && o.put === 0 && o.took === 0 && o.pick === 0 && o.leap === 0 && o.said !== K.FM_DAWN && o.fires === 0 && o.call === 0 && o.folk === 0 && o.track === 0 && o.undo === 0 && o.bundle < 0 && o.ps === 1;
const FRESH = ['day', 'hour', 't0', 'had', 'sits', 'low', 'put', 'took', 'pick', 'leap', 'said', 'fires', 'call', 'folk', 'track', 'undo', 'bundle', 'ps'];
async function start(src, o) { const host = new Host(); if (o && o.settings) host.settings = o.settings; const s = await boot(host, src, o); await toTitle(s); await playWorld(s); return { host, s }; }
const end = (x) => { x.host.drv.unbind(); };

// ---- left in the middle of a night, sitting, with things lying about ----
async function between(src) {           // HOME by night: a pick, a bundle, one sits, a flame leaps, a village is awake, a cart is called, a line is half laid; then ONE, new and again; then HOME
  const x = await start(src), s = x.s; await HOME(s); await cmd(s, 951, 0); await cmd(s, 954); await hour(s, 0, 31000);
  const busy = async () => { await cmd(s, 959); await run(s, 30, 0); await cmd(s, 952); await run(s, 6, 0); await cmd(s, 953, 40); const q = await st(s); await press(s, BTN.START, 3); await run(s, 3, 0); await press(s, BTN.B, 3); await run(s, 4, 0); return q; };
  const home = await busy(); await openList(s); await newWorld(s, { name: 'ONE', seed: 'LANTERN' }); const made = await st(s);
  await hour(s, 0, 27000); const again = await back(s, 0) && await st(s); await busy(); await listPlay(s, 1); const one = await st(s); end(x);
  return { home, made, again, one };
}
async function cleanSection() {
  section('from one world into another');
  const r = await between(CART);
  check(r.home.sits === 1 && r.home.track === 1 && r.home.bundle >= 0 && r.home.leap > 0, 'HOME is left by night, sitting, a flame in the air, things on the ground (' + short(r.home, ['hour', 'sits', 'leap', 'bundle']) + ')');
  check(fresh(r.made), 'a new world begins with its own first day, its own gentle night, its own pick, and nothing of the other one (' + short(r.made, FRESH) + ')');
  check(r.again.sits === 0 && r.again.day === 0 && Math.abs(r.again.hour - r.home.hour) < 300 && r.again.pick === 1 && r.again.edge === K.HB_WORN && r.again.took === 1 && r.again.fires === 1 && r.again.bundle >= 0 && r.again.gentle === 1, 'HOME goes on in the same night: its hour, its fire, its pick, its things; one stands (' + short(r.again, ['hour', 'sits', 'pick', 'edge', 'took', 'fires', 'bundle', 'gentle']) + ')');
  check(r.one.sits === 0 && r.one.low === 0 && r.one.call === 0 && r.one.folk === 0 && r.one.track === 0 && r.one.undo === 0 && r.one.leap === 0 && r.one.bundle < 0 && r.one.pick === 0 && r.one.took === 0 && r.one.fires === 0 && r.one.hour > 26900 && r.one.hour < 27400, 'and ONE, chosen in the list while one sits in HOME, is as it was left (' + short(r.one, ['hour', 'sits', 'low', 'call', 'folk', 'track', 'undo', 'leap', 'bundle', 'pick', 'took', 'fires']) + ')');
  const c = await between(mutate(CART, '    ll_new();\n    let at: i64 = sec_find(a, at0, end, TAG_FRAC);', '    let at: i64 = sec_find(a, at0, end, TAG_FRAC);'));
  control(c.one.sits === 1 || c.one.folk === 1 || c.one.track === 1, 'a save read over the world before: what one was about in HOME goes on in ONE (' + short(c.one, ['sits', 'folk', 'track', 'call']) + ')');
}

// ---- dead ----
async function deadSection() {
  section('dead, and the things of the dead');
  const x = await start(CART); let s = x.s; await HOME(s); for (let i = 0; i < 3; i++) await cmd(s, 4, 10 + i, K.B_SLATE, 4); await cmd(s, 17); await run(s, 20, 0);
  await cmd(s, 27, 1); await run(s, 30, 0); const d = await st(s); await leaving(s); s = x.s = await reboot(x.host); await playWorld(s); let a = await tk(s, 0), q = await st(s);
  check(d.mode === M_DEAD && q.mode === M_PLAY && a.inv + a.bundled === 12, 'dead, and the window closes: back again one has all twelve things, in the satchel or on the ground (' + JSON.stringify([d.mode, q.mode, a.inv, a.bundled]) + ')');
  // (the save was written while one lay there, so one falls once more when the world goes on, and wakes on the second day; then one falls fourteen blocks from where one wakes)
  await untilMode(s, M_PLAY, 3000); await run(s, 30, 0); const first = (await st(s)).day, e = await cmd(s, 121, 0, 0); await cmd(s, 120, e[3] + 14, (e[4] >> 8) + 2, e[5], 0, 0); await cmd(s, 27, 1); await run(s, 100, 0); await press(s, BTN.A, 3); await untilMode(s, M_PLAY, 3000); await run(s, 30, 0); q = await st(s); a = await tk(s, 0);
  check(first === 1 && q.day === 2 && q.bundle >= 0 && a.inv === 0, 'after each death one wakes on the next day, and the things lie where one fell (' + first + ' ' + short(q, ['day', 'bundle', 'deaths']) + ')');
  await leaveToTitle(s); await openList(s); await newWorld(s, { name: 'ONE', seed: '42' }); const one = await st(s); await back(s, 0); const home = await st(s);
  check(one.bundle < 0 && one.deaths === 0 && one.day === 0 && home.bundle >= 0 && home.deaths >= 1 && home.day === 2, 'they lie in that world alone (' + short(one, ['bundle', 'deaths', 'day']) + ' / ' + short(home, ['bundle', 'deaths', 'day']) + ')'); end(x);
}

// ---- the gentle night ----
const wake = async (s) => { await run(s, 100, 0); await press(s, BTN.A, 3); await untilMode(s, M_PLAY, 3000); await cmd(s, 88); await run(s, 20, 0); };
async function deaths(src) {            // dies on the first day, dies in the second night, lives through the third; the fourth
  const x = await start(src); let s = x.s; await HOME(s); const o = {};
  await cmd(s, 27, 1); await wake(s); await hour(s, 1, 31000); o.second = await st(s);
  await cmd(s, 17); await run(s, 20, 0); s = x.s = await reboot(x.host, src); await playWorld(s); await cmd(s, 88); await run(s, 5, 0); o.reread = await st(s);
  await cmd(s, 27, 1); await wake(s); await hour(s, 2, 31000); o.third = await st(s);
  await hour(s, 2, K.NT_DAWN - 40); await run(s, 120, 0); o.dawn = await st(s); await hour(s, 3, 31000); o.fourth = await st(s);
  await cmd(s, 17); await run(s, 20, 0); s = x.s = await reboot(x.host, src); await playWorld(s); await run(s, 5, 0); o.after = await st(s); end(x); return o;
}
async function old(day, fire) {         // a save from before the night was kept: the two bits are not there
  const x = await start(CART); let s = x.s; if (fire) await HOME(s); await hour(s, day, 26000); await cmd(s, 17); await run(s, 40, 0); await flush(s);
  for (const c of [x.host.bs.slots[3].a, x.host.bs.slots[3].b]) { if (!c) continue; const b = Buffer.from(c.bytes.buffer, c.bytes.byteOffset, c.bytes.length); for (let p = 2048 * 4; p + 12 <= b.length;) { const tag = b.readInt32LE(p), len = b.readInt32LE(p + 4); if (tag === K.FI_TAG_POTS || tag === 0x504F5453) b.writeInt32LE(b.readInt32LE(p + 8) & ~(3 << 25), p + 8); p += 8 + len * 4; } }
  s = x.s = await reboot(x.host); await playWorld(s); await run(s, 5, 0); const q = await st(s); end(x); return q;
}
async function gentleSection() {
  section('the gentle night is the first one lived through');
  const o = await deaths(CART);
  check(o.second.day === 1 && o.second.gentle === 1 && o.reread.gentle === 1, 'who dies on the first day gets it on the second, also after a restart (' + short(o.second, ['day', 'gentle']) + ')');
  check(o.third.day === 2 && o.third.gentle === 1, 'who dies in it gets it again (' + short(o.third, ['day', 'gentle']) + ')');
  check(o.dawn.had === 1 && o.fourth.gentle === 0 && o.after.gentle === 0, 'who sees the dawn has had it: the next night is like every other, also after a restart (' + short(o.fourth, ['day', 'gentle']) + ')');
  for (const [how, go] of [['slept', async (s) => { await cmd(s, 958); await untilMode(s, M_PLAY, 600); await run(s, 20, 0); }], ['sat', async (s) => { await cmd(s, 952); await run(s, 900, 0); }]]) {
    const x = await start(CART), s = x.s; await HOME(s); await hour(s, 0, how === 'slept' ? 28600 : 28900); await cmd(s, 959); await run(s, 30, 0); await go(s); const q = await st(s); end(x);
    check(q.had === 1 && q.night < 8, 'a night one ' + (how === 'slept' ? 'sleeps through in a bedroll' : 'sits through beside the fire') + ' is lived through (' + short(q, ['day', 'hour', 'had']) + ')');
  }
  const a = await old(0, true), b = await old(1, true), c = await old(1, false);
  check(a.gentle === 1 && b.gentle === 0 && c.gentle === 1, 'saves of before: over from the second day on where a fire burns; still to come on the first day, and where no fire burns (' + [a, b, c].map((q) => short(q, ['day', 'fires', 'gentle'])).join(' ') + ')');
  const c1 = await deaths(mutate(CART, 'fn nt_first() -> bool { return g_world == 3 && !nt_had; }', 'fn nt_first() -> bool { return g_world == 3 && day_index() == 0; }')); control(c1.second.gentle === 0, 'the calendar\'s first night: who dies on the first day never has it');
  const c2 = await deaths(mutate(CART, 'g_deaths += 1; nt_in = false;', 'g_deaths += 1;')); control(c2.third.gentle === 0, 'a night one died in counts as lived through');
}

// ---- rename, erase, the same slot, a damaged save ----
async function eraseSection() {
  section('rename, erase, the same slot again');
  const x = await start(CART); let s = x.s; await HOME(s); await leaveToTitle(s); await openList(s); await newWorld(s, { name: 'ONE', seed: '42' }); await HOME(s); await cmd(s, 951, 1); await cmd(s, 954); await hour(s, 0, K.NT_DAWN - 40); await run(s, 120, 0); await hour(s, 1, 27000); const was = await st(s), slot = (await cur(s)).slot;
  await leaveToTitle(s); await listChoose(s, 1, 1); await H.clearField(s); await H.typeText(s, 'BIRCH'); await press(s, BTN.START, 4); await run(s, 6, 0); await press(s, BTN.B, 4); await run(s, 6, 0);
  const named = (await worlds(s)).w[1].name; await listPlay(s, 1); const ren = await st(s);
  check(named === 'BIRCH' && was.had === 1 && ren.had === 1 && ren.took === was.took && ren.pick === 1 && ren.bundle >= 0 && ren.day === 1 && ren.fires === 1, 'a new name changes nothing else (' + named + ', ' + short(ren, ['day', 'had', 'took', 'bundle', 'fires']) + ')');
  await leaveToTitle(s); await listChoose(s, 1, 2); await press(s, BTN.A, 4); await run(s, 4, 0); await holdA(s, 95); await toTitle(s); await run(s, 60, 0); await flush(s);
  await openList(s); await newWorld(s, { name: 'NEXT', seed: '42' }); const next = await st(s), slot2 = (await cur(s)).slot;
  check(slot2 === slot && fresh(next), 'erased, and a new world with the same seed in the same slot: everything begins again (slot ' + slot2 + ', ' + short(next, FRESH) + ')');
  await leaveToTitle(s); await listChoose(s, 0, 2); await press(s, BTN.A, 4); await run(s, 4, 0); await holdA(s, 95); await toTitle(s); await run(s, 60, 0); await flush(s); await listPlay(s, 0); const home = await st(s);
  check((await cur(s)).id === 4000 && fresh(home), 'the first world erased and begun again: its own first day, its gentle night, its pick (' + short(home, FRESH) + ')'); end(x);
  const again = async (src) => {
    const y = await start(src); let z = y.s; await HOME(z); const near = async () => { z.cmd(956, 1); const e = (await tk(z, 0)).extra; await hutWait(z, 1, e); z.cmd(956, 1); return (await tk(z, 0)).extra; };
    const e0 = await near(); await cmd(z, 951, 1); const mark = [e0[0], e0[1] + 6, e0[2] - 8]; await cmd(z, 16, ...mark, K.B_BRICKS); await run(z, 5, 0); await cmd(z, 17); await run(z, 40, 0); await flush(z); y.host.bs.damaged[3] = true;
    z = y.s = await reboot(y.host, src); await press(z, BTN.A, 6); await press(z, BTN.A, 6); await untilMode(z, M_PLAY, 3000); await run(z, 20, 0); const q = await st(z), e1 = await near(), stands = (await H.cellAt(z, ...mark)) === K.B_BRICKS; if (process.env.OWN_DEBUG) console.log('  ', JSON.stringify([e0, mark, e1, stands, (await cur(z))])); end(y); return { e0, q, e1, stands };
  };
  const r = await again(CART); check(r.e0[3] === 1 && r.e0[5] === K.B_WORKSTONE && r.q.pick === 0 && r.stands && r.e1[3] === 1 && r.e1[4] === 0 && r.e1[5] === K.B_WORKSTONE, 'a run begun again on the land of a damaged save finds the bench, and a pick on it (' + JSON.stringify([r.e0.slice(3), r.q.pick, r.e1.slice(3)]) + ')');
  const c = await again(mutate(CART, 'if (vox_get(hx + 2, hy, hz - 3) == B_WORKSTONE) { hb_put = hb_put | (1 << i); return; }', '')); control(c.e1[4] === 1, 'the bench of the run before is taken for somebody\'s house: no pick');
}

// ---- the day in the list ----
async function days(src) {
  const x = await start(src); let s = x.s; await hour(s, 0, 40000); await leaveToTitle(s); await openList(s); await newWorld(s, { name: 'ONE', seed: '42' }); await hour(s, 0, 40000); await cmd(s, 17); await run(s, 30, 0); await leaveToTitle(s);
  const o = { left: (await worlds(s)).w.map((w) => w.day) }; s = x.s = await reboot(x.host, src); o.reread = (await worlds(s)).w.map((w) => w.day);
  await flush(s); x.host.bs.slots[4] = { a: null, b: null }; s = x.s = await reboot(x.host, src); o.lost = (await worlds(s)).w.map((w) => w.day).sort(); end(x); return o;
}
async function listSection() {
  section('the day in the list');
  const o = await days(CART); check(['left', 'reread', 'lost'].every((k) => o[k].join() === '1,1'), 'late on the longer first day the list says DAY 1: on leaving, after a restart, and made anew from the blocks (' + JSON.stringify(o) + ')');
  const c = await days(mutate(mutate(CART, 'wd_tell(max(l[2] - g_t0, 0) / DAY_TICKS);', 'wd_tell(l[2] / DAY_TICKS);'), 'max_i64(get32(a, 2) - LL_FIRST_DAY, 0) / DAY_TICKS + 1); }', 'max_i64(get32(a, 2), 0) / DAY_TICKS + 1); }')); control(c.reread.includes(2) && c.lost.includes(2), 'the clock instead of the calendar: DAY 2 (' + JSON.stringify(c) + ')');
}

// ---- a newcomer; the D-pad alone ----
async function firstSection() {
  section('a newcomer, and the D-pad alone');
  { const host = new Host(), s = await boot(host); let list = false, n = 0, q = await tk(s, 0); while (q.mode !== 1 && n++ < 4000) { q = await tk(s, 0); list = list || q.mode === K.M_WORLDS; } await run(s, 5, 0); await tk(s, bit(BTN.A)); let k = 1; q = await tk(s, 0); while (q.mode !== M_PLAY && k++ < 60) { q = await tk(s, 0); list = list || q.mode === K.M_WORLDS; }
    check(q.mode === M_PLAY && !list && fresh(await st(s)), 'the first start: the title, one press, and one plays; the list is never in the way (' + k + ' ticks)'); host.drv.unbind(); }
  H.setDirs('dpad'); const host = new Host(), s = await boot(host); await toTitle(s); const mode = async () => (await tk(s, 0)).mode, seen = [];
  await press(s, BTN.SELECT, 6); seen.push(await mode()); await press(s, BTN.SELECT, 6); seen.push(await mode()); await press(s, BTN.DOWN, 6); seen.push(await mode()); await press(s, BTN.SELECT, 6); seen.push(await mode()); await run(s, 10, 0); seen.push(await mode());
  check(seen.join() === [K.M_SET, 1, K.M_WORLDS, 1, 1].join(), 'on the title SELECT opens the settings and leaves them; DOWN opens the list and SELECT leaves it, to the title and no farther (' + seen + ')');
  await press(s, BTN.UP, 6); await press(s, BTN.B, 6); await press(s, BTN.A, 6); await untilMode(s, M_PLAY, 400); await run(s, 10, 0); const play = await st(s);
  await press(s, BTN.START, 6); await press(s, BTN.A, 6); const bag = await st(s); await press(s, BTN.SELECT, 6); const make = await st(s); await press(s, BTN.SELECT, 6); const again = await st(s); await press(s, BTN.B, 6); const out = await st(s); await run(s, 20, 0); const still = await st(s); await press(s, BTN.SELECT, 6); const led = await st(s);
  check(play.mode === M_PLAY && bag.mode === K.M_BAG && bag.bag === 0 && make.mode === K.M_BAG && make.bag === 1 && again.bag === 0 && out.mode === M_PLAY && still.mode === M_PLAY && led.mode === K.M_LEDGER, 'in the satchel SELECT turns to the make page and back, B closes it, and in play SELECT is the ledger (' + [play, bag, make, again, out, still, led].map((q) => q.mode + ':' + q.bag).join(' ') + ')');
  H.setDirs('pad'); host.drv.unbind();
}

// ---- the huts of many lands ----
async function hutWait(s, i, e) { for (let k = 0; k < 900; k++) { await cmd(s, 120, e[0], 58, e[2] - 40, 32768, 0); s.cmd(956, i); const q = (await tk(s, 0)).extra; if (q[3] === 1) return q; } return null; }
async function hutsSection() {
  const n = +(process.env.WORLDS || 12); section('the benches of ' + n + ' lands'); const bad = []; let set = 0;
  for (let w = 0; w < n; w++) {
    const seed = w === 0 ? 1 : (w * 86028121 + 77) % 1073741823, x = await start(CART, { settings: { 12: seed, 14: 1 } }), s = x.s; await cmd(s, 88); const is = (await cur(s)).seed;
    for (let i = 0; i < 3; i++) { s.cmd(956, i); const e = (await tk(s, 0)).extra, q = await hutWait(s, i, e); await cmd(s, 33); if (is !== seed || !q || q[4] !== 0 || q[5] !== K.B_WORKSTONE || q[6] !== 1) bad.push(seed + '/' + i + ':' + JSON.stringify(q)); else set++; }
    end(x);
  }
  // a player's own wall beside the door, of the ground's own kind: it stays, and no bench is set over it
  { const x = await start(CART), s = x.s; await cmd(s, 88); s.cmd(956, 1); const e = (await tk(s, 0)).extra; await hutWait(s, 1, e); await cmd(s, 16, e[0] + 2, e[1], e[2] - 3, 0);
    for (let y = 0; y < 5; y++) await cmd(s, 16, e[0] + 2, e[1] + y, e[2] - 4, K.B_LOAM); await cmd(s, 960); const q = await hutWait(s, 1, e), wall = []; for (let y = 0; y < 5; y++) wall.push(await H.cellAt(s, e[0] + 2, e[1] + y, e[2] - 4));
    check(q && q[4] === 1 && wall.every((v) => v === K.B_LOAM), 'where somebody has built a wall of loam beside the door it stays, and no bench is set (' + JSON.stringify([q && q.slice(3), wall]) + ')'); end(x); }
  check(bad.length === 0, 'on ' + n + ' lands ' + set + ' of ' + 3 * n + ' huts have their workstone with a pick on it and an open way to the door (' + bad.slice(0, 6).join(' ') + ')');
}

async function main() {
  M = await require(H.MODULE)(); H.setModule(M);
  const S = { clean: cleanSection, dead: deadSection, gentle: gentleSection, erase: eraseSection, list: listSection, first: firstSection, huts: hutsSection };
  for (const [n, f] of Object.entries(S)) if (!ONLY || ONLY.includes(n)) await f();
  console.log('cairnlight_own_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ')' : 'PASS (' + checks + ' checks)'));
}
main().then(() => process.exit(fails ? 1 : 0)).catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_own_test: FAIL (exception)'); process.exit(1); });
