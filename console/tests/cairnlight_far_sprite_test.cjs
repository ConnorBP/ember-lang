#!/usr/bin/env node
// cairnlight_far_sprite_test.cjs <REPO> <module.js>
// End-to-end check of far sprites in CAIRNLIGHT (100-block beacon smoke and lit cairn flame):
//   1. Cave smoke (hud.ember: vox_spr(1, 1100, 2560, 4)) at 100.8 blocks:
//      - CPU vox_draw path (gl_force = 0): draws visible smoke pixels in ec_framebuffer().
//      - Shader path (gl_force = 1): emits pixels into the away layer with ec_away_dist() == 65534
//        and ec_away_hu() >= 16.
//      - Controls: isolated call removed (0), looking 180 degrees away (0), solid stone wall ahead (0).
//   2. Lit cairn flame column (hud.ember: vox_spr(2, 1500, 3400, 6)) at 93.6 blocks:
//      - CPU vox_draw path and shader path draw visible flame pixels when g_lit != 0.
//      - Controls: unlit cairn (g_lit = 0) emits 0 isolated flame pixels, looking away (0).
// Note: the 500-unit secondary smokes (vox_spr(1, 500, 1500, 4)) are under 1 px wide at 100 blocks
// (draw_sprite returns 0 when xr <= xl), so the test checks the full-size beacon smoke and flame.
// ASCII only. Prints "cairnlight_far_sprite_test: PASS".
'use strict';
const path = require('path');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));

let checks = 0, fails = 0;
const check = (ok, name) => {
  checks++;
  if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok   ' + name);
};

const CAVE_PAT = 'vox_at(112 * 256, g_smoke_y, 87 * 256);\n    vox_spr(1, 1100, 2560, 4);';
const FLAME_PAT = 'vox_at(CX * 256 + 128, (BOWL_Y + 1) * 256, CZ * 256 + 128);\n        vox_spr(2, 1500, 3400, 6);';

function aim(px, py, pz, tx, ty, tz) {
  const dx = tx - px, dy = ty - (py + 1.62), dz = tz - pz;
  const h = Math.hypot(dx, dz);
  const yawDeg = (Math.atan2(dx, dz) * 180 / Math.PI + 360) % 360;
  const pitchDeg = Math.atan2(dy, h) * 180 / Math.PI;
  return {
    yaw16: Math.round(yawDeg * 4096 / 360) * 16,
    pitch16: Math.round(Math.max(-88, Math.min(88, pitchDeg)) * 4096 / 360) * 16,
  };
}

function patchCart(src, glForce, dropPat) {
  let t = L.instrument(src, 0);
  if (glForce) {
    if (!t.includes('global gl_force: i64 = 0;')) throw new Error('gl_force anchor not found');
    t = t.replace('global gl_force: i64 = 0;', 'global gl_force: i64 = 1;');
  }
  if (dropPat) {
    if (!t.includes(dropPat)) throw new Error('far sprite anchor not found: ' + dropPat);
    t = t.replace(dropPat, '');
  }
  const helperAnchor = 'fn cl_n(v: i64)';
  const opAnchor = 'if (op == 78) {';
  if (!t.includes(helperAnchor) || !t.includes(opAnchor)) throw new Error('driver anchor not found');
  const helper = `
fn fs_wall(x: i64, y: i64, z: i64, b: i64) {
    for (let mut dy: i64 = 0; dy < 5; dy += 1) {
        for (let mut dz: i64 = -2; dz <= 2; dz += 1) {
            vox_set(x, y + dy, z + dz, b);
        }
    }
}
`;
  t = t.replace(helperAnchor, helper.trim() + '\n' + helperAnchor);
  t = t.replace(opAnchor, 'if (op == 80) { g_lit = load(51); g_cairns = g_lit != 0 ? (g_cairns | 1) : 0; }\n    if (op == 82) { fs_wall(load(51), load(52), load(53), load(54)); }\n    ' + opAnchor);
  return t;
}

function awaySkySet(M) {
  const dp = M._ec_away_dist ? M._ec_away_dist() : 0;
  const hp = M._ec_away_hu ? M._ec_away_hu() : 0;
  const out = new Set();
  if (!dp || !hp) return out;
  const d = new Uint16Array(M.HEAPU8.buffer, dp, 160 * 144);
  const h = M.HEAPU8.subarray(hp, hp + 160 * 144);
  for (let i = 0; i < 160 * 144; i++) {
    if (h[i] >= 16 && d[i] === 65534) out.add(i);
  }
  return out;
}

function countDiff(a, b) {
  let n = 0;
  for (let i = 0; i < 160 * 144; i++) if (a[i] !== b[i]) n++;
  return n;
}

async function capture(baseSrc, opts) {
  const M = await L.openModule(MODULE);
  if (M._ec_shade_host) M._ec_shade_host(0);
  const s = new L.Sess(M);
  s.start(patchCart(baseSrc, opts.gl, opts.dropPat));
  let st = s.tick(0), n = 0;
  while (st.mode === 0) { st = s.tick(0); if (++n > 3000) throw new Error('the island never finished'); }
  s.cmd(44); s.tick(0);
  if (opts.gl && M._ec_shade_host) M._ec_shade_host(1);
  if (opts.wall) {
    s.setSlot(51, opts.wall[0]); s.setSlot(52, opts.wall[1]); s.setSlot(53, opts.wall[2]); s.setSlot(54, 1);
    s.cmd(82); s.tick(0);
  }
  const look = aim(opts.px, opts.py, opts.pz, opts.tx, opts.ty, opts.tz);
  const yaw = opts.away ? (look.yaw16 + 2048 * 16) % (4096 * 16) : look.yaw16;
  s.setSlot(51, Math.round(opts.px * 256));
  s.setSlot(52, Math.round(opts.py * 256));
  s.setSlot(53, Math.round(opts.pz * 256));
  s.setSlot(54, yaw);
  s.setSlot(55, look.pitch16);
  s.cmd(1); s.tick(0);
  s.setSlot(51, opts.lit ? 1 : 0); s.cmd(80); s.tick(0);
  return { fb: s.fb(), away: opts.gl ? awaySkySet(M) : new Set() };
}

function setOnlyIn(a, b) {
  let n = 0;
  for (const x of a) if (!b.has(x)) n++;
  return n;
}

(async () => {
  const baseSrc = L.cartSource(REPO);

  // 1. Far beacon smoke over the cave at 100.8 blocks
  const smoke = { px: 12.5, py: 40, pz: 87.5, tx: 112, ty: 24, tz: 87, lit: true };
  const smokeDist = Math.hypot(smoke.tx - smoke.px, smoke.ty - smoke.py, smoke.tz - smoke.pz);
  check(smokeDist >= 100, 'cave smoke camera is at least 100 blocks away (' + smokeDist.toFixed(1) + ' blocks)');

  for (const gl of [0, 1]) {
    const tag = gl ? 'shader' : 'vox_draw';
    const withS = await capture(baseSrc, { ...smoke, gl });
    const noS = await capture(baseSrc, { ...smoke, gl, dropPat: CAVE_PAT });
    const fbDiff = countDiff(withS.fb, noS.fb);
    check(fbDiff >= 5, tag + ': far smoke at ' + smokeDist.toFixed(1) + ' blocks draws visible pixels (' + fbDiff + ' px)');
    if (gl) {
      const ad = setOnlyIn(withS.away, noS.away);
      check(ad >= 5, 'shader: far smoke writes away pixels at depth 65534 (' + ad + ' px)');
    }
    const awayWith = await capture(baseSrc, { ...smoke, gl, away: true });
    const awayNo = await capture(baseSrc, { ...smoke, gl, away: true, dropPat: CAVE_PAT });
    check(countDiff(awayWith.fb, awayNo.fb) === 0, tag + ' control: looking away shows 0 smoke pixels');
    if (!gl) {
      const wall = [Math.round(smoke.px + 2), Math.round(smoke.py), Math.round(smoke.pz)];
      const wallWith = await capture(baseSrc, { ...smoke, gl, wall });
      const wallNo = await capture(baseSrc, { ...smoke, gl, wall, dropPat: CAVE_PAT });
      check(countDiff(wallWith.fb, wallNo.fb) === 0, 'vox_draw control: solid wall hides far smoke');
    }
  }

  // 2. Lit cairn flame column at 93.6 blocks (across the bounded 128x128 island)
  const flame = { px: 4.5, py: 40, pz: 4.5, tx: 60.5, ty: 28, tz: 78.5, lit: true };
  const flameDist = Math.hypot(flame.tx - flame.px, flame.ty - flame.py, flame.tz - flame.pz);
  for (const gl of [0, 1]) {
    const tag = gl ? 'shader' : 'vox_draw';
    const litF = await capture(baseSrc, { ...flame, gl });
    const noF = await capture(baseSrc, { ...flame, gl, dropPat: FLAME_PAT });
    const unlitF = await capture(baseSrc, { ...flame, gl, lit: false });
    const unlitNo = await capture(baseSrc, { ...flame, gl, lit: false, dropPat: FLAME_PAT });
    const fbDiff = countDiff(litF.fb, noF.fb);
    check(fbDiff >= 10, tag + ': lit cairn flame at ' + flameDist.toFixed(1) + ' blocks draws visible pixels (' + fbDiff + ' px)');
    check(countDiff(unlitF.fb, unlitNo.fb) === 0, tag + ' control: unlit cairn shows 0 flame pixels');
    if (gl) {
      const ad = setOnlyIn(litF.away, noF.away);
      check(ad >= 10, 'shader: lit cairn flame writes away pixels at depth 65534 (' + ad + ' px)');
    }
    const awayLit = await capture(baseSrc, { ...flame, gl, away: true });
    const awayNo = await capture(baseSrc, { ...flame, gl, away: true, dropPat: FLAME_PAT });
    check(countDiff(awayLit.fb, awayNo.fb) === 0, tag + ' control: looking away shows 0 flame pixels');
  }

  console.log('cairnlight_far_sprite_test: ' + (fails ? 'FAIL (' + fails + ' of ' + checks + ')' : 'PASS (' + checks + ' checks)'));
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.error(e && e.stack || e); process.exit(1); });
