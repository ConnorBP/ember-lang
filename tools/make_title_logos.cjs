#!/usr/bin/env node
// make_title_logos.cjs [--check] [REPO]
// Writes console/carts/<game>/title_logo.ember for every game below from the PNG files kept in assets/logos/<game>/:
//   logo.png        the picture at rest (f0), transparent background, every opaque pixel exactly one colour of the game's own palette
//   f1.png ...      the other frames of the little loop, same size (f0 is logo.png)
// The palette is read from the cart's own palette() text, so a pixel that is not one of the 16 colours stops the run.
// The picture is stored as sprite() hex art (the console's sprite is at most 32 x 32 and holds 8192 bytes of text):
//   * the still part is cut into tiles, tiles are trimmed to what they hold and split again where they hold big empty gaps;
//   * what moves (any pixel that differs in any frame) is NOT in the still part. It is cut into small pieces, and each frame
//     redefines a few piece sprites with sprite() only when the frame changes (about 8 times a second), so the animation costs
//     the text of its changed pieces, not eight full copies, and a pixel that becomes transparent is simply not drawn.
// The generated file gives the cart:   title_logo_load()   define the still tiles (call it where the cart defines its sprites,
//                                                          and again whenever the title comes back);
//                                      title_logo_draw(x, y, t)   draw the logo with its top-left at (x, y), t = ticks on the title.
// With --check nothing is written: exit 1 when a file is stale or missing, 2 on a bad input or a broken budget. Node only.
'use strict';
const fs = require('fs');
const path = require('path');
const zlib = require('zlib');

const MAX_TEXT = 14800;     // bytes of generated text per game
const MAX_LINES = 600;      // lines per cart file (console/tests/bundle_carts_test.cjs)
const MAX_SPRITE_TEXT = 8192;
const SPRITE_DIM = 32;
const TICK_MS = 1000 / 60;

// first = the first sprite slot of the logo (the still tiles come first, then the pool of piece slots). A game reloads its own
// bank where it loads it; the slots here are ones its sprite() calls never name (or, for a game whose bank is reloaded by every
// entry into play, ones that bank reloads: see console/tests/title_logo_test.cjs, which checks each game's choice).
// play = [frame, ms] steps of the loop, in order; the loop repeats. ms is rounded to whole ticks (60 a second).
const LOOP8 = [[0, 117], [1, 117], [2, 117], [3, 117], [4, 117], [5, 117], [6, 117], [7, 117]];
const GAMES = {
  romis_castle: { first: 40, play: LOOP8 },
  glasskey_hall: { first: 20, play: [[0, 1200]].concat(LOOP8.slice(1)) },
  lantern_wall: { first: 50, play: [[0, 117], [1, 117], [2, 117], [3, 117], [4, 117], [5, 117]] },
  spire_flight: { first: 41, play: LOOP8 },
  wyrm_grid: { first: 24, play: LOOP8 },
  lantern_cross: { first: 24, play: LOOP8 },
  kiln_stack: { first: 20, play: LOOP8 },
  drift_rock: { first: 8, play: LOOP8 },
  cairnlight: { first: 36, play: [[0, 140], [1, 140], [2, 140], [3, 140], [4, 140], [5, 140], [6, 140], [7, 140]] },
  wildfire_karts: { first: 40, play: LOOP8 },
  ember_brawl: { first: 40, play: [[0, 650], [1, 100], [2, 100], [3, 150], [4, 250]] },
  prism_break: { first: 16, play: [[0, 1300]].concat([[1, 84], [2, 84], [3, 84], [4, 84], [5, 84], [6, 84], [7, 84]]) },
};

// ---------------------------------------------------------------- PNG (8-bit, RGBA, RGB or palette, not interlaced)
function readPng(file) {
  const b = fs.readFileSync(file);
  if (b.readUInt32BE(0) !== 0x89504e47) throw new Error(file + ': not a PNG');
  let p = 8, w = 0, h = 0, depth = 0, ct = 0, plte = null, trns = null; const idat = [];
  while (p < b.length) {
    const len = b.readUInt32BE(p), type = b.toString('latin1', p + 4, p + 8), d = b.subarray(p + 8, p + 8 + len);
    if (type === 'IHDR') { w = d.readUInt32BE(0); h = d.readUInt32BE(4); depth = d[8]; ct = d[9]; if (d[12] !== 0) throw new Error(file + ': interlaced'); }
    else if (type === 'PLTE') plte = d; else if (type === 'tRNS') trns = d; else if (type === 'IDAT') idat.push(d);
    p += 12 + len;
  }
  if (depth !== 8 || ![2, 3, 6].includes(ct)) throw new Error(file + ': 8-bit RGBA, RGB or palette PNG expected');
  const bpp = ct === 6 ? 4 : ct === 2 ? 3 : 1, stride = w * bpp, raw = zlib.inflateSync(Buffer.concat(idat)), px = Buffer.alloc(h * stride);
  for (let y = 0; y < h; y++) {
    const f = raw[y * (stride + 1)], row = y * stride, src = y * (stride + 1) + 1;
    for (let i = 0; i < stride; i++) {
      const a = i >= bpp ? px[row + i - bpp] : 0, up = y ? px[row - stride + i] : 0, c = y && i >= bpp ? px[row - stride + i - bpp] : 0;
      let v = raw[src + i];
      if (f === 1) v += a; else if (f === 2) v += up; else if (f === 3) v += (a + up) >> 1;
      else if (f === 4) { const pa = Math.abs(up - c), pb = Math.abs(a - c), pc = Math.abs(a + up - 2 * c); v += pa <= pb && pa <= pc ? a : pb <= pc ? up : c; }
      px[row + i] = v & 255;
    }
  }
  const rgba = new Array(w * h);
  for (let i = 0; i < w * h; i++) {
    if (ct === 6) rgba[i] = [px[i * 4], px[i * 4 + 1], px[i * 4 + 2], px[i * 4 + 3]];
    else if (ct === 2) rgba[i] = [px[i * 3], px[i * 3 + 1], px[i * 3 + 2], 255];
    else rgba[i] = [plte[px[i] * 3], plte[px[i] * 3 + 1], plte[px[i] * 3 + 2], trns && px[i] < trns.length ? trns[px[i]] : 255];
  }
  return { w, h, rgba };
}

// ---------------------------------------------------------------- the cart's palette
function cartFiles(dir) {
  return fs.readdirSync(dir).filter((n) => /\.ember$/.test(n) && n !== 'title_logo.ember').sort();
}
// a cart that never calls palette() has the console's own 16 colours (kPaletteRGBA in console/core/console_device.cpp)
function consolePalette(repo) {
  const t = fs.readFileSync(path.join(repo, 'console', 'core', 'console_device.cpp'), 'utf8');
  const m = /kPaletteRGBA\[64\] = \{([^}]*)\}/.exec(t);
  const v = m[1].split(',').map((q) => q.trim()).filter(Boolean).map(Number), out = [];
  for (let i = 0; i < 16; i++) out.push([0, 1, 2].map((k) => v[i * 4 + k].toString(16).padStart(2, '0')).join(''));
  return out;
}
function cartPalette(dir, repo) {
  for (const n of cartFiles(dir)) {
    const t = fs.readFileSync(path.join(dir, n), 'utf8');
    const m = /palette\(\s*r?"""([\s\S]*?)"""/.exec(t);
    if (!m) continue;
    const cols = m[1].match(/(?:^|[\s,])([0-9a-fA-F]{6})(?=[\s*:,]|$)/gm);
    if (cols && cols.length >= 16) return cols.slice(0, 16).map((c) => c.replace(/[\s,]/g, '').toLowerCase());
  }
  return consolePalette(repo);
}

// ---------------------------------------------------------------- pictures as 2-D arrays of slot (-1 = transparent)
function loadPicture(file, pal, name) {
  const im = readPng(file), rows = [];
  for (let y = 0; y < im.h; y++) {
    const r = [];
    for (let x = 0; x < im.w; x++) {
      const [R, G, B, A] = im.rgba[y * im.w + x];
      if (A === 0) { r.push(-1); continue; }
      const hex = [R, G, B].map((v) => v.toString(16).padStart(2, '0')).join('');
      const i = pal.indexOf(hex);
      if (A !== 255 || i < 0) throw new Error(name + ': pixel (' + x + ',' + y + ') is ' + hex + '/' + A + ', not a colour of the game palette');
      r.push(i);
    }
    rows.push(r);
  }
  return { w: im.w, h: im.h, px: rows };
}

// ---------------------------------------------------------------- cutting a set of pixels into sprite rectangles
// mask(x,y) is true where a pixel must be covered. plan() returns {cost, rects, dots}: rectangles no larger than 32 x 32 (each becomes one
// sprite and its draw line) and, when dots is allowed, single pixels (drawn by tl_dots), that together cover every masked pixel. The cost
// is the number of characters the choice puts in the file: a sprite is its call and draw line (SPRITE_OVERHEAD) plus h rows of w digits and a
// two-character \n between rows; a dot is DOT_COST (the three base-64 digits of its place and colour). The cut is the cheapest one among all the ways to take out a run of empty rows or
// columns (and, for a rectangle that is too large, a cut across its long side), found with a memo, so a sprite is only as big as pays.
const SPRITE_OVERHEAD = 47;
const DOT_COST = 3;          // a scattered pixel is three characters of a per-frame string that tl_dots() draws
function plan(mask, x0, y0, x1, y1, dots) {
  const memo = new Map();
  const bbox = (X0, Y0, X1, Y1) => {
    let a = X1, b = Y1, c = X0, d = Y0, n = 0;
    for (let y = Y0; y < Y1; y++) for (let x = X0; x < X1; x++) if (mask(x, y)) { n++; if (x < a) a = x; if (x >= c) c = x + 1; if (y < b) b = y; if (y >= d) d = y + 1; }
    return n ? { x0: a, y0: b, x1: c, y1: d, n } : null;
  };
  const go = (X0, Y0, X1, Y1) => {
    const bb = bbox(X0, Y0, X1, Y1);
    if (!bb) return { cost: 0, rects: [], dots: [] };
    const key = bb.x0 + ',' + bb.y0 + ',' + bb.x1 + ',' + bb.y1;
    if (memo.has(key)) return memo.get(key);
    const w = bb.x1 - bb.x0, h = bb.y1 - bb.y0;
    let best = null;
    if (w <= SPRITE_DIM && h <= SPRITE_DIM) best = { cost: SPRITE_OVERHEAD + h * (w + 2) - 2, rects: [{ x: bb.x0, y: bb.y0, w, h }], dots: [] };
    if (dots && bb.n * DOT_COST < (best ? best.cost : Infinity)) {
      const ds = []; for (let y = bb.y0; y < bb.y1; y++) for (let x = bb.x0; x < bb.x1; x++) if (mask(x, y)) ds.push({ x, y });
      best = { cost: bb.n * DOT_COST, rects: [], dots: ds };
    }
    const tryCut = (parts) => {
      let cost = 0; const rects = [], ds = [];
      for (const q of parts) { const r = go(q[0], q[1], q[2], q[3]); cost += r.cost; rects.push(...r.rects); ds.push(...r.dots); }
      if (!best || cost < best.cost) best = { cost, rects, dots: ds };
    };
    // cuts that take out a run of empty columns or rows
    const emptyCol = (x) => { for (let y = bb.y0; y < bb.y1; y++) if (mask(x, y)) return false; return true; };
    const emptyRow = (y) => { for (let x = bb.x0; x < bb.x1; x++) if (mask(x, y)) return false; return true; };
    for (let x = bb.x0, s = -1; x <= bb.x1; x++) {
      const e = x < bb.x1 && emptyCol(x);
      if (e && s < 0) s = x; else if (!e && s >= 0) { tryCut([[bb.x0, bb.y0, s, bb.y1], [x, bb.y0, bb.x1, bb.y1]]); s = -1; }
    }
    for (let y = bb.y0, s = -1; y <= bb.y1; y++) {
      const e = y < bb.y1 && emptyRow(y);
      if (e && s < 0) s = y; else if (!e && s >= 0) { tryCut([[bb.x0, bb.y0, bb.x1, s], [bb.x0, y, bb.x1, bb.y1]]); s = -1; }
    }
    if (!best) {        // too large and no gap to cut at: cut the long side in equal parts
      if (w > SPRITE_DIM && w >= h) { const m = bb.x0 + Math.ceil(w / Math.ceil(w / SPRITE_DIM)); tryCut([[bb.x0, bb.y0, m, bb.y1], [m, bb.y0, bb.x1, bb.y1]]); }
      else { const m = bb.y0 + Math.ceil(h / Math.ceil(h / SPRITE_DIM)); tryCut([[bb.x0, bb.y0, bb.x1, m], [bb.x0, m, bb.x1, bb.y1]]); }
    }
    memo.set(key, best);
    return best;
  };
  return go(x0, y0, x1, y1);
}

function art(rect, get) {          // the rows of a rectangle as hex art; '.' where transparent
  const rows = [];
  for (let y = rect.y; y < rect.y + rect.h; y++) {
    let r = '';
    for (let x = rect.x; x < rect.x + rect.w; x++) { const v = get(x, y); r += v < 0 ? '.' : v.toString(16); }
    rows.push(r);
  }
  return rows;
}
// one sprite() call on one line: the rows are cut with \n inside an ordinary string (a raw string would cost a line a row)
function spriteCall(rows, slot, ind, multi) {
  if (multi) return ind + 'sprite(r"""' + rows.join('\n') + '""", ' + slot + ');';
  return ind + 'sprite("' + rows.join('\\n') + '", ' + slot + ');';
}

// ---------------------------------------------------------------- one game
function generate(repo, game) {
  const cfg = GAMES[game];
  const dir = path.join(repo, 'console', 'carts', game), logoDir = path.join(repo, 'assets', 'logos', game);
  const pal = cartPalette(dir, repo);
  const frames = [loadPicture(path.join(logoDir, 'logo.png'), pal, game + '/logo.png')];
  for (let i = 1; fs.existsSync(path.join(logoDir, 'f' + i + '.png')); i++) frames.push(loadPicture(path.join(logoDir, 'f' + i + '.png'), pal, game + '/f' + i + '.png'));
  const W = frames[0].w, H = frames[0].h;
  if (W > 156 || H > 64) throw new Error(game + ': the logo is ' + W + 'x' + H + ', at most 156 x 64');
  frames.forEach((f, i) => { if (f.w !== W || f.h !== H) throw new Error(game + ': frame ' + i + ' differs in size'); });
  const at = (f, x, y) => frames[f].px[y][x];
  // a pixel that is opaque at rest but transparent in some frame cannot be erased by a sprite: it is left out of the still part and
  // drawn by the pieces in every frame that shows it. Every other pixel stays in the still part, and a frame only draws the pixels
  // where it differs from the still part.
  const erase = [];
  for (let y = 0; y < H; y++) { erase.push([]); for (let x = 0; x < W; x++) { let e = false; if (at(0, x, y) >= 0) for (let f = 1; f < frames.length; f++) if (at(f, x, y) < 0) e = true; erase[y].push(e); } }
  // the still colour of a pixel: the colour most frames show there (f0 on a tie), so the frames differ from it as little as possible
  const base = []; for (let y = 0; y < H; y++) { base.push([]); for (let x = 0; x < W; x++) { const n = {}; let bv = at(0, x, y), bn = 0; for (let f = 0; f < frames.length; f++) { const v = at(f, x, y); if (v < 0) continue; n[v] = (n[v] || 0) + 1; if (n[v] > bn || (n[v] === bn && v === at(0, x, y))) { bn = n[v]; bv = v; } } base[y].push(bv); } }
  const stillAt = (x, y) => (erase[y][x] || at(0, x, y) < 0 ? -1 : base[y][x]);
  const stillMask = (x, y) => stillAt(x, y) >= 0;
  const tilesY = Math.ceil(H / SPRITE_DIM), tilesX = Math.ceil(W / SPRITE_DIM), th = Math.ceil(H / tilesY), tw = Math.ceil(W / tilesX);
  const still = [];
  for (let ty = 0; ty < tilesY; ty++) for (let tx = 0; tx < tilesX; tx++) still.push(...plan(stillMask, tx * tw, ty * th, Math.min(W, tx * tw + tw), Math.min(H, ty * th + th), false).rects);
  // per frame: the pieces that carry the pixels it shows differently from the still part
  const perFrame = frames.map((_, f) => {
    const mask = (x, y) => at(f, x, y) >= 0 && at(f, x, y) !== stillAt(x, y);
    // the moving pixels fall into groups far from each other: plan each group (a mask grown by 3 pixels, joined 8-connected) on its own
    const gid = new Int32Array(W * H).fill(-1); const groups = [];
    for (let y0 = 0; y0 < H; y0++) for (let x0 = 0; x0 < W; x0++) {
      if (gid[y0 * W + x0] >= 0 || !mask(x0, y0)) continue;
      const g = { x0: x0, y0: y0, x1: x0 + 1, y1: y0 + 1 }, st = [[x0, y0]]; gid[y0 * W + x0] = groups.length;
      while (st.length) {
        const [cx, cy] = st.pop();
        for (let dy = -3; dy <= 3; dy++) for (let dx = -3; dx <= 3; dx++) {
          const X = cx + dx, Y = cy + dy;
          if (X < 0 || Y < 0 || X >= W || Y >= H || gid[Y * W + X] >= 0 || !mask(X, Y)) continue;
          gid[Y * W + X] = groups.length; st.push([X, Y]);
        }
        if (cx < g.x0) g.x0 = cx; if (cx + 1 > g.x1) g.x1 = cx + 1; if (cy < g.y0) g.y0 = cy; if (cy + 1 > g.y1) g.y1 = cy + 1;
      }
      groups.push(g);
    }
    const list = [], dots = [];
    groups.forEach((g, gi) => {
      const r = plan((x, y) => gid[y * W + x] === gi && mask(x, y), g.x0, g.y0, g.x1, g.y1, true);
      r.rects.forEach((q) => list.push({ rect: q, rows: art(q, (x, y) => (gid[y * W + x] === gi && mask(x, y) ? at(f, x, y) : -1)) }));
      r.dots.forEach((d) => dots.push({ x: d.x, y: d.y, c: at(f, d.x, d.y) }));
    });
    list.dots = dots;
    return list;
  });
  // identical frames share one definition
  const key = (pf) => JSON.stringify([pf, pf.dots]);
  const alias = perFrame.map((pf, f) => { for (let g = 0; g < f; g++) if (key(perFrame[g]) === key(pf)) return g; return f; });
  const pool = Math.max.apply(null, perFrame.map((l) => l.length));
  const slots = still.length + pool;
  if (cfg.first + slots > 64) throw new Error(game + ': ' + slots + ' slots from ' + cfg.first + ' pass 63');
  // the still tiles read one row a line (a row costs one character, not two) when the file stays well under the line limit
  const stillRows = still.reduce((t, r) => t + r.h, 0), multi = stillRows + 200 <= MAX_LINES;
  const L = [];
  L.push('// title_logo.ember - GENERATED by tools/make_title_logos.cjs from assets/logos/' + game + '/*.png. Do not edit; run the tool.');
  L.push('// The title logo, ' + W + ' x ' + H + ': the still part is ' + still.length + ' sprites (slots ' + cfg.first + '..' + (cfg.first + still.length - 1) + '); what moves is drawn');
  L.push('// from ' + pool + ' piece slots (' + (cfg.first + still.length) + '..' + (cfg.first + slots - 1) + ') that are redefined when the frame changes.');
  L.push('// title_logo_load() defines the still sprites; title_logo_draw(x, y, t) draws the logo with its top-left at (x, y), t = ticks since the title opened.');
  L.push('');
  L.push('const TL_W: i64 = ' + W + ';');
  L.push('const TL_H: i64 = ' + H + ';');
  L.push('global tl_frame: i64 = -1;');
  L.push('');
  L.push('fn title_logo_load() {');
  still.forEach((r, i) => L.push(spriteCall(art(r, stillAt), cfg.first + i, '    ', multi)));
  L.push('    tl_frame = -1;');
  L.push('}');
  L.push('');
  L.push('fn tl_load_frame(f: i64) {');
  perFrame.forEach((list, f) => {
    if (alias[f] !== f || !list.length) return;
    const same = []; for (let g = f; g < frames.length; g++) if (alias[g] === f) same.push('f == ' + g);
    L.push('    if (' + same.join(' || ') + ') {');
    list.forEach((p, i) => L.push(spriteCall(p.rows, cfg.first + still.length + i, '        ')));
    L.push('    }');
  });
  L.push('}');
  L.push('');
  // scattered pixels, as one string per frame. Plain: three characters a pixel, (y * W + x) * 16 + colour in base 64 starting at the character 0.
  // Runs: four characters a run of 1 to 4 equal pixels in one row, the place (y * W + x) in three and (length - 1) * 16 + colour in one.
  // The cheaper of the two for this logo is written.
  const digit = (q) => String.fromCharCode(48 + q);
  const encPlain = (ds) => ds.map((d) => { const v = (d.y * W + d.x) * 16 + d.c; return digit(v >> 12) + digit((v >> 6) & 63) + digit(v & 63); }).join('');
  const encRuns = (ds) => {
    const sorted = ds.slice().sort((a, b) => a.y - b.y || a.x - b.x); let out = '';
    for (let i = 0; i < sorted.length;) {
      let n = 1; while (n < 4 && i + n < sorted.length && sorted[i + n].y === sorted[i].y && sorted[i + n].x === sorted[i].x + n && sorted[i + n].c === sorted[i].c) n++;
      const p = sorted[i].y * W + sorted[i].x; out += digit(p >> 12) + digit((p >> 6) & 63) + digit(p & 63) + digit((n - 1) * 16 + sorted[i].c); i += n;
    }
    return out;
  };
  const sumLen = (enc) => perFrame.reduce((t, l, f) => t + (alias[f] === f ? enc(l.dots).length : 0), 0);
  const runMode = sumLen(encRuns) < sumLen(encPlain), enc = runMode ? encRuns : encPlain;
  if (runMode) {
    L.push('// scattered pixels: four characters a run of 1 to 4 equal pixels of a row: the place (y * ' + W + ' + x) in three base-64 digits (the digit 0 is the character 0),');
    L.push('// then (run length - 1) * 16 + colour in one');
    L.push('fn tl_dots(d: u8[], x: i64, y: i64) {');
    L.push('    for (let mut i: i64 = 0; i + 3 < d.len; i += 4) {');
    L.push('        let p: i64 = ((d[i] as i64) - 48) * 4096 + ((d[i + 1] as i64) - 48) * 64 + ((d[i + 2] as i64) - 48);');
    L.push('        let q: i64 = (d[i + 3] as i64) - 48;');
    L.push('        for (let mut k: i64 = 0; k <= q / 16; k += 1) {');
    L.push('            pset(x + (p + k) % ' + W + ', y + (p + k) / ' + W + ', q % 16);');
    L.push('        }');
    L.push('    }');
    L.push('}');
  } else {
    L.push('// scattered pixels: three characters each, (y * ' + W + ' + x) * 16 + colour in base 64 (the digit 0 is the character 0)');
    L.push('fn tl_dots(d: u8[], x: i64, y: i64) {');
    L.push('    for (let mut i: i64 = 0; i + 2 < d.len; i += 3) {');
    L.push('        let v: i64 = ((d[i] as i64) - 48) * 4096 + ((d[i + 1] as i64) - 48) * 64 + ((d[i + 2] as i64) - 48);');
    L.push('        let p: i64 = v / 16;');
    L.push('        pset(x + p % ' + W + ', y + p / ' + W + ', v % 16);');
    L.push('    }');
    L.push('}');
  }
  L.push('');
  L.push('fn tl_draw_frame(f: i64, x: i64, y: i64) {');
  perFrame.forEach((list, f) => {
    if (alias[f] !== f || !(list.length || list.dots.length)) return;
    const same = []; for (let g = f; g < frames.length; g++) if (alias[g] === f) same.push('f == ' + g);
    L.push('    if (' + same.join(' || ') + ') {');
    list.forEach((p, i) => L.push('        spr(' + (cfg.first + still.length + i) + ', x + ' + p.rect.x + ', y + ' + p.rect.y + ', 0);'));
    if (list.dots.length) L.push('        tl_dots(r"""' + enc(list.dots) + '""", x, y);');
    L.push('    }');
  });
  L.push('}');
  L.push('');
  // the loop: steps of whole ticks
  const steps = cfg.play.map(([f, ms]) => [f, Math.max(1, Math.round(ms / TICK_MS))]);
  const total = steps.reduce((s, [, n]) => s + n, 0);
  L.push('fn title_logo_draw(x: i64, y: i64, t: i64) {');
  still.forEach((r, i) => L.push('    spr(' + (cfg.first + i) + ', x + ' + r.x + ', y + ' + r.y + ', 0);'));
  L.push('    let u: i64 = t % ' + total + ';');
  L.push('    let mut f: i64 = 0;');
  let acc = 0;
  steps.forEach(([f, n], i) => {
    acc += n;
    if (i === steps.length - 1) L.push('    ' + (i ? 'else { ' : '{ ') + 'f = ' + f + '; }');
    else L.push('    ' + (i ? 'else ' : '') + 'if (u < ' + acc + ') { f = ' + f + '; }');
  });
  L.push('    if (f != tl_frame) {');
  L.push('        tl_load_frame(f);');
  L.push('        tl_frame = f;');
  L.push('    }');
  L.push('    tl_draw_frame(f, x, y);');
  L.push('}');
  const text = L.join('\n') + '\n';
  const lines = text.split('\n').length - 1;
  const stats = { game, size: W + 'x' + H, still: still.length, pool, bytes: Buffer.byteLength(text), lines, slots: cfg.first + '..' + (cfg.first + slots - 1), frames: frames.length, loopTicks: total };
  if (process.env.TL_DEBUG) console.error(game, "still", still.map(r=>r.w+"x"+r.h).join(" "), "| pieces", perFrame.map(l=>l.reduce((s,p)=>s+p.rect.w*p.rect.h,0)).join(","), "n", perFrame.map(l=>l.length).join(","));
  if (stats.bytes > MAX_TEXT && !process.env.TL_NOBUDGET) throw new Error(game + ': ' + stats.bytes + ' bytes of text, at most ' + MAX_TEXT);
  if (lines > MAX_LINES) throw new Error(game + ': ' + lines + ' lines, at most ' + MAX_LINES);
  const all = [].concat(still.map((r) => art(r, stillAt).length * (r.w + 1)), perFrame.flat().map((p) => p.rows.length * (p.rect.w + 1)));
  if (Math.max.apply(null, all) > MAX_SPRITE_TEXT) throw new Error(game + ': a sprite is over ' + MAX_SPRITE_TEXT + ' bytes');
  return { text, stats, file: path.join(dir, 'title_logo.ember') };
}

function main() {
  const args = process.argv.slice(2), check = args.includes('--check'), rest = args.filter((a) => a !== '--check');
  const repo = path.resolve(rest[0] || path.join(__dirname, '..'));
  const only = rest.slice(1);
  let bad = 0;
  for (const game of Object.keys(GAMES)) {
    if (only.length && !only.includes(game)) continue;
    const dir = path.join(repo, 'assets', 'logos', game);
    if (!fs.existsSync(path.join(dir, 'logo.png'))) { if (check) continue; console.error(game + ': no assets/logos/' + game + '/logo.png'); process.exitCode = 2; continue; }
    let g;
    try { g = generate(repo, game); } catch (e) { console.error(e.message); process.exitCode = 2; continue; }
    if (check) {
      const have = fs.existsSync(g.file) ? fs.readFileSync(g.file, 'utf8') : null;
      if (have !== g.text) { console.error(game + ': console/carts/' + game + '/title_logo.ember is ' + (have === null ? 'missing' : 'stale') + '; run node tools/make_title_logos.cjs'); bad++; }
    } else {
      fs.writeFileSync(g.file, g.text);
      console.log(g.stats.game + ': ' + g.stats.size + ', ' + g.stats.still + ' still sprites + ' + g.stats.pool + ' piece slots (' + g.stats.slots + '), ' + g.stats.bytes + ' bytes, ' + g.stats.lines + ' lines, loop ' + g.stats.loopTicks + ' ticks');
    }
  }
  if (bad && !process.exitCode) process.exitCode = 1;
}
if (require.main === module) main();
module.exports = { GAMES, generate, readPng };
