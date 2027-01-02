/* display.js - the final Ember Pocket display pipeline (SPEC.md sections 4-5; the passes: plan_DISPLAY.md section 19). Classic script, WebGL1 only, no
   extensions, RGBA8 framebuffer objects only, ASCII. Written so web/console/render.js can lift it whole.
   Single source for: the integer LUT (EPD.buildLut), the GLSL (EPD.GLSL), the pipeline (EPD.create) and today's
   shader (EPD.TODAY_FS, verbatim from render.js at 5278811, for the comparison toggle). ref.py works out the same picture. */
(function () {
  'use strict';
  const EPD = (window.EPD = window.EPD || {});
  const W = 160, H = 144, AMBIENT = 255;

  // ------------------------------------------------------------------ the LUT: 16 x 256 RGBA8, integer maths
  // row r (0..100):       rgb = shown colour at backlight level r = (P * eff(r) + 50) / 100;  a = accept (self-cut)
  // row 128 + r:          rgb = bloom emission (sqrt-coded light) = min(255, (shown * E + 128) >> 8)
  // E[i][c] = round(256 * sqrt(w * tint[c])): w is the glow of slot i and tint the halo filter at its warmth (below).
  //
  // Glow (plan_CART_PALETTES 3.2). The cart marks its lights; the look says how much each mark glows. `glow` is 32 bytes (what
  // ec_palette_glow returns): [0..15] the glow of each slot, 16 per mark *1..*6 (0..96, a fade mixes in between), [16..31] its
  // warmth 0..255. A mark *n has the weight the look gives slot 8 + n (the ramp EMBER .. SPARK); no mark has none; between two
  // marks the weight is interpolated. Warmth 255 takes the look's orange halo filter as it is, 0 gives the halo the slot's own
  // colour (tint 1), between them mixes. The console palette's glow (DEFAULT_GLOW) gives today's table byte for byte.
  const DEFAULT_GLOW = new Uint8Array([0, 0, 0, 0, 0, 0, 0, 0, 0, 16, 32, 48, 64, 80, 96, 0,
                                       0, 0, 0, 0, 0, 0, 0, 0, 0, 255, 255, 255, 255, 255, 255, 0]);
  function rampWeight(P, g) {                      // the bloom weight of glow value g (0..96)
    g = Math.max(0, Math.min(96, g | 0));
    const n = g >> 4, frac = g & 15;
    const w0 = n === 0 ? 0 : P.w[8 + n];
    if (frac === 0) return w0;
    const w1 = P.w[8 + n + 1];
    return w0 + (w1 - w0) * frac / 16;
  }
  function tintAt(P, c, warm) { return warm >= 255 ? P.tint[c] : warm <= 0 ? 1.0 : 1.0 + (P.tint[c] - 1.0) * warm / 255; }
  function effLevel(r, floor) {
    r = Math.max(0, Math.min(100, r | 0)); floor = Math.max(0, Math.min(100, floor | 0));
    return floor + (((100 - floor) * r + 50) / 100 | 0);
  }
  function buildLut(pal, P, floor, out, glow) {
    out = out || new Uint8Array(16 * 256 * 4);
    glow = glow || DEFAULT_GLOW;
    out.fill(0);
    for (let i = 3; i < out.length; i += 4) out[i] = 255;
    const E = [], A = [];
    const acc = Math.floor(255 * (1 - P.self) + 0.5);
    for (let i = 0; i < 16; i++) {
      E[i] = [];
      const w = rampWeight(P, glow[i]);
      for (let c = 0; c < 3; c++) E[i][c] = Math.floor(256 * Math.sqrt(w * tintAt(P, c, glow[16 + i])) + 0.5);
      A[i] = w === 0 ? 255 : acc;
    }
    for (let r = 0; r <= 100; r++) {
      const L = effLevel(r, floor || 0);
      for (let i = 0; i < 16; i++) {
        const o = (r * 16 + i) * 4, e = ((128 + r) * 16 + i) * 4;
        for (let c = 0; c < 3; c++) {
          const shown = (pal[i * 4 + c] * L + 50) / 100 | 0;
          out[o + c] = shown;
          out[e + c] = Math.min(255, (shown * E[i][c] + 128) >> 8);
        }
        out[o + 3] = A[i];
      }
    }
    return out;
  }
  function gauss9(sigma) {                       // [w0, w1, w2, w3, w4], normalised over -4..4
    const w = [];
    let sum = 0;
    for (let k = 0; k < 5; k++) { w[k] = Math.exp(-(k * k) / (2 * sigma * sigma)); sum += k ? 2 * w[k] : w[k]; }
    return w.map(function (x) { return x / sum; });
  }
  // The weights of the halo's level 2, for display passes 2 and 3 (16 bits each, two a texel: 12 x 112 RGBA). Level 2 is level 1 (sig1) halved and blurred again (sig2), and then stretched to
  // 80 x 72; what the emission of a column or a row adds to it is the product of those steps, each with the edge texel repeated as CLAMP_TO_EDGE does, so near an edge every row of
  // the table is another one. Rows 0..39: column X of level 2 from the 80 columns of the emission, the 24 from 2X - 11 on. Rows 40..111: row y of the halo from the 72 rows, the 24
  // from y - 12 (y even) or y - 11 (odd) on. What falls outside the 24 goes to the outermost; a weight for a column or row that does not exist is 0.
  const TABLE_W = 12, TABLE_H = 112, TAPS = 24;
  function haloTable(sig1, sig2) {
    const w1 = gauss9(sig1), w2 = gauss9(sig2), out = new Uint8Array(TABLE_W * TABLE_H * 4);
    const at = function (i, n) { return i < 0 ? 0 : i >= n ? n - 1 : i; };
    // what texel i of level 1 (n texels) takes from the emission, times w, into acc
    const one = function (acc, i, n, w) { for (let k = -4; k <= 4; k++) acc[at(i + k, n)] += w * w1[Math.abs(k)]; };
    const put = function (row, acc, n, first) {
      const v = new Float64Array(TAPS);
      for (let i = 0; i < n; i++) v[at(i - first, TAPS)] += acc[i];
      // whole numbers that add up to 65535: what rounding leaves over goes to the largest
      let sum = 0, big = 0;
      const q = [];
      for (let t = 0; t < TAPS; t++) { q[t] = Math.floor(v[t] * 65535 + 0.5); sum += q[t]; if (q[t] > q[big]) big = t; }
      q[big] += 65535 - sum;
      for (let t = 0; t < TAPS; t++) { const o = row * TABLE_W * 4 + t * 2; out[o] = q[t] >> 8; out[o + 1] = q[t] & 255; }
    };
    for (let X = 0; X < 40; X++) {
      const acc = new Float64Array(80);
      for (let k = -4; k <= 4; k++) { const c = 2 * (X + k) + 1, w = 0.5 * w2[Math.abs(k)]; one(acc, at(c - 1, 80), 80, w); one(acc, at(c, 80), 80, w); }
      put(X, acc, 80, 2 * X - 11);
    }
    for (let y = 0; y < 72; y++) {
      const acc = new Float64Array(72), m = y >> 1, odd = y & 1;
      for (const half of [[at(m, 36), 0.75], [at(odd ? m + 1 : m - 1, 36), 0.25]])    // LINEAR between the 36 rows
        for (let k = -4; k <= 4; k++) { const r = at(half[0] + k, 36), w = 0.5 * half[1] * w2[Math.abs(k)]; one(acc, 2 * r, 72, w); one(acc, 2 * r + 1, 72, w); }
      put(40 + y, acc, 72, y - 12 + odd);
    }
    return out;
  }
  EPD.haloTable = haloTable;
  // Worked out in light and in one go, level 2 comes out a little brighter than halved, blurred and stretched as square roots, step by step, which is how the looks were made (ref.py): this takes
  // the difference away (measured over the test pictures in two looks: then the mean difference is nought, and the largest the same 3 of 255).
  const LEVEL2 = 0.96;
  // the cell gap darkens the first device row and column of each cell; scaled so its mean cost equals the 6x cost
  // (11/36 of the cell) at every scale, off below 3x
  function gapEff(gap, s) { return s < 3 ? 0 : gap * Math.min(1, (11 / 36) * s * s / (2 * s - 1)); }
  EPD.gapEff = gapEff;
  EPD.effLevel = effLevel; EPD.buildLut = buildLut; EPD.gauss9 = gauss9; EPD.AMBIENT = AMBIENT;
  EPD.DEFAULT_GLOW = DEFAULT_GLOW; EPD.rampWeight = rampWeight;

  // ------------------------------------------------------------------ GLSL
  const HEAD = [
    '#ifdef GL_FRAGMENT_PRECISION_HIGH',
    'precision highp float;',
    '#else',
    'precision mediump float;',
    '#endif',
    'const vec2 R = vec2(160.0, 144.0);'].join('\n') + '\n';
  // the cell's palette index, its light level (the plane, else the backlight) and its LUT entry
  const CELL = [
    'uniform sampler2D u_idx, u_lut, u_lvl;',
    'uniform float u_level, u_plane;',
    'float idxAt(vec2 cell) { return floor(texture2D(u_idx, (cell + 0.5) / R).r * 255.0 + 0.5); }',
    'float levelAt(vec2 cell) {',
    '  if (u_plane < 0.5) return u_level;',
    '  float l = floor(texture2D(u_lvl, (cell + 0.5) / R).r * 255.0 + 0.5);',
    '  return l > 100.5 ? u_level : l;',                                   // 255 = ambient: follow the backlight
    '}',
    'vec4 lut(float i, float row) { return texture2D(u_lut, vec2((i + 0.5) / 16.0, (row + 0.5) / 256.0)); }'
  ].join('\n') + '\n';
  const VS = 'attribute vec2 a_pos; void main() { gl_Position = vec4(a_pos, 0.0, 1.0); }';

  // The small passes. Each costs a tile chip's driver half a millisecond of the processor, whatever it draws, so there are three and no more (docs/planning/plan_DISPLAY.md section 19):
  // what does not wait for each other shares a target side by side, and the halo's level 2 is worked out from the emission in one go each way, with a table of weights.

  // P1 first, 240x144. Left 160x144, the cells: each cell's LUT entry, the exact bytes: shown colour, a = accept. Right of them 80x72, the emission: the 4 game pixels', averaged as light
  // (decode v*v), stored sqrt-coded. Row y = game row y, and rows 2y and 2y+1. The viewport leaves a part out that nobody wants.
  const FS_FIRST = HEAD + CELL + [
    'vec3 em(vec2 c) { vec3 e = lut(idxAt(c), 128.0 + levelAt(c)).rgb; return e * e; }',
    'void main() {',
    '  vec2 p = floor(gl_FragCoord.xy);',
    '  if (p.x < 159.5) { gl_FragColor = lut(idxAt(p), levelAt(p)); return; }',
    '  if (p.y > 71.5) { gl_FragColor = vec4(0.0); return; }',
    '  vec2 g = vec2(p.x - 160.0, p.y) * 2.0;',
    '  vec3 s = em(g) + em(g + vec2(1.0, 0.0)) + em(g + vec2(0.0, 1.0)) + em(g + vec2(1.0, 1.0));',
    '  gl_FragColor = vec4(sqrt(0.25 * s), 1.0);',
    '}'].join('\n');

  // light(p): what the texel p of a target holds, as light; weight(i, row): two weights of the table
  const SUM = [
    'uniform sampler2D u_src, u_tab;',
    'uniform float u_w0;',
    'uniform vec4 u_w;',                                                    // level 1: nine taps, these five weights
    'vec2 weight(float i, float row) { vec4 q = texture2D(u_tab, vec2((i + 0.5) / 12.0, (row + 0.5) / 112.0)); return q.rb * (65280.0 / 65535.0) + q.ga * (255.0 / 65535.0); }'
  ].join('\n') + '\n';
  // P2 across, 120x72, from the emission: left 80 columns level 1, right 40 level 2, both blurred sideways only. sqrt-coded
  const FS_ACROSS = HEAD + SUM + [
    'vec3 light(float x, float y) { vec3 t = texture2D(u_src, vec2(clamp(x, 0.0, 79.0) + 160.5, y) / vec2(240.0, 144.0)).rgb; return t * t; }',
    'void main() {',
    '  float x = floor(gl_FragCoord.x), y = gl_FragCoord.y;',
    '  vec3 s;',
    '  if (x < 79.5) {',
    '    s = u_w0 * light(x, y)',
    '      + u_w.x * (light(x + 1.0, y) + light(x - 1.0, y)) + u_w.y * (light(x + 2.0, y) + light(x - 2.0, y))',
    '      + u_w.z * (light(x + 3.0, y) + light(x - 3.0, y)) + u_w.w * (light(x + 4.0, y) + light(x - 4.0, y));',
    '  } else {',
    '    x -= 80.0;',
    '    s = vec3(0.0);',
    '    for (int i = 0; i < 12; i++) { vec2 w = weight(float(i), x); float c = 2.0 * (x + float(i)) - 11.0; s += w.x * light(c, y) + w.y * light(c + 1.0, y); }',
    '  }',
    '  gl_FragColor = vec4(sqrt(s), 1.0);',
    '}'].join('\n');
  // P3 down, the halo, 80x72: both levels blurred downwards and added, light / (k1 + k2) so it fits 0..1, sqrt-coded (u_k = k1, k2 over their sum, the second times LEVEL2). Level 2 is read between its columns
  // (LINEAR). Column 80 repeats column 79: the window reads between the columns, too.
  const FS_DOWN = HEAD + SUM + [
    'uniform vec2 u_k;',
    'vec3 light(float x, float y) { vec3 t = texture2D(u_src, vec2(x, clamp(y, 0.0, 71.0) + 0.5) / vec2(120.0, 72.0)).rgb; return t * t; }',
    'void main() {',
    '  float c = min(floor(gl_FragCoord.x), 79.0), x = c + 0.5, y = floor(gl_FragCoord.y);',
    '  vec3 s = u_w0 * light(x, y)',
    '         + u_w.x * (light(x, y + 1.0) + light(x, y - 1.0)) + u_w.y * (light(x, y + 2.0) + light(x, y - 2.0))',
    '         + u_w.z * (light(x, y + 3.0) + light(x, y - 3.0)) + u_w.w * (light(x, y + 4.0) + light(x, y - 4.0));',
    '  s *= u_k.x;',
    '  if (u_k.y > 0.0) {',
    '    float x2 = clamp(80.0 + 0.5 * x, 80.5, 119.5), r = y - 12.0 + mod(y, 2.0);',
    '    vec3 b = vec3(0.0);',
    '    for (int i = 0; i < 12; i++) { vec2 w = weight(float(i), 40.0 + y); float q = r + 2.0 * float(i); b += w.x * light(x2, q) + w.y * light(x2, q + 1.0); }',
    '    s += u_k.y * b;',
    '  }',
    '  gl_FragColor = vec4(sqrt(s), 1.0);',
    '}'].join('\n');

  // The picture, 160s x 144s, costs one pass: everything that is the same all over a cell, or changes slowly, is worked out in small
  // passes first, and the big one runs on 16-bit floats (docs/planning/plan_DISPLAY.md section 17). With g = the cell gap,
  // v = vignette x Calm gain, k1 and k2 = the look's bloom gains:
  //   light = v * (1 - (1 - g * shown^2) * (1 - min((k1 * b1^2 + k2 * b2^2) * accept, 1))),   on the screen: sqrt(light)

  // P4 the window, drawn as 8x8-cell tiles: a_pos in cells, a_loc = the place inside the tile, 0..8, small enough for 16-bit floats
  // to find the first device row and column of a cell at any scale. v_loc.z = v and v_loc.w = sqrt(v), straight between a tile's corners.
  const VS_WIN = [
    'attribute vec2 a_pos, a_loc;',
    'uniform vec2 u_v;',                                                   // vignette, gain
    'uniform float u_wide;',                                               // how much of their width the cells and the halo take in their textures: 2/3 (240 and 120 wide), or 1
    'varying vec2 v_uv;',
    'varying vec4 v_loc;',
    'void main() {',
    '  vec2 p = a_pos / vec2(160.0, 144.0), d = p - 0.5;',
    '  v_uv = vec2(p.x * u_wide, p.y);',
    '  float v = (1.0 - u_v.x * dot(d, d)) * u_v.y;',
    '  v_loc = vec4(a_loc, v, sqrt(v));',
    '  gl_Position = vec4(p.x * 2.0 - 1.0, 1.0 - p.y * 2.0, 0.0, 1.0);',   // row 0 is the top
    '}'].join('\n');
  // Only the texture coordinate needs more than 16 bits, and it goes to the texture unit untouched.
  const WIN = [
    '#ifdef GL_FRAGMENT_PRECISION_HIGH',
    'varying highp vec2 v_uv;',
    '#else',
    'varying mediump vec2 v_uv;',
    '#endif',
    'precision mediump float;',
    'varying vec4 v_loc;',
    'uniform mediump sampler2D u_cells;',
    'uniform vec4 u_gap;',                                                 // 1 / s, 1 - gap, sqrt(1 - gap), k1 + k2
    // the cell gap: k on the first device row and column of a cell, k * k where they cross (gap 0 below 3x: k = 1)
    'float gap(float k) { vec2 f = fract(v_loc.xy); return (f.x < u_gap.x ? k : 1.0) * (f.y < u_gap.x ? k : 1.0); }'
  ].join('\n') + '\n';
  // with bloom: 2 texture reads a pixel
  const FS_WIN = WIN + [
    'uniform mediump sampler2D u_halo;',
    'void main() {',
    '  vec4 base = texture2D(u_cells, v_uv);',
    '  vec3 h = texture2D(u_halo, v_uv).rgb;',                             // LINEAR upsample, sqrt-coded
    '  vec3 q = base.rgb * base.rgb * (gap(u_gap.y) * v_loc.z);',          // to light (gamma 2), with the gap and v
    '  vec3 b = clamp(h * h * (base.a * u_gap.w), 0.0, 1.0);',             // self-cut: a light keeps its own art
    '  gl_FragColor = vec4(sqrt(q + b * (v_loc.z - q)), 1.0);',            // screen in light: adds, never clips
    '}'].join('\n');
  // without (nothing on the screen glows, the look has no bloom, or FX off): 1 read, and no light to add, so no square root
  const FS_FLAT = WIN + 'void main() { gl_FragColor = vec4(texture2D(u_cells, v_uv).rgb * (gap(u_gap.z) * v_loc.w), 1.0); }';

  // today's shader, verbatim from web/console/render.js:7-45 at 5278811 (the comparison toggle only)
  const TODAY_VS = [
    'attribute vec2 a_pos; varying vec2 v;',
    'void main() { v = vec2(a_pos.x * 0.5 + 0.5, 0.5 - a_pos.y * 0.5); gl_Position = vec4(a_pos, 0.0, 1.0); }'
  ].join('\n');
  const TODAY_FS = [
    '#ifdef GL_FRAGMENT_PRECISION_HIGH',
    'precision highp float;',
    '#else',
    'precision mediump float;',
    '#endif',
    'varying vec2 v;',
    'uniform sampler2D u_idx, u_pal;',
    'uniform float u_fx;',
    'uniform float u_s;',
    'uniform float u_h;',
    'const vec2 R = vec2(160.0, 144.0);',
    'float idx(vec2 uv) { return floor(texture2D(u_idx, uv).r * 255.0 + 0.5); }',
    'vec3 rgb(float i) { return texture2D(u_pal, vec2((i + 0.5) / 16.0, 0.5)).rgb; }',
    'vec3 warm(vec2 uv) { float i = idx(uv); return (i >= 9.0 && i <= 14.0) ? rgb(i) : vec3(0.0); }',
    'void main() {',
    '  vec2 gp = vec2(gl_FragCoord.x, u_h - gl_FragCoord.y) / u_s;',
    '  vec2 c = (floor(gp) + 0.5) / R;',
    '  vec3 col = rgb(idx(c));',
    '  if (u_fx > 0.5) {',
    '    vec2 o = 1.0 / R;',
    '    vec3 g = 0.6 * (warm(c + vec2(1.0, 0.0) * o) + warm(c - vec2(1.0, 0.0) * o)',
    '                  + warm(c + vec2(0.0, 1.0) * o) + warm(c - vec2(0.0, 1.0) * o))',
    '           + 0.3 * (warm(c + vec2(2.0, 0.0) * o) + warm(c - vec2(2.0, 0.0) * o)',
    '                  + warm(c + vec2(0.0, 2.0) * o) + warm(c - vec2(0.0, 2.0) * o));',
    '    col += g * 0.18;',
    '    vec2 cell = fract(gp);',
    '    if (u_s >= 3.0 && (cell.x * u_s < 1.0 || cell.y * u_s < 1.0)) col *= 0.82;',
    '    col *= 0.92 + 0.08 * sin(3.14159265 * cell.y);',
    '    vec2 d = v - 0.5; col *= 1.0 - 0.6 * dot(d, d);',
    '  }',
    '  gl_FragColor = vec4(min(col, vec3(1.0)), 1.0);',
    '}'
  ].join('\n');
  EPD.GLSL = { VS: VS, HEAD: HEAD, CELL: CELL, FS_FIRST: FS_FIRST, FS_ACROSS: FS_ACROSS, FS_DOWN: FS_DOWN,
               VS_WIN: VS_WIN, FS_WIN: FS_WIN, FS_FLAT: FS_FLAT, TODAY_VS: TODAY_VS, TODAY_FS: TODAY_FS };

  // ------------------------------------------------------------------ the vertices: x, y, a, b each
  // 0..3 a TRIANGLE_STRIP over a whole target (clip space); from 4 on TRIANGLES for the window: (x, y) in cells and (a, b) inside
  // the vertex's own 8x8-cell tile, two triangles a tile, tiles row by row.
  const TILE = 8;
  function vertices() {
    const v = [-1, -1, 0, 0, 1, -1, 0, 0, -1, 1, 0, 0, 1, 1, 0, 0];
    for (let y = 0; y < H; y += TILE) for (let x = 0; x < W; x += TILE)
      for (const c of [[0, 0], [1, 0], [0, 1], [0, 1], [1, 0], [1, 1]]) v.push(x + c[0] * TILE, y + c[1] * TILE, c[0] * TILE, c[1] * TILE);
    return new Float32Array(v);
  }
  // Does any cell give off light? lut = the look's table, level = the backlight, plane = the light plane or null. False: no bloom passes.
  function glows(lut, fb, level, plane) {
    const lit = new Uint8Array(101 * 16);
    for (let k = 0, o = 128 * 16 * 4; k < lit.length; k++, o += 4) lit[k] = lut[o] | lut[o + 1] | lut[o + 2];
    for (let i = 0; i < W * H; i++) if (lit[(plane && plane[i] <= 100 ? plane[i] : level) * 16 + (fb[i] & 15)]) return true;
    return false;
  }
  EPD.vertices = vertices; EPD.glows = glows;

  // ------------------------------------------------------------------ the pipeline
  // create(canvas, {preserve}) -> { draw(st), setPalette(pal64, glow32), setLook(P, floor, lut), status(), gl }
  //   setLook(P, floor, lut): `lut` (16 x 256 x 4 bytes, EPD.buildLut of the same palette, glow, look and floor) is uploaded as it is;
  //   without it the pipeline builds the table itself
  //   st = { fb: Uint8Array(23040), level: 0..100, plane: Uint8Array(23040) | null, s, fx, glow (0..1), gain (0..1, default 1), today }
  //   A picture that is already on this GPU (a shader of the cart drew it) comes in without an upload: st.tex = { idx, lvl, glows } in
  //   place of fb and plane. idx and lvl are 160x144 textures of this context, NEAREST and CLAMP_TO_EDGE, row 0 the top row, a byte
  //   in red: the palette index 0..15, and the light plane 0..100 (255 = ambient; lvl null: no plane). glows: false when the caller
  //   knows that nothing on it gives off light (the halo passes are left out); the display cannot look by itself. BLEND, SCISSOR_TEST,
  //   DEPTH_TEST, CULL_FACE must be off, and in WebGL2 no vertex array, sampler or pixel buffer object bound. st.tex.fuse(level), when given,
//   makes the cells itself (it writes this pipeline's `cells` target and idx and lvl together; pipe.fuseTargets() gives { cells, lut }) and must return true.
  EPD.create = function (canvas, opts) {
    opts = opts || {};
    // WebGL2 first (plan_GPU_SHADERS 4.6): the pipeline below is GLSL ES 1.00 and runs in it unchanged, and the cart's @shader
    // functions need it (web/console/shader.js). `opts.webgl2 === false` keeps the old WebGL1 context.
    const ctxOpts = { antialias: false, alpha: false, premultipliedAlpha: false, preserveDrawingBuffer: !!opts.preserve };
    const gl2 = opts.webgl2 === false ? null : canvas.getContext('webgl2', ctxOpts);
    const gl = gl2 || canvas.getContext('webgl', ctxOpts);
    if (!gl) return null;
    const log = [];
    function sh(type, src) {
      const s = gl.createShader(type); gl.shaderSource(s, src); gl.compileShader(s);
      if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) throw new Error('shader: ' + gl.getShaderInfoLog(s));
      return s;
    }
    function prog(vs, fs) {
      const p = gl.createProgram();
      gl.attachShader(p, sh(gl.VERTEX_SHADER, vs)); gl.attachShader(p, sh(gl.FRAGMENT_SHADER, fs));
      gl.bindAttribLocation(p, 0, 'a_pos'); gl.bindAttribLocation(p, 1, 'a_loc'); gl.linkProgram(p);
      if (!gl.getProgramParameter(p, gl.LINK_STATUS)) throw new Error('link: ' + gl.getProgramInfoLog(p));
      const u = {}, n = gl.getProgramParameter(p, gl.ACTIVE_UNIFORMS);
      for (let k = 0; k < n; k++) { const a = gl.getActiveUniform(p, k); u[a.name.replace(/\[0\]$/, '')] = gl.getUniformLocation(p, a.name); }
      return { p: p, u: u };
    }
    function tex(w, h, fmt, filter, data) {
      const t = gl.createTexture();
      gl.bindTexture(gl.TEXTURE_2D, t);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, filter);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, filter);
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);   // NPOT: CLAMP, no mipmaps
      gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
      gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
      gl.texImage2D(gl.TEXTURE_2D, 0, fmt, w, h, 0, fmt, gl.UNSIGNED_BYTE, data || null);
      return t;
    }
    function target(w, h, filter) {
      const t = tex(w, h, gl.RGBA, filter || gl.LINEAR), f = gl.createFramebuffer();
      gl.bindFramebuffer(gl.FRAMEBUFFER, f);
      gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, t, 0);
      const ok = gl.checkFramebufferStatus(gl.FRAMEBUFFER) === gl.FRAMEBUFFER_COMPLETE;
      gl.bindFramebuffer(gl.FRAMEBUFFER, null);
      return { t: t, f: f, w: w, h: h, ok: ok };
    }
    const pP = prog(VS, FS_FIRST), pA = prog(VS, FS_ACROSS), pD = prog(VS, FS_DOWN);
    const pW = prog(VS_WIN, FS_WIN), pF = prog(VS_WIN, FS_FLAT), pT = prog(TODAY_VS, TODAY_FS);
    const buf = gl.createBuffer(), verts = vertices();
    gl.bindBuffer(gl.ARRAY_BUFFER, buf);
    gl.bufferData(gl.ARRAY_BUFFER, verts, gl.STATIC_DRAW);
    function bindVertices() {                               // before every draw: a cart's shader may have used the context
      gl.bindBuffer(gl.ARRAY_BUFFER, buf);
      gl.enableVertexAttribArray(0); gl.enableVertexAttribArray(1);
      gl.vertexAttribPointer(0, 2, gl.FLOAT, false, 16, 0); gl.vertexAttribPointer(1, 2, gl.FLOAT, false, 16, 8);
    }
    const tIdx = tex(W, H, gl.LUMINANCE, gl.NEAREST), tLvl = tex(W, H, gl.LUMINANCE, gl.NEAREST);
    const tLut = tex(16, 256, gl.RGBA, gl.NEAREST), tPal = tex(16, 1, gl.RGBA, gl.NEAREST);
    const first = target(240, H, gl.NEAREST), across = target(120, 72), down = target(120, 72);
    const cells = target(W, H, gl.NEAREST);                 // the cells of a fused picture, which makes them itself
    const bloomOk = across.ok && down.ok;                   // incomplete: no bloom
    if (!first.ok || !cells.ok) return null;                // no picture: the caller draws in 2D
    const tTab = tex(TABLE_W, TABLE_H, gl.RGBA, gl.NEAREST);
    let pal = null, glow = null, look = null, w1 = null, tabOf = null;
    const lutBytes = new Uint8Array(16 * 256 * 4);
    let anyLit = false;

    function bind(unit, t) { gl.activeTexture(gl.TEXTURE0 + unit); gl.bindTexture(gl.TEXTURE_2D, t); }
    // every pass covers its whole target: the clear changes no output, it tells a tile-based GPU not to load the old contents
    function into(tg, x, w, h) {                            // x, w, h: only that part of it
      gl.bindFramebuffer(gl.FRAMEBUFFER, tg ? tg.f : null); gl.viewport(x || 0, 0, w || (tg ? tg.w : canvas.width), h || (tg ? tg.h : canvas.height));
      gl.clear(gl.COLOR_BUFFER_BIT);
    }
    function setPalette(p64, glow32, noRebuild) {             // noRebuild: the caller sends setLook(P, floor, lut) next
      pal = new Uint8Array(p64);
      glow = glow32 ? new Uint8Array(glow32) : null;
      bind(0, tPal); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, 16, 1, gl.RGBA, gl.UNSIGNED_BYTE, pal);
      if (look && !noRebuild) setLook(look.P, look.floor);
    }
    function setLook(P, floor, lut) {                         // the LUT (preset, player floor or palette changed): built here, or the caller's
      look = { P: P, floor: floor | 0 };
      if (lut) lutBytes.set(lut); else buildLut(pal, P, look.floor, lutBytes, glow);
      anyLit = false;                                          // does any table entry give off light? (a shader's picture cannot be looked at per cell)
      for (let k = 0, o = 128 * 16 * 4; k < 101 * 16 && !anyLit; k++, o += 4) anyLit = (lutBytes[o] | lutBytes[o + 1] | lutBytes[o + 2]) !== 0;
      bind(0, tLut); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, 16, 256, gl.RGBA, gl.UNSIGNED_BYTE, lutBytes);
      w1 = gauss9(P.sig1);
      if (!tabOf || tabOf[0] !== P.sig1 || tabOf[1] !== P.sig2) {
        tabOf = [P.sig1, P.sig2];
        bind(0, tTab); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, TABLE_W, TABLE_H, gl.RGBA, gl.UNSIGNED_BYTE, haloTable(P.sig1, P.sig2));
      }
    }
    function cellUniforms(pr, level, plane) {
      gl.uniform1i(pr.u.u_idx, 0); gl.uniform1i(pr.u.u_lut, 1); gl.uniform1i(pr.u.u_lvl, 2);
      gl.uniform1f(pr.u.u_level, level); gl.uniform1f(pr.u.u_plane, plane ? 1 : 0);
    }
    function sum(pr, src) {                                 // what P2 and P3 have in common
      gl.useProgram(pr.p);
      bind(0, src.t); gl.uniform1i(pr.u.u_src, 0); bind(1, tTab); gl.uniform1i(pr.u.u_tab, 1);
      gl.uniform1f(pr.u.u_w0, w1[0]); gl.uniform4f(pr.u.u_w, w1[1], w1[2], w1[3], w1[4]);
    }
    function draw(st) {
      const s = st.s | 0, level = Math.max(0, Math.min(100, st.level | 0));
      bindVertices();
      const own = !st.tex, inIdx = own ? tIdx : st.tex.idx, inLvl = own ? tLvl : st.tex.lvl || st.tex.idx, plane = own ? !!st.plane : !!st.tex.lvl;
      if (own) { bind(0, tIdx); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE, gl.UNSIGNED_BYTE, st.fb); }
      // A fused picture (st.tex.fuse, plan_GPU_SHADERS 7.3 D): the cart's shader, the merge and this pipeline's cells in one pass, drawn here, now that the
      // palette and the table of this frame are settled. It leaves idx and lvl as the merge would, and `cells` as P1 would.
      let fused = false;
      if (!own && st.tex.fuse) { fused = st.tex.fuse(level) === true; bindVertices(); }
      if (st.today) {                                         // today's shader: palette only, no backlight
        into(null); gl.useProgram(pT.p);
        bind(0, inIdx); bind(1, tPal);
        gl.uniform1i(pT.u.u_idx, 0); gl.uniform1i(pT.u.u_pal, 1);
        gl.uniform1f(pT.u.u_s, s); gl.uniform1f(pT.u.u_h, H * s); gl.uniform1f(pT.u.u_fx, st.fx ? 1 : 0);
        gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
        return;
      }
      if (own && plane) { bind(2, tLvl); gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, W, H, gl.LUMINANCE, gl.UNSIGNED_BYTE, st.plane); }
      const P = look.P, glow = st.glow === undefined ? 1 : st.glow, gain = st.gain === undefined ? 1 : st.gain;
      const k1 = P.k1 * glow, k2 = P.k2 * glow, vig = st.fx ? P.vig : 0, gap = st.fx ? gapEff(P.gap, s) : 0;
      const bloom = !!st.fx && bloomOk && (k1 > 0 || k2 > 0) &&
            (own ? glows(lutBytes, st.fb, level, st.plane) : st.tex.glows !== false && anyLit), wide = bloom && k2 > 0;
      const theirs = fused && !bloom;                                           // a fused picture brings its cells: without a halo there is no small pass at all. With one P1 is
      if (!theirs) {                                                            // needed anyway, and makes them once more beside the emission, where the window looks for both
        into(first, 0, bloom ? 240 : W, H);                                     // P1: the cells, the emission
        gl.useProgram(pP.p); bind(0, inIdx); bind(1, tLut); bind(2, inLvl); cellUniforms(pP, level, plane);
        gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
      }
      if (bloom) {
        const k = wide ? k1 + k2 : k1;
        into(across, 0, wide ? 120 : 80, 72); sum(pA, first);                   // P2
        gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
        into(down, 0, 81, 72); sum(pD, across);                                 // P3
        gl.uniform2f(pD.u.u_k, k1 / k, wide ? LEVEL2 * k2 / k : 0);
        gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
      }
      const pr = bloom ? pW : pF;                                               // P4
      into(null); gl.useProgram(pr.p);
      bind(0, theirs ? cells.t : first.t); gl.uniform1i(pr.u.u_cells, 0); gl.uniform1f(pr.u.u_wide, theirs ? 1 : 2 / 3);
      if (bloom) { bind(1, down.t); gl.uniform1i(pr.u.u_halo, 1); }
      gl.uniform2f(pr.u.u_v, vig, gain);
      gl.uniform4f(pr.u.u_gap, 1 / s, 1 - gap, Math.sqrt(1 - gap), bloom ? (wide ? k1 + k2 : k1) : 0);
      gl.drawArrays(gl.TRIANGLES, 4, verts.length / 4 - 4);
    }
    function status() {
      const d = gl.getExtension('WEBGL_debug_renderer_info');
      return { bloomOk: bloomOk, glError: gl.getError(), lost: gl.isContextLost(),
               renderer: d ? gl.getParameter(d.UNMASKED_RENDERER_WEBGL) : gl.getParameter(gl.RENDERER),
               highp: !!gl.getShaderPrecisionFormat(gl.FRAGMENT_SHADER, gl.HIGH_FLOAT).precision, log: log };
    }
    // The cart's shader picture (EPS.create(...).render): two textures, the colour index and the light in the red channel. While set,
    // draw() reads them through st.tex instead of uploading st.fb and st.plane. setOverride(null, null) goes back to the uploads.
    let ov = null;
    // fuse(level) (optional): draws the picture and its cells together, see draw(); fuseTargets() are what it needs to know first.
    function setOverride(idx, lvl, fuse) { ov = idx ? { idx: idx, lvl: lvl || null, glows: true, fuse: fuse || null } : null; }
    function fuseTargets() { return { cells: cells.t, lut: tLut }; }
    function drawOv(st) { return draw(ov ? Object.assign({}, st, { tex: ov }) : st); }
    return { gl: gl, gl2: !!gl2, draw: drawOv, setPalette: setPalette, setLook: setLook, setOverride: setOverride, fuseTargets: fuseTargets, status: status, lut: lutBytes };
  };
})();
