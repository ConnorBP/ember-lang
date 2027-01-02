#!/usr/bin/env node
// cairnlight_water_seam_test.cjs <REPO> <module.js>
// No stitching in the water seen from above (gpu_water.ember, the water's way in `land`), each claim with the control that must fail:
//   field   200 places, heights, looks and hours, by swell and wind of every strength: the sky's share, the slope and the pull of the waves have no jump and no crease between a place of the
//           picture and one a 32nd of a pixel beside it (a jump keeps its size however short the step gets); control: a swell with folded crests (1 - 2 |sin|, its slope changes sign there), as the first draft had it
//   time    the same from one picture to the next: nothing pops; control: a clock that starts again
//   river   both again in rivers that run another way every eight blocks (far wilder than the game's); control: a river whose ripples do not lie down where a look begins anew
//   depth   in the game, over a shelf with a straight edge, on the bank and in running water: every step of the waves is seen in shallow water as in deep; control: the rule of the first draft
//   edge    the edge of the shallows over that shelf is bent by the waves; control: without their pull it is the straight border of the blocks
// ASCII only. Prints "cairnlight_water_seam_test: PASS".
'use strict';
const path = require('path');
process.env.GPU_PATH = '1';
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let failures = 0;
const check = (c, msg) => { if (!c) { failures++; console.log('FAIL ' + msg); } else console.log('ok   ' + msg); return !!c; };
const REAL = process.env.CART_FILE ? require('./cart_text.cjs').readCartFile(process.env.CART_FILE) : L.cartSource(REPO);
function edit(src, from, to) { if (src.split(from).length !== 2) throw new Error('text not found exactly once: ' + from); return src.replace(from, to); }

// ---- the waves alone: every tick another place, height, look, hour, wind and swell; a pixel is lit where the field jumps ----
const WAVES = L.waterWaves(REAL, true);
const CLOCKED = edit(edit(WAVES, 'far: f32) -> Wave {', 'far: f32, fr: f32) -> Wave {'), 'frame() as f32', 'fr');
const FOLDED = edit(CLOCKED, 'let ws = d.x * sx + d.z * sz;', 'let fold: f32 = (x * 0.417243 + z * 0.220893 - t * 0.8) * 0.5; let ws: f32 = d.x * sx + d.z * sz + (sin(fold) > 0.0 ? 1.0 : 0.0 - 1.0) * cos(fold) * 0.1 * gl_swell;');
const STARTS = edit(CLOCKED, 'let t = fr * 0.0167;', 'let t: f32 = (fr - floor(fr / 500.0) * 500.0) * 0.0167;');
const mini = (waves) => `global gl_wind: f32 = 1.0; global gl_swell: f32 = 0.0;
global g_x: f32 = 0.0; global g_z: f32 = 0.0; global g_h: f32 = 2.0; global g_yaw: f32 = 0.0; global g_pit: f32 = 0.0; global g_fr: f32 = 0.0; global g_n: i64 = 0;
${waves}
fn at(x: f32, y: f32, fr: f32) -> Wave {
    let v: vec3 = vec3((x - 79.5) * 0.009, (71.5 - y) * 0.009, 1.0);
    let q: vec3 = vec3(v.x, v.y * cos(g_pit) + sin(g_pit), cos(g_pit) - v.y * sin(g_pit));
    let d: vec3 = normalize(vec3(q.x * cos(g_yaw) + q.z * sin(g_yaw), min(q.y, 0.0 - 0.012), q.z * cos(g_yaw) - q.x * sin(g_yaw)));
    let far: f32 = min(g_h / (0.0 - d.y), 480.0);      // (as far as one sees)
    return water_waves(g_x + d.x * far, g_z + d.z * far, d, far, fr);
}
fn off(a: Wave, b: Wave) -> f32 { return max(max(abs(a.tone - b.tone), abs(a.sway - b.sway) * 0.3), max(abs(a.dir.x - b.dir.x), abs(a.dir.z - b.dir.z))); }
// how much the field changes from (x, y) to a place 1/32 pixel beside it; where that is much, the change is looked for in one half of the way after another: a steep slope gets less each time, a jump stays
fn step_at(x: f32, y: f32, dx: f32, dy: f32) -> f32 {
    let mut a: Wave = at(x, y, g_fr); let mut b: Wave = at(x + dx, y + dy, g_fr);
    let mut s: f32 = off(a, b); let mut u: f32 = 0.0; let mut l: f32 = 1.0;
    if (s < 0.06) { return 0.0; }
    for (let mut k: i64 = 0; k < 4; k += 1) {
        l = l * 0.5;
        let m: Wave = at(x + dx * (u + l), y + dy * (u + l), g_fr);
        let p: f32 = off(a, m); let q: f32 = off(m, b);
        if (p > q) { b = m; s = p; } else { a = m; s = q; u += l; }
    }
    return s;
}
@shader
fn jumps(x: f32, y: f32) -> i64 {      // (40 x 36 places spread over the picture, every other one looked at sideways, the others up and down)
    let h: f32 = ((x as i64 + y as i64) & 1) as f32 * 0.03125;
    let s: f32 = step_at(x * 4.0, y * 4.0, h, 0.03125 - h);
    let t: f32 = off(at(x * 4.0, y * 4.0, g_fr), at(x * 4.0, y * 4.0, g_fr + 1.0));
    return lit(s > 0.03 ? 2 : (t > 0.15 ? 3 : 1), 100);
}
fn rnd01() -> f32 { return (rnd(10000)) as f32 * 0.0001; }
@on_tick
fn tick() {
    g_n += 1; g_x = rnd01() * 4350.0; g_z = rnd01() * 4350.0; g_h = 1.6 + rnd01() * rnd01() * 40.0; g_yaw = rnd01() * 6.28; g_pit = 0.1 - rnd01() * 1.2; g_fr = floor(rnd01() * 200000.0);
    if (g_n % 4 == 0) { g_fr = floor(rnd01() * 400.0) * 500.0 + 499.0; }
    gl_wind = 0.4 + 0.6 * rnd01(); gl_swell = rnd01();
    cls(0); shade(0, 0, 40, 36, jumps);
}
`;
async function field(waves, n, cart) {
  const M = await L.openModule(MODULE), s = new L.Sess(M);
  s.start((cart || mini)(waves)); let space = 0, time = 0, bad = 0;
  for (let i = 0; i < n; i++) {
    M._ec_tick_ex(0, 0, 0, 0, 0);
    const p = M._ec_framebuffer(); let a = 0, b = 0;
    for (let k = 0; k < 23040; k++) { const c = M.HEAPU8[p + k] & 15; if (c === 2) a++; else if (c === 3) b++; }
    space += a; time += b; if (a || b) bad++;
  }
  return { space, time, bad };
}

// ---- the game: a shelf of sand one block under the open sea of the wide island, 24 wide, with a straight edge along z ----
const SHOW_BAD = (src) => edit(edit(src, '            if (tone > 0.62) { col = fc;', '            let b0: f32 = b;\n            if (tone > 0.62) { col = fc;'), '            if (run > 15 && s * 3.6 > 2.2) {',
  '            if (foam_free && ((tone > 0.40 && tone <= 0.62 && b < b0 * 1.12) || (tone > 0.20 && tone <= 0.40 && b < b0 * 1.05) || (tone < 0.0 && b > b0 * 0.88))) { return deep(C_FLAME, 100, dep); }\n            if (run > 15 && s * 3.6 > 2.2) {')
  .replace('foam_free', '(tone < 0.0999 || tone > 0.1001)');
const DEEP = 'b = bw * (0.72 + 0.2 * gl_day + (fl >> 7)';
const SHOW_DEPTH = (src) => { const i = src.indexOf(DEEP); if (i < 0) throw new Error('depth'); return src.slice(0, i) + 'if (true) { return deep((fl >> 7) >= 7 ? C_SAND : C_TIDE, 100, dep); } ' + src.slice(i); };
const FIRST_RULE = (src) => {      // the first draft: bright shallows, and the light of the waves only where it is brighter than they are
  const i = src.indexOf(DEEP), j = src.indexOf('\n', i); const s = src.slice(0, i) + 'b = bw * (bed != 0 ? 1.45 : ((fl >> 7) >= 9 ? 1.18 : 0.92));' + src.slice(j);
  return edit(edit(s, 'b = max(b * 1.16, fb * 0.0084);', 'b = max(b, fb * 0.0084);'), 'b = max(b * 1.08, mix(b, fb * 0.0085, 0.45));', 'b = mix(b, fb * 0.0085, 0.45);');
};
async function shelf(src, view) {
  const M = await L.openModule(MODULE), s = new L.Sess(M);
  s.start(L.instrument(src, 1));
  let st = s.tick(0); while (st.mode === 0) st = s.tick(0);
  s.cmd(2); s.tick(0); s.cmd(46, 0); s.tick(0); s.cmd(47, 1); s.tick(0);
  for (let y = 11; y < 13; y++) { s.cmd(99, 150, y, 20, 24, 13); s.setSlot(56, 1); s.setSlot(57, 40); s.tick(0); }   // (13: sand)
  s.cmd(3, 9000); s.tick(0);
  for (let i = 0; i < 3; i++) { s.cmd(1, Math.round(view.x * 256), Math.round(view.y * 256), Math.round(view.z * 256), Math.round(view.yaw * 4096 / 360) * 16, Math.round(view.pitch * 1000 / 88) * 16); s.tick(0); }
  return L.peekBytes(M, '_ec_framebuffer', 23040);
}
const VIEWS = [{ x: 150, y: 24, z: 30, yaw: 90, pitch: -50 }, { x: 146, y: 15.5, z: 36, yaw: 120, pitch: -20 }, { x: 160, y: 19, z: 50, yaw: 200, pitch: -30 }, { x: 140, y: 34, z: 24, yaw: 60, pitch: -40 }];
const count = (f, c) => { let n = 0; for (let y = 22; y < 100; y++) for (let x = 0; x < 160; x++) if ((f[y * 160 + x] & 15) === c) n++; return n; };
// how far the edge between sand and tide leaves a straight line, in pixels (a look straight down on the edge, which then runs up the picture)
function bend(f) {
  const e = []; for (let y = 24; y < 98; y++) { for (let x = 4; x < 100; x++) { const i = y * 160 + x; if ((f[i] & 15) !== (f[i + 1] & 15) && [13, 15].includes(f[i] & 15) && [13, 15].includes(f[i + 1] & 15)) { e.push([y, x]); break; } } }
  if (e.length < 30) return -1;
  let my = 0, mx = 0; for (const [y, x] of e) { my += y / e.length; mx += x / e.length; } let a = 0, b = 0; for (const [y, x] of e) { a += (y - my) * (x - mx); b += (y - my) * (y - my); }
  let r = 0; for (const [y, x] of e) r += Math.pow(x - mx - a / b * (y - my), 2) / e.length; return Math.sqrt(r);
}

(async () => {
  const f = await field(CLOCKED, 200);
  check(f.space === 0, 'field: over 200 places, heights and hours no pixel jumps against its neighbour a 32nd of a pixel away (' + f.space + ')');
  check(f.time === 0, 'time: nothing pops from one picture to the next (' + f.time + ' pixels)');
  const c = await field(FOLDED, 40); check(!(c.space === 0), 'control: a swell with folded crests FAILS (' + c.space + ' pixels in 40 views)');
  const c2 = await field(STARTS, 40); check(!(c2.time === 0), 'control: a clock that starts again FAILS (' + c2.time + ' pixels in 40 views)');
  const RIVER = (w) => mini(w).replace('    g_n += 1;', '    g_n += 1; gl_rv = 1; for (let mut i: i64 = 0; i < 256; i += 1) { gl_wat[i] = (1 + rnd(15) + (1 + rnd(15)) * 16) as u8; }');
  const r = await field(CLOCKED, 120, RIVER);
  check(r.space === 0 && r.time === 0, 'river: over 120 places in winding rivers no pixel jumps (' + r.space + '), nothing pops (' + r.time + ')');
  const c3 = await field(edit(CLOCKED, 'calm = 1.0 - min(sp * 20.0, 1.0) * max(1.0 - min(k, 1.0 - k) * 8.0, 0.0);', ''), 40, RIVER); check(!(c3.space === 0 && c3.time === 0), 'control: where the ripples do not lie down when a look begins anew it FAILS (' + c3.space + ', ' + c3.time + ' pixels in 40 views)');
  let bad = 0, was = 0, water = 0;
  for (const v of VIEWS) { bad += count(await shelf(SHOW_BAD(REAL), v), 10); was += count(await shelf(SHOW_BAD(FIRST_RULE(REAL)), v), 10); water += count(await shelf(REAL, v), 15); }
  check(water > 15000 && bad === 0, 'depth: over a shelf and beside it every step of the waves is seen (' + bad + ' pixels where one is lost, of ' + water + ' of water)');
  check(!(was === 0), 'control: the first draft\'s rule for the shallows FAILS (' + was + ' pixels lose a step of the waves)');
  const down = { x: 150, y: 26, z: 40, yaw: 0, pitch: -84 };
  const b1 = bend(await shelf(SHOW_DEPTH(REAL), down));
  const b0 = bend(await shelf(SHOW_DEPTH(REAL.replace('+ w.sway * 0.8', '').replace('+ w.sway * 0.6', '')), down));
  check(b1 > 0.7, 'edge: the waves bend the edge of the shallows (' + b1.toFixed(2) + ' pixels off a straight line)');
  check(b0 >= 0 && !(b0 > 0.7), 'control: without their pull it is the straight border of the blocks (' + b0.toFixed(2) + ')');
  // submerged rails: a track one block under water shows its rails (C_MIST) and ties (C_TIMBER) through it; under two blocks of water it stays hidden
  const trackUnder = async (src, deep) => {
    const M = await L.openModule(MODULE), s = new L.Sess(M);
    s.start(L.instrument(src, 1));
    let st = s.tick(0); while (st.mode === 0) st = s.tick(0);
    s.cmd(2); s.tick(0); s.cmd(46, 0); s.tick(0); s.cmd(47, 1); s.tick(0);
    const fill = (x, y, z, nx, ny, nz, id) => { s.cmd(99, x, y, z, nx, id); s.setSlot(56, ny); s.setSlot(57, nz); s.tick(0); };
    fill(138, 9, 24, 24, 1, 24, 4); fill(138, 10, 24, 24, 1, 24, 4); fill(138, 11, 24, 24, 1, 24, deep ? 5 : 4);
    fill(138, 12, 24, 24, 1, 24, 5); fill(138, 13, 24, 24, 1, 24, 0);
    fill(150, deep ? 10 : 11, 24, 1, 1, 24, 116);
    s.cmd(3, 9000); s.tick(0);
    for (let i = 0; i < 3; i++) { s.cmd(1, Math.round(150.5 * 256), Math.round(16 * 256), Math.round(28.5 * 256), 0, Math.round(-60 * 1000 / 88) * 16); s.tick(0); }
    return L.peekBytes(M, '_ec_framebuffer', 23040);
  };
  const sh1 = await trackUnder(REAL, false), sh2 = await trackUnder(REAL, true), sh0 = await trackUnder(edit(REAL, 'if (rid >= B_TRACK && rid <= TK_STOP)', 'if (false)'), false);
  const cntIn = (f, cs) => { let n = 0; for (let y = 30; y < 110; y++) for (let x = 60; x < 100; x++) if (cs.includes(f[y * 160 + x] & 15)) n++; return n; };
  check(cntIn(sh1, [6]) > 200 && cntIn(sh1, [11]) > 200, 'rails: submerged track under shallow water shows rails and ties (' + cntIn(sh1, [6]) + ' rail, ' + cntIn(sh1, [11]) + ' tie pixels)');
  check(cntIn(sh2, [6, 11]) === 0, 'rails: track under two blocks of water stays hidden (' + cntIn(sh2, [6, 11]) + ' pixels)');
  check(cntIn(sh0, [6, 11]) === 0, 'control: without submerged rail lookup rails are hidden (' + cntIn(sh0, [6, 11]) + ' pixels)');
  if (failures) { console.log('cairnlight_water_seam_test: ' + failures + ' FAILED'); process.exit(1); }
  console.log('cairnlight_water_seam_test: PASS');
})().catch((e) => { console.error(e); process.exit(1); });
