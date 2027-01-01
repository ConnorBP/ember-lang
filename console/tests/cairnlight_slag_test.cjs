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
const SEEDS = process.argv.indexOf('--seeds') > 0 ? +process.argv[process.argv.indexOf('--seeds') + 1] : (QUICK ? 2 : 6);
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
    if (op == 609) { fi_sync(); fi_catch(fi_ti(load(51), load(52)), false); }
`;
const stand = async (b, x, y, z, yaw, pitch) => { for (let i = 0; i < 3000; i++) { await b.cmd(120, x, y, z, yaw || 0, pitch || 0); await b.cmd(19); await b.cmd(21, 600, 0); if (i > 6 && (await b.cmd(121, x, z))[0] >= 64) return i; } throw new Error('the land never got ready at ' + [x, y, z]); };
const ground = async (b, x, z) => { await stand(b, x, 60, z); const y = (await b.cmd(121, x, z))[2] + 1; for (let i = 0; i < 20; i++) { await b.cmd(120, x, y, z, 0, 0); await b.cmd(19); } await b.idle(5); await b.cmd(21, 600, 0); };
const box = async (b, x0, y0, z0, x1, y1, z1, id) => { b.s.setSlot(56, z1); b.s.setSlot(57, id); await b.cmd(605, x0, y0, z0, x1, y1); };
const count = async (b, x0, y0, z0, x1, y1, z1, id) => { b.s.setSlot(56, z1); b.s.setSlot(57, id); return (await b.cmd(606, x0, y0, z0, x1, y1))[0]; };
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
async function center(b, x, z, tol) { for (let k = 0; k < 90; k++) { const [lx, ly, d] = b.walkSticks(x + 0.5, z + 0.5, 90); if (d < (tol || 0.1)) break; await b.raw(0, lx, ly, 0, 0); } await b.idle(3); }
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
const PRICE = { [K.B_LOAM]: 0.7, [K.B_SLATE]: 1.5, [K.B_SLATEBRICK]: 3, [K.B_KEG]: 25, [K.B_STONE]: 0 };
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
      return (await lit(b, B)) ? '' : 'not lit: ' + JSON.stringify(await look(b, B));
    },
    async keg(b, B) {            // a keg into the bowl itself: the slag that runs in lights it; back to the pillar, and over the rim again
      await begin(b, B, [[K.B_LOAM, 40], [K.B_KEG, 1], [K.B_STONE, 1]], {});
      const e = await cinderUp(b, B, 1, 1); if (e) return e;
      await b.select(K.B_KEG); await b.lookAt(B.x + 0.5 - B.d[0] * 0.1, B.y, B.z + 0.5 - B.d[1] * 0.1); await b.raw(bit(BTN.B)); await b.raw(bit(BTN.B) | bit(BTN.L2)); await b.idle(2);
      if ((await get(b, B.x, B.y, B.z)) !== K.B_KEG) return 'no keg in the bowl';
      if (!(await until(b, B, (o) => o.kegs > 0, 400))) return 'nothing lights the keg'; await trace(b, B, 'lit');
      await center(b, B.x + B.d[0] * 6, B.z + B.d[1] * 6, 0.1); if (!(await until(b, B, (o) => o.kegs === 0, 400))) return 'it hisses for ever';
      await trace(b, B, 'gone off'); await b.idle(20); if (!(await lit(b, B))) { await center(b, B.x + B.d[0] * 4, B.z + B.d[1] * 4, 0.15); await trace(b, B, 'back'); if (!(await onRim(b, B))) return 'back over the rim'; await rim(b, B, -0.1, 0); }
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
      if (!(await until(b, B, (o) => o.vent === 0, 1800))) return 'the pool stands'; b.tiles.clear();
      const u = await stairTo(b, B, 11); if (u) return u;
      await use(b, B.x + 0.5, B.y, B.z + 0.5); b.note = w.length + ' dug'; return (await lit(b, B)) ? '' : 'not lit: ' + JSON.stringify(await look(b, B));
    },
  },
  [K.LL_SANDS]: {
    async dig(b, B) { await begin(b, B, [[K.B_LOAM, 20], [K.B_STONE, 1]], {}); return (await onDune(b, B)) || digOut(b, B, 0); },          // in the wind, without a care for it
    async bronze(b, B) { await begin(b, B, [[K.B_LOAM, 20], [K.B_STONE, 1]], { tools: 2 }); return (await onDune(b, B)) || digOut(b, B, 4); },          // with a bronze spade, four gaps shut
    async half(b, B) { await begin(b, B, [[K.B_LOAM, 20], [K.B_STONE, 1]], {}); return (await onDune(b, B)) || digOut(b, B, 6); },          // six gaps shut, then the spade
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
  for (let k = 0; k < max; k++) { await b.raw(bit(BTN.R2)); if (b.st.mined !== n) return true; }
  return (await get(b, ...c)) === 0;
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
  // topmost sand first, of what one sees from where one stands; when there is none in reach, down into the hole on its west side, where no steps hang over it
  let blind = new Set(), t = 0;
  for (let n = 0; n < (b.digs || 500); n++) {
    if ((await look(b, B)).lit === 1) break;
    const v = await b.cmd(610, B.x, B.y, B.z);
    const ex = b.st.px / 256, ey = b.st.py / 256 + 1.5, ez = b.st.pz / 256, open = [];
    for (let k = 0; k < 54; k++) { if (v[k] !== K.B_SAND || blind.has(k)) continue; const c = [B.x + k % 3 - 1, B.y - 1 - Math.floor(k / 9), B.z + Math.floor((k % 9) / 3) - 1], d = Math.hypot(c[0] + 0.5 - ex, c[1] + 0.6 - ey, c[2] + 0.5 - ez); if (d < 4.7 && (k < 9 || v[k - 9] !== K.B_SAND)) open.push([d - c[1] * 2, c, k]); }
    open.sort((p, q) => p[0] - q[0]);
    if (open.length && (await hew(b, open[0][1], 60, true))) { blind = new Set(); }
    else if (open.length) blind.add(open[0][2]);
    else { const q = [[-1, 0], [-1, 1], [-1, -1]], to = q.filter(([x, z]) => v[(z + 1) * 3 + x + 1] !== K.B_SAND); blind = new Set(); const g = to.length ? to[t++ % to.length] : [-1, 0]; await center(b, B.x + g[0], B.z + g[1], 0.2); }
    if (b.st.mode !== 2) return 'fell';
  }
  const o = await look(b, B); b.note = o.blown + ' blown in';
  return o.lit === 1 ? '' : 'the sand wins: ' + JSON.stringify(o);
}
async function answers() {
  section('the answers, with buttons');
  const rows = {};
  for (let s = FIRST; s < FIRST + SEEDS; s++) for (const kind of [K.LL_CINDER, K.LL_KETTLE, K.LL_SANDS]) for (const [name, f] of Object.entries(ANSWERS[kind] || {})) {
    if (process.env.SLAG_ANSWER && !process.env.SLAG_ANSWER.split(',').includes(name)) continue;
    const b = await play(CART, 100 + s), B = (await towers(b, kind, 1))[0]; let e;
    try { e = await f(b, B); } catch (x) { e = String(x && x.stack); }
    const c = await cost(b, B); (rows[kind + name] = rows[kind + name] || []).push(c);
    check(e === '', 'seed ' + s + ' land ' + kind + ' ' + name + ': ' + (e || 'the fire burns') + ' (' + c.s.toFixed(1) + ' s, goods ' + c.goods.toFixed(1) + ' s, warmth ' + c.warm + ', most units ' + b.maxUnits + (b.note ? ', ' + b.note : '') + ')');
  }
  return rows;
}
async function main() {
  M = await L.openModule(MODULE);
  if (want('answers')) await answers();
  console.log('cairnlight_slag_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ')' : 'PASS ' + checks + ' checks') + ' in ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
  process.exit(fails ? 1 : 0);
}
main().catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_slag_test: FAIL (exception)'); process.exit(1); });
