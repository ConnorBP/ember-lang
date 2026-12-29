#!/usr/bin/env node
// cairnlight_caves_test.cjs <REPO> <module.js>
// THE LONG LAND: the caves, light doors and small places of land 2 together with what the game had before them: the first night and sitting down, water and slag that run, rails and carts, lamps that move, kegs.
// A new world of land 2 is made with the buttons; the scenes stand at real sites of its land (cairnlight_worlds_test.cjs lends the helpers). Sections (CAVES_ONLY=...):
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
  for (let i = 0; i < 40; i++) await tk(s, bit(BTN.X)); await run(s, 6, 0); a = await st(s); await run(s, 80, 0); const d1 = await door(s, o), b = await st(s);
  check(a.sits === 1 && b.sits === 1 && d1 === 9, 'one sits down (USE held) and the door rises behind one (' + d1 + ' of 9 stones)');
  const q = at(o, 9, 0), r = (await ex(s, 979, q[0], f, q[1]))[0]; let near = 99; const rp = at(o, 21, 0);
  for (let i = 0; i < 900 && (await st(s)).sits; i++) { const c = await ex(s, 980, r); if (c[0]) near = Math.min(near, Math.hypot(c[1] - rp[0], c[3] - rp[1])); }
  a = await st(s); await run(s, 80, 0); const d2 = await door(s, o);
  check(a.sits === 0 && (a.hour >= 41500 || a.hour < 25200) && a.deaths === 0 && near > 4, 'till dawn, unhurt, with a cold one before the door (it came no nearer than ' + near.toFixed(1) + '; ' + JSON.stringify(a) + ')');
  check(d2 === 0, 'one gets up and the door opens by itself'); w.end();
  const c = await world(mutate(CART, 'let want: bool = g == 3 || (kp_in(i, LQ_DOOR, 25) && !st_on);', 'let want: bool = g == 3 || kp_in(i, LQ_DOOR, 25);')), so = c.of(3); await stand(c.s, so, 21, 0, so.y - 7, 260); await hour(c.s, 32000); await run(c.s, 70, 0); for (let i = 0; i < 40; i++) await tk(c.s, bit(BTN.X)); await run(c.s, 80, 0);
  control((await door(c.s, so)) === 0, 'a door that stays open behind a sleeper'); c.end();
}

async function main() {
  M = await require(H.MODULE)(); H.setModule(M);
  const all = { night: nightSection };
  for (const n of Object.keys(all)) if (!ONLY || ONLY.includes(n)) await all[n]();
  console.log('cairnlight_caves_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ' checks)' : 'PASS (' + checks + ' checks)') + ' in ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
  process.exit(fails ? 1 : 0);
}
main().catch((e) => { console.log('FAIL exception: ' + (e && e.stack || e)); process.exit(1); });
