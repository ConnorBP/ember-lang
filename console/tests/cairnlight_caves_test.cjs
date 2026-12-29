#!/usr/bin/env node
// cairnlight_caves_test.cjs <REPO> <module.js>
// THE LONG LAND: the caves, light doors and small places of land 2 together with what the game had before them: the first night and sitting down, water and slag that run, rails and carts, lamps that move, kegs.
// A new world of land 2 is made with the buttons; the scenes stand at real sites of its land (cairnlight_worlds_test.cjs lends the helpers). Sections (CAVES_ONLY=...):
//   first     the first minutes on LANDS=n lands (default 6): the huts with their benches, the old line beside home's fire and the sites of land 2 keep out of one another's way; the nearest mouth can be walked to
//   night     a hall with a light in it and a keeper's room are safe places by night; the door shuts behind one who sits down, keeps a cold one out, and opens when one gets up
//   wet       water poured down the way of a mouth fills the hall and comes to rest; slag that meets it sets; a door rises through water
//   rail      a line runs down a mouth's way into the hall and out again; the cart on the stub of an old line is there once
//   door      the lamp of a cart and of a boat opens a light door; a keg breaks neither the door nor the room
// A control for each guard. ASCII only. Prints "cairnlight_caves_test: PASS".
'use strict';
const H = require('./cairnlight_worlds_test.cjs');
const { K, BTN, bit, CART, mutate, Host, boot, tk, run, cmd, press, openList, toTitle, newWorld, leaveToTitle, playWorld, cur, cellAt } = H;
const ONLY = process.env.CAVES_ONLY ? process.env.CAVES_ONLY.split(',') : null, SEED = process.env.SEED || '5', DAY = 43200;
let M, fails = 0, checks = 0; const t0 = Date.now();
const check = (ok, name) => { checks++; if (ok) console.log('ok ' + name); else { fails++; console.log('FAIL ' + name); } return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
H.setOps(`
    if (op == 970) { let a: i64 = lq_site(load(51), load(52)); tracen(lq_k[a]); tracen(lq_x[a]); tracen(lq_y[a]); tracen(lq_z[a]); tracen(lq_dx[a]); tracen(lq_dz[a]); tracen(lq_a[a]); }
    if (op == 971) { tracen(g_where); tracen(warmth_rate()); tracen(nt_v); tracen(st_here() ? 1 : 0); tracen(st_on ? 1 : 0); tracen(day_t()); tracen(day_index()); tracen(g_px >> 8); tracen(g_py >> 8); tracen(g_pz >> 8); tracen(g_warm); tracen(kp_i); tracen(g_mode); tracen(night_level()); tracen(st_may() ? 1 : 0); tracen(kp_page); tracen(g_deaths); }
    if (op == 972) { vox_set(load(51), load(52), load(53), B_TRACK + load(54)); }
    if (op == 973) { tk_settle(load(51), load(52), load(53)); }
    if (op == 974) { tracen(ct_put(load(51), load(52), load(53), load(54))); }
    if (op == 975) { let n975: i64 = thing_near(load(51), load(52), load(53), CT_KIND); for (let mut i: i64 = 0; i < n975; i += 1) { let t: i64 = thing_nth(i); tracen(t); for (let mut k: i64 = 1; k < 6; k += 1) { tracen(thing_get(t, k)); } } }
    if (op == 976) { thing_set(load(51), 5, load(52)); }
    if (op == 977) { thing_del(load(51)); }
    if (op == 978) { let mut n: i64 = 0; let mut w: i64 = 0; for (let mut x: i64 = load(51) - 9; x <= load(51) + 9; x += 1) { for (let mut z: i64 = load(53) - 9; z <= load(53) + 9; z += 1) { for (let mut y: i64 = load(52); y < load(52) + 7; y += 1) { let v: i64 = vox_get(x, y, z); if (is_water(v)) { w += 1; } if (is_slag(v)) { n += 1; } if (v == B_CLINKER) { n += 1000; } } } } tracen(w); tracen(n); }
    if (op == 979) { let i979: i64 = c_add(K_RIMER, load(51) * 256 + 128, load(52) * 256, load(53) * 256 + 128); tracen(i979); }
    if (op == 980) { tracen(c_k[load(51)]); tracen(c_x(load(51)) >> 8); tracen(c_y(load(51)) >> 8); tracen(c_z(load(51)) >> 8); }
    if (op == 981) { ct_board(load(51)); tracen(ct_on ? 1 : 0); }
    if (op == 982) { lk_fuse(load(51), load(52), load(53), load(54)); }
    if (op == 983) { tracen(vox_info(16)); }
    if (op == 987) { fi_sync(); let t987: i64 = fi_ti(0, 0); if (t987 >= 0) { fi_catch(t987, false); } }
    if (op == 984) { lamp_moving(load(51) * 256 + 128, load(52) * 256, load(53) * 256 + 128, 11, 12); }
    if (op == 988) { let i988: i64 = bt_put(load(51), load(52), load(53), 0); bo_board(i988); tracen(bt_on ? i988 : 0); }
    if (op == 989) { home_hut(load(51)); tracen(g_hh_x); tracen(g_hh_y); tracen(g_hh_z); tracen((hb_put >> load(51)) & 1); tracen((hb_took >> load(51)) & 1); tracen(vox_get(g_hh_x + 2, g_hh_y, g_hh_z - 3)); let mut free: i64 = 1; for (let mut z: i64 = g_hh_z - 5; z < g_hh_z - 2; z += 1) { let l: i64 = hb_level(g_hh_x, g_hh_y, z); if (vox_get(g_hh_x, l, z) != B_AIR || vox_get(g_hh_x, l + 1, z) != B_AIR) { free = 0; } } tracen(free); }
    if (op == 990) { tracen(march_x(0, 0)); tracen(march_z(0, 0)); tracen(ck_intro_done); for (let mut k: i64 = 0; k < 6; k += 1) { let z: i64 = march_z(0, 0) + (k < 3 ? 0 - 12 - 6 * k : 6 * k - 6); for (let mut x: i64 = march_x(0, 0) - 18; x < march_x(0, 0) + 18; x += 1) { let mut y: i64 = 58; while (y > 8 && !tk_is(vox_get(x, y, z))) { y -= 1; } if (y > 8) { tracen(x); tracen(y); tracen(z); } } } }
    if (op == 991) { let a: i64 = lq_site(load(51), load(52)); tracen(lq_k[a]); tracen(lq_x[a]); tracen(lq_z[a]); tracen(lq_x0[a]); tracen(lq_z0[a]); tracen(lq_x1[a]); tracen(lq_z1[a]); }
    if (op == 985) { ct_on = false; }
    if (op == 986) { let i986: i64 = kp_i >= 9 ? 4 : 0; tracen(kp_k[i986]); tracen(kp_glow[i986]); tracen(kp_sl_i); tracen(kp_i); }
`.replace(/    if \(op == 983\).*\n/, ''));
const NV_SAFE = 6;          // (long_night.ember: "you are safe in here")
const ex = async (s, ...a) => { s.cmd(...a); return (await tk(s, 0)).extra; };
const st = async (s) => { const e = await ex(s, 971), k = ['where', 'rate', 'word', 'here', 'sits', 'hour', 'day', 'x', 'y', 'z', 'warm', 'lots', 'mode', 'night', 'may', 'page', 'deaths'], o = {}; k.forEach((n, i) => { o[n] = e[i]; }); return o; };
async function world(src) {
  const host = new Host(), s = await boot(host, src); await toTitle(s); await openList(s); await newWorld(s, { name: 'CAVES', seed: SEED }); await cmd(s, 88); await cmd(s, 33); await cmd(s, 987); await run(s, 20, 0);          // home's fire burns: the first day is under way
  const sites = []; for (let r = 0; r < 16; r++) for (let lx = -r; lx <= r; lx++) for (let lz = -r; lz <= r; lz++) { if (Math.max(Math.abs(lx), Math.abs(lz)) !== r) continue; const e = await ex(s, 970, lx, lz); if (e[0] >= 0) sites.push({ k: e[0], x: e[1], y: e[2], z: e[3], dx: e[4], dz: e[5], a: e[6] }); }
  const w = { host, s, sites, of: (k, n) => { const l = sites.filter((o) => o.k === k); if (!l[n || 0]) throw new Error('no site of kind ' + k); return l[n || 0]; } }; w.end = () => host.drv.unbind(); return w;
}
const at = (o, u, v) => [o.x + o.dx * u + o.dz * v, o.z + o.dz * u + o.dx * v];
const put = async (s, o, u, v, y, id) => { const p = at(o, u, v); await cmd(s, 16, p[0], y, p[1], id); };
const get = async (s, o, u, v, y) => { const p = at(o, u, v); return cellAt(s, p[0], y, p[1]); };
async function stand(s, o, u, v, y, wait) {          // one stands at u, v of the site, the land round one ready, nobody cold about
  const p = at(o, u, v); for (let n = 0; n < 4000; n++) { await cmd(s, 120, p[0], y, p[1], 0, 0); await cmd(s, 19); await cmd(s, 21, 600, 0); if (n > 4 && M._ec_vox_info(9) >= 64) break; }
  await cmd(s, 88); await cmd(s, 33); await run(s, wait === undefined ? 180 : wait, 0);
}
const hour = async (s, h) => { const d = (await st(s)).day; await cmd(s, 3, d * DAY + h); await cmd(s, 21, 600, 0); await cmd(s, 88); };
const door = async (s, o) => { let n = 0; for (let v = -1; v <= 1; v++) for (let y = 0; y < 3; y++) if ((await get(s, o, 16, v, o.y - 7 + y)) === K.B_LDOOR) n++; return n; };

async function firstSection() {
  const n = +(process.env.LANDS || 6), bad = [], far = []; section('first: ' + n + ' lands');
  for (let q = 0; q < n; q++) {
    const seed = (q * 86028121) % 1073741823 + q * 13 + 3, host = new Host(), s = await boot(host); await toTitle(s); await openList(s); await newWorld(s, { name: 'T', seed: String(seed) }); H.calm(); const c = await cur(s); if (c.ver !== H.NEW || c.seed !== seed) bad.push(seed + ' is ' + JSON.stringify(c));
    const see = async (x, z, yaw) => { for (let i = 0; i < 4000; i++) { await cmd(s, 120, x, 58, z, yaw, 0); await cmd(s, 19); await cmd(s, 21, 600, 0); await cmd(s, 88); if (i > 4 && M._ec_vox_info(9) >= 96) break; } };
    const sites = []; for (let lx = -7; lx <= 7; lx++) for (let lz = -7; lz <= 7; lz++) { const e = await ex(s, 991, lx, lz); if (e[0] >= 0) sites.push(e); } const hit = (x, z, m) => sites.some((e) => x >= e[3] - m && x <= e[5] + m && z >= e[4] - m && z <= e[6] + m);
    let l = await ex(s, 990); const tx = l[0], tz = l[1];
    for (let i = 0; i < 3; i++) { let e = await ex(s, 989, i); await see(e[0], e[2] - 20, 32768); await run(s, 40, 0); e = await ex(s, 989, i); if (e[3] !== 1 || e[4] !== 0 || e[5] !== K.B_WORKSTONE || e[6] !== 1 || hit(e[0], e[2], 4)) bad.push(seed + ' hut ' + i + ' ' + JSON.stringify(e)); }
    await see(tx, tz - 40, 32768); for (let i = 0; i < 30 && !l[2]; i++) { await cmd(s, 120, tx, 30, tz - 40, 32768, 0); await cmd(s, 987); await run(s, 20, 0); l = await ex(s, 990); if (i % 8 === 7) await see(tx + (i % 16 === 7 ? -46 : 46), tz, 0); }
    let cells = 0; for (let i = 3; i < l.length; i += 3) { cells++; if (hit(l[i], l[i + 2], 0)) { bad.push(seed + ' the line runs through a site'); break; } } if (l[2] !== 1 || cells !== 12) bad.push(seed + ' line ' + l[2] + ' of ' + cells);
    far.push(Math.round(Math.min(...sites.filter((e) => e[0] < 5).map((e) => Math.hypot(e[1] - tx, e[2] - tz))))); host.drv.unbind();
  }
  far.sort((a, b) => a - b); check(bad.length === 0 && far[n - 1] < 260, 'on ' + n + ' lands every hut has its bench and an open door, the old line its twelve pieces, and no site stands in their way; the nearest mouth is ' + far[0] + ' to ' + far[n - 1] + ' blocks from home, ' + far[n >> 1] + ' in the middle (' + bad.slice(0, 5).join('; ') + ')');
}
async function nightSection() {
  section('night');
  const w = await world(CART), s = w.s; let o = w.of(0), f = o.y - o.a;
  await hour(s, 32000); await stand(s, o, 17, 0, f); await cmd(s, 21, 600, 0); let a = await st(s);
  check(a.where === 5 && a.rate > 0 && a.here === 1 && a.word === NV_SAFE, 'by night beside the glowing pillar of a hall: warm, "you are safe in here", and one may sit (' + JSON.stringify(a) + ')');
  await stand(s, o, -6, 0, o.y + 1); await run(s, 60, 0); a = await st(s); check(a.where < 2 && a.word !== NV_SAFE, 'before the mouth one is not (' + a.where + ' ' + a.word + ')');
  // the keeper's room
  o = w.of(3); f = o.y - 7; await stand(s, o, 21, 0, f, 260); await hour(s, 32000); await run(s, 70, 0); a = await st(s); const d0 = await door(s, o);
  check(a.where === 2 && a.here === 1 && a.word === NV_SAFE, 'a keeper\'s room is a shut place by night: safe, and one may sit down (' + JSON.stringify(a) + ')');
  check(d0 === 0, 'nobody is locked in: the door stands open for one who is about in the room');
  await put(s, o, 20, 2, f, K.B_LAMP);          // (a lamp beside one keeps the door from nothing)
  for (let i = 0; i < 40; i++) await tk(s, bit(BTN.X)); await run(s, 6, 0); a = await st(s); await run(s, 80, 0); const d1 = await door(s, o), b = await st(s);
  check(a.sits === 1 && b.sits === 1 && d1 === 9, 'one sits down (USE held) and the door rises behind one (' + d1 + ' of 9 stones)');
  const q = at(o, 9, 0), r = (await ex(s, 979, q[0], f, q[1]))[0]; let near = 99; const rp = at(o, 21, 0);
  for (let i = 0; i < 900 && (await st(s)).sits; i++) { const c = await ex(s, 980, r); if (c[0]) near = Math.min(near, Math.hypot(c[1] - rp[0], c[3] - rp[1])); }
  a = await st(s); await run(s, 80, 0); const d2 = await door(s, o);
  check(a.sits === 0 && (a.hour >= 41500 || a.hour < 25200) && a.deaths === 0 && near > 4, 'till dawn, unhurt, with a cold one before the door (it came no nearer than ' + near.toFixed(1) + '; ' + JSON.stringify(a) + ')');
  check(d2 === 0, 'one gets up and the door opens by itself'); w.end();
  const c = await world(mutate(CART, 'return kp_in(i, LQ_DOOR, 25) ? !st_on : g == 3; }', 'return g == 3 || kp_in(i, LQ_DOOR, 25); }')), so = c.of(3); await stand(c.s, so, 21, 0, so.y - 7, 260); await hour(c.s, 32000); await run(c.s, 70, 0); for (let i = 0; i < 40; i++) await tk(c.s, bit(BTN.X)); await run(c.s, 80, 0);
  control((await door(c.s, so)) === 0, 'a door that stays open behind a sleeper'); c.end();
}

const lvl = (o, u) => o.y - Math.max(0, Math.min(u - 2, o.a));          // the floor of a mouth's way at u
const wet = async (s, o) => { const p = at(o, 20, 0), e = await ex(s, 978, p[0], o.y - o.a, p[1]); return { water: e[0], slag: e[1] % 1000, clinker: Math.floor(e[1] / 1000) }; };
const rest = async (s, n) => { for (let i = 0; i < n; i += 200) { await cmd(s, 21, 600, 0); await cmd(s, 41); await run(s, Math.min(200, n - i), 0); } };          // time goes by and does the player no harm
async function wetSection() {
  section('wet');
  const w = await world(CART), s = w.s; let o = w.of(4), f = o.y - o.a;
  await stand(s, o, 10, 0, lvl(o, 10)); const dry = await wet(s, o); await put(s, o, 4, 0, lvl(o, 4) + 1, K.B_WATER); await rest(s, 2400); const a = await wet(s, o); await rest(s, 300); const b = await wet(s, o);
  check(dry.water === 0 && a.water > 12 && b.water === a.water, 'a spring poured out in the mouth runs down the way into the hall and comes to rest there (' + dry.water + ' ' + a.water + ' ' + b.water + ' cells)');
  await put(s, o, 23, 2, f, K.B_SLAG); await rest(s, 1500); const c = await wet(s, o);
  check(c.slag + c.clinker > 0 && c.clinker > 0, 'slag in the wet hall sets where the water meets it (' + JSON.stringify(c) + ')');
  await put(s, o, 4, 0, lvl(o, 4) + 1, 0); await put(s, o, 23, 2, f, 0); await rest(s, 6000); const d = await wet(s, o);
  check(d.water === 0 && d.slag === 0, 'both springs taken away: the hall runs dry (' + JSON.stringify(d) + ')');
  // the light door: water stands before it, a lamp opens it, the water runs in; the lamp goes and the stone rises through the water
  o = w.of(3); f = o.y - 7; await stand(s, o, 9, 0, f, 260); await put(s, o, 12, 0, f, K.B_WATER); await rest(s, 300);
  const inside = async () => { let n = 0; for (let u = 17; u < 23; u++) for (let v = -2; v <= 2; v++) { const x = await get(s, o, u, v, f); if (x === K.B_WATER || x === K.B_RUN) n++; } return n; };
  const i0 = await inside(), d0 = await door(s, o); await put(s, o, 14, 1, f + 2, K.B_LAMP); await rest(s, 300); const i1 = await inside(), d1 = await door(s, o); await put(s, o, 14, 1, f + 2, 0); await rest(s, 160); const d2 = await door(s, o); await rest(s, 400); const i2 = await inside();
  check(i0 === 0 && d0 === 9 && d1 === 0 && i1 > 3 && d2 === 9 && i2 === 0, 'the shut door holds water back, the open one lets it in, and it rises through the water again: the room runs dry (' + [i0, d0, d1, i1, d2, i2].join(' ') + ')');
  w.end();
}
// the cart that still rolls on the stub of an old line: there when one comes near, once; whoever takes it away finds none the next time
async function stub(src) {
  const w = await world(src), R = {}; let s = w.s; const o = w.of(8), carts = async () => { const e = await ex(s, 975, o.x, o.z, 24), l = []; for (let i = 0; i < e.length; i += 6) l.push(e.slice(i, i + 6)); return l; };
  await stand(s, o, 0, 6, o.y + 1, 260); R.first = await carts(); R.real = await cellAt(s, o.x - 4, o.y, o.z); R.want = [o.x - 4, o.y, o.z];
  if (!R.first.length) { w.end(); return R; }
  await cmd(s, 976, R.first[0][0], 5000); let far = -99; for (let i = 0; i < 200; i++) { const c = (await carts())[0]; far = Math.max(far, c ? c[1] - o.x : -99); } R.far = far;
  await cmd(s, 17); await run(s, 20, 0); await leaveToTitle(s); await playWorld(s); await run(s, 300, 0); R.again = (await carts()).length;
  await cmd(s, 977, (await carts())[0][0]); await cmd(s, 17); await run(s, 20, 0); await leaveToTitle(s); await playWorld(s); await run(s, 300, 0); R.taken = (await carts()).length; w.end(); return R;
}
async function stubSection() {
  const R = await stub(CART);
  check(R.real === K.B_TRACK + 1 && R.first.length === 1 && R.first[0].slice(1, 4).join() === R.want.join(), 'on the stub of an old line stands a cart (' + JSON.stringify(R.first) + ')');
  check(R.far >= 6 && R.far <= 8 && R.again === 1 && R.taken === 0, 'it still rolls, to the end of the rails; there is one, not two, after the next start, and none once it was taken away (' + [R.far, R.again, R.taken].join(' ') + ')');
  const Rc = await stub(mutate(CART, 'if (thing_put(K_DONE, x - 10, y + 1, z, 0, 0, 0, 0) != 0) { ct_put(x - 4, y, z, 1); }', 'ct_put(x - 4, y, z, 1);')); control(Rc.again === 2, 'a stub that forgets its cart was there (' + JSON.stringify(Rc) + ')');
}
async function doorSection() {
  section('door');
  const w = await world(CART), s = w.s, o = w.of(3), f = o.y - 7; await stand(s, o, 9, 0, f, 260); const shell = async () => { let h = 7; for (let u = 16; u <= 25; u++) for (let v = -4; v <= 4; v++) for (let y = -2; y <= 4; y++) { const edge = u === 16 || u === 25 || Math.abs(v) === 4 || y === -2 || y === 4; if (edge) h = (h * 31 + (await get(s, o, u, v, f + y)) + 1) & 0x3fffffff; } return h; };
  // a cart comes down the corridor with somebody in it: its lamp opens the door
  for (let u = 9; u <= 15; u++) { const p = at(o, u, 0); await cmd(s, 972, p[0], f, p[1], o.dx !== 0 ? 1 : 0); await put(s, o, u, 0, f + 1, 0); } for (let u = 9; u <= 15; u++) { const p = at(o, u, 0); await cmd(s, 973, p[0], f, p[1]); }
  const dir = o.dx > 0 ? 1 : o.dx < 0 ? 3 : o.dz > 0 ? 0 : 2, p = at(o, 9, 0), d0 = await door(s, o), c = (await ex(s, 974, p[0], f, p[1], dir))[0]; const on = (await ex(s, 981, c))[0]; await cmd(s, 9, dir * 16384, 0); await run(s, 60, 0); const da = await door(s, o); await cmd(s, 976, c, 2500); await run(s, 200, 0); const d1 = await door(s, o);
  check(d0 === 9 && on === 1 && d1 === 0, 'by day under the ground a ridden cart has its lamp lit: it opens the door when it comes near (' + [d0, on, da, d1].join(' ') + ')');
  await cmd(s, 985); await cmd(s, 977, c); for (let u = 9; u <= 15; u++) await put(s, o, u, 0, f, 0); await stand(s, o, 9, 0, f, 200);
  // a keg before the door, and one in the room
  const h0 = await shell(), e0 = await door(s, o); await put(s, o, 15, 0, f, K.B_KEG); const k = at(o, 15, 0); await stand(s, o, 1, 0, o.y, 30); await cmd(s, 982, k[0], f, k[1], 20); await rest(s, 60); let flash = 9; for (let i = 0; i < 12; i++) { flash = Math.min(flash, await door(s, o)); await run(s, 6, 0); } await rest(s, 400); const h1 = await shell(), e1 = await door(s, o), gone = await get(s, o, 15, 0, f);
  check(e0 === 9 && gone !== K.B_KEG && e1 === 9 && h0 === h1, 'a keg before the door: the stone stands, the shell of the room is whole (' + [e0, flash, e1, gone, h0 === h1].join(' ') + ')');
  await put(s, o, 21, 0, f, K.B_KEG); const m = at(o, 21, 0); await cmd(s, 982, m[0], f, m[1], 20); await rest(s, 600); const h2 = await shell(), desk = [await get(s, o, 24, 0, f), await get(s, o, 21, 0, f)], e2 = await door(s, o);
  check(desk[1] === 0 && e2 === 9 && h0 === h2, 'a keg in the room: its walls and its door hold (' + JSON.stringify([desk, e2, h0 === h2]) + ')');
  await stand(s, o, 20, 0, f, 260); const a = await st(s); const e3 = await door(s, o); check(e3 === 0 && a.deaths === 0, 'and whoever stands in the hole in its floor afterwards is not locked in (' + e3 + ' ' + JSON.stringify(a) + ')');
  // a boat in the flooded corridor, by day
  const w2 = await world(CART), s2 = w2.s, o2 = w2.of(3), f2 = o2.y - 7; await stand(s2, o2, 9, 0, f2, 260); for (let u = 9; u <= 15; u++) for (let v = -1; v <= 1; v++) await put(s2, o2, u, v, f2, K.B_WATER);
  const b = at(o2, 11, 0), id = (await ex(s2, 988, b[0], f2 + 1, b[1]))[0]; await run(s2, 200, 0); const db = await door(s2, o2);
  check(id > 0 && db === 0, 'a boat on the flooded corridor: its lantern opens the door, as the page says (' + [id, db].join(' ') + ')'); w2.end(); w.end();
}
async function railSection() {
  section('rail');
  const w = await world(CART), s = w.s; let o = w.of(4), f = o.y - o.a; const B = [0, 0, 0, 0, 0, 1, 1, 1, 0, 0, -1, -1, -1, 0, 0], mid = (u) => (B[Math.max(0, Math.min(u, 14))] || 0) * q;
  await stand(s, o, 8, 0, lvl(o, 8)); const q = (await get(s, o, 6, 2, lvl(o, 6))) === 0 ? 1 : -1;
  const line = []; for (let u = -4; u <= 21; u++) { if (u > 0 && mid(u) !== mid(u - 1)) line.push([u, mid(u - 1), lvl(o, u)]); line.push([u, mid(u), lvl(o, u)]); }          // down the way as it winds, a block a step, and through the hall
  for (const [u, v, y] of line) { const p = at(o, u, v); await cmd(s, 972, p[0], y, p[1], 0); await put(s, o, u, v, y + 1, 0); await put(s, o, u, v, y + 2, 0); }
  for (const [u, v, y] of line) { const p = at(o, u, v); await cmd(s, 973, p[0], y, p[1]); }
  const p0 = at(o, -3, 0), dir = o.dx > 0 ? 1 : o.dx < 0 ? 3 : o.dz > 0 ? 0 : 2; await stand(s, o, 12, mid(12) + 1, lvl(o, 12), 60);
  const c = (await ex(s, 974, p0[0], o.y, p0[1], dir))[0]; const where = async () => { const e = await ex(s, 975, p0[0], p0[1], 60); return { x: e[1], y: e[2], z: e[3], a: e[4], v: e[5], u: (e[1] - o.x) * o.dx + (e[3] - o.z) * o.dz }; };
  await cmd(s, 976, c, 3000); let far = -9, fast = 0, r; for (let i = 0; i < 600; i++) { r = await where(); far = Math.max(far, r.u); fast = Math.max(fast, Math.abs(r.v)); }
  check(c > 0 && far >= 19 && r.y === f, 'a line down the way of a mouth: the cart rolls from the grass through the bends into the hall (' + JSON.stringify([far, fast, r]) + ')');
  // and the player rides it out again: UP held poles it up the way
  const c2 = (await ex(s, 975, p0[0], p0[1], 60))[0]; await cmd(s, 976, c2, 0); const on = (await ex(s, 981, c2))[0]; await cmd(s, 9, ((dir + 2) & 3) * 16384, 0); let top = 99; for (let i = 0; i < 1500; i++) { const e = await tk(s, bit(BTN.UP)); if (i % 20 === 0) { r = await where(); top = Math.min(top, r.u); } } r = await st(s);
  check(on === 1 && r.deaths === 0 && top < 12, 'one rides it back through the hall and up as far as a pole can push it (a block a step is steep: ' + top + ' blocks from the mouth)');
  w.end();
  await stubSection();
}

async function main() {
  M = await require(H.MODULE)(); H.setModule(M);
  const all = { first: firstSection, night: nightSection, wet: wetSection, rail: railSection, door: doorSection };
  for (const n of Object.keys(all)) if (!ONLY || ONLY.includes(n)) await all[n]();
  console.log('cairnlight_caves_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ' checks)' : 'PASS (' + checks + ' checks)') + ' in ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
  process.exit(fails ? 1 : 0);
}
main().catch((e) => { console.log('FAIL exception: ' + (e && e.stack || e)); process.exit(1); });
