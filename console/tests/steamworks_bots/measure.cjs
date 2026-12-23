'use strict';
// measure.cjs <repo> <module.js> [--backend auto|interp] [--levels 1-30] [--cart FILE]
// Tick cost of every chamber while its scripted solution plays (ms per tick on this machine and sim units per tick).
// Prints per chamber: ticks, p50/p99/max ms, p50/max units, and the worst tick's number (what the player was doing).
const fs = require('fs'), path = require('path');
const L = require('./lib.cjs');
const SOL = require('./solutions.cjs');
const argv = process.argv.slice(2);
const opt = (n, d) => { const i = argv.indexOf(n); return i >= 0 ? argv[i + 1] : d; };
const pos = argv.filter((a, i) => !a.startsWith('--') && !['--backend', '--levels', '--cart'].includes(argv[i - 1]));
const root = path.resolve(pos[0]), mod = path.resolve(pos[1]);
const backend = opt('--backend', 'auto');
const cart = opt('--cart') ? path.resolve(opt('--cart')) : path.join(root, 'console/carts/steamworks.ember');
const lvs = []; for (const t of opt('--levels', '1-30').split(',')) { const m = /^(\d+)-(\d+)$/.exec(t); if (m) for (let i = +m[1]; i <= +m[2]; i++) lvs.push(i); else lvs.push(+t); }
(async () => {
  const S = await L.open(mod);
  const M = S.M;
  let cartSrc = fs.readFileSync(cart, 'utf8');
  if (argv.includes('--norender')) cartSrc = cartSrc.replace('fn render_world(show_cursor: bool, show_hud: bool) {', 'fn render_world(show_cursor: bool, show_hud: bool) {\n    if (show_cursor || !show_cursor) { return; }');
  const src = L.instrument(cartSrc);
  const canC = typeof M._ec_wasm_step === 'function' && typeof M._ec_set_backend === 'function';
  const rec = [];
  const raw = M._ec_tick;
  M._ec_tick = (m) => { const t0 = process.hrtime.bigint(); const r = raw(m); const dt = Number(process.hrtime.bigint() - t0) / 1e6; rec.push([dt, M._ec_stat(1)]); return r; };
  const pct = (a, p) => a[Math.min(a.length - 1, Math.floor(a.length * p))];
  console.log('module', path.basename(mod), 'backend', backend, 'compiled-capable', canC);
  for (const lv of lvs) {
    if (canC) M._ec_set_backend(backend === 'interp' ? 1 : 0);
    S.boot(src, 7);
    // let the background compile finish (the page does this between ticks)
    if (canC && backend !== 'interp') for (let i = 0; i < 3000; i++) { S.tick(0); const st = M._ec_wasm_step(2); if (st === 2 || st === 3) break; if (i % 2 === 0) await new Promise((r) => setImmediate(r)); }
    else for (let i = 0; i < 5; i++) S.tick(0);
    const be = canC ? M._ec_stat(16) : 0;
    S.enter(lv - 1);
    rec.length = 0;
    const p = new L.Player(S, {});
    try { SOL[lv](p, S); if (!p.won) p.untilWin(900); } catch (e) { console.log('lv', lv, 'script error', e.message); }
    for (let i = 0; i < 300; i++) S.tick(0);
    const ms = rec.map((r) => r[0]).sort((a, b) => a - b), us = rec.map((r) => r[1]).sort((a, b) => a - b);
    let wi = 0; rec.forEach((r, i) => { if (r[0] > rec[wi][0]) wi = i; });
    console.log('lv', String(lv).padStart(2), 'be', be, 'ticks', rec.length, 'ms p50', pct(ms, .5).toFixed(2), 'p99', pct(ms, .99).toFixed(2), 'max', ms[ms.length - 1].toFixed(2), ' units p50', pct(us, .5), 'p99', pct(us, .99), 'max', us[us.length - 1], ' worst@', wi, 'won', p.won);
  }
})().catch((e) => { console.error(e.stack || e); process.exit(1); });
