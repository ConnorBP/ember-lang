#!/usr/bin/env node
// cairnlight_cords_test.cjs <REPO> <module.js> [--quick]
'use strict';
const B = require('./cairnlight_belts_test.cjs');
const { S, K, belt, crate, spout, held, goods, workOf, countHere, readInto, stand, stick, me, F1, many, off } = B;
const { CART, FLOOR, mutate, rng, cmd, run, tk, same, show, sum } = S;
const QUICK = process.argv.includes('--quick');
const ONLY = (process.env.CORDS_ONLY || '').split(',').filter(Boolean), SKIP = (process.env.CORDS_SKIP || '').split(',').filter(Boolean), asked = new Set();
const want = (n) => { asked.add(n); return (ONLY.length === 0 || ONLY.includes(n)) && !SKIP.includes(n); };
let M, fails = 0, checks = 0;
const t0 = Date.now();
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else if (process.env.VERBOSE) console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const CORD = K.B_CORD, PLATE = K.B_PLATE, PULL = K.B_PULL, LIFT = K.B_LIFT, EYE = K.B_EYE;

S.setMore(B.OPS.replace('fn more_ops(op: i64) {', 'fn more_ops(op: i64) {\n    cd_ops(op);') + `
fn cd_ops(op: i64) {
    if (op == 800) { g_inv_id[23] = load(51); g_inv_n[23] = 1; g_sel = 23; g_force_place = false; let was: i64 = vox_get(load(52), load(53), load(54)); g_msg = 0;          // a block where the test wants it, by the game's own steps
        let ok: bool = place_ok(load(51), load(52), load(53), load(54)); if (ok) { vox_set(load(52), load(53), load(54), load(51)); ll_put(load(51), load(52), load(53), load(54)); on_placed(load(51), load(52), load(53), load(54)); } g_inv_n[23] = 0; g_inv_id[23] = 0; g_sel = 0; tracen(ok ? 1 : 0); tracen(g_msg); }
    if (op == 801) { tracen(cd_n); tracen(cd_i); tracen(cd_qn); tracen(cd_kn); tracen(cd_hn); tracen(cd_dn); tracen(cd_ln); tracen(cd_plates_n); tracen(cd_night ? 1 : 0); tracen(g_lag); tracen(g_play_t); }
    if (op == 802) { for (let mut k: i64 = 0; k < load(54); k += 1) { tracen(vox_get(load(51) + k * load(55), load(52) + k * load(56), load(53) + k * load(57))); } }          // a row of blocks
    if (op == 803) { tracen(cd_use(vox_get(load(51), load(52), load(53)), load(51), load(52), load(53)) ? 1 : 0); }
    if (op == 804) { tracen(g_px); tracen(g_py); tracen(g_pz); tracen(g_ground); tracen(g_warm); tracen(eye_y()); }
    if (op == 805) { for (let mut i: i64 = 0; i < NC; i += 1) { if (c_k[i] != 0) { tracen(c_k[i]); tracen(c_x(i)); tracen(c_y(i)); tracen(c_z(i)); } } }
    if (op == 806) { let c: i64 = at(load(51), load(52), load(53)); g_face = load(54); g_hit = c; g_force_place = load(55) != 0; tracen(place_block() ? 1 : 0); tracen(g_msg); g_force_place = false; }
}
`);
const place = async (s, id, x, y, z) => { const e = await cmd(s, 800, id, x, y, z); return { ok: e[0] === 1, msg: e[1] }; };
const row = (s, x, y, z, n, dx, dy, dz) => cmd(s, 802, x, y, z, n, dx, dy, dz);
const get = async (s, x, y, z) => (await cmd(s, 14, x, y, z, 0))[0];
const info = async (s) => { const e = await cmd(s, 801); return { n: e[0], i: e[1], q: e[2], src: e[3], held: e[4], doors: e[5], lifts: e[6], plates: e[7], night: e[8], lag: e[9], t: e[10] }; };
const use = (s, x, y, z) => cmd(s, 803, x, y, z);
const end = (g) => { if (g.host.drv) g.host.drv.unbind(); };

async function tryOut() {
  section('try');
  const g = await S.fresh(CART), { s, bx, bz } = g;
  // pull, ten cords, a lamp, a door
  console.log(await place(s, PULL, bx + 2, F1, bz + 2));
  for (let k = 0; k < 10; k++) await place(s, CORD, bx + 3 + k, F1, bz + 2);
  await cmd(s, 16, bx + 13, F1, bz + 2, 0);
  console.log(await place(s, K.B_LAMP, bx + 12, F1 + 1, bz + 2), await place(s, K.B_DOOR, bx + 8, F1, bz + 3), await place(s, K.B_DOOR, bx + 8, F1 + 1, bz + 3));
  await run(s, 40, 0);
  const see = async () => [await row(s, bx + 2, F1, bz + 2, 11, 1, 0, 0), await get(s, bx + 12, F1 + 1, bz + 2), await get(s, bx + 8, F1, bz + 3), await get(s, bx + 8, F1 + 1, bz + 3), JSON.stringify(await info(s))];
  console.log(await see());
  console.log(await use(s, bx + 2, F1, bz + 2)); for (let i = 0; i < 4; i++) console.log(await see());
  await run(s, 20, 0); console.log(await see());
  await use(s, bx + 2, F1, bz + 2); await run(s, 20, 0); console.log(await see());
  // a lift beside a cord of eight, a pull at its foot
  const x = bx - 6, z = bz - 4; for (let k = 0; k < 8; k++) await place(s, CORD, x + 1, FLOOR + k, z); await place(s, PULL, x + 2, F1, z); await place(s, LIFT, x, FLOOR, z);
  await cmd(s, 120, x, F1, z, 0, 0); await run(s, 30, 0); console.log(await cmd(s, 804), await row(s, x, FLOOR, z, 9, 0, 1, 0)); await use(s, x + 2, F1, z);
  for (let i = 0; i < 90; i++) { const e = await cmd(s, 804); if (i % 3 === 0) console.log(i, e.join(' '), (await row(s, x, FLOOR, z, 9, 0, 1, 0)).indexOf(LIFT)); }
  await use(s, x + 2, F1, z); for (let i = 0; i < 90; i++) { const e = await cmd(s, 804); if (i % 3 === 0) console.log(i, e.join(' '), (await row(s, x, FLOOR, z, 9, 0, 1, 0)).indexOf(LIFT)); }
  end(g);
}
async function main() {
  M = await S.open();
  if (process.env.TRY) await tryOut();
  for (const n of [...ONLY, ...SKIP]) check(asked.has(n), 'there is a section ' + n);
  if (fails) { console.log('cairnlight_cords_test: FAIL (' + fails + ' of ' + checks + ' checks)'); process.exitCode = 1; }
  else console.log('cairnlight_cords_test: PASS (' + checks + ' checks) in ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
}
if (require.main === module) main().catch((e) => { console.log('FAIL exception ' + (e && e.stack || JSON.stringify(e))); console.log('cairnlight_cords_test: FAIL'); process.exitCode = 1; });
