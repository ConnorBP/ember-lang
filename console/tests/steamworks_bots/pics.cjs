'use strict';
// pics.cjs OUTDIR [1,5,13] : plays each chamber's solution through the real game tick (drawing included) and dumps .frame files
// (framebuffer, light plane, display bytes, palette, glow marks) at the start, at the step of highest closed-space pressure and at
// the end, for tools/display/cairnlight_look.py (the display's own pipeline). Files: NN_id_start|peak|end.frame
const fs = require('fs');
const path = require('path');
const { open, playChamber, levels } = require('./chamber.cjs');
const out = path.resolve(process.argv[2]);
const sel = process.argv[3] ? process.argv[3].split(',').map(Number) : levels.map((l, i) => i + 1);
const GIF = process.argv[4] === 'gif';   // GIF: frames every 4 steps from 40 steps before the pressure peak to 60 after: NN_id_gNN.frame
fs.mkdirSync(out, { recursive: true });
(async () => {
  const h = await open({});
  const M = h.Mod;
  const frame = () => Buffer.concat([[M._ec_framebuffer(), 23040], [M._ec_light_plane(), 23040], [M._ec_display(), 3], [M._ec_palette_rgba(), 64], [M._ec_palette_glow(), 32]].map(([p, n]) => Buffer.from(M.HEAPU8.slice(p, p + n))));
  const pressure = () => { M._ec_log_clear(); h.tick(9, 0); return M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len()).split('\n').filter((x) => /^-?\d+$/.test(x)).map(Number)[0]; };
  for (const n of sel) {
    const L = levels[n - 1]; const name = String(n).padStart(2, '0') + '_' + L.id;
    let maxp = -1e9, peak = 30, total = 0;
    playChamber(h, n, L.solution, true, 15, (t) => { const v = pressure(); if (v > maxp) { maxp = v; peak = t; } total = t; });
    const want = { start: 30, peak, end: total }; const frames = {};
    playChamber(h, n, L.solution, true, 15, (t) => { for (const k in want) if (want[k] === t && !frames[k]) { h.tick(31, 0); frames[k] = frame(); } });
    if (!frames.end) { h.tick(31, 0); frames.end = frame(); }
    if (GIF) { let k = 0; playChamber(h, n, L.solution, true, 15, (t) => { if (t >= peak - 40 && t <= peak + 60 && (t - peak) % 4 === 0) { h.tick(31, 0); fs.writeFileSync(path.join(out, name + '_g' + String(k++).padStart(2, '0') + '.frame'), frame()); } }); continue; }
    for (const k in frames) fs.writeFileSync(path.join(out, name + '_' + k + '.frame'), frames[k]);
    console.log(name, 'steps', total, 'peak pressure', (maxp / 16).toFixed(1), 'at', peak, Object.keys(frames).join(','));
  }
})().catch((e) => { console.error(e); process.exit(1); });
