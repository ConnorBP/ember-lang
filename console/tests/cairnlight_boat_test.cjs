#!/usr/bin/env node
// cairnlight_boat_test.cjs <REPO> <module.js>
// CAIRNLIGHT in THE LONG LAND: the boat (console/carts/cairnlight/long_boat.ember, plan_LONG_LAND.md 5.3). A bot plays it from the title on the first river south of home with real input:
// the boat found there, a boat made of 6 BOARDS and 1 RESIN (and what is said when the things are missing), getting in, the 2 seconds to full speed, the 3 of gliding, the turn of 45 degrees a
// second, the look that follows, the beach and the push off, getting out at the bank and into the water (a pot lit in the boat dies in the water; between walls never into a wall), the boats asleep over 1,000 blocks away and
// over a restart (never two, never none), 100,000 random ticks of rowing in which no body is inside a block and no boat sits over less than three blocks of water, and the strip's small mark.
// Each rule has a control: the same cart with the rule broken must fail its check. The lamp at the bow is read from the list of the lamps that move (long_light.ember). ASCII only; prints "cairnlight_boat_test: PASS".
'use strict';
const path = require('path');
const fs = require('fs');
const L = require('./cairnlight_lib.cjs');
const RS = require(path.join(__dirname, '..', '..', 'web', 'console', 'region_store.js'));
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const QUICK = process.argv.includes('--quick');
const SHOTS = process.env.BOAT_SHOTS || '';
let M, fails = 0, checks = 0;
const t0 = Date.now();
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const tick = () => new Promise((r) => setImmediate(r));
const CART = L.cartSource(REPO);
const K = {};
for (const m of CART.matchAll(/^const ([A-Z][A-Z0-9_]*): i64 = (-?\d+);/gm)) K[m[1]] = +m[2];
const mutate = (src, from, to) => { const n = src.split(from).length - 1; if (n !== 1) throw new Error('control: "' + from.slice(0, 60) + '" occurs ' + n + ' times'); return src.replace(from, to); };
const BTN = { A: 4, B: 5, START: 6, SELECT: 7, X: 8, Y: 9, L1: 10, R1: 11, L2: 12, R2: 13, LEFT: 0, RIGHT: 1, UP: 2, DOWN: 3 };
const bit = (b) => 1 << b;
const VMAX = 7648;          // 478 of 1/4,096 block a tick, in 1/65,536

// what the tests ask of the cart besides the driver of cairnlight_lib: the state of the boat, a step of its own life, and the rules' checks
const OPS = `
    if (op == 319) { g_time = load(51) + g_t0; }
    if (op == 321) { let mut n321: i64 = 0; let mut r321: i64 = 0; let mut s321: i64 = 0; let mut d321: i64 = 0; if (lm_cstamp >= frame() - 1) { for (let mut j: i64 = 0; j < lm_cn; j += 1) { if (lm_cr[j] == 11 && lm_cs[j] == 12) { n321 += 1; r321 = lm_cr[j]; s321 = lm_cs[j]; d321 = isqrt((lm_cx[j] - bt_px) * (lm_cx[j] - bt_px) + (lm_cz[j] - bt_pz) * (lm_cz[j] - bt_pz)); } } } tracen(n321); tracen(r321); tracen(s321); tracen(d321); }
    if (op == 322) { if (!bt_on) { let b322: i64 = bo_nearest(60); if (b322 > 0) { bo_board(b322); } } }
    if (op == 323) { bo_leave(); }
    if (op == 300) { tracen(bt_on ? 1 : 0); tracen(bt_id); tracen(bt_sp); tracen(bt_h); tracen(bt_px); tracen(bt_pz); tracen(bt_ys); tracen(bt_made); tracen(bt_lx); tracen(bt_lz); tracen(bt_beach); tracen(thing_near(g_px >> 8, g_pz >> 8, load(51), 10)); tracen(thing_nth(0)); tracen(bt_msg_t > 0 ? bt_msg : 0); tracen(g_blind ? 1 : 0); tracen(fi_ps); tracen(g_pot); tracen(g_lag); tracen(g_wet); tracen(bt_push); tracen(bt_near); tracen(fi_n); tracen(g_yaw16); tracen(bt_msg_t); tracen(g_py); tracen(bt_mark_x); }
    if (op == 302) { tracen(march_x(0, 0)); tracen(march_z(0, 0)); tracen(LL_SEA); }
    if (op == 305) { tracen(thing_get(load(51), 0)); tracen(thing_get(load(51), 1)); tracen(thing_get(load(51), 2)); tracen(thing_get(load(51), 3)); tracen(thing_get(load(51), 4)); tracen(thing_get(load(51), 7)); }
    if (op == 306) {      // n steps of rowing with random commands held for 20 ticks each: tracen(bodies inside a block), (centres over less than three blocks of water), (steps that moved), (the farthest from the start in blocks)
        let n: i64 = load(51); let sd: i64 = load(52); let seg0: i64 = load(53); let mut bad: i64 = 0; let mut shallow: i64 = 0; let mut moved: i64 = 0; let mut far: i64 = 0;
        let x0: i64 = bt_px; let z0: i64 = bt_pz;
        for (let mut i: i64 = 0; i < n; i += 1) {
            let seg: i64 = seg0 + i / 20;
            let c1: i64 = hash(sd, seg) % 6; let c2: i64 = hash(sd + 1, seg) % 5;
            let f: i64 = c1 == 3 ? 0 : (c1 == 4 ? 0 - 127 : 127); let st: i64 = (c2 - 2) * 63;
            if (hash(sd + 2, seg) % 29 == 0 && (i % 20) == 0) { bt_push = 20; }
            let ox: i64 = bt_px; let oz: i64 = bt_pz;
            bo_move(f, st);
            if (bt_px != ox || bt_pz != oz) { moved += 1; }
            if (!bt_okp(bt_px, bt_pz, bt_ys)) { shallow += 1; }
            for (let mut cx: i64 = (bt_px - 153) >> 8; cx <= (bt_px + 153) >> 8; cx += 1) { for (let mut cz: i64 = (bt_pz - 153) >> 8; cz <= (bt_pz + 153) >> 8; cz += 1) {
                let v: i64 = vox_get(cx, bt_ys, cz); if (v != 0 && v != B_WATER && v != B_REEDS) { bad += 1; }
            } }
            far = max(far, max(abs(bt_px - x0), abs(bt_pz - z0)) >> 8);
        }
        g_px = bt_px; g_pz = bt_pz;
        tracen(bad); tracen(shallow); tracen(moved); tracen(far); tracen(bt_on ? 1 : 0); tracen(bt_px); tracen(bt_pz);
    }
    if (op == 307) { bt_h = load(51) * 16; bt_sp = load(52); }
    if (op == 308) { fi_add(load(51), load(52)); fi_ps = FP_HAND; g_pot = FI_POT_MAX; }
    if (op == 309) { cursor(0 - 300, 0); let w: i64 = bo_msg_text(load(51)); tracen(w + 300); tracen(fi_rel(load(52), load(53))); }
    if (op == 311) { let ok: bool = bo_aim(); tracen(ok ? 1 : 0); tracen(bt_ax); tracen(bt_ays); tracen(bt_az); tracen(g_yaw16); tracen(g_pitch16); tracen(g_px); tracen(g_py); tracen(g_pz); tracen(inv_count(B_BOARDS)); tracen(inv_count(I_RESIN)); }
    if (op == 314) { let yaw: i64 = g_yaw16 >> 4; let pit: i64 = g_pitch16 >> 4; let sy: i64 = isin(yaw); let cy: i64 = icos(yaw); let sp: i64 = isin(pit); let cp: i64 = icos(pit);
        let dx: i64 = (sy * cp) >> 14; let dy: i64 = sp; let dz: i64 = (cy * cp) >> 14; let mut x: i64 = g_px; let mut y: i64 = eye_y(); let mut z: i64 = g_pz; tracen(y); tracen(dy); tracen(dz);
        for (let mut i: i64 = 0; i < 24; i += 1) { x += (dx * 64) >> 14; y += (dy * 64) >> 14; z += (dz * 64) >> 14; let v: i64 = vox_get(x >> 8, y >> 8, z >> 8); if (v != 0) { tracen(i); tracen(x >> 8); tracen(y >> 8); tracen(z >> 8); tracen(v); tracen(bt_surface(x >> 8, y >> 8, z >> 8)); break; } } }
    if (op == 316) { let n: i64 = thing_near(load(51), load(52), 100, BT_KIND); tracen(n); for (let mut i: i64 = 0; i < n; i += 1) { let id: i64 = thing_nth(i); tracen(id); tracen(thing_get(id, 1)); tracen(thing_get(id, 2)); tracen(thing_get(id, 3)); tracen(thing_get(id, 4)); tracen(thing_get(id, 5)); } }
    if (op == 317) { let x0: i64 = march_x(0, 0) + 14; let fz: i64 = march_z(0, 0); tracen(bt_made); tracen(g_play_t & 15); tracen(vox_ready()); tracen(g_px >> 8); tracen(g_pz >> 8); tracen(x0); tracen(fz); let mut f: i64 = 0 - 1; for (let mut z: i64 = max(fz + 30, (g_pz >> 8) - 88); z < min((g_pz >> 8) + 88, fz + 330); z += 1) { if (bt_ok(x0, z, LL_SEA + 1)) { f = z; break; } } tracen(f); tracen(g_mode); tracen(bt_on ? 1 : 0); }
    if (op == 318) { let hx: i64 = march_x(0, 0); let hz: i64 = march_z(0, 0); for (let mut k: i64 = 0; k < 4; k += 1) {
            let dx: i64 = k == 0 ? 0 - 1 : (k == 3 ? 1 : 0); let dz: i64 = k == 1 ? 0 - 1 : (k == 2 ? 1 : 0);
            let tx: i64 = march_x(dx, dz); let tz: i64 = march_z(dx, dz);
            tracen(river_between(0, 0, dx, dz) ? 1 : 0); tracen(hx); tracen(hz); tracen(tx); tracen(tz); } }
    if (op == 319) { fi_ps = FP_EMPTY; g_pot = 0; }
    if (op == 320) { tracen(bo_keych()); tracen(g_stk); }
    if (op == 310) { tracen(bt_air(load(51)) ? 1 : 0); }
`;
const cartWith = (src) => L.instrument(src || CART, 3).replace('    if (op == 12 || op == 60) {', OPS + '    if (op == 12 || op == 60) {');

class Mem {
  constructor() { this.m = new Map(); }
  async get(k) { await tick(); return { ok: true, v: this.m.has(k) ? this.m.get(k) : undefined }; }
  async put(k, v) { await tick(); this.m.set(k, v); return 0; }
  async keys(p) { await tick(); return [...this.m.keys()].filter((k) => k.startsWith(p)); }
  async del(k) { await tick(); this.m.delete(k); return true; }
}
class Host { constructor() { this.be = new Mem(); this.bs = new L.BlobStore(); this.drv = null; } }
async function boot(host, src) {
  if (host.drv) host.drv.unbind();
  const s = new L.Sess(M);
  s.host = host;
  s.start(cartWith(src), 42, host.bs);
  host.drv = new RS.RegionDriver(M, new RS.RegionStore(host.be, 'h:')); host.drv.bind();
  return s;
}
let CAPS = -1;      // what pad_caps() tells the cart in a scene that asks for a layout (-1: as the module has it)
const tk = async (s, mask, lx, ly, rx, ry) => { if (CAPS >= 0) M._ec_set_pad_caps(CAPS); const st = s.tick(mask || 0, lx, ly, rx, ry); s.host.drv.poll(); await tick(); return st; };
const run = async (s, n, mask, lx, ly, rx, ry) => { let st; for (let i = 0; i < n; i++) st = await tk(s, mask, lx, ly, rx, ry); return st; };
const cmd = async (s, ...a) => { s.cmd(...a); return tk(s, 0); };
async function toTitle(s) { let st = await tk(s, 0), n = 0; while (st.mode !== 1 && n < 4000) { st = await tk(s, 0); n++; } return st; }
async function flush(s) {
  const d = s.host.drv; d.flush(); await tick();
  for (let i = 0; i < 600; i++) { if (d.idle() && !M._ec_reg_busy()) return true; await tk(s, 0); }
  return false;
}
const getBlock = async (s, x, y, z) => { s.cmd(14, x, y, z, 0); const st = await tk(s, 0); return st.extra[0]; };
const invCount = async (s, id) => { s.cmd(14, 0, 0, 0, id); const st = await tk(s, 0); return st.extra[1]; };
const give = (s, slot, id, n) => cmd(s, 37, slot, id, n);
const tele = (s, x, y, z, yawDeg, pitchDeg) => cmd(s, 120, x, y, z, Math.round(((yawDeg || 0) / 360) * 65536) & 65535, Math.round(((pitchDeg || 0) / 88) * 1000) * 16);
const ready = () => M._ec_vox_info(9);
const B = async (s, r) => {     // the boat's state, and what the player is doing
  s.cmd(300, r === undefined ? 8 : r); const st = await tk(s, 0), e = st.extra;
  return { on: e[0], id: e[1], sp: e[2], h: e[3], px: e[4], pz: e[5], ys: e[6], made: e[7], lx: e[8], lz: e[9], beach: e[10], near: e[11], first: e[12], msg: e[13], blind: e[14], ps: e[15], pot: e[16], lag: e[17], wet: e[18], push: e[19], nearId: e[20], fires: e[21], yaw: e[22], msgT: e[23], py: e[24], markX: e[25], st };
};
const player = async (s) => { s.cmd(121, 0, 0); const e = (await tk(s, 0)).extra; return { ready: e[0], bx: e[3], py: e[4], bz: e[5], fx: e[6], fz: e[7] }; };
const savePng = (s, name) => { if (SHOTS) fs.writeFileSync(path.join(SHOTS, name + '.png'), L.png(s.fb(), s.palette(), 3)); };
// hold a place until the land under it is made, with no fall counted and the warmth kept
async function settle(s) { let st = await tk(s, 0), n = 0; while (st.mode === 7 && n < 3000) { st = await tk(s, 0); n++; } return st; }
async function hop(s, x, y, z, yawDeg, pitchDeg, n) {
  { const m = await tk(s, 0); if (m.mode === 7) await settle(s); }
  for (let i = 0; i < (n || 50); i++) { await tele(s, x, y, z, yawDeg, pitchDeg); }
  for (let i = 0; i < 12; i++) { s.cmd(19); await tk(s, 0); s.cmd(21, 600, 0); await tk(s, 0); }
  await settle(s);
}
async function listBoats(s2, x, z) {
  s2.cmd(316, x, z); const st = await tk(s2, 0);
  const e = st.extra, out = [e[0]];       // n, then x, y, z, a, d per boat (the id is not kept: a boat that slept gets a new one), sorted
  const rows = [];
  for (let i = 0; i < e[0]; i++) rows.push(e.slice(1 + i * 6 + 1, 1 + i * 6 + 6).join(','));
  return out.concat(rows.sort());
}

const markSeen = async (s) => {      // the mark: five pixels in row 3 over three in row 4, in the sand colour, where the cart says it drew it (1 when it is there, else 0)
  s.cmd(300, 8); const e = (await tk(s, 0)).extra, x = e[25];
  if (x < 2 || x > 157) return 0;
  const fb = s.fb();
  for (let k = -2; k <= 2; k++) if (fb[3 * 160 + x + k] !== K.C_SAND) return 0;
  for (let k = -1; k <= 1; k++) if (fb[4 * 160 + x + k] !== K.C_SAND) return 0;
  return 1;
};
async function hopFar(s, x, z) {
  let n = 0, st;
  for (; n < 4000; n++) { s.cmd(120, x, 58, z, 0, 0); await tk(s, 0); s.cmd(19); await tk(s, 0); s.cmd(21, 600, 0); await tk(s, 0); if (n > 4 && ready() >= 64) break; }
  for (let i = 0; i < 60; i++) { s.cmd(19); await tk(s, 0); s.cmd(21, 600, 0); await tk(s, 0); }      // no fall is counted while it settles
  { const t = await topOf(s, x, z); if (t > 0) await hop(s, x, t + 1, z, 0, 0, 10); }
  await settle(s);
  if (process.env.BOAT_DEBUG) console.log('  hopFar ' + x + ' ' + z + ': ' + n + ' ticks, ready ' + ready() + ' player ' + JSON.stringify(await player(s)));
  return { ticks: n, ready: ready() };
}
async function topOf(s, x, z) { for (let y = 62; y > 0; y--) { const v = await getBlock(s, x, y, z); if (v !== 0 && v !== K.B_WATER) return y; } return 0; }
// the game from the title, then to the first river south of home, until the boat that lies there is made
async function toRiver(host, src) {
  const s = await boot(host, src);
  await toTitle(s);
  s.cmd(2); await tk(s, 0);
  s.cmd(302); const e = (await tk(s, 0)).extra;
  const R = { s, fx: e[0], fz: e[1], sea: e[2] };
  await run(s, 3, 0, 0, 0, 90, 0);          // the stick is touched: the sticks' layout (X uses)
  R.x0 = R.fx + 14;
  await cmd(s, 88); await cmd(s, 33);      // no creatures arrive
  let b;
  for (let z = R.fz + 40; z <= R.fz + 160; z += 30) {
    await hop(s, R.x0, 58, z, 0, 0, 40);
    for (let i = 0; i < 120; i++) await tk(s, 0);
    b = await B(s, 100);
    if (process.env.BOAT_DEBUG) console.log('  z ' + z + ' ready ' + ready() + ' made ' + b.made);
    if (b.made) break;
  }
  R.made = b && b.made;
  R.boat = b;
  return R;
}
// where the look first meets water that holds a boat (op 311 asks the cart): a pitch and a step back from the bank
async function findAim(s, bk) {
  for (const back of [0, 1, 2, 3, 4, 5]) {
    for (let pitch = -20; pitch >= -75; pitch -= 3) {
      await tele(s, bk.x, bk.top + 1, bk.z - back, 0, pitch);
      s.cmd(311); const e = (await tk(s, 0)).extra;
      if (process.env.BOAT_DEBUG && pitch === -35) { s.cmd(314); console.log('  ray ' + JSON.stringify((await tk(s, 0)).extra)); }
      if (process.env.BOAT_DEBUG) console.log('  aim try back ' + back + ' pitch ' + pitch + ' -> ' + JSON.stringify(e));
      if (e[0] === 1) return { z: bk.z - back, pitch, cell: [e[1], e[2], e[3]] };
    }
  }
  return null;
}
// stands on the north bank of the river at column x, looking south, and returns the first water row
async function bankAt(s, x, zNorth, pitch) {
  let zWater = 0;
  for (let z = zNorth; z < zNorth + 60; z++) { if ((await getBlock(s, x, 16, z)) === K.B_WATER) { zWater = z; break; } }
  const zb = zWater - 2, top = await topOf(s, x, zb);
  await hop(s, x, top + 1, zb, 0, pitch === undefined ? -40 : pitch, 40);
  return { x, z: zb, top, water: zWater };
}


// ---- what a player does with a boat ----
const stick = (s, n, lx, ly, rx, ry, mask) => run(s, n, mask || 0, lx || 0, ly || 0, rx || 0, ry || 0);
const FWD = -127;     // the left stick up
async function pressX(s) { await tk(s, bit(BTN.X)); return run(s, 2, 0); }
async function rowSections(R, s, bank, bx, bz) {
  // --- a boat of one's own: 6 BOARDS and 1 RESIN, aimed at deep water; what is said when something is missing
  section('making a boat');
  const mx = bx + 40;                        // far from the found one
  const bk = await bankAt(s, mx, bz - 20, -45);
  const aim = await findAim(s, bk);
  if (process.env.BOAT_DEBUG) { for (let z = bk.z - 2; z < bk.z + 26; z++) { let row = z + ': '; for (const x of [bk.x - 6, bk.x - 3, bk.x, bk.x + 3, bk.x + 6]) { let d = 0; for (let y = 16; y > 8; y--) { if ((await getBlock(s, x, y, z)) === K.B_WATER) d++; else break; } row += d + ' '; } console.log('  depth ' + row); } }
  check(aim, 'a place with deep water in front of the bank is found for the boat');
  await cmd(s, 33);
  const near0 = (await B(s, 12)).near;
  await give(s, 0, K.B_BOARDS, 3); await give(s, 1, K.I_RESIN, 1);
  await pressX(s);
  let b = await B(s, 12);
  check(b.near === near0 && b.msg === 2, 'with 3 boards and 1 resin no boat is made, and the game says what a boat needs (message ' + b.msg + ')');
  check((await invCount(s, K.B_BOARDS)) === 3 && (await invCount(s, K.I_RESIN)) === 1, 'nothing was taken');
  await run(s, 260, 0);
  await give(s, 0, K.B_BOARDS, 6);
  await tele(s, mx, bk.top + 1, aim.z, 0, aim.pitch);
  await pressX(s);
  b = await B(s, 12);
  check(b.near === near0 + 1 && b.msg === 1, 'with 6 boards and 1 resin a boat lies in the water (' + near0 + ' boats near before, ' + b.near + ' after)');
  check((await invCount(s, K.B_BOARDS)) === 0 && (await invCount(s, K.I_RESIN)) === 0, 'it cost 6 boards and 1 resin');
  const made = b.first;
  s.cmd(305, made); const mth = (await tk(s, 0)).extra;
  check(mth[0] === 10 && mth[2] === R.sea + 1, 'the new boat is a thing of kind 10 over the water');
  savePng(s, 'made');
  // --- getting in: X within three blocks
  section('getting in');
  await hop(s, mth[1], R.sea, mth[3] - 2, 0, -10, 8);      // the boat lies a few blocks out: the player wades to it
  if (process.env.BOAT_DEBUG) console.log('  boat ' + mth[1] + ',' + mth[3] + ' player ' + JSON.stringify(await player(s)) + ' near ' + (await B(s, 4)).near);
  await pressX(s);
  b = await B(s, 12);
  check(b.on === 1 && b.id > 0, 'X by the boat gets you in');
  const pl = await player(s);
  check(Math.abs(pl.bx * 256 + pl.fx - b.px) <= 4 && Math.abs(pl.bz * 256 + pl.fz - b.pz) <= 4, 'you sit where the boat is');      // (the two are asked a tick apart, and the river takes the boat along by up to 2/256 block a tick)
  check(b.blind === 1 && b.wet === 0, 'the hand is not seen and you are dry');
  savePng(s, 'in');
  // --- the feel: 2 s to full speed, 7 blocks a second, 3 s of gliding, 45 degrees a second at speed
  section('rowing');
  s.cmd(308, 10, 10); await tk(s, 0);            // a lit pot and one fire on the list: the pot can be put out now
  b = await B(s, 8);
  check(b.pot > 0 && b.ps === 1 && b.fires >= 1, 'the pot is lit in hand (' + b.pot + ' ticks, ' + b.fires + ' fire)');
  const pot0 = b.pot;
  await stick(s, 1, 0, 0, 0, 0);
  let p1 = await B(s, 8), sp60, sp119, sp125;
  const start = { x: p1.px, z: p1.pz };
  await stick(s, 3, 0, FWD);
  await stick(s, 56, 0, FWD);          sp60 = (await B(s, 8)).sp;
  if (process.env.BOAT_DEBUG) console.log('  rowing: ' + JSON.stringify(await B(s, 8), (k, v) => k === 'st' ? undefined : v));
  await stick(s, 59, 0, FWD);          sp119 = (await B(s, 8)).sp;
  await stick(s, 8, 0, FWD);           sp125 = (await B(s, 8)).sp;
  check(sp60 > VMAX * 0.4 && sp60 < VMAX * 0.6, 'after one second the boat has half its speed (' + sp60 + ' of ' + VMAX + ')');
  check(sp119 < VMAX && sp125 === VMAX, 'full speed is reached after 2 seconds, not before (' + sp119 + ' at 119 ticks, ' + sp125 + ' at 127)');
  // 60 ticks at full speed: 7 blocks
  const q0 = await B(s, 8);
  await stick(s, 60, 0, FWD);
  const q1 = await B(s, 8);
  const dist = Math.hypot(q1.px - q0.px, q1.pz - q0.pz) / 256;
  check(dist > 6.6 && dist < 7.4 && q1.sp === VMAX, 'at full speed it covers 7 blocks a second (' + dist.toFixed(2) + ' blocks in 60 ticks)');
  check(q1.pot >= pot0 - 400 && q1.pot > 0 && q1.wet === 0, 'the pot stays lit and dry in the boat (' + q1.pot + ')');
  // the look follows by a sixth of the difference
  await stick(s, 1, 0, FWD);
  const hh = (await B(s, 8));
  const dyaw = ((hh.h - hh.yaw + 98304) & 65535) - 32768;
  check(Math.abs(dyaw) < 400, 'the look has followed the heading (difference ' + dyaw + ')');
  // glide: let go; 3 s to a stop, and it keeps going
  await stick(s, 1, 0, 0);
  const g0 = await B(s, 8);
  await stick(s, 90, 0, 0);
  const g1 = await B(s, 8);
  await stick(s, 100, 0, 0);
  const g2 = await B(s, 8);
  const glide = Math.hypot(g1.px - g0.px, g1.pz - g0.pz) / 256;
  check(g1.sp > 0 && g1.sp < g0.sp && g2.sp === 0 && glide > 4, 'it glides for 3 seconds with nothing held (' + g1.sp + ' after 1.5 s, ' + g2.sp + ' after 2.5 more, ' + glide.toFixed(1) + ' blocks)');
  check(Math.abs(g1.lag - g0.lag) < 40 && g0.lag < -80, 'the boat rocks a little, and never tilts the picture (the camera is only lowered: ' + g1.lag + ')');
  await stick(s, 140, 0, FWD);          // full speed again
  // the turn: 45 degrees in a second at speed
  const h0 = (await B(s, 8)).h;
  await stick(s, 60, -127, FWD);      // to the left: the river lies to the south of the boat here
  const h1 = (await B(s, 8));
  const turned = (((h1.h - h0 + 98304) & 65535) - 32768) / 65536 * 360;
  check(Math.abs(Math.abs(turned) - 45) < 3, 'turning at speed: 45 degrees in a second (' + turned.toFixed(1) + ')');
  savePng(s, 'rowing');
  // standing: the turn is less
  const s0 = (await B(s, 8)).h;
  await stick(s, 60, -127, 0);
  const s1 = (await B(s, 8)).h;
  const stand = Math.abs((((s1 - s0 + 98304) & 65535) - 32768) / 65536 * 360);
  check(stand > 5 && stand < 25, 'standing still it turns less (' + stand.toFixed(1) + ' degrees in a second)');
  await stick(s, 60, 0, FWD); await stick(s, 1, 0, 0, 0, 40); await stick(s, 20, 0, FWD, 0, 40);
  savePng(s, 'rowing2');
  // --- the beach: a boat that meets a bank stops, says so, and X pushes it off backwards
  section('the bank');
  s.cmd(307, 2048 + 1024 * 0 + 0, 0); await tk(s, 0);          // turned south-west by hand: the south bank is in front of it
  await stick(s, 1, 0, 0);
  s.cmd(307, 0, 0); await tk(s, 0);                             // heading 0 is south
  let beachedMsg = false, bm0 = -1;
  for (let i = 0; i < 80 && !beachedMsg; i++) { await stick(s, 25, 0, FWD); b = await B(s, 8); if (b.beach >= 21) { beachedMsg = b.msgT > 0 && b.msg === 5; bm0 = b.msg; break; } }
  await stick(s, 100, 0, FWD);
  b = await B(s, 8);
  check(b.beach >= 20 && b.sp === 0, 'a boat that meets the bank stops and stays beached (' + b.beach + ' ticks, speed ' + b.sp + ')');
  check(beachedMsg, 'it says it is beached (message ' + bm0 + ')');
  const bx0 = b.px, bz0 = b.pz;
  await pressX(s);
  await stick(s, 25, 0, 0);
  b = await B(s, 8);
  const back = Math.hypot(b.px - bx0, b.pz - bz0) / 256;
  check(b.beach === 0 && back > 0.8, 'X pushes it off the bank (' + back.toFixed(2) + ' blocks back, beached ' + b.beach + ')');
  await stick(s, 120, 0, FWD);          // forward again: beached again, a new way is needed
  // --- B at the bank: out on the ground, dry, the pot still lit
  await stick(s, 120, 0, FWD);
  b = await B(s, 8);
  await tk(s, bit(BTN.B)); await run(s, 3, 0);
  b = await B(s, 8);
  let pl2 = await player(s);
  const feet = await getBlock(s, pl2.bx, (pl2.py >> 8) - 1, pl2.bz), body = await getBlock(s, pl2.bx, pl2.py >> 8, pl2.bz);
  check(b.on === 0 && feet !== 0 && feet !== K.B_WATER && body === 0, 'B at the bank puts you on the ground (block under you ' + feet + ', y ' + (pl2.py >> 8) + ')');
  check(b.wet === 0 && b.blind === 0, 'you are dry and the hand is back (wet ' + b.wet + ', hidden ' + b.blind + ')');
  b = await B(s, 8);
  check(b.ps === 1 && b.pot > 0, 'the pot is still lit after getting out on the bank (' + b.pot + ')');
  check(b.near >= 1, 'the boat stays where it was left');
  savePng(s, 'bank_out');
  // --- and into the water: out in the middle of the river, the pot dies
  section('the water');
  await pressX(s);
  b = await B(s, 8);
  check(b.on === 1, 'X at the bank gets you in again');
  s.cmd(307, 2048, 0); await tk(s, 0);
  await stick(s, 60, 0, FWD);
  b = await B(s, 8);
  await stick(s, 130, 0, 0);
  await tk(s, bit(BTN.B)); await run(s, 20, 0);
  b = await B(s, 8);
  check(b.on === 0 && b.wet >= 1, 'B in the middle of the river puts you in the water (wet ' + b.wet + ')');
  check(b.ps === 0 && b.pot === 0, 'the pot is put out by the water (' + b.pot + ')');
  savePng(s, 'water_out');
  if (SHOTS) {        // for the guide: the boat seen from the water a few blocks off, once the first-play panel has gone
    await run(s, 400, 0);
    const bxw = (b.px >> 8), bzw = (b.pz >> 8);
    for (let k = 0; k < 4; k++) await tele(s, bxw - 6, R.sea, bzw + 1 - k * 0, 90, -8);
    await run(s, 5, 0);
    savePng(s, 'boat_view');
  }
  // --- sleeping with the land
  section('sleep and wake');
  const cx = bx, cz = 320;
  let l0 = await listBoats(s, cx, cz);
  check(l0[0] === 2, 'two boats lie at the river, the one found and the one built (' + l0[0] + ')');
  const away = await hopFar(s, cx + 1500, cz);
  check(away.ready >= 64, 'the player is 1,500 blocks away (the land there is made)');
  const la = await listBoats(s, cx, cz);
  if (process.env.BOAT_DEBUG) console.log('  l0 ' + JSON.stringify(l0) + '\n  la ' + JSON.stringify(la) + '\n  l1 ' + JSON.stringify(await listBoats(s, cx, cz)));
  { await run(s, 30, 0); const mk = await markSeen(s); check(mk >= 1, 'the strip shows a small mark for the boat left behind, 1,500 blocks away (' + mk + ' places)'); }
  check(la[0] < 2, 'the boats do not both stay awake out there (' + la[0] + ')');
  await hopFar(s, cx, cz);
  await run(s, 150, 0);
  const l1 = await listBoats(s, cx, cz);
  check(JSON.stringify(l1) === JSON.stringify(l0), 'back at the river both boats lie where they were, never two and never none (' + l1.slice(0, 1) + ' boats)');
  // a restart: save, a new run from the same files
  await flush(s);
  const host2 = s.host;
  const s2 = await boot(host2);
  await toTitle(s2);
  s2.cmd(2); await tk(s2, 0);
  await hopFar(s2, cx, cz);
  await run(s2, 150, 0);
  const l2 = await listBoats(s2, cx, cz);
  check(l2[0] === 2 && JSON.stringify(l2.slice(1)) === JSON.stringify(l0.slice(1)), 'after a restart both boats are in their places, none made again (' + l2[0] + ' boats)');
  const b2 = await B(s2, 100);
  check(b2.made === 1, 'and the game remembers that the found boat was made');
  R.s2 = s2; R.cx = cx; R.cz = cz;
  // --- 100,000 random ticks
  section('random rowing');
  const rr = await randomRows(R, s, QUICK ? 5000 : 100000, 7);
  check(rr && rr.bad === 0, 'no body is inside a block in ' + (QUICK ? 5000 : 100000) + ' random ticks (' + (rr && rr.bad) + ' inside)');
  check(rr && rr.off === 0, 'the player stays in the boat all the time, with no hand but its own on the oars (' + (rr && rr.off) + ' stretches out of it)');
  check(rr && rr.shallow === 0, 'no boat is ever over less than three blocks of water (' + (rr && rr.shallow) + ')');
  check(rr && rr.moved > (QUICK ? 5000 : 100000) / 10 && rr.far >= 3, 'and the boat did row about (' + (rr && rr.moved) + ' ticks moved, ' + (rr && rr.far) + ' blocks from where it began)');
  return b;
}

// 100,000 random ticks of rowing on the river: no body inside a block, no boat over less than three blocks of water. The cart runs bo_move itself, a stretch of 40 ticks to the command
async function randomRows(R, s, total, seed) {
  s.cmd(316, R.cx, R.cz); const e = (await tk(s, 0)).extra;
  const bxx = e[2], bzz = e[4];
  await hopFar(s, bxx, bzz - 3);
  await hop(s, bxx, R.sea, bzz - 2, 0, -10, 8);
  await pressX(s);
  let b = await B(s, 8);
  if (!b.on) return null;
  let bad = 0, shallow = 0, moved = 0, far = 0, runs = 0, rr_first = 0, off = 0, p0 = null;
  for (let i = 0; i < total; i += 40) {
    s.cmd(306, 40, seed, i / 20); const st = await tk(s, 0);
    if (process.env.BOAT_DEBUG && (st.extra[0] || st.extra[1]) && !rr_first) { rr_first = 1; s.cmd(300, 8); const e = (await tk(s, 0)).extra; console.log('  first trouble at tick ' + i + ' ' + JSON.stringify(st.extra) + ' boat ' + (e[4] / 256) + ',' + (e[5] / 256) + ' ys ' + e[6] + ' on ' + e[0] + ' sp ' + e[2]); }
    bad += st.extra[0]; shallow += st.extra[1]; moved += st.extra[2]; if (p0 === null) p0 = [st.extra[5], st.extra[6]];
    far = Math.max(far, Math.hypot(st.extra[5] - p0[0], st.extra[6] - p0[1]) / 256); runs++;
    if (!st.extra[4]) { off++; if (off === 1 && process.env.BOAT_DEBUG) console.log('  boat left at tick ' + i); }
  }
  return { bad, shallow, moved, far, runs, off };
}



// ---- the controls: the cart with one rule broken must fail the check that guards it ----
// the found boat, boarded by wading; returns what the ride showed
async function rideScene(src) {
  const host = new Host();
  const R = await toRiver(host, src);
  const s = R.s;
  const out = { made: R.made, ok: false };
  if (!R.made) return out;
  const l = await listBoats(s, R.x0, R.fz + 120);
  if (l[0] < 1) return out;
  const [bx, , bz] = l[1].split(',').map(Number);
  await hop(s, bx, R.sea, bz - 2, 0, -10, 8);
  await pressX(s);
  let b = await B(s, 8);
  out.on = b.on;
  if (!b.on) return out;
  s.cmd(308, 10, 10); await tk(s, 0);
  await stick(s, 130, 0, FWD);
  b = await B(s, 8);
  out.sp = b.sp; out.pot = b.pot; out.wet = b.wet; out.blind = b.blind; out.ok = true;
  const rr = await randomRowsOn(s, 30000, 11);
  out.rr = rr;
  await tk(s, bit(BTN.B)); await run(s, 5, 0);
  out.left = (await B(s, 8)).on === 0;
  await hopFar(s, R.x0 + 1500, R.fz + 120);
  await run(s, 30, 0);
  out.mark = await markSeen(s);
  return out;
}
async function randomRowsOn(s, total, seed) {
  let bad = 0, shallow = 0, moved = 0, off = 0;
  for (let i = 0; i < total; i += 40) {
    s.cmd(306, 40, seed, i / 20); const st = await tk(s, 0);
    bad += st.extra[0]; shallow += st.extra[1]; moved += st.extra[2]; if (!st.extra[4]) off++;
  }
  return { bad, shallow, moved, off };
}
// a restart after the found boat was rowed away: how many boats lie at the river
async function restartScene(src) {
  const host = new Host();
  const R = await toRiver(host, src);
  const s = R.s;
  if (!R.made) return { n: -1 };
  const l = await listBoats(s, R.x0, R.fz + 120);
  const [bx, , bz] = l[1].split(',').map(Number);
  await hop(s, bx, R.sea, bz - 2, 0, -10, 8);
  await pressX(s);
  const on = (await B(s, 8)).on;
  await stick(s, 90, 0, FWD);
  await tk(s, bit(BTN.B)); await run(s, 5, 0);
  const l1 = await listBoats(s, R.x0, R.fz + 120);
  if (process.env.BOAT_DEBUG) console.log('  restart scene: boarded ' + on + ', before ' + JSON.stringify(l[1]) + ' after ' + JSON.stringify(l1));
  await hopFar(s, R.x0 + 1500, R.fz + 120);
  await flush(s);
  const s2 = await boot(host, src);
  await toTitle(s2);
  s2.cmd(2); await tk(s2, 0);
  await hopFar(s2, R.x0, R.fz + 120);
  await run(s2, 200, 0);
  if (process.env.BOAT_DEBUG) for (let k = 0; k < 5; k++) { await run(s2, 100, 0); s2.cmd(317); console.log('   dbg ' + JSON.stringify((await tk(s2, 0)).extra)); console.log('   +' + (k + 1) * 100 + ' ready ' + ready() + ' made ' + (await B(s2, 8)).made + ' ' + JSON.stringify(await player(s2))); }
  const l2 = await listBoats(s2, R.x0, R.fz + 120);
  if (process.env.BOAT_DEBUG) console.log('  restart scene: after the restart ' + JSON.stringify(l2) + ' made ' + (await B(s2, 8)).made);
  return { n: l2[0], on, moved: l1[1] !== l[1] };
}

// reeds slow the boat to two fifths, ice stops it: the found boat rowed east through a stretch of one or the other
async function terrainScene(src, what) {
  const host = new Host();
  const R = await toRiver(host, src);
  const s = R.s;
  if (!R.made) return { ok: false };
  const l = await listBoats(s, R.x0, R.fz + 120);
  const [bx, ys, bz] = l[1].split(',').map(Number);
  await hop(s, bx, R.sea, bz - 2, 0, -10, 8);
  await pressX(s);
  if (!(await B(s, 8)).on) return { ok: false };
  // a stretch east of the boat, where the river is wide enough: the cells of the boat's way, 3 wide
  for (let x = bx + 4; x < bx + 60; x++) for (let z = bz - 1; z <= bz + 1; z++) {
    if (what === 'reeds') { if ((await getBlock(s, x, ys, z)) === 0) await cmd(s, 16, x, ys, z, K.B_REEDS); }
    else if ((await getBlock(s, x, ys - 1, z)) === K.B_WATER) await cmd(s, 16, x, ys - 1, z, K.B_ICE);
  }
  await stick(s, 130, 0, FWD);
  const a = await B(s, 8);
  await stick(s, 60, 0, FWD);
  const c = await B(s, 8);
  return { ok: true, speedBlocks: Math.hypot(c.px - a.px, c.pz - a.pz) / 256, beach: c.beach, x0: bx, x: c.px / 256, sp: c.sp };
}

// sitting in the boat: nothing is dug. Beached at the south bank, looking at it, the mine button held
async function digScene(src) {
  const host = new Host();
  const R = await toRiver(host, src);
  const s = R.s;
  if (!R.made) return { ok: false };
  const l = await listBoats(s, R.x0, R.fz + 120);
  const [bx, , bz] = l[1].split(',').map(Number);
  await hop(s, bx, R.sea, bz - 2, 0, -10, 8);
  await pressX(s);
  if (!(await B(s, 8)).on) return { ok: false };
  s.cmd(319); await tk(s, 0);                  // the pot is out: the hands are free but for the boat
  s.cmd(307, 0, 0); await tk(s, 0);
  let b;
  for (let i = 0; i < 60; i++) { await stick(s, 25, 0, FWD); b = await B(s, 8); if (b.beach >= 21) break; }
  const m0 = (await tk(s, 0)).mined;
  await stick(s, 600, 0, 0, 0, 0, bit(BTN.R2));
  const m1 = (await tk(s, 0)).mined;
  return { ok: b.beach >= 21, mined: m1 - m0 };
}
// a boat built with 3 boards and 1 resin?
// B where no bank is near and walls stand round the water: the found boat in a basin 7 blocks wide with stone 4 blocks from it on every side. Looking each way, B must put you into water, never into a wall
async function wallScene(src) {
  const host = new Host();
  const R = await toRiver(host, src);
  const s = R.s;
  if (!R.made) return { ok: false };
  const l = await listBoats(s, R.x0, R.fz + 120);
  const [bx, ys, bz] = l[1].split(',').map(Number);
  await hop(s, bx, R.sea, bz - 2, 0, -10, 8);
  await pressX(s);
  let b = await B(s, 8);
  if (!b.on) return { ok: false };
  const cx = b.px >> 8, cz = b.pz >> 8;
  for (let x = cx - 5; x <= cx + 5; x++) for (let z = cz - 5; z <= cz + 5; z++) {
    const d = Math.max(Math.abs(x - cx), Math.abs(z - cz));
    for (let y = ys - 4; y <= ys + 5; y++) await cmd(s, 16, x, y, z, d >= 4 ? K.B_STONE : (y < ys ? K.B_WATER : 0));
  }
  const out = { ok: true, inside: 0, wet: 0, left: 0, tries: 0 };
  for (let k = 0; k < 4; k++) {
    if (!(await B(s, 8)).on) { await hop(s, cx, ys - 1, cz, 0, 0, 4); await pressX(s); }
    if (!(await B(s, 8)).on) { out.ok = false; break; }
    for (let i = 0; i < 20 + 37 * k; i++) await tk(s, 0, 0, 0, 127, 0);        // the look turned another way each time
    await tk(s, bit(BTN.B));
    const pl = await player(s);
    const body = await getBlock(s, pl.bx, pl.py >> 8, pl.bz), head = await getBlock(s, pl.bx, (pl.py >> 8) + 1, pl.bz);
    out.tries++;
    if ((body !== 0 && body !== K.B_WATER) || (head !== 0 && head !== K.B_WATER)) out.inside++;
    await run(s, 12, 0);
    b = await B(s, 8);
    if (!b.on) out.left++;
    if (b.wet >= 1) out.wet++;
  }
  return out;
}
// the D-pad layout (a touch screen alone, a pad without sticks: no X, B both uses and leaves): with empty hands B gets you in, UP rows, and B at the bank lets you out and you stay out
// the last dry place north of a boat at (bx, bz): the first column going north whose block at the water's level is not water; null when it is more than 5 blocks off
async function shoreOf(s, bx, ys, bz) {
  for (let z = bz - 1; z >= bz - 5; z--) { const v = await getBlock(s, bx, ys - 1, z); if (v !== K.B_WATER && v !== 0) return z; }
  return null;
}
// with the lit pot in the hand, from the dry bank: the line says a boat can be entered, the press gets you in, the pot never touched the water
async function shoreScene(src) {
  const host = new Host();
  const R = await toRiver(host, src);
  const s = R.s;
  if (!R.made) return { ok: false };
  const l = await listBoats(s, R.x0, R.fz + 120);
  const [bx, ys, bz] = l[1].split(',').map(Number);
  const z0 = await shoreOf(s, bx, ys, bz);
  if (z0 === null) return { ok: false, far: true };
  await hop(s, bx, ys, z0, 0, -10, 12);
  s.cmd(308, 10, 10); await tk(s, 0);
  await run(s, 30, 0);
  let b = await B(s, 8);
  const out = { ok: true, blocks: bz - z0, wet0: b.wet, pot0: b.pot, prompt: b.nearId > 0 ? 1 : 0 };
  await pressX(s);
  b = await B(s, 8);
  out.on = b.on; out.pot = b.pot; out.ps = b.ps;
  return out;
}
async function dpadScene(src, pot) {
  CAPS = 512;
  try {
    const host = new Host();
    const s = await boot(host, src);
    await toTitle(s);
    s.cmd(2); await tk(s, 0);
    s.cmd(302); const e = (await tk(s, 0)).extra;
    const fz = e[1], x0 = e[0] + 14, sea = e[2];
    await cmd(s, 88); await cmd(s, 33);
    let b;
    for (let z = fz + 40; z <= fz + 160; z += 30) { await hop(s, x0, 58, z, 0, 0, 40); await run(s, 120, 0); b = await B(s, 100); if (b.made) break; }
    if (!b.made) return { ok: false };
    const l = await listBoats(s, x0, fz + 120);
    const [bx, , bz] = l[1].split(',').map(Number);
    if (pot) {          // the lit pot in the hand, on the dry bank
      const z0 = await shoreOf(s, bx, sea + 1, bz);
      if (z0 === null) return { ok: false, far: true };
      await hop(s, bx, sea + 1, z0, 0, -10, 12);
      s.cmd(308, 10, 10); await tk(s, 0); await run(s, 20, 0);
    } else { await hop(s, bx, sea, bz - 2, 0, -10, 8); s.cmd(319); await tk(s, 0); }      // or empty hands, in the water beside it
    await tk(s, bit(BTN.B)); await run(s, 3, 0);
    b = await B(s, 8);
    const out = { ok: true, on: b.on, ps: b.ps, pot: b.pot };
    if (!out.on) return out;
    s.cmd(307, 2048, 0); await tk(s, 0);        // the bow to the north bank, a few blocks off
    await run(s, 130, bit(BTN.UP));
    out.rowed = Math.hypot((await B(s, 8)).px - (bx * 256 + 128), (await B(s, 8)).pz - (bz * 256 + 128)) / 256;
    await run(s, 200, bit(BTN.UP));
    out.beach = (await B(s, 8)).beach;
    {       // DOWN pushes the beached boat off (B would get you out), then it is rowed to the bank again
      const p0 = await B(s, 8);
      await run(s, 25, bit(BTN.DOWN));
      const p1 = await B(s, 8);
      out.pushed = Math.hypot(p1.px - p0.px, p1.pz - p0.pz) / 256; out.onPushed = p1.on;
      await run(s, 200, bit(BTN.UP));
      out.beach2 = (await B(s, 8)).beach;
    }
    await tk(s, bit(BTN.B));
    out.onNext = (await B(s, 8)).on;
    await run(s, 10, 0);
    b = await B(s, 8);
    out.onLater = b.on; out.wet = b.wet;
    const pl = await player(s);
    out.feet = await getBlock(s, pl.bx, (pl.py >> 8) - 1, pl.bz);
    await tk(s, bit(BTN.B)); await run(s, 3, 0);      // and the next press gets you in again
    out.again = (await B(s, 8)).on;
    // the key the lines on the screen name: B here, C once a keyboard is there, X with a pad that has sticks
    s.cmd(320); out.keyDpad = (await tk(s, 0)).extra[0];
    await tk(s, bit(BTN.B)); await run(s, 3, 0);      // (out again, so the game reads the pad's kind)
    CAPS = 128; await run(s, 3, 0); s.cmd(320); out.keyKeys = (await tk(s, 0)).extra[0];
    // the keyboard as the web page sends it: C is the X button, W the D-pad's up and the left stick's up, X the B button
    await tk(s, bit(BTN.X)); await run(s, 3, 0);
    out.kbOn = (await B(s, 8)).on;
    s.cmd(307, 1024, 0); await tk(s, 0);
    await run(s, 60, bit(BTN.UP), 0, -127);
    out.kbSp = (await B(s, 8)).sp;
    await tk(s, bit(BTN.B)); await run(s, 3, 0);
    out.kbOut = (await B(s, 8)).on === 0;
    CAPS = 3; await run(s, 3, 0); s.cmd(320); out.keyPad = (await tk(s, 0)).extra[0];
    return out;
  } finally { CAPS = -1; M._ec_set_pad_caps(0); }
}
async function buildScene(src, boards) {
  const host = new Host();
  const R = await toRiver(host, src);
  const s = R.s;
  const bank = await bankAt(s, R.x0 + 50, R.fz + 80, -45);
  const aim = await findAim(s, bank);
  if (!aim) return { aim: false };
  const n0 = (await listBoats(s, bank.x, aim.z + 5))[0];
  await cmd(s, 33);
  await give(s, 0, K.B_BOARDS, boards); await give(s, 1, K.I_RESIN, 1);
  await tele(s, bank.x, bank.top + 1, aim.z, 0, aim.pitch);
  await pressX(s);
  const n1 = (await listBoats(s, bank.x, aim.z + 5))[0];
  return { aim: true, made: n1 - n0 };
}


// the four ways from home, as the land's rule makes them: on foot straight to the neighbour's fire, or on foot to the river on the border, by boat along it, on foot to the fire.
// A model of the two ways with the plan's walking speed (360 blocks in 86 s), the boat's 7 blocks a second and 6 seconds to get in and out; not a bot that plays the boat
async function fourWays() {
  const host = new Host();
  const s = await boot(host);
  await toTitle(s);
  s.cmd(2); await tk(s, 0);
  s.cmd(318); const e = (await tk(s, 0)).extra;
  const WALK = 360 / 86, BOAT = 7, LS = 320, names = ['west', 'north', 'south', 'east'];
  let longer = 0; const rows = [];
  for (let k = 0; k < 4; k++) {
    const [river, hx, hz, tx, tz] = e.slice(k * 5, k * 5 + 5);
    const dx = k === 0 ? -1 : k === 3 ? 1 : 0, dz = k === 1 ? -1 : k === 2 ? 1 : 0;
    const walkT = Math.hypot(tx - hx, tz - hz) / WALK;
    if (!river) { longer++; rows.push(names[k] + ': no river, on foot ' + walkT.toFixed(0) + ' s, no boat way'); continue; }
    const border = dx !== 0 ? (dx > 0 ? LS : 0) : (dz > 0 ? LS : 0);
    const perp1 = Math.abs((dx !== 0 ? hx : hz) - border), perp2 = Math.abs((dx !== 0 ? tx : tz) - border);
    const tang = Math.abs((dx !== 0 ? tz - hz : tx - hx));
    const boatT = (perp1 + perp2) / WALK + tang / BOAT + 6;
    if (boatT > walkT) longer++;
    rows.push(names[k] + ': on foot ' + walkT.toFixed(0) + ' s, by the river ' + boatT.toFixed(0) + ' s');
  }
  console.log('  ' + rows.join('\n  '));
  check(longer >= 2, 'the river is the longer way in at least two of the four ways from home (' + longer + ' of 4): the boat is a choice, not a gift');
}

// the lamp at the bow is one of the lamps that move (long_light.ember): on by night, off by day, a block and a half before the one who sits in the boat
async function lampScene() {
  const R = await toRiver(new Host()), s = R.s;
  await settle(s); await hop(s, R.x0, 40, R.fz + 60, 0, 0, 10); s.cmd(322); await tk(s, 0);
  const lamp = async (time) => { s.cmd(319, time); await tk(s, 0); await run(s, 3, 0); s.cmd(321); return (await tk(s, 0)).extra; };
  const n = await lamp(31000), on = await B(s, 60), d = await lamp(9000);
  check(on.on === 1, 'one sits in the boat of the first river (' + JSON.stringify(on).slice(0, 200) + ')');
  check(n[0] === 1 && n[1] === 11 && n[2] === 12 && Math.abs(n[3] - 416) < 60, 'by night the lamp at the bow shines: reach ' + n[1] + ', strength ' + n[2] + ', ' + n[3] + '/256 of a block before you');
  check(d[0] === 0, 'by day it is off (' + d[0] + ')');
}
async function controls() {
  await lampScene();
  section('controls: each rule broken on purpose');
  const base = await rideScene(CART);
  check(base.ok && base.sp === VMAX && base.pot > 0 && base.wet === 0 && base.blind === 1, 'the plain cart rides: full speed, pot lit, dry, hand hidden (speed ' + base.sp + ', pot ' + base.pot + ', wet ' + base.wet + ', hidden ' + base.blind + ')');
  check(base.rr && base.rr.bad === 0 && base.rr.shallow === 0 && base.rr.off === 0, 'and 30,000 random ticks of the plain cart keep it in the water (' + JSON.stringify(base.rr) + ')');
  check(base.left === true && base.mark >= 1, 'it can be left, and its mark shows on the strip far away (' + base.mark + ' places)');
  const mut = (a, b) => mutate(CART, a, b);
  let c;
  c = await rideScene(mut('const BT_ACC: i64 = 64;', 'const BT_ACC: i64 = 20;'));
  control(c.sp !== VMAX, 'a boat that gains speed slowly does not reach full speed in 2 seconds');
  c = await rideScene(mut('g_vy = 0; g_wet = 0; g_ground = 1; g_fall = 0;', 'g_vy = 0; g_wet = 2; g_ground = 1; g_fall = 0;'));
  control(c.pot === 0 || c.wet !== 0, 'if the water counted while you sit in the boat the pot would go out');
  c = await rideScene(mut('    g_blind = true;\n    return true;', '    g_blind = false;\n    return true;'));
  control(c.blind === 0, 'a boat that shows the hand');
  c = await rideScene(mut('if (!bt_okp(lx, pz0, ys) || !bt_okp(lx, pz0 - 140, ys) || !bt_okp(lx, pz0 + 140, ys)) { vx = 0; blocked = true; }', 'if (false) { vx = 0; blocked = true; }'));
  control(c.rr && (c.rr.bad > 0 || c.rr.shallow > 0), 'a boat that does not look ahead along x leaves the water: ' + JSON.stringify(c.rr));
  c = await rideScene(mut('if (!bt_okp(px0, lz, ys) || !bt_okp(px0 - 140, lz, ys) || !bt_okp(px0 + 140, lz, ys)) { vz = 0; blocked = true; }', 'if (false) { vz = 0; blocked = true; }'));
  control(c.rr && (c.rr.bad > 0 || c.rr.shallow > 0), 'a boat that does not look ahead along z leaves the water: ' + JSON.stringify(c.rr));
  c = await rideScene(mut('bt_mark_x = x; color(C_SAND); rect(x - 2, 3, 5, 1); rect(x - 1, 4, 3, 1); rect(x, 1, 1, 2);', ''));
  control(c.mark < 1, 'no mark on the strip: nothing is seen far away');
  c = await rideScene(mut('    bo_found();\n', ''));
  control(c.made !== 1, 'no boat is found at the river when the call is left out');
  const t0 = await terrainScene(CART, 'reeds');
  check(t0.ok && t0.speedBlocks > 1.5 && t0.speedBlocks < 3.6, 'in reeds the boat goes at two fifths of its speed (' + (t0.speedBlocks || 0).toFixed(2) + ' blocks in a second, 7 in clear water)');
  const t1 = await terrainScene(mut('if (vox_get(px0 >> 8, ys, pz0 >> 8) == B_REEDS) { vel = (vel * 2) / 5; }', 'if (vox_get(px0 >> 8, ys, pz0 >> 8) == B_REEDS) { vel = vel; }'), 'reeds');
  control(t1.ok && t1.speedBlocks > 6, 'a boat that ignores reeds goes at full speed through them');
  const i0 = await terrainScene(CART, 'ice');
  check(i0.ok && i0.beach > 0 && i0.x < i0.x0 + 6, 'ice across the way stops the boat (beached ' + i0.beach + ', ' + ((i0.x || 0) - (i0.x0 || 0)).toFixed(1) + ' blocks on)');
  const i1 = await terrainScene(mut('if (!is_water(vox_get(cx, ys - 1, cz)) || !is_water(vox_get(cx, ys - 2, cz))', 'if (!is_water(vox_get(cx, ys - 2, cz)) || !is_water(vox_get(cx, ys - 2, cz))'), 'ice');
  control(i1.ok && i1.beach === 0, 'a boat that does not mind the top layer lets ice pass');
  const d0 = await digScene(CART);
  check(d0.ok && d0.mined === 0, 'sitting in the boat at the bank with the mine button held digs nothing (' + d0.mined + ' blocks mined)');
  const d1 = await digScene(mut('fn bo_busy() -> bool { return bt_on; }', 'fn bo_busy() -> bool { return false; }'));
  control(d1.ok && d1.mined > 0, 'a boat that does not hold your hands lets you dig the bank');
  const r0 = await restartScene(CART);
  check(r0.on === 1 && r0.moved, 'the boat was boarded and rowed away from its block');
  check(r0.n === 1, 'the found boat, rowed away and left, is still the only boat at the river after a restart (' + r0.n + ')');
  const r1 = await restartScene(mut('bt_made = f & 1;', 'bt_made = 0;'));
  control(r1.n === 2, 'a game that forgets it found the boat finds it again after a restart: two boats (' + r1.n + ')');
  const u0 = await buildScene(CART, 3);
  check(u0.aim && u0.made === 0, 'with 3 boards and 1 resin no boat is built (' + JSON.stringify(u0) + ')');
  const u1 = await buildScene(mut('const BT_BOARDS: i64 = 6;', 'const BT_BOARDS: i64 = 2;'), 3);
  control(u1.made === 1, 'a boat that cost 2 boards would be built from 3');
  const dp2 = await dpadScene(mutate(CART, 'fn bo_keych() -> i64 { if (kb()) { return 67; } if (g_stk != 0) { return 88; } return 66; }', 'fn bo_keych() -> i64 { return 88; }'));
  control(dp2.ok && (dp2.keyDpad !== 66 || dp2.keyKeys !== 67), 'lines that always say X name a key the keyboard and the D-pad do not have for it');
  const dp4 = await dpadScene(mutate(CART, 'if (bp(3) && bt_sp == 0 && bt_push == 0) { bt_push = 20; sfx_place(); }', ''));
  control(dp4.ok && !(dp4.pushed > 0.8), 'without DOWN nothing pushes a beached boat off on the D-pad');
  const sh1 = await shoreScene(mutate(CART, 'const BT_REACH: i64 = 1280;', 'const BT_REACH: i64 = 896;'));
  control(sh1.ok && (sh1.on !== 1 || sh1.prompt !== 1), 'a reach of three and a half blocks does not get the pot into the found boat from the dry bank (' + JSON.stringify(sh1) + ')');
  const sh2 = await shoreScene(mutate(CART, '    bt_near = bo_reach();', '    bt_near = bo_nearest(6);').replace('const BT_REACH: i64 = 1280;', 'const BT_REACH: i64 = 896;'));
  control(sh2.ok && sh2.prompt === 1 && sh2.on !== 1, 'a line that asks another question than the press offers a boat that cannot be entered');
  const dp1 = await dpadScene(mutate(CART, 'if (bt_out_t == g_play_t) { return true; }', ''));
  control(dp1.ok && dp1.on === 1 && dp1.onNext === 1, 'on the D-pad the press that lets you out would get you in again in the same tick (' + JSON.stringify(dp1) + ')');
  const w1 = await wallScene(mutate(CART, 'if (bt_wet_way(x, z, ys, a, d)) {', 'if (k == 0) {'));
  control(w1.ok && w1.inside > 0, 'a boat that lets you out four blocks to the right without looking puts you into the wall (' + JSON.stringify(w1) + ')');
}

async function main() {
  M = await L.openModule(MODULE);
  if (process.env.BOAT_ONLY === 'lamp') { await lampScene(); return; }
  if (process.env.BOAT_ONLY === 'dig') { console.log(JSON.stringify(await digScene(CART))); console.log(JSON.stringify(await digScene(mutate(CART, 'fn bo_busy() -> bool { return bt_on; }', 'fn bo_busy() -> bool { return false; }')))); return; }
  if (process.env.BOAT_ONLY === 'terrain') { for (const w of ['reeds', 'ice']) console.log(w, JSON.stringify(await terrainScene(CART, w))); return; }
  if (process.env.BOAT_ONLY === 'restart') { console.log(JSON.stringify(await restartScene(CART))); console.log(JSON.stringify(await restartScene(mutate(CART, 'bt_made = f & 1;', 'bt_made = 0;')))); return; }
  const host = new Host();
  section('the boat of the first river');
  const R = await toRiver(host);
  const s = R.s;
  check(R.made === 1, 'a boat is made at the first river south of home when one comes near (the boat of the save: made ' + R.made + ')');
  const b0 = await B(s, 100);
  check(b0.near >= 1, 'it is a thing of kind 10 that the game finds (' + b0.near + ' boats within 100 blocks)');
  const first = b0.first;
  s.cmd(305, first); const th = (await tk(s, 0)).extra;
  check(th[0] === 10 && th[2] === R.sea + 1, 'its block is the cell of air over the water (y ' + th[2] + ', the sea ' + R.sea + ')');
  console.log('  found boat at ' + th[1] + ',' + th[3] + ' turn ' + th[4]);
  const bx = th[1], bz = th[3];
  // the bank north of it
  const bank = await bankAt(s, bx, bz - 20);
  check(bank.water > 0 && bank.top > 0, 'the north bank of the river is found at z ' + bank.z + ' (water from ' + bank.water + ')');
  savePng(s, 'bank');
  await rowSections(R, s, bank, bx, bz);
  section('B between walls');
  const w0 = await wallScene(CART);
  check(w0.ok && w0.tries === 4 && w0.left === 4 && w0.inside === 0, 'B in a basin with walls 4 blocks off never puts you into a wall (' + JSON.stringify(w0) + ')');
  check(w0.ok && w0.wet === 4, 'each time you are in the water beside the boat (' + w0.wet + ' of 4)');
  section('from the bank with the pot');
  const sh = await shoreScene(CART);
  check(sh.ok && sh.wet0 === 0 && sh.pot0 > 0 && sh.prompt === 1, 'on the dry bank, ' + sh.blocks + ' blocks from the found boat, the line offers the boat and the pot is lit (' + JSON.stringify(sh) + ')');
  check(sh.ok && sh.on === 1 && sh.ps === 1 && sh.pot > 0, 'the press gets you in from there and the pot is still lit: it never touched the water');
  section('the D-pad layout');
  const dp = await dpadScene(CART);
  check(dp.ok && dp.on === 1 && dp.rowed > 0.5, 'on the D-pad alone B gets you into the boat and UP rows it (' + JSON.stringify(dp) + ')');
  check(dp.ok && dp.beach >= 20 && dp.onNext === 0 && dp.onLater === 0 && dp.feet !== 0 && dp.feet !== K.B_WATER, 'B at the bank lets you out and you stay out, on the ground (in the boat the next tick ' + dp.onNext + ', later ' + dp.onLater + ', under you ' + dp.feet + ')');
  check(dp.ok && dp.again === 1, 'the next press of B gets you in again');
  check(dp.ok && dp.pushed > 0.8 && dp.onPushed === 1 && dp.beach2 >= 20, 'DOWN pushes the beached boat off and you stay in it (' + (dp.pushed || 0).toFixed(2) + ' blocks back)');
  check(dp.kbOn === 1 && dp.kbSp > 3000 && dp.kbOut, 'on a keyboard C gets you in, W rows and X gets you out (speed ' + dp.kbSp + ')');
  const dpp = await dpadScene(CART, true);
  check(dpp.ok && dpp.on === 1 && dpp.ps === 1 && dpp.pot > 0, 'on the D-pad alone B gets you in with the lit pot in the hand, and it stays lit (' + JSON.stringify({ on: dpp.on, ps: dpp.ps, pot: dpp.pot }) + ')');
  check(dpp.ok && dpp.onNext === 0 && dpp.onLater === 0, 'and B at the bank lets you out with it');
  check(dp.keyDpad === 66 && dp.keyKeys === 67 && dp.keyPad === 88, 'the lines name the key of the pad in the hand: B on the D-pad alone, C on a keyboard, X on a pad with sticks (' + [dp.keyDpad, dp.keyKeys, dp.keyPad].map((c) => String.fromCharCode(c)).join(' ') + ')');
  section('the four ways from home');
  await fourWays();
  if (!process.env.BOAT_NO_CONTROLS) await controls();
}
main().then(() => {
  console.log('cairnlight_boat_test: ' + (fails ? 'FAIL (' + fails + ' failures)' : 'PASS') + ' ' + checks + ' checks');
  process.exit(fails ? 1 : 0);
}).catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_boat_test: FAIL (exception)'); process.exit(1); });
