#!/usr/bin/env node
// cairnlight_awake_test.cjs <REPO> <module.js> [--make-old OLD_CART.ember]
// THE LONG LAND, wave two, joined: how the boat, the kegs, the villages and the lamps play TOGETHER, and what a world of wave one looks like in it (each package has a test of its own).
//   old     a world saved by the game of wave one (console/tests/cairnlight_long_save_w1.json: its block and its regions) comes back with everything in it, plays on, is saved and read again
//   wood    the Emberwood's bowl: why, a question, then the fire AND the leaves; a leaf cut in between is counted anew
//   land    what is kept with a fire (its crate's place, its gift) survives the waking of its village; the bell stays in a blast, one workstone is never lost, nor a made thing that stood
//           once in a house with more kinds than there are heaps, a blaze that no list holds burns out, ash falls, columns that pour are saved
//   sands   the rule's own buried tower: two kegs put down, lit and run from with the buttons open its stairwell, and its bowl takes the flame
//   press   one press of USE has one answer: a bowl or a Wick under the crosshair goes before the boat beside you, a keg takes the pot's flame instead of the pot being put down
//   words   one who walks away from what the goal line names is told to turn round
//   broken  a damaged save: the land stays, the run begins again (and a new world still erases)
//   hints   the hints from the 38th on are kept
// Each rule has a control: the same game with the rule broken must fail. ASCII only; prints "cairnlight_awake_test: PASS".
'use strict';
const fs = require('fs'), path = require('path'), zlib = require('zlib');
const L = require('./cairnlight_lib.cjs');
const { Bot, Host, BTN, bit } = require('./cairnlight_bot.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] && !process.argv[3].startsWith('--') ? process.argv[3] : path.join(REPO, 'web', 'console', 'ember_console.js'));
const MAKE = process.argv.indexOf('--make-old') > 0 ? path.resolve(process.argv[process.argv.indexOf('--make-old') + 1]) : null;
const FIXTURE = path.join(__dirname, 'cairnlight_long_save_w1.json');
const ONLY = process.env.AWAKE_ONLY ? process.env.AWAKE_ONLY.split(',') : null;
let M, fails = 0, checks = 0; const t0 = Date.now();
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const CART = L.cartSource(REPO);
const K = {}; for (const m of CART.matchAll(/const ([A-Z][A-Z0-9_]*): i64 = (-?\d+);/g)) K[m[1]] = +m[2];
const mutate = (src, from, to) => { const n = src.split(from).length - 1; if (n !== 1) throw new Error('control: "' + from.slice(0, 70) + '" occurs ' + n + ' times'); return src.replace(from, to); };

// what both games know (the old one has no boat, no keg and no folk)
const OPS_OLD = `
    if (op == 500) { vox_set(load(51), load(52), load(53), load(54)); }
    if (op == 501) { tracen(g_cr_on[load(51)]); tracen(g_cr_x[load(51)]); tracen(g_cr_y[load(51)]); tracen(g_cr_z[load(51)]); for (let mut i: i64 = 0; i < 16; i += 1) { tracen(g_cr_id[load(51) * 16 + i]); tracen(g_cr_n[load(51) * 16 + i]); } }
    if (op == 502) { crate_new(load(51), load(52), load(53)); let c502: i64 = crate_find(load(51), load(52), load(53)); g_cr_id[c502 * 16] = load(54); g_cr_n[c502 * 16] = load(55); g_cr_id[c502 * 16 + 5] = B_BRICKS; g_cr_n[c502 * 16 + 5] = 7; }
    if (op == 503) { f_add(load(51), load(52), load(53), load(54), g_time + 90000); }
    if (op == 504) { let mut n504: i64 = 0; for (let mut i: i64 = 0; i < NF; i += 1) { if (g_f_k[i] != 0) { n504 += 1; tracen(g_f_k[i]); tracen(g_f_x[i]); tracen(g_f_y[i]); tracen(g_f_z[i]); } } tracen(n504); }
    if (op == 505) { fi_sync(); let e505: i64 = fi_find(load(51), load(52)); tracen(e505 >= 0 ? fi_es[e505] : 0 - 1); tracen(fi_n); tracen(fi_ps); tracen(g_pot); tracen(fi_pt_n); tracen(fi_pt_x[0]); tracen(fi_pt_y[0]); tracen(fi_pt_z[0]); }
    if (op == 506) { fi_sync(); let t506: i64 = fi_ti(load(51), load(52)); tracen(fi_catch(t506, load(53) != 0) ? 1 : 0); }
    if (op == 507) { tracen(g_time); tracen(g_px); tracen(g_py); tracen(g_pz); tracen(g_yaw16); tracen(g_pitch16); tracen(g_warm); tracen(g_home); tracen(g_home_x); tracen(g_home_y); tracen(g_home_z); tracen(g_tool[0]); tracen(g_tool[2]); tracen(g_hint_seen & 0xFFFFFFFF); tracen(g_hint_seen >> 32); tracen(g_have_save); tracen(g_ll_seed); tracen(g_sv_state); tracen(blob_info(3, 0)); tracen(g_deaths); }
    if (op == 508) { g_tool[0] = 2; g_tool[2] = 1; g_edge[0] = 50; g_edge[2] = 40; g_home = 1; g_home_x = load(51); g_home_y = load(52); g_home_z = load(53); fi_hw = 1; }
    if (op == 509) { let c509: i64 = bundle_cell(load(51), load(52), load(53)); g_bd_on[1] = 1; g_bd_x[1] = px_of(c509); g_bd_y[1] = py_of(c509); g_bd_z[1] = pz_of(c509); g_bd_id[48] = B_GLASS; g_bd_n[48] = 9; tracen(g_bd_x[1]); }
    if (op == 510) { tracen(g_bd_on[1]); tracen(g_bd_id[48]); tracen(g_bd_n[48]); tracen(g_bd_x[1]); }
    if (op == 511) { tracen(ll_cache_done(load(51), load(52), load(53)) ? 1 : 0); }
    if (op == 512) { ll_cache_open(load(51), load(52), load(53)); }
    if (op == 513) { fi_ps = load(51); g_pot = load(52); }
    if (op == 514) { fi_sync(); tracen(fi_m); tracen(fi_m_t); tracen(fi_m_p); let b514: i64 = fi_ti(load(51), load(52)); tracen(b514 >= 0 ? ft_b[b514] : 0 - 1); tracen(b514 >= 0 ? fi_leaves(ft_x[b514], ft_y[b514], ft_z[b514]) : 0); }
    if (op == 515) { fi_sync(); tracen(lf_use(load(51), load(52), load(53), load(54)) ? 1 : 0); }
    if (op == 516) { tracen(fi_pot_set(load(51), load(52), load(53)) ? 1 : 0); }
    if (op == 517) { let mut h517: i64 = 7; for (let mut x: i64 = load(51); x < load(51) + 12; x += 1) { for (let mut z: i64 = load(52); z < load(52) + 12; z += 1) { for (let mut y: i64 = 4; y < 60; y += 1) { h517 = (h517 * 31 + vox_get(x, y, z) + 1) & 0xFFFFFFF; } } } tracen(h517); }
`;
// (this game: a crate, a bundle and the lights are things of the land after a save. The first of each is taken into the hands before it is looked at, and the lights are counted in both places)
const LAY = '    if (slot < 0 && g_world == 3) { st_lay(id, n, g_px >> 8, g_py >> 8, g_pz >> 8); }';          // (the last place for what fits nowhere)
const AW = `
fn aw_take(k: i64) -> i64 {
    for (let mut u: i64 = k == K_CRATE ? 0 : ST_BD; u < (k == K_CRATE ? 15 : ST_F); u += 1) { if (st_on(u)) { return u; } }
    if (thing_near(g_px >> 8, g_pz >> 8, 40, k) == 0) { return k == K_CRATE ? 0 : ST_BD; }
    st_where(thing_nth(0)); return k == K_CRATE ? st_crate(st_hx, st_hy, st_hz) : st_bundle(st_hx, st_hy, st_hz);
}
`;
const OPS = OPS_OLD.replace('if (op == 501) {', 'if (op == 501) { save(51, aw_take(K_CRATE));')
  .replace('if (op == 510) { tracen(g_bd_on[1]); tracen(g_bd_id[48]); tracen(g_bd_n[48]); tracen(g_bd_x[1]); }', 'if (op == 510) { let b510: i64 = aw_take(K_BUNDLE) - ST_BD; tracen(g_bd_on[b510]); tracen(g_bd_id[b510 * 48]); tracen(g_bd_n[b510 * 48]); tracen(g_bd_x[b510]); }')
  .replace('tracen(n504); }', 'let m504: i64 = thing_near(g_px >> 8, g_pz >> 8, 200, K_LIT); for (let mut i: i64 = 0; i < m504; i += 1) { st_where(thing_nth(i)); if (st_find(ST_F, ST_N, st_hx, st_hy, st_hz) < 0) { n504 += 1; } } tracen(n504); }') + `
    if (op == 540) { tracen(fw_on); tracen(fw_stage()); tracen(fw_ws); tracen(fw_n); tracen(fw_vx); tracen(fw_vy); tracen(fw_vz); tracen(fw_lit); tracen(fw_bell_x()); tracen(fw_bell_z()); }
    if (op == 541) { tracen(bt_on ? 1 : 0); tracen(bt_near); tracen(bt_made); tracen(bo_nearest(120)); }
    if (op == 542) { tracen(bt_put(load(51), load(52), load(53), 0)); }
    if (op == 543) { tracen(keg_blast(load(51), load(52), load(53))); }
    if (op == 544) { let mut n544: i64 = 0; for (let mut i: i64 = 0; i < NITEM; i += 1) { if (g_it_id[i] == load(51)) { n544 += g_it_n[i]; } } tracen(n544 + inv_count(load(51))); }
    if (op == 558) { for (let mut i: i64 = 0; i < 24; i += 1) { g_inv_id[i] = 1 + i; g_inv_n[i] = STACK; } for (let mut i: i64 = 0; i < load(51); i += 1) { g_it_id[i] = 40 + i; g_it_n[i] = 1; g_it_x[i] = g_px + 4096 + i * 512; g_it_y[i] = g_py; g_it_z[i] = g_pz + 4096; g_it_t[i] = 0; } }
    if (op == 559) { ll_give(load(51), load(52)); }
    if (op == 553) { fi_sync(); fi_claim(fi_ti(load(51), load(52))); for (let mut s553: i64 = 0; s553 < 4; s553 += 1) { tracen(fi_gi[s553]); tracen(fi_gn[s553]); } }
    if (op == 557) { tracen((g_hint_seen >> H_HURT) & 1); tracen(g_blows); tracen(g_hint_now); }
    if (op == 545) { tracen(lk_qn); tracen(falls_busy()); tracen(lk_bn); tracen(lk_lit_n()); }
    if (op == 546) { view_setup(eye_x(), eye_y(), eye_z(), g_yaw16 >> 4, g_pitch16 >> 4, true); fw_at = 0 - 1; g_aimc = 0 - 1; tracen(fw_aim()); tracen(aimed_id()); tracen(ll_aim()); }
    if (op == 547) { body_set(FW_BODY + load(51), load(52) * 256 + 128, load(53) * 256, load(54) * 256 + 128); body_vel(FW_BODY + load(51), 0, 0, 0); fw_st[load(51)] = W_DWELL; fw_tm[load(51)] = 60000; fw_in[load(51)] = 0 - 1; fw_gw = 9; }
    if (op == 548) { tracen(fw_sp_t); tracen(fw_sp_n); }
    if (op == 549) { for (let mut x: i64 = load(51); x <= load(54); x += 1) { for (let mut z: i64 = load(53); z <= load(56); z += 1) { for (let mut y: i64 = load(52); y <= load(55); y += 1) { vox_set(x, y, z, load(57)); } } } }
    if (op == 550) { g_hint_seen = g_hint_seen | (1 << H_KEG) | (1 << H_SANDS) | (1 << H_DRIFT); }
    if (op == 551) { village_at(load(51), load(52)); tracen(g_vp_x); tracen(g_vp_y); tracen(g_vp_z); }
    if (op == 552) { tracen(lk_cache_kegs(load(51), load(53))); tracen(ll_is_hut(load(51), load(53)) ? 1 : 0); }
    if (op == 554) { g_dist_walked = 600; }
    if (op == 555) { tracen(fi_away_t); tracen(fi_away_d); }
    if (op == 556) { let id: i64 = load(51); let mut n: i64 = inv_count(id); for (let mut i: i64 = 0; i < NITEM; i += 1) { if (g_it_id[i] == id) { n += g_it_n[i]; } } for (let mut k: i64 = 0; k < NBD * 48; k += 1) { if (g_bd_on[k / 48] != 0 && g_bd_id[k] == id) { n += g_bd_n[k]; } } tracen(n); let mut h556: i64 = 0; for (let mut i: i64 = 0; i < NITEM; i += 1) { if (g_it_n[i] > 0 && g_it_id[i] != 0) { h556 += 1; } } tracen(h556); }
`;
async function play(host, src, ops, seed) {          // seed: the machine's own chance (another start of the program has another one)
  const b = new Bot(M, host, K);
  await b.boot(src || CART, { ops: ops || OPS, more: !ops || ops === OPS ? AW : '', seed });
  await b.toTitle(); await b.idle(5);
  return b;
}
const stand = async (b, x, y, z, yaw, pitch, n) => { for (let i = 0; i < 3000; i++) { await b.cmd(120, x, y, z, yaw || 0, pitch || 0); await b.cmd(19); await b.cmd(21, 600, 0); if (i > (n || 6) && (await b.cmd(121, x, z))[0] >= 64) return i; } throw new Error('the land never got ready at ' + [x, y, z]); };
const fill = async (b, x0, y0, z0, x1, y1, z1, id) => { b.s.setSlot(56, z1); b.s.setSlot(57, id); await b.cmd(549, x0, y0, z0, x1, y1); };          // (cmd hands five numbers over)
const save = async (b) => { await b.cmd(17); await b.idle(40); return b.flush(); };
const get = async (b, x, y, z) => (await b.cmd(14, x, y, z, 0))[0];
const inv = async (b, id) => (await b.cmd(14, 0, 0, 0, id))[1];
const block = async (b) => { const e = await b.cmd(507); return { time: e[0], px: e[1], py: e[2], pz: e[3], yaw: e[4], pitch: e[5], warm: e[6], home: e.slice(7, 11), tools: e.slice(11, 13), hintLo: e[13], hintHi: e[14], have: e[15], seed: e[16], sv: e[17], blob: e[18], deaths: e[19] }; };
const fire = async (b, mx, mz) => { const e = await b.cmd(505, mx, mz); return { es: e[0], n: e[1], ps: e[2], pot: e[3], pots: e[4], at: e.slice(5, 8) }; };

// ---- a world of wave one ----
// its house: 5 x 5 of boards on the north side of home's tower, a crate, a hearth, a lamp, a bundle, a cache that was opened, two fires, the pot set down inside
async function buildOld(b) {
  await b.press(BTN.A, 5);
  const h = await b.bowl(0, 0), hx = h.x + 9, hz = h.z - 9;
  await stand(b, hx, h.foot + 6, hz);
  let y = 0; for (let q = 60; q > 5 && !y; q--) if ((await get(b, hx, q, hz)) > 0) y = q + 1;
  const W = { x: hx, y, z: hz, tower: h };
  for (let dx = -3; dx <= 3; dx++) for (let dz = -3; dz <= 3; dz++) for (let dy = -1; dy <= 3; dy++) await b.cmd(500, hx + dx, y + dy, hz + dz, dy === -1 || dy === 3 || Math.abs(dx) === 3 || Math.abs(dz) === 3 ? K.B_BOARDS : 0);
  await b.cmd(500, hx - 1, y, hz - 1, K.B_CRATE); await b.cmd(502, hx - 1, y, hz - 1, K.I_BRONZE, 13);
  await b.cmd(500, hx + 2, y, hz + 2, K.B_HEARTH_LIT); await b.cmd(503, K.FK_HEARTH, hx + 2, y, hz + 2);
  await b.cmd(500, hx - 2, y, hz + 2, K.B_LAMP); await b.cmd(503, K.FK_LAMP, hx - 2, y, hz + 2);
  W.bundle = (await b.cmd(509, hx + 1, y, hz - 1))[0];
  await b.cmd(506, 0, 0, 1); await b.idle(20);                 // home's fire burns
  await b.cmd(505, 0, 0);
  await b.cmd(37, 0, K.B_BOARDS, 21); await b.cmd(37, 1, K.B_STONE, 3); await b.cmd(37, 9, K.I_SKYIRON, 2);
  await b.cmd(508, hx + 2, y, hz + 2);
  await b.cmd(513, 1, 7000); await b.cmd(120, hx, y, hz, 5000, -3000); await b.cmd(516, hx, y, hz - 2);
  await b.idle(80);
  W.state = await block(b); W.fire = await fire(b, 0, 0); W.crate = (await b.cmd(146, 0, 0)).slice(0, 4); W.lights = await b.cmd(504);
  W.hash = (await b.cmd(517, hx - 6, hz - 6))[0];
  if (!(await save(b))) throw new Error('the old world is not saved');
  W.state = await block(b);
  return W;
}
const packHost = (host, W) => {
  const best = host.bs.best(3); const regs = [];
  for (const [k, v] of host.be.m) regs.push([k, v && v.bytes ? Object.assign({}, v, { bytes: Buffer.from(v.bytes).toString('base64') }) : v]);
  return { what: 'a world of THE LONG LAND saved by the game of wave one (made by cairnlight_awake_test.cjs --make-old): the block of slot 3, the regions, the small slots, and what was in it', world: W, slots: [...host.saves],
    block: { counter: best.counter, gz: zlib.gzipSync(Buffer.from(best.bytes)).toString('base64') }, regions: zlib.gzipSync(Buffer.from(JSON.stringify(regs))).toString('base64') };
};
const unpackHost = (f) => {
  const host = new Host(); host.bs.write(3, f.block.counter, new Uint8Array(zlib.gunzipSync(Buffer.from(f.block.gz, 'base64'))), false);
  for (const [k, v] of JSON.parse(zlib.gunzipSync(Buffer.from(f.regions, 'base64')).toString())) host.be.m.set(k, v && v.bytes ? Object.assign({}, v, { bytes: new Uint8Array(Buffer.from(v.bytes, 'base64')) }) : v);
  for (const [i, v] of f.slots) host.saves.set(i, v);
  return host;
};
async function sameWorld(b, W, when, boards) {
  const s = await block(b), f = await fire(b, 0, 0), tool = s.tools.join(',');
  check(s.have === 1 && s.seed === W.state.seed, when + ': the world is there, the same land (seed ' + s.seed + ')');
  check((await b.cmd(517, W.x - 6, W.z - 6))[0] === W.hash, when + ': every block of the house and the ground round it is as it was');
  const cr = await b.cmd(501, 0);
  check(cr[0] === 1 && cr[4] === K.I_BRONZE && cr[5] === 13 && cr[14] === K.B_BRICKS && cr[15] === 7, when + ': the crate holds what it held (' + cr.slice(4, 6) + ', ' + cr.slice(14, 16) + ')');
  check((await inv(b, K.B_BOARDS)) === (boards || 21) && (await inv(b, K.B_STONE)) === 3 && (await inv(b, K.I_SKYIRON)) === 2 && tool === '2,1', when + ': the satchel and the tools');
  const bd = await b.cmd(510); check(bd[0] === 1 && bd[1] === K.B_GLASS && bd[2] === 9, when + ': the bundle that lay there');
  check(f.n === 1 && (f.es & 8) === 8 && (f.es >> 5) === (W.fire.es >> 5), when + ': the fire burns, its crate stands where it stood (' + f.es + ')');
  check(f.pots === 1 && f.at.join() === W.fire.at.join() && f.ps === K.FP_DOWN, when + ': the pot stands where it was set down');
  const li = await b.cmd(504); check(li[li.length - 1] === W.lights[W.lights.length - 1], when + ': the hearth and the lamp are lit (' + li[li.length - 1] + ')');
  check(s.home.join() === W.state.home.join() && s.deaths === W.state.deaths, when + ': one wakes at the same hearth');
}
async function oldWorld() {
  section('a world of wave one');
  const f = JSON.parse(fs.readFileSync(FIXTURE, 'utf8')), W = f.world, host = unpackHost(f);
  let b = await play(host);
  await b.press(BTN.A, 5); await b.idle(3);
  const s = await block(b);
  check(Math.abs(s.px - W.state.px) < 40 && Math.abs(s.pz - W.state.pz) < 40 && Math.abs(s.time - W.state.time) < 60, 'one stands where one stood, at the same hour');
  await sameWorld(b, W, 'read by this game');
  // it plays on: the village of home wakes with the fire that burns already, the river has its boat, and nothing of the old is lost by the first save of the new game
  const v = await b.cmd(551, 0, 0); await stand(b, v[0], v[1] + 1, v[2] - 24); await b.idle(3000);
  const w = await b.cmd(540); check(w[1] === 1 && w[3] >= 3 && w[7] >= 20, 'home\'s village wakes: its fire burns since wave one (stage ' + w[1] + ', ' + w[3] + ' Wicks, ' + w[7] + ' windows)');
  const boards = await inv(b, K.B_BOARDS); check(boards === 21 || boards === 27, 'its gift, if it came by, lies with the rest (' + boards + ' boards)');
  await stand(b, W.x, W.y, W.z); await b.idle(30); await b.cmd(120, W.x, W.y, W.z, 5000, -3000);
  check(await save(b), 'it is saved by this game');
  b = await play(host); await b.press(BTN.A, 5); await b.idle(3);
  await sameWorld(b, W, 'saved and read again', boards);
  const w2 = await b.cmd(505, 0, 0); check((w2[0] & 7) === 1, 'and the village is awake in it');
  // control: a block of another version is refused, not half read
  const bad = JSON.parse(JSON.stringify(f)); const raw = zlib.gunzipSync(Buffer.from(bad.block.gz, 'base64')); raw[4] = 9; bad.block.gz = zlib.gzipSync(raw).toString('base64');
  b = await play(unpackHost(bad)); await b.press(BTN.A, 5); control((await block(b)).have === 0, 'a block with another version number is not read as this one');
}

// ---- the Emberwood ----
async function wood() {
  section('the Emberwood\'s bowl');
  const at = async (src) => {
    const b = await play(new Host(), src); await b.press(BTN.A, 5);
    let m = null; for (let r = 1; r < 4 && !m; r++) for (let x = -r; x <= r && !m; x++) for (let z = -r; z <= r && !m; z++) { const h = await b.bowl(x, z); if (h.kind === K.LL_WOOD && !h.great) m = h; }
    await b.cmd(506, 0, 0, 0);
    await stand(b, m.x, m.y + 1, m.z - 2, 0, -7000); await b.cmd(513, 1, 9000);
    const use = async () => { await b.cmd(120, m.x, m.y + 1, m.z - 2, 0, -7000); await b.cmd(515, await get(b, m.x, m.y, m.z), m.x, m.y, m.z); const e = await b.cmd(514, m.mx, m.mz); return { m: e[0], t: e[1], p: e[2], burns: e[3], leaves: e[4] }; };
    return { b, m, use };
  };
  const { b, m, use } = await at();
  let r = await use(); const n = r.p;
  check(r.m === K.FM_LEAVES && n > 5 && r.burns === 0, 'the first press says why: ' + n + ' leaves would catch');
  let cut = null; for (let dx = -3; dx <= 3 && !cut; dx++) for (let dy = -3; dy <= 3 && !cut; dy++) for (let dz = -3; dz <= 3 && !cut; dz++) if ((await get(b, m.x + dx, m.y + dy, m.z + dz)) === K.B_RLEAF) cut = [m.x + dx, m.y + dy, m.z + dz];
  await b.cmd(500, ...cut, 0); r = await use();
  check(r.m === K.FM_LEAVES && r.p === n - 1, 'one leaf cut: the next press counts anew (' + r.p + ')');
  r = await use(); check(r.m === K.FM_ANYWAY && r.burns === 0, 'the second press asks: LIGHT IT ANYWAY?');
  r = await use(); const bn = (await b.cmd(545))[2];
  check(r.burns === 1 && bn >= 8 && (await fire(b, m.mx, m.mz)).ps === K.FP_EMPTY, 'the third does it: the fire catches, and ' + bn + ' leaves burn at once');
  await b.idle(700); const left = (await b.cmd(514, m.mx, m.mz))[4];
  check(left < n / 3, 'twelve seconds later the bowl stands bare (' + left + ' leaves of ' + n + ')');
  const c = await at(mutate(CART, 'if (fi_m == FM_LEAVES) { fi_say(FM_ANYWAY); return true; }', '')); await c.use(); const c2 = await c.use();
  control(c2.burns === 1, 'without the question the second press burns the wood');
}

// ---- what lies in the land ----
async function land() {
  section('fires, villages, kegs and ash');
  const wake = async (src, host) => {
    const b = await play(host || new Host(), src); await b.press(BTN.A, 5);
    const h = await b.bowl(0, 0); await stand(b, h.x + 9, h.foot + 8, h.z - 9); await b.cmd(506, 0, 0, 1); await b.idle(30);
    const f0 = await fire(b, 0, 0), v = await b.cmd(551, 0, 0); await stand(b, v[0], v[1] + 1, v[2] - 24); await b.idle(1600);
    return { b, v, f0, f1: await fire(b, 0, 0), h };
  };
  const host = new Host(), { b, v, f0, f1 } = await wake(undefined, host);
  check((f0.es >> 5) !== 0 && (f1.es >> 5) === (f0.es >> 5) && (f1.es & 7) === 1, 'the village wakes and the tower\'s crate keeps its place in the fire\'s entry (' + f0.es + ' -> ' + f1.es + ')');
  // a keg in the square: the bell stays, the lamp's post goes, a Wick loses its flame and nobody dies
  const w = await b.cmd(540), bx = w[8], bz = w[9];
  check((await get(b, bx, v[1] + 2, bz)) === K.B_BELL, 'the bell hangs in the square');
  await b.cmd(500, bx + 1, v[1] + 1, bz, K.B_KEG); await b.cmd(543, bx + 1, v[1] + 1, bz); await b.idle(5);
  check((await get(b, bx, v[1] + 2, bz)) === K.B_BELL && (await get(b, bx, v[1], bz)) === 0, 'a keg beside it: its post is gone, the bell is not');
  // one of a kind is never lost; ash falls into the hole; what pours is saved
  const x = v[0], y = v[1] + 20, z = v[2] - 24;
  await fill(b, x - 5, y - 5, z - 5, x + 5, y - 4, z + 5, K.B_BRICKS); await b.cmd(500, x, y - 3, z, K.B_KEG); await b.cmd(500, x + 1, y - 3, z, K.B_WORKSTONE);
  const n0 = (await b.cmd(544, K.B_WORKSTONE))[0]; await b.cmd(543, x, y - 3, z); await b.idle(3);
  check((await get(b, x + 1, y - 3, z)) === 0 && (await b.cmd(544, K.B_WORKSTONE))[0] === n0 + 1, 'a workstone in a hole is lying there afterwards, not half of one');
  await fill(b, x - 2, y + 1, z - 2, x + 2, y + 6, z + 2, K.B_ASH); await b.cmd(500, x, y, z, K.B_KEG); await b.cmd(543, x, y, z);
  const q0 = await b.cmd(545); await b.idle(2);
  const a = []; const ash = async () => { let n = 0, hang = 0; for (let dx = -2; dx <= 2; dx++) for (let dz = -2; dz <= 2; dz++) for (let yy = y - 5; yy <= y + 7; yy++) if ((await get(b, x + dx, yy, z + dz)) === K.B_ASH) { n++; if ((await get(b, x + dx, yy - 1, z + dz)) === 0) hang++; } return [n, hang]; };
  check(q0[0] > 0, 'ash over a hole pours as sand does: ' + q0[0] + ' columns wait');
  await b.idle(900); a.push(...(await ash())); check(a[1] === 0 && a[0] > 0, 'and none hangs in the air when it has settled (' + a + ')');
  // a blaze that is in the land and in no list (the land's file was newer than the save when the program ended): it is found again and burns out, and so do the leaves beside it
  const orphan = async (g, v) => {
    const ox = v[0] + 5, oy = v[1] + 4, oz = v[2] - 24 + 3; await g.cmd(500, ox, oy, oz, K.B_BLAZE); await g.cmd(500, ox + 1, oy, oz, K.B_LEAF); const n0 = (await g.cmd(545))[2];
    let t = 0; while (t < 4000 && (await get(g, ox, oy, oz)) === K.B_BLAZE) { await g.idle(100); t += 100; }
    return { n0, t, left: await get(g, ox, oy, oz), list: (await g.cmd(545))[2] };
  };
  const or = await orphan(b, v);
  check(or.n0 === 0 && or.left === 0 && or.t <= 2300, 'a blaze that no list holds is found within 34 seconds and burns out (' + JSON.stringify(or) + ')');
  // the program ends in the middle of it: the columns that still pour are in the save, and go on
  const X = x - 16;
  await fill(b, X - 5, y - 5, z - 5, X + 5, y - 1, z + 5, K.B_BRICKS); await fill(b, X - 2, y - 1, z - 2, X + 2, y - 1, z + 2, K.B_TURF); await fill(b, X - 2, y + 1, z - 2, X + 2, y + 6, z + 2, K.B_ASH); await fill(b, X - 2, y, z - 2, X + 2, y, z + 2, K.B_TURF);
  await b.cmd(500, X, y, z, K.B_KEG); await b.cmd(543, X, y, z); const w0 = (await b.cmd(545))[0]; await save(b);
  const mid = async (src) => { const b3 = await play(host, src); await b3.press(BTN.A, 5); const q3 = (await b3.cmd(545))[0]; await stand(b3, X, y + 8, z - 8); await b3.idle(900); let hang = 0, n = 0; for (let dx = -2; dx <= 2; dx++) for (let dz = -2; dz <= 2; dz++) for (let yy = y - 5; yy <= y + 7; yy++) if ((await get(b3, X + dx, yy, z + dz)) === K.B_ASH) { n++; const u = await get(b3, X + dx, yy - 1, z + dz); if (u === 0) hang++; } return { q3, hang, n }; };
  const m1 = await mid(); check(w0 > 0 && m1.q3 > 0 && m1.hang === 0 && m1.n > 0, 'saved while it pours and read again: none hangs (' + JSON.stringify([w0, m1]) + ')');
  // (the module holds one game at a time: every control loads another one, so the controls of this section come after all its checks, and each begins a world of its own)
  const c = await wake(mutate(CART, 'fi_es[e] = (fi_es[e] & ~7) | s;', 'fi_es[e] = (fi_es[e] & 24) | s;'));
  control((c.f1.es >> 5) === 0, 'a waking that writes the whole entry forgets the crate');
  // a hole in a house: more kinds than the game has heaps (eight). Each thing that was made and stood there once lies there afterwards, as a heap, in the satchel or in a bundle
  const made = [[K.B_LAMP_OUT, K.B_LAMP], [K.B_DOOR, K.B_DOOR], [K.B_LADDER, K.B_LADDER], [K.B_SIGN, K.B_SIGN], [K.B_SHUTTER, K.B_SHUTTER], [K.B_KILN, K.B_KILN], [K.B_STAIRS, K.B_STAIRS], [K.B_BEDROLL, K.B_BEDROLL], [K.B_HEARTH, K.B_HEARTH], [K.B_WORKSTONE, K.B_WORKSTONE]];
  const house = async (g, hx) => {
    const all = async () => { let n = 0; for (const m of made) n += (await g.cmd(556, m[1]))[0]; return n; };
    await fill(g, hx - 5, y - 5, z - 5, hx + 5, y - 4, z + 5, K.B_BRICKS); let i = 0;
    for (let dx = -2; dx <= 2; dx++) for (let dz = -2; dz <= 2; dz++) if ((dx || dz) && Math.abs(dx) + Math.abs(dz) <= 3) { await g.cmd(500, hx + dx, y - 3, z + dz, i < made.length ? made[i][0] : [K.B_BOARDS, K.B_GLASS, K.B_TURF, K.B_STONE][i & 3]); i++; }
    const n0 = await all(); await g.cmd(500, hx, y - 3, z, K.B_KEG); await g.cmd(543, hx, y - 3, z); await g.idle(3); const n1 = await all(), heaps = (await g.cmd(556, 0))[1];
    // and the next hole of a chain, while the heaps of the first still lie there
    await g.cmd(500, hx + 4, y - 3, z + 4, K.B_LAMP_OUT); await g.cmd(500, hx + 4, y - 3, z + 3, K.B_KEG); const l0 = (await g.cmd(556, K.B_LAMP))[0]; await g.cmd(543, hx + 4, y - 3, z + 3); await g.idle(3);
    return { stood: i, got: n1 - n0, heaps, lamp: (await g.cmd(556, K.B_LAMP))[0] - l0 };
  };
  // a keg that goes off three blocks from the player is a blow, but nothing to hit back at: the hint for a creature's blow is neither shown nor used up
  const near = async (g) => {
    const st = await g.state(), kx = (st.px >> 8) + 3, ky = st.py >> 8, kz = st.pz >> 8, h0 = await g.cmd(557); await g.cmd(500, kx, ky, kz, K.B_KEG); await g.cmd(543, kx, ky, kz); await g.idle(3);
    return { h0, h1: await g.cmd(557) };
  };
  const nw = await wake(), nr = await near(nw.b);
  check(nr.h0[0] === 0 && nr.h1[1] === nr.h0[1] + 1 && nr.h1[0] === 0 && nr.h1[2] !== 4, 'a keg too near is a blow, and the hint to hit back stays for a creature (' + JSON.stringify(nr) + ')');
  const nc = await wake(mutate(CART, '{ blow_player(d2 < 512 * 512', '{ hit_player(d2 < 512 * 512')), nq = await near(nc.b);
  control(nq.h1[0] === 1, 'a keg that calls the creature\'s blow uses the hint up (' + JSON.stringify(nq) + ')');
  // a gift (a village's, a cache's) to one whose satchel is full while all eight heaps of the game lie somewhere: it lies in a bundle at the feet, not nowhere
  const gift = async (g, heaps) => { await g.cmd(558, heaps); await g.cmd(559, K.B_KEG, 2); await g.cmd(559, K.I_RESIN, 1); await g.idle(3); return [(await g.cmd(556, K.B_KEG))[0], (await g.cmd(556, K.I_RESIN))[0]]; };
  const g0 = await gift((await wake()).b, 0), g8 = await gift((await wake()).b, 8);
  check(g0[0] === 2 && g0[1] === 1 && g8[0] === 2 && g8[1] === 1, 'two kegs and resin given to a full satchel are there afterwards, with no heap lying and with all eight (' + JSON.stringify([g0, g8]) + ')');
  // the crate at a tower's foot, the same way: each thing of it is there afterwards (the satchel holds 50 each of the things 1 to 24, the heaps one each of 40 to 47)
  const crate = async (g) => {
    await g.cmd(558, 8); const c = await g.cmd(553, 0, 0), miss = [];
    for (let s = 0; s < 4; s++) { const id = c[s * 2], n = c[s * 2 + 1]; if (n > 0) { const have = (await g.cmd(556, id))[0] - (id >= 1 && id <= 24 ? 50 : 0) - (id >= 40 && id <= 47 ? 1 : 0); if (have !== n) miss.push([id, n, have]); } }
    return { kinds: c.filter((v, k) => (k & 1) && v > 0).length, miss };
  };
  const cr = await crate((await wake()).b);
  check(cr.kinds >= 2 && cr.miss.length === 0, 'the crate at the home tower opened with a full satchel and eight heaps lying: nothing of it is missing (' + JSON.stringify(cr) + ')');
  const cc = await crate((await wake(mutate(CART, 'else if (left > 0) { lk_put_bundle(fi_gi[s], left, g_px >> 8, g_py >> 8, g_pz >> 8); }', 'else if (left > 0) { drop_out(fi_gi[s], left, g_px >> 8, g_py >> 8, g_pz >> 8); }'))).b);
  control(cc.miss.length > 0, 'with heaps alone things of the crate are gone (' + JSON.stringify(cc) + ')');
  const gc = await gift((await wake(mutate(mutate(CART, 'else { lk_put_bundle(id, left, g_px >> 8, g_py >> 8, g_pz >> 8); }', 'else { spill(id, left); }'), LAY, ''))).b, 8);
  control(gc[0] === 0 && gc[1] === 0, 'with the heaps alone the gift is gone (' + JSON.stringify(gc) + ')');
  const oc = await wake(mutate(CART, '    lk_orphans();\n', '')); const oc1 = await orphan(oc.b, oc.v);
  control(oc1.left === K.B_BLAZE, 'without the look round the player such a blaze burns for ever (' + JSON.stringify(oc1) + ')');
  const hw = await wake(); const hs = await house(hw.b, x + 16);
  check(hs.stood > 16 && hs.got === made.length && hs.heaps === 8, 'a keg in a house of ' + hs.stood + ' blocks and fourteen kinds: each of the ' + made.length + ' made things lies there afterwards (' + JSON.stringify(hs) + ')');
  check(hs.lamp === 1, 'a lamp in the next hole, while all eight heaps of the first lie there, is not lost either');
  const hc = await wake(mutate(CART, '    lk_rest(x, y, z);\n', '')); const hc1 = await house(hc.b, x + 16);
  control(hc1.got < made.length, 'only the eight most frequent kinds as heaps: ' + (made.length - hc1.got) + ' made things are gone');
  const hd = await wake(mutate(CART, 'lk_put_bundle(lk_la[i], inv_add_n(lk_la[i], n), x, y, z);', 'drop_out(lk_la[i], n, x, y, z);').replace(LAY, '')); await hd.b.cmd(37, 0, K.B_SAND, 50); for (let q = 1; q < 24; q++) await hd.b.cmd(37, q, K.B_SAND, 50); const hd1 = await house(hd.b, x + 16);
  control(hd1.got < made.length || hd1.lamp < 1, 'with a full satchel and no bundle for what gets no heap, made things are gone (' + JSON.stringify(hd1) + ')');
}

// ---- the buried tower of the Pale Sands, as the rule makes it, and two kegs put down, lit and left with the buttons ----
async function sands() {
  section('the buried tower and two kegs');
  const b = await play(new Host()); await b.press(BTN.A, 5); await b.cmd(88);
  let m = null; for (let r = 1; r < 9 && !m; r++) for (let x = -r; x <= r && !m; x++) for (let z = -r; z <= r && !m; z++) { const h = await b.bowl(x, z); if (h.kind === K.LL_SANDS && !h.great) m = h; }
  await b.cmd(506, 0, 0, 0); const at = async () => { await stand(b, m.x + 2, m.y, m.z, 0, 0); await b.idle(3); };
  const well = async () => { let sand = 0, post = 0; for (let y = m.y - 3; y < m.y; y++) for (let dx = -1; dx <= 1; dx++) for (let dz = -1; dz <= 1; dz++) { const v = await get(b, m.x + dx, y, m.z + dz); if (v === K.B_SAND) sand++; if (dx === 0 && dz === 0 && v === K.B_CAIRN) post++; } return { sand, post }; };
  await at(); await b.cmd(33); const w0 = await well();
  check(w0.sand >= 18 && (await get(b, m.x, m.y, m.z)) === 0, 'the stairwell is full of sand to the bowl\'s rim, the bowl is free (' + JSON.stringify(w0) + ')');
  await b.cmd(513, 0, 0); await b.cmd(37, 0, K.B_KEG, 2); await b.select(K.B_KEG);
  await b.lookAt(m.x + 1.5, m.y + 0.02, m.z + 1.6); await b.press(BTN.L2, 12); await at(); await b.lookAt(m.x + 1.5, m.y + 0.02, m.z + 0.5); await b.press(BTN.L2, 12);
  const kegs = [await get(b, m.x + 1, m.y, m.z), await get(b, m.x + 1, m.y, m.z + 1)]; check(kegs.every((v) => v === K.B_KEG) && (await inv(b, K.B_KEG)) === 0, 'L2 puts two kegs down beside the bowl (' + kegs + ')');
  await b.cmd(513, 1, 9000); await b.lookAt(m.x + 1.5, m.y + 0.5, m.z + 0.5); await b.press(BTN.L2, 2); const lit = await b.cmd(545), s = await b.state();
  check(lit[3] >= 1 && s.m === K.FM_KEG_LIT && s.ps === 1, 'L2 with the pot lights one: THE KEG HISSES, RUN');          // (its neighbour catches from it by a hash of the tick: when the land is ready a few ticks later than it was, two hiss by now)
  let far = 0, n = 0; const T = b.ticks; await b.look(16384, 0); while (b.ticks - T < 170) { const t = await b.raw(n++ % 40 === 0 ? 1 << 18 : (n % 30 < 3 ? bit(BTN.A) : 0), 0, -127, 0, 0); far = Math.max(far, Math.abs(t.px / 256 - m.x)); } await b.idle(90); const w1 = await well(), warm = (await b.state()).warm;
  check(far > 7 && warm > 200, 'three seconds are enough to get away (' + far.toFixed(1) + ' blocks, warmth ' + warm + ')');
  check(w1.sand <= w0.sand / 3 && w1.post === 3, 'both go off: the stairwell is open, its post and the tower stand (' + JSON.stringify(w1) + ')');
  // (two kegs beside the bowl reach three deep, and it asks for six: the rest is dug, by night, when no wind blows. The ways a player has are played in cairnlight_slag_test)
  await b.cmd(3, 30000); await at(); await b.cmd(513, 1, 9000); await b.lookAt(m.x + 0.6, m.y + 0.05, m.z + 0.5); await b.press(BTN.L2, 4); const early = (await fire(b, m.mx, m.mz)).es;
  for (let y = m.y - 6; y < m.y; y++) for (let dx = -1; dx <= 1; dx++) for (let dz = -1; dz <= 1; dz++) if ((await get(b, m.x + dx, y, m.z + dz)) === K.B_SAND) await b.cmd(500, m.x + dx, y, m.z + dz, 0);
  await at(); await b.cmd(513, 1, 9000); await b.lookAt(m.x + 0.6, m.y + 0.05, m.z + 0.5); await b.press(BTN.L2, 4); check(early < 8 && (await fire(b, m.mx, m.mz)).es >= 8, 'with the sand that is left below it still chokes the flame (' + early + '); that dug out, too, the bowl takes it');
}
// ---- one press, one answer ----
async function press() {
  section('one press of USE, one answer');
  const scene = async (src) => {
    const b = await play(new Host(), src); await b.press(BTN.A, 5); await b.cmd(88); await b.cmd(33);
    const h = await b.bowl(0, 0); await b.cmd(506, 0, 0, 1); const v = await b.cmd(551, 0, 0), x = v[0], y = 45, z = v[2] - 22;
    await stand(b, x, y + 2, z);
    await fill(b, x - 6, y - 5, z - 4, x + 6, y - 1, z + 8, K.B_BRICKS); await fill(b, x + 1, y - 4, z, x + 4, y - 1, z + 4, K.B_WATER);
    await b.cmd(500, x, y - 1, z, K.B_BRICKS); await stand(b, x, y, z, 0, 0); await b.idle(1200);
    await b.cmd(542, x + 2, y, z + 2); await stand(b, x, y, z, 0, 0); await b.idle(20);
    return { b, x, y, z, h };
  };
  const { b, x, y, z } = await scene();
  await b.cmd(513, 0, 0);
  const near = await b.cmd(541); check(near[1] > 0 && near[0] === 0, 'a boat lies beside you, in reach');
  // a Wick right before you
  await b.cmd(547, 0, x, y, z + 1); await b.cmd(120, x, y, z, 0, -3000); await b.idle(1); await b.cmd(120, x, y, z, 0, -3000);
  const aim = await b.cmd(546); check(aim[0] === 0, 'a Wick stands before you under the crosshair');
  await b.raw(bit(BTN.X)); await b.idle(2);
  const sp = await b.cmd(548), on = await b.cmd(541);
  check(sp[0] > 0 && on[0] === 0, 'X speaks to the Wick and does not put you into the boat');
  // the Wick gone: the same press gets you in
  await b.cmd(547, 0, x - 5, y, z - 3); await b.cmd(120, x, y, z, 32768, 0); await b.idle(400); await b.cmd(120, x, y, z, 32768, 0); await b.raw(bit(BTN.X)); await b.idle(2);
  control((await b.cmd(541))[0] === 1, 'with nobody before you the press gets you in');
  await b.raw(bit(BTN.B)); await b.idle(4);
  // a keg before you, the pot in the hands, the boat still there: the keg is lit, the pot stays in the hands
  await b.cmd(500, x, y, z + 2, K.B_KEG); await b.cmd(513, 1, 9000); await b.cmd(120, x, y, z, 0, -4600); await b.idle(1); await b.cmd(120, x, y, z, 0, -4600);
  const k = await b.cmd(546); await b.raw(bit(BTN.L2)); await b.idle(2);
  const lit = await b.cmd(545), f = await fire(b, 0, 0);
  check(k[1] === K.B_KEG && k[2] === K.LP_KEG && lit[3] === 1 && f.ps === K.FP_HAND, 'USE on a keg with the pot in the hands lights it, and the pot stays in them');
  const b2 = await scene(mutate(CART, 'lk_use(id, x, y, z) || kp_use(id, x, y, z) || lf_use(id, x, y, z)', 'lf_use(id, x, y, z) || kp_use(id, x, y, z) || lk_use(id, x, y, z)'));
  await b2.b.cmd(500, x, y, z + 2, K.B_KEG); await b2.b.cmd(513, 1, 9000); await b2.b.cmd(120, x, y, z, 0, -4600); await b2.b.idle(1); await b2.b.cmd(120, x, y, z, 0, -4600); await b2.b.raw(bit(BTN.L2)); await b2.b.idle(2);
  control((await b2.b.cmd(545))[3] === 0 || (await fire(b2.b, 0, 0)).ps !== K.FP_HAND, 'the pot asked before the keg is put down beside it');
}

// ---- one who walks the wrong way is told ----
async function words() {
  section('turned round');
  const b = await play(new Host()); await b.press(BTN.A, 5); const h = await b.bowl(0, 0);
  const lines = async () => (await b.cmd(145)).slice(0, 2);
  await b.cmd(554); const near = await lines(); await stand(b, h.x, 50, h.z - 70); const far = await lines();
  check(far[1] !== near[1], 'seventy blocks from the first tower, the ember still in the hands: the second line says TURN ROUND (' + near + ' -> ' + far + ')');
  await stand(b, h.x, h.y + 1, h.z + 2); await b.cmd(506, 0, 0, 1); await b.idle(400); const d = await b.bowl(0, 1);
  const go = async (z, n) => { for (let i = 0; i < n; i++) { await b.cmd(120, d.x, 58, z, 0, 0); await b.cmd(19); await b.cmd(21, 600, 0); } return (await b.cmd(555))[0]; };
  const a0 = await go(d.z - 100, 20), a1 = await go(d.z - 125, 14), a2 = await go(d.z - 145, 14);
  check(a0 === 0 && a1 === 0 && a2 > 0, 'a hundred blocks before the fire the line names, then 45 back: YOU WALK AWAY (' + [a0, a1, a2] + ')');
  const a3 = await go(d.z - 90, 40); control(a3 === 0, 'nearer again: nothing is said');
}
// ---- a damaged save, and the hints ----
async function broken() {
  section('a damaged save: the land stays');
  const keep = (host) => { host.saves = new Map(); for (let i = 0; i < 16; i++) host.saves.set(i, M.HEAP32[(M._ec_saves() >> 2) + i]); };
  const go = async (src, how) => {
    const host = new Host(); let b = await play(host); await b.press(BTN.A, 5);
    const h = await b.bowl(0, 0), x = h.x + 8, z = h.z - 8, y = h.foot + 12; await stand(b, x, y + 1, z); await b.cmd(500, x, y, z, K.B_BRICKS); await b.cmd(500, x, y + 5, z, K.B_GLASS); await b.idle(5);
    const seed = (await block(b)).seed; await save(b); keep(host);
    host.bs.damaged[3] = true;
    b = await play(host, src, OPS, 77); const s0 = await block(b);
    if (how === 'new') { for (let i = 0; i < 100; i++) await b.raw(bit(BTN.B)); await b.idle(3); await b.press(BTN.A, 30); await b.toTitle(); await b.idle(5); await b.press(BTN.A, 5); }
    else { await b.press(BTN.A, 4); await b.idle(4); await b.raw(bit(BTN.A)); if (how === 'killed') keep(host); else await b.idle(20); }
    if (how === 'killed') { host.bs.slots[3] = { a: null, b: null }; host.bs.damaged[3] = false; }          // the damaged block is gone, the first save of the new run was never written
    else { await b.idle(10); await stand(b, x, y + 1, z); }
    const s1 = await block(b), there = how === 'killed' ? [] : [await get(b, x, y, z), await get(b, x, y + 5, z)];
    if (how !== 'killed') { await save(b); keep(host); }
    const damaged = host.bs.damaged[3];
    b = await play(host, src, OPS, 78); await b.press(BTN.A, 5); await b.idle(5); await stand(b, x, y + 1, z); const s2 = await block(b), again = [await get(b, x, y, z), await get(b, x, y + 5, z)];
    return { seed, blob: s0.blob, s1: s1.seed, there, damaged, s2: s2.seed, have: s2.have, again };
  };
  const stands = [K.B_BRICKS, K.B_GLASS].join();
  const r = await go(CART);
  check(r.blob >= 3, 'the store says the block is damaged (' + r.blob + ')');
  check(r.s1 === r.seed && r.there.join() === stands, 'A, then YES: a new run on the same land, what was built stands there (' + r.there + ')');
  check(!r.damaged && r.have === 1 && r.s2 === r.seed && r.again.join() === stands, 'the new run is saved and comes back, land and all');
  const n = await go(CART, 'new'); check(n.s1 !== n.seed && n.there[1] !== K.B_GLASS, 'HOLD B is still the way to a new world: another seed, nothing built');
  const k = await go(CART, 'killed'); check(k.s2 === k.seed && k.again.join() === stands, 'the program ends before the new run was saved once: the land is still there (' + k.again + ')');
  const c = await go(mutate(CART, '(st != 0 || load(LL_KEPT) == 1)', 'st != 0').replace('(st == 0 && load(LL_KEPT) != 1)', 'st == 0'), 'killed');
  control(c.s2 !== c.seed || c.again.join() !== stands, 'without the mark that the land is kept such an end loses it');
}
async function hints() {
  section('the hints');
  const host = new Host(); let b = await play(host); await b.press(BTN.A, 5); await b.cmd(550); await save(b); const a = await block(b);
  b = await play(host); await b.press(BTN.A, 5); await b.idle(2); const c = await block(b);
  check(((a.hintHi >> (K.H_KEG - 32)) & 1) === 1 && (c.hintHi & a.hintHi) === a.hintHi, 'the hints from the 33rd on are read again (' + a.hintHi + ', ' + c.hintHi + ')');
  const src = mutate(CART, '& 0xFFFFFF) << 32)', '& 0xFFFF) << 32)'); b = await play(host, src); await b.press(BTN.A, 5); await b.idle(2); const d = await block(b);
  control((d.hintHi & a.hintHi) !== a.hintHi, 'a load that keeps sixteen of them loses the newest');
}

(async () => {
  M = await L.openModule(MODULE);
  if (MAKE) {
    const host = new Host(), b = await play(host, fs.readFileSync(MAKE, 'utf8'), OPS_OLD), W = await buildOld(b);
    host.saves = new Map(); for (let i = 0; i < 16; i++) host.saves.set(i, M.HEAP32[(M._ec_saves() >> 2) + i]);
    fs.writeFileSync(FIXTURE, JSON.stringify(packHost(host, W), null, 1) + '\n'); console.log('wrote ' + FIXTURE + ' (' + fs.statSync(FIXTURE).size + ' bytes)'); return;
  }
  const S = { old: oldWorld, wood, land, sands, press, words, broken, hints };
  for (const n of Object.keys(S)) if (!ONLY || ONLY.includes(n)) await S[n]();
  console.log('cairnlight_awake_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ')' : 'PASS (' + checks + ' checks, ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s)'));
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_awake_test: FAIL (exception)'); process.exit(1); });
