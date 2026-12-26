#!/usr/bin/env node
// cairnlight_sea_test.cjs <REPO> <module.js>
// The picture under water (the shader `sea` in gpu.ember), each part with the control that must fail:
//   bend    the whole picture sways at its sides, not within 11 pixels of the middle (where one aims) and never the HUD; control: gl_bend 0
//   beams   the light beams from the surface are drawn by day, and a raft of blocks above leaves a gap in them (the sun map, vox_sunlit);
//           controls: gl_rays 0 (no beams: the first check fails); vox_sunlit taken as 1 (the raft leaves no gap: the raft check fails)
//   net     the net of light on the bed is part of the same strength; PLAIN (the option LIGHT) has none of it
// A "control" is the cart with one line changed; the check on it must report a failure, else the test would pass on anything.
// ASCII only. Prints "cairnlight_sea_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
process.env.GPU_PATH = '1';
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let failures = 0;
const check = (c, msg) => { if (!c) { failures++; console.log('FAIL ' + msg); } else console.log('ok   ' + msg); return !!c; };
const REAL = L.cartSource(REPO);

// the cart with one text replaced; it must exist exactly once, else the control would be no control
function edit(from, to) {
  if (REAL.split(from).length !== 2) throw new Error('control text not found exactly once: ' + from);
  return REAL.replace(from, to);
}
const NO_BEND = edit('global gl_bend: f32 = 2.8;', 'global gl_bend: f32 = 0.0;');
const NO_RAYS = edit('gl_rays = g_set_light != 0 ? 0.0f : gl_day * clamp(gl_sun.y * 3.0f, 0.0f, 1.0f);', 'gl_rays = 0.0f;');
const SUN_ONE = edit('* vox_sunlit(q) * clamp(1.05', '* 1.0 * clamp(1.05');

const EYE = { x: 245.5, y: 11.2, z: 128.5, yaw: 270 };
async function shot(src, o) {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  s.start(L.instrument(src, 1));
  let st = s.tick(0);
  while (st.mode === 0) st = s.tick(0);
  s.cmd(2); s.tick(0); s.cmd(46, 0); s.tick(0); s.cmd(47, 1); s.tick(0);
  if (o.plain) { s.cmd(70, 1); s.tick(0); }
  if (o.raft) { s.cmd(99, Math.round(EYE.x) - 10, 14, Math.round(EYE.z) - 10, 21, 9); s.tick(0); }
  s.cmd(1, Math.round(EYE.x * 256), Math.round(EYE.y * 256), Math.round(EYE.z * 256), Math.round(EYE.yaw * 4096 / 360) * 16, Math.round(o.pitch * 1000 / 88) * 16); s.tick(0);
  s.cmd(3, 9000); s.tick(0);
  for (let i = 0; i < 70; i++) s.tick(0);   // the sun map follows a jump of the clock within 32 ticks
  // colours and the light plane (0 to 100 a pixel, what the display shows between the 16 colours) together: a pixel is (colour, light)
  const fb = M.HEAPU8.slice(M._ec_framebuffer(), M._ec_framebuffer() + 23040);
  const lp = M.HEAPU8.slice(M._ec_light_plane(), M._ec_light_plane() + 23040);
  return { fb, lp };
}
// pixels that differ in a box
function diff(a, b, x0, y0, x1, y1) {
  let n = 0;
  for (let y = y0; y < y1; y++) for (let x = x0; x < x1; x++) { const i = y * 160 + x; if (a.fb[i] !== b.fb[i] || Math.abs(a.lp[i] - b.lp[i]) > 2) n++; }
  return n;
}

// the bend's three claims on two pictures that differ only by gl_bend
function bendClaims(bent, flat) {
  const sides = diff(bent, flat, 0, 12, 30, 98) + diff(bent, flat, 130, 12, 160, 98);
  const mid = diff(bent, flat, 69, 62, 91, 82);
  const hud = diff(bent, flat, 4, 103, 40, 107);
  return { sides, mid, hud, ok: sides > 300 && mid === 0 && hud === 0 };
}
// the beams' claims: the light over the water differs from the cart with no beams, and a raft above leaves a gap
function beamClaims(open, none, raft, noneRaft) {
  const a = diff(open, none, 0, 12, 160, 98), b = diff(raft, noneRaft, 0, 12, 160, 98);
  return { open: a, raft: b, ok: a > 400 && b < a * 0.5 };
}

(async () => {
  const lvl = -20, up = 30;
  // bend
  const bent = await shot(REAL, { pitch: lvl });
  const flat = await shot(NO_BEND, { pitch: lvl });
  const bc = bendClaims(bent, flat);
  check(bc.sides > 300, 'bend: the picture sways at its sides (' + bc.sides + ' pixels differ from the cart with no bend)');
  check(bc.mid === 0, 'bend: nothing within 11 pixels of the middle moves (' + bc.mid + ' pixels)');
  check(bc.hud === 0, 'bend: the HUD (the air rings) is never bent (' + bc.hud + ' pixels)');
  check(!bendClaims(flat, flat).ok, 'control: with gl_bend 0 the bend claims FAIL');
  // beams: looking up toward the sun's side, in open water and under a raft
  const open = await shot(REAL, { pitch: up });
  const none = await shot(NO_RAYS, { pitch: up });
  const raft = await shot(REAL, { pitch: up, raft: true });
  const noneRaft = await shot(NO_RAYS, { pitch: up, raft: true });
  const rc = beamClaims(open, none, raft, noneRaft);
  check(rc.open > 400, 'beams: light beams are drawn by day (' + rc.open + ' pixels differ from the cart with none)');
  check(rc.raft < rc.open * 0.5, 'beams: a raft of blocks above leaves a gap in them (' + rc.raft + ' against ' + rc.open + ')');
  check(!beamClaims(none, none, noneRaft, noneRaft).ok, 'control: with gl_rays 0 the beams claims FAIL');
  const raftOne = await shot(SUN_ONE, { pitch: up, raft: true });
  const rc1 = beamClaims(open, none, raftOne, noneRaft);
  check(!rc1.ok, 'control: with the sun map taken as 1 the raft leaves no gap, the beams claims FAIL (' + rc1.raft + ' against ' + rc1.open + ')');
  // the net of light on the bed
  const bed = await shot(REAL, { pitch: -40 });
  const bedNone = await shot(NO_RAYS, { pitch: -40 });
  const net = diff(bed, bedNone, 0, 12, 160, 98);
  check(net > 400, 'net: light patterns lie on the bed by day (' + net + ' pixels differ from the cart with none)');
  // PLAIN has neither beams nor net
  const pl = await shot(REAL, { pitch: up, plain: true });
  const plNone = await shot(NO_RAYS, { pitch: up, plain: true });
  check(diff(pl, plNone, 0, 12, 160, 98) === 0, 'PLAIN: no beams and no net (' + diff(pl, plNone, 0, 12, 160, 98) + ' pixels differ from the cart with none)');
  if (failures) { console.log('cairnlight_sea_test: ' + failures + ' FAILED'); process.exit(1); }
  console.log('cairnlight_sea_test: PASS');
})().catch((e) => { console.error(e); process.exit(1); });
