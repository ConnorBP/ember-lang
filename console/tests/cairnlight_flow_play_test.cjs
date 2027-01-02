#!/usr/bin/env node
// cairnlight_flow_play_test.cjs <REPO> <module.js>
// THE LONG LAND, running water and slag as a player meets them: the real game from its title, played with buttons and sticks (the land and the game's functions by themselves are in
// cairnlight_flow_test.cjs). The bucket is filled at a river, poured out and the spring taken up again with X; a hole dug beside the river can be left; a flooded house is dry again when the
// leak is shut and nothing in it is lost; slag over the head is heard before it comes and throws back; a boat drifts; a spill that has ended leaves no byte in the save; and the towers whose
// pool or slag was let out are climbed by a bot and their bowls lit. Controls show that the checks catch what they are for. `--quick`: without the towers.
// ASCII only. Prints "cairnlight_flow_play_test: PASS".
'use strict';
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const RS = require(path.join(__dirname, '..', '..', 'web', 'console', 'region_store.js'));
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const QUICK = process.argv.includes('--quick'), ONLY = process.env.ONLY ? process.env.ONLY.split(',') : null;
const CART = L.cartSource(REPO);
const K = {}; for (const m of CART.matchAll(/\bconst ([A-Z][A-Z0-9_]*): i64 = (-?\d+);/g)) K[m[1]] = +m[2];
const BTN = { A: 4, B: 5, X: 8, L1: 10, R1: 11 }, bit = (b) => 1 << b;
let M, fails = 0, checks = 0;
const t0 = Date.now();
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const want = (n) => !ONLY || ONLY.includes(n);
const mutate = (from, to) => { if (CART.split(from).length !== 2) throw new Error('control: "' + from.slice(0, 60) + '" is not there once'); return CART.replace(from, to); };

// ---- the host and the driver: commands in slot 50, their numbers behind it; the game's own tick follows with the buttons given ----
const later = () => new Promise((r) => setImmediate(r));
class Mem {
  constructor() { this.m = new Map(); }
  async get(k) { await later(); return { ok: true, v: this.m.has(k) ? this.m.get(k) : undefined }; }
  async put(k, v) { await later(); this.m.set(k, v); return 0; }
  async keys(p) { await later(); return [...this.m.keys()].filter((k) => k.startsWith(p)); }
  async del(k) { await later(); this.m.delete(k); return true; }
}
const OPS = `
    if (op == 200) { tracen(fl_bucket); tracen(fl_washed); tracen(g_breath); tracen(g_warm); tracen(fl_gd); tracen(fl_wd); cursor(0 - 400, 0); tracen(lab_name(I_BUCKET)); }
    if (op == 202) { let mut n: i64 = 0; for (let mut x: i64 = load(51); x <= load(54); x += 1) { for (let mut y: i64 = load(52); y <= load(55); y += 1) { for (let mut z: i64 = load(53); z <= load(56); z += 1) { if (vox_get(x, y, z) == load(57)) { n += 1; } } } } tracen(n); }
    if (op == 206) { vox_box(at(load(51), load(52), load(53)), at(load(54), load(55), load(56)), load(57), 0 - 1); }
    if (op == 210) { fire_bowl(load(51), load(52)); tracen(march_kind(load(51), load(52))); tracen(g_fb_x); tracen(g_fb_y); tracen(g_fb_z); tracen(is_great(load(51), load(52)) ? 1 : 0); }
    if (op == 211) { fi_ps = FP_HAND; g_pot = FI_POT_MAX; g_wet = 0; g_wet_until = 0; g_warm = 600; }
    if (op == 212) { fi_sync(); tracen(fi_burns(load(51), load(52)) ? 1 : 0); }
    if (op == 213) { for (let mut y: i64 = load(52); y <= load(54); y += 1) { tracen(vox_get(load(51), y, load(53))); } }
    if (op == 214) { fi_sync(); tracen(fi_try(fi_ti(load(51), load(52)), true, true) ? 1 : 0); }
    if (op == 220) { let bid: i64 = bt_put(load(51), load(52), load(53), 2048); bo_board(bid); tracen(bid); }
    if (op == 221) { tracen(bt_on ? 1 : 0); tracen(bt_px); tracen(bt_pz); }
`;
async function boot(src) {
  const s = new L.Sess(M);
  s.be = new Mem();
  const mark = '    if (op == 13) { g_cl_viol = 0; }\n', t = L.instrument(src || CART, 3);
  if (!t.includes(mark)) throw new Error('the driver has changed');
  s.start(t.replace(mark, mark + OPS), 42, new L.BlobStore());
  M._ec_set_limits(2000000, 10000000, 256);            // what the console gives a cart
  s.drv = new RS.RegionDriver(M, new RS.RegionStore(s.be, 'h:')); s.drv.bind();
  let o = await tk(s), n = 0;
  while (o.mode !== 1 && n++ < 4000) o = await tk(s);
  await cmd(s, 2); await run(s, 20); await press(s, BTN.B, 10);      // play; the pot is set down
  await cmd(s, 88); await cmd(s, 33);                                // no creature comes
  await press(s, BTN.R1, 2); await press(s, BTN.L1, 2);              // (the layout with sticks)
  return s;
}
async function tk(s, mask, st) { const o = s.tick(mask || 0, ...(st || [])); s.drv && s.drv.poll(); await later(); return o; }
async function run(s, n, mask, st) { let o; for (let i = 0; i < n; i++) o = await tk(s, mask, st); return o; }
async function cmd(s, op, ...a) { s.setSlot(50, op); a.forEach((v, i) => s.setSlot(51 + i, v)); return tk(s); }
const ask = async (s, op, ...a) => (await cmd(s, op, ...a)).extra;
async function press(s, b, after) { await tk(s, bit(b)); return run(s, after || 1); }
const get = async (s, x, y, z) => (await ask(s, 14, x, y, z, 0))[0];
const set = (s, x, y, z, id) => cmd(s, 16, x, y, z, id);
const box = (s, x0, y0, z0, x1, y1, z1, id) => cmd(s, 206, x0, y0, z0, x1, y1, z1, id);
const count = async (s, x0, y0, z0, x1, y1, z1, id) => (await ask(s, 202, x0, y0, z0, x1, y1, z1, id))[0];
const game = async (s) => { const e = await ask(s, 200); return { bucket: e[0], washed: e[1], breath: e[2], warm: e[3], slag: e[4], brook: e[5], name: e[6] }; };
const tele = (s, x, y, z, yaw, pitch) => cmd(s, 120, x, y, z, Math.round((yaw / 360) * 65536) & 65535, Math.round((pitch / 360) * 65536));
async function hop(s, x, z) { for (let n = 0; n < 4000; n++) { await cmd(s, 120, x, 58, z, 0, 0); await cmd(s, 19); await cmd(s, 21, 600, 0); if (n > 4 && M._ec_vox_info(9) >= 64) return; } throw new Error('the land never came'); }
const SEA = K.LL_SEA, X = 40, H = SEA + 1;             // a meadow river crosses x 40 south of home: Z the last dry column before it, H the floor one stands on
let Z = 0;
async function bank(s) {
  await hop(s, X, 0); Z = -30;
  while (Z < 80 && await get(s, X, SEA, Z + 1) !== K.B_WATER) Z++;
  if (Z >= 80) throw new Error('no river');
  await meadow(s);
}
async function meadow(s) {                              // a flat of turf at the river, as high as its water; the player on it
  await box(s, X - 13, SEA + 1, Z - 40, X + 13, 50, Z, 0); await box(s, X - 13, 8, Z - 40, X + 13, SEA - 1, Z, K.B_LOAM); await box(s, X - 13, SEA, Z - 40, X + 13, SEA, Z, K.B_TURF);
  await tele(s, X, H, Z - 20, 0, 0); await run(s, 60); await cmd(s, 41); await cmd(s, 21, 600, 0);
}

// ---- the scenes ----
async function bucket(s, quiet) {
  const say = quiet ? () => {} : check;
  await cmd(s, 37, 0, K.I_BUCKET, 1); await cmd(s, 6, 0);
  await tele(s, X, H, Z - 1, 0, -40); await run(s, 10);
  const n0 = (await game(s)).name; await press(s, BTN.X, 5); const a = await game(s);
  if (quiet && a.bucket !== K.B_WATER) return false;
  say(a.bucket === K.B_WATER && a.name > n0, 'X at a river fills the bucket, and the name at the hand says so');
  say(await get(s, X, SEA, Z + 1) === K.B_WATER, 'the river has lost nothing');
  await tele(s, X, H, Z - 14, 180, -40); await run(s, 10); await press(s, BTN.X, 200);
  const spring = await count(s, X - 5, H, Z - 20, X + 5, H, Z - 10, K.B_WATER), wet = await count(s, X - 13, H, Z - 26, X + 13, H, Z, K.B_RUN);
  say((await game(s)).bucket === 0 && spring === 1 && wet > 40, 'X with the full bucket pours it out where one points: one spring, ' + wet + ' cells run');
  let zs = 0; for (let z = Z - 20; z <= Z - 10; z++) if (await get(s, X, H, z) === K.B_WATER) zs = z;
  let taken = 0;
  for (const [d, p] of [[1, -50], [1, -30], [2, -30], [2, -20], [3, -22], [4, -16]]) {      // from four distances, the look at the spring through what runs before it
    if (await get(s, X, H, zs) !== K.B_WATER) { await set(s, X, H, zs, K.B_WATER); await run(s, 120); }
    await cmd(s, 21, 600, 0); await tele(s, X, H, zs - d, 0, p); await press(s, BTN.X, 1);
    if (await get(s, X, H, zs) !== K.B_WATER) taken++;
    if ((await game(s)).bucket) { await tele(s, X + 10, H, Z - 36, 180, -60); await press(s, BTN.X, 1); await box(s, X + 5, H, Z - 40, X + 13, H + 3, Z - 32, 0); }      // (emptied somewhere else)
    if ((await tk(s)).mode !== 2) await cmd(s, 5, 2);
  }
  say(taken >= 5, 'the spring is taken up again by pointing at it (' + taken + ' of 6 looks)');
  await set(s, X, H, zs, 0); await run(s, 500);
  say(await count(s, X - 13, H, Z - 26, X + 13, H, Z, K.B_RUN) === 0, 'and all that ran is dry');
  return true;
}
async function hole(s) {
  for (const deep of [3, 5]) {
    await meadow(s);
    await box(s, X, H - deep, Z - 1, X, SEA, Z - 1, 0); await tele(s, X, H - deep, Z - 1, 0, 0); await run(s, 30);
    await box(s, X, SEA - 1, Z, X, SEA, Z, 0);          // the last blocks to the river: it comes in
    let o, n = 0, low = 600;
    for (; n < 1500; n++) { o = await tk(s, bit(BTN.A), [0, 127, 0, 0]); if (n % 10 === 0) low = Math.min(low, (await game(s)).breath); if (o.py >= SEA * 256 + 250 && o.ground && Math.floor(o.pz / 256) < Z - 1) break; }
    check(n < 1500 && o.mode === 2 && low > 300, 'a hole of ' + deep + ' beside the river, dug through to it: one swims up and walks out (' + n + ' ticks, least breath ' + low + ' of 600)');
  }
}
async function house(s) {
  await meadow(s);
  const x0 = X - 4, x1 = X + 4, z0 = Z - 9, z1 = Z - 1;
  await box(s, x0, 12, z0, x1, 20, z1, K.B_BOARDS); await box(s, x0 + 1, 13, z0 + 1, x1 - 1, 19, z1 - 1, 0);
  const things = [[x0 + 1, z0 + 1, K.B_CRATE], [x1 - 1, z0 + 1, K.B_LAMP], [x1 - 1, z1 - 1, K.B_HEARTH], [x0 + 1, z1 - 2, K.B_BEDROLL]];
  for (const [x, z, id] of things) await set(s, x, 13, z, id);
  const flames = [[x0 + 1, z0 + 4, K.B_HEARTH_LIT, K.B_HEARTH], [x1 - 1, z0 + 4, K.B_RUSH, K.B_RUSH_OUT]]; for (const [x, z, id] of flames) await set(s, x, 13, z, id);
  const boards = await count(s, x0, 12, z0, x1, 20, z1, K.B_BOARDS), wet = () => count(s, x0 + 1, 13, z0 + 1, x1 - 1, 19, z1 - 1, K.B_RUN);
  await set(s, X, SEA, z1, 0); await set(s, X, SEA, Z, 0); await run(s, 900);
  const flood = await wet(); let out = 0; for (const [x, z, , cold] of flames) out += (await get(s, x, 13, z)) === cold;
  check(out === 2, 'the hearth and the rushlight in the flooded room have gone out (' + out + ' of 2)');
  await set(s, X, SEA, z1, K.B_BOARDS);
  let t = 0; for (; t < 40 && await wet() > 0; t++) await run(s, 59);
  let left = 0; for (const [x, z, id] of things) left += (await get(s, x, 13, z)) === id;
  check(flood >= 150 && t < 30, 'a house below the river, a block of its wall dug by mistake: ' + flood + ' cells wet, dry ' + t + ' seconds after the hole is shut');
  check(left === 4 && await count(s, x0, 12, z0, x1, 20, z1, K.B_BOARDS) === boards, 'crate, lamp, hearth, bedroll and every board are where they were');
}
async function slagOver(s) {                            // slag comes down a shaft over the head, eight blocks up: when is it heard, when is it there
  await meadow(s);
  await cmd(s, 21, 600, 0);
  await box(s, X + 1, H, Z - 20, X + 1, H + 9, Z - 20, 0); await set(s, X + 1, H + 9, Z - 20, K.B_SLAG);
  let heard = -1, hurt = -1;
  for (let n = 0; n < 900 && hurt < 0; n += 2) { const g = await game(s); await tk(s); if (heard < 0 && g.slag !== 0) heard = n; if (g.warm <= 545) hurt = n; }
  return { heard, hurt };
}
async function slag(s) {
  const r = await slagOver(s);
  check(r.heard >= 0 && (r.hurt < 0 || r.hurt - r.heard > 180), 'slag that falls beside one from nine blocks up is heard at once and more than three seconds before it burns (heard at tick ' + r.heard + ', burnt at ' + r.hurt + ')');
  await meadow(s); await set(s, X, H, Z - 8, K.B_SLAG); await run(s, 400); await tele(s, X, H, Z - 16, 0, 0); await run(s, 5); await cmd(s, 21, 600, 0);
  let o, far = -1e9, warm = 600, back = 0; const z0 = (await tk(s)).pz;
  for (let n = 0; n < 200 && !back; n++) { o = await tk(s, 0, [0, -127, 0, 0]); far = Math.max(far, o.pz); if (o.warm <= 545) { warm = o.warm; for (let k = 0; k < 40; k++) o = await tk(s); back = far - o.pz; } }
  check(warm >= 500 && back > 256 && back < 6 * 256, 'walking into slag costs an ember and throws back the way one came, a few blocks and no more (' + (back / 256).toFixed(1) + ')');
}
async function boat(s) {
  await meadow(s); await tele(s, X - 6, H, Z - 20, 0, 0);
  await box(s, X - 13, 9, Z - 40, X + 13, SEA, Z - 29, 0); await box(s, X - 1, SEA - 2, Z - 27, X + 1, SEA, Z, 0); await box(s, X - 1, SEA, Z - 28, X + 1, SEA, Z - 28, 0);      // a canal to a weir: two layers stand, the third runs over them
  await run(s, 1500);
  const id = (await ask(s, 220, X, H, Z - 3))[0], a = await ask(s, 221); await run(s, 300); const b = await ask(s, 221);
  check(id > 0 && a[0] === 1 && b[0] === 1 && a[2] - b[2] > 512, 'a boat with its oars in drifts down a canal: ' + ((a[2] - b[2]) / 256).toFixed(1) + ' blocks in five seconds');
}
async function saved(s) {
  await meadow(s);
  const flush = async () => { s.drv.flush(); for (let i = 0; i < 900; i++) { if (s.drv.idle() && !M._ec_reg_busy()) break; await tk(s); } const best = {}; for (const [k, v] of s.be.m) if (/:reg:/.test(k)) { const b = k.replace(/:[ab]$/, ''); if (!best[b] || v.counter > best[b].counter) best[b] = v; } return Object.values(best).reduce((n, v) => n + v.bytes.length, 0); };
  const a = await flush(); await set(s, X, H, Z - 12, K.B_WATER); await run(s, 400); const b = await flush(); await set(s, X, H, Z - 12, 0); await run(s, 600); const c = await flush();
  check(a > 0 && b > a && c === a, 'a spill in the save: ' + a + ' bytes before, ' + b + ' while it runs, ' + c + ' when it has ended');
}

// ---- the towers: a bot walks a way over standing places with the stick and lights the bowl with X ----
const FREE = new Set([0, 5, K.B_RUN, K.B_SRUN]);
async function column(s, x, y0, z, y1) { return ask(s, 213, x, y0, z, y1); }
async function climb(s, B, outside) {
  const [bx, by, bz] = B, free = (v) => FREE.has(v), key = (q) => q.join(); let o = await tk(s);
  for (let n = 0; n < 60; n++) {
    const g = new Map(), y0 = by - 17; for (let x = bx - 4; x <= bx + 4; x++) for (let z = outside ? bz - 20 : bz - 6; z <= bz + 4; z++) if (!outside || Math.abs(x - bx) < 2) g.set(x + ',' + z, await ask(s, 213, x, y0, z, by + 3));
    const at = (x, y, z) => { const c = g.get(x + ',' + z); return c === undefined || y < y0 || y > by + 3 ? -1 : c[y - y0]; };
    const stand = (x, y, z) => (!outside || (x === bx && z <= bz - 3)) && free(at(x, y, z)) && free(at(x, y + 1, z)) && at(x, y - 1, z) > 0 && !free(at(x, y - 1, z)) && at(x, y - 1, z) !== K.B_SLAG;
    const start = [o.px >> 8, (o.py + 40) >> 8, o.pz >> 8], from = new Map([[key(start), null]]), todo = [start]; let best = start, near = 1e9;
    while (todo.length) {
      const q = todo.shift(), [x, y, z] = q, d = Math.hypot(x - bx, y + 1.5 - by, z - bz); if (d < near - 0.01) { near = d; best = q; }
      for (const [dx, dz] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) for (const dy of [1, 0, -1]) { const m = [x + dx, y + dy, z + dz]; if (from.has(key(m)) || !stand(...m) || (dy === 1 && !free(at(x, y + 2, z))) || (dy === -1 && !free(at(m[0], m[1] + 2, m[2])))) continue; from.set(key(m), q); todo.push(m); }
    }
    if (key(best) === key(start)) return near;
    const way = []; for (let q = best; q; q = from.get(key(q))) way.unshift(q);
    const t = way[1], tx = t[0] * 256 + 128, tz = t[2] * 256 + 128;
    for (let k = 0; k < 90; k++) {
      const dx = tx - o.px, dz = tz - o.pz, d = Math.hypot(dx, dz); if (d < 40 && ((o.py + 40) >> 8) === t[1]) break;
      const yaw = (o.yaw16 / 65536) * 2 * Math.PI, m = Math.min(110, 30 + d) / Math.max(d, 1), f = (dx * Math.sin(yaw) + dz * Math.cos(yaw)) * m, r = (dx * Math.cos(yaw) - dz * Math.sin(yaw)) * m;
      o = await tk(s, t[1] > ((o.py + 40) >> 8) && k % 24 < 12 ? bit(BTN.A) : 0, [Math.round(r), Math.round(-f), 0, 0]); if (o.mode !== 2) return 1e9;
    }
  }
  return 1e9;
}
async function light(s, B, mx, mz) {
  for (const [ax, ay, az] of [[0.5, -0.1, 0.5], [0.5, -0.5, 0.1], [0.5, -0.5, 0.9], [0.1, -0.5, 0.5], [0.9, -0.5, 0.5], [0.5, 0, 0.5]]) {
    const o = await tk(s), dx = B[0] + ax - o.px / 256, dy = B[1] + ay - o.py / 256 - 1.5, dz = B[2] + az - o.pz / 256;
    await cmd(s, 9, Math.round((Math.atan2(dx, dz) / Math.PI) * 32768) & 65535, Math.round((Math.atan2(dy, Math.hypot(dx, dz)) / Math.PI) * 32768)); await tk(s); await press(s, BTN.X, 3);
    if ((await ask(s, 212, mx, mz))[0]) return true;
  }
  return false;
}
async function tower(kind, name) {
  const s = await boot(); let m = null;
  for (let r = 1; r < 9 && !m; r++) for (let a = -r; a <= r && !m; a++) for (let b = -r; b <= r && !m; b++) { if (Math.max(Math.abs(a), Math.abs(b)) !== r || (a === 0 && b === -1)) continue; const e = await ask(s, 210, a, b); if (e[0] === kind && !e[4]) m = [a, b, e]; }
  const [mx, mz, e] = m, B = [e[1], e[2], e[3]], [bx, by, bz] = B, foot = by - K.LL_BOWL, cinder = kind === K.LL_CINDER;
  await hop(s, bx, bz); await box(s, bx - 19, foot + 2, bz - 1, bx - 17, foot + 2, bz + 1, K.B_SLATE); await box(s, bx - 19, foot + 3, bz - 1, bx - 17, foot + 6, bz + 1, 0); await tele(s, bx - 18, foot + 3, bz, 0, 0); await cmd(s, 19); await cmd(s, 21, 600, 0); await run(s, 30);
  const still = () => count(s, bx - 12, foot - 4, bz - 12, bx + 12, cinder ? by + 1 : foot + 2, bz + 12, cinder ? K.B_SLAG : K.B_WATER), n0 = await still(); let n1 = n0, t = 0;
  if (cinder) { for (const [dx, dz] of [[4, 0], [0, -4], [-4, 0]]) await set(s, bx + dx, by - 1, bz + dz, K.B_SLATE); await run(s, 2400); }
  else {                                              // a pit beside the pool, lower than its bed, and a ditch to it
    const r = kind === K.LL_KETTLE ? 9 : 13;
    await box(s, bx + r, foot - 8, bz - 9, bx + r + 12, foot + 1, bz + 9, 0); await box(s, bx + (kind === K.LL_KETTLE ? 8 : 9), foot - 4, bz, bx + r, foot, bz, 0);
    for (; t < 60 && n1 > 0; t++) { await cmd(s, 21, 600, 0); await run(s, 199); n1 = await still(); } await run(s, 600);
  }
  if (cinder) check(await count(s, bx - 8, foot - 4, bz - 8, bx + 8, by + 2, bz + 8, K.B_SRUN) > 100, name + ': the slag round the bowl has been let out and runs down the tower');
  else check(n0 > 30 && n1 === 0, name + ': the pool of ' + n0 + ' cells is let out in ' + Math.round(t * 200 / 60) + ' seconds');
  // what a player would build: steps before the door where the water was; for the slag a stair outside and two blocks of a bridge over the ring
  if (cinder) { await box(s, bx, by, bz - 4, bx, by, bz - 3, K.B_LOAM); for (let k = 0; k <= 13; k++) { await set(s, bx, by - k, bz - 5 - k, K.B_LOAM); await box(s, bx, by - k + 1, bz - 5 - k, bx, by - k + 3, bz - 5 - k, 0); } }
  else if (FREE.has(await get(s, bx, foot - 1, bz - 3))) for (let k = 0; k < 3; k++) await box(s, bx, foot - 4, bz - 3 - k, bx, foot - 1 - k, bz - 3 - k, K.B_LOAM);
  if (cinder) await tele(s, bx, by - 12, bz - 18, 0, 0); else await tele(s, bx, foot, bz - 3, 0, 0);
  if (cinder) {          // (the slag round the post chokes a flame since 2027-01-01: a bucket of water into the bowl sets it, and is taken out again)
    await cmd(s, 211); check(!(await ask(s, 214, mx, mz))[0], name + ': the slag that is left round the bowl chokes a flame'); await set(s, bx, by, bz, K.B_WATER); await run(s, 600); await set(s, bx, by, bz, 0); await run(s, 400); await cmd(s, 21, 600, 0);
  }
  await run(s, 5); await cmd(s, 211); const near = await climb(s, B, cinder); await cmd(s, 211);
  const lit = near < 6 && await light(s, B, mx, mz); const o = await run(s, 300);
  check(lit && o.mode === 2, name + ': the bot climbs it and lights the bowl, and stands there well five seconds later (warmth ' + o.warm + ')');
}

async function main() {
  M = await L.openModule(MODULE);
  const s = await boot(); await bank(s);
  if (want('bucket')) { section('the bucket'); await bucket(s); }
  if (want('hole')) { section('a hole at the river'); await hole(s); }
  if (want('house')) { section('a flooded house'); await house(s); }
  if (want('slag')) { section('slag'); await slag(s); }
  if (want('boat')) { section('a boat'); await boat(s); await cmd(s, 5, 2); }
  if (want('save')) { section('the save'); const p = await boot(mutate('global g_ll_cap: i64 = 2;', 'global g_ll_cap: i64 = 1;')); await bank(p); await saved(p); }          // (on the land of rule 1: a pond of rule 2 lies where this scene lays its meadow, and what runs out of the cut pond would be counted, too)
  if (want('towers') && !QUICK) for (const [k, n] of [[K.LL_KETTLE, 'Kettles'], [K.LL_FEN, 'Fens'], [K.LL_CINDER, 'Cinderlands']]) { section('the tower of the ' + n); await tower(k, n); }
  if (want('controls')) {
    section('controls');
    { const c = await boot(mutate('    if (fl_use_bucket()) { return; }\n    if (eat_selected()) { return; }', '    if (eat_selected()) { return; }')); await bank(c); control(!(await bucket(c, true)), 'X does not reach the bucket'); }
    { const c = await boot(mutate('fl_burns(x, y, z); fl_crackle(x, y, z);', 'fl_burns(x, y, z);')); await bank(c); const r = await slagOver(c); control(r.heard < 0 || r.heard > 60, 'slag that comes makes no sound of its own (heard at ' + r.heard + ')'); }
  }
  console.log('cairnlight_flow_play_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ')' : 'PASS ' + checks + ' checks') + ' in ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
  process.exit(fails ? 1 : 0);
}
main().catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_flow_play_test: FAIL (exception)'); process.exit(1); });
