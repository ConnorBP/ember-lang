// Pictures of every command at three scales, compared by exact pixels (plan section 9 C): the renderer alone, no host. Expected places are worked out from
// the scale here, not taken from the renderer. A control for each guard: the clip taken away, the view's own scissor taken away.
import { FONT_3X5 } from '../../host/font.mjs';

const BG = [16, 24, 32, 255], RED = [255, 0, 0, 255], GREEN = [0, 255, 0, 255], BLUE = [0, 0, 255, 255], WHITE = [255, 255, 255, 255], BORDER = [64, 0, 128, 255];
const hex = (c) => '0x' + ((c[0] << 24 | c[1] << 16 | c[2] << 8 | c[3]) >>> 0).toString(16).padStart(8, '0');
const close = (a, b, tol = 0) => a.every((v, i) => Math.abs(v - b[i]) <= tol);
// a sprite of 4 x 3 texels: r g b w / transparent row / w b g r
const TEX = [[255, 0, 0, 255], [0, 255, 0, 255], [0, 0, 255, 255], [255, 255, 255, 255], [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 0], [0, 0, 0, 0], [255, 255, 255, 255], [0, 0, 255, 255], [0, 255, 0, 255], [255, 0, 0, 255]];
const SPRITE = { id: 3, width: 4, height: 3, pixels: TEX.flat() };

// the geometry of a case: the view, the window, the pixel ratio; where unit (ux, uy) from the middle of the view lies on the device
function geometry(c) {
  const scale = Math.min(c.cssW / c.view.width, c.cssH / c.view.height), S = scale * c.ratio;
  const bw = c.view.width * S, bh = c.view.height * S, W = Math.round(c.cssW * c.ratio), H = Math.round(c.cssH * c.ratio);
  const ox = c.view.mode === 1 ? W / 2 : W / 2, oy = H / 2;
  return { S, W, H, ox, oy, left: c.view.mode === 1 ? 0 : (W - bw) / 2, top: c.view.mode === 1 ? 0 : (H - bh) / 2, right: c.view.mode === 1 ? W : (W + bw) / 2, bottom: c.view.mode === 1 ? H : (H + bh) / 2, X: (u) => ox + u * S, Y: (u) => oy + u * S };
}

// the cases: window and view chosen so that the scale is 2, 3 and 4 device pixels a unit at ratio 1, and 2 and 3 css pixels at ratio 2 (device 4 and 6)
export const CASES = [
  { name: 'scale 2, ratio 1', cssW: 240, cssH: 120, ratio: 1, view: { width: 100, height: 60, mode: 0 } },
  { name: 'scale 3, ratio 1', cssW: 330, cssH: 180, ratio: 1, view: { width: 100, height: 60, mode: 0 } },
  { name: 'scale 2, ratio 2 (4 device pixels a unit)', cssW: 240, cssH: 120, ratio: 2, view: { width: 100, height: 60, mode: 0 } },
  { name: 'scale 1.5, ratio 2 (3 device pixels a unit)', cssW: 150, cssH: 90, ratio: 2, view: { width: 100, height: 60, mode: 0 } },
  { name: 'expand, scale 2, ratio 1', cssW: 240, cssH: 120, ratio: 1, view: { width: 100, height: 60, mode: 1 } },
];

async function check(s, c, build, points, fault) {
  const cfg = { cssW: c.cssW, cssH: c.cssH, ratio: c.ratio, view: c.view, border: 0x400080, sprites: [SPRITE], fault };
  const info = await s.ev(`T.shot(${JSON.stringify(cfg)}, ${JSON.stringify(build)})`);
  const got = await s.ev(`T.px(${JSON.stringify(points.map((p) => [p.x, p.y]))})`);
  return { info, bad: points.filter((p, i) => !close(got[i], p.rgba, p.tol || 0)).map((p, i) => `${p.what} at (${p.x}, ${p.y}): ${JSON.stringify(got[points.indexOf(p)])} instead of ${JSON.stringify(p.rgba)}`) };
}
const P = (what, x, y, rgba, tol) => ({ what, x: Math.round(x), y: Math.round(y), rgba, tol });

/** the tests of one case; they return the list of what is wrong */
export async function caseProblems(s, c, fault) {
  const g = geometry(c), bad = [], u = (n) => n;
  const mid = (a, b) => (a + b) / 2;
  // 1. clear, border, rect, frame, clip, alpha, expand
  {
    const build = `(l) => { l.clear(${hex(BG)}); l.rect(-40, -20, 10, 10, ${hex(RED)}); l.frame(10, -20, 20, 12, 2, ${hex(GREEN)}); l.clip(-10, 10, 8, 8).rect(-20, 5, 40, 40, ${hex(BLUE)}).noclip(); l.rect(-5, -28, 10, 4, 0xffffff80); }`;
    const x0 = g.X(-40), x1 = g.X(-30), y0 = g.Y(-20), y1 = g.Y(-10);
    const pts = [
      P('inside the view: clear', g.X(0), g.Y(0) + 3 * g.S, BG),
      P('rect: first pixel', Math.round(x0), Math.round(y0), RED), P('rect: last pixel', Math.round(x1) - 1, Math.round(y1) - 1, RED),
      P('rect: one pixel beyond the right', Math.round(x1), Math.round(y0), BG), P('rect: one pixel above', Math.round(x0), Math.round(y0) - 1, BG), P('rect: one below', Math.round(x0), Math.round(y1), BG),
      P('frame: outer corner', g.X(10), g.Y(-20), GREEN), P('frame: inside the thickness', g.X(10) + 2 * g.S - 1, g.Y(-20) + 3, GREEN),
      P('frame: the hole', g.X(10) + 2 * g.S + 1, g.Y(-20) + 2 * g.S + 1, BG), P('frame: the hole, middle', g.X(20), g.Y(-14), BG),
      P('clip: inside', g.X(-10) + 1, g.Y(10) + 1, BLUE), P('clip: inside, last pixel', g.X(-2) - 1, g.Y(18) - 1, BLUE),
      P('clip: beyond the right', g.X(-2) + 1, g.Y(14), BG), P('clip: beyond the left', g.X(-10) - 2, g.Y(14), BG), P('clip: below', g.X(-5), g.Y(18) + 1, BG), P('clip: above', g.X(-5), g.Y(10) - 2, BG),
      P('alpha: half white over the clear colour', g.X(0), g.Y(-26), [136, 140, 144, 255], 3),
    ];
    if (c.view.mode === 0) { pts.push(P('the view starts at its first pixel', g.left, g.oy, BG)); if (g.left > 3) pts.push(P('border: left', g.left - 3, g.oy, BORDER), P('border: left, the pixel next to the view', g.left - 1, g.oy, BORDER), P('border: right', g.right + 1, g.oy, BORDER)); if (g.top > 3) pts.push(P('border: top', g.ox, g.top - 2, BORDER)); }
    else pts.push(P('expand: the clear reaches the corner', 0, 0, BG), P('expand: the other corner', g.W - 1, g.H - 1, BG));
    const r = await check(s, c, build, pts, fault); bad.push(...r.bad.map((m) => 'rect/frame/clip/border: ' + m));
  }
  // 2. discs, rings, lines: the middle, inside, outside, along
  {
    const build = `(l) => { l.clear(${hex(BG)}); l.disc(-25, 0, 10, ${hex(RED)}); l.ring(0, 0, 10, 3, ${hex(GREEN)}); l.line(15, -15, 40, 15, 4, ${hex(BLUE)}); }`;
    const R = 10 * g.S, T = 3 * g.S;
    // along the line: a point at 40% of the way and one off it by 3 units (a thickness of 4 means 2 each side)
    const lx = 15 + 0.4 * 25, ly = -15 + 0.4 * 30, len = Math.hypot(25, 30), nx = 30 / len, ny = -25 / len;
    const pts = [
      P('disc: the middle', g.X(-25), g.Y(0), RED), P('disc: just inside', g.X(-25) + R - 2, g.Y(0), RED), P('disc: just outside', g.X(-25) + R + 2, g.Y(0), BG), P('disc: above', g.X(-25), g.Y(0) - R - 2, BG),
      P('ring: on the ring', g.X(0) + R - T / 2, g.Y(0), GREEN), P('ring: the hole', g.X(0), g.Y(0), BG), P('ring: inside the hole', g.X(0) + R - T - 3, g.Y(0), BG), P('ring: outside', g.X(0) + R + 3, g.Y(0), BG),
      P('line: on it', g.X(lx), g.Y(ly), BLUE), P('line: 1 unit off, inside the thickness', g.X(lx + nx * 1), g.Y(ly + ny * 1), BLUE), P('line: 3 units off', g.X(lx + nx * 3), g.Y(ly + ny * 3), BG), P('line: 3 units off the other side', g.X(lx - nx * 3), g.Y(ly - ny * 3), BG),
      P('line: the round end', g.X(15) - 1.5 * g.S, g.Y(-15), BLUE), P('line: beyond the round end', g.X(15) - 3.2 * g.S, g.Y(-15), BG),
    ];
    const r = await check(s, c, build, pts, fault); bad.push(...r.bad.map((m) => 'disc/ring/line: ' + m));
  }
  // 3. a sprite of 4 x 3 texels, 3 units a texel: every texel's inside is its colour exactly (sharp), the transparent row shows the clear colour; flipped; tinted; turned half way round
  {
    const sw = 3, build = `(l) => { l.clear(${hex(BG)}); l.sprite(3, -20, 0, ${sw}, ${sw}); l.sprite(3, 20, 0, ${sw}, ${sw}, 0, 0xffffffff, 1); l.sprite(3, 0, -20, ${sw}, ${sw}, 0, 0x808080ff); l.sprite(3, 0, 22, ${sw}, ${sw}, Math.PI); }`;
    const T = sw * g.S, pts = [];
    const at = (cx, cy, tx, ty, dx = 0, dy = 0) => [g.X(cx) + (tx - 2 + 0.5) * T + dx, g.Y(cy) + (ty - 1.5 + 0.5) * T + dy];   // the middle of texel (tx, ty) of a sprite centred at (cx, cy)
    const inner = Math.max(0, Math.floor(T / 2) - 2);
    for (let ty = 0; ty < 3; ty++) for (let tx = 0; tx < 4; tx++) {
      const col = TEX[ty * 4 + tx], bg = BG;
      for (const [dx, dy] of [[0, 0], [-inner, -inner], [inner, inner], [-inner, inner], [inner, -inner]]) {
        const [x, y] = at(-20, 0, tx, ty, dx, dy); pts.push(P(`sprite texel (${tx},${ty}) offset (${dx},${dy})`, x, y, col[3] === 0 ? bg : col));
        const [fx, fy] = at(20, 0, 3 - tx, ty, dx, dy); pts.push(P(`flipped sprite texel (${3 - tx},${ty}) offset (${dx},${dy})`, fx, fy, col[3] === 0 ? bg : col));
        const [rx, ry] = at(0, 22, 3 - tx, 2 - ty, -dx, -dy); pts.push(P(`turned sprite texel (${3 - tx},${2 - ty}) offset (${dx},${dy})`, rx, ry, col[3] === 0 ? bg : col));
      }
      if (col[3]) { const [x, y] = at(0, -20, tx, ty); pts.push(P(`tinted texel (${tx},${ty})`, x, y, col.map((v, i) => (i < 3 ? Math.round(v * 128 / 255) : 255)).map((v, i) => (i < 3 ? Math.round(BG[i] * 0 + v) : 255)), 3)); }
    }
    // outside the sprite: nothing
    pts.push(P('beside the sprite', g.X(-20) - 2 * T - 3, g.Y(0), BG), P('above the sprite', g.X(-20), g.Y(0) - 1.5 * T - 3, BG));
    // tint of 0x80 on a colour with alpha 255: it multiplies the colour and keeps the alpha (a texel of 0 stays 0): over the clear colour that is half the colour mixed with nothing: r g b * 128 / 255, a 255 * 255 / 255 = the sprite is opaque with alpha 255 * 255
    const r = await check(s, c, build, pts.filter((p) => !p.what.startsWith('tinted')), fault); bad.push(...r.bad.map((m) => 'sprite: ' + m));
    const tinted = pts.filter((p) => p.what.startsWith('tinted')).map((p) => ({ ...p, rgba: [Math.round(p.rgba[0]), Math.round(p.rgba[1]), Math.round(p.rgba[2]), 255], tol: 3 }));
    const r2 = await check(s, c, build, tinted, fault); bad.push(...r2.bad.map((m) => 'sprite tint: ' + m));
  }
  // 4. text: the letter A and the digit 1 at 2 units a font pixel; every font pixel of the 3 x 5 picture on or off
  {
    const sz = 2, build = `(l) => { l.clear(${hex(BG)}); l.text(-30, -20, ${sz}, ${hex(WHITE)}, 'A1 z'); }`;
    const T = sz * g.S, pts = [];
    const chars = 'A1 z';
    for (let i = 0; i < chars.length; i++) {
      const idx = chars.charCodeAt(i) - 32, bits = FONT_3X5[idx >= 65 && idx <= 90 + 0 ? idx : idx];
      const font = FONT_3X5[chars[i] === 'z' ? 'Z'.charCodeAt(0) - 32 : idx];
      for (let r = 0; r < 5; r++) for (let col = 0; col < 3; col++) {
        const on = (font >> (3 * (4 - r) + 2 - col)) & 1, x = g.X(-30) + (4 * i * sz) * g.S + (col + 0.5) * T, y = g.Y(-20) + (r + 0.5) * T;
        pts.push(P(`letter ${chars[i]} pixel (${col},${r})`, x, y, on ? WHITE : BG));
      }
      void bits;
    }
    // the gap between letters
    pts.push(P('the gap after a letter', g.X(-30) + 3.5 * T, g.Y(-20) + 2.5 * T, BG), P('below the letter', g.X(-30) + 1.5 * T, g.Y(-20) + 5.5 * T, BG));
    const r = await check(s, c, build, pts, fault); bad.push(...r.bad.map((m) => 'text: ' + m));
  }
  void mid; void u;
  return bad;
}

export async function renderTests(s, suite) {
  for (const c of CASES) {
    const bad = await caseProblems(s, c, null);
    suite.eq(bad.slice(0, 6), [], 'pixels: every command, ' + c.name + ' (' + c.cssW + 'x' + c.cssH + ' css px)');
  }
  // controls: the clip and the view's scissor taken away must be found
  const c = CASES[0];
  suite.control((await caseProblems(s, c, 'clip')).filter((m) => m.startsWith('rect/frame/clip/border')), 'pixels: the clip rectangle left out');
  suite.control((await caseProblems(s, c, 'view')).filter((m) => m.startsWith('rect/frame/clip/border')), 'pixels: no scissor to the view in fit mode (the border is painted over)');
}
