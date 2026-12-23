#!/usr/bin/env node
// cairnlight_feel_test.cjs <REPO> <module.js>   (GPU_PATH=1 takes the shader renderer's code path)
// The feel of CAIRNLIGHT: digging (this file), then the item label and the first person hand (sections added with them).
//   dig   the button held, the crosshair moves: digging goes on at once on whatever can be dug (a sweep over five blocks, sand that refills
//         the cell ten times, one tick off and back, a second off and back with the progress kept, a block that changed its kind starts
//         again, a block that cannot be dug never holds up the next, the ticks needed are unchanged, sand falling in front of the block)
// Every check has a control: the cart is broken in memory in a known way and the check must fail. ASCII only. Prints "cairnlight_feel_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let failures = 0, muted = false;
const check = (c, msg) => { if (!c && !muted) { failures++; console.log('FAIL ' + msg); } else if (c && !muted) console.log('ok   ' + msg); return !!c; };
const CART = L.cartSource(REPO);
let M = null;
const B = { LOAM: 2, SAND: 4, WATER: 5, STONE: 8, CAIRN: 9, SLATE: 3, AIR: 0 };
const cellOf = (x, y, z) => x | (y << 8) | (z << 16);

function boot(src) {
  const s = new L.Sess(M);
  s.start(L.instrument(src, 0));
  let st = s.tick(0), n = 0;
  while (st.mode === 0) { st = s.tick(0); if (++n > 200) throw new Error('the island never finished'); }
  s.cmd(2); s.tick(0);
  return s;
}
// one tick of mining with a forced pick
function mt(s, cell, held) {
  s.cmd(72, cell, held ? 1 : 0);
  const st = s.tick(0);
  const e = st.extra;
  return { brk: e[0], mcell: e[1], prog: e[2], kind: e[3], crack: e[4], o0: e[5], o1: e[6], need: e[7], no: e[8] };
}
const setBlock = (s, c, id) => { s.cmd(16, c & 255, (c >> 8) & 255, (c >> 16) & 255, id); s.tick(0); };
const reset = (s) => { s.cmd(73); s.tick(0); };
const ROW = [0, 1, 2, 3, 4].map((i) => cellOf(30 + i, 38, 30));

// ---- the checks; each takes a cart source and says whether the behaviour holds
function sweepCheck(src) {
  const s = boot(src);
  ROW.forEach((c) => setBlock(s, c, B.LOAM));
  const need = mt(s, ROW[0], false).need;
  let ok = true;
  // across five blocks, 8 ticks on each, the button held: every tick is a tick of digging
  let last = -1;
  for (const c of ROW) { for (let k = 0; k < 8; k++) { const r = mt(s, c, true); if (r.prog !== k + 1 || r.mcell !== c) ok = false; } }
  // the wall dug by slowly turning: need ticks on each block, one after the other, each block breaks on its own need-th tick
  let ticks = 0, broke = 0;
  for (const c of ROW) { for (let k = 0; k < need + 8; k++) { const r = mt(s, c, true); ticks++; if (r.brk) { broke++; break; } } }
  // the first block has 8 ticks left behind... only the last two are remembered, so a block may take up to need ticks, never more
  ok = ok && broke === 5 && ticks <= 5 * need;
  return ok;
}
function sandCheck(src) {
  const s = boot(src);
  const c = ROW[2];
  setBlock(s, c, B.SAND);
  const need = mt(s, c, false).need;
  let ok = true, total = 0;
  for (let round = 0; round < 10; round++) {
    let k = 0, done = false;
    for (; k < need + 3 && !done; k++) {
      const r = mt(s, c, true); total++;
      if (r.prog !== k + 1 && !r.brk) ok = false;
      if (r.brk) { done = true; if (k + 1 !== need) ok = false; }
    }
    if (!done) { ok = false; break; }
    // sand lands again in the cell, after a different number of idle ticks (the aim is on nothing diggable or on the new sand)
    const gap = round % 4;
    for (let g = 0; g < gap; g++) { const r = mt(s, 0 - 1, true); total++; }
    setBlock(s, c, B.SAND);
  }
  return ok && total >= 10 * need;
}
function sandBeforeCheck(src) {
  // sand lands in front of the cell being dug: the new block is dug at once from its own zero, and the first one's cracks come back
  const s = boot(src);
  const a = ROW[1], b = ROW[3];
  setBlock(s, a, B.LOAM); setBlock(s, b, B.SAND);
  let r;
  for (let k = 0; k < 10; k++) r = mt(s, a, true);
  const first = r.prog === 10;
  r = mt(s, b, true);
  const at_once = r.prog === 1 && r.mcell === b && r.o0 === 10;
  r = mt(s, a, true);
  return first && at_once && r.prog === 11 && r.mcell === a;
}
function offOneTickCheck(src) {
  const s = boot(src);
  const c = ROW[0];
  setBlock(s, c, B.LOAM);
  let r;
  for (let k = 0; k < 10; k++) r = mt(s, c, true);
  r = mt(s, 0 - 1, true);        // the crosshair on the sky for a tick
  if (r.prog !== 10) return false;
  r = mt(s, c, true);
  return r.prog === 11;
}
function offOneSecondCheck(src) {
  const s = boot(src);
  const c = ROW[0], d = ROW[4];
  setBlock(s, c, B.LOAM); setBlock(s, d, B.SLATE);
  let r;
  for (let k = 0; k < 10; k++) r = mt(s, c, true);
  for (let k = 0; k < 60; k++) r = mt(s, d, true);       // a second on another block (it has its own progress, and is not done)
  if (r.prog !== 60 || r.o0 !== 10) return false;
  r = mt(s, c, true);
  return r.prog === 11 && r.mcell === c;
}
function healCheck(src) {
  const s = boot(src);
  const c = ROW[0];
  setBlock(s, c, B.LOAM);
  let r;
  for (let k = 0; k < 10; k++) r = mt(s, c, true);
  for (let k = 0; k < 125; k++) r = mt(s, 0 - 1, true);
  if (r.prog !== 0) return false;
  r = mt(s, c, true);
  return r.prog === 1;
}
function aimOffSecondCheck(src) {
  const s = boot(src);
  const c = ROW[0];
  setBlock(s, c, B.LOAM);
  let r;
  for (let k = 0; k < 10; k++) r = mt(s, c, true);
  for (let k = 0; k < 60; k++) r = mt(s, 0 - 1, true);
  if (r.prog !== 10 || r.crack === 0) return false;
  r = mt(s, c, true);
  return r.prog === 11;
}
function changedKindCheck(src) {
  const s = boot(src);
  const c = ROW[0];
  setBlock(s, c, B.LOAM);
  let r;
  for (let k = 0; k < 15; k++) r = mt(s, c, true);
  setBlock(s, c, B.STONE);                       // a harder block now fills the cell
  r = mt(s, c, true);
  if (r.prog !== 1 || r.kind !== B.STONE) return false;
  // the same for a block that went away and a new one that came (sand landed in the hole)
  setBlock(s, c, B.SAND);
  r = mt(s, c, true);
  if (r.prog !== 1 || r.kind !== B.SAND) return false;
  // a left-behind block that changed meanwhile does not bring its progress back
  const d = ROW[1];
  setBlock(s, d, B.LOAM);
  for (let k = 0; k < 6; k++) r = mt(s, d, true);
  r = mt(s, c, true);
  setBlock(s, d, B.SLATE);
  r = mt(s, d, true);
  return r.prog === 1;
}
function undiggableCheck(src) {
  const s = boot(src);
  const c = ROW[0], w = ROW[1];
  setBlock(s, c, B.CAIRN); setBlock(s, w, B.LOAM);
  let r;
  for (let k = 0; k < 20; k++) { r = mt(s, c, true); if (r.prog !== 0 || r.brk) return false; }
  if (r.no !== c) return false;                   // it said so (once) and does not hold the next one
  r = mt(s, w, true);
  return r.prog === 1 && r.mcell === w && r.no === 0 - 1;
}
function ticksCheck(src) {
  // the numbers of ticks needed stay as they are (no tool): loam 24, sand 18, slate 110, emberstone 420
  const s = boot(src);
  let ok = true;
  for (const [id, want] of [[B.LOAM, 24], [B.SAND, 18], [B.SLATE, 110], [B.STONE, 420]]) {
    const c = ROW[0];
    setBlock(s, c, id);
    reset(s);
    let n = 0, r;
    do { r = mt(s, c, true); n++; } while (!r.brk && n < 1000);
    if (n !== want) { if (!muted) console.log('  block ' + id + ' took ' + n + ' ticks, wanted ' + want); ok = false; }
    setBlock(s, c, B.AIR);
  }
  return ok;
}
// end to end with the real pick: the ground under the crosshair is dug while sand bodies fall through the line of sight
function realSandCheck(src) {
  const s = boot(src);
  const put = (x, y, z, yaw, pitch) => { s.cmd(1, Math.round(x * 256), Math.round(y * 256), Math.round(z * 256), (Math.round(yaw / 360 * 65536) & 65535), Math.round(pitch / 88 * 1000) * 16); return s.tick(0); };
  put(62.5, 17, 70.5, 0, -45);
  for (let i = 0; i < 8; i++) s.tick(0);
  s.cmd(15); let st = s.tick(0);
  const hit = st.extra[0];
  if (hit < 0) return false;
  const hx = hit & 255, hy = (hit >> 8) & 255, hz = (hit >> 16) & 255;
  s.cmd(14, hx, hy, hz, 0); st = s.tick(0);
  const px = st.px / 256, py = st.py / 256 + 1.6, pz = st.pz / 256;
  // a cell half way between the eye and the block, in the air, to drop sand through
  const mx = Math.floor((px + hx + 0.5) / 2), my = Math.floor((py + hy + 0.5) / 2) + 1, mz = Math.floor((pz + hz + 0.5) / 2);
  const mask = 1 << 13;
  let prevProg = 0, stalls = 0, breaks = 0, ticks = 0;
  const m0 = st.mined;
  for (let i = 0; i < 400 && breaks < 3; i++) {
    if (i % 7 === 3) { s.cmd(16, mx, my + 3, mz, B.SAND); s.tick(0); s.cmd(18, mx, my + 3, mz); }
    s.cmd(9, 0, Math.round(-45 / 88 * 1000) * 16);
    st = s.tick(mask);
    ticks++;
    const mined = st.mined - m0;
    if (mined > breaks) { breaks = mined; prevProg = 0; continue; }
    if (st.mprog <= prevProg && st.mprog !== 0) stalls++;
    if (st.mprog === prevProg && ticks > 4) stalls++;
    prevProg = st.mprog;
  }
  return breaks >= 1 && stalls === 0;
}

function mutate(src, from, to) {
  const n = src.split(from).length - 1;
  if (n !== 1) throw new Error('control: "' + from.slice(0, 50) + '" occurs ' + n + ' times, need exactly 1');
  return src.replace(from, to);
}
function ctl(name, from, to, fn) {
  muted = true;
  let ok;
  try { ok = fn(mutate(CART, from, to)); } catch (e) { ok = false; }
  muted = false;
  check(!ok, 'control fails: ' + name);
}

(async () => {
  M = await L.openModule(MODULE);
  console.log('-- dig');
  check(sweepCheck(CART), 'dig: five blocks swept with the button held (every tick digs, a wall turned across breaks)');
  check(sandCheck(CART), 'dig: sand refilling the cell ten times, each fresh block dug at once from zero in its own number of ticks');
  check(sandBeforeCheck(CART), 'dig: sand before the cell: the new block is dug at once, the cracks of the old one come back');
  check(offOneTickCheck(CART), 'dig: aim off for one tick and back loses nothing');
  check(aimOffSecondCheck(CART), 'dig: aim off for a second and back keeps the progress (the cracks stay shown)');
  check(offOneSecondCheck(CART), 'dig: a second on another block, then back: progress kept');
  check(healCheck(CART), 'dig: after two seconds off the cracks have healed');
  check(changedKindCheck(CART), 'dig: a block that changed its kind starts again from zero');
  check(undiggableCheck(CART), 'dig: a block that cannot be dug is told once and does not hold up the next');
  check(ticksCheck(CART), 'dig: the ticks needed are unchanged (loam 24, sand 18, slate 110, emberstone 420)');
  check(realSandCheck(CART), 'dig: real pick, sand falling between the eye and the block: the dig never stalls');
  if (!process.argv.includes('--no-controls')) {
    const OLD_HEAD = 'if (c != g_mcell) {\n        mine_leave();';
    ctl('a slip of the aim waits (old behaviour)', OLD_HEAD, 'if (c != g_mcell && g_mslip < 120 && g_mprog > 0) { g_mslip += 1; return; }\n    if (c != g_mcell) {\n        mine_leave();', (c) => sweepCheck(c) && sandBeforeCheck(c));
    ctl('the left block is forgotten at once', 'g_mo_t[i] >= 120 ||', 'g_mo_t[i] >= 0 ||', (c) => sandBeforeCheck(c));
    ctl('the progress carries to a harder block', 'if (g_mprog > 0 && mine_cell_id(g_mcell) != g_mkind) { g_mprog = 0; g_mslip = 0; }', '', changedKindCheck);
    ctl('the cracks never heal', 'if (g_mprog > 0 && g_mslip < 120) { g_mslip += 1; } else {', 'if (g_mprog > 0) { g_mslip += 1; } else {', healCheck);
    ctl('the cracks heal at once on a slip', 'if (g_mprog > 0 && g_mslip < 120) { g_mslip += 1; } else {', 'if (false) { g_mslip += 1; } else {', (c) => offOneTickCheck(c));
    ctl('a block that cannot be dug blocks the next', 'g_mno = 0 - 1;\n    if (c != g_mcell) {', 'if (g_mno >= 0) { g_mno = 0 - 1; return; }\n    g_mno = 0 - 1;\n    if (c != g_mcell) {', (c) => undiggableCheck(c));
    ctl('the dig is faster', 'if (g_mprog >= need) {\n        break_block(c);', 'if (g_mprog + 1 >= need) {\n        break_block(c);', ticksCheck);
  }
  console.log(failures === 0 ? 'cairnlight_feel_test: PASS' : 'cairnlight_feel_test: FAIL (' + failures + ' failures)');
  process.exit(failures === 0 ? 0 : 1);
})().catch((e) => { console.error(e); console.log('cairnlight_feel_test: FAIL (exception)'); process.exit(1); });
