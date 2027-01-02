// interp_stats_web.cjs MODULE.js OUTDIR [TICKS]: the counts of tools/perf/interp_stats.py from the web module instead of console_run.
//
// MODULE.js is ember_console.js (or ember_console_js.js) built with -DCMAKE_CXX_FLAGS=-DEMBER_INTERP_STATS=1. Each cart of console/carts is played
// exactly as `console_run --ticks TICKS --input "$(cat tools/perf/input.txt)"` plays it, so the files of both must be equal, line by line:
// the decoder makes the same instructions on both.
'use strict';
const fs = require('fs'), path = require('path');
const [, , mod, out, ticks = '900'] = process.argv;
if (!out) { console.error('usage: node interp_stats_web.cjs MODULE.js OUTDIR [TICKS]'); process.exit(2); }
const carts = path.join(__dirname, '..', '..', 'console', 'carts');
const keys = new Map(fs.readFileSync(path.join(__dirname, 'input.txt'), 'latin1').trim().split(',').map(x => x.split(':').map(Number)));
(async () => {
  fs.mkdirSync(out, { recursive: true });
  for (const f of fs.readdirSync(carts).filter(x => x.endsWith('.ember')).sort()) {
    const M = await require(path.resolve(mod))();   // (a module of its own: the counts are those of everything that ran in it)
    if (!M._ember_interp_stats_report) { console.error('no counts: was this module built with -DEMBER_INTERP_STATS=1 ?'); process.exit(2); }
    const src = fs.readFileSync(path.join(carts, f));
    M._ec_set_seed(12648430);   // console_run's
    M._ec_set_backend(1);
    M.HEAPU8.set(src, M._ec_src_buffer(src.length));
    const rc = M._ec_load(src.length, 0);
    for (let t = 1, mask = 0; t <= +ticks; t++) { if (keys.has(t)) mask = keys.get(t); M._ec_tick_ex(mask, 0, 0, 0, 0); }
    M._ec_framebuffer();        // (console_run reads the last picture, which draws it)
    fs.writeFileSync(path.join(out, f.slice(0, -6) + '.txt'), M.UTF8ToString(M._ember_interp_stats_report()));
    console.log(f.slice(0, -6).padEnd(15), rc);
  }
})();
