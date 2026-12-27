#!/usr/bin/env node
// cairnlight_shapes_test.cjs <REPO> <module.js>
// CAIRNLIGHT's blocks that are not cubes (console/carts/cairnlight/shaped.ember), through the real module with real button masks:
//   stairs   a flight is walked up with the D-pad alone, no jump, no tick rises more than half a block
//   door     a closed door stops you, X opens both of its halves as a thin panel (it is a block, not air: kin and is_open lead back to the thing), you walk through, from the doorway it
//            refuses to close, from the room it closes; wind and cold treat an open door as no wall and a closed one as a wall
//   put      stairs rise the way you look, a door stands on your side of the opening, a slab is low or high by where the crosshair is, two slabs make a board block (not under your own
//            feet), a ladder leans on the wall
//   ladder   pushing against it climbs, and the top is walked off
//   old      a world saved by the cart from before the shapes (whole cubes with the plain ids, an open door as air and a list entry; the file cairnlight_old_save_v2.json) loads: doors, shutters, ladders and stairs get a direction from their neighbours, once,
//            in slices (no tick over the budget), and a second load changes nothing
// CONTROLS: stairs that are cubes must fail the flight; a cart that leaves turn_old out must fail the old save. ASCII only. Prints "cairnlight_shapes_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const { execFileSync } = require('child_process');
const L = require('./cairnlight_lib.cjs');
const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
let fails = 0, checks = 0, muted = false;
const check = (ok, name) => { if (muted) return !!ok; checks++; if (!ok) { fails++; console.log('FAIL ' + name); } else console.log('ok   ' + name); return !!ok; };
const UP = 1 << 2;
// the ids (looks.ember): a thing and its directions
const B = { SLATE: 3, BOARDS: 12, WATER: 5, DOOR: 33, SHUTTER: 34, LADDER: 35, STAIRS: 36, HALF: 37, STAIRS_1: 67, DOOR_1: 70, DOOR_O: 73, SHUTTER_1: 81, SHUTTER_O: 84, LADDER_1: 92, HALF_HIGH: 95, SLAB: 96, SLAB_HIGH: 97 };
const isOpen = (v) => (v >= B.DOOR_O && v < B.DOOR_O + 8) || (v >= B.SHUTTER_O && v < B.SHUTTER_O + 8);

// ops added to the driver: 201 place_or_use as the player would with B, 202 use (X), 203 is_wall / kin of an id, 204 turn the old world's packed changes (in slices), 205 the unit cost of the slices
const EXTRA = `
    if (op == 201) { view_setup(eye_x(), eye_y(), eye_z(), g_yaw16 >> 4, g_pitch16 >> 4, true); g_force_place = true; let r: bool = place_or_use(); g_force_place = false; tracen(r ? 1 : 0); cl_dump(); return; }
    if (op == 202) { view_setup(eye_x(), eye_y(), eye_z(), g_yaw16 >> 4, g_pitch16 >> 4, true); use_press(); tracen(g_msg); cl_dump(); return; }
    if (op == 206) { tracen(eye_y()); cl_dump(); return; }
    if (op == 203) { tracen(is_wall(load(51)) ? 1 : 0); tracen(kin(load(51))); tracen(is_open(load(51)) ? 1 : 0); tracen(side_of(load(51))); }
`;
const HEADX = '    cl_inner();\n    cl_check();';
const mk = (cart) => { const src = L.instrument(cart, 1); if (!src.includes(HEADX)) throw new Error('driver changed'); return src.replace(HEADX, EXTRA + HEADX); };

async function boot(src, store) {
  const M = await L.openModule(MODULE);
  const s = new L.Sess(M);
  M._ec_set_pad_caps(512);
  s.start(src, 42, store);
  let st = s.tick(0);
  while (st.mode === 0) { M._ec_set_pad_caps(512); st = s.tick(0); }
  return { M, s, st };
}
const put = (s, x, y, z, yawDeg, pitchDeg) => { s.cmd(1, Math.round(x * 256), Math.round(y * 256), Math.round(z * 256), (Math.round((yawDeg || 0) / 360 * 65536) & 65535), Math.round((pitchDeg || 0) * 182.04)); s.tick(0); };
const set = (s, x, y, z, b) => { s.cmd(16, x, y, z, b); s.tick(0); };
const get = (s, x, y, z) => { s.cmd(14, x, y, z, 0); return s.tick(0).extra[0]; };
const box = (s, x, y, z, nx, ny, nz, b) => { s.setSlot(56, ny); s.setSlot(57, nz); s.cmd(99, x, y, z, nx, b); s.tick(0); };
const give = (s, id, n) => { s.cmd(4, 0, id, n === undefined ? 9 : n); s.tick(0); s.cmd(6, 0); s.tick(0); };
const walk = (M, s, n, mask) => { let st; for (let i = 0; i < n; i++) { M._ec_set_pad_caps(512); st = s.tick(mask); } return st; };
// an arena: a floor of slate at y 30 (standing at 31), air above it up to y 40, away from everything
const arena = (s) => { box(s, 20, 30, 20, 26, 1, 26, B.SLATE); box(s, 20, 31, 20, 26, 9, 26, 0); };

// ------------------------------------------------------------------------------------------------------------ stairs
async function flight(src, name, expectHalf) {
  const { M, s } = await boot(src);
  s.cmd(2); s.tick(0); arena(s);
  const stairs = (k, wx) => { for (let y = 31; y < 31 + k; y++) set(s, wx, y, 30 + k, B.SLATE); set(s, wx, 31 + k, 30 + k, expectHalf ? B.STAIRS : B.SLATE); };
  for (let k = 0; k < 4; k++) { stairs(k, 30); stairs(k, 31); }
  box(s, 30, 31, 34, 2, 4, 6, B.SLATE);       // the landing above the flight
  put(s, 31.0, 31, 27.5, 0, 0);
  let st = s.tick(0); let y0 = st.py, maxRise = 0, jumps0 = st.jumps;
  for (let i = 0; i < 160; i++) { M._ec_set_pad_caps(512); st = s.tick(UP); maxRise = Math.max(maxRise, st.py - y0); y0 = st.py; }
  const r = { y: st.py / 256, z: st.pz / 256, maxRise, jumps: st.jumps - jumps0, viol: st.viol };
  console.log(name, JSON.stringify(r));
  return r;
}
async function stairsSection() {
  const r = await flight(mk(L.cartSource(REPO)), 'flight of stairs', true);
  check(r.y >= 34.9 && r.z > 33, 'stairs: the flight is walked up by pushing forward (up to y ' + r.y.toFixed(2) + ', z ' + r.z.toFixed(1) + ')');
  check(r.jumps === 0, 'stairs: without a jump (' + r.jumps + ' jumps)');
  check(r.maxRise <= 128, 'stairs: no tick rises more than half a block (' + r.maxRise + '/256)');
  check(r.viol === 0, 'stairs: the body is never inside a cube');
  muted = true;
  const c = await flight(mk(L.cartSource(REPO)), 'control: cubes for stairs', false);
  muted = false;
  check(c.maxRise > 128, 'control: steps of whole cubes rise a whole block a tick (' + c.maxRise + '/256), which the half-block check above refuses');
}

// ------------------------------------------------------------------------------------------------------------ doors
async function doorSection() {
  const { M, s } = await boot(mk(L.cartSource(REPO)));
  s.cmd(2); s.tick(0); arena(s);
  // a wall across at z 30 with a doorway at x 30 holding a door two blocks high (side 0: its panel on the +z side of the cell)
  box(s, 24, 31, 30, 13, 3, 1, B.SLATE); set(s, 30, 31, 30, B.DOOR); set(s, 30, 32, 30, B.DOOR);
  s.cmd(203, B.DOOR); let e = s.tick(0).extra;
  check(e[0] === 1 && e[1] === B.DOOR && e[2] === 0, 'door: a closed door is a wall (is_wall ' + e[0] + ')');
  s.cmd(203, B.DOOR_O); e = s.tick(0).extra;
  check(e[0] === 0 && e[1] === B.DOOR && e[2] === 1, 'door: an open one is no wall, and leads back to the door (kin ' + e[1] + ')');
  put(s, 30.5, 31, 27.5, 0, 0);
  let st = walk(M, s, 90, UP);
  check(st.pz / 256 < 30.7, 'door: a closed door (a thin panel at the back of its cell) stops you (z ' + (st.pz / 256).toFixed(2) + ')');
  s.cmd(202); s.tick(0);
  const lo = get(s, 30, 31, 30), hi = get(s, 30, 32, 30);
  check(isOpen(lo) && lo === hi, 'door: X opens both halves at one touch (' + lo + ' and ' + hi + ')');
  check(get(s, 30, 31, 30) !== 0, 'door: an open door is a block, not air');
  st = walk(M, s, 100, UP);
  check(st.pz / 256 > 31.2, 'door: you walk through it (z ' + (st.pz / 256).toFixed(2) + ')');
  check(st.viol === 0, 'door: never inside a cube');
  // in the doorway: close from inside the cell is refused
  put(s, 30.5, 31, 30.8, 180, 0);
  s.cmd(202); s.tick(0);
  check(isOpen(get(s, 30, 31, 30)), 'door: with you in the doorway it does not close');
  // from the room: close it
  put(s, 30.5, 31, 32.5, 180, 0);
  s.cmd(202); s.tick(0);
  check(get(s, 30, 31, 30) >= B.DOOR && get(s, 30, 31, 30) < B.DOOR_O && get(s, 30, 32, 30) === get(s, 30, 31, 30), 'door: from the room both halves close together');
  st = walk(M, s, 60, UP);
  check(st.pz / 256 > 31.2, 'door: and it stops you again from the room (z ' + (st.pz / 256).toFixed(2) + ')');
}

// ------------------------------------------------------------------------------------------------------------ putting things down by the look
async function putSection() {
  const { s } = await boot(mk(L.cartSource(REPO)));
  s.cmd(2); s.tick(0); arena(s);
  // stand at the middle of the arena and look at the floor three steps ahead (pitch down): the block goes into the cell above the floor
  const spots = [[0, 0, 1], [90, 1, 0], [180, 0, -1], [270, -1, 0]];
  let okStairs = true, okDoor = true;
  const want = (id, q) => (q === 0 ? id : id === B.STAIRS ? B.STAIRS_1 + q - 1 : id === B.DOOR ? B.DOOR_1 + q - 1 : id === B.LADDER ? B.LADDER_1 + q - 1 : id);
  for (let q = 0; q < 4; q++) {
    const [yaw, dx, dz] = spots[q];
    const px = 33.5, pz = 33.5, tx = 33 + dx * 2, tz = 33 + dz * 2;
    put(s, px, 31, pz, yaw, -45);
    give(s, B.STAIRS); s.cmd(201); let r = s.tick(0).extra[0];
    let found = 0; for (let x = 28; x < 39; x++) for (let z = 28; z < 39; z++) { const v = get(s, x, 31, z); if (kin_(v) === B.STAIRS) { found = v; set(s, x, 31, z, 0); } }
    if (!(r === 1 && found === want(B.STAIRS, q))) { okStairs = false; console.log('  stairs looking at side ' + q + ': placed ' + r + ', id ' + found + ', want ' + want(B.STAIRS, q)); }
    give(s, B.DOOR); s.cmd(201); r = s.tick(0).extra[0];
    found = 0; for (let x = 28; x < 39; x++) for (let z = 28; z < 39; z++) { const v = get(s, x, 31, z); if (kin_(v) === B.DOOR) { found = v; set(s, x, 31, z, 0); } }
    if (!(r === 1 && found === want(B.DOOR, (q + 2) & 3))) { okDoor = false; console.log('  door looking at side ' + q + ': placed ' + r + ', id ' + found + ', want ' + want(B.DOOR, (q + 2) & 3)); }
  }
  check(okStairs, 'put: stairs rise the way you look, in all four directions');
  check(okDoor, 'put: a door stands on your side of the opening, in all four directions');
  // a ladder leans on the wall's face
  box(s, 30, 31, 36, 3, 2, 1, B.SLATE); put(s, 31.5, 31, 33.0, 0, 5); give(s, B.LADDER); s.cmd(201); s.tick(0);
  check(get(s, 31, 32, 35) === B.LADDER || get(s, 31, 31, 35) === B.LADDER, 'put: a ladder is put against the face it points at, panel to the wall');
  // slabs: the crosshair at a wall's upper half puts a high one, at its lower half a low one; two make whole boards
  put(s, 31.5, 31, 37.0, 0, 0); s.cmd(206); const eye = s.tick(0).extra[0] / 256 - 31;   // the eye above the feet
  const aim = (fx, fz, y, tz) => Math.atan2(y - (31 + eye), tz - fz) * 180 / Math.PI;      // the pitch at which the eye looks at height y of a face tz away
  box(s, 30, 31, 40, 5, 2, 1, B.SLATE);
  put(s, 31.5, 31, 37.0, 0, aim(0, 37, 31.8, 40)); give(s, B.SLAB); s.cmd(201); s.tick(0);       // the upper half of the first block's face
  const hi = get(s, 31, 31, 39);
  put(s, 33.5, 31, 37.0, 0, aim(0, 37, 31.2, 40)); give(s, B.SLAB); s.cmd(201); s.tick(0);       // the lower half
  const lo = get(s, 33, 31, 39);
  console.log('  slabs on a wall: upper half ->', hi, ', lower half ->', lo, '(eye ' + eye.toFixed(2) + ')');
  check(hi === B.SLAB_HIGH, 'put: a slab at the upper half of a face is a high one (' + hi + ')');
  check(lo === B.SLAB, 'put: a slab at the lower half of a face is a low one (' + lo + ')');
  set(s, 31, 31, 43, B.SLAB); put(s, 31.5, 31, 40.5, 0, aim(0, 40.5, 31.5, 43.5)); give(s, B.SLAB, 9); s.cmd(201); s.tick(0);
  const m = get(s, 31, 31, 43);
  check(m === B.BOARDS, 'put: a second slab on the first makes whole boards (' + m + ')');
  return onSlab(s, true);
}
// standing on a half block and putting its other half under your own feet would close the whole block round you: it is refused, the half stays, nothing is used up
function onSlab(s, want) {
  set(s, 25, 31, 25, B.SLAB); put(s, 25.5, 31.5, 25.5, 0, -88); for (let i = 0; i < 10; i++) s.tick(0);
  give(s, B.SLAB, 9); s.cmd(13); s.tick(0);
  s.cmd(201); const placed = s.tick(0).extra[0];
  let st; for (let i = 0; i < 30; i++) st = s.tick(0);
  const now = get(s, 25, 31, 25); s.cmd(14, 0, 0, 0, B.SLAB); const left = s.tick(0).extra[1];
  const r = { placed, now, left, y: st.py / 256, viol: st.viol };
  if (want) {
    check(placed === 0 && now === B.SLAB && left === 9, 'put: the other half is not put under your own feet (placed ' + placed + ', the cell holds ' + now + ', ' + left + ' of 9 left)');
    check(st.py === 31.5 * 256 && st.viol === 0, 'put: you still stand on the half block, in no cube (y ' + r.y + ')');
  }
  return r;
}
function kin_(v) { if (v < B.STAIRS_1 || v > 97) return v; if (v < B.DOOR_1) return B.STAIRS; if (v < B.SHUTTER_1) return B.DOOR; if (v < B.LADDER_1) return B.SHUTTER; if (v < B.HALF_HIGH) return B.LADDER; if (v === B.HALF_HIGH) return B.HALF; return B.SLAB; }

// ------------------------------------------------------------------------------------------------------------ the ladder
async function ladderSection() {
  const { M, s } = await boot(mk(L.cartSource(REPO)));
  s.cmd(2); s.tick(0); arena(s);
  // a wall of four blocks at z 30 with a ladder on its -z face (side 2) up to the top, and a landing on it
  box(s, 28, 31, 30, 6, 4, 1, B.SLATE);
  for (let y = 31; y < 35; y++) set(s, 30, y, 29, B.LADDER);   // side 0: its panel on the +z side of the cell, against the wall
  put(s, 30.5, 31, 27.5, 0, 0);
  let st, peak = 0;
  for (let i = 0; i < 200; i++) { M._ec_set_pad_caps(512); st = s.tick(UP); peak = Math.max(peak, st.py / 256); }
  console.log('ladder: peak y ' + peak.toFixed(2) + ', ends at y ' + (st.py / 256).toFixed(2) + ', z ' + (st.pz / 256).toFixed(2));
  check(peak > 34.9, 'ladder: pushing against it climbs to the top of the wall (peak y ' + peak.toFixed(2) + ')');
  check(st.pz / 256 > 31, 'ladder: the top is walked off (z ' + (st.pz / 256).toFixed(2) + ')');
  check(st.viol === 0, 'ladder: never inside a cube');
}

// ------------------------------------------------------------------------------------------------------------ an old world
// The old world is a file: console/tests/cairnlight_old_save_v2.json, the saves of the console as the cart from before the shapes (commit 731239ba) wrote them. A test must not need the
// history of the repository (the gate runs on a checkout of one commit). `node cairnlight_shapes_test.cjs <REPO> <module.js> --make-old-save` writes the file again, from that commit.
const OLD_SAVE = path.join(REPO, 'console', 'tests', 'cairnlight_old_save_v2.json');
function oldCart() { return execFileSync('git', ['-C', REPO, 'show', '731239ba:console/carts/cairnlight.ember'], { maxBuffer: 1 << 28 }).toString('utf8'); }
async function makeOldSave() {
  const store = new L.BlobStore();
  const oi = L.instrument(oldCart(), 1);
  const o = await boot(oi.replace(HEADX, '    if (op == 207) { for (let mut x: i64 = load(51); x < load(51) + 1; x += 1) { for (let mut z: i64 = 0; z < 100; z += 1) { vox_set(x, 42, z, ((x + z) & 1) == 0 ? 33 : 3); } } tracen(0); cl_dump(); return; }\n' + HEADX), store);
  const s = o.s;
  s.cmd(2); s.tick(0);
  // a house of the old kind: plain ids, no direction
  box(s, 20, 30, 20, 20, 1, 20, B.SLATE); box(s, 20, 31, 20, 20, 8, 20, 0);
  box(s, 24, 31, 30, 3, 3, 1, B.SLATE); set(s, 27, 31, 30, B.SLATE);    // a wall piece
  box(s, 28, 31, 30, 1, 2, 1, 0); set(s, 28, 31, 30, B.DOOR); set(s, 28, 32, 30, B.DOOR);   // a door in a wall: stone at x 27 and x 29
  set(s, 29, 31, 30, B.SLATE); set(s, 29, 32, 30, B.SLATE);
  set(s, 34, 31, 29, B.SLATE); set(s, 34, 32, 29, B.SLATE);                         // a ladder with its wall to the +x side
  set(s, 33, 31, 29, B.LADDER); set(s, 33, 32, 29, B.LADDER);
  for (let k = 0; k < 4; k++) { for (let y = 31; y < 31 + k; y++) set(s, 36 + k, y, 25, B.SLATE); set(s, 36 + k, 31 + k, 25, B.STAIRS); }   // a flight rising to +x
  // a wall along z (at x 44) with two doorways two blocks high, each with a block beside its lower half only (a step in front of the door): the first door stands open (in the old
  // game an open door was air and an entry in a list), the second is closed. Both halves of a door must come out as ONE door, across its wall
  box(s, 41, 30, 20, 7, 1, 11, B.SLATE); box(s, 41, 31, 20, 7, 5, 11, 0);
  box(s, 44, 31, 21, 1, 3, 9, B.SLATE);
  set(s, 44, 31, 24, B.DOOR); set(s, 44, 32, 24, B.DOOR); set(s, 45, 31, 24, B.SLATE);
  set(s, 44, 31, 27, B.DOOR); set(s, 44, 32, 27, B.DOOR); set(s, 45, 31, 27, B.SLATE);
  s.cmd(35, 44, 32, 24); s.tick(0); s.cmd(35, 44, 31, 24); s.tick(0);   // (the upper half first: the list holds it before the lower one)
  if (get(s, 44, 31, 24) !== 0 || get(s, 44, 32, 24) !== 0) throw new Error('the old cart did not open its door');
  // a lot of changes besides: the packed form is big (the turn must be in slices)
  for (let x = 0; x < 100; x += 1) { s.cmd(207, x); s.tick(0); }   // a checkerboard of 5,000 doors and cubes: 5,000 runs for the turn
  s.cmd(17); s.tick(0); for (let i = 0; i < 5; i++) s.tick(0);
  s.kill(false);
  const blobs = [];
  for (let slot = 0; slot < 4; slot++) { const b = store.best(slot); if (b) blobs.push({ slot, counter: b.counter, b64: Buffer.from(b.bytes).toString('base64') }); }
  fs.writeFileSync(OLD_SAVE, JSON.stringify({ from: 'the cart of commit 731239ba (save version 2)', blobs }) + '\n');
  console.log('wrote ' + OLD_SAVE + ' (' + blobs.map((b) => 'slot ' + b.slot + ': ' + Buffer.from(b.b64, 'base64').length + ' bytes').join(', ') + ')');
}
function oldSave() {
  const j = JSON.parse(fs.readFileSync(OLD_SAVE, 'utf8'));
  const store = new L.BlobStore();
  for (const b of j.blobs) store.write(b.slot, b.counter, Uint8Array.from(Buffer.from(b.b64, 'base64')), false);
  return store;
}
async function oldSection(cartNew, label, mustTurn) {
  const store = oldSave();
  const n = await boot(cartNew, store);
  const t = n.s;
  let st; let maxUnits = 0;
  t.cmd(44); st = t.tick(0); maxUnits = Math.max(maxUnits, t.units);
  for (let i = 0; i < 400 && st.mode !== 2; i++) { st = t.tick(0); maxUnits = Math.max(maxUnits, t.units); }
  for (let i = 0; i < 6; i++) { st = t.tick(0); maxUnits = Math.max(maxUnits, t.units); }
  const bulk = [get(t, 2, 42, 0), get(t, 3, 42, 0), get(t, 50, 42, 50), get(t, 51, 42, 50)];
  const door = get(t, 28, 31, 30), door2 = get(t, 28, 32, 30), lad = get(t, 33, 31, 29), stair = get(t, 36, 31, 25);
  console.log(label, 'door', door, door2, 'ladder', lad, 'stairs', stair, 'most units a tick', maxUnits, 'mode', st.mode);
  check(st.mode === 2, label + ': the old save loads into play');
  const top = get(t, 39, 34, 25);
  check(!mustTurn || (bulk[0] >= B.DOOR && bulk[0] < B.DOOR_O && bulk[1] === B.SLATE && bulk[2] >= B.DOOR && bulk[3] === B.SLATE), label + ': the checkerboard of 5,000 doors came through the save (' + bulk + ')');
  const turned = door === B.DOOR_1 + 1 && door2 === door && lad === B.LADDER_1 && stair === B.STAIRS_1 && top === B.STAIRS_1;
  check(turned === mustTurn, label + ': door, ladder and the flight of stairs ' + (mustTurn ? 'get their directions from the walls and steps beside them (71, 92, 67, 67)' : 'are left as they were (so the check above can fail)') + ' (' + [door, door2, lad, stair, top] + ')');
  const leaf = get(t, 44, 31, 24), leaf2 = get(t, 44, 32, 24), shut = get(t, 44, 31, 27), shut2 = get(t, 44, 32, 27);
  check(!mustTurn || (leaf === B.DOOR_O + 6 && leaf2 === leaf), label + ': the door that stood open (air and a list entry in the old game) is an open leaf of a door across its wall, both halves alike (' + leaf + ', ' + leaf2 + ', want ' + (B.DOOR_O + 6) + ')');
  check(!mustTurn || (shut === B.DOOR_1 + 2 && shut2 === shut), label + ': a door with a block beside its lower half only is one door across its wall, both halves alike (' + shut + ', ' + shut2 + ', want ' + (B.DOOR_1 + 2) + ')');
  if (mustTurn) {
    check(maxUnits < 2000000, label + ': no tick is over the 2 million units while it turns (' + maxUnits + ')');
    const again = [get(t, 28, 31, 30), get(t, 33, 31, 29), get(t, 36, 31, 25)];
    for (let i = 0; i < 30; i++) t.tick(0);
    check(JSON.stringify(again) === JSON.stringify([get(t, 28, 31, 30), get(t, 33, 31, 29), get(t, 36, 31, 25)]), label + ': the directions are given once and stay');
  }
  return { door, lad, stair };
}

(async () => {
  if (process.argv.includes('--make-old-save')) { await makeOldSave(); return; }
  await stairsSection();
  await doorSection();
  await putSection();
  {
    const guard = 'if (!is_none(m) && (cell_hits_body(x, y, z) || creature_in_cell(x, y, z))) { return false; }';
    const c0 = L.cartSource(REPO);
    if (c0.split(guard).length !== 2) throw new Error('control: the guard of the merge is not in the bundle once');
    const o = await boot(mk(c0.replace(guard, '')));
    o.s.cmd(2); o.s.tick(0); arena(o.s);
    muted = true; const r = onSlab(o.s, false); muted = false;
    check(r.now === B.BOARDS && r.viol > 0, 'control: without the guard the block closes round you (the cell holds ' + r.now + ', ' + r.viol + ' ticks inside a cube), which the check above refuses');
  }
  await ladderSection();
  const cart = L.cartSource(REPO);
  await oldSection(mk(cart), 'old world', true);
  const keep = 'if (ver == 2) { turn_old(a, HDR_BYTES); }';
  if (cart.split(keep).length !== 2) throw new Error('control: the turn of version 2 is not in the bundle once');
  muted = true;
  const r0 = await oldSection(mk(cart.replace(keep, 'if (ver == 2) { }')), 'control (no turn)', false);
  muted = false;
  check(r0.door === B.DOOR && r0.lad === B.LADDER, 'control: a cart that leaves turn_old out keeps the plain ids, which the old-world check above refuses (' + r0.door + ', ' + r0.lad + ')');
  if (fails) { console.log('cairnlight_shapes_test: ' + fails + ' FAILED of ' + checks); process.exit(1); }
  console.log('cairnlight_shapes_test: PASS (' + checks + ' checks)');
})().catch((e) => { console.error(e); process.exit(1); });
