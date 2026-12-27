#!/usr/bin/env node
// cairnlight_boat_test.cjs <REPO> <module.js>
// CAIRNLIGHT in THE LONG LAND: the boat (console/carts/cairnlight/long_boat.ember, plan_LONG_LAND.md 5.3). A bot plays it from the title on the first river south of home with real input:
// the boat found there, a boat made of 6 BOARDS and 1 RESIN (and what is said when the things are missing), getting in, the 2 seconds to full speed, the 3 of gliding, the turn of 45 degrees a
// second, the look that follows, the beach and the push off, getting out at the bank and into the water (a pot lit in the boat dies in the water), the boats asleep over 1,000 blocks away and
// over a restart (never two, never none), 100,000 random ticks of rowing in which no body is inside a block and no boat sits over less than three blocks of water, and the strip's small mark.
// Each rule has a control: the same cart with the rule broken must fail its check. Points that need another package's real code are marked AT THE JOIN. ASCII only; prints "cairnlight_boat_test: PASS".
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
    if (op == 300) { tracen(bt_on ? 1 : 0); tracen(bt_id); tracen(bt_sp); tracen(bt_h); tracen(bt_px); tracen(bt_pz); tracen(bt_ys); tracen(bt_made); tracen(bt_lx); tracen(bt_lz); tracen(bt_beach); tracen(thing_near(g_px >> 8, g_pz >> 8, load(51), 10)); tracen(thing_nth(0)); tracen(bt_msg_t > 0 ? bt_msg : 0); tracen(g_blind ? 1 : 0); tracen(fi_ps); tracen(g_pot); tracen(g_lag); tracen(g_wet); tracen(bt_push); tracen(bt_near); tracen(fi_n); tracen(g_yaw16); tracen(bt_msg_t); tracen(g_py); }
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
        tracen(bad); tracen(shallow); tracen(moved); tracen(far);
    }
    if (op == 307) { bt_h = load(51) * 16; bt_sp = load(52); }
    if (op == 308) { fi_add(load(51), load(52)); fi_ps = FP_HAND; g_pot = FI_POT_MAX; }
    if (op == 309) { cursor(0 - 300, 0); let w: i64 = bo_msg_text(load(51)); tracen(w + 300); tracen(fi_rel(load(52), load(53))); }
    if (op == 311) { let ok: bool = bo_aim(); tracen(ok ? 1 : 0); tracen(bt_ax); tracen(bt_ays); tracen(bt_az); tracen(g_yaw16); tracen(g_pitch16); tracen(g_px); tracen(g_py); tracen(g_pz); tracen(inv_count(B_BOARDS)); tracen(inv_count(I_RESIN)); }
    if (op == 314) { let yaw: i64 = g_yaw16 >> 4; let pit: i64 = g_pitch16 >> 4; let sy: i64 = isin(yaw); let cy: i64 = icos(yaw); let sp: i64 = isin(pit); let cp: i64 = icos(pit);
        let dx: i64 = (sy * cp) >> 14; let dy: i64 = sp; let dz: i64 = (cy * cp) >> 14; let mut x: i64 = g_px; let mut y: i64 = eye_y(); let mut z: i64 = g_pz; tracen(y); tracen(dy); tracen(dz);
        for (let mut i: i64 = 0; i < 24; i += 1) { x += (dx * 64) >> 14; y += (dy * 64) >> 14; z += (dz * 64) >> 14; let v: i64 = vox_get(x >> 8, y >> 8, z >> 8); if (v != 0) { tracen(i); tracen(x >> 8); tracen(y >> 8); tracen(z >> 8); tracen(v); tracen(bt_surface(x >> 8, y >> 8, z >> 8)); break; } } }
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
const tk = async (s, mask, lx, ly, rx, ry) => { const st = s.tick(mask || 0, lx, ly, rx, ry); s.host.drv.poll(); await tick(); return st; };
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
  return { on: e[0], id: e[1], sp: e[2], h: e[3], px: e[4], pz: e[5], ys: e[6], made: e[7], lx: e[8], lz: e[9], beach: e[10], near: e[11], first: e[12], msg: e[13], blind: e[14], ps: e[15], pot: e[16], lag: e[17], wet: e[18], push: e[19], nearId: e[20], fires: e[21], yaw: e[22], msgT: e[23], py: e[24], st };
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
  check(pl.bx === (b.px >> 8) && pl.fx === (b.px & 255) && pl.bz === (b.pz >> 8) && pl.fz === (b.pz & 255), 'you sit where the boat is');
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
  return b;
}


async function main() {
  M = await L.openModule(MODULE);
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
}
main().then(() => {
  console.log('cairnlight_boat_test: ' + (fails ? 'FAIL (' + fails + ' failures)' : 'PASS') + ' ' + checks + ' checks');
  process.exit(fails ? 1 : 0);
}).catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_boat_test: FAIL (exception)'); process.exit(1); });
