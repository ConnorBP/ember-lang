#!/usr/bin/env node
// cairnlight_first_test.cjs <REPO> <module.js> [--quick]
// THE LONG LAND, the whole way with the real parts: from the title a bot with the console's buttons and sticks (cairnlight_bot.cjs) wakes before the cold tower, carries the ember up to the
// broken stair, sets the pot down, digs earth, mends the stair, lights the first fire, sees four answers, and goes to the second by each of the three open ways (Emberwood, Rime, Fens), with
// the pot and with the hut's emberstone, one of them through a night. Then: dying and waking, leaving and coming back, another run of the program; what a player reads at each step; the
// waking place on many lands; the crate at every kind of tower; damaged save headers; whoever has an island stays there. Each guard has a control. ASCII only. Prints "cairnlight_first_test: PASS".
'use strict';
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const { Bot, Host, BTN, bit } = require('./cairnlight_bot.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const QUICK = process.argv.includes('--quick'), ONLY = process.env.FIRST_ONLY ? process.env.FIRST_ONLY.split(',') : null;
let M, fails = 0, checks = 0; const t0 = Date.now();
const check = (ok, name) => { checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok ' + name); return !!ok; };
const control = (caught, name) => { checks++; if (caught) console.log('ok control ' + name + ': caught'); else { fails++; console.log('FAIL control not caught: ' + name); } };
const section = (n) => console.log('-- ' + n + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
const CART = L.cartSource(REPO);
const K = {}; for (const m of CART.matchAll(/^const ([A-Z][A-Z0-9_]*): i64 = (-?\d+);/gm)) K[m[1]] = +m[2];
for (const m of CART.matchAll(/const (F[CMP]_[A-Z]+|G_[A-Z]+|LL_[A-Z]+): i64 = (-?\d+);/g)) K[m[1]] = +m[2];
const mutate = (src, from, to) => { const n = src.split(from).length - 1; if (n !== 1) throw new Error('control: "' + from.slice(0, 60) + '" occurs ' + n + ' times'); return src.replace(from, to); };
const MIN = (t) => (t / 3600).toFixed(1);

// ---- the first fire: from the title to the burning bowl, with buttons and sticks only ----
async function firstFire(b, R) {
  const say = (n) => { if (process.env.BOT_DEBUG) console.log('  ' + n + ' at tick ' + b.ticks); };
  R.title = await b.toTitle();
  await b.idle(5); await b.press(BTN.A, 5);
  const T = b.ticks; R.t0 = T;
  let s = await b.state();
  const h = await b.bowl(0, 0); R.home = h;
  R.wake = { x: s.bx, y: s.py >> 8, z: s.bz, yaw: s.yaw16, pitch: s.pitch16, ps: s.ps, g: s.g, cs: s.cs, mode: s.mode };
  say('awake ' + JSON.stringify(R.wake) + ' tower ' + JSON.stringify(h));
  // into the tower and up to the gap: the third step (0, +1), its top 4 over the foot
  let r = await b.go((x, y, z) => x === h.x && z === h.z + 1 && y === h.foot + 4, h.x, h.z + 1, { ty: h.foot + 4 });
  if (r !== 'ok') { R.why = 'to the gap: ' + r + ' ' + (b.why || ''); return false; }
  s = await b.idle(12) && await b.state(); R.atGap = b.ticks - T; R.gapState = { cs: s.cs, gap: s.gap, gl: s.gl, ps: s.ps };
  say('at the gap ' + JSON.stringify(R.gapState));
  // digging with both hands full does nothing; USE lets the pot down
  const mined = s.mined; for (let i = 0; i < 40; i++) await b.raw(bit(BTN.R2)); R.minedBusy = b.st.mined - mined;
  await b.press(BTN.L2, 12); s = await b.state(); R.down = { ps: s.ps, ptn: s.ptn, cs: s.cs };
  say('pot down ' + JSON.stringify(R.down));
  // out, and earth: the turf beside the road
  r = await b.go((x, y, z) => z <= h.z - 6 && Math.abs(x - h.x) <= 6 && z >= h.z - 12, h.x, h.z - 7);
  if (r !== 'ok') { R.why = 'out of the tower: ' + r + ' ' + (b.why || ''); return false; }
  if (!(await earth(b, 2))) { R.why = 'no earth ' + (b.why || ''); return false; }
  s = await b.state(); R.dug = { cs: s.cs, blocks: s.blocks, t: b.ticks - T };
  say('earth ' + JSON.stringify(R.dug));
  for (const [dx, dz] of [[0, 0], [-1, 0], [0, 1], [-1, 1], [0, -1]]) b.forget(h.x + dx * 8, h.z + dz * 8);
  r = await b.go((x, y, z) => x === h.x && z === h.z + 1 && y === h.foot + 4, h.x, h.z + 1, { ty: h.foot + 4 });
  if (r !== 'ok') { R.why = 'back to the gap: ' + r + ' ' + (b.why || ''); return false; }
  if (!(await b.selectAny([K.B_LOAM, K.B_SNOW, K.B_MUD]))) { R.why = 'no loam in the bar'; return false; }
  // the two steps: a look at the wall behind each gap, L2
  await b.lookAt(h.x - 1.5, h.foot + 5.2, h.z + 1.5); await b.press(BTN.L2, 12);
  let v = await b.cmd(14, h.x - 1, h.foot + 4, h.z + 1, 0); R.step4 = v[0];
  b.put(h.x - 1, h.foot + 4, h.z + 1, 1);
  r = await b.go((x, y, z) => x === h.x - 1 && z === h.z + 1 && y === h.foot + 5, h.x - 1, h.z + 1, { ty: h.foot + 5 });
  if (r !== 'ok') { R.why = 'onto the first step: ' + r + ' ' + (b.why || ''); return false; }
  await b.lookAt(h.x - 1.5, h.foot + 6.2, h.z + 0.5); await b.press(BTN.L2, 12);
  v = await b.cmd(14, h.x - 1, h.foot + 5, h.z, 0); R.step5 = v[0];
  b.put(h.x - 1, h.foot + 5, h.z, 1);
  s = await b.idle(12) && await b.state(); R.mended = { cs: s.cs, gl: s.gl, t: b.ticks - T };
  say('mended ' + JSON.stringify(R.mended));
  // down to the pot, up with it
  r = await b.go((x, y, z) => Math.abs(x - h.x + 1) + Math.abs(z - h.z) <= 1 && y === h.foot, h.x - 1, h.z - 1, { ty: h.foot });
  if (r !== 'ok') { R.why = 'down to the pot: ' + r + ' ' + (b.why || ''); return false; }
  await b.lookAt(h.x - 0.5, h.foot + 0.5, h.z + 1.5); await b.press(BTN.L2, 12);
  s = await b.state(); R.up = { ps: s.ps, cs: s.cs, pot: s.pot };
  b.forget(h.x, h.z); b.forget(h.x - 2, h.z); b.forget(h.x, h.z + 2); b.forget(h.x - 2, h.z + 2);
  say('pot up ' + JSON.stringify(R.up));
  return true;
}
async function earth(b, n, o) {     // digs n blocks of soft ground round where the bot stands, with R2, and picks them up
  const soft = [K.B_TURF, K.B_LOAM, K.B_MUD, K.B_SNOW, K.B_SAND];
  let got = (await b.state()).blocks; const want = got + n;
  for (let ring = 0; ring < 60 && got < want; ring++) {
    const c = await b.cell(); let done = false;
    for (const [dx, dz] of [[0, -2], [1, -2], [-1, -2], [2, 0], [-2, 0], [2, -1], [-2, -1], [0, 2], [1, 2], [2, 1], [-2, 1]]) {
      const x = c.x + dx, z = c.z + dz; let y = c.y; while (b.at(x, y, z) === 0 && y > c.y - 3) y--; if (b.at(x, y, z) !== 1 || b.at(x, y + 1, z) !== 0 || y > c.y) continue;
      const e = await b.cmd(14, x, y, z, 0); if (!soft.includes(e[0]) || e[0] === K.B_SAND) continue;
      if ([[1, 0], [-1, 0], [0, 1], [0, -1], [0, 0]].some(([a, d]) => b.at(x + a, y + (a || d ? 0 : 1), z + d) === 2)) continue;
      if (await b.dig(x, y, z)) { await b.idle(45); done = true; break; }
    }
    const s = await b.state(); got = s.blocks;
    if (!done) { const c2 = await b.cell(); const r = await b.go((x, y, z) => Math.abs(x - c2.x) + Math.abs(z - c2.z) >= 4, c2.x + (ring % 2 ? 5 : -5), c2.z - 5); if (r !== 'ok') return false; }
  }
  return got >= want;
}
async function toTop(b, h) {
  return b.go((x, y, z) => x === h.x && z === h.z + 1 && y === h.foot + K.LL_BOWL, h.x, h.z + 1, { ty: h.foot + K.LL_BOWL });
}
const inv = async (b, id) => (await b.cmd(14, 0, 0, 0, id))[1];
const block = async (b, x, y, z) => (await b.cmd(14, x, y, z, 0))[0];
// lights the bowl of a tower the bot stands on (its stair's last step), with the pot or with an emberstone in the bar
async function light(b, h, how) {
  if (how === 'stone') { if (!(await b.select(K.B_STONE))) return 'no stone in the bar'; }
  await b.lookAt(h.x + 0.5, h.y + 0.02, h.z + 0.62); await b.press(BTN.L2, 1);
  return (await b.state()).n;
}
// the first fire burns: the four answers, the line, the crate, the pot
async function answers(b, R, fill) {
  const h = R.home; const seen = []; let last = 4; const t0 = b.ticks;
  for (let i = 0; i < 190; i++) { const s = await b.state(); if (s.rv !== last) { seen.push(b.ticks - t0); last = s.rv; } }
  R.answers = seen; let s = await b.state(); R.choose = { g: s.g, n: s.n };
  if (!fill) return;          // (with the stone the pot stays empty: both hands are free)
  // USE on the fire fills the pot
  await b.lookAt(h.x + 0.5, h.y + 0.5, h.z + 0.6); await b.press(BTN.L2, 3); s = await b.state(); R.filled = { ps: s.ps, pot: s.pot };
}
async function openCrate(b, x, y, z) {       // goes beside a crate and opens it with USE
  const r = await b.go((a, c, d) => Math.abs(a - x) + Math.abs(d - z) === 1 && Math.abs(c - y) <= 1, x, z, { ty: y, build: 0, max: 9000 });
  if (r !== 'ok') return r + ' ' + (b.why || '');
  const before = b.st.inv; await b.lookAt(x + 0.5, y + 0.5, z + 0.5); await b.press(BTN.L2, 6);
  if (b.st.mode === 6) await b.press(BTN.B, 6);
  return b.st.inv > before ? 'ok' : 'gave nothing';
}
// the leaves round an Emberwood bowl: cut with R2 from the stair's last free step and from the rim, until the rule counts none
async function cutLeaves(b, h) {
  const list = () => { const l = []; for (let x = h.x - 3; x <= h.x + 3; x++) for (let z = h.z - 3; z <= h.z + 3; z++) for (let y = h.y - 3; y <= h.y + 3; y++) if (b.at(x, y, z) === 3) l.push([x, y, z]); return l; };
  const renew = async () => { for (const [dx, dz] of [[-3, -3], [-3, 3], [3, -3], [3, 3]]) b.forget(h.x + dx, h.z + dz); await b.know(h.x, h.z, 4); };
  await renew(); const first = list().length; let cut = 0;
  const spots = [[0, 1, 12], [2, 1, 12], [2, -2, 12], [-2, -2, 12], [-2, 2, 12], [2, 2, 12], [0, 2, 12], [0, 1, 12]];
  for (let round = 0; round < 40; round++) {
    let any = false; const s = await b.state(); const ex = s.px / 256, ey = (s.py + 384) / 256, ez = s.pz / 256;
    const l = list().map((c) => ({ c, d: Math.hypot(c[0] + 0.5 - ex, c[1] + 0.5 - ey, c[2] + 0.5 - ez) })).filter((c) => c.d < 5.2).sort((p, q) => p.d - q.d);
    for (const { c } of l) {
      if (b.at(...c) !== 3) continue;
      if (!(await b.lookAt(c[0] + 0.5, c[1] + 0.5, c[2] + 0.5))) continue;
      const q = await b.state(); if (!q.hit || b.at(q.hx, q.hy, q.hz) !== 3) continue;
      const m = q.mined; for (let k = 0; k < 30 && b.st.mined === m; k++) await b.raw(bit(BTN.R2));
      if (b.st.mined > m) { b.put(q.hx, q.hy, q.hz, 0); any = true; cut++; }
    }
    if (!list().length) break;
    if (!any || round % 3 === 2) { const [dx, dz, dy] = spots[(Math.floor(round / 2)) % spots.length]; await renew(); await b.go((x, y, z) => x === h.x + dx && z === h.z + dz && y >= h.foot + dy, h.x + dx, h.z + dz, { ty: h.foot + dy, max: 1500, limit: 9000 }); }
  }
  await renew(); return { first, cut, left: list().length };
}
const WAYS = { emberwood: { m: [-1, 0], hut: 0, build: 4, road: [-1, 0, 0], back: true }, rime: { m: [0, -1], hut: 1, build: 9, road: [0, -1, 1], back: true }, fens: { m: [0, 1], hut: 2, build: 30, earth: 20, road: [0, 0, 1], back: false } };
// from the first fire to the second, by one way with one flame
async function way(b, R, name, flame, o) {
  o = o || {}; const W = WAYS[name], h = R.home, T = R.t0; const d = await b.bowl(...W.m); R.dest = d;
  const say = (n) => { if (process.env.BOT_DEBUG) console.log('  ' + n + ' at tick ' + (b.ticks - T)); };
  // home's crate: boards and food
  const c = await b.cmd(146, 0, 0); R.crate = c;
  const o1 = await openCrate(b, c[1], c[2], c[3]); R.crateOpen = o1; R.boards = await inv(b, K.B_BOARDS); R.roast = await inv(b, K.I_ROAST);
  say('crate ' + o1 + ' boards ' + R.boards);
  if (W.earth) {              // the way with the most water: earth for it is dug at home, with both hands free; then the pot is filled
    if (!(await earth(b, W.earth))) { R.why = 'no earth for the way ' + (b.why || ''); return false; }
    say('earth for the way ' + (await b.state()).blocks);
    if (flame === 'pot') { const r0 = await toTop(b, h); if (r0 !== 'ok') { R.why = 'back to the bowl: ' + r0; return false; } await b.lookAt(h.x + 0.5, h.y + 0.5, h.z + 0.6); await b.press(BTN.L2, 3); }
  }
  if (flame === 'stone') {
    const hut = await b.hut(W.hut); R.hut = hut;
    let r = await b.go((x, y, z) => Math.abs(x - hut.x) + Math.abs(z - hut.z) === 1 && y === hut.y, hut.x, hut.z, { build: 2, blocks: [K.B_LOAM, K.B_BOARDS] });
    if (r !== 'ok') { R.why = 'to the hut: ' + r + ' ' + (b.why || ''); return false; }
    await b.lookAt(hut.x + 0.5, hut.y + 0.5, hut.z + 0.5); const f0 = await inv(b, K.B_STONE); await b.press(BTN.L2, 6); R.stone = (await inv(b, K.B_STONE)) - f0; R.hutAt = b.ticks - T;
    say('hut: stones ' + R.stone);
  }
  if (o.time) { await b.cmd(3, o.time); }
  const more = async (bb) => earth(bb, 12);
  let nights = 0; const watch = () => { if (b.st.time % 43200 > 28000 && b.st.time % 43200 < 39600) nights++; return null; };
  const goal = (x, y, z) => x === d.x && z === d.z + 1 && y === d.foot + K.LL_BOWL;
  const near = (x, y, z) => Math.max(Math.abs(x - d.x), Math.abs(z - d.z)) <= 12;
  const pts = await b.road(...W.road); if (W.back) pts.reverse();
  const c0 = await b.cell(); let from = 0, bd = 1e9; pts.forEach((q, i) => { const e = Math.hypot(q.x - c0.x, q.z - c0.z); if (e < bd) { bd = e; from = i; } });      // (from the hut: back to the nearest point of the road)
  let r = await b.alongRoad(pts.slice(Math.max(0, from - 10)), { build: W.build, more, watch });
  if (r === 'ok') r = await b.go(near, d.x, d.z, { build: W.build, more, watch });
  R.walk = b.ticks - T; say('near the tower: ' + r + ' ' + (b.why || '') + ' blocks set ' + (b.built || 0)); R.built = b.built || 0; R.nights = nights;
  if (r !== 'ok') { R.why = 'the way: ' + r + ' ' + (b.why || ''); return false; }
  r = await b.go((x, y, z) => x === d.x && z === d.z - 1 && y === d.foot, d.x, d.z - 2, { ty: d.foot, build: W.build, more });      // over the pool, if there is one, and in at the door
  if (r !== 'ok') { R.why = 'to the door of the second tower: ' + r + ' ' + (b.why || ''); return false; }
  if (name === 'emberwood') {
    await b.go((x, y, z) => y >= d.foot + 9 && Math.abs(x - d.x) <= 1 && Math.abs(z - d.z) <= 1, d.x, d.z, { ty: d.foot + 10, max: 4000 });
    // with the pot in both hands no leaf is cut: it is let down the stairwell first
    if (flame === 'pot') { const s0 = await b.state(); if (s0.ps === 1 && !(await b.setPot())) { R.why = 'the pot is not set down in the second tower'; return false; } }
    R.leaves = await cutLeaves(b, d); say('leaves ' + JSON.stringify(R.leaves));
    if (flame === 'pot' && !(await b.fetchPot())) { R.why = b.why; return false; }
  }
  r = await b.go(goal, d.x, d.z + 1, { ty: d.foot + K.LL_BOWL, build: W.build, more });
  if (r !== 'ok') { R.why = 'up the second tower: ' + r + ' ' + (b.why || ''); return false; }
  R.built = b.built || 0; let s = await b.state(); R.potLeft = s.pot; R.arrive = { ps: s.ps, warm: s.warm, night: s.night, m: s.m, mt: s.mt };
  const n = await light(b, d, flame); s = await b.state(); R.lit2 = b.ticks - T; R.n2 = n; R.msg = s.mt > 0 ? s.m : 0;
  await b.idle(14); s = await b.state(); R.wider = s.g; R.time2 = s.time;
  say('second fire: ' + n + ' message ' + R.msg);
  return n === 2;
}
async function main() {
  M = await L.openModule(MODULE);
  if (process.env.EXPLORE) {
    const [w, f, seed] = process.env.EXPLORE.split(','); const b = new Bot(M, new Host(), K); await b.boot(CART, { seed: seed ? +seed : 42 }); const R = {};
    let ok = await firstFire(b, R); if (ok) { ok = (await toTop(b, R.home)) === 'ok' && (await light(b, R.home, 'pot')) === 1; } if (ok) { R.lit1 = b.ticks - R.t0; await answers(b, R, f === 'pot' && w !== 'fens'); ok = await way(b, R, w, f); }
    console.log(ok, JSON.stringify(R)); console.log('ticks', b.ticks, 'units', b.maxUnits, 'ms', Date.now() - t0); return;
  }
}
main().then(() => process.exit(fails ? 1 : 0)).catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_first_test: FAIL (exception)'); process.exit(1); });
