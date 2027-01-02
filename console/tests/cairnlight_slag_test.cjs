#!/usr/bin/env node
// cairnlight_slag_test.cjs <REPO> <module.js> [--quick] [--seeds N]
// THE LONG LAND, package ll-slag: the three fires whose question is slag or what belongs to it, and what a bucket of slag and clinker are good for (long_slag.ember, plan_LONG_LAND.md 4.4 and 5.2b).
//   question  every tower of the three lands, as the land makes it, refuses the pot, the emberstone and (but for the Cinderlands) the bucket of slag at every hour; towers of other lands ask what they asked
//   answers   a bot with buttons and sticks plays every answer from fourteen blocks away, over several seeds: what each costs (the balance rule: none under half of the second best on average)
//   wrong     what looks like an answer and is none: a soft stone on the vent, a hand that is wet, a stone in the bowl, sand in the gaps, loam over the slag
//   uses      slag keeps creatures out, lights a kiln, sets a way across a river; a keg blows it away and not the clinker; what would burn asks first; the order for powder
// Each rule has a control: the same game with the rule broken must fail. ASCII only; prints "cairnlight_slag_test: PASS".
'use strict';
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const { Bot, Host, BTN, bit } = require('./cairnlight_bot.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] && !process.argv[3].startsWith('--') ? process.argv[3] : path.join(REPO, 'web', 'console', 'ember_console.js'));
const QUICK = process.argv.includes('--quick');
const SEEDS = process.argv.indexOf('--seeds') > 0 ? +process.argv[process.argv.indexOf('--seeds') + 1] : (QUICK ? 1 : 6);
const ONLY = process.env.SLAG_ONLY ? process.env.SLAG_ONLY.split(',') : null, FIRST = +(process.env.SLAG_FIRST || 1);
let M, fails = 0, checks = 0; const t0 = Date.now();
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const want = (n) => !ONLY || ONLY.includes(n);
const CART = L.cartSource(REPO);
const K = {}; for (const m of CART.matchAll(/const ([A-Z][A-Z0-9_]*): i64 = (-?\d+);/g)) K[m[1]] = +m[2];
const mutate = (from, to, src) => { const s = src || CART, n = s.split(from).length - 1; if (n !== 1) throw new Error('control: "' + from.slice(0, 70) + '" occurs ' + n + ' times'); return s.replace(from, to); };

const OPS = `
    if (op == 600) { let fx: i64 = load(51); let fz: i64 = load(52); let w: i64 = load(53); let mut n: i64 = 0; for (let mut r: i64 = 1; r < 14 && n < load(54); r += 1) { for (let mut a: i64 = 0 - r; a <= r && n < load(54); a += 1) { for (let mut c: i64 = 0 - r; c <= r && n < load(54); c += 1) { if (max(abs(a), abs(c)) == r && march_kind(fx + a, fz + c) == w && !is_great(fx + a, fz + c)) { tracen(fx + a); tracen(fz + c); n += 1; } } } } }
    if (op == 601) { fi_sync(); let t: i64 = fi_ti(load(51), load(52)); tracen(t < 0 ? 0 - 1 : ft_b[t]); tracen(fi_m_t > 0 ? fi_m : 0); tracen(fi_m_p); tracen(fl_bucket); tracen(sl_jn == 0 ? 0 - 1 : sl_jn - g_time); tracen(sl_jl == 0 ? 0 - 1 : g_time - sl_jl); tracen(t < 0 ? 0 : sl_cells(t)); tracen(t < 0 ? 0 : sl_sand(t)); tracen(sl_thrown); tracen(sl_blown); tracen(t < 0 ? 0 : (sl_vent(t) ? 1 : 0)); tracen(g_wet_until - g_time); tracen(lk_lit_n()); }
    if (op == 602) { fi_ps = load(51); g_pot = FI_POT_MAX; fl_bucket = load(52); }
    if (op == 603) { for (let mut i: i64 = 0; i < NSLOT; i += 1) { g_inv_n[i] = 0; g_inv_id[i] = 0; } g_wet_until = 0; g_wet = 0; g_hint_seen = (1 << 60) - 1; g_ll_keys = LL_KEYS; }
    if (op == 604) { fi_sync(); let t: i64 = fi_ti(load(51), load(52)); tracen(lf_use(B_CAIRN, ft_x[t], ft_y[t] - 1, ft_z[t]) ? 1 : 0); tracen(ft_b[t]); tracen(fi_m); tracen(fi_m_p); }
    if (op == 605) { for (let mut x: i64 = load(51); x <= load(54); x += 1) { for (let mut z: i64 = load(53); z <= load(56); z += 1) { for (let mut y: i64 = load(52); y <= load(55); y += 1) { vox_set(x, y, z, load(57)); } } } }
    if (op == 606) { let mut n: i64 = 0; for (let mut x: i64 = load(51); x <= load(54); x += 1) { for (let mut z: i64 = load(53); z <= load(56); z += 1) { for (let mut y: i64 = load(52); y <= load(55); y += 1) { if (vox_get(x, y, z) == load(57)) { n += 1; } } } } tracen(n); }
    if (op == 607) { tracen(inv_count(load(51))); let mut n: i64 = 0; for (let mut i: i64 = 0; i < NITEM; i += 1) { if (g_it_id[i] == load(51)) { n += g_it_n[i]; } } tracen(n); }
    if (op == 608) { tracen((g_hint_seen >> load(51)) & 1); g_hint_seen = load(52) != 0 ? 0 : g_hint_seen; }
    if (op == 610) { for (let mut y: i64 = load(52) - 1; y >= load(52) - 7; y -= 1) { for (let mut k: i64 = 0; k < 9; k += 1) { tracen(vox_get(load(51) + k % 3 - 1, y, load(53) + k / 3 - 1)); } } }
    if (op == 618) { let e: i64 = fi_find(load(51), load(52)); tracen(fi_es[e]); if (load(53) >= 0) { fi_es[e] = load(53); } }
    if (op == 611) { let e: i64 = fi_find(load(51), load(52)); if (e >= 0) { fi_es[e] = 0; } fi_flags(); fi_ban_t = 0; }
    if (op == 612) { g_wet_until = load(51) == 0 ? 0 : g_time + load(51); }
    if (op == 613) { let mut n: i64 = 0; for (let mut r: i64 = 2; r < 14 && n == 0; r += 1) { for (let mut a: i64 = 0 - r; a <= r && n == 0; a += 1) { for (let mut c: i64 = 0 - r; c <= r && n == 0; c += 1) { if (max(abs(a), abs(c)) == r && march_kind(a, c) == load(51) && is_great(a, c)) { tracen(a); tracen(c); n = 1; } } } } }
    if (op == 614) { vox_set(load(51), load(52), load(53), B_KEG); keg_blast(load(51), load(52), load(53)); }
    if (op == 615) { ob_tk_v = 0; ob_tk_g = 7; ob_filled = 0; ld_cnt[7] = load(51); ld_coal = 0; ld_good = 0 - 1; }
    if (op == 616) { sl_scooped(load(51)); tracen(ld_good); tracen(ld_coal); ob_tk_v = 0 - 1; ld_good = 0 - 1; }
    if (op == 617) { for (let mut y: i64 = load(52) + 1; y >= load(52) - 3; y -= 1) { for (let mut k: i64 = 0; k < 6; k += 1) { tracen(vox_get(load(51), y, load(53) + k)); } } }
    if (op == 609) { fi_sync(); fi_catch(fi_ti(load(51), load(52)), false); }
`;
const stand = async (b, x, y, z, yaw, pitch) => { for (let i = 0; i < 3000; i++) { await b.cmd(120, x, y, z, yaw || 0, pitch || 0); await b.cmd(19); await b.cmd(21, 600, 0); if (i > 6 && (await b.cmd(121, x, z))[0] >= 64) return i; } throw new Error('the land never got ready at ' + [x, y, z]); };
const ground = async (b, x, z) => { await stand(b, x, 60, z); const y = (await b.cmd(121, x, z))[2] + 1; for (let i = 0; i < 20; i++) { await b.cmd(120, x, y, z, 0, 0); await b.cmd(19); } await b.idle(5); await b.cmd(21, 600, 0); };
const box = async (b, x0, y0, z0, x1, y1, z1, id) => { b.s.setSlot(56, z1); b.s.setSlot(57, id); b.painting = true; await b.cmd(605, x0, y0, z0, x1, y1); b.painting = false; };          // (the driver's own work is not the game's: it does not count for the dearest tick)
const count = async (b, x0, y0, z0, x1, y1, z1, id) => { b.s.setSlot(56, z1); b.s.setSlot(57, id); b.painting = true; const n = (await b.cmd(606, x0, y0, z0, x1, y1))[0]; b.painting = false; return n; };
const get = async (b, x, y, z) => (await b.cmd(14, x, y, z, 0))[0];
const have = async (b, id) => { const e = await b.cmd(607, id); return { inv: e[0], heap: e[1] }; };
const KEYS = ['lit', 'm', 'mp', 'bucket', 'jn', 'jl', 'cells', 'sand', 'thrown', 'blown', 'vent', 'wet', 'kegs'];
const look = async (b, B) => { const e = await b.cmd(601, B.mx, B.mz), o = {}; KEYS.forEach((k, i) => { o[k] = e[i]; }); return o; };
async function play(src, seed, host) {
  const b = new Bot(M, host || new Host(), K);
  await b.boot(src || CART, { ops: OPS, seed: seed === undefined ? 42 : seed });
  await b.toTitle(); await b.idle(5); await b.press(BTN.A, 5);
  await b.cmd(88); await b.cmd(33);
  await b.cmd(609, 0, 0);                                     // home burns: the rest of the game is as after the first fire
  return b;
}
async function towers(b, kind, n) { const e = await b.cmd(600, 0, 0, kind, n), out = []; for (let i = 0; i + 1 < e.length; i += 2) out.push(await b.bowl(e[i], e[i + 1])); return out; }
module.exports = { K, CART, mutate };

// ---- the hands of the bot ----
async function bag(b, list, o) {             // what it carries: [id, n] by slot; the pot in the hands or not; what is in the bucket
  await b.cmd(603); for (let i = 0; i < list.length; i++) await b.cmd(37, i, list[i][0], list[i][1]);
  await b.cmd(602, o && o.pot ? K.FP_HAND : K.FP_EMPTY, (o && o.bucket) || 0);
  if (o && o.tools) for (let k = 0; k < 4; k++) await b.cmd(24, k, o.tools, 500); else for (let k = 0; k < 4; k++) await b.cmd(24, k, 1, 120);
}
const yawOf = (dx, dz) => Math.round((Math.atan2(dx, dz) / (2 * Math.PI)) * 65536) & 65535;
async function center(b, x, z, tol, max) { for (let k = 0; k < (max || 90); k++) { const [lx, ly, d] = b.walkSticks(x + 0.5, z + 0.5, 90); if (d < (tol || 0.1)) break; await b.raw(0, lx, ly, 0, 0); } await b.idle(3); }
// up by blocks put under the feet: a jump, and at its top one block straight down
async function pillar(b, top, ids) {
  await b.selectAny(ids); await b.look(b.st.yaw16, -15800);
  for (let g = 0; g < 60; g++) {
    const y = (b.st.py + 20) >> 8; if (y >= top) return true;
    if (!(await b.selectAny(ids))) return false;
    await b.raw(bit(BTN.A));
    let put = false; for (let k = 0; k < 40; k++) { const up = b.st.py >= (y + 1) * 256 + 4; await b.raw(up && !put ? bit(BTN.L2) : 0); if (up) put = true; if (put && b.st.ground && b.st.py >= (y + 1) * 256 - 2) break; if (!put && k > 30) break; }
    await b.idle(1); if (b.st.mode !== 2) return false;
  }
  return false;
}
// one block ahead of the feet, level with them (the edge of what one stands on), and a step onto it
async function ahead(b, dx, dz, ids, walk, pitch) {
  const x = b.st.px >> 8, z = b.st.pz >> 8, y = (b.st.py + 20) >> 8;
  await b.selectAny(ids); await b.look(yawOf(dx, dz), pitch || -9000); await b.press(BTN.L2, 6);
  const ok = (await get(b, x + dx, y - 1, z + dz)) > 0; if (ok && walk !== false) await center(b, x + dx, z + dz, 0.15);
  return ok;
}
const use = async (b, x, y, z, n) => { await b.lookAt(x, y, z); await b.press(BTN.L2, n === undefined ? 4 : n); };
const PADS = [K.B_LOAM, K.B_SLATE];

const trace = async (b, B, w) => { if (!process.env.DBG) return; const o = await look(b, B); console.log('   ' + w, b.ticks - b.t0, 'at', (b.st.px / 256 - B.x).toFixed(2), (b.st.py / 256 - B.y).toFixed(2), (b.st.pz / 256 - B.z).toFixed(2), 'warm', b.st.warm, 'mode', b.st.mode, JSON.stringify(o)); };

// ---- the answers. Each gets a bot that stands some ten blocks from the tower's foot with the things it needs, and plays until the fire burns. What it used up is priced in seconds of work (PRICE) ----
const S = 60;
// what a thing costs to get, in seconds, from the tables of the game (ticks by hand or with a slate tool, the recipes) and the way to it
const PRICE = { [K.B_LOAM]: 0.7, [K.B_SLATE]: 1.5, [K.B_SLATEBRICK]: 3 };          // (kegs: MORE; the emberstone is the same flame in every answer)
const START = { [K.LL_CINDER]: [5, -3], [K.LL_KETTLE]: [-9, -8], [K.LL_SANDS]: [-10, -14] };
async function begin(b, B, list, o) {
  const [dx, dz] = START[B.kind]; await b.cmd(3, (o && o.hour) || 6000);
  await ground(b, B.x + dx, B.z + dz); await b.cmd(21, 600, 0);
  await bag(b, list, o); b.tiles.clear(); await b.idle(5); b.t0 = b.ticks; b.goods0 = list.slice(); b.bucket0 = (o && o.bucket) || 0;
}
async function cost(b, B) {                  // { s: seconds played, goods: seconds of work used up, warm }
  let goods = 0; for (const [id, n] of b.goods0) if (PRICE[id]) goods += PRICE[id] * Math.max(0, n - (await have(b, id)).inv);
  return { s: (b.ticks - b.t0) / S, goods, warm: b.st.warm };
}
const lit = async (b, B) => (await look(b, B)).lit === 1;
const until = async (b, B, f, max) => { for (let i = 0; i < max; i += 4) { const o = await look(b, B); if (f(o)) return o; await b.idle(3); } return null; };
const near = (b, x, z, r) => b.go((a, y, c) => Math.abs(a - x) + Math.abs(c - z) <= (r || 0), x, z, { max: 6000 });
const FILL = [K.B_LOAM, K.B_SLATE];

// CINDERLANDS: a pillar five blocks from the bowl on the side whose ground is no slag, and a way of blocks over the rim at the height of its top. B.d: the side
const DIRS = [[1, 0], [0, 1], [-1, 0], [0, -1]];
async function cinderUp(b, B, n, far) {          // far: how many blocks farther out the pillar stands
  let why = 'every side is slag';
  for (const [dx, dz] of DIRS) {
    const x = B.x + dx * (5 + (far || 0)), z = B.z + dz * (5 + (far || 0)); if ((await get(b, x, B.foot, z)) !== 0 || (await get(b, x, B.foot - 1, z)) === K.B_SLAG) continue;
    if ((await near(b, x, z)) !== 'ok') { why = 'foot: ' + b.why; continue; }
    B.d = [dx, dz]; await center(b, x, z); if (!(await pillar(b, B.y, FILL))) return 'pillar at ' + (b.st.py / 256 - B.y).toFixed(1);
    for (let k = far || 0; k >= 0; k--) if (!(await ahead(b, -dx, -dz, FILL, true, k > 0 ? -11500 : -9000))) return 'the edge';
    if (n > 0 && !(await onRim(b, B))) return 'over the rim: ' + (await get(b, B.x + dx * 3, B.y, B.z + dz * 3));
    return '';
  }
  return why;
}
const rim = (b, B, r, h, n) => use(b, B.x + 0.5 + B.d[0] * r, B.y + h, B.z + 0.5 + B.d[1] * r, n);          // USE on a place r blocks from the bowl's middle toward one's pillar, h over the bowl's floor
async function hop(b, x, z, y) {          // a step up onto the next block
  for (let k = 0; k < 120; k++) { const [lx, ly, d] = b.walkSticks(x + 0.5, z + 0.5, 110); if (d < 0.2 && b.st.ground && ((b.st.py + 20) >> 8) === y) return true; await b.raw(k % 30 < 8 && b.st.py < y * 256 - 8 ? bit(BTN.A) : 0, lx, ly, 0, 0); }
  return ((b.st.py + 20) >> 8) === y;
}
async function onRim(b, B) {              // a block on the slag of the rim, and up onto it: from there one sees into the bowl
  const x = B.x + B.d[0] * 3, z = B.z + B.d[1] * 3; await b.selectAny(FILL); await rim(b, B, 3.2, 0.02, 2);
  const v = await get(b, x, B.y, z); return v > 0 && v !== K.B_SRUN && hop(b, x, z, B.y + 1);
}
const ANSWERS = {
  [K.LL_CINDER]: {
    async water(b, B) {          // a bucket of water on the rim: all of it sets; the water is taken up again; an emberstone goes into the bowl
      await begin(b, B, [[K.B_LOAM, 40], [K.I_BUCKET, 1], [K.B_STONE, 1]], { bucket: K.B_WATER });
      const e = await cinderUp(b, B, 1); if (e) return e;
      await b.select(K.I_BUCKET); await rim(b, B, -0.1, 0);
      if (!(await until(b, B, (o) => o.cells === 0, 900))) return 'the slag did not set: ' + JSON.stringify(await look(b, B));
      await rim(b, B, -0.1, 0.2); if ((await look(b, B)).bucket !== K.B_WATER) return 'the water stays in the bowl';
      for (let k = 0; k < 30 && !(await lit(b, B)); k++) { await rim(b, B, -0.1, 0); await b.idle(16); }
      return (await lit(b, B)) ? '' : 'the stone: ' + JSON.stringify(await look(b, B));
    },
    async slag(b, B) {           // the bucket is filled at the rim and emptied into the bowl
      await begin(b, B, [[K.B_LOAM, 40], [K.I_BUCKET, 1]], {});
      const e = await cinderUp(b, B, 0); if (e) return e;
      await b.select(K.I_BUCKET); await rim(b, B, 3, -0.3); if ((await look(b, B)).bucket !== K.B_SLAG) return 'no slag in the bucket';
      if (!(await onRim(b, B))) return 'over the rim'; await b.select(K.I_BUCKET);
      for (let k = 0; k < 3 && !(await lit(b, B)); k++) await rim(b, B, -0.1, 0);
      const o = await look(b, B); await b.idle(60); const g = await b.cmd(146, B.mx, B.mz); if (o.lit === 1 && g[4] !== 0) return 'the gift stands in the slag'; b.note = 'the gift waits';
      return o.lit === 1 ? '' : 'not lit: ' + JSON.stringify(o);
    },
    async keg(b, B) {            // a keg into the bowl itself: the slag that runs in lights it; back to the pillar, and over the rim again
      await begin(b, B, [[K.B_LOAM, 40], [K.B_KEG, 1], [K.B_STONE, 1]], {});
      const e = await cinderUp(b, B, 1, 1); if (e) return e;
      await b.select(K.B_KEG); await b.lookAt(B.x + 0.5 - B.d[0] * 0.1, B.y, B.z + 0.5 - B.d[1] * 0.1); await b.raw(bit(BTN.B)); await b.raw(bit(BTN.B) | bit(BTN.L2)); await b.idle(2);
      if ((await get(b, B.x, B.y, B.z)) !== K.B_KEG) return 'no keg in the bowl';
      if (!(await until(b, B, (o) => o.kegs > 0, 400))) return 'nothing lights the keg';
      await center(b, B.x + B.d[0] * 6, B.z + B.d[1] * 6, 0.1); if (!(await until(b, B, (o) => o.kegs === 0, 400))) return 'it hisses for ever';
      await b.idle(20); if (!(await lit(b, B))) { await center(b, B.x + B.d[0] * 4, B.z + B.d[1] * 4, 0.15); if (!(await onRim(b, B))) return 'back over the rim'; await rim(b, B, -0.1, 0); }
      return (await lit(b, B)) ? '' : 'not lit: ' + JSON.stringify(await look(b, B));
    },
  },
  [K.LL_KETTLE]: {
    async wait(b, B) {           // the pot in the hands, under the turn of the stair until the jet has passed, then up
      await begin(b, B, [], { pot: true });
      const r = await stairTo(b, B, 1); if (r) return r;
      if (!(await until(b, B, (o) => o.jl >= 0 && o.jl < 60, 3200))) return 'no jet: ' + JSON.stringify(await look(b, B));
      const u = await stairTo(b, B, 11); if (u) return u;
      await use(b, B.x + 0.5, B.y, B.z + 0.5); return (await lit(b, B)) ? '' : 'not lit: ' + JSON.stringify(await look(b, B));
    },
    async plug(b, B) {           // two blocks out over the pool, and a slate brick on the vent
      await begin(b, B, [[K.B_LOAM, 10], [K.B_SLATEBRICK, 2], [K.B_STONE, 1]], {});
      const x = B.x + K.LL_POOL_DX; if ((await near(b, x, B.z - 3)) !== 'ok') return 'shore: ' + b.why; await center(b, x, B.z - 3);
      for (let k = 0; k < 2; k++) if (!(await ahead(b, 0, 1, FILL))) return 'out over the pool ' + k;
      if (!(await ahead(b, 0, 1, [K.B_SLATEBRICK], false))) return 'the brick'; const o = await look(b, B); if (o.vent !== 0) return 'the vent is open: ' + JSON.stringify(o);
      b.tiles.clear(); const u = await stairTo(b, B, 11); if (u) return u;
      await use(b, B.x + 0.5, B.y, B.z + 0.5); return (await lit(b, B)) ? '' : 'not lit: ' + JSON.stringify(await look(b, B));
    },
    async drain(b, B) {          // a ditch two deep from the lower land to the pool
      await begin(b, B, [[K.B_STONE, 1]], {});
      const X = B.x + K.LL_POOL_DX, ways = [];
      for (const [dx, dz] of [[1, 0], [0, 1], [0, -1]]) { const w = []; let r = 3; for (; r < 16; r++) { const q = [X + dx * r, B.z + dz * r], low = await get(b, q[0], B.foot - 2, q[1]); if (low === 0) break; if ((await get(b, q[0], B.foot - 1, q[1])) > 0) w.push([q[0], B.foot - 1, q[1]]); w.push([q[0], B.foot - 2, q[1]]); } if (r < 16) ways.push({ w, dx, dz, r }); }
      if (!ways.length) return 'no lower land'; ways.sort((p, q) => p.w.length - q.w.length); const { w, dx, dz, r } = ways[0];
      if ((await near(b, X + dx * (r + 1), B.z + dz * (r + 1), 1)) !== 'ok') return 'the slope: ' + b.why;
      for (const c of w.reverse()) if (!(await reachDig(b, c))) return 'dig ' + c;
      if (!(await until(b, B, (o) => o.vent === 0, 1800))) { return 'the pool stands'; } b.tiles.clear();
      const u = await stairTo(b, B, 11); if (u) return u;
      await use(b, B.x + 0.5, B.y, B.z + 0.5); b.note = w.length + ' dug'; return (await lit(b, B)) ? '' : 'not lit: ' + JSON.stringify(await look(b, B));
    },
  },
  [K.LL_SANDS]: {
    async six(b, B) { await begin(b, B, [[K.B_LOAM, 20], [K.B_STONE, 1]], {}); return (await onDune(b, B)) || digOut(b, B, 6); },          // six gaps shut, and then as quick as can be
    async shut(b, B) { await begin(b, B, [[K.B_LOAM, 20], [K.B_STONE, 1]], {}); return (await onDune(b, B)) || digOut(b, B, 12); },         // all twelve
    async keg(b, B) {            // six gaps shut, a keg three deep in the stair, a rushlight on it; away, back, and the stone into the bowl before the sand is
      await begin(b, B, [[K.B_LOAM, 20], [K.B_STONE, 1], [K.B_KEG, 1], [K.B_RUSH, 1]], {}); const e = await onDune(b, B); if (e) return e;
      const g = await shutGaps(b, B, GAPS.filter(([x, z]) => x !== B.d[0] * 3 || z !== B.d[1] * 3).slice(0, 6)); if (g) return g;
      const x = B.x - B.d[0], z = B.z - B.d[1]; await center(b, B.x - B.d[0] * 0.4, B.z - B.d[1] * 0.4, 0.06);
      for (let y = 1; y <= 3; y++) if (!(await hew(b, [x, B.y - y, z], 90))) return 'dig ' + y;
      await b.select(K.B_KEG); await use(b, x + 0.5 + B.d[0] * 0.2, B.y - 2.98, z + 0.5 + B.d[1] * 0.2, 2); if ((await get(b, x, B.y - 3, z)) !== K.B_KEG) return 'the keg';
      await b.select(K.B_RUSH); await b.lookAt(x + 0.5 + B.d[0] * 0.2, B.y - 1.98, z + 0.5 + B.d[1] * 0.2); await b.raw(bit(BTN.B)); await b.raw(bit(BTN.B) | bit(BTN.L2)); await b.idle(2); if ((await look(b, B)).kegs !== 1) { const q = await b.state(); return 'it is not lit: ' + JSON.stringify([q.px / 256 - B.x, q.py / 256 - B.y, q.hit, q.hx - B.x, q.hy - B.y, q.hz - B.z, await b.cmd(610, B.x, B.y, B.z), await have(b, K.B_RUSH)]); }
      await center(b, B.x + B.d[0] * 4, B.z + B.d[1] * 4, 0.2); if (!(await until(b, B, (o) => o.kegs === 0, 400))) return 'it hisses for ever';
      if (!(await hop(b, B.x + B.d[0] * 3, B.z + B.d[1] * 3, B.y))) return 'back'; await rim(b, B, 0, 0); const o = await look(b, B); b.note = 'sand ' + o.sand;
      return o.lit === 1 ? '' : 'not lit: ' + JSON.stringify(o);
    },
    async night(b, B) { await begin(b, B, [[K.B_LOAM, 20], [K.B_STONE, 1]], { hour: 30000 }); return (await onDune(b, B)) || digOut(b, B, 0); },
  },
};
// up the tower's stair: to step n (one stands n + 1 over its foot)
async function stairTo(b, B, n) {
  const q = n & 7, x = B.x + (q < 3 ? 1 : (q === 3 || q === 7 ? 0 : -1)), z = B.z + (q < 3 ? q - 1 : (q === 3 ? 1 : (q === 7 ? -1 : 5 - q)));
  const r = await b.go((a, y, c) => a === x && c === z && y === B.foot + n + 1, x, z, { ty: B.foot + n + 1, max: 4000 });
  return r === 'ok' ? '' : 'stair ' + n + ': ' + r + ' ' + b.why;
}
async function reachDig(b, c) {           // within four blocks of a cell, and dig it
  const d = () => Math.hypot(c[0] + 0.5 - b.st.px / 256, c[1] + 0.5 - b.st.py / 256 - 1.5, c[2] + 0.5 - b.st.pz / 256);
  if (d() > 4.2) await b.go((x, y, z) => Math.hypot(x - c[0], y + 1.5 - c[1], z - c[2]) < 3.6, c[0], c[2], { max: 1500 });
  return hew(b, c, 300);
}
async function hew(b, c, max, sure) {     // the button that digs, held on one block until it is gone; sure: only when it is the one under the crosshair
  const s = await b.state(), dx = c[0] + 0.5 - s.px / 256, dz = c[2] + 0.5 - s.pz / 256, dy = c[1] + 0.6 - s.py / 256 - 1.5; b.holdMask = 0;
  if (!(await b.look(yawOf(dx, dz), Math.max(-15800, Math.round((Math.atan2(dy, Math.hypot(dx, dz)) / (2 * Math.PI)) * 65536)), sure ? bit(BTN.R2) : 0))) return false; const n = b.st.mined;
  if (sure) { const h = await b.state(bit(BTN.R2)); if (h.mined !== n) return true; if (!h.hit || h.hx !== c[0] || h.hy !== c[1] || h.hz !== c[2]) { const h2 = await b.state(bit(BTN.R2)); if (!h2.hit || h2.hx !== c[0] || h2.hy !== c[1] || h2.hz !== c[2]) return h2.mined !== n; } }
  for (let k = 0, m = n; k < max; k++) { await b.raw(bit(BTN.R2)); if (b.st.mined !== m) { if (sure) return true; m = b.st.mined; if ((await get(b, ...c)) === 0) return true; await b.lookAt(c[0] + 0.5, c[1] + 0.6, c[2] + 0.5); } }          // (a block before it may have been the first to go)
  return [0, K.B_RUN].includes(await get(b, ...c));
}
async function onDune(b, B) {             // up the dune, a block where the head of the tower is two high, and into the bowl
  for (const [dx, dz] of DIRS) {
    const x = B.x + dx * 4, z = B.z + dz * 4; if ((await near(b, x, z)) !== 'ok') continue;
    B.d = [dx, dz]; await center(b, x, z); if (!(await pillar(b, B.y - 1, FILL))) return 'the step'; if (!(await hop(b, B.x + dx * 3, B.z + dz * 3, B.y))) return 'the rim';
    await center(b, B.x, B.z, 0.15); return Math.abs(b.st.px / 256 - B.x - 0.5) < 0.4 && Math.abs(b.st.pz / 256 - B.z - 0.5) < 0.4 ? '' : 'the bowl';
  }
  return 'up the dune: ' + b.why;
}
const GAPS = [[3, 0], [0, 3], [-3, 0], [0, -3], [3, 2], [2, 3], [-3, -2], [-2, -3], [3, -2], [-2, 3], [-3, 2], [2, -3]];
async function shutGaps(b, B, list) {
  for (const [x, z] of list) { await b.selectAny(FILL); await use(b, B.x + x + 0.5 - Math.sign(x) * 0.3, B.y + 0.02, B.z + z + 0.5 - Math.sign(z) * 0.3, 2); if ((await get(b, B.x + x, B.y, B.z + z)) <= 0) return 'gap ' + [x, z]; }
  return '';
}
async function digOut(b, B, shut) {
  const g = await shutGaps(b, B, GAPS.slice(0, shut)); if (g) return g;
  // the emberstone goes into the bowl first and waits there: it catches in the moment in which enough is out
  await center(b, B.x - 1, B.z, 0.15); await use(b, B.x + 0.3, B.y, B.z + 0.5, 2); if ((await get(b, B.x, B.y, B.z)) !== K.B_STONE) return 'the stone in the bowl';
  // as somebody who hurries: first round the well on its wall, and from each side whatever one sees of the sand, as little turning as can be; then down into it on the west side, where no steps hang over one,
  // and the rest from there. Never at sand that one does not see
  const TOP = [[-2, 0], [0, 2], [2, 0], [0, -2]], LOW = [[-1, 0], [-1, 1], [-1, 0], [-1, -1]]; let t = 0, top = true, got = 0; await center(b, B.x - 2, B.z, 0.25);
  for (let n = 0; n < (b.digs || 500); n++) {
    if ((await look(b, B)).lit === 1) break;
    const v = await b.cmd(610, B.x, B.y, B.z), ex = b.st.px / 256 - B.x, ey = b.st.py / 256 + 1.5 - B.y, ez = b.st.pz / 256 - B.z, open = [];
    const solid = (x, y, z) => { if (y >= 1) return false; if (y === 0) return x === 0 && z === 0; return Math.abs(x) > 1 || Math.abs(z) > 1 || y < -6 || v[(-1 - y) * 9 + (z + 1) * 3 + x + 1] !== 0; };
    for (let k = 0; k < 54; k++) {
      if (v[k] !== K.B_SAND) continue;
      const c = [k % 3 - 1, -1 - Math.floor(k / 9), Math.floor((k % 9) / 3) - 1], dx = c[0] + 0.5 - ex, dy = c[1] + 0.6 - ey, dz = c[2] + 0.5 - ez, d = Math.hypot(dx, dy, dz); if (d > 4.7) continue;
      let seen = true; for (let q = 0.05; q < d; q += 0.05) { const x = Math.floor(ex + dx * q / d), y = Math.floor(ey + dy * q / d), z = Math.floor(ez + dz * q / d); if (x === c[0] && y === c[1] && z === c[2]) break; if (solid(x, y, z)) { seen = false; break; } }
      if (!seen) continue;
      if (top && c[1] < -4) continue; const turn = Math.abs(((yawOf(dx, dz) - b.st.yaw16 + 98304) & 65535) - 32768) / 8192, own = !top && c[0] === Math.floor(ex) && c[2] === Math.floor(ez) ? 9 : 0; open.push([turn - c[1] * 0.25 + own, [c[0] + B.x, c[1] + B.y, c[2] + B.z]]);
    }
    open.sort((p, q) => p[0] - q[0]);
    if (open.length && (await hew(b, open[0][1], 60, true))) { got++; continue; }
    t++; if (top && t % 4 === 0) { if (got < 6) top = false; got = 0; }
    const g = (top ? TOP : LOW)[t % 4]; await center(b, B.x + g[0], B.z + g[1], 0.3, 40);
    if (b.st.mode !== 2) return 'fell';
  }
  const o = await look(b, B); b.note = o.blown + ' blown in';
  return o.lit === 1 ? '' : 'the sand wins: ' + JSON.stringify(o);
}
// The balance rule of the plan (4.4): over many places no answer costs less than half of the second best, and the cheapest is not always the same one. What a place and a day add to what the bot needed, in
// seconds: water taken along from the last river (six in ten), or the way back to it; the gift that waits until the tower is cooled (two emberstones, eight clinker); kegs in the satchel (the huts of every second
// march hold two) or still to be made; hard stone at hand or still to be made at a workstone; the hours until it is night.
const MORE = {
  [K.LL_CINDER]: { water: (p) => (p.water ? 3 : 60), slag: () => 25, keg: (p) => (p.kegs ? 5 : 60) },
  [K.LL_KETTLE]: { wait: () => 0, plug: (p) => (p.stone ? 0 : 25), drain: () => 0 },
  [K.LL_SANDS]: { six: () => 0, shut: () => 0, keg: (p) => (p.kegs ? 5 : 60), night: (p) => Math.max(0, (p.hour < 27500 ? 27500 - p.hour : 0) / 60) },
};
function balance(rows, more, quiet) {          // more: other prices; quiet: only say whether the rule holds
  const P = more || MORE; let holds = true; if (!quiet) section('the balance');
  for (const kind of [K.LL_CINDER, K.LL_KETTLE, K.LL_SANDS]) {
    const names = Object.keys(P[kind]), sum = {}, won = {}; let n = 0; names.forEach((q) => { sum[q] = 0; won[q] = 0; });
    if (names.some((q) => !(rows[kind + q] || []).length)) continue;
    for (let s = 0; s < 200; s++) {          // two hundred arrivals: the played seconds of one of the seeds, and a place and an hour by a hash
      let h = Math.imul(s + 7, 2654435761) >>> 0; const draw = (n) => { h = (Math.imul(h ^ (h >>> 15), 2246822519) + 101) >>> 0; return (h >>> 9) % n; }, p = { water: draw(10) < 6, kegs: draw(2) === 1, stone: draw(2) === 1, hour: draw(43200) }; let best = '', bc = 1e9;
      for (const q of names) { const l = rows[kind + q], c = l[s % l.length], v = c.s + c.goods + P[kind][q](p); sum[q] += v; if (v < bc) { bc = v; best = q; } }
      won[best]++; n++;
    }
    const avg = names.map((q) => sum[q] / n).sort((a, b) => a - b), top = Math.max(...names.map((q) => won[q])) / n;
    const good = avg[0] >= avg[1] / 2 && top <= 0.7; holds = holds && good; if (!quiet) check(good, 'land ' + kind + ': ' + names.map((q) => q + ' ' + (sum[q] / n).toFixed(0) + ' s, cheapest in ' + Math.round(won[q] * 100 / n) + ' %').join('; ') + ' (best against second ' + (avg[0] / avg[1]).toFixed(2) + ')');
  }
  return holds;
}
async function answers() {
  section('the answers, with buttons');
  const rows = {};
  for (let s = FIRST; s < FIRST + SEEDS; s++) for (const kind of [K.LL_CINDER, K.LL_KETTLE, K.LL_SANDS]) for (const [name, f] of Object.entries(ANSWERS[kind] || {})) {
    if (process.env.SLAG_ANSWER && !process.env.SLAG_ANSWER.split(',').includes(name)) continue;
    const b = await play(CART, 100 + s), B = (await towers(b, kind, 1 + (s & 1)))[s & 1]; let e;
    try { e = await f(b, B); } catch (x) { e = String(x && x.stack); }
    const c = await cost(b, B); (rows[kind + name] = rows[kind + name] || []).push(c);
    check(e === '' && b.maxUnits < 2000000, 'seed ' + s + ' land ' + kind + ' ' + name + ': ' + (e || 'the fire burns') + ' (' + c.s.toFixed(1) + ' s, goods ' + c.goods.toFixed(1) + ' s, warmth ' + c.warm + ', most units ' + b.maxUnits + (b.note ? ', ' + b.note : '') + ')');
  }
  return rows;
}

// ---- random play at the three towers: pours, kegs, blocks, digging, jumps, saves, the title, and a machine that is switched off in the middle ----
async function random(src, quiet) {          // src: another text of the game; quiet: nothing is checked, the first fault is returned
  if (!quiet) section('random play');
  const runs = quiet ? 2 : +(process.env.SLAG_RUNS || (QUICK ? 3 : 20)); let acts = 0, kills = 0, fires = 0, most = 0, deaths = 0;
  for (let s = FIRST; s < FIRST + runs; s++) {
    let x = (s * 7919 + 13) >>> 0; const rnd = (n) => { x = (Math.imul(x, 1664525) + 1013904223) >>> 0; return (x >>> 8) % n; };
    const host = new Host(), rounds = QUICK ? 8 : (s <= +(process.env.SLAG_LONG || 2) ? 60 : 12), kind = [K.LL_CINDER, K.LL_KETTLE, K.LL_SANDS][s % 3]; let b = await play(src, 500 + s, host), B = (await towers(b, kind, 1))[0], bad = '', burnt = false;
    await b.cmd(3, rnd(43200)); await b.cmd(26, s % 3); await ground(b, B.x + START[kind][0], B.z + START[kind][1]);
    const stock = async () => bag(b, [[K.I_BUCKET, 1], [K.B_LOAM, 50], [K.B_KEG, 5], [K.B_SLATEBRICK, 20], [K.B_RUSH, 5], [K.B_STONE, 3], [K.B_CLINKER, 9], [K.B_THATCH, 9]], { bucket: [0, K.B_SLAG, K.B_WATER][rnd(3)], pot: rnd(4) === 0 });
    await stock(); if (rnd(2)) await b.cmd(120, B.x + 2, B.y + 1, B.z, 0, 0);
    for (let n = 0; n < rounds && !bad; n++) {
      try {
        for (let k = 0; k < 8; k++) {
          acts++; const a = rnd(12), id = [K.B_LOAM, K.B_KEG, K.B_SLATEBRICK, K.B_RUSH, K.B_STONE, K.I_BUCKET, K.I_BUCKET, K.B_CLINKER][rnd(8)], at = [B.x + rnd(9) - 4 + 0.5, B.y + rnd(5) - 2, B.z + rnd(9) - 4 + 0.5];
          if (a < 6) { await b.select(id); await b.lookAt(...at); await b.raw(rnd(3) ? bit(BTN.L2) : bit(BTN.B) | bit(BTN.L2)); await b.idle(rnd(30)); }
          else if (a < 8) { await b.lookAt(...at); for (let q = 0; q < 30 + rnd(40); q++) await b.raw(bit(BTN.R2)); }
          else if (a === 8) { for (let q = 0; q < 50; q++) await b.raw(q % 20 === 0 ? bit(BTN.A) : 0, rnd(200) - 100, rnd(200) - 100, 0, 0); }
          else if (a === 9) { await b.cmd(120, B.x + rnd(7) - 3, B.y + 1 + rnd(2), B.z + rnd(7) - 3, 0, 0); await b.idle(20); }
          else if (a === 10) await b.idle(rnd(400));
          else await stock();
          if (b.st.mode === 7) { deaths++; await b.idle(500); await b.press(BTN.A, 30); await b.cmd(21, 600, 0); await b.cmd(120, B.x + 4, B.y + 2, B.z + 4, 0, 0); await b.idle(5); if (b.st.mode !== 2) await b.cmd(5, 2); await stock(); }
        }
        if (n === (s & 3) && !burnt) await b.cmd(609, B.mx, B.mz);          // (the fire catches some time, whatever was done to its tower)
        const o = await look(b, B); if (burnt && o.lit === 0) bad = 'a fire that burned is cold in round ' + n; if (o.lit === 1) burnt = true;
        const w = rnd(4);
        if (w === 0) { await b.cmd(17); await b.idle(40); await b.flush(); }
        if (w <= 1) {                        // switched off: what reached the store is there again, a fire that was in it burns
          if (w === 1) { await b.cmd(17); await b.idle(rnd(6)); } kills++; most = Math.max(most, b.maxUnits); host.bs.kill && host.bs.kill(); b.s.kill(rnd(2) === 1);
          const c = new Bot(M, host, K); await c.boot(src || CART, { ops: OPS, seed: 900 + s + n }); await c.toTitle(); await c.idle(5); await c.press(BTN.A, 30); b = c; await b.cmd(88); await b.cmd(33); if (b.st.mode !== 2) { bad = 'the game does not go on: mode ' + b.st.mode; break; }
          await ground(b, B.x + 4, B.z + 4); const q = await look(b, B); if (w === 0 && burnt && q.lit !== 1) bad = 'a fire that was saved is cold after the switch'; burnt = q.lit === 1; await stock();
        }
      } catch (e) { bad = String(e && e.stack).slice(0, 300); }
    }
    most = Math.max(most, b.maxUnits); if (burnt) fires++; if (quiet) { if (bad) return bad; continue; } console.log('   run ' + s + ', land ' + kind + ', ' + rounds + ' rounds: ' + (bad || 'nothing wrong') + ', the dearest tick ' + b.maxUnits); if (bad || b.maxUnits >= 2000000) check(false, 'seed ' + s + ' (land ' + kind + '): ' + (bad || 'a tick of ' + b.maxUnits + ' units'));
  }
  if (quiet) return '';
  check(acts >= runs * 60 && fires === runs, runs + ' runs at the three towers: ' + acts + ' actions, ' + kills + ' times switched off, ' + deaths + ' deaths, ' + fires + ' fires burn at the end, the dearest tick ' + most + ' units');
}

// ---- the question: nobody lights one of these towers as the land has made it ----
const HOURS = [1500, 11000, 24000, 30000, 38000, 41500];
const offer = async (b, B, what) => {        // one flame is held to the bowl; what came of it
  await bag(b, what === 'stone' ? [[K.B_STONE, 1]] : (what === 'slag' ? [[K.I_BUCKET, 1]] : []), { pot: what === 'pot', bucket: what === 'slag' ? K.B_SLAG : 0 });
  const e = await b.cmd(604, B.mx, B.mz), o = await look(b, B);
  if ((await get(b, B.x, B.y, B.z)) === K.B_STONE) await b.cmd(16, B.x, B.y, B.z, 0);
  return { lit: e[1] === 1, m: e[2], bucket: o.bucket, o };
};
async function question() {
  section('the question');
  const WHY = { [K.LL_CINDER]: K.FM_SLAG, [K.LL_SANDS]: K.FM_SAND, [K.LL_KETTLE]: K.FM_JET };
  for (let s = FIRST; s < FIRST + (QUICK ? 2 : 8); s++) {
    const b = await play(CART, 300 + s);
    for (const kind of [K.LL_CINDER, K.LL_KETTLE, K.LL_SANDS]) for (const B of await towers(b, kind, QUICK ? 1 : 3)) {
      let bad = '', n = 0; await ground(b, B.x + START[kind][0], B.z + START[kind][1]);
      for (const h of HOURS) {
        await b.cmd(3, h); await b.cmd(21, 600, 0);
        for (const w of kind === K.LL_CINDER ? ['pot', 'stone'] : ['pot', 'stone', 'slag']) { const r = await offer(b, B, w); n++; if (r.lit || r.m !== WHY[kind] || (w === 'slag' && r.bucket !== K.B_SLAG)) bad += ' ' + [h, w, r.lit, r.m, r.bucket]; }
      }
      check(!bad, 'seed ' + s + ' land ' + kind + ' at ' + [B.mx, B.mz] + ': the untouched tower takes no flame, ' + n + ' tries at ' + HOURS.length + ' hours' + bad);
    }
  }
  {                                          // two of the older lands the same way: leaves round the bowl (with the pot in the hands the Emberwood lets one press again: that is one of its answers), the wind by day
    const b = await play(CART, 42);
    for (const [kind, why] of [[K.LL_WOOD, K.FM_LEAVES], [K.LL_TEETH, K.FM_WIND]]) for (const B of await towers(b, kind, QUICK ? 1 : 3)) {
      await ground(b, B.x + 9, B.z - 9); let bad = ''; for (const h of HOURS.slice(0, 5)) { await b.cmd(3, h); await b.cmd(21, 600, 0); for (const w of kind === K.LL_WOOD ? ['stone', 'slag'] : ['pot', 'stone', 'slag']) { const r = await offer(b, B, w); if (r.lit || r.m !== why) bad += ' ' + [h, w, r.lit, r.m]; } }
      check(!bad, 'land ' + kind + ' at ' + [B.mx, B.mz] + ': the untouched tower takes no flame either, slag or not' + bad);
    }
  }
  // the jet, second by second: only in the ten seconds after one, and never before one has been seen
  const b = await play(CART, 42), B = (await towers(b, K.LL_KETTLE, 1))[0]; await b.cmd(3, 6000); await ground(b, B.x - 9, B.z - 8); await b.idle(1);
  const open = []; let early = false, wrong = 0;
  for (let t = 0; t < 2 * K.SL_JET; t += 30) { const r = await offer(b, B, 'pot'); await b.idle(26); const o = r.o; if (r.lit) { open.push(o.jl); if (o.jl < 0) early = true; await b.cmd(16, B.x, B.y, B.z, 0); await b.cmd(611, B.mx, B.mz); } if (r.lit !== (o.jl >= 0 && o.jl <= K.SL_TAKE)) wrong++; }
  check(!early && open.length > 20 && open.length < 75 && wrong <= 2, 'the Kettles over ' + (2 * K.SL_JET / 60) + ' seconds: ' + open.length + ' of 160 tries are taken, each in the ten seconds after a jet, none before the first (' + wrong + ' at the edge)');
  // a bucket of slag is a flame for the bowls of other lands, and what they ask stays
  for (const [kind, why, no, yes] of [[K.LL_RIME, K.FM_COLD, () => b.cmd(21, 200, 0), () => b.cmd(21, 600, 0)], [K.LL_FEN, K.FM_WET, () => b.cmd(612, 900), () => b.cmd(612, 0)], [K.LL_TEETH, K.FM_WIND, () => b.cmd(3, 11000), () => b.cmd(3, 41500)]]) {
    const T = (await towers(b, kind, 1))[0]; await ground(b, T.x + 9, T.z - 9); await bag(b, [[K.I_BUCKET, 1]], { bucket: K.B_SLAG });
    await no(); const r = await b.cmd(604, T.mx, T.mz), o = await look(b, T); await yes(); const q = await b.cmd(604, T.mx, T.mz), p = await look(b, T);
    check(r[1] === 0 && r[2] === why && o.bucket === K.B_SLAG && q[1] === 1 && p.bucket === 0, 'land ' + kind + ': a bucket of slag is refused like any flame (' + r[2] + '), and lights the bowl when its question is answered');
  }
  // a Great Cairn asks for its four fires and for nothing else
  for (const kind of [K.LL_CINDER, K.LL_KETTLE, K.LL_SANDS]) {
    const e = await b.cmd(613, kind); if (!e.length) continue; const G = await b.bowl(e[0], e[1]); await ground(b, G.x + 12, G.z - 12); const r = await offer(b, G, 'pot');
    for (const [x, z] of DIRS) await b.cmd(147, G.mx + x, G.mz + z); const q = await offer(b, G, 'pot');
    check(!r.lit && r.m === K.FM_GREAT && q.lit, 'a Great Cairn in land ' + kind + ' asks for its four fires (' + r.m + ') and then takes the flame');
  }
  if (!want('controls')) return;
  for (const [kind, from, to] of [[K.LL_CINDER, 'if (k == LL_CINDER && !sl_hot) {', 'if (k == 99) {'], [K.LL_SANDS, 'if (k == LL_SANDS) { let n: i64 = sl_sand(i)', 'if (k == 99) { let n: i64 = sl_sand(i)'], [K.LL_KETTLE, 'if (sl_jl == 0 || g_time - sl_jl > SL_TAKE) {', 'if (false) {']]) {
    const c = await play(mutate(from, to), 42), T = (await towers(c, kind, 1))[0]; await ground(c, T.x + START[kind][0], T.z + START[kind][1]); control((await offer(c, T, 'pot')).lit, 'land ' + kind + ' asks nothing');
  }
}

// ---- what looks like an answer and is none ----
async function wrong() {
  section('what is no answer');
  const b = await play(CART, 51);
  {                                          // Cinderlands: loam over the slag, and water poured beside the tower's head instead of into it: the slag round the post stays
    const B = (await towers(b, K.LL_CINDER, 1))[0]; await begin(b, B, [[K.B_LOAM, 40], [K.I_BUCKET, 1], [K.B_STONE, 1]], { bucket: K.B_WATER });
    const e = await cinderUp(b, B, 0); await b.select(K.I_BUCKET); await rim(b, B, 3, 0.02); await b.idle(500); const o = await look(b, B);
    check(!e && o.bucket === 0 && o.cells >= 8, 'Cinderlands: water poured on the outer rim sets that, and the slag round the bowl lies behind it as before (' + o.cells + ' left)');
    await box(b, B.x - 1, B.y, B.z - 1, B.x + 1, B.y, B.z + 1, K.B_LOAM); await b.cmd(16, B.x, B.y, B.z, 0); await ground(b, B.x + 5, B.z - 3); const r = await offer(b, B, 'pot');
    check(!r.lit && r.m === K.FM_SLAG, 'nor does loam laid over the slag help: it still chokes the flame (' + [r.o.cells, r.lit, r.m] + ')');
  }
  {                                          // Cinderlands: one keg from inside, under the slag: what the blast leaves comes down the stair
    const B = (await towers(b, K.LL_CINDER, 2))[1]; await begin(b, B, [[K.B_KEG, 1]], {}); const r = await stairTo(b, B, 7); await center(b, B.x, B.z - 1, 0.06); await b.select(K.B_KEG); await use(b, B.x - 0.98, B.foot + 10.7, B.z + 0.6, 1);
    const k = await look(b, B); await b.go((x, y, z) => z <= B.z - 5 && Math.abs(x - B.x) <= 3 && y < B.foot + 3, B.x, B.z - 6, { max: 400 }); const warm = b.st.warm; await b.idle(900); const o = await look(b, B), down = await count(b, B.x - 1, B.foot, B.z - 1, B.x + 1, B.foot + 8, B.z + 1, K.B_SRUN);
    check(!r && k.kegs === 1 && warm >= 590 && o.cells > 0 && down > 3, 'Cinderlands: one keg from inside blows half of it away, and the rest runs down the stair (' + o.cells + ' at the bowl, ' + down + ' on the steps; he got away with warmth ' + warm + ')');
  }
  {                                          // Kettles: a soft stone on the vent, an emberstone left in the bowl, and a hand that is wet
    const B = (await towers(b, K.LL_KETTLE, 1))[0]; await b.cmd(3, 6000); await ground(b, B.x - 9, B.z - 8); await bag(b, [], {});
    const X = B.x + K.LL_POOL_DX; await b.cmd(16, X, B.foot - 2, B.z, K.B_SLATE); await b.cmd(16, X, B.foot - 1, B.z, K.B_LOAM); await b.cmd(16, B.x, B.y, B.z, K.B_STONE); const t = await look(b, B);
    await until(b, B, (o) => o.jl >= 0, 1500); const o = await look(b, B), v = [await get(b, X, B.foot - 2, B.z), await get(b, X, B.foot - 1, B.z), await get(b, B.x, B.y, B.z)], h = [await have(b, K.B_SLATE), await have(b, K.B_LOAM), await have(b, K.B_STONE)].map((q) => q.inv + q.heap);
    check(t.vent === 1 && o.thrown === 3 && !v.some((q) => q === K.B_SLATE || q === K.B_LOAM || q === K.B_STONE) && h.join() === '1,1,1' && o.lit === 0, 'Kettles: slate and loam on the vent and the emberstone in the bowl are thrown off by the jet, each lies there afterwards (' + [h, v, t.vent, o.thrown, o.lit] + '), and nothing burns');
    await bag(b, [], { pot: true }); await b.cmd(120, B.x + 2, B.y, B.z, 0, 0); await until(b, B, (q) => q.jn >= 0 && q.jn < 20, 3000); await b.cmd(120, B.x + 2, B.y, B.z, 0, 0); await until(b, B, (q) => q.jl >= 0 && q.jl < 30, 400);
    const w = await look(b, B), pot = (await b.state()).ps, nothing = await bag(b, [], { pot: true }); void nothing; await b.cmd(612, 700); const z = await b.cmd(604, B.mx, B.mz);
    check(pot === K.FP_EMPTY && w.wet > 600 && z[1] === 0 && z[2] === K.FM_WET, 'who stands on top in the jet has a cold pot and wet hands for longer than the bowl is open (' + [w.wet, pot, z] + ')');
    for (const [id, name] of [[K.B_SLATEBRICK, 'slate brick'], [K.B_CLINKER, 'clinker'], [K.B_BRICKS, 'brick']]) { await b.cmd(16, X, B.foot - 1, B.z, id); const p = await look(b, B); check(p.vent === 0, name + ' on the vent holds the jet'); await b.cmd(16, X, B.foot - 1, B.z, 0); }
    await b.idle(60); await b.cmd(612, 0); await b.cmd(16, B.x, B.y + 2, B.z, K.B_SLATEBRICK); const y = await offer(b, B, 'pot'); check(y.lit, 'and so does a slate brick over the bowl');
  }
  {                                          // Pale Sands: nobody digs it out with every gap open, and sand in a gap is no wall
    const B = (await towers(b, K.LL_SANDS, 1))[0]; await begin(b, B, [[K.B_LOAM, 20], [K.B_STONE, 1]], {}); let e = await onDune(b, B); b.digs = 150; e = e || (await digOut(b, B, 0)); b.digs = 0; const c = await cost(b, B);
    check(/^the sand wins/.test(e), 'Pale Sands: with every gap open the sand comes back faster than somebody who hurries takes it away (' + b.note + ', ' + b.st.mined + ' dug, ' + c.s.toFixed(0) + ' s' + (e ? '' : ', and the fire burns') + ')');
    const C = (await towers(b, K.LL_SANDS, 2))[1]; await begin(b, C, [], {}); await onDune(b, C); await b.cmd(120, C.x, C.y, C.z, 0, 0); await box(b, C.x + 1, C.y - 4, C.z - 1, C.x + 1, C.y - 1, C.z + 1, 0);
    const n0 = (await look(b, C)).blown; await b.idle(900); const n1 = (await look(b, C)).blown;
    await box(b, C.x + 1, C.y - 4, C.z - 1, C.x + 1, C.y - 1, C.z + 1, 0); for (const [x, z] of GAPS) await b.cmd(16, C.x + x, C.y, C.z + z, K.B_SAND); const n2 = (await look(b, C)).blown; await b.idle(900); const n3 = (await look(b, C)).blown;
    await box(b, C.x + 1, C.y - 4, C.z - 1, C.x + 1, C.y - 1, C.z + 1, 0); for (const [x, z] of GAPS) await b.cmd(16, C.x + x, C.y, C.z + z, K.B_BOARDS); const n4 = (await look(b, C)).blown; await b.idle(900); const n5 = (await look(b, C)).blown;
    check(n1 - n0 > 8 && n3 - n2 > 8 && n5 - n4 <= 1, 'the wind blows through open gaps (' + (n1 - n0) + ') and through sand in them (' + (n3 - n2) + '), not through boards (' + (n5 - n4) + ')');
  }
  if (!want('controls')) return;
  {                                          // wet hands that do not matter; a wind that sand in a gap stops
    const w = await play(mutate('        if (g_wet != 0 || g_time < g_wet_until) { return FM_WET; }\n', ''), 51), B = (await towers(w, K.LL_KETTLE, 1))[0]; await w.cmd(3, 6000); await ground(w, B.x - 9, B.z - 8); await until(w, B, (o) => o.jl >= 0 && o.jl < 60, 1500);
    await bag(w, [], { pot: true }); await w.cmd(612, 700); control((await w.cmd(604, B.mx, B.mz))[1] === 1, 'hands that may be wet');
    const h = await play(mutate('sl_wd = SL_WIND - SL_DRAW * o;', 'sl_wd = 6;'), 51), H = (await towers(h, K.LL_SANDS, 1))[0]; await begin(h, H, [[K.B_LOAM, 20], [K.B_STONE, 1]], {}); h.digs = 130; const u = (await onDune(h, H)) || (await digOut(h, H, 6)); control(/^the sand wins/.test(u), 'a wind that blows through six gaps as hard as through twelve (' + h.note + ')');
    const q = await play(mutate('return v == 0 || falls(v); }', 'return v == 0; }'), 51), C = (await towers(q, K.LL_SANDS, 1))[0]; await q.cmd(3, 6000); await ground(q, C.x - 10, C.z - 14); await q.cmd(120, C.x, C.y, C.z, 0, 0); await q.idle(20);
    for (const [x, z] of GAPS) await q.cmd(16, C.x + x, C.y, C.z + z, K.B_SAND); await box(q, C.x + 1, C.y - 4, C.z - 1, C.x + 1, C.y - 1, C.z + 1, 0); const n0 = (await look(q, C)).blown; await q.idle(700); control((await look(q, C)).blown - n0 <= 1, 'a wind that loose sand in the gaps holds');
  }
  const c = await play(mutate('    if (!lk_soft(v) || (v < 64 &&', '    if (v >= 0 || (v < 64 &&'), 51), C = (await towers(c, K.LL_KETTLE, 1))[0];
  await c.cmd(3, 6000); await ground(c, C.x - 9, C.z - 8); await bag(c, [], {}); await c.cmd(16, C.x, C.y, C.z, K.B_STONE); await until(c, C, (o) => o.jl >= 0 && o.jl < 40, 1500); await c.idle(40); control((await look(c, C)).lit === 1, 'a jet that throws nothing: a stone left in the bowl lights it by itself');
}

// ---- what slag and clinker are good for. A flat place high over home ----
const AY = 40;
async function arena(b, R) {
  const h = await b.bowl(0, 0), X = h.x + 40, Z = h.z + 40; await stand(b, X, AY + 2, Z); await box(b, X - R, AY - 4, Z - R, X + R, AY - 1, Z + R, K.B_SLATE);
  await box(b, X - R, AY, Z - R, X + R, AY + 12, Z + R, 0); await b.cmd(120, X, AY, Z, 0, 0); await b.cmd(19); await b.idle(10); await b.cmd(21, 600, 0); return { X, Z };
}
async function uses() {
  section('what it is good for');
  const b = await play(CART, 61);
  {                                          // a kiln with slag beside it
    const { X, Z } = await arena(b, 10); await bag(b, [[K.B_SAND, 4]], {}); await b.cmd(16, X + 2, AY, Z, K.B_KILN);
    const cold = (await b.cmd(35, X + 2, AY, Z), await get(b, X + 2, AY, Z)); await b.cmd(16, X + 3, AY, Z, K.B_SLAG); await b.cmd(35, X + 2, AY, Z); const hot = await get(b, X + 2, AY, Z);
    await b.cmd(16, X - 2, AY, Z, K.B_HEARTH); await b.cmd(35, X - 2, AY, Z); const far = await get(b, X - 2, AY, Z);
    check(cold === K.B_KILN && hot === K.B_KILN_LIT && far === K.B_HEARTH, 'a kiln with slag beside it is lit with empty hands; without, it wants kindling, and so does a hearth four blocks off');
    await box(b, X + 1, AY, Z - 4, X + 8, AY, Z + 4, 0); await b.idle(100);
  }
  {                                          // the moat: one block of ditch round a place, slag in it; what walks at night stands before it
    const ring = async (c, R, id) => { const { X, Z } = await arena(c, 16); for (let k = -R; k <= R; k++) for (const [x, z] of [[k, -R], [k, R], [-R, k], [R, k]]) await c.cmd(16, X + x, AY - 1, Z + z, id); return { X, Z }; };
    const night = async (src, id) => {
      const c = await play(src, 62), { X, Z } = await ring(c, 4, id); await bag(c, [], {}); await c.cmd(3, 30000); await c.idle(300); await c.cmd(120, X, AY, Z, 0, 0);
      for (const [k, x, z] of [[K.K_GNAWL, 9, 0], [K.K_GNAWL, 0, -9], [K.K_RIMER, -9, 3], [K.K_RIMER, 2, 9], [K.K_GNAWL, -8, -8]]) await c.cmd(22, k, X + x, AY, Z + z);
      let near = 99; for (let n = 0; n < 1800; n++) { const e = await c.cmd(85); for (let i = 0; i + 4 < e.length; i += 5) if (e[i]) near = Math.min(near, Math.sqrt(e[i + 4]) / 256); await c.cmd(21, 600, 0); if (c.st.mode !== 2) break; await c.cmd(120, X, AY, Z, 0, 0); }
      return { near, blows: c.st.blows };
    };
    const a = await night(CART, K.B_SLAG); check(a.near > 2.5 && a.blows === 0, 'thirty seconds of a night inside a ring of slag: two Rimers and three Gnawls come no nearer than ' + a.near.toFixed(1) + ' blocks');
    if (want('controls')) { const o = await night(CART, K.B_SLATE); control(o.near < 1.5 && o.blows > 0, 'the same ground without slag (' + o.near.toFixed(1) + ' blocks, ' + o.blows + ' blows)'); const q = await night(mutate('    if (g_world == 3 && sl_shuns(i, dx, dz, d)) { body_vel(b, 0, vy, 0); return 2; }\n', ''), K.B_SLAG); control(q.near < 1.5, 'creatures that do not look where slag lies (' + q.near.toFixed(1) + ' blocks)'); }
  }
  {                                          // kegs: slag goes, clinker stays
    const { X, Z } = await arena(b, 12); await box(b, X + 4, AY, Z - 2, X + 4, AY + 2, Z + 2, K.B_CLINKER); await box(b, X - 6, AY, Z - 2, X - 6, AY + 2, Z + 2, K.B_SLATE); await box(b, X + 1, AY - 1, Z + 5, X + 3, AY - 1, Z + 7, K.B_SLAG); await b.idle(10);
    await b.cmd(614, X + 3, AY, Z); await b.cmd(614, X - 5, AY, Z); await b.cmd(614, X + 2, AY, Z + 6); const c = await count(b, X + 4, AY, Z - 2, X + 4, AY + 2, Z + 2, K.B_CLINKER), w = await count(b, X - 6, AY, Z - 2, X - 6, AY + 2, Z + 2, K.B_SLATE), g = await count(b, X + 1, AY - 1, Z + 5, X + 3, AY - 1, Z + 7, K.B_SLAG), h = await have(b, K.B_SLAG);
    check(c === 15 && w < 9 && g === 0 && h.inv + h.heap === 0, 'a keg leaves a wall of clinker whole (' + c + ' of 15), one of slate not (' + w + '), and blows nine blocks of slag away, of which nothing can be picked up');
  }
  {                                          // what would burn asks first
    const { X, Z } = await arena(b, 10); await b.cmd(16, X + 2, AY, Z + 3, K.B_THATCH); await b.cmd(16, X - 1, AY, Z + 3, K.B_THATCH); await bag(b, [[K.I_BUCKET, 1]], { bucket: K.B_SLAG }); await b.select(K.I_BUCKET);
    await use(b, X + 0.5, AY, Z + 2.5); const o = await look(b, { mx: 0, mz: 0 }); await b.press(BTN.L2, 4); const p = await look(b, { mx: 0, mz: 0 });
    check(o.bucket === K.B_SLAG && o.m === K.FM_BURN && o.mp === 2 && p.bucket === 0, 'slag poured beside two bundles of thatch asks first (' + o.mp + ' things), the second press pours it');
    await box(b, X - 3, AY, Z - 1, X + 3, AY, Z + 6, 0); await bag(b, [[K.I_BUCKET, 1]], { bucket: K.B_SLAG }); await b.select(K.I_BUCKET); await use(b, X + 0.5, AY, Z + 2.5); check((await look(b, { mx: 0, mz: 0 })).bucket === 0, 'on bare ground it is poured at once'); await box(b, X - 5, AY, Z - 3, X + 5, AY, Z + 8, 0);
  }
  {                                          // a way across: a basin twelve wide, one bucket of slag, and nothing else in the satchel
    const { X, Z } = await arena(b, 14); await box(b, X - 9, AY - 3, Z - 6, X + 9, AY - 2, Z + 5, K.B_WATER); await box(b, X - 9, AY - 1, Z - 6, X + 9, AY - 1, Z + 5, 0); await ground(b, X, Z - 8); await bag(b, [[K.I_BUCKET, 1]], { bucket: K.B_SLAG }); const t = b.ticks; let wet = 0, n = 0;
    for (; n < 12 && (b.st.pz >> 8) < Z + 6; n++) {
      const z = b.st.pz >> 8, y = (b.st.py + 20) >> 8; await b.select(K.I_BUCKET); await use(b, X + 0.5, y - 0.02, z + 1.1, 1); if ((await look(b, { mx: 0, mz: 0 })).bucket !== 0) { b.why = 'not poured at ' + (z - Z); break; }
      await center(b, X, z - 2, 0.1); await b.raw(0, 0, 0, 0, 0); for (let q = 0; q < 12; q++) { const [lx, ly] = b.walkSticks(X + 0.5, z - 1.35, 60); await b.raw(0, lx, ly, 0, 0); }          // (slag runs three blocks, also toward whoever has poured it: four blocks back, as near as the bucket needs)
      await b.idle(300); await use(b, X + 0.5, y + 0.3, z + 1.5, 1); if ((await look(b, { mx: 0, mz: 0 })).bucket !== K.B_SLAG) { const q = await b.state(); b.why = 'not taken up at ' + (z - Z) + ' ' + JSON.stringify([q.px / 256 - X, q.py / 256 - AY, q.pz / 256 - Z, q.hit, q.hx - X, q.hy - AY, q.hz - Z]) + (await b.cmd(617, X, AY, z)).join(); break; } await b.idle(260);
      let to = z; while (to < z + 4 && (await get(b, X, y - 1, to + 1)) > 0 && (await get(b, X, y - 1, to + 1)) !== K.B_WATER) to++; if (to <= z) { b.why = 'no way at ' + (z - Z); break; } await center(b, X, to >= Z + 6 ? to : to - 1, 0.15);          // (from one block behind the end of the way: poured at its very edge the slag would fall into the water and set at once)
       if (b.st.wet) wet++;
    }
    check((b.st.pz >> 8) >= Z + 6 && wet === 0, 'over twelve blocks of water on a way of clinker, with one bucket of slag and nothing else: ' + n + ' times poured, ' + ((b.ticks - t) / 60).toFixed(0) + ' s' + ((b.st.pz >> 8) >= Z + 6 ? '' : ' (' + b.why + ')'));
  }
  if (want('controls')) {
    const all = [['let hot: bool = g_world == 3 && sl_beside(x, y, z);', 'let hot: bool = false;'], ['if (!lk_soft(kind) && !is_slag(kind)) { continue; }', 'if (!lk_soft(kind)) { continue; }'], ['    if (!sl_may(t)) { return true; }\n', '']];
    let src = CART; for (const [x, y] of all) src = mutate(x, y, src); const c = await play(src, 61), { X, Z } = await arena(c, 10); await bag(c, [], {});
    await c.cmd(16, X + 3, AY, Z, K.B_SLAG); await c.cmd(16, X + 2, AY, Z, K.B_KILN); await c.cmd(35, X + 2, AY, Z); control((await get(c, X + 2, AY, Z)) === K.B_KILN, 'slag that feeds no kiln');
    await c.cmd(614, X + 4, AY, Z + 1); control((await get(c, X + 3, AY, Z)) === K.B_SLAG, 'a keg that leaves slag where it is');
    await box(c, X - 9, AY, Z - 9, X + 9, AY, Z + 9, 0); await c.cmd(120, X, AY, Z, 0, 0); await c.idle(5); await c.cmd(16, X + 2, AY, Z + 3, K.B_THATCH); await bag(c, [[K.I_BUCKET, 1]], { bucket: K.B_SLAG }); await c.select(K.I_BUCKET); await use(c, X + 0.5, AY, Z + 2.5);
    control((await look(c, { mx: 0, mz: 0 })).bucket === 0, 'slag that is poured beside thatch without asking');
  }
  {                                          // the gift of a tower that was lit with slag waits until the rim is cold
    const gift = async (c) => { const B = (await towers(c, K.LL_CINDER, 1))[0]; await ground(c, B.x + 5, B.z - 3); const r = await offer(c, B, 'slag'); await c.idle(90); const e = await c.cmd(146, B.mx, B.mz); return { B, r, code: e[4], lit: e[0] }; };
    const g = await gift(b), B = g.B, o = await look(b, B); await b.cmd(16, B.x + 1, B.y, B.z, K.B_WATER); await b.cmd(16, B.x - 1, B.y, B.z, K.B_WATER); await b.idle(500); const q = await b.cmd(146, B.mx, B.mz), p = await look(b, B);
    check(g.r.lit && g.lit === 1 && g.code === 0 && o.m === K.FM_GIFT && q[4] !== 0 && p.cells === 0, 'a tower lit with slag has no gift at its foot (' + g.code + ', ' + o.cells + ' slag) until the rim is cooled (' + q[4] + ', ' + p.cells + ')');
    if (want('controls')) control((await gift(await play(mutate(' || ((fi_es[e] & FI_HOT) != 0 && sl_cells(i) > 0)) { return false; }', ') { return false; }'), 61))).code !== 0, 'a gift that does not mind the slag');
    // a fire that an older game lit there, its crate not set yet (a world of wave one has none of these places): the slag stands as ever, and the gift comes as it always did. And what a tower lit with slag waits for is kept in the save
    const older = async (c) => { const h = c.host, T = (await towers(c, K.LL_CINDER, 2))[1]; await ground(c, T.x + 5, T.z - 3); await c.cmd(609, T.mx, T.mz); for (const [dx, dy, dz] of [[1, 0, -3], [-1, 0, -3]]) await c.cmd(16, T.x + dx, T.foot + dy, T.z + dz, 0); await c.cmd(618, T.mx, T.mz, 8); await c.idle(60); void h; const o = await look(c, T), e = await c.cmd(146, T.mx, T.mz); return { cells: o.cells, code: e[4] }; };
    const old = await older(b); check(old.cells >= 8 && old.code !== 0, 'a fire of the Cinderlands that an older game had lit, with no crate yet, gets its gift with the slag still round its bowl (' + old.cells + ' slag, place ' + old.code + ')');
    if (want('controls')) { const q = await older(await play(mutate('(fi_es[e] & FI_HOT) != 0 && sl_cells(i) > 0', 'ft_k[i] == LL_CINDER && ft_g[i] == 0 && sl_cells(i) > 0'), 61)); control(q.cells >= 8 && q.code === 0, 'the rule before this one, which let every such fire wait'); }
    const host = new Host(), w = await play(CART, 63, host), W = await gift(w); const bits = (await w.cmd(618, W.B.mx, W.B.mz, -1))[0]; await w.cmd(17); await w.idle(40); await w.flush();
    const z = new Bot(M, host, K); await z.boot(CART, { ops: OPS, seed: 64 }); await z.toTitle(); await z.idle(5); await z.press(BTN.A, 30); await z.cmd(88); await ground(z, W.B.x + 5, W.B.z - 3); await z.idle(60); const back = (await z.cmd(618, W.B.mx, W.B.mz, -1))[0], y = await z.cmd(146, W.B.mx, W.B.mz);
    check((bits & K.FI_HOT) !== 0 && (back & K.FI_HOT) !== 0 && y[4] === 0, 'a tower lit with slag still waits after the game was closed and begun again (' + bits + ', ' + back + ', ' + y[4] + ')');
  }
  {                                          // the order for black powder: eight ash, then the slag
    const B = (await towers(b, K.LL_CINDER, 1))[0]; await ground(b, B.x + 5, B.z - 3); await bag(b, [[K.I_BUCKET, 1]], {}); await b.cmd(615, 8); const r = await b.cmd(616, K.B_SLAG), p = await b.cmd(615, 3), q = await b.cmd(616, K.B_SLAG); void p;
    check(r[0] === 7 && q[0] === -1 && q[1] === 1, 'an order for black powder: with eight ash the scooped slag makes the load, with three it waits for the rest');
  }
  {                                          // the sentences
    await b.cmd(608, 0, 1); const B = (await towers(b, K.LL_KETTLE, 1))[0]; await ground(b, B.x - 9, B.z - 8); await b.idle(40); const k = (await b.cmd(608, K.H_KETTLE, 0))[0]; await b.cmd(616, K.B_SLAG); const s = (await b.cmd(608, K.H_SCOOP, 0))[0];
    const C = (await towers(b, K.LL_CINDER, 1))[0]; await ground(b, C.x + 5, C.z - 3); await b.idle(520); const c = (await b.cmd(608, K.H_CINDER, 0))[0]; await b.cmd(16, C.x + 5, C.foot + 1, C.z - 3, K.B_SLAG); await b.cmd(16, C.x + 6, C.foot + 1, C.z - 3, K.B_WATER); await b.idle(20); const l = (await b.cmd(608, K.H_CLINK, 0))[0];
    check(k === 1 && s === 1 && c === 1 && l === 1, 'the jet, the first bucket of slag, the Cinderlands and the first clinker each say their sentence (' + [k, s, c, l] + ')');
  }
  check(b.maxUnits < 2000000, 'the dearest tick: ' + b.maxUnits + ' units of 2,000,000');
}
async function main() {
  M = await L.openModule(MODULE);
  if (want('question')) await question();
  if (want('wrong')) await wrong();
  if (want('uses')) await uses();
  if (want('random')) { await random(); if (want('controls')) { const e = await random(mutate('else if (v == B_FIRE) { let e: i64 = fi_add(', 'else if (v == 0 - 5) { let e: i64 = fi_add(', mutate('put32(a, at + 1, 1 + fi_n * 2); put32(a, at + 2, fi_n);', 'put32(a, at + 1, 1 + fi_n * 2); put32(a, at + 2, 0);')), true);          // (the land alone would still know that it burns: both are taken away)
     control(/cold after the switch/.test(e), 'a save that forgets the fires (' + e + ')'); } }
  if (want('answers')) { const rows = await answers(); if (!process.env.SLAG_ANSWER) { balance(rows); control(!balance(rows, Object.assign({}, MORE, { [K.LL_CINDER]: Object.assign({}, MORE[K.LL_CINDER], { slag: () => 0 }) }), true), 'a tower lit with slag that has its gift at once: that answer is always the best'); } }
  console.log('cairnlight_slag_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ')' : 'PASS ' + checks + ' checks') + ' in ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
  process.exit(fails ? 1 : 0);
}
main().catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_slag_test: FAIL (exception)'); process.exit(1); });
