#!/usr/bin/env node
// cairnlight_gpu_fix_test.cjs <REPO> <module.js>   (CART_FILE=path runs another bundled cart)
// Three things the shader renderer's review found, each checked on the pictures the cart draws (GPU_PATH code path, the module works the pixels out):
//   reach     a block wall seen on a steep ray, at most the setting's reach away, is drawn (a cut of the reach for climbing rays took the tops of cairns and peaks away),
//             one beyond the reach is not (the control), and one 147 blocks out along the diagonal is (vox_see's 64 groups)
//   creature  a creature on open ground is drawn out to the shaders' reach, not only to the CPU renderer's 16 to 24 blocks
//   water     under water the air meter's rings (TIDE) are on a dark backing and the view is the water's own colour, not the open sky
//   loading   the reach of the two pixels drawn while a world is laid is small at every loading, also the next one from the title (control: the reset taken out)
// ASCII only. Prints "cairnlight_gpu_fix_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
process.env.GPU_PATH = '1';
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let failures = 0;
const check = (c, msg) => { if (!c) { failures++; console.log('FAIL ' + msg); } else console.log('ok   ' + msg); return !!c; };
const SRC = () => (process.env.CART_FILE ? fs.readFileSync(process.env.CART_FILE, 'utf8') : L.cartSource(REPO));
const C_TIDE = 15, C_NIGHT = 1;

async function open(view, o) {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  s.start(L.instrument(SRC(), 1));
  let st = s.tick(0);
  while (st.mode === 0) st = s.tick(0);
  s.cmd(2); s.tick(0); s.cmd(46, 0); s.tick(0); s.cmd(47, view); s.tick(0);
  let y = o.y;
  if (y === undefined) { s.cmd(8, Math.floor(o.x), 0, Math.floor(o.z)); y = s.tick(0).extra[1] + 1 + 0.2 - 0.2; }
  s.cmd(1, Math.round(o.x * 256), Math.round(y * 256), Math.round(o.z * 256), Math.round(o.yaw * 4096 / 360) * 16, Math.round(o.pitch * 1000 / 88) * 16); s.tick(0);
  s.cmd(3, 9000); s.tick(0);
  return { M, s, y };
}
const fb = (M) => M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 23040);
const settle = (s, n) => { for (let i = 0; i < n; i++) s.tick(0); };
const diff = (a, b) => { let n = 0; for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) n++; return n; };

(async () => {
  // reach: a wall of cairnstone (larger the farther) on the ray through the middle of the picture, `t` blocks along it. The picture without the wall is taken after the very same
  // number of ticks (the clouds, the smoke and the clock move), and only the middle of the picture is compared, colour and light: so nothing but the wall can differ, and a wall
  // BEYOND the reach must change nothing (the control: the check can fail). `high`: the eye stands 56 blocks up and looks level (the world is 64 high, and hills stand between).
  const lpOf = (M) => M.HEAPU8.slice(M._ec_light_plane(), M._ec_light_plane() + 23040);
  const mid = (fa, la, fb0, lb) => { let n = 0; for (let y = 56; y < 88; y++) for (let x = 68; x < 92; x++) { const i = y * 160 + x; if (fa[i] !== fb0[i] || Math.abs(la[i] - lb[i]) > 1) n++; } return n; };
  for (const [view, reach, t, pitch, high, seen] of [[0, 64, 60, 40, 0, 1], [0, 64, 44, 60, 0, 1], [0, 64, 72, 33, 0, 0], [1, 128, 122, 14, 0, 1], [1, 128, 136, 12, 0, 0], [2, 160, 154, 0, 1, 1], [2, 160, 166, 0, 1, 0]]) {
    const o = { x: 70.5, z: t > 60 ? 40.5 : 150.5, yaw: 0, pitch };
    const hw = Math.max(3, Math.round(t / 11));   // the wall grows with the distance, so it covers about the same part of the picture
    const lift = (s) => { if (high) { s.cmd(1, Math.round(o.x * 256), 56 * 256, Math.round(o.z * 256), 0, 0); settle(s, 3); } };
    const b = await open(view, o);
    settle(b.s, (2 * hw + 1) * (2 * hw + 1) + 8); lift(b.s);
    const a = await open(view, o);
    const p = pitch * Math.PI / 180;
    const wz = Math.round(o.z + t * Math.cos(p)), wy = high ? 57 : Math.round(a.y + t * Math.sin(p));
    for (let dx = -hw; dx <= hw; dx++) for (let dy = -hw; dy <= hw; dy++) { a.s.cmd(16, Math.floor(o.x) + dx, wy + dy, wz, 9); a.s.tick(0); }
    settle(a.s, 8); lift(a.s);
    const n = mid(fb(a.M), lpOf(a.M), fb(b.M), lpOf(b.M));
    const where = high ? 'straight ahead of a high eye' : 'on a ray ' + pitch + ' degrees up';
    if (seen) check(n > 100, 'reach: a wall ' + t + ' blocks away ' + where + ' shows at reach ' + reach + ' (' + n + ' of 768 pixels in the middle changed)');
    else check(n === 0, 'reach, control: a wall ' + t + ' blocks away ' + where + ' is beyond the reach of ' + reach + ' and changes nothing (' + n + ' pixels)');
  }
  // reach along the diagonal: 147 blocks at 45 degrees cross 52 groups of 4 x 4 columns; vox_see walks 64 of them (a walk in a shader 48), so FARTHEST has no holes there.
  // The eye stands high (above the hills between), the wall is narrow (13 blocks, every column of it beyond 48 groups) and so far out that the haze gives it the sky's own
  // colour: it shows in the light plane. Control, run once by hand: a module whose vox_see walked 48 groups showed 0 pixels of it (this one about 40).
  {
    const o = { x: 40.5, z: 40.5, yaw: 45, pitch: 0 }, t = 147;
    const high = (s) => { s.cmd(1, Math.round(o.x * 256), 56 * 256, Math.round(o.z * 256), Math.round(o.yaw * 4096 / 360) * 16, 0); settle(s, 3); };
    const b = await open(2, o); high(b.s);
    const a = await open(2, o);
    const w = Math.floor(o.x + t * Math.SQRT1_2);
    for (let dx = -6; dx <= 6; dx++) for (let y = 52; y <= 62; y++) { a.s.cmd(16, w + dx, y, w, 9); a.s.tick(0); }
    high(a.s);
    const fa = fb(a.M), fbase = fb(b.M), la = lpOf(a.M), lb = lpOf(b.M);
    let n = 0;
    for (let y = 60; y < 80; y++) for (let x = 65; x < 95; x++) { const i = y * 160 + x; if (fa[i] !== fbase[i] || Math.abs(la[i] - lb[i]) > 1) n++; }
    check(n > 20, 'reach: a wall 147 blocks away along the diagonal shows at reach 160 (' + n + ' pixels of colour or light changed round the middle)');
  }
  // creatures: one on open ground straight ahead, colour and light compared against none after the exact same number of ticks
  for (const [view, ds] of [[0, [8, 22, 30]], [1, [26, 30]], [2, [30]]]) {
    // the game removes a creature beyond 48 blocks, and one past about 34 is under a pixel wide at this size (the pictures do not change): so only the near ones are compared here; the sprite reach itself (up to 128 blocks) is checked in the core (console_vox_checks.inc)
    const o = { x: 45.5, z: 66.5, yaw: 90, pitch: 2 };   // along +x over open turf (the land is flat for 100 blocks)
    let baseFb, baseLp;
    { const a = await open(view, o); settle(a.s, 8); baseFb = fb(a.M); baseLp = lpOf(a.M); }
    for (const D of ds) {
      const a = await open(view, o);
      a.s.cmd(8, 45 + D, 0, 66); const cy = a.s.tick(0).extra[1] + 1;
      a.s.cmd(22, 1, 45 + D, cy, 66); a.s.tick(0);
      settle(a.s, 6);
      const n = mid(fb(a.M), lpOf(a.M), baseFb, baseLp);
      check(n > 0, 'creature: one ' + D + ' blocks away is drawn at VIEW ' + view + ' (' + n + ' pixels changed)');
    }
    // control: a creature behind the camera at the same tick count changes zero pixels in the middle
    {
      const D = ds[0];
      const a = await open(view, o);
      a.s.cmd(8, 45 - D, 0, 66); const cy = a.s.tick(0).extra[1] + 1;
      a.s.cmd(22, 1, 45 - D, cy, 66); a.s.tick(0);
      settle(a.s, 6);
      const n = mid(fb(a.M), lpOf(a.M), baseFb, baseLp);
      check(n === 0, 'creature, control: one ' + D + ' blocks behind changes nothing at VIEW ' + view + ' (' + n + ' pixels)');
    }
  }
  // water: the eye under the sea
  {
    // (x 236.5: a crest of the swell is overhead there at this frame, see cairnlight_wet_view_test.cjs; between the crests the ceiling is the water's blue, the sky's own colour number)
    const a = await open(1, { x: 236.5, y: 11.2, z: 128.5, yaw: 270, pitch: 30 });
    settle(a.s, 40);
    const f = fb(a.M);
    const px = (x, y) => f[y * 160 + x];
    const st = a.s.tick(0);
    let ring = 0; for (let x = 0; x < 40; x++) for (let y = 102; y <= 106; y++) if (px(x, y) === C_TIDE) ring++;
    check(ring > 10, 'water: the breath rings are drawn (' + ring + ' ring pixels)');
    check(px(6, 104) !== C_TIDE && px(6, 104) === C_NIGHT, 'water: the inside of the first ring is the dark backing, not the same blue (index ' + px(6, 104) + ')');
    let tide = 0; for (let x = 0; x < 160; x++) for (let y = 0; y < 60; y++) if (px(x, y) === C_TIDE) tide++;
    // the view under water is the water's blue (TIDE, in places) and is not the open sky's picture: the same look from just above the sea differs in a sixth or more of the pixels of the top rows
    const above = await open(1, { x: 236.5, y: 14.6, z: 128.5, yaw: 270, pitch: 30 });
    settle(above.s, 40);
    const fa = fb(above.M);
    let differ = 0; for (let x = 0; x < 160; x++) for (let y = 12; y < 60; y++) if (px(x, y) !== fa[y * 160 + x]) differ++;
    check(tide > 300, 'water: the view under water is the water\'s blue (' + tide + ' TIDE pixels in the top rows)');
    check(differ > 0.15 * 48 * 160, 'water: the view under water is not the open sky\'s picture (' + differ + ' of ' + 48 * 160 + ' pixels differ from the look above the sea; both are blue at the top)');
  }
  // loading: the two pixels of `land` that are drawn while a world is laid make the engine walk the whole screen (vox_see's pass), so the reach they are drawn with must be
  // small at EVERY loading: the first, and the next one from the title (another world), where the title has set the whole view before
  {
    const fbits = new Float32Array(1), ibits = new Int32Array(fbits.buffer);
    // the largest reach of the tick's shade calls that use vox_see (ec_shader_see_info: 2 + the uniform that holds it)
    const reach = (M) => {
      let best = -1;
      for (let i = 0; i < M._ec_shade_count(); i++) {
        const si = M._ec_shader_see_info(M._ec_shade_info(i, 0));
        if (si < 2) continue;
        ibits[0] = M.HEAP32[(M._ec_shade_uniforms(i) >> 2) + si - 2];
        best = Math.max(best, fbits[0]);
      }
      return best;
    };
    const loads = async (src) => {
      const M = await L.openModule(MODULE);
      const s = new L.Sess(M);
      s.start(L.instrument(src, 1));
      let st = s.tick(0), first = -1, title = -1, second = -1, n2 = 0;
      while (st.mode === 0) { first = Math.max(first, reach(M)); st = s.tick(0); }
      for (let i = 0; i < 10; i++) { s.tick(0); title = Math.max(title, reach(M)); }
      st = s.tick(1 << 1);   // RIGHT on the title: the next world is laid (this tick still drew the title)
      while (st.mode === 0) { st = s.tick(0); if (st.mode === 0) { second = Math.max(second, reach(M)); n2++; } }
      return { first, title, second, n2 };
    };
    const claims = (r) => r.first >= 0 && r.first <= 4 && r.title >= 64 && r.n2 > 10 && r.second >= 0 && r.second <= 4;
    const r = await loads(SRC());
    check(r.first >= 0 && r.first <= 4, 'loading: the first loading walks next to nothing (reach ' + r.first + ' blocks)');
    check(r.title >= 64, 'loading: the title shows the whole view (reach ' + r.title + ' blocks)');
    check(r.n2 > 10 && r.second >= 0 && r.second <= 4, 'loading: the next world from the title is laid with the small reach again (reach ' + r.second + ' blocks over ' + r.n2 + ' ticks)');
    const line = '    gl_reach = 2.0f; gl_warm = 1;';
    if (!process.env.CART_FILE && SRC().split(line).length === 2) {
      const rc = await loads(SRC().replace(line, '    gl_warm = 1;'));
      check(!claims(rc), 'control: without the reset in gl_loading the second loading walks the whole view, the claims FAIL (reach ' + rc.second + ' blocks)');
    } else if (!process.env.CART_FILE) check(false, 'control: the line of gl_loading that resets the reach was not found exactly once');
  }
  if (failures) { console.log('cairnlight_gpu_fix_test: ' + failures + ' FAILED'); process.exit(1); }
  console.log('cairnlight_gpu_fix_test: PASS');
})().catch((e) => { console.error(e); process.exit(1); });
