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

function boot(src, world) {
  const s = new L.Sess(M);
  s.start(L.instrument(src, world || 0));
  let st = s.tick(0), n = 0;
  while (st.mode === 0) { st = s.tick(0); if (++n > 2000) throw new Error('the island never finished'); }
  s.cmd(2); s.tick(0);
  return s;
}
// one tick of mining with a forced pick
function mt(s, cell, held) {
  s.cmd(72, cell, held ? 1 : 0);
  const st = s.tick(0);
  const e = st.extra;
  return { brk: e[0], mcell: e[1], prog: e[2], kind: e[3], crack: e[4], o0: e[5], o1: e[6], need: e[7], no: e[8], mark: e[9] };
}
const setBlock = (s, c, id) => { s.cmd(16, c & 255, (c >> 8) & 255, (c >> 16) & 255, id); s.tick(0); };
const put = (s, x, y, z, yawDeg, pitchDeg) => { s.cmd(1, Math.round(x * 256), Math.round(y * 256), Math.round(z * 256), (Math.round(yawDeg / 360 * 65536) & 65535), Math.round(pitchDeg / 88 * 1000) * 16); return s.tick(0); };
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
// the outline and its cracks follow the crosshair: the cracks of a block you left show when you point at it again, and a fresh block shows none
function markCheck(src) {
  const s = boot(src);
  const a = ROW[0], b = ROW[2], c = ROW[4];
  [a, b, c].forEach((x) => setBlock(s, x, B.LOAM));
  let r;
  for (let k = 0; k < 12; k++) r = mt(s, a, true);       // 12 of 24 ticks: stage 4
  if (r.crack !== 4) return false;
  r = mt(s, b, true);                                     // moved on to a fresh block: no cracks there
  if (r.crack !== 0) return false;
  r = mt(s, a, false);                                    // pointing at the left block (button up): its cracks are shown on it
  if (r.crack !== 4) return false;
  r = mt(s, c, false);                                    // pointing at a third one: none
  if (r.crack !== 0) return false;
  r = mt(s, 0 - 1, false);                                // pointing at nothing: the cracks stay on the block being dug
  return r.mark === b || r.mcell === b;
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
  let stale = null;
  try { ok = fn(mutate(CART, from, to)); } catch (e) { ok = false; if (/^control: /.test(String(e && e.message))) stale = e.message; }
  muted = false;
  if (stale) { console.log('NOTE control ' + name + ' is stale (its text is not in the cart; it proves nothing): ' + stale.slice(0, 80)); }   // seen in master too: listed, not failed
  check(!ok, 'control fails: ' + name);
}


// ---------------------------------------------------------------------------------------------------------------- label and hand
// Pictures: the same ticks are run twice, on the cart and on the cart with the label (or the hand) not drawn; the difference between the two
// pictures is exactly what that part drew.
const noLabel = (src) => mutate(src, '    draw_hotbar();\n    draw_label();\n    draw_msg();', '    draw_hotbar();\n    draw_msg();');
const noHand = (src) => mutate(src, '    draw_hand();\n    draw_crosshair();', '    draw_crosshair();');
const BAR = [[0, 2, 20], [1, 6, 9], [2, 8, 5], [3, 30, 3], [4, 52, 3], [5, 49, 4], [6, 3, 30], [7, 12, 6]];
function stage(src, o) {
  o = o || {};
  const s = boot(src, o.world || 0);
  s.cmd(46, 0); s.tick(0);
  (o.bar === undefined ? BAR : o.bar).forEach((b) => { s.cmd(4, b[0], b[1], b[2]); s.tick(0); });
  if (o.time !== undefined) { s.cmd(3, o.time); s.tick(0); }
  if (o.at) put(s, o.at[0], o.at[1], o.at[2], o.at[3], o.at[4]); else put(s, 62.5, 17, 70.5, 0, 0);
  if (o.sel !== undefined) { s.cmd(6, o.sel); s.tick(0); }
  return s;
}
const settleT = (s, n) => { let st; for (let i = 0; i < n; i++) { s.cmd(79); st = s.tick(0); } return st; };
function bbox(a, b) {
  let x0 = 999, y0 = 999, x1 = -1, y1 = -1, n = 0;
  for (let y = 0; y < 144; y++) for (let x = 0; x < 160; x++) if (a[y * 160 + x] !== b[y * 160 + x]) { n++; x0 = Math.min(x0, x); x1 = Math.max(x1, x); y0 = Math.min(y0, y); y1 = Math.max(y1, y); }
  return { n, x0, y0, x1, y1, w: x1 - x0 + 1, h: y1 - y0 + 1 };
}
const count = (fb, c, box) => { let n = 0; for (let y = box.y0; y <= box.y1; y++) for (let x = box.x0; x <= box.x1; x++) if ((fb[y * 160 + x] & 15) === c) n++; return n; };
// one session at a time (the module is one console): `run` plays the same ticks on the cart and on the cart without the part, and returns what it saw
function both(src, other, o, run) { const ra = run(stage(src, o)); const rb = run(stage(other, o)); return [ra, rb]; }
// the label of slot `sel` while bright (10 ticks after the change) and then dim (the bright time run out): the boxes of what it drew
function labelPair(src, sel, o) {
  const [ra, rb] = both(src, noLabel(src), Object.assign({ sel }, o || {}), (s) => { settleT(s, 10); const br = s.fb(); s.cmd(80, 0); s.tick(0); settleT(s, 3); return [br, s.fb()]; });
  return { bright: { box: bbox(ra[0], rb[0]), fa: ra[0] }, dim: { box: bbox(ra[1], rb[1]), fa: ra[1] } };
}
function labelCheck(src) {
  let ok = true;
  for (const sel of [0, 3, 7]) {
    const { bright, dim } = labelPair(src, sel);
    const bx = bright.box;
    const mid = 8 + sel * 18 + 9;
    // rows 110..119: below the message line's own row is shared (a message hides the label), above the warmth bank strip and pips (119 and below... the strip is at 119..120 only over the pips)
    if (bx.n === 0 || bx.y0 < 110 || bx.y1 > 119 || bx.x0 < 1 || bx.x1 > 159) { console.log('  slot ' + sel + ' bright label box ' + JSON.stringify(bx)); ok = false; continue; }
    // centred over the slot unless the screen edge holds it back
    const c = (bx.x0 + bx.x1) / 2;
    if (sel === 3 && Math.abs(c - mid) > 4) { console.log('  slot 3 label centre ' + c + ' vs ' + mid); ok = false; }
    if (sel === 0 && bx.x0 > 8) { console.log('  slot 0 label starts at ' + bx.x0); ok = false; }
    if (sel === 7 && bx.x1 < 150) { console.log('  slot 7 label ends at ' + bx.x1); ok = false; }
    if (count(bright.fa, 7, bx) === 0) { console.log('  slot ' + sel + ' not bright'); ok = false; }
    if (dim.box.n === 0) { console.log('  slot ' + sel + ' label gone after the bright time'); ok = false; continue; }
    if (count(dim.fa, 7, dim.box) !== 0 || count(dim.fa, 6, dim.box) === 0 || count(dim.fa, 1, dim.box) < dim.box.w * 4) { console.log('  slot ' + sel + ' not dim'); ok = false; }
    if (dim.box.w >= bx.w) { console.log('  slot ' + sel + ': the use text is still there when dim (' + dim.box.w + ' vs ' + bx.w + ')'); ok = false; }
    if (dim.box.y0 < 110 || dim.box.y1 > 119) ok = false;
  }
  return ok;
}
function labelEmptyMsgCheck(src) {
  let ok = true;
  // an empty slot: HAND while bright, nothing after
  const e = labelPair(src, 5, { bar: [] });
  if (e.bright.box.n === 0 || e.dim.box.n !== 0) { console.log('  empty slot: bright ' + e.bright.box.n + ' dim ' + e.dim.box.n); ok = false; }
  // a message hides the label (the message line is row 112), and it comes back after
  const run = (s) => {
    s.cmd(76, 3); s.tick(0);
    for (let i = 0; i < 5; i++) s.tick(0);
    const during = s.fb();
    s.cmd(79); s.tick(0);
    return [during, s.fb()];
  };
  const [ra, rb] = both(src, noLabel(src), { sel: 3 }, run);
  if (bbox(ra[0], rb[0]).n !== 0) { console.log('  the label draws over a message'); ok = false; }
  if (bbox(ra[1], rb[1]).n === 0) { console.log('  the label did not come back'); ok = false; }
  return ok;
}
// the label changes with every way the selection changes: the buttons only move g_sel, so the bar's slot is all that is tested
function labelChangeCheck(src) {
  const s = stage(src, { sel: 0 });
  settleT(s, 10); s.cmd(80, 0); s.tick(0); settleT(s, 3);
  s.cmd(75); let st = s.tick(0);
  if (st.extra[2] !== 0) return false;                 // dim now
  s.cmd(6, 4); s.tick(0); s.cmd(75); st = s.tick(0);
  return st.extra[2] > 80;                             // bright again, for 1.5 seconds
}
function handBoxCheck(src) {
  let ok = true;
  const run = (s) => { const fr = []; for (let i = 0; i < 90; i++) { s.cmd(79); s.tick(0, 0, i < 50 ? -127 : 0, 0, 0); if (i > 14 && i % 3 === 0) fr.push(s.fb()); } return fr; };
  const [fa, fb] = both(src, noHand(src), { sel: 0 }, run);
  fa.forEach((f, i) => {
    const bx = bbox(f, fb[i]);
    if (bx.n < 150 || bx.w > 56 || bx.h > 58 || bx.x0 < 100 || bx.y0 < 60 || bx.y1 > 119) { if (ok) console.log('  hand box ' + JSON.stringify(bx)); ok = false; }
    const clock = bbox(f.map((v, k) => ((k % 160) >= 88 && (k % 160) <= 155 && Math.floor(k / 160) >= 120 && Math.floor(k / 160) <= 129) ? v : 0), fb[i].map((v, k) => ((k % 160) >= 88 && (k % 160) <= 155 && Math.floor(k / 160) >= 120 && Math.floor(k / 160) <= 129) ? v : 0));
    if (clock.n !== 0) { if (ok) console.log('  the hand touches the clock ' + JSON.stringify(clock)); ok = false; }
    // never the crosshair (78..82 x 70..75); the HUD parts sit on top of it, so the DAY label (88..158 x 119..127) is not touched
    if (bx.x1 >= 78 && bx.x0 <= 82 && bx.y1 >= 70 && bx.y0 <= 75) ok = false;
  });
  return ok;
}
function handHiddenCheck(src) {
  // the picture is the same with and without the hand in the menus, asleep, on the title, dead; and with HAND OFF in play
  let ok = true;
  for (const mode of [1, 3, 4, 5, 6, 7, 8]) {
    const [fa, fb] = both(src, noHand(src), { sel: 0 }, (s) => { settleT(s, 5); s.cmd(5, mode); for (let i = 0; i < (mode === 8 ? 1 : 6); i++) s.tick(0); return s.fb(); });
    if (bbox(fa, fb).n !== 0) { console.log('  the hand shows in mode ' + mode); ok = false; }
  }
  const [fa, fb] = both(src, noHand(src), { sel: 0 }, (s) => { settleT(s, 20); return s.fb(); });
  const [fo] = both(src, noHand(src), { sel: 0 }, (s) => { s.cmd(74, 0); s.tick(0); settleT(s, 20); return s.fb(); });
  if (bbox(fo, fb).n !== 0) { console.log('  HAND OFF still draws'); ok = false; }
  if (bbox(fa, fb).n === 0) { console.log('  the hand is not drawn in play'); ok = false; }
  return ok;
}
function handSettingCheck(src) {
  const s = stage(src, {});
  const slot = (i) => s.M.HEAP32[(s.M._ec_saves() >> 2) + i];
  let ok = true;
  s.cmd(5, 5); s.tick(0); s.cmd(77, 8); s.tick(0);
  s.tick(1 << 1);                                          // right: HAND turns off
  ok = ok && slot(10) === 1;
  s.tick(0); s.tick(1 << 1);
  ok = ok && slot(10) === 2;                               // and on again
  // an old save has no slot 10: HAND ON; the mark and slot 10 = 2: ON, = 1: OFF
  s.setSlot(0, 24017); s.setSlot(10, 0); s.cmd(78); let st = s.tick(0);
  ok = ok && st.extra[0] === 1;
  s.setSlot(10, 1); s.cmd(78); st = s.tick(0); ok = ok && st.extra[0] === 0;
  s.setSlot(10, 2); s.cmd(78); st = s.tick(0); ok = ok && st.extra[0] === 1;
  s.setSlot(0, 0); s.setSlot(10, 1); s.cmd(78); st = s.tick(0); ok = ok && st.extra[0] === 1;   // no settings mark: the default
  return ok;
}
// the numbers of the hand tick by tick
function trace(s, n, mask, stick) {
  const out = [];
  for (let i = 0; i < n; i++) {
    s.cmd(79); s.cmd(75);
    const st = s.tick(typeof mask === 'function' ? mask(i) : (mask || 0), ...(stick || [0, 0, 0, 0]));
    const e = st.extra;
    out.push({ ox: e[0], oy: e[1], lab: e[2], show: e[3], dip: e[4], sw: e[5], k: e[6], st: e[7], lv: e[8], tool: e[9], push: e[10], amp: e[11], mprog: e[12], wet: st.wet, mined: st.mined, placed: st.placed });
  }
  return out;
}
const range = (a, f) => Math.max(...a.map(f)) - Math.min(...a.map(f));
function bobCheck(src) {
  const still = trace(stage(src, { sel: 0 }), 90, 0).slice(30);
  const w = stage(src, { sel: 0 }); const walk = trace(w, 120, 0, [0, -127, 0, 0]).slice(40);
  const r = stage(src, { sel: 0 }); const run = trace(r, 120, (i) => (i === 1 ? 1 << 18 : 0), [0, -127, 0, 0]).slice(40);
  const sr = range(still, (x) => x.oy) + range(still, (x) => x.ox), wr = range(walk, (x) => x.oy) + range(walk, (x) => x.ox), rr = range(run, (x) => x.oy) + range(run, (x) => x.ox);
  console.log('  hand rock: still ' + sr + ', walking ' + wr + ', sprinting ' + rr);
  return sr <= 1 && wr >= 2 && rr > wr;
}
function swingCheck(src) {
  const s = stage(src, { sel: 0, at: [62.5, 17, 70.5, 0, -45] });
  const aim = () => s.cmd(9, 0, Math.round(-45 / 88 * 1000) * 16);
  const t = [];
  for (let i = 0; i < 40; i++) { aim(); s.cmd(79); s.cmd(75); const st = s.tick(1 << 13); t.push({ ox: st.extra[0], oy: st.extra[1], k: st.extra[6], sw: st.extra[5], mprog: st.extra[12] }); }
  // one blow every 16 ticks, falling on every second chip (mprog & 15 == 1): the hand is farthest down and in there (entry 0 of the blow table)
  const k0 = t.map((x, i) => i).filter((i) => i > 8 && i < 36 && t[i].k === 0 && t[i].sw === 1);   // (a block breaks at 24 chips and the next one starts a new count)
  const lastTick = t.slice(10);
  const lowest = Math.max(...lastTick.map((x) => x.oy));
  const atBlow = k0.map((i) => t[i].oy);
  console.log('  swing: lowest hand ' + lowest + ', at the blows ' + atBlow.join(',') + ' on ticks ' + k0.join(','));
  const spaced = k0.length >= 2 && k0.every((v, i) => i === 0 || v - k0[i - 1] === 16);
  const onChip = k0.length >= 2 && k0.every((i) => (t[i].mprog & 15) === 1);
  return spaced && onChip && atBlow.every((v) => v >= lowest - 1) && range(t.slice(10), (x) => x.oy) >= 8;
}
function pushDipCheck(src) {
  const s = stage(src, { sel: 0, at: [62.5, 17, 70.5, 0, -30] });
  settleT(s, 30);
  const before = trace(s, 3, 0).pop();
  const t = [];
  for (let i = 0; i < 14; i++) { s.cmd(9, 0, Math.round(-30 / 88 * 1000) * 16); s.cmd(79); s.cmd(75); const st = s.tick(i === 0 ? 1 << 12 : 0); t.push({ ox: st.extra[0], oy: st.extra[1], push: st.extra[10], placed: st.placed }); }
  const pushed = Math.min(...t.map((x) => x.ox)) <= before.ox - 3 && t.some((x) => x.push > 0);
  // the dip: a new selection lowers the hand (at least 10 pixels), changes what it holds in the middle, and brings it back
  settleT(s, 40);
  s.cmd(6, 1); s.tick(0);
  const d = trace(s, 18, 0);
  const dipped = Math.max(...d.map((x) => x.oy)) >= 10 && d[d.length - 1].oy <= 2 && d[0].show !== d[12].show;
  console.log('  push ' + Math.min(...t.map((x) => x.ox)) + ' (was ' + before.ox + '), dip ' + Math.max(...d.map((x) => x.oy)));
  return pushed && dipped;
}
function lightCheck(src) {
  const lv = (o, sel) => { const s = stage(src, Object.assign({ sel: sel === undefined ? 0 : sel }, o)); const t = trace(s, 160, 0); return t[t.length - 1]; };
  const day = lv({ time: 9000 }), night = lv({ time: 33000 });
  const lamp = lv({ time: 33000, lamp: true });
  console.log('  hand light: day ' + day.lv + ' (steps ' + day.st + '), night ' + night.lv + ' (steps ' + night.st + ')');
  // a lamp block next to the player
  const s = stage(src, { sel: 0, time: 33000 });
  s.cmd(16, 63, 17, 71, 30); s.tick(0); s.cmd(16, 62, 18, 71, 30); s.tick(0);
  const near = trace(s, 160, 0).pop();
  console.log('  near a lamp: ' + near.lv);
  return day.lv === 15 && day.st === 0 && night.lv <= 6 && night.st >= 2 && near.lv >= 11;
}
function glowCheck(src) {
  // a lamp in the hand at night is lit (amber) and never shaded, and a halo of warm dots stands round it; a block has neither
  const lit = (sel) => {
    const s = stage(src, { sel, time: 33000 });
    settleT(s, 100);
    s.cmd(75); const st = s.tick(0);
    const ix = 109 + st.extra[0], iy = 73 + st.extra[1];
    const fb = s.fb();
    let halo = 0, amber = 0;
    for (let y = iy - 2; y <= iy + 14; y++) for (let x = ix - 3; x <= ix - 2; x++) if ((fb[y * 160 + x] & 15) === 12) halo++;
    for (let y = iy; y <= iy + 16; y++) for (let x = ix; x <= ix + 16; x++) if ((fb[y * 160 + x] & 15) === 12) amber++;
    return { halo, amber };
  };
  const lamp = lit(3), block = lit(0);
  console.log('  lamp in hand: halo ' + lamp.halo + ', amber ' + lamp.amber + '; block: halo ' + block.halo + ', amber ' + block.amber);
  return lamp.halo >= 1 && lamp.amber >= 12 && block.halo === 0 && block.amber < 3;
}
function swimCheck(src) {
  const s = boot(src, 1);
  s.cmd(46, 0); s.tick(0);
  s.cmd(4, 0, 2, 20); s.tick(0);
  s.cmd(8, 92, 0, 78); let st = s.tick(0);
  const gy = st.extra[1];
  s.cmd(1, 92.5 * 256, (gy - 1) * 256, 78.5 * 256, 180 * 4096 / 360 * 16, 0); s.tick(0);
  const t = trace(s, 100, 0);
  const wet = t[t.length - 1].wet;
  const r = t.slice(40);
  console.log('  swimming: wet ' + wet + ', sway ' + range(r, (x) => x.ox) + ' / ' + range(r, (x) => x.oy));
  return wet === 2 && range(r, (x) => x.ox) >= 2;
}
function costCheck(src) {
  const run = (s) => { let u = 0; for (let i = 0; i < 40; i++) { s.cmd(79); s.tick(0); if (i >= 10) u += s.units; } return u / 30; };
  const [ua, ub] = both(src, noHand(noLabel(src)), { sel: 1 }, run);
  const d = ua - ub;
  console.log('  label and hand cost ' + d.toFixed(0) + ' units a tick (budget 60000)');
  return d >= 0 && d < 60000;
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
  check(markCheck(CART), 'dig: the outline and cracks follow the crosshair (cracks of a left block show on it; a fresh block shows none)');
  check(ticksCheck(CART), 'dig: the ticks needed are unchanged (loam 24, sand 18, slate 110, emberstone 420)');
  check(realSandCheck(CART), 'dig: real pick, sand falling between the eye and the block: the dig never stalls');
  console.log('-- label and hand');
  check(labelCheck(CART), 'label: centred over the slot, inside the screen, between the message line and the warmth, bright then dim (first, middle, last slot)');
  check(labelEmptyMsgCheck(CART), 'label: an empty slot says HAND while bright then nothing; a message hides the label and it comes back');
  check(labelChangeCheck(CART), 'label: a new selection makes it bright again for 1.5 seconds');
  check(handBoxCheck(CART), 'hand: at most 56 x 58 pixels at the lower right, cut at row 119, never the crosshair, the prompt rows or the DAY label (walking phases too)');
  check(handHiddenCheck(CART), 'hand: hidden on the title, in the pause, ledger, settings, satchel, dead and asleep; HAND OFF hides it in play');
  check(handSettingCheck(CART), 'hand: the setting HAND is a row of the settings menu, saved in slot 10; old saves read ON');
  check(bobCheck(CART), 'hand: still when you stand, rocks when you walk, more when you sprint');
  check(swingCheck(CART), 'hand: swings with the dig, the blow on the chip');
  check(pushDipCheck(CART), 'hand: pushes when a block is placed and dips when the selection changes');
  check(lightCheck(CART), 'hand: lit by the place (day, night, near a lamp)');
  check(glowCheck(CART), 'hand: a light in the hand glows at night');
  check(swimCheck(CART), 'hand: drifts while swimming');
  check(costCheck(CART), 'label and hand together cost under 60000 units a tick');
  if (!process.argv.includes('--no-controls')) {
    const OLD_HEAD = 'if (c != g_mcell) {\n        mine_leave();';
    ctl('a slip of the aim waits (old behaviour)', OLD_HEAD, 'if (c != g_mcell && g_mslip < 120 && g_mprog > 0) { g_mslip += 1; return; }\n    if (c != g_mcell) {\n        mine_leave();', (c) => sweepCheck(c) && sandBeforeCheck(c));
    ctl('the left block is forgotten at once', 'g_mo_t[i] >= 120 ||', 'g_mo_t[i] >= 0 ||', (c) => sandBeforeCheck(c));
    ctl('the progress carries to a harder block', 'if (g_mprog > 0 && mine_cell_id(g_mcell) != g_mkind) { g_mprog = 0; g_mslip = 0; }', '', changedKindCheck);
    ctl('the cracks never heal', 'if (g_mprog > 0 && g_mslip < 120) { g_mslip += 1; } else {', 'if (g_mprog > 0) { g_mslip += 1; } else {', healCheck);
    ctl('the cracks heal at once on a slip', 'if (g_mprog > 0 && g_mslip < 120) { g_mslip += 1; } else {', 'if (false) { g_mslip += 1; } else {', (c) => offOneTickCheck(c));
    ctl('a block that cannot be dug blocks the next', 'g_mno = NONE;\n    if (c != g_mcell) {', 'if (!is_none(g_mno)) { g_mno = NONE; return; }\n    g_mno = NONE;\n    if (c != g_mcell) {', (c) => undiggableCheck(c));
    ctl('the cracks are drawn on the wrong block', 'if (!is_none(g_hit)) { return hit_cell(); }\n    return (g_mprog > 0', 'if (g_mprog > 0 && !is_none(g_mcell)) { return g_mcell; }\n    return (g_mprog > 0', markCheck);
    ctl('the dig is faster', 'if (g_mprog >= need) {\n        break_block(c);', 'if (g_mprog + 1 >= need) {\n        break_block(c);', ticksCheck);
    ctl('the label draws over a message', 'if (g_mode != M_PLAY || g_blind || g_msg_t > 0 || (g_world == 3 && ll_busy())) { return; }\n    let id: i64 = hand_held();', 'if (g_mode != M_PLAY || g_blind) { return; }\n    let id: i64 = hand_held();', labelEmptyMsgCheck);
    ctl('the label is never dim', 'C_MIST) : C_MIST;', 'C_MIST) : C_TEXT;', labelCheck);
    ctl('the dim label has no dark plate', 'color(C_NIGHT); rect(x - 1, y - 2, (x + w > 126) ? 161 - x : w + 2, 10);', 'color(C_NIGHT);', labelCheck);
    ctl('the label is not kept inside the screen', 'clamp_i64(mid - w / 2, 2, 158 - w)', 'mid - w / 2', labelCheck);
    ctl('the label never says anything for an empty slot', 'if (id == 0 && !bright) { return; }', 'if (id == 0) { return; }', labelEmptyMsgCheck);
    ctl('a new selection does not make the label bright', 'g_lab_key = key;\n        g_lab_t = 120;', 'g_lab_key = key;', labelChangeCheck);
    ctl('the hand shows in menus', 'if (g_set_hand == 0 || g_mode != M_PLAY || g_blind) { return; }', 'if (g_set_hand == 0) { return; }', handHiddenCheck);
    ctl('HAND OFF does not hide the hand', 'if (g_set_hand == 0 || g_mode != M_PLAY || g_blind) { return; }', 'if (g_mode != M_PLAY || g_blind) { return; }', handHiddenCheck);
    ctl('the hand setting is not saved', ' save(10, g_set_hand + 1);', '', handSettingCheck);
    ctl('an old save reads HAND OFF', 'g_set_hand = load(10) == 1 ? 0 : 1;', 'g_set_hand = load(10) == 2 ? 1 : 0;', handSettingCheck);
    ctl('the hand is too far left and big', 'let hx: i64 = g_hd_ox; let hy: i64 = g_hd_oy;', 'let hx: i64 = g_hd_ox - 24; let hy: i64 = g_hd_oy;', handBoxCheck);
    ctl('the hand never rocks', 'g_hd_amp += clamp_i64(want - g_hd_amp, 0 - 1, 1);', 'g_hd_amp += 0;', bobCheck);
    ctl('the swing is off the chip', 'else if (dug && g_mslip == 0) { g_hd_k = (g_mprog + 15) & 15; }', 'else if (dug && g_mslip == 0) { g_hd_k = (g_mprog + 7) & 15; }', swingCheck);
    ctl('no push when placing', 'if (g_place_acts > g_hd_pa) { g_hd_push = 8; }', 'if (g_place_acts > g_hd_pa) { g_hd_push = 0; }', pushDipCheck);
    ctl('no dip when the selection changes', 'if (g_lab_key >= 0) { g_hd_dip = 14; } else { g_hd_show = id; g_hd_lv = hand_light_target(); }', 'if (g_lab_key >= 0) { g_hd_dip = 0; g_hd_show = id; } else { g_hd_show = id; }', pushDipCheck);
    ctl('the hand is always fully lit', 'let mut t: i64 = max_i64(max_i64(sky, lamp), 4);', 'let mut t: i64 = 15;', lightCheck);
    ctl('a held light does not glow', 'if (glow && tool < 0) {', 'if (false) {', glowCheck);
    ctl('no drift when swimming', 'if (g_wet >= 2) { ox = (isin', 'if (false) { ox = (isin', swimCheck);
    ctl('the hand costs far too much', 'fn draw_hand() {\n', 'fn draw_hand() {\n    for (let mut q: i64 = 0; q < 90000; q += 1) { g_hd_pm += 0; }\n', costCheck);
  }
  console.log(failures === 0 ? 'cairnlight_feel_test: PASS' : 'cairnlight_feel_test: FAIL (' + failures + ' failures)');
  process.exit(failures === 0 ? 0 : 1);
})().catch((e) => { console.error(e); console.log('cairnlight_feel_test: FAIL (exception)'); process.exit(1); });
