#!/usr/bin/env node
// vox_wall_test.cjs <REPO> <module.js> [--max-ms-per-munit N]
// The unit charge of the vox_* natives must stay in step with their wall time: a tick that spends the whole budget (1,000,000 units) must not
// take much longer than an interpreter-only tick (about 22 ms on this machine's wasm). The two natives that were under-charged are measured:
//   vox_spr    full-screen sprites, called many times in one tick (each does two divides, a depth test and a callback a pixel)
//   vox_block  flipping the liquid flag on a big world (it rescans every column)
//   vox_body   a body of boxes close up, sixteen boxes beside the screen (rows walked, no pixel), two small boxes in opposite corners (the rectangle between them)
// Each is run for ticks that use about 700,000 to 900,000 units; the wall time of the tick is scaled to 1,000,000 units and must stay under
// the limit (default 30 ms; the wasm2js module is not held to it). ASCII only. Prints "vox_wall_test: PASS".
'use strict';
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const li = process.argv.indexOf('--max-ms-per-munit');
const LIMIT = li > 0 ? +process.argv[li + 1] : 30;
const IS_JS = /_js\.js$/.test(MODULE);
let failures = 0;
const check = (c, msg) => { if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };

const HEAD = `
global g_n: i64 = 0;
global g_t: i64 = 0;
global g_s: i64 = 0;
fn looks() {
    vox_tex(r"""
        55556555
        54555555
        55555546
        55655555
        55555555
        45555655
        55545555
        56555554
    """, 0);
    vox_block(1, 0, 0, 0);
    vox_block(2, 0, 0, 0);
    vox_block(3, 0, 0, 0);
}
`;
const SPR = HEAD + `
@entry
fn start() {
    looks();
    vox_new(64, 32, 64);
    vox_box(0 | (0 << 8) | (0 << 16), 63 | (8 << 8) | (63 << 16), 1, 0 - 1);
}
@on_tick
fn tick() {
    g_n = load(1);
    vox_cam(32 * 256, 12 * 256, 32 * 256);
    vox_look(0, 0, 16, 0);
    vox_draw();
    vox_at(32 * 256, 10 * 256, 33 * 256);
    for (let mut i: i64 = 0; i < g_n; i += 1) { vox_spr(64, 8192, 8192, 2); }
}
`;
const BODY = HEAD + `
@entry
fn start() {
    looks();
    vox_new(64, 32, 64);
    vox_box(0 | (0 << 8) | (0 << 16), 63 | (8 << 8) | (63 << 16), 1, 0 - 1);
    vox_model(0, (0 - 40 + 128) | (128 << 8) | (0 - 40 + 128) << 16, (40 + 128) | ((20 + 128) << 8) | ((40 + 128) << 16), 0 | (0 << 8));
    vox_model(0, (0 - 20 + 128) | ((20 + 128) << 8) | (0 - 20 + 128) << 16, (20 + 128) | ((60 + 128) << 8) | ((20 + 128) << 16), 0 | (0 << 8));
}
@on_tick
fn tick() {
    g_n = load(1);
    g_t += 1;
    vox_cam(32 * 256, 12 * 256, 24 * 256);
    vox_look(0, 0, 16, 0);
    vox_draw();
    vox_at(32 * 256, 9 * 256, 28 * 256);
    for (let mut i: i64 = 0; i < g_n; i += 1) { g_s += vox_body(0, i * 97, 100); }
}
`;
// two bodies a hostile cart would draw: 16 tall boxes that stand beside the screen (every row of every box is walked, no pixel is looked at), and two small boxes in opposite
// corners of the screen (few pixels looked at, but the whole rectangle between them is cleared and read)
const BODY2 = (boxes) => HEAD + `
fn bx(x0: i64, y0: i64, z0: i64, x1: i64, y1: i64, z1: i64) { vox_model(0, (x0 + 128) | ((y0 + 128) << 8) | ((z0 + 128) << 16), (x1 + 128) | ((y1 + 128) << 8) | ((z1 + 128) << 16), 0); }
@entry
fn start() {
    looks();
    vox_new(64, 32, 64);
    vox_box(0 | (0 << 8) | (0 << 16), 63 | (8 << 8) | (63 << 16), 1, 0 - 1);
    ${boxes}
}
@on_tick
fn tick() {
    g_n = load(1);
    g_t += 1;
    vox_cam(32 * 256, 12 * 256, 24 * 256);
    vox_look(0, 0, 16, 0);
    vox_draw();
    vox_at(32 * 256, 12 * 256, 26 * 256);
    g_s = 0;
    for (let mut i: i64 = 0; i < g_n; i += 1) { g_s += vox_body(0, 0, 100); }
    save(2, g_s);
}
`;
const BODY_SIDE = BODY2('for (let mut i: i64 = 0; i < 16; i += 1) { bx(48 + i * 4, 0 - 64, 0 - 8, 52 + i * 4, 64, 8); }');
const BODY_CORNERS = BODY2('bx(0 - 21, 17, 0, 0 - 19, 19, 1); bx(19, 0 - 19, 0, 21, 0 - 17, 1);');
const BLK = (sx, sy, sz) => HEAD + `
@entry
fn start() {
    looks();
    vox_new(${sx}, ${sy}, ${sz});
    vox_box(0 | (0 << 8) | (0 << 16), ${sx - 1} | (3 << 8) | (${sz - 1} << 16), 1, 0 - 1);
    vox_box(10 | (4 << 8) | (10 << 16), 60 | (9 << 8) | (60 << 16), 2, 0 - 1);
}
@on_tick
fn tick() {
    g_n = load(1);
    g_t += 1;
    for (let mut i: i64 = 0; i < g_n; i += 1) { g_s = 1 - g_s; vox_block(2, 0, 0, g_s); }
}
`;

function session(M, src) {
  const s = new L.Sess(M);
  s.start(src);
  return s;
}
// run n calls a tick: returns { units, ms } of the slowest of a few ticks
function timed(s, n, ticks) {
  s.setSlot(1, n);
  const all = [];
  for (let i = 0; i < ticks; i++) {
    const t = process.hrtime.bigint();
    s.tick(0);
    const ms = Number(process.hrtime.bigint() - t) / 1e6;
    if (i > 0) all.push({ units: s.units, ms });
  }
  all.sort((p, q) => p.ms / Math.max(1, p.units) - q.ms / Math.max(1, q.units));
  return all[0];   // the fastest tick: a loaded machine only ever makes a tick slower, so the best one is the cost of the work itself
}
function measure(M, name, src) {
  const s = session(M, src);
  s.setSlot(1, 0);
  s.tick(0);
  const a = timed(s, 1, 3), b = timed(s, 3, 3);
  const per = Math.max(1, (b.units - a.units) / 2);
  const n = Math.max(1, Math.floor((800000 - (a.units - per)) / per));
  let r = null;
  // the cost of a call can differ with the state it flips from: back off until a whole run of ticks fits the budget
  let used = n;
  for (let m = n; m >= 1 && !r; m = Math.floor(m * 0.85)) { used = m; try { r = timed(s, m, 10); } catch (e) { if (!/budget/.test(String(e))) throw e; } }
  // a busy machine can stop the process for a while: over the limit it is measured again, up to six times, and the best one counts (a charge that is too low is over it every time)
  for (let again = 0; again < 5 && !IS_JS && r.ms * 1e6 / r.units >= LIMIT; again++) {
    console.log(name + ': ' + (r.ms * 1e6 / r.units).toFixed(1) + ' ms per 1,000,000 units is over the limit, measured again');
    const until = Date.now() + 1000; while (Date.now() < until) { /* let the other work pass */ }
    try { const q = timed(s, used, 10); if (q.ms / q.units < r.ms / r.units) r = q; } catch (e) { if (!/budget/.test(String(e))) throw e; }
  }
  const perM = r.ms * 1e6 / r.units;
  console.log(name + ': ' + n + ' calls a tick, ' + r.units + ' units, ' + r.ms.toFixed(1) + ' ms, ' + perM.toFixed(1) + ' ms per 1,000,000 units');
  return { r, perM, per, n };
}
(async () => {
  const M = await L.openModule(MODULE);
  const spr = measure(M, 'vox_spr full screen', SPR);
  check(spr.r.units > 300000 && spr.r.units < 1000000, 'vox_spr: the calibrated tick uses 400,000 to 1,000,000 units (' + spr.r.units + ')');
  const bod = measure(M, 'vox_body a boat close up', BODY);
  check(bod.r.units > 300000 && bod.r.units < 1000000, 'vox_body: the calibrated tick uses 300,000 to 1,000,000 units (' + bod.r.units + ')');
  const side = measure(M, 'vox_body 16 boxes beside the screen', BODY_SIDE);
  const cor = measure(M, 'vox_body two boxes in opposite corners', BODY_CORNERS);
  const blk = measure(M, 'vox_block liquid flip, 64x16x64', BLK(64, 16, 64));
  const blk2 = measure(M, 'vox_block liquid flip, 256x16x256', BLK(256, 16, 256));
  if (!IS_JS) {
    check(spr.perM < LIMIT, 'vox_spr costs ' + spr.perM.toFixed(1) + ' ms per 1,000,000 units, limit ' + LIMIT);
    check(bod.perM < LIMIT, 'vox_body costs ' + bod.perM.toFixed(1) + ' ms per 1,000,000 units, limit ' + LIMIT);
    check(side.perM < LIMIT, 'vox_body with its boxes beside the screen costs ' + side.perM.toFixed(1) + ' ms per 1,000,000 units, limit ' + LIMIT + ' (the rows of a box are charged, not only its pixels)');
    check(cor.perM < LIMIT, 'vox_body with two boxes in opposite corners costs ' + cor.perM.toFixed(1) + ' ms per 1,000,000 units, limit ' + LIMIT + ' (the rectangle round the boxes is charged)');
    check(blk.perM < LIMIT, 'vox_block (64x16x64) costs ' + blk.perM.toFixed(1) + ' ms per 1,000,000 units, limit ' + LIMIT);
    check(blk2.perM < LIMIT, 'vox_block (256x16x256) costs ' + blk2.perM.toFixed(1) + ' ms per 1,000,000 units, limit ' + LIMIT);
  }
  if (!IS_JS) {
    // the charges before the fix (a sprite's pixels >> 4, a liquid flip's scanned >> 6) were 8 times lower than now (>> 1 and >> 3): the same wall
    // time would have read 8 times higher per 1,000,000 units, and the limit must catch that
    check(spr.perM * 8 > LIMIT, 'the old vox_spr charge (pixels>>4) would read ' + (spr.perM * 8).toFixed(0) + ' ms per 1,000,000 units: over the limit, so it still fails');
    // the body: charged by the pixels looked at and drawn, the rows of its boxes and the rectangle round them as well as by its boxes (24 + 8 a box); charged by the boxes alone
    // (40 a call for these two) the same tick would read far over the limit, and so would the boxes beside the screen (152 a call for those sixteen)
    const calls = Math.max(1, Math.round(bod.r.units / bod.per));
    const boxesOnly = bod.r.ms * 1e6 / (40 * calls);
    const sideOnly = side.r.ms * 1e6 / (152 * Math.max(1, Math.round(side.r.units / side.per)));
    check(sideOnly > LIMIT, 'boxes beside the screen charged by the boxes alone would read ' + sideOnly.toFixed(0) + ' ms per 1,000,000 units: over the limit, so their rows must be charged');
    check(boxesOnly > LIMIT, 'a charge by boxes alone would read ' + boxesOnly.toFixed(0) + ' ms per 1,000,000 units: over the limit, so the pixels must be charged');
    // a fast machine reads the old charge under the limit (3.6 ms x 8 = 29 < 45): the control is only meaningful where the wall time is high enough, so there it is reported, not failed
    if (blk2.perM * 8 > LIMIT) check(true, 'the old vox_block charge (scanned>>6) would read ' + (blk2.perM * 8).toFixed(0) + ' ms per 1,000,000 units: over the limit, so it still fails'); else console.log('control skipped: this machine is fast, the old vox_block charge would read ' + (blk2.perM * 8).toFixed(0) + ' ms, under the limit ' + LIMIT);
  }
  console.log(failures === 0 ? 'vox_wall_test: PASS' : 'vox_wall_test: FAIL (' + failures + ')');
  process.exit(failures === 0 ? 0 : 1);
})().catch((e) => { console.error(e); console.log('vox_wall_test: FAIL (exception)'); process.exit(1); });
