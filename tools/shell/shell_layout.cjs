'use strict';
/* JS oracle of the Ember Pocket two-mode border layout and hit test (console/shell/shell_spec.json).
   The C++ (console/shell/shell_layout.hpp) must give the same integers; console/tests/shell_layout_vectors.json is generated from this file.
   All math is integer: every operand is non-negative where a Math.floor is applied, there are no shifts, and every product stays below 2^53.
   Units: cu = 1/100 of the shell width at u = 1; px(shw, cu) is whole pixels of a shell shw pixels wide; Q3 = 1/8 pixel; Q16 = 1/65536.
     layout(spec, Embed, border, W, H, fit) -> { mode: 'bare'|'handheld'|'full', border, w, h, cells, screen, shell, crop_y (-1 = none), stripe (0|1), web, controls }
     hitTarget(spec, L, x, y) -> 'none'|'dpad'|'a'|'b'|'start'|'select'|'menu'|'hints'  (pointer pixel x, y; full mode only)
     targetBits(spec, L, target, x, y) -> the button bits of the pointer on that target (d-pad: left 1, right 2, up 4, down 8; a 16, b 32, start 64, select 128, menu 192) */

const SRC_W = 160, SRC_H = 144;

const px = (shw, cu) => Math.floor((shw * cu + 5000) / 10000);
const q3 = (shw, cu) => Math.floor((shw * cu * 8 + 5000) / 10000);

// compute_viewport of console/native/pocket_sdl.cpp, for a 160x144 source. cells: the integer scale when that branch was taken, else 0.
function viewportRect(W, H, fit) {
  if (W <= 0 || H <= 0) return { x: 0, y: 0, w: SRC_W, h: SRC_H, cells: 0 };
  if (!fit) {
    const scale = Math.min(Math.floor(W / SRC_W), Math.floor(H / SRC_H));
    if (scale >= 1) {
      const dw = SRC_W * scale, dh = SRC_H * scale;
      if (dw * 4 >= W * 3 || dh * 4 >= H * 3) return { x: Math.floor((W - dw) / 2), y: Math.floor((H - dh) / 2), w: dw, h: dh, cells: scale };
    }
  }
  const s = Math.min(W / SRC_W, H / SRC_H);
  const dw = Math.max(1, Math.round(SRC_W * s)), dh = Math.max(1, Math.round(SRC_H * s));
  return { x: Math.floor((W - dw) / 2), y: Math.floor((H - dh) / 2), w: dw, h: dh, cells: 0 };
}

// shell width of a screen rect that is sw pixels wide (the same double expression as embed.js fitShell and the C++)
const shellWidthFor = (spec, screenW) => Math.ceil(screenW / spec.web.screen_share) + 1;

// the smallest window that gets a full-mode border at k cells per screen pixel (dpr 1)
function fullWindowForScale(spec, k) {
  const shellW = shellWidthFor(spec, SRC_W * k);
  return { w: shellW + 2 * spec.web.margin_px, h: Math.ceil(shellW * spec.web.fit_aspect) + 2 * spec.web.margin_px };
}

function placeScreen(spec, shw, screen) {
  const wx0 = px(shw, spec.well.rect[0]), wx1 = px(shw, spec.well.rect[2]), wy0 = px(shw, spec.well.rect[1]), wy1 = px(shw, spec.well.rect[3]);
  return { x: wx0 + Math.floor(((wx1 - wx0) - screen.w) / 2), y: wy0 + Math.floor(((wy1 - wy0) - screen.h) / 2) };
}

function layout(spec, Embed, border, W, H, fit) {
  const L = {
    mode: 'bare', border: border, w: W, h: H, fit: fit ? 1 : 0, cells: 0, screen: { x: 0, y: 0, w: 0, h: 0 },
    shell: { x: 0, y: 0, w: 0, h: 0 }, crop_y: -1, stripe: 0, web: { cells: 0, screenW: 0, shellW: 0 }, controls: { x0: 0, y0: 0, x1: 0, y1: 0 }
  };
  if (border === 'full' && !fit) {
    const p = Embed.plan('game', W, H, 1, true);
    if (p.shell) L.web = { cells: p.screenW / SRC_W, screenW: p.screenW, shellW: p.shellW };
    if (p.shell && p.screenW / SRC_W >= 2) {
      const shw = p.shellW, cells = p.screenW / SRC_W;
      const shellH = px(shw, spec.shell.h);
      const sx = Math.floor((W - shw) / 2), sy = Math.floor((H - shellH) / 2);
      const screen = { w: SRC_W * cells, h: SRC_H * cells };
      const off = placeScreen(spec, shw, screen);
      L.mode = 'full'; L.cells = cells;
      L.screen = { x: sx + off.x, y: sy + off.y, w: screen.w, h: screen.h };
      L.shell = { x: sx, y: sy, w: shw, h: shellH };
      const cr = spec.controls_rect;
      L.controls = { x0: Math.max(0, sx), y0: Math.max(0, sy + px(shw, cr[1]) - 2), x1: Math.min(W, sx + shw), y1: Math.min(H, sy + shellH) };
      return L;
    }
  }
  const hh = viewportRect(W, H, fit);
  const m = [hh.x, hh.y, W - (hh.x + hh.w), H - (hh.y + hh.h)];
  if (fit || hh.cells === 0 || m.every((v) => v < 2)) { L.screen = { x: hh.x, y: hh.y, w: hh.w, h: hh.h }; L.cells = hh.cells; return L; }
  const shw = shellWidthFor(spec, hh.w);
  const off = placeScreen(spec, shw, hh);
  const sx = hh.x - off.x, sy = hh.y - off.y;
  L.mode = 'handheld'; L.cells = hh.cells;
  L.screen = { x: hh.x, y: hh.y, w: hh.w, h: hh.h };
  L.shell = { x: sx, y: sy, w: shw, h: px(shw, spec.shell.h) };
  L.crop_y = sy + px(shw, spec.handheld_crop_y);
  const r = spec.stripe.rect;
  const x0 = sx + px(shw, r[0]), y0 = sy + px(shw, r[1]), x1 = sx + px(shw, r[2]), y1 = sy + px(shw, r[3]);
  L.stripe = x0 >= 0 && y0 >= 0 && x1 <= W && y1 <= H ? 1 : 0;
  return L;
}

// ---- hit test (full mode only), in Q3 window coordinates ----
const BIT_L = 1, BIT_R = 2, BIT_U = 4, BIT_D = 8;

// pointer pixel (x, y): its centre in Q3 is (x*8+4, y*8+4)
function geometry(spec, L) {
  const shw = L.shell.w, bx = L.shell.x * 8, by = L.shell.y * 8;
  const X = (cu) => bx + q3(shw, cu), Y = (cu) => by + q3(shw, cu), S = (cu) => q3(shw, cu);
  const rect = (r) => [X(r[0]), Y(r[1]), X(r[2]), Y(r[3])];
  const g = { dpad: rect(spec.dpad.rect) };
  for (const b of spec.buttons) g[b.id] = { cx: X(b.circle[0]), cy: Y(b.circle[1]), r: S(b.circle[2]) };
  for (const p of spec.pills) {
    g[p.id] = { cx: X(p.c[0]), cy: Y(p.c[1]), hx: S(p.half[0] + p.hit_pad[0]), hy: S(p.half[1] + p.hit_pad[1]), cos: p.cos_q16, sin: p.sin_q16 };
    g[p.id].r = g[p.id].hy;                                  // a stadium
  }
  const mn = spec.native_only.menu, pad = mn.hit_pad;
  g.menu = rect([mn.rect[0] - pad, mn.rect[1] - pad, mn.rect[2] + pad, mn.rect[3] + pad]);
  const h = spec.native_only.hints;
  g.hints = { cx: X(h.circle[0]), cy: Y(h.circle[1]), r: S(h.circle[2] + h.hit_pad) };
  return g;
}

const inCircle = (c, pX, pY) => { const dx = pX - c.cx, dy = pY - c.cy; return dx * dx + dy * dy <= c.r * c.r; };
const inRect = (r, pX, pY) => pX >= r[0] && pX < r[2] && pY >= r[1] && pY < r[3];

// RotRRect: lx = dx*c + dy*s, ly = -dx*s + dy*c in Q3*Q16. (1) box reject, then (2) the corner test on the values divided by 256.
function inRotRRect(p, pX, pY) {
  const dx = pX - p.cx, dy = pY - p.cy;
  const lx = Math.abs(dx * p.cos + dy * p.sin), ly = Math.abs(-dx * p.sin + dy * p.cos);
  if (lx > p.hx * 65536 || ly > p.hy * 65536) return false;
  const ex = lx - (p.hx - p.r) * 65536, ey = ly - (p.hy - p.r) * 65536;
  if (ex > 0 && ey > 0) {
    const a = Math.floor(ex / 256), b = Math.floor(ey / 256), r = p.r * 256;
    return a * a + b * b <= r * r;
  }
  return true;
}

function hitTarget(spec, L, x, y) {
  if (L.mode !== 'full') return 'none';
  if (!(x >= 0 && y >= 0 && x < L.w && y < L.h)) return 'none';
  if (x < L.shell.x || y < L.shell.y || x >= L.shell.x + L.shell.w || y >= L.shell.y + L.shell.h) return 'none';
  const g = geometry(spec, L), pX = x * 8 + 4, pY = y * 8 + 4;
  for (const t of spec.hit_order) {
    const hit = t === 'dpad' || t === 'menu' ? inRect(g[t], pX, pY) : t === 'hints' || t === 'a' || t === 'b' ? inCircle(g[t], pX, pY) : inRotRRect(g[t], pX, pY);
    if (hit) return t;
  }
  return 'none';
}

function targetBits(spec, L, target, x, y) {
  if (target === 'dpad') {
    const r = geometry(spec, L).dpad, pX = x * 8 + 4, pY = y * 8 + 4;
    // dx*4 < -hw with dx = pX - (x0+x1)/2 and hw = (x1-x0)/2, multiplied by 2 so that nothing is halved
    let dx2 = 2 * pX - (r[0] + r[2]), dy2 = 2 * pY - (r[1] + r[3]);
    const w = r[2] - r[0], h = r[3] - r[1], ax = Math.abs(dx2), ay = Math.abs(dy2);
    if (ax * 5 <= ay * 3) dx2 = 0;           // the weaker axis counts only past three fifths of the stronger one: a thumb a little beside the arm means the arm
    if (ay * 5 <= ax * 3) dy2 = 0;
    let bits = 0;
    if (dx2 * 4 < -w) bits |= BIT_L;
    if (dx2 * 4 > w) bits |= BIT_R;
    if (dy2 * 4 < -h) bits |= BIT_U;
    if (dy2 * 4 > h) bits |= BIT_D;
    return bits;
  }
  if (target === 'menu') return 192;
  if (target === 'hints' || target === 'none') return 0;
  const b = spec.buttons.concat(spec.pills).find((e) => e.id === target);
  return b ? 1 << b.bit : 0;
}

// ---- Ember Pocket Plus (EP-16+) upright oracle (spec.plus) ----
function isqrtInt(n) {
  if (n <= 0) return 0;
  if (n === 1) return 1;
  let x = BigInt(n);
  let r = 1n << BigInt(Math.ceil(x.toString(2).length / 2));
  while (true) {
    const nr = (r + x / r) / 2n;
    if (nr >= r) return Number(r);
    r = nr;
  }
}

function stickAxisValue(raw, dz) {
  let a = raw < 0 ? -raw : raw;
  if (a > 32767) a = 32767;
  if (a <= dz) return 0;
  const v = Math.floor(((a - dz) * 127 + Math.floor((32767 - dz) / 2)) / (32767 - dz));
  return raw < 0 ? -v : v;
}

function fitShellPlus(pspec, availW, availH) {
  const share = pspec.web.screen_share, aspect = pspec.web.fit_aspect, minW = pspec.web.min_screen_w;
  let cells = Math.floor(Math.min(availW * share, availH * share / aspect) * 1.0 / SRC_W);
  while (cells >= 1) {
    const screenW = Math.ceil(SRC_W * cells / 1.0);
    const shellW = Math.ceil(screenW / share) + 1;
    if (shellW <= availW && shellW * aspect <= availH) {
      if (screenW >= minW) return { cells: cells, screenW: screenW, shellW: shellW };
      return { cells: 0, screenW: 0, shellW: 0 };
    }
    cells--;
  }
  return { cells: 0, screenW: 0, shellW: 0 };
}

function shellWidthForPlus(pspec, screenW) {
  return Math.ceil(screenW / pspec.web.screen_share) + 1;
}

function fullWindowForScalePlus(pspec, k) {
  const shellW = shellWidthForPlus(pspec, SRC_W * k);
  return { w: shellW + 2 * pspec.web.margin_px, h: Math.ceil(shellW * pspec.web.fit_aspect) + 2 * pspec.web.margin_px };
}

function placeScreenPlus(pspec, shw, screen) {
  const wx0 = px(shw, pspec.well.rect[0]), wx1 = px(shw, pspec.well.rect[2]), wy0 = px(shw, pspec.well.rect[1]), wy1 = px(shw, pspec.well.rect[3]);
  return { x: wx0 + Math.floor(((wx1 - wx0) - screen.w) / 2), y: wy0 + Math.floor(((wy1 - wy0) - screen.h) / 2) };
}

function layoutPlus(pspec, border, W, H, fit) {
  const L = {
    kind: 'plus', mode: 'bare', border: border, w: W, h: H, fit: fit ? 1 : 0, cells: 0, screen: { x: 0, y: 0, w: 0, h: 0 },
    shell: { x: 0, y: 0, w: 0, h: 0 }, crop_y: -1, stripe: 0, web: { cells: 0, screenW: 0, shellW: 0 }, controls: { x0: 0, y0: 0, x1: 0, y1: 0 }
  };
  if (border === 'full' && !fit) {
    const wf = fitShellPlus(pspec, W - 2 * pspec.web.margin_px, H - 2 * pspec.web.margin_px);
    L.web = wf;
    if (wf.cells >= 2) {
      const shw = wf.shellW, cells = wf.cells;
      const shellH = px(shw, pspec.shell.h);
      const sx = Math.floor((W - shw) / 2), sy = Math.floor((H - shellH) / 2);
      const screen = { w: SRC_W * cells, h: SRC_H * cells };
      const off = placeScreenPlus(pspec, shw, screen);
      L.mode = 'full'; L.cells = cells;
      L.screen = { x: sx + off.x, y: sy + off.y, w: screen.w, h: screen.h };
      L.shell = { x: sx, y: sy, w: shw, h: shellH };
      L.controls = { x0: Math.max(0, sx), y0: Math.max(0, sy), x1: Math.min(W, sx + shw), y1: Math.min(H, sy + shellH) };
      return L;
    }
  }
  const hh = viewportRect(W, H, fit);
  const m = [hh.x, hh.y, W - (hh.x + hh.w), H - (hh.y + hh.h)];
  if (fit || hh.cells === 0 || m.every((v) => v < 2)) { L.screen = { x: hh.x, y: hh.y, w: hh.w, h: hh.h }; L.cells = hh.cells; return L; }
  const shw = shellWidthForPlus(pspec, hh.w);
  const off = placeScreenPlus(pspec, shw, hh);
  const sx = hh.x - off.x, sy = hh.y - off.y;
  L.mode = 'handheld'; L.cells = hh.cells;
  L.screen = { x: hh.x, y: hh.y, w: hh.w, h: hh.h };
  L.shell = { x: sx, y: sy, w: shw, h: px(shw, pspec.shell.h) };
  L.crop_y = sy + px(shw, pspec.handheld_crop_y);
  const r = pspec.stripe.rect;
  const x0 = sx + px(shw, r[0]), y0 = sy + px(shw, r[1]), x1 = sx + px(shw, r[2]), y1 = sy + px(shw, r[3]);
  L.stripe = x0 >= 0 && y0 >= 0 && x1 <= W && y1 <= H ? 1 : 0;
  return L;
}

function geometryPlus(pspec, L) {
  const shw = L.shell.w, bx = L.shell.x * 8, by = L.shell.y * 8;
  const X = (cu) => bx + q3(shw, cu), Y = (cu) => by + q3(shw, cu), S = (cu) => q3(shw, cu);
  const rect = (r) => [X(r[0]), Y(r[1]), X(r[2]), Y(r[3])];
  const g = { dpad: rect(pspec.dpad.rect) };
  for (const w of pspec.wings) g[w.id] = rect(w.hit_rect);
  for (const s of pspec.sticks) g[s.id] = { cx: X(s.circle[0]), cy: Y(s.circle[1]), r: S(s.circle[2]), travel: S(s.travel_r), dz: s.deadzone_raw };
  for (const c of pspec.stick_clicks) g[c.id] = rect([c.rect[0] - c.hit_pad[0], c.rect[1] - c.hit_pad[1], c.rect[2] + c.hit_pad[0], c.rect[3] + c.hit_pad[1]]);
  for (const b of pspec.buttons) g[b.id] = { cx: X(b.circle[0]), cy: Y(b.circle[1]), r: S(b.circle[2]) };
  for (const p of pspec.pills) {
    g[p.id] = { cx: X(p.c[0]), cy: Y(p.c[1]), hx: S(p.half[0] + p.hit_pad[0]), hy: S(p.half[1] + p.hit_pad[1]), cos: p.cos_q16, sin: p.sin_q16 };
    g[p.id].r = g[p.id].hy;
  }
  const mn = pspec.native_only.menu, pad = mn.hit_pad;
  g.menu = rect([mn.rect[0] - pad, mn.rect[1] - pad, mn.rect[2] + pad, mn.rect[3] + pad]);
  const h = pspec.native_only.hints;
  g.hints = { cx: X(h.circle[0]), cy: Y(h.circle[1]), r: S(h.circle[2] + h.hit_pad) };
  return g;
}

function hitTargetPlus(pspec, L, x, y) {
  if (L.mode !== 'full') return 'none';
  if (!(x >= 0 && y >= 0 && x < L.w && y < L.h)) return 'none';
  if (x < L.shell.x || y < L.shell.y || x >= L.shell.x + L.shell.w || y >= L.shell.y + L.shell.h) return 'none';
  const g = geometryPlus(pspec, L), pX = x * 8 + 4, pY = y * 8 + 4;
  for (const t of pspec.hit_order) {
    let hit = false;
    if (t === 'dpad' || t === 'menu' || t === 'l1' || t === 'l2' || t === 'r1' || t === 'r2' || t === 'l3' || t === 'r3') hit = inRect(g[t], pX, pY);
    else if (t === 'hints' || t === 'a' || t === 'b' || t === 'x' || t === 'y' || t === 'stick_l' || t === 'stick_r') hit = inCircle(g[t], pX, pY);
    else hit = inRotRRect(g[t], pX, pY);
    if (hit) return t;
  }
  return 'none';
}

function targetBitsPlus(pspec, L, target, x, y) {
  if (target === 'dpad') {
    const r = geometryPlus(pspec, L).dpad, pX = x * 8 + 4, pY = y * 8 + 4;
    let dx2 = 2 * pX - (r[0] + r[2]), dy2 = 2 * pY - (r[1] + r[3]);
    const w = r[2] - r[0], h = r[3] - r[1], ax = Math.abs(dx2), ay = Math.abs(dy2);
    if (ax * 5 <= ay * 3) dx2 = 0;
    if (ay * 5 <= ax * 3) dy2 = 0;
    let bits = 0;
    if (dx2 * 4 < -w) bits |= BIT_L;
    if (dx2 * 4 > w) bits |= BIT_R;
    if (dy2 * 4 < -h) bits |= BIT_U;
    if (dy2 * 4 > h) bits |= BIT_D;
    return bits;
  }
  if (target === 'menu') return pspec.native_only.menu.bits;
  if (target === 'hints' || target === 'none' || target === 'stick_l' || target === 'stick_r') return 0;
  const all = pspec.buttons.concat(pspec.pills, pspec.wings, pspec.stick_clicks);
  const b = all.find((e) => e.id === target);
  return b ? 1 << b.bit : 0;
}

function stickAxesPlus(pspec, L, target, x, y) {
  if (target !== 'stick_l' && target !== 'stick_r') return [0, 0];
  const s = geometryPlus(pspec, L)[target];
  const travel = s.travel > 0 ? s.travel : 1;
  const lim = travel * 64;
  let dx = x * 8 + 4 - s.cx, dy = y * 8 + 4 - s.cy;
  if (dx > lim) dx = lim; else if (dx < -lim) dx = -lim;
  if (dy > lim) dy = lim; else if (dy < -lim) dy = -lim;
  const d2 = dx * dx + dy * dy, t2 = travel * travel;
  let rx, ry;
  if (d2 > t2) {
    const d = isqrtInt(d2);
    rx = Math.trunc(dx * 32767 / d);
    ry = Math.trunc(dy * 32767 / d);
  } else {
    rx = Math.trunc(dx * 32767 / travel);
    ry = Math.trunc(dy * 32767 / travel);
  }
  if (rx > 32767) rx = 32767; else if (rx < -32767) rx = -32767;
  if (ry > 32767) ry = 32767; else if (ry < -32767) ry = -32767;
  return [stickAxisValue(rx, s.dz), stickAxisValue(ry, s.dz)];
}

module.exports = { px, q3, viewportRect, shellWidthFor, fullWindowForScale, layout, hitTarget, targetBits, geometry,
                   isqrtInt, stickAxisValue, fitShellPlus, shellWidthForPlus, fullWindowForScalePlus, layoutPlus, geometryPlus, hitTargetPlus, targetBitsPlus, stickAxesPlus };
