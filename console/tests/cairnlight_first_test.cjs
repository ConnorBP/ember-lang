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
for (const m of CART.matchAll(/^const (C_[A-Z_]+): i64 = (C_[A-Z_]+);/gm)) K[m[1]] = K[m[2]];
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
  await b.idle(12); s = await b.state(); R.dug = { cs: s.cs, blocks: s.blocks, t: b.ticks - T };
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
      const x = c.x + dx, z = c.z + dz, y = c.y - 1; if (b.at(x, y, z) !== 1 || b.at(x, y + 1, z) !== 0 || b.at(x, y + 2, z) !== 0) continue;          // (one deep: the way out stays open)
      const e = await b.cmd(14, x, y, z, 0); if (!soft.includes(e[0]) || e[0] === K.B_SAND) continue;
      if ([[1, 0], [-1, 0], [0, 1], [0, -1], [0, 0]].some(([a, d]) => b.at(x + a, y + (a || d ? 0 : 1), z + d) === 2)) continue;
      if (await b.dig(x, y, z)) { await b.idle(45); done = true; break; }
    }
    const s = await b.state(); got = s.blocks;
    if (!done) { const c2 = await b.cell(); const far = 4 + (ring >> 2), r = await b.go((x, y, z) => Math.abs(x - c2.x) + Math.abs(z - c2.z) >= far, c2.x + (ring % 2 ? 5 : -5) * (1 + (ring >> 2)), c2.z - 5 - ring); if (r !== 'ok') return false; }          // (farther each time: a tower's stone foot and a road hold no earth)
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
  // the pot with the flame that leapt back stands at the tower's foot while earth is dug, and it stays there when the hut's emberstone is to light the second fire
  if ((W.earth || flame === 'stone') && (await b.state()).ps === 1) {          // (a few steps from the crate: USE beside it opens it)
    const r0 = await b.go((x, y, z) => z <= h.z - 7 && z >= h.z - 11 && Math.abs(x - h.x) <= 6, h.x - 3, h.z - 9);
    if (r0 !== 'ok' || !(await b.setPot())) { R.why = 'the pot is not set down at home (' + r0 + ')'; return false; }
  }
  if (W.earth) {              // the way with the most water: earth for it is dug at home, with both hands free
    if (!(await earth(b, W.earth))) { R.why = 'no earth for the way ' + (b.why || ''); return false; }
    say('earth for the way ' + (await b.state()).blocks);
    if (flame === 'pot' && !(await b.fetchPot())) { R.why = b.why; return false; }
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
// ---- the whole way, six times: three lands, the pot and the stone; one of them through a night ----
const table = [];
async function wholeWay(b, name, flame, o) {
  const what = (o && o.tag ? o.tag + ' ' : '') + name + '/' + flame; const R = {}; b.maxUnits = 0;
  await b.boot(CART, { seed: 42 });
  if (!check(await firstFire(b, R), what + ': from the title up to the mended stair with buttons and sticks (' + (R.why || 'pot in the hands again at ' + R.mended.t + ' ticks') + ')')) return R;
  check(R.wake.mode === 2 && R.wake.ps === 1 && R.wake.g === K.G_CARRY && R.wake.cs === K.FC_GO, what + ': awake with the pot in the hands, the line speaks of the tower, not of a stair nobody has seen');
  check(R.gapState.cs === K.FC_GAP && R.gapState.gl === 2, what + ': before the gap the line says that two steps are gone');
  check(R.minedBusy === 0, what + ': with the pot in both hands nothing is dug');
  check(R.down.ps === 2 && R.down.ptn === 1 && R.down.cs === K.FC_DIG, what + ': USE lets the pot down, the line asks for earth');
  check(R.dug.cs === K.FC_SET && R.step4 > 0 && R.step5 > 0 && R.mended.gl === 0 && R.mended.cs === K.FC_TAKE, what + ': two blocks of earth mend the stair (' + [R.step4, R.step5] + '), the line leads back to the pot (' + [R.dug.cs, R.mended.gl, R.mended.cs] + ')');
  check(R.up.ps === 1 && R.up.cs === K.FC_UP, what + ': the pot is taken up');
  const up = await toTop(b, R.home); await b.idle(12); const s = await b.state();
  check(up === 'ok' && s.cs === K.FC_TOP, what + ': at the top the line speaks of the bowl (' + up + ')');
  const n = await light(b, R.home, 'pot'); R.lit1 = b.ticks - R.t0;
  check(n === 1, what + ': the first fire burns at ' + MIN(R.lit1) + ' minutes');
  const leapt = await b.state(); check(leapt.ps === 1 && leapt.pot === K.FI_POT_MAX, what + ': the first bowl gives a flame back into the pot');
  const fill = flame === 'pot' && name !== 'fens';
  await answers(b, R, fill);
  check(R.answers.length === 4 && R.answers.every((v, i) => Math.abs(v - R.answers[0] - 40 * i) <= 1) && R.choose.g === K.G_CHOOSE, what + ': four answers, 40 ticks apart (' + R.answers + '), then CHOOSE ONE');
  if (fill) check(R.filled.ps === 1 && R.filled.pot > 8980, what + ': USE on the fire fills the pot');
  const ok = await way(b, R, name, flame, o);
  check(R.crateOpen === 'ok' && R.boards >= 10 && R.roast === 3, what + ': the crate at the tower\'s foot gives boards and food for the way (' + R.crateOpen + ')');
  if (flame === 'stone') check(R.stone === 1, what + ': the hut on the way holds one emberstone (' + (R.why || R.stone) + ')');
  check(ok && R.wider === K.G_WIDER, what + ': the second fire burns ' + (R.lit2 ? 'at ' + MIN(R.lit2) + ' minutes, the line is TWO FIRES' : 'NOT: ' + R.why + ' message ' + R.msg));
  if (o && o.time) check(R.nights > 600, what + ': the way led through ' + R.nights + ' ticks of the night');
  check(b.st.viol === 0, what + ': never inside a block, on the whole way');
  check(b.maxUnits < 2000000, what + ': the dearest tick of the way costs ' + b.maxUnits + ' units (the console allows 2,000,000)');
  check(b.s.other.length === 0, what + ': no line in the log (' + b.s.other.slice(0, 2).join(' / ') + ')');
  table.push([what, MIN(R.t0 ? R.atGap : 0), MIN(R.mended.t), MIN(R.lit1), MIN(R.lit2 || 0), Math.round(Math.hypot(R.dest.x - R.home.x, R.dest.z - R.home.z)), R.built, b.mends || 0, flame === 'pot' ? R.potLeft : '-', R.nights]);
  return R;
}
async function waysSection() {
  section('the whole way, by three lands, with the pot and with the stone');
  const list = QUICK ? [['rime', 'pot'], ['fens', 'stone', { time: 27000 }]] : [['emberwood', 'pot'], ['emberwood', 'stone'], ['rime', 'pot'], ['rime', 'stone'], ['fens', 'pot'], ['fens', 'stone', { time: 27000 }]];
  for (const [n, f, o] of list.filter((l) => !process.env.WAY || process.env.WAY === l[0] + '/' + l[1])) {
    const b = new Bot(M, new Host(), K); const R = await wholeWay(b, n, f, o);
    if (n === 'rime' && f === 'pot' && R.n2 === 2) await afterwards(b, R);
  }
  console.log('   way              gap   mended  first   second fire (minutes)  blocks  set  pot down  ember left  ticks of night');
  for (const r of table) console.log('   ' + r[0].padEnd(16) + ' ' + r[1].padEnd(5) + ' ' + r[2].padEnd(7) + ' ' + r[3].padEnd(7) + ' ' + String(r[4]).padEnd(22) + ' ' + String(r[5]).padEnd(7) + ' ' + String(r[6]).padEnd(4) + ' ' + String(r[7]).padEnd(9) + ' ' + String(r[8]).padEnd(11) + ' ' + r[9]);
}

// ---- after the second fire: dying and waking, a hearth, leaving and coming back, another run of the program ----
const wokeAt = async (b, h) => { const s = await b.state(); const d = Math.hypot(s.bx - h.x, s.bz - h.z), e = await b.cmd(155, h.mx, h.mz); const yaw = b.yawTo(h.x - s.bx, h.z - s.bz); let q = (s.yaw16 - yaw) & 65535; if (q > 32768) q -= 65536; return { d, seen: e[0], under: e[1], free: e[2] === 0 && e[3] === 0, facing: Math.abs(q) < 1500, mode: s.mode, wet: s.wet, where: [s.bx, s.py >> 8, s.bz] }; };
async function die(b) { await b.cmd(27, 1); await b.idle(100); await b.press(BTN.A, 2); let n = 0; while (b.st.mode === 7 && n < 1500) { await b.idle(1); n++; } await b.idle(20); return n; }
async function afterwards(b, R) {
  section('after the second fire: dying, a hearth, leaving, coming back');
  const h = R.home, d = R.dest; let s = await b.state();
  // far from any fire: the land where one wakes has to be made first
  for (let i = 0; i < 3; i++) await b.cmd(120, d.x + 3000, 50, d.z - 3000, 0, 0);
  const boards = await inv(b, K.B_BOARDS);
  let n = await die(b); let w = await wokeAt(b, d);
  check(w.mode === 2 && w.d < 34 && w.seen >= 6 && w.free && w.under > 0 && w.under !== K.B_WATER && w.facing && w.wet === 0, 'dead 4,000 blocks away: awake before the tower that was lit last, dry, looking at it (' + JSON.stringify(w) + ', ' + n + ' ticks)');
  check((await inv(b, K.B_BOARDS)) === 0 && (await b.state()).bundles === 1 && boards >= 0, 'what one carried lies in a bundle where one fell');
  // a hearth that is lit after the last fire is where one wakes; a fire lit after the hearth is it again
  const c = await b.cell(); let hx = 0, hz = 0; const hy = c.y; const top = async (x, z) => { const e = await b.cmd(121, x, z); return e[2]; };
  for (const [dx, dz] of [[2, 0], [-2, 0], [0, 2], [0, -2], [2, 2], [-2, 2], [2, -2], [-2, -2]]) if ((await top(c.x + dx, c.z + dz)) <= hy - 1 && (await top(c.x + dx / 2, c.z + dz / 2)) <= hy - 1) { hx = c.x + dx; hz = c.z + dz; break; }      // (a free cell two steps away with nothing between; the hearth is set by the driver, so it may stand over a dip)
  await b.cmd(16, hx, hy, hz, K.B_HEARTH); await b.cmd(4, 0, K.I_KINDLING, 3); await b.cmd(4, 1, K.B_BOARDS, 3); await b.idle(3);
  await b.lookAt(hx + 0.5, hy + 0.5, hz + 0.5); await b.press(BTN.L2, 5); let e = await b.cmd(156);
  check(e[0] === 1 && e[1] === hx && e[3] === hz && e[4] === 1, 'a hearth is lit after the second fire (' + e + ')');
  for (let i = 0; i < 3; i++) await b.cmd(120, d.x + 500, 50, d.z, 0, 0);
  await die(b); s = await b.state();
  check(Math.abs(s.bx - hx) <= 3 && Math.abs(s.bz - hz) <= 3 && s.mode === 2, 'dead again: awake by the hearth, because it is newer than the last fire (' + [s.bx - hx, s.bz - hz] + ')');
  await b.cmd(152, 0, 1); await b.idle(3); e = await b.cmd(156); await die(b); const f = await b.bowl(0, 1); w = await wokeAt(b, f);
  check(e[4] === 0 && w.d < 34 && w.facing && w.mode === 2, 'a third fire is newer than the hearth: awake before its tower (' + JSON.stringify(w) + ')');
  // the pot stands set down when one leaves; the title; an island; back; then another run of the program
  await b.cmd(120, h.x, h.foot + K.LL_BOWL, h.z + 1, 0, 0); for (let i = 0; i < 200 && (await b.state()).ready < 64; i++) await b.cmd(120, h.x, h.foot + K.LL_BOWL, h.z + 1, 0, 0);
  await b.idle(10); await b.lookAt(h.x + 0.5, h.y + 0.5, h.z + 0.6); await b.press(BTN.L2, 4); s = await b.state();
  check(s.ps === 1 && s.pot > 8900, 'at home the pot is filled again (' + [s.ps, s.pot] + ')');
  b.tiles.clear(); const r = await b.go((x, y, z) => z <= h.z - 5 && Math.abs(x - h.x) <= 4, h.x, h.z - 6, { max: 4000 });
  check(r === 'ok' && (await b.setPot()), 'and set down before the door (' + r + ')'); const pot = b.pot;
  await b.cmd(3, 5000);
  const leave = async (noFlush) => { await b.press(BTN.START, 3); await b.press(BTN.B, 3); if (!noFlush) await b.flush(); };
  await b.cmd(16, h.x + 5, h.foot + 1, h.z - 7, K.B_BRICKS);          // built a moment before one leaves: nothing has been written of it yet
  s = await b.state(); const was = { n: s.n, bx: s.bx, bz: s.bz, py: s.py };
  await leave(true); check(b.st.mode === 1, 'START and B: the title');
  await b.press(BTN.RIGHT, 3); let k = 0; while (b.st.mode === 1 && k++ < 600) await b.idle(1); check(k <= 260, 'the title goes to the next world within four seconds (' + k + ' ticks), the console writes what it still owes');
  k = 0; while (b.st.mode !== 1 && k++ < 4000) await b.idle(1);
  await b.press(BTN.A, 100); s = await b.state(); check(s.world === 0 && s.mode === 2, 'an island is played in between');
  await leave(); await b.press(BTN.LEFT, 3); await b.idle(5); k = 0; while (b.st.mode !== 1 && k++ < 4000) await b.idle(1);
  await b.press(BTN.A, 40); s = await b.state();
  check(s.world === 3 && s.n === 3 && s.ps === 2 && s.bx === was.bx && s.bz === was.bz, 'back in the Long Land: three fires burn, the pot stands, one is where one was (' + [s.world, s.n, s.ps, s.bx - was.bx, s.bz - was.bz] + ')');
  check((await block(b, pot.x, pot.y, pot.z)) === K.B_POT && (await block(b, h.x + 5, h.foot + 1, h.z - 7)) === K.B_BRICKS, 'the pot stands before the door, and the bricks that were set a moment before leaving');
  await b.cmd(4, 2, K.B_BOARDS, 7); await b.idle(5); s = await b.state(); const bag = s.inv;      // something to lose
  await leave(); for (let i = 0; i < 24; i++) b.host.saves.set(i, b.M.HEAP32[(b.M._ec_saves() >> 2) + i]);
  // the settings opened on the title, and the window is closed: no run has begun there, so nothing may go over the save (an empty satchel and no fires did, once)
  await b.boot(CART); await b.toTitle(); await b.press(BTN.SELECT, 3); await b.idle(5); s = await b.state(); check(s.mode === 5, 'SELECT on the title opens the settings (' + s.mode + ')');
  b.M._ec_set_leaving(1); await b.idle(30); b.M._ec_set_leaving(0); await b.flush();
  await b.boot(CART); await b.toTitle(); await b.press(BTN.A, 40); s = await b.state();
  check(s.world === 3 && s.n === 3 && s.ps === 2 && s.bx === was.bx && s.bz === was.bz && (await block(b, pot.x, pot.y, pot.z)) === K.B_POT, 'another run of the program: the same fires, the same place, the pot where it was set down (' + [s.world, s.n, s.ps] + ')');
  check(bag > 0 && s.inv === bag, 'and the satchel is as full as it was, although the window was closed in the settings of the title (' + s.inv + ' of ' + bag + ' things)');
  await b.idle(60); b.pot = pot; b.tiles.clear(); const back = await b.fetchPot(); s = await b.state();
  check(back && s.ps === 1 && s.pot > 5000, 'and it is taken up with its ember (' + (back ? s.pot : b.why) + ')');
  check((await block(b, h.x - 1, h.foot + 4, h.z + 1)) > 0 && (await block(b, h.x - 1, h.foot + 5, h.z)) > 0 && (await block(b, h.x, h.y, h.z)) === K.B_FIRE, 'the mended stair and the fire of home are as they were');
}

// ---- where one wakes: on many lands the tower stands whole in the first picture ----
async function wakesSection() {
  section('the first picture');
  const wakes = async (src, seeds) => {
    const bad = []; let ds = [];
    for (const seed of seeds) {
      const b = new Bot(M, new Host(), K); await b.boot(src, { seed }); await b.toTitle(); await b.press(BTN.A, 2);
      const h = await b.bowl(0, 0), w = await wokeAt(b, Object.assign({ mx: 0, mz: 0 }, h)), s = b.st;
      // the rows of the tower's top and foot in the picture: 114 pixels to a unit of tangent, the middle at row 72
      const ey = (s.py + 384) / 256, dist = Math.hypot(h.x + 0.5 - s.px / 256, h.z + 0.5 - s.pz / 256) - 2.5, p = (s.pitch16 / 65536) * 2 * Math.PI;
      const row = (y) => 72 - 114 * Math.tan(Math.atan2(y - ey, dist) - p); const topRow = row(h.y + 0.5), foot = row(h.foot + 1);
      const ok = w.mode === 2 && w.free && w.under > 0 && w.under !== K.B_WATER && w.facing && w.seen >= 6 && topRow > 22 && topRow < 60 && foot < 112 && w.d >= 11 && w.d <= 34;
      ds.push(Math.round(w.d)); if (!ok) bad.push('seed ' + seed + ' ' + JSON.stringify(w) + ' rows ' + topRow.toFixed(0) + ' to ' + foot.toFixed(0));
    }
    return { bad, ds };
  };
  const seeds = Array.from({ length: QUICK ? 6 : 24 }, (_, i) => 1 + i * 37);
  const r = await wakes(CART, seeds);
  for (const l of r.bad.slice(0, 6)) console.log('  ' + l);
  check(r.bad.length === 0, 'on ' + seeds.length + ' lands one wakes on dry firm ground, looking at the tower, its top and its foot in the picture (' + r.ds + ' blocks away)');
  const c = await wakes(mutate(CART, 'fn ll_begin() { ll_wake_before(0, 0);', 'fn ll_begin() {'), seeds.slice(0, 2));
  control(c.bad.length > 0, 'one wakes at the tower\'s back as before');
}

// ---- the crate at the foot of every kind of tower, where sand, a wall or a crate of one's own fills its place ----
async function cratesSection() {
  section('the crate at a tower\'s foot');
  const findMarch = async (b, kind) => { for (let r = 1; r < 10; r++) for (let mx = -r; mx <= r; mx++) for (let mz = -r; mz <= r; mz++) { if (Math.max(Math.abs(mx), Math.abs(mz)) !== r) continue; const h = await b.bowl(mx, mz); if (h.kind === kind && !h.great) return h; } return null; };
  const goTo = async (b, h) => { for (let i = 0; i < 400; i++) { await b.cmd(120, h.x, h.foot + 13, h.z + 2, 0, 0); if (i > 5 && b.M._ec_vox_info(9) >= 64) break; } };
  const oneLand = async (b, kind, prep) => {
    const h = await findMarch(b, kind); await goTo(b, h); if (prep) await prep(h);
    await b.cmd(152, h.mx, h.mz); await b.idle(60); const c = await b.cmd(146, h.mx, h.mz); const there = c[4] > 0 && (await block(b, c[1], c[2], c[3])) === K.B_CRATE;
    let given = 0, twice = 0;
    if (there) {
      const i0 = b.st.inv, a = await b.cmd(35, c[1], c[2], c[3]); void a; await b.idle(3); given = b.st.inv - i0 + b.st.flying; const i1 = b.st.inv + b.st.flying; await b.cmd(35, c[1], c[2], c[3]); await b.idle(3); if (b.st.mode === 6) await b.press(BTN.B, 6); twice = b.st.inv + b.st.flying - i1;
    }
    return { there, given, twice, code: c[4], at: [c[1] - h.x, c[2] - h.foot, c[3] - h.z], h };
  };
  const all = async (src) => {
    const b = new Bot(M, new Host(), K); await b.boot(src); await b.toTitle(); await b.press(BTN.A, 5); await b.cmd(88); await b.cmd(33); await b.cmd(152, 0, 0); await b.idle(10); const out = [];
    for (let kind = 0; kind < 8; kind++) out.push(await oneLand(b, kind));
    return { b, out };
  };
  const NAMES = ['Meadows', 'Emberwood', 'Fens', 'Teeth', 'Rime', 'Sands', 'Kettles', 'Cinderlands'];
  const { b, out } = await all(CART);
  check(out.every((r) => r.there && r.given > 0 && r.twice === 0), 'in all eight lands the crate stands when the fire burns and gives its goods once: ' + out.map((r, i) => NAMES[i] + ' ' + (r.there ? r.given + ' at ' + r.at : 'NONE') + (r.twice ? ' TWICE' : '')).join(', '));
  // the place taken by a wall of the player's own, and by a crate of his own: both stay, the crate goes to the next place
  const b2 = new Bot(M, new Host(), K); await b2.boot(CART); await b2.toTitle(); await b2.press(BTN.A, 5); await b2.cmd(88); await b2.cmd(33); await b2.setPot();
  let r = await oneLand(b2, K.LL_FEN, async (h) => { for (let y = 0; y < 14; y++) await b2.cmd(16, h.x + 1, h.foot + y, h.z - 3, K.B_BRICKS); await b2.cmd(16, h.x - 1, h.foot, h.z - 3, K.B_CRATE); await b2.cmd(29, h.x - 1, h.foot, h.z - 3, K.B_CRATE); });
  check(r.there && r.given > 0 && (await block(b2, r.h.x + 1, r.h.foot, r.h.z - 3)) === K.B_BRICKS && (await block(b2, r.h.x - 1, r.h.foot, r.h.z - 3)) === K.B_CRATE, 'a wall and a crate of one\'s own stay where they are, the gift stands at ' + r.at);
  // dug up before it was opened: the gift is not lost
  const h3 = await findMarch(b2, K.LL_RIME); await goTo(b2, h3); await b2.cmd(152, h3.mx, h3.mz); await b2.idle(5); const c3 = await b2.cmd(146, h3.mx, h3.mz); const i0 = b2.st.inv;
  await b2.cmd(120, c3[1], c3[2], c3[3] - 2, 0, 0); for (let i = 0; i < 120 && (await b2.state()).ground === 0; i++); await b2.dig(c3[1], c3[2], c3[3], 400); await b2.idle(60);
  check(b2.st.inv - i0 >= 5, 'a crate that is dug before it was opened gives its goods all the same (' + (b2.st.inv - i0) + ' things)');
  await b2.idle(60); check((await block(b2, c3[1], c3[2], c3[3])) !== K.B_CRATE, 'and no second crate comes in its place');
  const bad = await all(mutate(CART, 'for (let mut c: i64 = 0; c < 8; c += 1) {\n        let x: i64 = ft_x[i] + FI_CRX[c];', 'for (let mut c: i64 = 0; c < 0; c += 1) {\n        let x: i64 = ft_x[i] + FI_CRX[c];').replace('while (k < 14 && vox_get(x, fy + k, z) > 0) { k += 1; }', ''));
  control(bad.out.some((q) => !q.there), 'no search for a free place');
  void b;
}

// ---- damaged save headers: whatever a word of the header says, applying it never leaves the arrays and never runs away ----
async function headersSection() {
  section('damaged save headers');
  const feed = async (src, cases) => {
    const b = new Bot(M, new Host(), K); await b.boot(src); await b.toTitle(); await b.press(BTN.A, 30); await b.cmd(152, 0, 0); await b.idle(5); await b.cmd(17); await b.idle(5);
    b.M._ec_set_limits(2000000, 10000000, 256);
    for (const [w, v, w2, v2] of cases) {
      try { await b.cmd(150, w, v, w2, v2); await b.cmd(21, 600, 0); if (b.st.mode !== 2) await b.cmd(5, 2); await b.idle(2); }
      catch (e) { return 'word ' + w + ' = ' + v + (w2 ? ', word ' + w2 + ' = ' + v2 : '') + ': ' + String(e.message).split('\n')[0]; }
    }
    return '';
  };
  const VALUES = [-1, 1, 33, 200, 5000, 2147483647, -2147483648];
  const counts = []; for (let w = 180; w <= 184; w++) for (const v of VALUES) counts.push([w, v]);
  for (const v of VALUES) counts.push([180, 32, 181, v], [181, 16, 182, v], [182, 4, 184, v]);
  let r = await feed(CART, counts); check(r === '', 'the five counts of the header with ' + counts.length + ' damaged values: every one is held to what the header holds ' + r);
  // every other word, one after the other, with values a file can hold
  const rest = []; for (let w = 2; w < 200; w += QUICK ? 5 : 1) if (w < 180 || w > 184) for (const v of QUICK ? [-1, 2147483647] : [-1, 255, 2147483647, -2147483648]) rest.push([w, v]);
  for (let w = K.EXT0; w < K.EXT0 + 140; w += QUICK ? 9 : 2) for (const v of [-1, 2147483647]) rest.push([w, v]);
  r = await feed(CART, rest); check(r === '', rest.length + ' damaged words of the header, each applied to a running game: no trap ' + r);
  const bad = await feed(mutate(CART, 'let n_f: i64 = ld_count(ld[180], p, 9, NF);', 'let n_f: i64 = ld[180];'), [[180, 5000]]);
  control(bad !== '', 'the count of the lit things taken as it stands (' + bad + ')');
}

// ---- which world a first start shows; big saves; numbers ----
async function startSection() {
  section('the first start, a save of 4,096 fires, numbers');
  const pick = async (src, prep, slot8) => {
    const host = new Host(); if (prep) await prep(host); const b = new Bot(M, host, K);
    if (host.drv) host.drv.unbind();
    const s = new L.Sess(M); b.s = s; s.setSlot(8, slot8 || 0); s.start(instrumentDefault(src), 42, host.bs); s.setSlot(8, slot8 || 0);
    host.drv = null; let st = {}, n = 0; while (st.mode !== 1 && n++ < 6000) st = s.tick(0); s.cmd(62); st = s.tick(0); return st.extra[5];
  };
  // an island's save: the wide island (or the small isle) played for a moment and saved
  const island = (w) => async (host) => { const s = new L.Sess(M); s.start(L.instrument(CART, w), 42, host.bs); let st = {}, n = 0; while (st.mode !== 1 && n++ < 6000) st = s.tick(0); s.cmd(2); s.tick(0); for (let i = 0; i < 10; i++) s.tick(0); s.cmd(17); s.tick(0); for (let i = 0; i < 20; i++) s.tick(0); for (let i = 0; i < 24; i++) s.setSlot(i, 0); };
  check((await pick(CART)) === 3, 'a new player: the title shows THE LONG LAND first');
  check((await pick(CART, island(1))) === 1, 'whoever has a save of the wide island and never chose a world stays there');
  check((await pick(CART, island(0))) === 0, 'whoever has only the small isle stays there');
  check((await pick(CART, island(1), 4)) === 3 && (await pick(CART, island(1), 3)) === 2, 'a world chosen at the title is kept, whatever saves there are');
  control((await pick(mutate(CART, 'if (!ll_first_pick()) { draw_loading(); return; }', ''), island(1))) === 3, 'nobody asks for the old saves: a player of the island wakes elsewhere');
  // 4,096 fires, written and read inside the console's own limit of a tick, in the real game
  const b = new Bot(M, new Host(), K); await b.boot(CART); await b.toTitle(); await b.press(BTN.A, 10);
  for (let r = 0; r < 64; r++) await b.cmd(151, -32, r - 32, 64);
  b.M._ec_set_limits(2000000, 10000000, 256); b.maxUnits = 0; await b.cmd(17); await b.idle(30); const su = b.maxUnits; await b.flush();
  await b.boot(CART); b.M._ec_set_limits(2000000, 10000000, 256); await b.toTitle(); b.maxUnits = 0; await b.press(BTN.A, 10); const s = await b.state();
  check(s.n === 4096 && s.mode === 2, 'a save of 4,096 fires is written (' + su + ' units) and read (' + b.maxUnits + ' units) by the real game inside its ticks (' + s.n + ' fires)');
  // the horizon: 480 blocks for a new player, a setting of its own that is kept, and the islands' one is not touched by it
  let v = await b.cmd(157); check(v[0] === 480 && v[4] === 480 && v[1] === 1, 'a new player sees 480 blocks far in the Long Land (' + v + ')');
  await b.press(BTN.START, 3); await b.press(BTN.SELECT, 3); for (let i = 0; i < 6; i++) await b.press(BTN.DOWN, 3); await b.press(BTN.LEFT, 3); v = await b.cmd(157);
  check(v[0] === 320 && v[2] === 1 && v[3] === 2 && v[1] === 1, 'VIEW DISTANCE one step down is 320 here, kept, and the islands\' setting stays (' + v + ')'); await b.press(BTN.RIGHT, 3); await b.press(BTN.B, 3); await b.press(BTN.START, 3);
  // the pot leaves nothing for the satchel; the land of the game is the land of the rule's own test
  const e = await b.cmd(153, K.B_POT); check(e[0] === 0 && e[1] === 0, 'the ember pot drops nothing');
  const LL = require('./cairnlight_land_lib.cjs'); const seedNow = (await b.cmd(121, 0, 0))[1]; const g = await LL.session(REPO, MODULE, undefined, seedNow);
  const same = []; for (const [x, z] of [[96, 96], [112, 160], [176, 208], [-32, 160]]) { const h = await b.cmd(121, x, z); void h; for (let i = 0; i < 400; i++) { await b.cmd(120, x, 55, z, 0, 0); if (i > 5 && b.M._ec_vox_info(9) >= 64) break; } g.settle(x, z, 112); same.push((await b.cmd(154, x, z))[0] === g.op(6, x, z)[0]); }
  check(same.every((v) => v), 'the joined game makes the very blocks of the rule that cairnlight_land_test proves (' + same + ')');
  // the sprites of the Long Land lie on numbers nobody else draws (plan 4.9): 53 and 54 the smoke, 55 the pot
  const ids = []; for (const m of CART.matchAll(/""", (\d+)(?:, (\d+))?\);/g)) { const at = CART.lastIndexOf('(r"""', m.index); const fn = CART.slice(Math.max(0, at - 12), at); if (/sprite$/.test(fn)) ids.push(+m[1]); if (/\bart$/.test(fn)) { ids.push(+m[1]); if (+m[2]) ids.push(+m[2]); } }
  check([53, 54, 55].every((v) => ids.filter((q) => q === v).length === 1), 'the sprites 53, 54 and 55 are defined once each (' + ids.length + ' sprites in the cart)');
}
function instrumentDefault(src) { const m = src.match(/global g_world: i64 = (\d);/); return L.instrument(src, +m[1]); }

// ---- what is kept when something goes wrong: a damaged block of the game, a new world left at the title, a kill between a crate and the next save ----
async function keptSection() {
  section('what is kept when something goes wrong');
  const saves = (b) => { for (let i = 0; i < 24; i++) b.host.saves.set(i, b.M.HEAP32[(b.M._ec_saves() >> 2) + i]); };
  const damaged = async (src) => {
    const host = new Host(), b = new Bot(M, host, K); await b.boot(src); await b.toTitle(); await b.press(BTN.A, 20); const h = await b.bowl(0, 0); await b.setPot(); await b.cmd(152, 0, 0); await b.idle(30);
    const c = await b.cell(); await b.cmd(16, c.x + 2, c.y + 1, c.z, K.B_BRICKS); await b.cmd(17); await b.idle(40); await b.flush(); const seed = (await b.cmd(121, 0, 0))[1]; saves(b);
    host.bs.damaged[3] = true; await b.boot(src, { seed: 43 }); await b.toTitle(); await b.press(BTN.A, 4); await b.press(BTN.A, 200); const s = await b.state();          // (A, and A again: the title asks whether to begin again on this land)
    return { seed: seed === (await b.cmd(121, 0, 0))[1], bricks: (await block(b, c.x + 2, c.y + 1, c.z)) === K.B_BRICKS, n: s.n, h };
  };
  let r = await damaged(CART); check(r.seed && r.bricks && r.n === 1, 'the game\'s block is damaged: the land keeps its seed, what was built stands, and the fire that burns in the land burns in the list again (' + [r.seed, r.bricks, r.n] + ')');
  r = await damaged(mutate(CART, 'let kept: bool = g_new == 0 && load(12) > 0 && (st != 0 || load(LL_KEPT) == 1);', 'let kept: bool = false; g_ll_wn += 1;'));
  control(!r.seed, 'a damaged block takes a new seed: the old regions lie on another land');
  const left = async (src) => {
    const host = new Host(), b = new Bot(M, host, K); await b.boot(src); await b.toTitle(); await b.press(BTN.A, 20); await b.cmd(4, 3, K.B_BRICKS, 9); await b.cmd(17); await b.idle(40); await b.press(BTN.START, 3); await b.press(BTN.B, 3); await b.flush();
    await b.press(BTN.DOWN, 4); await b.idle(6); await b.press(BTN.DOWN, 4); await b.idle(6); await b.press(BTN.A, 4); await b.idle(8); await b.press(BTN.A, 4);       // the list: NEW WORLD, START (a world of its own, HOME stays)
    let n = 0; while (b.st.mode !== 2 && n++ < 4000) await b.idle(1); await b.idle(40); await b.press(BTN.START, 3); await b.press(BTN.B, 3); await b.idle(10); await b.flush(); saves(b);
    await b.boot(src); await b.toTitle(); await b.press(BTN.A, 4); await b.idle(6); await b.press(BTN.A, 4); await b.idle(6); await b.press(BTN.A, 20); return inv(b, K.B_BRICKS);       // the list on the world played last, PLAY
  };
  check((await left(CART)) === 0, 'a new world from the list is begun and left at the title: the next start plays it, with none of the old satchel');
  control((await left(mutate(mutate(CART, 'let i: i64 = wd_create(g_wd_nn[0..g_wd_nnl], g_wd_ns, g_wd_ntl > 0 ? g_wd_nt[0..g_wd_ntl] : "", g_wd_nv);', 'let i: i64 = 0;'), 'g_wd_cur = i;\n            wd_write();\n            wd_load_world(1, 1);', 'g_wd_cur = i;\n            wd_load_world(1, 0);'))) === 9, 'a new world that is the old one, loaded as it was: its satchel is found');
  // the store never writes over a damaged world: without a way out nothing would ever be saved again. HOLD B at the title is that way: the damaged block leaves the store, the next save is kept
  const wayOut = async (src) => {
    const host = new Host(), b = new Bot(M, host, K); host.bs.slots[3] = { a: { counter: 5, bytes: new Uint8Array(64), torn: true }, b: { counter: 4, bytes: new Uint8Array(64), torn: true } }; host.bs.damaged[3] = true;
    await b.boot(src); await b.toTitle(); await b.press(BTN.A, 20); await b.cmd(17); await b.idle(40); await b.flush(); const stuck = host.bs.damaged[3] && !host.bs.best(3); saves(b);
    await b.boot(src); await b.toTitle(); for (let i = 0; i < 100; i++) await b.raw(bit(BTN.B)); await b.idle(3); await b.press(BTN.A, 3); let n = 0; while (b.st.mode !== 1 && n++ < 4000) await b.idle(1); await b.idle(40);
    if (n < 3) await b.press(BTN.B, 3);          // (no new world was laid: the title asks whether to go on with the old land, and is told no)
    await b.press(BTN.A, 20); await b.cmd(4, 3, K.B_BRICKS, 9); await b.cmd(17); await b.idle(40); await b.flush(); saves(b); const best = host.bs.best(3);
    await b.boot(src); await b.toTitle(); await b.press(BTN.A, 20); return { stuck, laid: n >= 3, damaged: host.bs.damaged[3], kept: best ? best.bytes.length : 0, bricks: await inv(b, K.B_BRICKS) };
  };
  let w = await wayOut(CART);
  check(w.stuck && w.laid && !w.damaged && w.kept > 1000 && w.bricks === 9, 'a damaged world is never written over, and HOLD B at the title begins a new one that is saved and found again (' + JSON.stringify(w) + ')');
  w = await wayOut(mutate(CART, '(save_bad() && g_wd_cur == 0)', '(g_have_save != 0 && g_wd_cur == 0)'));
  control(!w.laid && w.damaged && w.bricks === 0, 'HOLD B asks for a save that can be read: a damaged world stays for good (' + JSON.stringify(w) + ')');
  w = await wayOut(mutate(CART, 'blob_save(g_sv[..], st == 2 ? sl + 16 * 8 : sl)', 'blob_save(g_sv[..], sl + 16 * 8)'));
  control(w.damaged && w.bricks === 0, 'the new world writes eight bytes over the damaged block: the store refuses (' + JSON.stringify(w) + ')');
  // the same way out on the island (its world lies in slot 1): whoever has a damaged island stays there, is told, and HOLD B lays a new one that is saved
  const isle = async (src) => {
    const host = new Host(), b = new Bot(M, host, K); host.bs.slots[1] = { a: { counter: 5, bytes: new Uint8Array(64), torn: true }, b: { counter: 4, bytes: new Uint8Array(64), torn: true } }; host.bs.damaged[1] = true;
    await b.boot(src); await b.toTitle(); const world = (await b.state()).world; for (let i = 0; i < 100; i++) await b.raw(bit(BTN.B)); await b.idle(3); let n = 0; while (b.st.mode !== 1 && n++ < 6000) await b.idle(1); await b.idle(40);
    await b.press(BTN.A, 20); await b.cmd(17); await b.idle(40); await b.flush(); const best = host.bs.best(1); return { world, damaged: host.bs.damaged[1], kept: best ? best.bytes.length : 0 };
  };
  let il = await isle(CART);
  check(il.world === 1 && !il.damaged && il.kept > 1000, 'a damaged island: HOLD B lays a new one, and it is saved (' + JSON.stringify(il) + ')');
  il = await isle(mutate(CART, 'if (g_new != 0) { save_bad_clear(); }', ''));
  control(il.damaged && il.kept === 0, 'the new island is laid over a damaged one that stays in the store: never saved (' + JSON.stringify(il) + ')');
  const crate = async (src) => {
    const host = new Host(), b = new Bot(M, host, K); await b.boot(src); await b.toTitle(); await b.press(BTN.A, 20); await b.cmd(88); await b.setPot(); await b.cmd(17); await b.idle(40);
    const keep = JSON.stringify([...Object.values(host.bs.slots[3])].map((q) => q && q.counter)); await b.cmd(4, 0, K.B_CRATE, 1); await b.look((b.st.yaw16 + 16384) & 65535, -6500); let s = await b.state(); const at = [s.tx, s.ty, s.tz];
    const slot = Object.assign({}, host.bs.slots[3]); await b.press(BTN.L2, 5); const there = (await block(b, ...at)) === K.B_CRATE; await b.flush(); saves(b); host.bs.slots[3] = slot; void keep;       // the kill: the regions are written, the game's block is the one from before the crate
    await b.boot(src); await b.toTitle(); await b.press(BTN.A, 40); await b.cmd(123, ...at); const e = await b.cmd(123, ...at); void e; s = await b.idle(3);
    return { there: there && (await block(b, ...at)) === K.B_CRATE, got: b.st.found + b.st.inv };
  };
  const q = await crate(CART); check(q.there && q.got === 0, 'a kill between setting a crate and the next save: the crate stands and does not pay out as a cache (' + JSON.stringify(q) + ')');
  const q2 = await crate(mutate(CART, 'fn st_at(kind: i64, x: i64, y: i64, z: i64) -> i64 {', 'fn st_at(kind: i64, x: i64, y: i64, z: i64) -> i64 { if (kind == K_CRATE) { return 0; }')); control(q2.there && q2.got > 0, 'a crate of one\'s own without its mark pays out (' + JSON.stringify(q2) + ')');
}

// ---- the D-pad layout (a pad without sticks, the touch screen), and the pot in water ----
async function padsSection() {
  section('the D-pad layout; wading with the pot');
  // the whole way with UP DOWN LEFT RIGHT, A, B and SELECT: B sets the pot down, takes it up, lights the bowl and fills the pot; the second fire is lit with the hut's emberstone
  const b = new Bot(M, new Host(), K); b.dpad = true;
  const R = await wholeWay(b, 'emberwood', 'stone', { tag: 'D-pad:' }); const s = await b.state();
  check(R.n2 === 2 && s.stk === 0, 'D-pad: two fires burn and no stick was moved on the whole way (fires ' + R.n2 + ', layout ' + s.stk + ')');
  const noUse = mutate(CART, 'if (busy) { ll_full_tick(); if (place_press && !sits) { do_use_target(); } }', 'if (busy) { ll_full_tick(); }');
  const c = new Bot(M, new Host(), K); c.dpad = true; await c.boot(noUse, { seed: 42 }); const Rc = {}; const okc = await firstFire(c, Rc);
  control(!(okc && Rc.down && Rc.down.ps === 2), 'USE is dead while both hands hold the pot: on the D-pad the pot cannot be set down (' + (Rc.down ? Rc.down.ps : Rc.why) + ')');
  // wading: water one block deep keeps the flame (the pot is carried before the chest), deeper water puts it out
  const wade = async (src) => {
    const q = new Bot(M, new Host(), K); await q.boot(src); await q.toTitle(); await q.press(BTN.A, 20); await q.cmd(152, 0, 0); await q.idle(10); const at = await q.cell();
    await q.cmd(16, at.x, at.y, at.z, K.B_WATER); await q.idle(60); const s1 = await q.state();
    await q.cmd(16, at.x, at.y + 1, at.z, K.B_WATER); await q.idle(20); const s2 = await q.state();
    return [s1.ps, s1.wet, s1.outf, s2.ps, s2.outf];
  };
  let w = await wade(CART);
  check(w[0] === 1 && w[1] === 1 && w[2] === 0, 'the feet in water one block deep for a second: the ember burns on (pot ' + w[0] + ', wet ' + w[1] + ')');
  check(w[3] === 0 && w[4] === 1, 'water up to the chest puts it out (pot ' + w[3] + ')');
  w = await wade(mutate(CART, 'if (g_wet >= 2 || is_water(vox_get(g_px >> 8, (g_py + 256) >> 8, g_pz >> 8))) { return true; }', 'if (g_wet != 0) { return true; }'));
  control(w[0] === 0, 'wet feet put the ember out');
  // and only near a bank: in the middle of water one block deep and seven wide the ember goes out (a river is not waded with the pot: its bridge stays the way), in a pool three wide it burns on
  const pool = async (src, r) => {
    const q = new Bot(M, new Host(), K); await q.boot(src); await q.toTitle(); await q.press(BTN.A, 20); await q.cmd(152, 0, 0); await q.idle(10); const at = await q.cell(), x = at.x + 12, y = at.y + 8, z = at.z;
    for (let dx = -r - 1; dx <= r + 1; dx++) for (let dz = -r - 1; dz <= r + 1; dz++) { await q.cmd(16, x + dx, y - 1, z + dz, K.B_BRICKS); await q.cmd(16, x + dx, y, z + dz, Math.max(Math.abs(dx), Math.abs(dz)) <= r ? K.B_WATER : K.B_BRICKS); }
    await q.cmd(120, x, y, z, 0, 0); await q.idle(40); const t = await q.state(); return [t.ps, t.wet, t.outf, (t.py >> 8) - y];
  };
  let pw = await pool(CART, 3), pn = await pool(CART, 1);
  check(pw[0] === 0 && pw[1] === 1 && pw[2] === 1 && pw[3] === 0, 'standing in the middle of water one deep and seven wide: no bank within two blocks, the ember goes out (' + pw + ')');
  check(pn[0] === 1 && pn[1] === 1 && pn[2] === 0, 'in a pool three wide it burns on (' + pn + ')');
  pw = await pool(mutate(CART, 'return !fi_bank_near(g_px >> 8, (g_py + 64) >> 8, g_pz >> 8);', 'return false;'), 3);
  control(pw[0] === 1, 'water one block deep keeps the ember however wide it is: every shallow river is a way round its bridge (' + pw + ')');
  // a causeway one block wide: the only place for the pot is the block behind, and the body reaches over into it. One steps back from the pot, it is set down, nobody stands inside it
  const narrow = async (src) => {
    const q = new Bot(M, new Host(), K); await q.boot(src); await q.toTitle(); await q.press(BTN.A, 20); const at = await q.cell(), x = at.x + 3, y = at.y + 4, z = at.z;
    await q.cmd(16, x, y - 1, z, K.B_BRICKS); await q.cmd(16, x, y - 1, z - 1, K.B_BRICKS); await q.cmd(13); await q.cmd(120, x, y, z, 0, 0); await q.idle(10);
    for (let i = 0; i < 40 && (b2z(q) > 50 || (q.st.pz >> 8) !== z); i++) { if ((q.st.pz >> 8) !== z) break; await q.raw(0, 0, 40, 0, 0); }
    const near = b2z(q), cellz = q.st.pz >> 8; await q.idle(8); await q.press(BTN.L2, 10); const t = await q.state();
    return { near, cellz: cellz - z, ps: t.ps, pot: [t.potx - x, t.poty - y, t.potz - z], viol: t.viol, after: t.pz & 255, m: t.mt > 0 ? t.m : 0 };
  };
  const b2z = (q) => q.st.pz & 255;
  let n = await narrow(CART);
  check(n.cellz === 0 && n.near < 77 && n.ps === 2 && n.pot[0] === 0 && n.pot[2] === -1 && n.viol === 0 && n.after >= 77, 'on a causeway one block wide the pot goes onto the block behind and one steps clear of it (' + JSON.stringify(n) + ')');
  n = await narrow(mutate(CART, 'if (hits) { fi_step_clear(x + sdx(s), z + sdz(s)); }', ''));
  control(n.viol > 0, 'the pot set into the cell the body reaches into (' + JSON.stringify(n) + ')');
  // at an edge, the middle of the body over the gap and held by the one block behind: stepping back from that block would be a fall. The pot stays in the hands, nobody falls
  const edge = async (src) => {
    const q = new Bot(M, new Host(), K); await q.boot(src); await q.toTitle(); await q.press(BTN.A, 20); const at = await q.cell(), x = at.x + 3, y = at.y + 6, z = at.z;
    await q.cmd(16, x, y - 1, z - 1, K.B_BRICKS); await q.cmd(13); await q.cmd(120, x, y, z - 1, 0, 0); await q.idle(10);
    for (let i = 0; i < 80 && !((q.st.pz >> 8) === z && (q.st.pz & 255) >= 16); i++) await q.raw(0, 0, -24, 0, 0);
    await q.idle(6); const over = (q.st.pz >> 8) - z, in0 = q.st.pz & 255, y0 = q.st.py, g0 = q.st.ground; await q.press(BTN.L2, 10); await q.idle(20); const t = await q.state();
    return { over, in0, g0, ps: t.ps, fell: y0 - t.py, viol: t.viol };
  };
  let e = await edge(CART);
  check(e.over === 0 && e.in0 < 77 && e.g0 === 1 && e.ps === 1 && e.fell === 0 && e.viol === 0, 'held by one block at an edge, the pot is not set onto that block: nobody is pushed off it (' + JSON.stringify(e) + ')');
  e = await edge(mutate(CART, 'if (!hits || fi_footing(x, y, z)) {', 'if (true) {'));
  control(e.ps === 2 && e.fell > 256, 'one steps back from the pot without asking for ground: a fall (' + JSON.stringify(e) + ')');
}

// ---- the picture: nothing about digging or placing while both hands hold the pot; the strip and the goal's lines keep their rows ----
async function pictureSection() {
  section('what the picture says');
  const b = new Bot(M, new Host(), K); await b.boot(CART); await b.toTitle(); await b.press(BTN.A, 20);
  await b.look(b.st.yaw16, -6000); await b.idle(5);
  const count = (fb, y0, y1, c, x0, x1) => { let n = 0; for (let y = y0; y < y1; y++) for (let x = x0 || 0; x < (x1 || 160); x++) if ((fb[y * 160 + x] & 15) === c) n++; return n; };
  const shot = async (src) => { const q = new Bot(M, new Host(), K); await q.boot(src); await q.toTitle(); await q.press(BTN.A, 20); await q.look(q.st.yaw16, -6000); await q.idle(5); return q.s.fb(); };
  const fb = b.s.fb();
  check(count(fb, 79, 87, K.C_ACCENT, 40, 120) === 0, 'the pot in both hands, the look on the turf: no prompt at the crosshair');
  check((await b.state()).hit === 1, '(the turf is within reach: with free hands the prompt stands there)');
  // the strip: rows 0 to 4 are its dark band with its ticks, the goal's panel begins under it
  const strip = count(fb, 0, 5, K.C_NIGHT); check(strip > 600 && strip < 800, 'the strip has its own band, rows 0 to 4 (' + strip + ' of 800 pixels are its ground)');
  check(count(fb, 7, 12, K.C_TEXT, 3, 90) > 80, 'the goal line stands under it');
  const over = await shot(mutate(CART, 'const FI_STRIP: i64 = 5;', 'const FI_STRIP: i64 = 0;'));
  control(count(over, 0, 5, K.C_NIGHT) < 600 || count(over, 7, 12, K.C_TEXT, 3, 90) < 80, 'the goal\'s panel begins at row 0 again: it covers the strip');
  const mine = await shot(mutate(CART, 'if (g_world == 3 && ll_prompt()) { return; }', ''));
  control(count(mine, 79, 87, K.C_ACCENT, 40, 120) > 10, 'the prompt of the islands left in: MINE is said to two full hands');
  // the button that digs, with full hands: the picture says why, and how the pot is set down
  for (let i = 0; i < 6; i++) await b.raw(bit(BTN.R2)); await b.idle(3); const f2 = b.s.fb();
  check(count(f2, 79, 87, K.C_ACCENT, 30, 130) > 45, 'R2 with the pot in the hands: the picture says how it is set down');
  await b.press(BTN.L2, 12); const s = await b.state(); check(s.ps === 2, 'and L2 sets it down');
}

async function main() {
  M = await L.openModule(MODULE);
  if (process.env.EXPLORE) {
    const [w, f, seed, time] = process.env.EXPLORE.split(','); const b = new Bot(M, new Host(), K); b.dpad = !!process.env.DPAD; if (process.env.BOT_RECORD) b.record = []; await b.boot(CART, { seed: seed ? +seed : 42 }); const R = {};
    let ok = await firstFire(b, R); if (ok) { ok = (await toTop(b, R.home)) === 'ok' && (await light(b, R.home, 'pot')) === 1; } if (ok) { R.lit1 = b.ticks - R.t0; await answers(b, R, f === 'pot' && w !== 'fens'); ok = await way(b, R, w, f, time ? { time: +time } : null); }
    console.log(ok, JSON.stringify(R)); console.log('ticks', b.ticks, 'units', b.maxUnits, 'ms', Date.now() - t0, 'state', JSON.stringify(await b.state()), 'bar', JSON.stringify(await b.bar()));
    if (b.record) require('fs').writeFileSync(process.env.BOT_RECORD, JSON.stringify({ title: R.title, t0: R.t0, R, input: b.record }));
    return;
  }
  const S = { ways: waysSection, pads: padsSection, wakes: wakesSection, crates: cratesSection, headers: headersSection, start: startSection, kept: keptSection, picture: pictureSection };
  for (const [n, f] of Object.entries(S)) if (!ONLY || ONLY.includes(n)) await f();
  console.log('cairnlight_first_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ')' : 'PASS (' + checks + ' checks)'));
}
// (the ways of the bot are used by other tests, too: cairnlight_flame_test.cjs)
module.exports = { K, CART, mutate, firstFire, earth, toTop, light, answers, openCrate, cutLeaves, way, inv, block, die, WAYS };
if (require.main === module) main().then(() => process.exit(fails ? 1 : 0)).catch((e) => { console.log(e && e.stack || e); console.log('cairnlight_first_test: FAIL (exception)'); process.exit(1); });
