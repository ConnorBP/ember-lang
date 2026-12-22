#!/usr/bin/env node
// node_bench.cjs <module.js> <cart.ember> [--ticks N] [--skip S] [--warm] [--budget B] [--hash t,t,...] [--ms-out FILE] [--json]
// Block game spike harness for the web modules (plan_BLOCK_GAME_SPIKE 7.2); grows from probe/node_probe.cjs.
// Loads the module, sets the tick budget (default 1,000,000 = the console's real budget; --budget raises it for a
// whole-frame measurement), loads the cart cold, optionally runs one full warm lap and reloads it cold (--warm), runs
// N ticks with no input and prints per-tick units (mean p50 p99 max) and wall ms (mean p50 p99 max, ticks over 8.3 and
// 16.7), the load and @entry units, the world FNV the cart traces, and the framebuffer FNV at each --hash tick.
//   PATH=/home/connor/emsdk/node/22.16.0_64bit/bin:$PATH node tools/blockspike/node_bench.cjs web/console/ember_console.js cart.ember --ticks 128 --warm
'use strict';
const fs = require('fs');
const path = require('path');
const argv = process.argv.slice(2);
const pos = argv.filter((a, i) => !a.startsWith('--') && !(i > 0 && ['--ticks', '--budget', '--hash', '--skip', '--ms-out'].includes(argv[i - 1])));
const opt = (n, d) => { const i = argv.indexOf(n); return i >= 0 ? argv[i + 1] : d; };
if (pos.length < 2) { console.error('usage: node_bench.cjs <module.js> <cart.ember> [--ticks N] [--skip S] [--warm] [--budget B] [--hash t,t,...] [--json]'); process.exit(2); }
const N = Number(opt('--ticks', 144));
const SKIP = Number(opt('--skip', 0));   // loading ticks of the cart: run but left out of the statistics
const budget = Number(opt('--budget', 1000000));
const hashAt = new Set(String(opt('--hash', '')).split(',').filter(Boolean).map(Number));
(async () => {
  const exported = require(path.resolve(pos[0]));
  const M = await (exported.default || exported)();
  M._ec_set_limits(budget, 10000000, 0);
  const bytes = new TextEncoder().encode(fs.readFileSync(pos[1], 'utf8'));
  const load = () => {
    M.HEAPU8.set(bytes, M._ec_src_buffer(bytes.length));
    const t0 = performance.now();
    const rc = M._ec_load(bytes.length, 1);
    return { rc, ms: performance.now() - t0 };
  };
  const fnv = () => {
    const p = M._ec_framebuffer();
    let h = 2166136261 >>> 0;
    for (let i = 0; i < 160 * 144; i++) { h ^= M.HEAPU8[p + i]; h = Math.imul(h, 16777619) >>> 0; }
    return h.toString(16).padStart(8, '0');
  };
  // --frames: the lines console_run --dump prints at the --hash ticks, light plane included (the parity check of the bt_* carts)
  const frames = argv.includes('--frames') ? [] : null;
  const planeLine = (t) => {
    const d = M._ec_display();
    if (!M.HEAPU8[d + 2]) return;
    const p = M._ec_light_plane();
    let h = 2166136261 >>> 0;
    for (let i = 0; i < 160 * 144; i++) { h ^= M.HEAPU8[p + i]; h = Math.imul(h, 16777619) >>> 0; }
    frames.push('display t=' + t + ' bl=' + M.HEAPU8[d + 1] + ' plane=1 lp_fnv=' + h.toString(16).padStart(8, '0'));
  };
  let l = load();
  if (l.rc < 0) { console.error('load failed rc=' + l.rc); process.exit(1); }
  if (argv.includes('--warm')) {
    for (let i = 0; i < N + SKIP; i++) if (M._ec_tick(0) !== 0) break;
    M._ec_log_clear();
    l = load();
  }
  const log = Buffer.from(M.HEAPU8.subarray(M._ec_log_ptr(), M._ec_log_ptr() + M._ec_log_len())).toString('utf8').trim().replace(/\s+/g, ' ');
  const ms = [], us = [], hashes = [];
  let trap = '';
  for (let i = 1; i <= N + SKIP; i++) {
    const a = performance.now();
    const r = M._ec_tick(0);
    const dt = performance.now() - a;
    if (r !== 0) { trap = 'tick ' + i + ' rc=' + r; break; }
    if (i > SKIP) { ms.push(dt); us.push(M._ec_stat(1)); }
    if (hashAt.has(i)) { hashes.push(i + ':' + fnv()); if (frames) { frames.push('dump t=' + i + ' fnv=' + fnv()); planeLine(i); } }
  }
  if (frames) { console.log(frames.join('\n')); return; }
  const st = (a) => { const s = a.slice().sort((x, y) => x - y); const q = (p) => s[Math.min(s.length - 1, Math.floor(s.length * p))];
    return { mean: a.reduce((x, y) => x + y, 0) / a.length, p50: q(0.5), p99: q(0.99), max: s[s.length - 1] }; };
  const m = st(ms), u = st(us);
  const f = (x, d) => x.toFixed(d);
  const res = { cart: path.basename(pos[1], '.ember'), module: path.basename(pos[0]), ticks: ms.length, trap, load_ms: l.ms, entry_units: M._ec_stat(13),
    units: { mean: Math.round(u.mean), p50: u.p50, p99: u.p99, max: u.max }, ms: { mean: m.mean, p50: m.p50, p99: m.p99, max: m.max },
    over8_3: ms.filter((x) => x > 8.3).length, over16_7: ms.filter((x) => x > 16.7).length, log, hashes, fnv_end: fnv() };
  if (opt('--ms-out', '')) fs.writeFileSync(opt('--ms-out', ''), ms.map((x, i) => (i + 1) + '\t' + us[i] + '\t' + x.toFixed(4)).join('\n') + '\n');   // the format of console_run --units-out
  if (argv.includes('--json')) { console.log(JSON.stringify(res)); return; }
  console.log([res.cart, res.module, 'ticks=' + res.ticks, trap ? 'TRAP ' + trap : 'ok', 'load_ms=' + f(res.load_ms, 1), 'entry_units=' + res.entry_units,
    'units mean/p50/p99/max=' + res.units.mean + '/' + u.p50 + '/' + u.p99 + '/' + u.max,
    'ms mean/p50/p99/max=' + f(m.mean, 3) + '/' + f(m.p50, 3) + '/' + f(m.p99, 3) + '/' + f(m.max, 3),
    'over8.3=' + res.over8_3, 'over16.7=' + res.over16_7, 'world=[' + log + ']', 'fnv=' + res.fnv_end, hashes.length ? 'hashes=' + hashes.join(',') : ''].join('\t'));
})();
