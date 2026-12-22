#!/usr/bin/env node
// node_probe.cjs <module.js> <cart.ember> <ticks> [budget]
// Block game spike, planner's calibration probe (docs/planning/plan_BLOCK_GAME_SPIKE.md section 2). Loads an Ember
// Pocket web module (web/console/ember_console.js = wasm, ember_console_js.js = wasm2js), sets the tick budget
// (default 200,000,000 so an over-budget renderer still finishes its tick; the console's real budget is 1,000,000),
// loads the cart cold, runs <ticks> ticks with no input and prints per-tick wall time (mean, p50, p99), units
// (mean, max) and the framebuffer FNV-1a. No warm-up lap: the spike harness (plan section 7.2) adds one.
//   PATH=/home/connor/emsdk/node/22.16.0_64bit/bin:$PATH node console/spike/blocks/probe/node_probe.cjs \
//     web/console/ember_console.js console/spike/blocks/probe/dda_naive.ember 10
'use strict';
const fs = require('fs');
const path = require('path');

const [modPath, cartPath, ticksArg, budgetArg] = process.argv.slice(2);
if (!modPath || !cartPath || !ticksArg) {
  console.error('usage: node_probe.cjs <module.js> <cart.ember> <ticks> [budget]');
  process.exit(2);
}
(async () => {
  const exported = require(path.resolve(modPath));
  const factory = exported.default || exported;
  const M = await factory();
  M._ec_set_limits(Number(budgetArg || 200000000), 200000000, 0);
  const bytes = new TextEncoder().encode(fs.readFileSync(cartPath, 'utf8'));
  M.HEAPU8.set(bytes, M._ec_src_buffer(bytes.length));
  const t0 = performance.now();
  const rc = M._ec_load(bytes.length, 1);
  console.log('load rc=' + rc + ' ms=' + (performance.now() - t0).toFixed(1) + ' entry_units=' + M._ec_stat(13));
  if (rc < 0) process.exit(1);
  const n = Number(ticksArg);
  const ms = [];
  let sumU = 0, maxU = 0;
  for (let i = 0; i < n; i++) {
    const a = performance.now();
    const r = M._ec_tick(0);
    ms.push(performance.now() - a);
    if (r !== 0) { console.log('tick ' + (i + 1) + ' rc=' + r + ' (trap or idle)'); break; }
    const u = M._ec_stat(1);
    sumU += u; maxU = Math.max(maxU, u);
  }
  const sorted = ms.slice().sort((x, y) => x - y);
  const pct = (q) => sorted[Math.min(sorted.length - 1, Math.floor(sorted.length * q))];
  const fbp = M._ec_framebuffer();
  let h = 2166136261 >>> 0;
  for (let i = 0; i < 160 * 144; i++) { h ^= M.HEAPU8[fbp + i]; h = Math.imul(h, 16777619) >>> 0; }
  console.log('ticks=' + ms.length + ' mean_ms=' + (ms.reduce((x, y) => x + y, 0) / ms.length).toFixed(2) +
    ' p50_ms=' + pct(0.5).toFixed(2) + ' p99_ms=' + pct(0.99).toFixed(2) +
    ' avg_units=' + Math.round(sumU / ms.length) + ' max_units=' + maxU + ' fnv=' + h.toString(16).padStart(8, '0'));
})();
