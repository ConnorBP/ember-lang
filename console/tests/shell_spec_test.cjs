#!/usr/bin/env node
// shell_spec_test.cjs <REPO>
// The Ember Pocket border spec and its JS oracle (console/shell/shell_spec.json, tools/shell/shell_layout.cjs, tools/shell/gen_shell_spec.cjs):
//  - the generated files are current and console.css still derives the spec (gen_shell_spec.cjs --check);
//  - the oracle reproduces the worked numbers of the plan (hard-coded here, not read from the vectors file);
//  - the hit test gives the hand-derived facts (the rotation of the pills, the d-pad zones, the hit order, the gap above A);
//  - embed.js still plans the same layouts and its constants equal the spec's web block.
// The C++ (pocket_shell_test) must match the same oracle through console/tests/shell_layout_vectors.json.
'use strict';
const fs = require('fs'), path = require('path'), cp = require('child_process');
const REPO = path.resolve(process.argv[2] || '.');
const spec = JSON.parse(fs.readFileSync(path.join(REPO, 'console/shell/shell_spec.json'), 'utf8'));
const O = require(path.join(REPO, 'tools/shell/shell_layout.cjs'));
const Embed = require(path.join(REPO, 'web/console/embed.js'));

let failures = 0;
function eq(a, b, what) { const x = JSON.stringify(a), y = JSON.stringify(b); if (x !== y) throw new Error(what + ': got ' + x + ', want ' + y); }
function test(name, fn) { try { fn(); console.log('ok   ' + name); } catch (e) { failures++; console.log('FAIL ' + name + ': ' + e.message); } }

test('gen_shell_spec.cjs --check exits 0 (outputs current, console.css derives the spec)', () => {
  const r = cp.spawnSync(process.execPath, [path.join(REPO, 'tools/shell/gen_shell_spec.cjs'), '--check', REPO], { encoding: 'utf8' });
  if (r.status !== 0) throw new Error('exit ' + r.status + '\n' + r.stdout + r.stderr);
});

const rect = (L) => [L.screen.x, L.screen.y, L.screen.w, L.screen.h];
const lay = (b, w, h, fit) => O.layout(spec, Embed, b, w, h, fit || 0);

test('worked layouts (handheld)', () => {
  let L = lay('handheld', 640, 480);
  eq([L.mode, L.cells, rect(L), [L.shell.x, L.shell.y, L.shell.w], L.crop_y, L.stripe], ['handheld', 3, [80, 24, 480, 432], [16, -55, 608], 484, 0], 'handheld 640x480');
  L = lay('handheld', 720, 720);
  eq([L.mode, L.cells, rect(L), [L.shell.x, L.shell.y, L.shell.w], L.crop_y, L.stripe], ['handheld', 4, [40, 72, 640, 576], [-45, -34, 810], 684, 1], 'handheld 720x720');
  L = lay('handheld', 640, 480, 1);
  eq([L.mode, rect(L)], ['bare', [53, 0, 533, 480]], 'handheld 640x480 --fit');
});

test('worked layouts (full)', () => {
  const want = [
    [1080, 1920, 5, [140, 423, 800, 720], [34, 291, 1012], [5, 800, 1012]],
    [1179, 2556, 5, [189, 741, 800, 720], [83, 609, 1012], [5, 800, 1012]],
    [720, 720, 2, [200, 144, 320, 288], [157, 91, 406], [2, 320, 406]],
    [1920, 1080, 3, [720, 217, 480, 432], [656, 138, 608], [3, 480, 608]]
  ];
  for (const [w, h, cells, scr, shell, web] of want) {
    const L = lay('full', w, h);
    eq([L.mode, L.cells, rect(L), [L.shell.x, L.shell.y, L.shell.w], [L.web.cells, L.web.screenW, L.web.shellW], L.crop_y], ['full', cells, scr, shell, web, -1], 'full ' + w + 'x' + h);
  }
  let L = lay('full', 640, 480);
  eq([L.mode, L.cells, rect(L), [L.web.cells, L.web.screenW, L.web.shellW]], ['handheld', 3, [80, 24, 480, 432], [1, 160, 204]], 'full 640x480 falls back to handheld');
  L = lay('full', 1080, 1920, 1);
  eq([L.mode, L.web.cells], ['bare', 0], 'full 1080x1920 --fit is bare');
});

test('degenerate windows do not crash and stay bare or clipped', () => {
  for (const [w, h] of [[1, 1], [0, 0], [159, 143], [161, 145], [641, 481], [1081, 1921]]) for (const b of ['handheld', 'full']) {
    const L = lay(b, w, h);
    if (!['bare', 'handheld', 'full'].includes(L.mode)) throw new Error('mode');
  }
  eq(lay('handheld', 0, 0).mode, 'bare', '0x0');
  eq(lay('handheld', 159, 143).mode, 'bare', '159x143');
});

test('control centres at full 1080x1920 (the hit test hits each one)', () => {
  const L = lay('full', 1080, 1920);
  for (const [t, x, y] of [['a', 927, 1363], ['b', 745, 1454], ['start', 555, 1346], ['select', 510, 1488], ['menu', 894, 1234], ['hints', 145, 1234]]) eq(O.hitTarget(spec, L, x, y), t, t + ' centre');
  // the d-pad box 105..419 x 1280..1593
  const R = O.geometry(spec, L).dpad.map((v) => v / 8);
  eq([Math.round(R[0]), Math.round(R[1]), Math.round(R[2]), Math.round(R[3])], [105, 1280, 419, 1593], 'd-pad box');
  for (const [x, y] of [[107, 1437], [416, 1437], [262, 1283], [262, 1590]]) eq(O.hitTarget(spec, L, x, y), 'dpad', 'inside the d-pad at ' + x + ',' + y);
  for (const [x, y] of [[100, 1437], [425, 1437], [262, 1275], [262, 1600]]) if (O.hitTarget(spec, L, x, y) === 'dpad') throw new Error('outside the d-pad at ' + x + ',' + y);
  const L2 = lay('full', 1179, 2556);
  for (const [t, x, y] of [['a', 976, 1681], ['b', 794, 1772], ['start', 604, 1664], ['select', 559, 1806], ['menu', 943, 1552], ['hints', 194, 1552]]) eq(O.hitTarget(spec, L2, x, y), t, t + ' centre (1179x2556)');
});

test('full_window_for_scale 2..5 is minimal', () => {
  const want = { 2: [430, 564], 3: [632, 833], 4: [834, 1102], 5: [1036, 1370] };
  for (const k of [2, 3, 4, 5]) {
    const w = O.fullWindowForScale(spec, k);
    eq([w.w, w.h], want[k], 'window for ' + k);
    eq(lay('full', w.w, w.h).cells, k, 'cells at the window for ' + k);
    const smaller = [lay('full', w.w - 1, w.h), lay('full', w.w, w.h - 1)];
    for (const s of smaller) if (s.mode === 'full' && s.cells >= k) throw new Error('one px less still gives ' + k + ' cells');
  }
});

// Hand-derived hit facts, at a shell 10000 px wide so that 1 px = 1 cu (the point is the pixel; its centre is half a cu further).
const H = { mode: 'full', w: 10100, h: 13400, shell: { x: 50, y: 40, w: 10000, h: 13218 } };
const at = (cx, cy) => O.hitTarget(spec, H, 50 + cx, 40 + cy);
const bitsAt = (cx, cy) => O.targetBits(spec, H, at(cx, cy), 50 + cx, 40 + cy);
const start = spec.pills.find((p) => p.id === 'start').c;

test('the pills are rotated -24 degrees (the right end up): START +-(600,267)', () => {
  eq(at(start[0] + 600, start[1] - 267), 'start', '+600,-267 hits');
  eq(at(start[0] + 600, start[1] + 267), 'none', '+600,+267 misses');
  eq(at(start[0] - 600, start[1] + 267), 'start', '-600,+267 hits');
  eq(at(start[0] - 600, start[1] - 267), 'none', '-600,-267 misses');
});

test('each control centre hits itself; bits are the button bits', () => {
  for (const b of spec.buttons) { eq(at(b.circle[0], b.circle[1]), b.id, b.id); eq(bitsAt(b.circle[0], b.circle[1]), 1 << b.bit, b.id + ' bit'); }
  for (const p of spec.pills) { eq(at(p.c[0], p.c[1]), p.id, p.id); eq(bitsAt(p.c[0], p.c[1]), 1 << p.bit, p.id + ' bit'); }
  const m = spec.native_only.menu.rect;
  eq(at((m[0] + m[2]) / 2, (m[1] + m[3]) / 2), 'menu', 'menu');
  eq(bitsAt((m[0] + m[2]) / 2, (m[1] + m[3]) / 2), 192, 'menu bits');
  eq(at(spec.native_only.hints.circle[0], spec.native_only.hints.circle[1] - 100), 'hints', 'hints');
  eq(bitsAt(spec.native_only.hints.circle[0], spec.native_only.hints.circle[1] - 100), 0, 'hints bits');
});

test('d-pad: deadzone, left, diagonal', () => {
  const [x0, y0, x1, y1] = spec.dpad.rect, cx = (x0 + x1) / 2, cy = (y0 + y1) / 2, half = (x1 - x0) / 2;
  eq(at(cx, cy), 'dpad', 'centre is the d-pad');
  eq(bitsAt(cx, cy), 0, 'centre is the deadzone');
  eq(bitsAt(cx - Math.round(0.3 * half), cy), 1, '0.3 half left of the centre is Left only');
  eq(bitsAt(cx + Math.round(0.3 * half), cy), 2, '0.3 half right is Right only');
  eq(bitsAt(cx, cy - Math.round(0.3 * half)), 4, 'up');
  eq(bitsAt(cx, cy + Math.round(0.3 * half)), 8, 'down');
  eq(bitsAt(cx - Math.round(0.2 * half), cy), 0, '0.2 half is still the deadzone');
  eq(bitsAt(cx + Math.round(0.3 * half), cy - Math.round(0.7 * half)), 4, 'a thumb on the Up arm, a little to the right, is Up only');
  eq(bitsAt(cx + Math.round(0.5 * half), cy - Math.round(0.7 * half)), 4 | 2, 'well to the right it is Up+Right');
  eq(bitsAt(x0 + 20, y0 + 20), 1 | 4, 'the corner is Left+Up');
  eq(bitsAt(x1 - 20, y1 - 20), 2 | 8, 'the opposite corner is Right+Down');
});

test('hit_order: the d-pad beats the ? pad where they overlap', () => {
  const h = spec.native_only.hints.circle, r = spec.dpad.rect;
  // a point inside the ? pad (r = 300 + 200) and inside the d-pad rect
  const x = h[0], y = r[1] + 20;
  if (Math.hypot(x - h[0], y - h[1]) > h[2] + spec.native_only.hints.hit_pad) throw new Error('the probe point is not in the ? pad');
  eq(at(x, y), 'dpad', 'overlap');
  eq(at(h[0], r[1] - 100), 'hints', 'just above the d-pad it is the ? pad');
});

test('the gap between MENU (padded bottom 9668) and A (top 9768) hits nothing', () => {
  const a = spec.buttons.find((b) => b.id === 'a').circle;
  eq(spec.native_only.menu.rect[3] + spec.native_only.menu.hit_pad, 9668, 'MENU padded bottom');
  eq(a[1] - a[2], 9768, 'A top');
  eq(at(a[0], 9718), 'none', 'in the gap');
  eq(at(a[0], 9640), 'menu', 'inside the MENU pad');
  eq(at(a[0], 9790), 'a', 'inside A');
});

test('points outside the window or the shell are none, negative coordinates included', () => {
  const L = lay('full', 1080, 1920);
  for (const [x, y] of [[-1, -1], [-5, 1400], [1080, 1920], [1080, 1400], [500, 1920], [500, -1], [1 << 28, 0], [0, 0], [10, 1300], [1079, 1919]]) eq(O.hitTarget(spec, L, x, y), 'none', x + ',' + y);
  eq(O.hitTarget(spec, lay('handheld', 640, 480), 300, 300), 'none', 'handheld ignores pointers');
  eq(O.hitTarget(spec, lay('full', 1080, 1920, 1), 300, 300), 'none', 'bare ignores pointers');
});

test('embed.js still plans the same layouts and its constants are the spec web block', () => {
  const p = Embed.plan('game', 1280, 720, 1, true);
  eq([p.screenW, p.shellW, p.shell], [320, 406, true], 'plan game 1280x720');
  const js = fs.readFileSync(path.join(REPO, 'web/console/embed.js'), 'utf8');
  const m = /const SHELL_SCREEN_SHARE = ([0-9.]+), SHELL_ASPECT = ([0-9.]+), SHELL_MARGIN = ([0-9]+), SHELL_MIN_SCREEN_W = ([0-9]+);/.exec(js);
  if (!m) throw new Error('the SHELL_ constants line of embed.js');
  eq([+m[1], +m[2], +m[3], +m[4]], [spec.web.screen_share, spec.web.fit_aspect, spec.web.margin_px, spec.web.min_screen_w], 'embed.js constants');
  const ph = /SHELL_RATIO: ([0-9.]+),/.exec(fs.readFileSync(path.join(REPO, 'web/console/phone_shell.js'), 'utf8'));
  if (!ph) throw new Error('SHELL_RATIO of phone_shell.js');
  eq(+ph[1], spec.web.page_shell_ratio, 'phone_shell.js SHELL_RATIO');
});

if (failures) { console.log('shell_spec_test: ' + failures + ' FAILED'); process.exit(1); }
console.log('shell_spec_test: PASS');
