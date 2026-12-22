#!/usr/bin/env node
// gen_textures.cjs [--check]   writes console/spike/blocks/src/tl_art_{fire,own}.ember: the block textures, looks, shade ramps
// and colours of the textures-and-light prototype (docs/planning/block_spike/TEXTURES_AND_LIGHT.md). SPIKE ONLY.
// Every picture is our own: 8x8 drawn by hand below, 16x16 from the small pattern functions below. One drawing serves both
// palettes: a letter is a role (base, dark mark, light mark, ...) and each palette says which colour plays it.
'use strict';
const fs = require('fs'), path = require('path');
const SRC = path.join(__dirname, '../../console/spike/blocks/src');

// ---- the drawings. Roles: a base, b dark, c light, d and e accents; A B C the second material of a two-material face.
const ART8 = {
  // turf from above: short slanting tufts, a light tip over a dark root
  turf_top: `aacaaaaa aabaaaca aaaaaaba caaaaaaa baaacaaa aaaabaaa aaaaaaac acaaaaab`,
  // turf from the side: a straight cushion with a light lip and a dark hem, on loam
  turf_side: `CCACCCAC AAAAAAAA BABBABAB aaaaaaaa acaabbaa aaaaaaaa abbaaaca aaaaaaaa`,
  // loam: flat pebbles in loose rows
  loam: `aaaabbba acaaaaaa aaaaaaaa bbaaacca aaaaaaaa aaccaaab aaaaaaaa abbaaaaa`,
  // slate: long clefts that step down as the beds do
  slate: `aaaaaaaa abbbaaca aaaabaaa aaaaabbb baaaaaaa aacaaaaa aaaabbba aaaaaaaa`,
  // shore sand: ripples
  sand: `aaaaaaaa abbaaaaa aaabbaaa aaaaabba aaaaaaaa aacaaaaa aaaccaaa aaaaaaaa`,
  // water: long glints
  water: `aaaaaaaa accaaaaa aaaaaaaa aaaaaaaa aaaaccca aaaaaaaa aaaaaaaa caaaaaac`,
  // cinderwood bark: long plates with cracks that show the ember inside
  bark: `abaacaba abaaaaba adaacaba aaaaaada baaaabaa bacaabaa bacaadaa abaaaaba`,
  // cinderwood cut across: rings
  rings: `bbbbbbbb baaaaaab baccccab bacddcab bacddcab baccccab baaaaaab bbbbbbbb`,
  // ember leaves: overlapping scales
  leaf: `caaacaaa aaabaaab aabcaabc abaaabaa caaacaaa aaabaaab bcaabcaa aabaaaba`,
  // slate with an ember vein
  vein: `aaaaaaaa aaddaaaa adeedaaa aaddabbb baaaaada aacaaded aaaabbda aaaaaaaa`,
  // slate brick: narrow courses
  brick: `cccccccb aaaaaaab aaaaaaab bbbbbbbb cccbcccc aaabaaaa aaabaaaa bbbbbbbb`,
  slab: `cccccccc caaaaaab caaaaaab caabbaab caabbaab caaaaaab caaaaaab cbbbbbbb`,
  // moss: round cushions, each with a light crown
  moss: `aabbaaaa abccbaaa aaaaaaaa aaaaaabb baaaabcc aaaaaaaa aaabbaaa aaaaaaaa`,
  moss_side: `CACCACCC AAAAAAAA BAABBAAB aBBaaBBa acaabbaa aaaaaaaa abbaaaca aaaaaaaa`,
  // cage light: crossed bars over a flame (mostly flame, so that it still glows when only its main colour is drawn)
  lamp: `bddddddb dbdeedbd ddbeebdd deebbeed deebbeed ddbeebdd dbdeedbd bddddddb`,
};
const NAMES = Object.keys(ART8);

// 16x16: the same ideas with room for detail. Each returns the role at (x, y); everything wraps at 16.
const w = (v) => ((v % 16) + 16) % 16;
const strokes = (list) => { const m = {}; for (const [x, y, s] of list) [...s].forEach((ch, i) => { if (ch !== ' ') m[w(x + i) + ',' + w(y)] = ch; }); return (x, y) => m[x + ',' + y]; };
const tufts = [[2, 1], [9, 0], [14, 4], [5, 5], [11, 7], [1, 9], [7, 11], [13, 12], [4, 14]];
const tuft = (() => { const m = {}; for (const [x, y] of tufts) { m[w(x + 1) + ',' + w(y)] = 'c'; m[w(x) + ',' + w(y + 1)] = 'c'; m[w(x) + ',' + w(y + 2)] = 'b'; m[w(x + 2) + ',' + w(y + 1)] = 'b'; } return (x, y) => m[x + ',' + y]; })();
const pebbles = strokes([[2, 1, 'cc'], [1, 2, 'bbbb'], [10, 3, 'c'], [9, 4, 'bbb'], [5, 6, 'ccc'], [4, 7, 'bbbbb'], [13, 8, 'cc'], [12, 9, 'bbbb'], [2, 11, 'c'], [1, 12, 'bbb'], [8, 13, 'cc'], [7, 14, 'bbbb']]);
const F16 = {
  turf_top: (x, y) => tuft(x, y) || 'a',
  turf_side: (x, y) => (y < 2 ? ((x * 5 + y * 3) % 7 < 4 ? 'C' : 'A') : y < 4 ? 'A' : y === 4 ? ((x * 3) % 5 < 2 ? 'A' : 'B') : y === 5 ? 'B' : pebbles(x, y) || 'a'),
  loam: (x, y) => pebbles(x, y) || 'a',
  slate: (x, y) => strokes([[1, 2, 'bbbb'], [5, 3, 'bbb'], [2, 3, 'cc'], [10, 5, 'bbbbb'], [15, 6, 'bb'], [11, 6, 'cc'], [3, 9, 'bbb'], [6, 10, 'bbbb'], [4, 10, 'cc'], [11, 13, 'bbbb'], [15, 14, 'b'], [12, 14, 'cc']])(x, y) || 'a',
  sand: (x, y) => { const h = [0, 0, 1, 2, 2, 2, 1, 0, 0, 0, 1, 2, 2, 2, 1, 0][x]; const k = w(y - h); return k === 2 || k === 10 ? (x % 8 < 6 ? 'b' : 'a') : k === 3 || k === 11 ? (x % 8 > 1 && x % 8 < 5 ? 'c' : 'a') : 'a'; },
  water: (x, y) => strokes([[2, 1, 'cccc'], [10, 4, 'ccccc'], [5, 7, 'bbbb'], [13, 9, 'cccc'], [4, 11, 'ccc'], [9, 14, 'bbbbb']])(x, y) || 'a',
  bark: (x, y) => { const p = (x + ((y >> 3) & 1) * 3) % 5; if (p === 0) return y % 8 === 7 ? 'a' : (x === 5 || x === 12) && (y & 7) > 2 && (y & 7) < 6 ? 'd' : 'b'; return p === 2 && (y + x) % 6 < 3 ? 'c' : 'a'; },
  rings: (x, y) => { const r = Math.max(Math.abs(x - 7.5), Math.abs(y - 7.5)); return r > 7 ? 'b' : r > 6 ? 'b' : r > 4 ? 'a' : r > 3 ? 'c' : r > 2 ? 'a' : r > 1 ? 'c' : 'd'; },
  leaf: (x, y) => { const s = (y >> 2) & 1, u = (x + s * 4) & 7, v = y & 3; const e = Math.abs(u - 3.5); return v === 3 ? (e < 1.5 ? 'b' : e < 3 ? 'a' : 'b') : v === 0 ? (e < 1 ? 'c' : 'a') : v === 2 && e > 3 ? 'b' : v === 1 && e < 1 ? 'c' : 'a'; },
  vein: (x, y) => strokes([[4, 2, 'dd'], [3, 3, 'deed'], [3, 4, 'deeed'], [4, 5, 'ded'], [5, 6, 'd'], [11, 8, 'dd'], [10, 9, 'deed'], [10, 10, 'ded'], [11, 11, 'd'], [2, 12, 'dd'], [1, 13, 'ded'], [2, 14, 'd']])(x, y) || F16.slate(x, y),
  brick: (x, y) => { const v = y & 7, u = (x + (y >> 3) * 8) & 15; return v === 7 ? 'b' : u === 15 ? 'b' : v === 0 ? 'c' : u === 0 ? 'c' : v === 6 && u > 9 ? 'b' : 'a'; },
  slab: (x, y) => (y === 15 || x === 15 ? 'b' : y === 0 || x === 0 ? 'c' : Math.abs(x - 7.5) + Math.abs(y - 7.5) < 3 ? 'b' : 'a'),
  moss: (x, y) => { const c = [[3, 3], [11, 2], [7, 8], [15, 9], [3, 13], [11, 14]]; for (const [a, b] of c) { const dx = Math.min(Math.abs(x - a), 16 - Math.abs(x - a)), dy = Math.min(Math.abs(y - b), 16 - Math.abs(y - b)), r = dx * dx + dy * dy; if (r < 3) return 'c'; if (r < 8) return 'a'; if (r < 12) return 'b'; } return 'a'; },
  moss_side: (x, y) => { const h = [6, 6, 5, 4, 4, 5, 7, 8, 7, 5, 4, 5, 6, 7, 7, 6][x]; return y < 2 ? ((x * 3 + y) % 5 < 3 ? 'C' : 'A') : y < h - 1 ? 'A' : y < h ? 'B' : pebbles(x, y) || 'a'; },
  lamp: (x, y) => { const p = Math.min(x, 15 - x), q = Math.min(y, 15 - y); if (p === q || (p === q + 1 && p < 7)) return 'b'; return Math.max(p, q) > 5 ? 'e' : 'd'; },
};

// The block game's palette, from the palette job (user's rule: the ember look, plus muted greens). Copied from
// ember-lang-palette docs/planning/cart_palettes/block_game_palette.json (2026-12-22, status "recommended"); the build warns when it moves on.
const PALETTE_JSON = process.env.BLOCK_PALETTE || '/home/connor/ember-lang-palette/docs/planning/cart_palettes/block_game_palette.json';
const GAME_RGB = '0b0e14 151b27 212a3a 35425a 34503a 687891 a5b2c4 dde5ee 3e1316 8e1d19 d4401c 85552f ffb53d efd08c 83995e 4b9bc9';
const GAME_DARKER = '001223560898bb43';   // its shade[1]; levels 2 to 4 are this map applied again
if (fs.existsSync(PALETTE_JSON)) {
  const j = JSON.parse(fs.readFileSync(PALETTE_JSON, 'utf8'));
  if (j.colors.map((c) => c.hex.slice(1)).join(' ') !== GAME_RGB || j.shade[1] !== GAME_DARKER) console.error('WARNING: ' + PALETTE_JSON + ' has changed: copy its colours and shade[1] here and render again');
}
// ---- the palettes. roles: a b c d e for a material; a two-material face takes A B C from the turf.
const hx = (s) => s.trim().split(/\s+/);
const PAL = {
  // the console's fixed colours
  fire: {
    rgb: null,
    roles: { turf: '546', loam: '98a', slate: '435', sand: 'dce', water: 'f46', bark: '43593', rings: 'cb4a9', leaf: 'a9b', vein: '435ce', brick: '546', moss: '436', lamp: 'c8cde' },
    // the next darker colour of each: greys down to 1, fires down to cinder, tide to steel
    darker: [0, 0, 1, 2, 3, 4, 5, 6, 0, 8, 9, 10, 11, 12, 13, 4],
    sky: { day: [6, 7], dusk: [10, 12], night: [0, 1] }, flat: null,
  },
  // the block game's own palette. AMBER (c) is for light only; MOSS (4) and LICHEN (e) stay rare
  own: {
    rgb: hx(GAME_RGB),
    roles: { turf: '536', loam: '98a', slate: '325', sand: 'db7', water: 'f36', bark: '32b9', rings: 'b8d9', leaf: 'a9b', vein: '325c7', brick: '536', moss: 'e45', lamp: 'c8cc7' },
    darker: [...GAME_DARKER].map((c) => parseInt(c, 16)),
    sky: { day: [6, 7], dusk: [10, 12], night: [0, 1] }, flat: null,
  },
  // an experiment for the palette job: with the light plane doing the darkening NIGHT is never drawn, so its slot goes to the
  // console's STEEL grey and slate can be a grey that a lamp really lights up
  plus: {
    rgb: hx(GAME_RGB.replace('151b27', '4b5a70')),
    roles: { turf: '536', loam: '98a', slate: '135', sand: 'db7', water: 'f36', bark: '32b9', rings: 'b8d9', leaf: 'a9b', vein: '135c7', brick: '536', moss: 'e45', lamp: 'c8cc7' },
    darker: [0, 3, 0, 2, 2, 1, 5, 6, 0, 8, 9, 8, 11, 11, 4, 3],
    sky: { day: [6, 7], dusk: [10, 12], night: [0, 2] }, flat: null,
  },
};
const TWO = { turf_side: ['loam', 'turf'], moss_side: ['loam', 'moss'] };
const MAT = { turf_top: 'turf', turf_side: 'loam', loam: 'loam', slate: 'slate', sand: 'sand', water: 'water', bark: 'bark', rings: 'rings', leaf: 'leaf', vein: 'vein', brick: 'brick', slab: 'brick', moss: 'moss', moss_side: 'loam', lamp: 'lamp' };
function paint(pal, name, ch) {
  const roles = PAL[pal].roles, low = 'abcde'.indexOf(ch), up = 'ABC'.indexOf(ch);
  const set = up >= 0 ? roles[TWO[name][1]] : roles[MAT[name]];
  const c = set[up >= 0 ? up : low];
  if (c === undefined) throw new Error(`${pal} ${name}: no colour for role ${ch}`);
  return c;
}
const rows8 = (n) => ART8[n].split(' ');
const rows16 = (n) => Array.from({ length: 16 }, (_, y) => Array.from({ length: 16 }, (_, x) => F16[n](x, y)).join(''));
const T = (n) => NAMES.indexOf(n);
// block id -> [top, side, bottom, emitted light]; ids are world.ember's, 10 is the cage light
const BLOCKS = { 1: ['turf_top', 'turf_side', 'loam', 0], 2: ['loam', 'loam', 'loam', 0], 3: ['slate', 'slate', 'slate', 0], 4: ['sand', 'sand', 'sand', 0],
  5: ['water', 'water', 'water', 0], 6: ['rings', 'bark', 'rings', 0], 7: ['leaf', 'leaf', 'leaf', 0], 8: ['vein', 'vein', 'vein', 0], 9: ['slab', 'brick', 'slab', 0], 10: ['lamp', 'lamp', 'lamp', 14],
  11: ['moss', 'moss_side', 'loam', 0] };

function build(pal) {
  const P = PAL[pal];
  let s = `// GENERATED by tools/blockspike/gen_textures.cjs. Do not edit. SPIKE ONLY. The "${pal}" palette: textures, looks, ramps, sky.\n`;
  s += 'fn load_art() {\n';
  for (const n of NAMES) for (const rows of [rows8(n), rows16(n)])
    s += `    vt_tex(r"""\n${rows.map((r) => [...r].map((ch) => paint(pal, n, ch)).join('')).join('\n')}\n""", ${T(n)});   // ${n}\n`;
  for (const [id, [t, sd, b, e]] of Object.entries(BLOCKS)) s += `    vt_block(${id}, ${T(t) | (T(sd) << 8) | (T(b) << 16)}, ${e}, 0);\n`;
  P.darker.forEach((d, c) => { s += `    vt_ramp(${c}, ${d});\n`; });
  // the flat renderer's three face colours: the main colour of the top and of the sides, one shade darker on the z sides
  const main = (n) => { const h = {}; rows8(n).join('').split('').forEach((ch) => { const c = paint(pal, n, ch); h[c] = (h[c] || 0) + 1; }); return parseInt(Object.entries(h).sort((a, b) => b[1] - a[1])[0][0], 16); };
  for (const [id, [t, sd]] of Object.entries(BLOCKS)) { const m = main(sd); s += `    vox_mat(${id}, ${main(t)}, ${m}, ${P.darker[m]});\n`; }
  s += '}\n';
  const sk = P.sky;
  s += `const SKY_HI: i64[3] = [${sk.day[0]}, ${sk.dusk[0]}, ${sk.night[0]}];\nconst SKY_LO: i64[3] = [${sk.day[1]}, ${sk.dusk[1]}, ${sk.night[1]}];\n`;
  // the colours by time of day (own palette only): day as drawn, dusk and night computed below
  const rgb = P.rgb ? P.rgb.map((h) => [0, 2, 4].map((k) => parseInt(h.slice(k, k + 2), 16))) : null;
  const tint = (c, m, keep) => c.map((v, k) => Math.round(v * (keep ? 1 : m[k])));
  const WARM = [8, 9, 10, 12, 13, 14];   // the fires keep their colour: a lamp still looks warm at night
  const sets = rgb ? [rgb, rgb.map((c, i) => tint(c, [1.0, 0.92, 0.88], WARM.includes(i))), rgb.map((c, i) => tint(c, [0.88, 0.93, 1.0], WARM.includes(i)))] : null;
  s += `const OWN_PAL: i64 = ${rgb ? 1 : 0};\nglobal g_rgb: u8[48];\n`;
  s += `const RGB: i64[144] = [${sets ? sets.flat(2).join(', ') : Array(144).fill(0).join(', ')}];\n`;
  s += 'fn set_pal(t: i64) {\n    if (OWN_PAL == 0) { return; }\n    for (let mut i: i64 = 0; i < 48; i += 1) { g_rgb[i] = RGB[t * 48 + i] as u8; }\n    vt_pal(g_rgb[..]);\n}\n';
  return s;
}
if (require.main === module) {
  let bad = 0;
  for (const p of Object.keys(PAL)) {
    const f = path.join(SRC, `tl_art_${p}.ember`), s = build(p);
    if (process.argv.includes('--check')) { if (!fs.existsSync(f) || fs.readFileSync(f, 'utf8') !== s) { console.error('stale: ' + f); bad = 1; } } else { fs.writeFileSync(f, s); console.log('wrote ' + f); }
  }
  process.exit(bad);
}
module.exports = { build, PAL, NAMES };
