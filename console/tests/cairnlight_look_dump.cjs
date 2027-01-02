#!/usr/bin/env node
// cairnlight_look_dump.cjs <REPO> <module.js> <OUT_DIR> [scene,scene,...]   (WORLD=0|1 picks the scenes of that world; default all that match)
// Dumps the raw frames of the scenes in cairnlight_look_scenes.cjs for tools/display/cairnlight_look.py, which sends them through the
// display's own pipeline (the look, bloom, glow marks and the light plane). One file per scene, <name>.frame: 23040 bytes of palette
// indices, 23040 of the light plane, the 3 display bytes (ec_display: [0], backlight level [1], plane on [2]), 64 bytes of colours
// (ec_palette_rgba), 32 of glow (ec_palette_glow). CART_FILE=path runs another bundled cart (the 'before' pictures), SCENES_FILE=path
// another scene list. Writes only into OUT_DIR. ASCII only.
'use strict';
const fs = require('fs');
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const OUT = path.resolve(process.argv[4] || '.');
const ONLY = process.argv[5] ? process.argv[5].split(',') : null;
const SCENES = require(process.env.SCENES_FILE ? path.resolve(process.env.SCENES_FILE) : './cairnlight_look_scenes.cjs');
const WORLD = process.env.WORLD === undefined ? null : +process.env.WORLD;
(async () => {
  fs.mkdirSync(OUT, { recursive: true });
  for (const world of [1, 0]) {
    if (WORLD !== null && WORLD !== world) continue;
    const list = SCENES.filter((sc) => sc.world === world && (!ONLY || ONLY.includes(sc.name)));
    if (!list.length) continue;
    const M = await L.openModule(MODULE);
    const s = new L.Sess(M);
    s.start(L.instrument(process.env.CART_FILE ? require('./cart_text.cjs').readCartFile(process.env.CART_FILE) : L.cartSource(REPO), world));
    let st = s.tick(0);
    while (st.mode === 0) st = s.tick(0);
    for (const sc of list) {
      if (sc.caps !== undefined) s.M._ec_set_pad_caps(sc.caps);   // what the player holds (pad_caps bits), for the hint pictures
      if (sc.title) {
        for (let i = 0; i < sc.ticks; i++) st = s.tick(0);
      } else {
        s.cmd(2); st = s.tick(0);
        s.cmd(46, sc.hints ? 1 : 0); s.tick(0); s.cmd(47, sc.view !== undefined ? sc.view : (process.env.VIEW !== undefined ? +process.env.VIEW : 2)); s.tick(0); if (process.env.LIGHT !== undefined) { s.cmd(70, +process.env.LIGHT); s.tick(0); }
        let at = sc.at;
        if (at[1] === 'g') { s.cmd(8, Math.floor(at[0]), 0, Math.floor(at[2])); const q = s.tick(0).extra; at = [at[0], q[1] + 1 + (sc.dy || 0), at[2]]; }   // dy: a height above (or, negative, below) the ground, for the eye under water
        s.cmd(1, Math.round(at[0] * 256), Math.round(at[1] * 256), Math.round(at[2] * 256), Math.round(sc.yaw * 4096 / 360) * 16, Math.round(sc.pitch * 1000 / 88) * 16); st = s.tick(0);
        if (sc.time !== undefined) { s.cmd(3, sc.time); s.tick(0); }
        (sc.crit || []).forEach((c) => { s.cmd(22, c[0], c[1], c[2], c[3]); s.tick(0); });
        // `put`: [dx, dz, id] blocks set on the ground at an offset from the player (the top of that column, plus one)
        (sc.put || []).forEach((p) => { const px = Math.floor(at[0]) + p[0], pz = Math.floor(at[2]) + p[1]; s.cmd(8, px, 0, pz); const q = s.tick(0).extra; s.cmd(16, px, q[1] + 1, pz, p[2]); s.tick(0); });
        (sc.give || []).forEach((g) => { s.cmd(4, g[0], g[1], g[2]); s.tick(0); });
        (sc.cmds || []).forEach((c) => { s.cmd(...c); s.tick(0); });
        for (let i = 0; i < (sc.settle !== undefined ? sc.settle : 12); i++) st = s.tick(0);
        const stk = sc.stick || [0, 0, 0, 0];
        for (let i = 0; i < (sc.hold || 0); i++) {
          if (sc.aim) s.cmd(9, sc.aim[0], sc.aim[1]);   // keep a fixed aim (yaw16, pitch16) while a button is held
          st = s.tick(sc.mask || 0, stk[0], stk[1], stk[2], stk[3]);
          if (sc.seq !== undefined) {   // a picture of every tick from `seq` on (a GIF is made of these)
            if (i >= sc.seq) { const f = s.M; fs.writeFileSync(path.join(OUT, sc.name + '_' + String(i - sc.seq).padStart(3, '0') + '.frame'), Buffer.concat([f.HEAPU8.slice(f._ec_framebuffer(), f._ec_framebuffer() + 23040), f.HEAPU8.slice(f._ec_light_plane(), f._ec_light_plane() + 23040), f.HEAPU8.slice(f._ec_display(), f._ec_display() + 3), f.HEAPU8.slice(f._ec_palette_rgba(), f._ec_palette_rgba() + 64), f.HEAPU8.slice(f._ec_palette_glow(), f._ec_palette_glow() + 32)].map((a) => Buffer.from(a)))); }
          }
        }
        if (sc.ledger) { s.cmd(5, 4); st = s.tick(0); st = s.tick(0); }
        if (sc.bag !== undefined) { s.cmd(43, sc.bag); st = s.tick(0); st = s.tick(0); }
        if (sc.dead) { s.cmd(27, 0); for (let i = 0; i < 30; i++) st = s.tick(0); }
      }
      const M2 = s.M;
      const fb = M2.HEAPU8.slice(M2._ec_framebuffer(), M2._ec_framebuffer() + 23040);
      const lp = M2.HEAPU8.slice(M2._ec_light_plane(), M2._ec_light_plane() + 23040);
      const dp = M2.HEAPU8.slice(M2._ec_display(), M2._ec_display() + 3);
      const pal = M2.HEAPU8.slice(M2._ec_palette_rgba(), M2._ec_palette_rgba() + 64);
      const gl = M2.HEAPU8.slice(M2._ec_palette_glow(), M2._ec_palette_glow() + 32);
      fs.writeFileSync(path.join(OUT, sc.name + '.frame'), Buffer.concat([fb, lp, dp, pal, gl].map((a) => Buffer.from(a))));
      console.log(sc.name, 'disp', Array.from(dp).join(','), 'pos', (st.px / 256).toFixed(1), (st.py / 256).toFixed(1), (st.pz / 256).toFixed(1), 'mode', st.mode);
    }
  }
})().catch((e) => { console.error(e); process.exit(1); });
