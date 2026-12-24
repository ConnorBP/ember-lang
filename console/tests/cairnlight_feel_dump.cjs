#!/usr/bin/env node
// cairnlight_feel_dump.cjs <REPO> <module.js> <OUT_DIR> [story,...]   (GPU_PATH=1 for the shader renderer's code path)
// Frame by frame stories of the feel of CAIRNLIGHT for the GIFs (tools/display/cairnlight_look.py turns the .frame files into pictures):
//   dig_sand   the button held on a loam block with a column of sand above it: each time a block breaks the sand above falls into the hole and
//              the dig goes on at once on the new block, six times, while sand bodies fall through the view
//   dig_sweep  the button held while the crosshair is turned slowly across the ground: digging goes on at once on each block
//   dig_off    the crosshair goes off the block for a second and back: the cracks stay and the dig goes on where it was
// Same .frame format as cairnlight_look_dump.cjs. Writes only into OUT_DIR. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const OUT = path.resolve(process.argv[4] || '.');
const ONLY = process.argv[5] ? process.argv[5].split(',') : null;
const R2 = 1 << 13;
function frame(M) {
  const g = (p, n) => Buffer.from(M.HEAPU8.slice(p, p + n));
  return Buffer.concat([g(M._ec_framebuffer(), 23040), g(M._ec_light_plane(), 23040), g(M._ec_display(), 3), g(M._ec_palette_rgba(), 64), g(M._ec_palette_glow(), 32)]);
}
async function session(world, patch) {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  s.start(L.instrument(patch ? patch(L.cartSource(REPO)) : L.cartSource(REPO), world));
  let st = s.tick(0);
  while (st.mode === 0) st = s.tick(0);
  s.cmd(2); s.tick(0); s.cmd(46, 0); s.tick(0); s.cmd(47, 2); s.tick(0);
  return s;
}
const place = (s, x, y, z, yaw, pitch) => { s.cmd(1, Math.round(x * 256), Math.round(y * 256), Math.round(z * 256), Math.round(yaw * 4096 / 360) * 16, Math.round(pitch * 1000 / 88) * 16); s.tick(0); };
const STORIES = {
  // the four tools as the hand shows them (the cart is patched in memory to take the tool from a save slot): pick, spade, hatchet, blade, at three tiers
  async tools(name) {
    const patch = (src) => { const a = 'g_hd_tool = hand_tool_now();'; if (!src.includes(a)) throw new Error('hand_tool_now call not found'); return src.replace(a, 'g_hd_tool = load(61) - 1; if (load(62) > 0) { g_tool[0] = load(62); g_tool[1] = load(62); g_tool[2] = load(62); g_tool[3] = load(62); }'); };
    const s = await session(1, patch);
    s.cmd(8, 62, 0, 70); const gy = s.tick(0).extra[1];
    place(s, 62.5, gy + 1, 70.5, 0, 4);
    const out = [];
    for (const tier of [1, 2, 3]) for (let k = 0; k < 4; k++) { s.setSlot(61, k + 1); s.setSlot(62, tier); for (let i = 0; i < 3; i++) s.tick(0); out.push(frame(s.M)); }
    return out;
  },
  async dig_sand(name) {
    const s = await session(1);
    s.cmd(8, 62, 0, 73); const gy = s.tick(0).extra[1];
    place(s, 62.5, gy + 1 - 0.0, 70.5, 0, 0);
    s.cmd(16, 62, gy + 1, 73, 2); s.tick(0);
    for (let k = 0; k < 6; k++) { s.cmd(16, 62, gy + 2 + k, 73, 4); s.tick(0); }
    for (let i = 0; i < 6; i++) s.tick(0);
    const out = [];
    for (let i = 0; i < 170; i++) { s.cmd(9, 0, 0); const st = s.tick(R2); out.push(frame(s.M)); }
    return out;
  },
  async dig_sweep(name) {
    const s = await session(1);
    s.cmd(8, 62, 0, 70); const gy = s.tick(0).extra[1];
    place(s, 62.5, gy + 1, 70.5, 0, -45);
    for (let i = 0; i < 6; i++) s.tick(0);
    const out = [];
    for (let i = 0; i < 130; i++) { s.cmd(9, Math.round((i * 7 - 450) * 16), Math.round(-0.5 * 1000 * 16)); s.tick(R2); out.push(frame(s.M)); }
    return out;
  },
  async dig_off(name) {
    const s = await session(1);
    s.cmd(8, 62, 0, 70); const gy = s.tick(0).extra[1];
    place(s, 62.5, gy + 1, 70.5, 0, -45);
    for (let i = 0; i < 6; i++) s.tick(0);
    const out = [];
    for (let i = 0; i < 120; i++) { s.cmd(9, 0, i >= 25 && i < 85 ? 0 : Math.round(-0.5 * 1000 * 16)); s.tick(R2); out.push(frame(s.M)); }
    return out;
  },
};
(async () => {
  fs.mkdirSync(OUT, { recursive: true });
  for (const name of Object.keys(STORIES)) {
    if (ONLY && !ONLY.includes(name)) continue;
    const frames = await STORIES[name](name);
    frames.forEach((f, i) => fs.writeFileSync(path.join(OUT, name + '_' + String(i).padStart(3, '0') + '.frame'), f));
    console.log(name, frames.length);
  }
})().catch((e) => { console.error(e); process.exit(1); });
