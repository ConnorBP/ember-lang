#!/usr/bin/env node
// music_kit_test.cjs <REPO> [module.js ...] [--print-goldens]
// Tests of the Music tool's pure kit (web/console/music_kit.js, plan_MUSIC_KIT 5.1): the twin of the core
// sequencer, the tune text and block, the parser that mirrors the core's, the insert planner, the generator and
// the lifecycle model (music_model.cjs). Every section prints `ok <name>` or `FAIL <name>: <detail>`; the last
// line is `music_kit_test: PASS` or `music_kit_test: FAIL`. The sections that need a module (5.2) run once per
// module argument.
const fs = require('fs');
const path = require('path');
const vm = require('vm');

const argv = process.argv.slice(2);
const printGoldens = argv.includes('--print-goldens');
const pos = argv.filter((a) => a !== '--print-goldens');
if (pos.length < 1) { console.error('usage: music_kit_test.cjs <REPO> [module.js ...] [--print-goldens]'); process.exit(2); }
const REPO = path.resolve(pos[0]);
const MODULES = pos.slice(1).map((m) => path.resolve(m));
const WEB = path.join(REPO, 'web', 'console');

let failures = 0;
function ok(name, extra) { console.log('ok ' + name + (extra ? ' ' + extra : '')); }
function fail(name, detail) { failures++; const d = String(detail); console.log('FAIL ' + name + ': ' + (d.length > 900 ? d.slice(0, 900) + ' ...[cut]' : d)); }
function section(name, fn) {
  try { const r = fn(); if (r === 'skip') return; ok(name, typeof r === 'string' ? r : ''); }
  catch (e) { fail(name, (e && e.message) || String(e)); }
}
async function asection(name, fn) {
  try { const r = await fn(); ok(name, typeof r === 'string' ? r : ''); }
  catch (e) { fail(name, (e && e.message) || String(e)); }
}
function eq(a, b, what) {
  const x = JSON.stringify(a), y = JSON.stringify(b);
  if (x !== y) throw new Error((what ? what + ': ' : '') + 'got ' + x.slice(0, 300) + ' want ' + y.slice(0, 300));
}
function assert(c, what) { if (!c) throw new Error(what); }

function fnv1a(buf) {
  const b = typeof buf === 'string' ? Buffer.from(buf, 'latin1') : buf;
  let h = 2166136261 >>> 0;
  for (let i = 0; i < b.length; i++) { h ^= b[i]; h = Math.imul(h, 16777619) >>> 0; }
  return h >>> 0;
}
const hex8 = (v) => (v >>> 0).toString(16).padStart(8, '0');

// ---- load the pure files ----
function loadInto(files, extra) {
  const ctx = Object.assign({ console }, extra || {});
  ctx.window = ctx; ctx.self = ctx;
  vm.createContext(ctx);
  for (const f of files) vm.runInContext(fs.readFileSync(path.join(WEB, f), 'utf8'), ctx, { filename: f });
  return ctx;
}
const ctx = loadInto(['ide_lex.js', 'ide_sym.js', 'music_kit.js']);
const M = ctx.EP.Music;
const EPX = ctx.EP;

// ---- the golden set (2.9 / 5.1) ----
const MTPS = { calm: 10, tense: 7, upbeat: 6, wistful: 10 };
// name, mood, key, mode, bars, seed, tps (null = the mood's), drums, arp
const GSETS = [
  ['g01', 'calm', 5, 6, 4, 1, null, 0, 1], ['g02', 'calm', 0, 0, 1, 42, 5, 1, 1], ['g03', 'calm', 9, 7, 8, 777, null, 1, 0],
  ['g04', 'calm', 2, 3, 2, 123456, 16, 0, 0], ['g05', 'tense', 4, 2, 4, 777, null, 1, 0], ['g06', 'tense', 9, 5, 8, 31337, null, 1, 1],
  ['g07', 'tense', 1, 1, 1, 9, 16, 0, 1], ['g08', 'tense', 11, 4, 2, 2024, null, 1, 0], ['g09', 'upbeat', 7, 4, 4, 5, null, 1, 1],
  ['g10', 'upbeat', 0, 0, 8, 64, null, 1, 1], ['g11', 'upbeat', 6, 6, 2, 999999, 5, 0, 1], ['g12', 'upbeat', 3, 5, 1, 0, null, 1, 0],
  ['g13', 'wistful', 2, 1, 4, 11, null, 1, 1], ['g14', 'wistful', 9, 5, 8, 808, null, 0, 1], ['g15', 'wistful', 8, 7, 2, 3, null, 1, 0],
  ['g16', 'wistful', 4, 2, 1, 65535, null, 0, 0]
];
function goldenParams(i) {
  const g = GSETS[i];
  return { name: g[0], id: i + 1, mood: g[1], key: g[2], mode: g[3], bars: g[4], seed: g[5], tps: g[6] === null ? MTPS[g[1]] : g[6], drums: !!g[7], arp: !!g[8] };
}
const GOLDEN_TUNES = GSETS.map((g, i) => M.generate(goldenParams(i)));
function eventText(sim) {
  let s = '';
  for (const r of sim) for (const e of r.ev) s += r.t + ',' + e[0] + ',' + e[1] + ',' + e[2] + ',' + e[3] + ',' + e[4] + '\n';
  return s;
}
function goldenHashes(tune) {
  return { print: hex8(fnv1a(M.print(tune))), events: hex8(fnv1a(eventText(M.simulate(tune, 3600)))) };
}
// eventsFnv: frozen in wave 0, unchanged. printFnv: the v2 block of 2.2 (re-frozen once, at M2; plan 5.1).
const GOLDEN_HASHES = {
  g01: { print: '4b02a6d3', events: '2fb99783' },
  g02: { print: 'd025f339', events: 'f4206566' },
  g03: { print: 'a068eeab', events: '56214cf7' },
  g04: { print: '6b3f3adf', events: '1f962eb6' },
  g05: { print: 'ee87960d', events: '6b1532d5' },
  g06: { print: '955e197b', events: 'e5bb8d25' },
  g07: { print: 'e5669b05', events: '1401740c' },
  g08: { print: '058f1356', events: '16460a29' },
  g09: { print: 'ee20adb3', events: 'aaf93ed9' },
  g10: { print: 'ce8dc8df', events: 'da1fa944' },
  g11: { print: '06c4db8d', events: '8d0ab2c7' },
  g12: { print: '1210e5b8', events: '69b5c837' },
  g13: { print: 'de524cf1', events: '088a0922' },
  g14: { print: '1a0b7eaf', events: '52407849' },
  g15: { print: 'd1714299', events: '7de0fa86' },
  g16: { print: '95d80029', events: 'ba4afff3' }
};

if (printGoldens) {
  const out = {};
  GOLDEN_TUNES.forEach((t, i) => { out[GSETS[i][0]] = goldenHashes(t); });
  console.log(JSON.stringify(out, null, 1));
  process.exit(0);
}

// ---- seeded random parameter sets ----
function lcg(seed) { let x = seed >>> 0; return (n) => { x = (Math.imul(x, 1664525) + 1013904223) >>> 0; return (x >>> 8) % n; }; }
function randomParams(rnd, i) {
  const bars = [1, 2, 4, 8][rnd(4)];
  return { name: 'r' + i, id: 1 + rnd(999), mood: ['calm', 'tense', 'upbeat', 'wistful'][rnd(4)], key: rnd(12), mode: rnd(8), bars,
    seed: rnd(1000000), tps: 5 + rnd(12), drums: rnd(2) === 1, arp: rnd(2) === 1 };
}
const RANDOM_PARAMS = (() => { const r = lcg(20261208), a = []; for (let i = 0; i < 200; i++) a.push(randomParams(r, i)); return a; })();
const RANDOM_TUNES = RANDOM_PARAMS.map((p) => M.generate(p));

const MODEFILE = (m) => M.MODES[m];

// =================================================================================================================
// 5.1 pure sections
// =================================================================================================================
section('player_identity', () => {
  // the twin is the wave 0 text byte for byte (2.6): its source span is pinned by size, line count and hash
  const src = fs.readFileSync(path.join(WEB, 'music_kit.js'), 'latin1');
  const a = src.indexOf('  function createPlayer() {\n');
  assert(a >= 0, 'createPlayer not found');
  const e = src.indexOf('\n  }\n', a) + 5;
  const span = src.slice(a, e);
  const lines = span.split('\n').length - 1;
  assert(span.length === 5222, 'createPlayer span is ' + span.length + ' bytes, want 5222');
  assert(lines === 128, 'createPlayer span is ' + lines + ' lines, want 128');
  assert(hex8(fnv1a(span)) === '14cf697f', 'createPlayer span FNV-1a 32 ' + hex8(fnv1a(span)) + ', want 14cf697f');
  for (const gone of ['PLAYER', 'PLAYER_VERSION', 'findPlayer', 'planUpgradePlayer']) {
    assert(!(gone in M) && src.indexOf(gone) < 0, gone + ' must be gone from music_kit.js');
  }
  return '(5222 bytes, 128 lines, 14cf697f)';
});

section('format_example', () => {
  // the Hearth block of 2.2, printed from the Hearth preset, byte for byte
  const ex = [
    '// @tune hearth begin  gen=1 mood=calm seed=1 rolls=0.0.0.0.0',
    '// F major pentatonic, 90 bpm, 4 bars, lead pulse vol 7. Call tune_hearth(); to play it.',
    'fn tune_hearth() {',
    '    music(r"""tune hearth tps 10 key F mode pentatonic lead pulse 7',
    'lead   4.......7.9.....|5...7...7.....7.|5.......7.7.....|4...1...1.....0.',
    'bass   r.......f.......|r.......f.......|r.......f.......|r.......f.......',
    'arp    3...............|3...............|3...............|3...............',
    'drums  ................|................|................|................',
    'chords 0534',
    '    """);',
    '}',
    '// @tune hearth end', ''].join('\n');
  const hearth = M.generate(M.presetParams(0, { name: 'hearth' }));
  assert(M.print(hearth) === ex, 'print(Hearth) differs from the 2.2 block:\n' + M.print(hearth));
  const p = M.parse(ex);
  assert(!p.error, 'parse: ' + JSON.stringify(p.error));
  assert(M.validate(p.tune).length === 0, 'validate');
  assert(M.print(p.tune) === ex, 'print(parse(example)) differs from the example');
  // printText is the header and the five lanes: lines 4-9 of the block without the music( prefix
  const text = ex.split('\n').slice(3, 9).join('\n').replace('    music(r"""', '') + '\n';
  assert(M.printText(hearth) === text, 'printText differs from lines 4-9 of the block');
  // the sizes of the printed 1, 2, 4 and 8 bar blocks of one tense tune
  const sizes = [];
  for (const bars of [1, 2, 4, 8]) {
    sizes.push(Buffer.byteLength(M.print(M.generate({ name: 'town', mood: 'tense', key: 9, mode: 5, tps: 7, bars, seed: 777 }))));
  }
  eq(sizes, [349, 419, 557, 833], 'block sizes for 1, 2, 4, 8 bars');
  return '(Hearth block; sizes ' + sizes.join('/') + ')';
});

section('determinism', () => {
  const p = goldenParams(5);
  eq(M.print(M.generate(p)), M.print(M.generate(p)), 'twice');
  // the kit runs in its own vm context with its own Math: patch THAT Math.random (the outer realm's would not be seen)
  const kitMath = vm.runInContext('Math', ctx), savedRandom = kitMath.random;
  assert(kitMath !== Math, 'the kit context shares the outer Math: the guard would be vacuous');
  kitMath.random = () => { throw new Error('Math.random called'); };
  try {
    let threw = false;
    try { vm.runInContext('Math.random()', ctx); } catch (e) { threw = true; }
    assert(threw, 'the guard on the kit\'s Math.random is not installed');
    M.generate(goldenParams(9)); M.reroll(GOLDEN_TUNES[9], 0);
  } finally { kitMath.random = savedRandom; }
  const have = Object.keys(GOLDEN_HASHES).length;
  assert(have === 16, 'the golden hash table holds ' + have + ' entries, want 16 (run --print-goldens at MK0)');
  const bad = [];
  GOLDEN_TUNES.forEach((t, i) => {
    const h = goldenHashes(t), w = GOLDEN_HASHES[GSETS[i][0]];
    if (!w || w.print !== h.print || w.events !== h.events) bad.push(GSETS[i][0] + ' got ' + JSON.stringify(h) + ' want ' + JSON.stringify(w));
  });
  assert(!bad.length, 'golden mismatch: ' + bad.join('; '));
  return '(16 golden tunes match both hashes)';
});


function checkFormat(t, label) {
  const errs = M.validate(t);
  assert(errs.length === 0, label + ': validate ' + JSON.stringify(errs[0]));
  const bars = t.chords.length;
  for (const lane of ['lead', 'bass', 'arp', 'drums']) {
    const row = t[lane];
    assert(row.length === bars * 17 - 1, label + ': ' + lane + ' length ' + row.length);
    for (let b = 1; b < bars; b++) assert(row.charAt(b * 17 - 1) === '|', label + ': ' + lane + ' bar line');
    assert(row.split('|').length === bars, label + ': ' + lane + ' extra bar lines');
  }
  const text = M.print(t), p = M.parse(text);
  assert(!p.error, label + ': parse ' + JSON.stringify(p.error));
  eq(p.tune, t, label + ': parse(print(t)) deep equal');
  assert(M.print(p.tune) === text, label + ': re-print differs');
  const tt = M.printText(t), pt = M.parseText(tt);
  assert(!pt.error, label + ': parseText ' + pt.error);
  // the text carries no marker fields: those come back as the defaults
  eq(pt.tune, Object.assign({}, t, { gen: 1, mood: 'calm', seed: 1, rolls: [0, 0, 0, 0, 0] }), label + ': parseText(printText(t)) deep equal');
  assert(M.printText(pt.tune) === tt, label + ': re-printed text differs');
  if (bars === 8) assert(Buffer.byteLength(text) <= 1000, label + ': 8-bar block is ' + Buffer.byteLength(text) + ' bytes');
  assert(/^[\x20-\x7e\n]*$/.test(text), label + ': non-ASCII or control character in the block');
}
section('format', () => {
  GOLDEN_TUNES.forEach((t, i) => checkFormat(t, GSETS[i][0]));
  RANDOM_TUNES.forEach((t, i) => checkFormat(t, 'random ' + i));
  const worst = M.generate({ name: 'a'.repeat(24), mood: 'wistful', key: 10, mode: 7, tps: 16, bars: 8, seed: 999999, lw: 2, lv: 15, rolls: [999, 999, 999, 999, 999] });
  checkFormat(worst, 'worst case');
  const len = Buffer.byteLength(M.print(worst));
  assert(len <= 1000, 'worst case ' + len);
  return '(16 golden + 200 random + worst case ' + len + ' bytes)';
});

// ---- music_rules ----
const SCALE_PCS = (mode) => new Set([0, 1, 2, 3, 4, 5, 6].map((d) => M.deg(mode, d) % 12));
function leadOnsets(t) {      // [{b, s, d}] in order
  const out = [], bars = t.chords.length, row = t.lead;
  for (let g = 0; g < bars * 16; g++) {
    const c = row.charAt(g + Math.floor(g / 16));
    if (/[0-9a-e]/.test(c)) out.push({ b: Math.floor(g / 16), s: g % 16, d: c <= '9' ? +c : c.charCodeAt(0) - 87 });
  }
  return out;
}
function rulesCheck(t, label) {
  const mask = MODEFILE(t.mode).mask, bars = t.chords.length, ons = leadOnsets(t);
  assert(ons.length > 0, label + ': no lead onsets');
  const inMask = (d) => ((mask >> (d % 7)) & 1) !== 0;
  const chordOf = (b) => t.chords.charCodeAt(b) - 48;
  const isTone = (dd, c) => { const r = dd % 7; return r === c % 7 || r === (c + 2) % 7 || r === (c + 4) % 7; };
  ons.forEach((o, i) => {
    assert(o.d >= 0 && o.d <= 11, label + ': lead degree out of 0..11');
    assert(inMask(o.d), label + ': lead degree ' + o.d + ' is outside the mode mask');
    const lastInLoop = i === ons.length - 1;
    const lastInBar = i === ons.length - 1 || ons[i + 1].b !== o.b;
    if (!lastInLoop && (o.s % 4 === 0 || lastInBar)) {
      const c = chordOf(o.b);
      if (!isTone(o.d, c)) {
        let any = false;
        for (let k = -3; k <= 3; k++) { const dd = o.d + k; if (dd >= 0 && dd <= 11 && inMask(dd) && isTone(dd, c)) any = true; }
        assert(!any, label + ': strong-beat onset bar ' + o.b + ' step ' + o.s + ' degree ' + o.d + ' is not a chord tone though one was in reach');
      }
    }
  });
  const last = ons[ons.length - 1];
  assert([0, 2, 4].includes(last.d % 7), label + ': the cadence degree ' + last.d + ' is not a tonic-triad tone');
  const pcs = SCALE_PCS(t.mode);
  for (let g = 0; g < bars * 16; g++) {
    const c = t.bass.charAt(g + Math.floor(g / 16));
    assert('rtfo.-'.includes(c), label + ': bass char ' + c);
    const off = { r: 0, t: 2, f: 4, o: 7 }[c];
    if (off !== undefined) assert(pcs.has(M.deg(t.mode, chordOf(Math.floor(g / 16)) + off) % 12), label + ': bass pitch class outside the parent scale');
  }
  const n64 = Math.trunc(ons.length * 64 / (bars * 16));
  assert(n64 >= LIM.min && n64 <= LIM.max, label + ': onset density ' + n64 + ' outside ' + LIM.min + '..' + LIM.max);
  if (t.mood === 'calm' && bars >= 2) assert(n64 >= LIM.calm2, label + ': calm onset density ' + n64 + ' below ' + LIM.calm2);
  const sim = M.simulate(t, 2 * bars * 16 * t.tps);
  const v = M.voices(sim);
  assert(v.max <= 5, label + ': ' + v.max + ' voices');
  for (const r of sim) assert(r.ev.length <= 6, label + ': ' + r.ev.length + ' events in tick ' + r.t);
  return n64;
}
const LIM = { min: 8, max: 48, calm2: 10 };
section('music_rules', () => {
  const dens = {};
  const all = GOLDEN_TUNES.concat(RANDOM_TUNES);
  all.forEach((t, i) => {
    const n = rulesCheck(t, i < 16 ? GSETS[i][0] : 'random ' + (i - 16));
    (dens[t.mood] = dens[t.mood] || []).push(n);
  });
  const s = Object.keys(dens).map((m) => m + ' ' + Math.min(...dens[m]) + '..' + Math.max(...dens[m])).join(', ');
  return '(' + all.length + ' tunes; onsets per 64 steps: ' + s + ')';
});

section('parse_rejects', () => {
  // block-level errors of parse(): the begin and end markers, the one-call body and the text inside it
  const base = M.print(M.generate({ name: 'town', mood: 'calm', key: 5, mode: 6, tps: 10, bars: 1, seed: 1 }));
  const lines = base.split('\n');           // 12 lines + the empty tail
  assert(lines.length === 13 && lines[11] === '// @tune town end', 'the base block has 12 lines');
  assert(!M.parse(base).error, 'the base block must parse');
  const leadLine = lines[4];
  const cases = [
    // [what, text, line, message pattern]
    ['missing end marker', lines.slice(0, 11).join('\n') + '\n', 11, /missing '\/\/ @tune town end'/],
    ['end marker of another name', base.replace('// @tune town end', '// @tune other end'), 12, /missing '\/\/ @tune town end'/],
    ['no begin marker', lines.slice(1).join('\n'), 1, /must start with '\/\/ @tune <name> begin'/],
    ['capital in the name', base.replace(/town/g, 'Town'), 1, /lowercase letter/],
    ['25-character name', base.replace(/town/g, 'a'.repeat(25)), 1, /lowercase letter/],
    ['the text names another tune', base.replace('tune town tps', 'tune other tps'), 4, /names tune 'other' but the block is tune 'town'/],
    ['other function name', base.replace('fn tune_town()', 'fn tune_other()'), 3, /expected 'tune_town', found 'tune_other'/],
    ['no function', base.replace('fn tune_town() {', 'let x = 1; {'), 3, /expected 'fn', found 'let'/],
    ['two music calls', base.replace('    """);\n', '    """);\n    music(r"""tune town\nchords 0\n""");\n'), 11, /expected '\}', found 'music'/],
    ['a body that is not one call', base.replace('    music(r"""', '    cls(1);\n    music(r"""'), 4, /expected 'music', found 'cls'/],
    ['a plain string, not a raw one', base.replace('music(r"""', 'music("').replace('    """);', '    ");'), 4, /expected a raw string r"""\.\.\."""/],
    ['raw string not closed', base.replace('    """);', '    );'), 4, /raw string is not closed/],
    ['missing semicolon', base.replace('    """);', '    """)'), 11, /expected ';', found '\}'/],
    ['junk after the function', base.replace('}\n// @tune town end', '}\nx\n// @tune town end'), 12, /unexpected 'x' after the end of the function/],
    ['a bad character in a row', base.replace(leadLine, leadLine.replace('lead   4', 'lead   !')), 5, /lead, bar 1 step 1: '!' is not a degree/],
    ['a short row', base.replace(leadLine, 'lead   4...'), 5, /lead: the row has 4 characters, need 16 for 1 bar/],
    ['no chords line', base.replace('chords 0\n', '\n'), 4, /chords is missing/],
    ['the header of the text is bad', base.replace('tps 10', 'tps 99'), 4, /tps must be 2\.\.30/]
  ];
  for (const [what, text, line, re] of cases) {
    const r = M.parse(text);
    assert(r.error && r.tune === null, what + ': no error (' + JSON.stringify(r.error) + ')');
    assert(r.error.line === line, what + ': error line ' + r.error.line + ' want ' + line + ' (' + r.error.msg + ')');
    assert(re.test(r.error.msg), what + ': message ' + JSON.stringify(r.error.msg));
  }
  // comments, blank lines and any spacing around the call are free
  let r = M.parse(base.replace('    music(r"""', '\n\n   // a note\n\tmusic (   // more\n   r"""').replace('    """);', '    """ ) ; // done'));
  assert(!r.error, 'comments and blank lines: ' + JSON.stringify(r.error));
  eq(r.tune.name, 'town', 'name from a spaced block');
  // CRLF line endings
  r = M.parse(base.replace(/\n/g, '\r\n'));
  assert(!r.error, 'CRLF block: ' + JSON.stringify(r.error));
  // header fields: a missing or unreadable field takes its default
  r = M.parse(base.replace('gen=1 mood=calm seed=1 rolls=0.0.0.0.0', 'mood=loud seed=9999999 rolls=1.2'));
  assert(!r.error && r.tune.mood === 'calm' && r.tune.seed === 1 && r.tune.rolls.join('.') === '0.0.0.0.0' && r.tune.gen === 1, 'bad header fields take defaults');
  r = M.parse(base.replace('  gen=1 mood=calm seed=1 rolls=0.0.0.0.0', ''));
  assert(!r.error && r.tune.mood === 'calm' && r.tune.seed === 1, 'a begin line without fields');
  r = M.parse(base.replace('gen=1 mood=calm seed=1 rolls=0.0.0.0.0', 'gen=3 mood=wistful seed=42 rolls=1.2.3.4.5'));
  assert(!r.error && r.tune.gen === 3 && r.tune.mood === 'wistful' && r.tune.seed === 42 && r.tune.rolls.join('.') === '1.2.3.4.5', 'header fields are read');
  r = M.parse(base.replace('rolls=0.0.0.0.0', 'rolls=1.2.3.4.1000'));
  assert(!r.error && r.tune.rolls.join('.') === '0.0.0.0.0', 'a counter above 999 takes the default');
  // a block whose text has a lane with a bad length parses as an error, and validate agrees on the rows it can see
  eq(M.parse(base).tune.id, 'town', 'id equals name');
  return '(' + cases.length + ' broken blocks)';
});

section('resize_slur_repair', () => {
  const t0 = M.generate({ name: 'town', mood: 'calm', key: 5, mode: 6, tps: 10, bars: 2, seed: 1 });
  const lead = '-...0..~4......~|3...............';
  const bad = Object.assign({}, t0, { lead: lead });
  const r = M.resizeBars(bad, 1, 'main');
  eq(M.validate(r), [], 'resized to 1 bar validates');
  assert(r.lead.indexOf('~') === 7 && r.lead.length === 16 && r.lead.charAt(15) === '.', 'dangling ~ became a hold, good ~ kept: ' + r.lead);
  // control: the unrepaired fit would have been invalid
  const raw = Object.assign({}, bad, { lead: lead.slice(0, 16) });
  assert(M.validate(raw).length > 0, 'control: unrepaired truncation is invalid');
  // a valid slide survives a no-op resize
  eq(M.resizeBars(bad, 2, 'main').lead, lead, 'same-size resize keeps the lead');
});

section('validate_numbers', () => {
  const t0 = M.generate({ name: 'town', mood: 'calm', key: 5, mode: 6, tps: 10, bars: 1, seed: 1 });
  eq(M.validate(t0), [], 'valid');
  const table = [['name', 'name', 'Town'], ['name', 'name', ''], ['name', 'name', 'a'.repeat(25)], ['name', 'name', 'a-b'], ['name', 'name', '1a'], ['name', 'name', 5],
    ['tps', 'tps', 1], ['tps', 'tps', 31], ['key', 'key', -1], ['key', 'key', 12],
    ['mode', 'mode', 8], ['lw', 'lw', -1], ['lw', 'lw', 4], ['lv', 'lv', 0], ['lv', 'lv', 16]];
  for (const [lane, field, v] of table) {
    const t = Object.assign({}, t0, { [field]: v }), e = M.validate(t);
    assert(e.length === 1 && e[0].lane === lane && e[0].col === -1, field + '=' + JSON.stringify(v) + ': ' + JSON.stringify(e));
  }
  for (const w of [0, 1, 2, 3]) eq(M.validate(Object.assign({}, t0, { lw: w })), [], 'lw ' + w);
  for (const v of [1, 8, 15]) eq(M.validate(Object.assign({}, t0, { lv: v })), [], 'lv ' + v);
  for (const v of [2, 30]) eq(M.validate(Object.assign({}, t0, { tps: v })), [], 'tps ' + v);
  for (const nm of ['a', 'a'.repeat(24), 'a_1', 'town']) eq(M.validate(Object.assign({}, t0, { name: nm })), [], 'name ' + nm);
  assert(M.validate(Object.assign({}, t0, { tps: 1.5 })).length === 1, 'non-integer tps');
  // the id field is gone: a tune with no id (or any id) validates
  const noId = Object.assign({}, t0); delete noId.id;
  eq(M.validate(noId), [], 'no id field');
  // an absent lane ('' as parseText gives it) is not printable: validate flags its length, print refuses it
  const bare = M.parseText('tune a\nchords 0\n').tune;
  assert(M.validate(bare).some((e) => e.lane === 0 && /characters/.test(e.msg)), 'an absent lane fails validate');
  let threw = false; try { M.printText(bare); } catch (e) { threw = true; }
  assert(threw, 'printText refuses a tune with an absent lane');
  return '(' + table.length + ' number and name cases)';
});

// ---- parse_text: the core parser in JS (2.3, 5.3). The 38 ragged texts of the native fixtures and one text per
// log template; the expected lines are the core's (without the 'music: ' prefix). null = accepted. ----
const RH = 'tune hearth tps 10 key F mode pentatonic lead pulse 7\n';
const RL = 'lead   4.......7.9.....|5...7...7.....7.|5.......7.7.....|4...1...1.....0.\n';
const RB = 'bass   r.......f.......|r.......f.......|r.......f.......|r.......f.......\n';
const RA = 'arp    3...............|3...............|3...............|3...............\n';
const RD = 'drums  ................|................|................|................\n';
const RC = 'chords 0534\n';
const RAGGED = [
  ['canonical', RH + RL + RB + RA + RD + RC + '    ', null],
  ['no_labels_no_indent', 'tune a tps 10\n4.......7.9.....\nchords 0\n', 'line 2: a line must start with lead, bass, arp, drums or chords'],
  ['crlf_tabs', (RH + RL + RB + RA + RD + RC).replace(/\n/g, '\r\n').replace(/ {3}/g, '\t'), null],
  ['blank_lines_between', RH + '\n\n' + RL + '\n' + RB + '\n   \n' + RA + RD + '\n' + RC, null],
  ['short_rows', 'tune a\nlead 4..............\nchords 0\n', 'lead: the row has 15 characters, need 16 for 1 bar'],
  ['missing_numbers_tps', 'tune a tps\nchords 0\n', 'line 1: a header word needs a value'],
  ['missing_numbers_lead', 'tune a lead pulse\nchords 0\n', 'line 1: lead needs a wave (square pulse triangle saw) and a volume 1..15'],
  ['header_only', 'tune a tps 8', 'chords is missing (one digit 0-6 per bar)'],
  ['empty', '', 'empty tune'],
  ['blank_only', '\n  \r\n\t\n', 'empty tune'],
  ['extra_lines', 'tune a\nchords 0\ntempo 5\n', 'line 3: a line must start with lead, bass, arp, drums or chords'],
  ['range_tps99', 'tune a tps 99\nchords 0\n', 'line 1: tps must be 2..30 (ticks per step; 10 = 90 bpm)'],
  ['range_key15', 'tune a key 15\nchords 0\n', 'line 1: key must be C C# D D# E F F# G G# A A# B (or 0..11)'],
  ['range_mode9', 'tune a mode 9\nchords 0\n', 'line 1: mode must be major dorian phrygian lydian mixolydian minor pentatonic minor_pentatonic (or 0..7)'],
  ['range_wave4', 'tune a lead 4 7\nchords 0\n', 'line 1: lead needs a wave (square pulse triangle saw) and a volume 1..15'],
  ['range_vol20', 'tune a lead square 20\nchords 0\n', 'line 1: lead needs a wave (square pulse triangle saw) and a volume 1..15'],
  ['tps_one', 'tune a tps 1\nchords 0\n', 'line 1: tps must be 2..30 (ticks per step; 10 = 90 bpm)'],
  ['odd_bass_x', 'tune a\nbass r..x............\nchords 0\n', "bass, bar 1 step 4: 'x' is not a bass note (use r, t, f, o, . or -)"],
  ['odd_lead_utf8', 'tune a\nlead 4.\u00e9............\nchords 0\n', 'lead, bar 1 step 3: byte 0xc3 is not a degree (use 0-9, a-e, ., ~ or -)'],
  ['odd_chords_x', 'tune a\nchords 0x\n', "line 2: chords: bar 2: 'x' is not a chord (use 0-6)"],
  ['odd_chords_utf8', 'tune a\nchords 0\u00e9\n', 'line 2: chords: bar 2: byte 0xc3 is not a chord (use 0-6)'],
  ['long_rows_240', 'tune a\nlead ' + '.'.repeat(240) + '\nchords 0\n', 'line 2: lead: the row is longer than 8 bars'],
  ['huge_tps', 'tune a tps 999999999999\nchords 0\n', 'line 1: tps must be 2..30 (ticks per step; 10 = 90 bpm)'],
  ['huge_key', 'tune a key 999999999999\nchords 0\n', 'line 1: key must be C C# D D# E F F# G G# A A# B (or 0..11)'],
  ['name_caps', 'tune Town\nchords 0\n', 'line 1: the name must be a lowercase letter then up to 23 letters, digits or _'],
  ['name_25', 'tune ' + 'a'.repeat(25) + '\nchords 0\n', 'line 1: the name must be a lowercase letter then up to 23 letters, digits or _'],
  ['no_tune_word', 'song a\nchords 0\n', "line 1: the first line must start with 'tune <name>'"],
  ['unknown_header', 'tune a speed 5\nchords 0\n', 'line 1: unknown header word (use tps, key, mode, lead, bass, glide)'],
  ['lane_twice', 'tune a\nchords 0\nchords 1\n', 'line 3: chords is given twice'],
  ['lane_spaces', 'tune a\nlead 4... ....\nchords 0\n', 'line 2: lead needs one row with no spaces'],
  ['chords_9', 'tune a\nchords 012345601\n', 'line 2: chords needs 1 to 8 digits, one per bar'],
  ['chords_bad_digit', 'tune a\nchords 07\n', "line 2: chords: bar 2: '7' is not a chord (use 0-6)"],
  ['bar_sep', 'tune a\nlead ................x................\nchords 00\n', "lead, bar 1: expected '|' between bars"],
  ['too_many_words', 'tune a ' + 'tps 8 '.repeat(8) + '\nchords 0\n', 'line 1: too many words on the line'],
  ['too_large', 'tune a\nchords 0\n' + ' '.repeat(4100), 'tune too large (max 4096 bytes)'],
  ['drums_bad', 'tune a\ndrums 8...............\nchords 0\n', "drums, bar 1 step 1: '8' is not a drum code (use 1-7, . or 0)"],
  ['arp_bad', 'tune a\narp 5...............\nchords 0\n', "arp, bar 1 step 1: '5' is not an arpeggio code (use 2, 3, 4, . or -)"],
  ['lead_bad', 'tune a\nlead f...............\nchords 0\n', "lead, bar 1 step 1: 'f' is not a degree (use 0-9, a-e, ., ~ or -)"]
];
const ONE = '................';       // one empty bar of a row
const bytesOf = (...parts) => Uint8Array.from([].concat(...parts.map((p) => (typeof p === 'string' ? Array.from(Buffer.from(p, 'latin1')) : p))));
// one text per template of 2.3 (the numbers of its table), including both byte forms and every lane
const TEMPLATES = [
  [1, 'empty tune', ''],
  [2, 'tune too large (max 4096 bytes)', 'x'.repeat(4097)],
  [3, 'line 2: too many words on the line', 'tune a\n' + 'w '.repeat(17)],
  [4, "line 1: the first line must start with 'tune <name>'", 'lead 1\n'],
  [5, 'line 1: the name must be a lowercase letter then up to 23 letters, digits or _', 'tune\n'],
  [5, 'line 1: the name must be a lowercase letter then up to 23 letters, digits or _', 'tune a-b\n'],
  [5, 'line 1: the name must be a lowercase letter then up to 23 letters, digits or _', 'tune 1a\n'],
  [6, 'line 1: a header word needs a value', 'tune a key\n'],
  [6, 'line 1: a header word needs a value', 'tune a tps 8 mode\n'],
  [7, 'line 1: tps must be 2..30 (ticks per step; 10 = 90 bpm)', 'tune a tps 31\n'],
  [7, 'line 1: tps must be 2..30 (ticks per step; 10 = 90 bpm)', 'tune a tps x\n'],
  [8, 'line 1: key must be C C# D D# E F F# G G# A A# B (or 0..11)', 'tune a key H\n'],
  [8, 'line 1: key must be C C# D D# E F F# G G# A A# B (or 0..11)', 'tune a key 12\n'],
  [9, 'line 1: mode must be major dorian phrygian lydian mixolydian minor pentatonic minor_pentatonic (or 0..7)', 'tune a mode loud\n'],
  [10, 'line 1: lead needs a wave (square pulse triangle saw) and a volume 1..15', 'tune a lead saw 0\n'],
  [10, 'line 1: lead needs a wave (square pulse triangle saw) and a volume 1..15', 'tune a lead 4 8\n'],
  [11, 'line 1: unknown header word (use tps, key, mode, lead, bass, glide)', 'tune a bpm 90\n'],
  [12, 'line 2: a line must start with lead, bass, arp, drums or chords', 'tune a\nmelody 1\n'],
  ...['lead', 'bass', 'arp', 'drums', 'chords'].map((l) => [13, 'line 3: ' + l + ' is given twice', 'tune a\n' + l + ' 0\n' + l + ' 0\n']),
  ...['lead', 'bass', 'arp', 'drums', 'chords'].map((l) => [14, 'line 2: ' + l + ' needs one row with no spaces', 'tune a\n' + l + ' 0 0\n']),
  ...['lead', 'bass', 'arp', 'drums', 'chords'].map((l) => [14, 'line 2: ' + l + ' needs one row with no spaces', 'tune a\n' + l + '\n']),
  [15, 'line 2: chords needs 1 to 8 digits, one per bar', 'tune a\nchords 123456012\n'],
  [16, "line 2: chords: bar 1: '~' is not a chord (use 0-6)", 'tune a\nchords ~\n'],
  [16, "line 2: chords: bar 3: '9' is not a chord (use 0-6)", 'tune a\nchords 019\n'],
  [17, 'line 2: chords: bar 1: byte 0x01 is not a chord (use 0-6)', bytesOf('tune a\nchords ', [1], '\n')],
  [17, 'line 2: chords: bar 2: byte 0xff is not a chord (use 0-6)', bytesOf('tune a\nchords 0', [255], '\n')],
  [17, 'line 2: chords: bar 1: byte 0x7f is not a chord (use 0-6)', bytesOf('tune a\nchords ', [127], '\n')],
  [17, 'line 2: chords: bar 1: byte 0x00 is not a chord (use 0-6)', bytesOf('tune a\nchords ', [0], '\n')],
  ...['lead', 'bass', 'arp', 'drums'].map((l) => [18, 'line 2: ' + l + ': the row is longer than 8 bars', 'tune a\n' + l + ' ' + '.'.repeat(136) + '\nchords 0\n']),
  [19, 'chords is missing (one digit 0-6 per bar)', 'tune a\nlead ' + ONE + '\n'],
  [20, 'lead: the row has 17 characters, need 16 for 1 bar', 'tune a\nlead ' + ONE + '.\nchords 0\n'],
  [20, 'bass: the row has 16 characters, need 33 for 2 bars', 'tune a\nchords 01\nbass ' + ONE + '\n'],
  [20, 'drums: the row has 134 characters, need 135 for 8 bars', 'tune a\nchords 01234560\ndrums ' + '.'.repeat(134) + '\n'],
  [21, "lead, bar 1: expected '|' between bars", 'tune a\nchords 00\nlead ' + ONE + '.' + ONE + '\n'],
  [21, "arp, bar 2: expected '|' between bars", 'tune a\nchords 000\narp ' + ONE + '|' + ONE + '.' + ONE + '\n'],
  ...[['lead', '!', 'is not a degree (use 0-9, a-e, ., ~ or -)'], ['bass', 'q', 'is not a bass note (use r, t, f, o, . or -)'],
    ['arp', '1', 'is not an arpeggio code (use 2, 3, 4, . or -)'], ['drums', '9', 'is not a drum code (use 1-7, . or 0)']]
    .map(([l, ch, help]) => [22, l + ", bar 1 step 2: '" + ch + "' " + help, 'tune a\n' + l + ' .' + ch + '..............\nchords 0\n']),
  ...[['lead', 'is not a degree (use 0-9, a-e, ., ~ or -)'], ['bass', 'is not a bass note (use r, t, f, o, . or -)'],
    ['arp', 'is not an arpeggio code (use 2, 3, 4, . or -)'], ['drums', 'is not a drum code (use 1-7, . or 0)']]
    .map(([l, help]) => [23, l + ', bar 1 step 3: byte 0x01 ' + help, bytesOf('tune a\n' + l + ' ..', [1], '.............\nchords 0\n')]),
  [23, 'lead, bar 2 step 1: byte 0xe2 is not a degree (use 0-9, a-e, ., ~ or -)', bytesOf('tune a\nchords 00\nlead ' + ONE + '|', [0xe2], '...............\n')],
  [23, 'bass, bar 1 step 5: byte 0x7f is not a bass note (use r, t, f, o, . or -)', bytesOf('tune a\nbass ....', [127], '...........\nchords 0\n')],
  // plan_MUSIC_SLIDE 3.3: T24 (glide), T26 and T27 (the slur mark; T25 is the vibrato word of stage S7)
  [24, 'line 1: glide must be 0..1000 (milliseconds a slide takes)', 'tune a glide 1001\n'],
  [24, 'line 1: glide must be 0..1000 (milliseconds a slide takes)', 'tune a glide x\n'],
  [24, 'line 3: glide must be 0..1000 (milliseconds a slide takes)', 'tune a\nchords 0\nsection b glide 2000\n'],
  [26, "lead, bar 1 step 1: '~' must follow a note or its holds (it slurs that note into the next)", 'tune a\nlead ~...............\nchords 0\n'],
  [26, "lead, bar 1 step 4: '~' must follow a note or its holds (it slurs that note into the next)", 'tune a\nlead 0.-~4...........\nchords 0\n'],
  [26, "lead, bar 2 step 2: '~' must follow a note or its holds (it slurs that note into the next)", 'tune a\nlead 0...............|.~..............\nchords 00\n'],
  [27, "lead, bar 1 step 3: '~' must come right before a note (the note it slides into)", 'tune a\nlead 0.~~4...........\nchords 0\n'],
  [27, "lead, bar 1 step 3: '~' must come right before a note (the note it slides into)", 'tune a\nlead 0.~-4...........\nchords 0\n'],
  [27, "lead, bar 1 step 16: '~' must come right before a note (the note it slides into)", 'tune a\nlead -0.............~\nchords 0\n'],
  [27, "section b lead, bar 1 step 3: '~' must come right before a note (the note it slides into)", 'tune a\nchords 0\nsection b\nlead 0.~.............\n'],
  [22, "bass, bar 1 step 3: '~' is not a bass note (use r, t, f, o, . or -)", 'tune a\nbass r.~.............\nchords 0\n'],
  [22, "arp, bar 1 step 3: '~' is not an arpeggio code (use 2, 3, 4, . or -)", 'tune a\narp 2.~.............\nchords 0\n'],
  [22, "drums, bar 1 step 3: '~' is not a drum code (use 1-7, . or 0)", 'tune a\ndrums 1.~.............\nchords 0\n']
];
section('parse_text', () => {
  const names = new Set();
  RAGGED.forEach(([name, text, want]) => {
    assert(!names.has(name), 'duplicate case ' + name); names.add(name);
    const r = M.parseText(text);
    if (want === null) {
      assert(!r.error && r.tune, name + ': rejected with ' + JSON.stringify(r.error));
    } else {
      assert(r.tune === null && r.error === want, name + ': got ' + JSON.stringify(r.error) + ' want ' + JSON.stringify(want));
    }
  });
  assert(RAGGED.length === 38, 'the ragged table holds ' + RAGGED.length + ' texts, want 38');
  const seenT = new Set();
  TEMPLATES.forEach(([n, want, text], i) => {
    const r = M.parseText(text);
    assert(r.tune === null && r.error === want, 'template ' + n + ' text ' + i + ': got ' + JSON.stringify(r.error) + ' want ' + JSON.stringify(want));
    assert(/^[\x20-\x7e]*$/.test(r.error), 'template ' + n + ': the line is not printable ASCII');
    seenT.add(n);
  });
  for (const n of [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 26, 27]) assert(seenT.has(n), 'no text for template ' + n);
  // acceptance: exactly what the core accepts
  const canon = M.parseText(RAGGED[0][1]);
  assert(!canon.error, 'canonical');
  const mk = (t, r) => { const x = M.parseText(t); assert(!x.error, 'rejected: ' + JSON.stringify(x.error)); return x.tune; };
  const crlf = mk(RAGGED[2][1]);
  eq(crlf, canon.tune, 'CRLF with tabs parses to the canonical tune');
  eq(mk(RAGGED[3][1]), canon.tune, 'blank lines between lanes parse to the canonical tune');
  eq(canon.tune, Object.assign({}, canon.tune, { name: 'hearth', id: 'hearth', tps: 10, key: 5, mode: 6, lw: 1, lv: 7, gen: 1, mood: 'calm', seed: 1, rolls: [0, 0, 0, 0, 0] }), 'canonical header fields');
  eq(mk('tune a key 3 tps 12 lead 2 4 mode 1\nchords 0\n'), mk('tune a mode dorian lead triangle 4 tps 12 key D#\nchords 0\n'), 'header words in any order, by name or number');
  eq(mk('tune a tps 3 tps 9 key C key 7\nchords 0\n').tps, 9, 'a repeated header word takes its last value');
  eq(mk('tune a tps 3 tps 9 key C key 7\nchords 0\n').key, 7, 'a repeated key takes its last value');
  const dflt = mk('tune a\nchords 0\n');
  eq([dflt.tps, dflt.key, dflt.mode, dflt.lw, dflt.lv, dflt.lead, dflt.bass, dflt.arp, dflt.drums], [8, 0, 0, 0, 8, '', '', '', ''], 'header defaults and absent lanes');
  eq(M.MODES.map((m) => mk('tune a mode ' + m.word + '\nchords 0\n').mode), [0, 1, 2, 3, 4, 5, 6, 7], 'the mode words');
  eq(M.KEYS.map((k) => mk('tune a key ' + k + '\nchords 0\n').key), [0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11], 'the key words');
  eq(M.WAVES.map((w) => mk('tune a lead ' + w + ' 1\nchords 0\n').lw), [0, 1, 2, 3], 'the wave words');
  eq(mk('tune a tps 0030\nchords 0\n').tps, 30, 'a number may carry leading zeros (1 to 4 digits)');
  assert(M.parseText('tune a tps 00030\nchords 0\n').error, 'five digits are out of range');
  assert(!M.parseText('tune ' + 'a'.repeat(24) + '\nchords 0\n').error, 'a 24-character name is accepted');
  assert(!M.parseText('tune a\n' + 'lead ' + ONE + '\nchords 0').error && !M.parseText('tune a\nchords 0 \n lead ' + ONE + '\n').error, 'no final LF, trailing and leading spaces');
  assert(!M.parseText('tune a\nchords 00000000\ndrums ' + ('0000000000000000|').repeat(7) + '0000000000000000\n').error, 'eight bars with the drum code 0');
  eq(M.parseText(' '.repeat(4096)).error, 'empty tune', 'a 4096-byte text of separators is empty, not too large');
  const big = 'tune a\nchords 0\n' + ' '.repeat(4096 - 16);
  assert(!M.parseText(big).error, 'a text of exactly 4096 bytes is accepted');
  assert(M.parseText(big + ' ').error === 'tune too large (max 4096 bytes)', '4097 bytes are refused');
  // a string and the same bytes as a Uint8Array give the same answer; every printed tune parses back
  eq(M.parseText(Buffer.from(RAGGED[2][1], 'utf8')), M.parseText(RAGGED[2][1]), 'bytes and string agree');
  // a string is encoded exactly as TextEncoder does (the page's path): a lone surrogate is U+FFFD, EF BF BD, never CESU bytes
  for (const lone of ['\ud800', '\udc00', '\ud83d']) {
    const t = 'tune a\nlead 4.' + lone + '...........\nchords 0\n';
    eq(M.parseText(t), M.parseText(Buffer.from(new TextEncoder().encode(t))), 'a lone surrogate parses like its TextEncoder bytes');
    eq(M.parseText(t).error, 'lead, bar 1 step 3: byte 0xef is not a degree (use 0-9, a-e, ., ~ or -)', 'a lone surrogate is byte 0xef');
  }
  eq(M.parseText('tune a\nlead 4.\ud83d\ude00..........\nchords 0\n').error, 'lead, bar 1 step 3: byte 0xf0 is not a degree (use 0-9, a-e, ., ~ or -)', 'a valid pair stays 4 bytes');
  return '(38 ragged texts, ' + TEMPLATES.length + ' template texts, acceptance table)';
});

// ---- plan_MUSIC_SLIDE: the slur mark, the glide word and the slide flags (T3, T5, T6 and the texts T4 plays through the core) ----
const SLUR = 'tune sl tps 6 key E mode phrygian lead square 6 glide 50\nlead   0.....~4...1.0.-|--3.5..~8.......\nbass   r.......f.......|r.......o.......\narp    4...............|2...............\ndrums  1.2.4.1.2.4.1.2.|1.2.4.1.2.4.1.2.\nchords 01\n';
const SLUR_PLAIN = SLUR.replace(/~/g, '.');
const H = 8, S = 16, GL = (ms) => ms << 12;
// texts for T4: edge cases of the slur through the twin and the core (every tick equal), then seeded random ones
const SLIDE_TEXTS = (() => {
  const full = (head, l, extra) => 'tune sx ' + head + '\nlead   ' + l + '\nbass   ' + 'r.......f.......|r.......o.......'.slice(0, l.length) + '\narp    ' + '4...............|2...............'.slice(0, l.length) + '\ndrums  ' + '1.2.4.1.2.4.1.2.|1.2.4.1.2.4.1.2.'.slice(0, l.length) + '\nchords ' + '03'.slice(0, (l.length + 1) / 17) + '\n' + (extra || '');
  return [
    SLUR,
    full('tps 5 glide 0', '0.....~4...1.0.-|--3.5..~8.......'),
    full('tps 5 glide 1000', '0.....~4...1.0.-|--3.5..~8.......'),
    full('tps 7 key A mode minor lead pulse 9 glide 20', '3~7.~5.2~1.....~|3...~d...~2.....'),                         // a slur across '|', the loop wrap, runs of eighths
    full('tps 8', '0..............~|0..............~'),                                                                 // 16-step notes: 2,113 ms unclamped, no HOLD at tps 8
    full('tps 6', '0..............~|7..............~'),                                                                 // 16-step notes slurred onward at tps 6
    full('tps 5', '7......~7.......|7......~7.......'),                                                                 // ties
    full('tps 5 glide 40', '0.....~4...1.0.-|--3.5..~8.......', 'vary lead every 1 mode scramble\n'),
    full('tps 5 glide 40', '0.....~4...1.0.-|--3.5..~8.......', 'vary lead every 1 mode motif\n'),
    full('tps 5 glide 40', '0.....~4...1.0.-|--3.5..~8.......', 'vary lead every 1 mode ornament\n'),
    full('tps 5 glide 40', '0.....~4...1.0.-|--3.5..~8.......', 'vary lead every 1 mode fill\n'),
    full('tps 5 glide 40', '0.....~4...1.0.-|--3.5..~8.......', 'vary lead every 1 for 1 mode drift\n'),
    // sections: glide inherited, overridden, and a slur into a section switch through order
    'tune sx tps 5 key E mode phrygian lead square 6 glide 80\nlead   0.~4...~7.......\nbass   r...............\narp    4...............\ndrums  1.......2.......\nchords 0\nsection b tps 6 lead saw 7\nlead   7.~4.~2.........\nsection c glide 10\nlead   2.~5....~0......\norder  main:2 b:1 c:2\n'
  ];
})();
const slurify = (text, seed) => {      // a seeded pass that turns valid '.' of each lead row into '~' and draws a glide word
  const r = lcg(seed), isDeg = (c) => /[0-9a-e]/.test(c);
  const out = text.split('\n').map((line, i) => {
    if (i === 0) return line.startsWith('tune ') && r(3) ? line + ' glide ' + [0, 25, 60, 90, 300][r(5)] : line;
    const m = /^lead(\s+)(\S+)$/.exec(line);
    if (!m) return line;
    const a = m[2].split('');
    for (let k = 0; k < a.length; k++) {
      if (a[k] !== '.' || r(4) !== 0) continue;
      let j = k + 1; while (j < a.length && a[j] === '|') j++;
      if (j >= a.length) j = 0;
      if (!isDeg(a[j])) continue;
      let d = 1, ok = false;
      for (let q = k - 1; q >= 0 && d <= 15; q--) { if (a[q] === '|') continue; if (isDeg(a[q])) { ok = true; break; } if (a[q] !== '.') break; d++; }
      if (ok) a[k] = '~';
    }
    return 'lead' + m[1] + a.join('');
  });
  return out.join('\n');
};
const SLIDE_RANDOM = (() => {
  const a = [];
  for (let i = 0; i < 40; i++) {
    const t = slurify(M.printText(RANDOM_TUNES[i * 5]), 7000 + i);
    if (/~/.test(t) && !M.parseText(t).error) a.push(t);
  }
  return a;
})();
section('slide_records', () => {
  // (T3) the hand-checked records of the 2-bar tune: HOLD on the notes slurred onward, SLIDE on the notes they slur into
  const recs = (text, ticks) => { const o = []; for (const r of M.simulate(M.parseText(text).tune, ticks)) for (const e of r.ev) if (e[5] === 0) o.push([r.t].concat(e.slice(0, 5))); return o; };
  const want = [[1, H, 330, 330, 680, 6], [43, S | GL(50), 330, 494, 380, 6], [67, 0, 349, 349, 180, 6], [79, 0, 330, 330, 180, 6], [109, 0, 440, 440, 180, 6],
    [121, H, 524, 524, 380, 6], [145, S | GL(50), 524, 699, 780, 6], [193, H, 330, 330, 680, 6]];
  eq(recs(SLUR, 200), want, 'the slide records of the hand-checked tune');
  // the same tune with ~ written as . : same ticks, f1, ms and vol, flags 0 and f0 == f1
  const plain = recs(SLUR_PLAIN, 200);
  eq(plain.map((r) => [r[0], r[3], r[4], r[5]]), want.map((r) => [r[0], r[3], r[4], r[5]]), 'the plain copy has the same ticks, f1, ms and vol');
  assert(plain.every((r) => r[1] === 0 && r[2] === r[3]), 'the plain copy has flags 0 and f0 == f1');
  // a tie and the loop wrap; the 2-second limit (16 steps at tps 8 is 2,113 ms unclamped)
  const tie = recs('tune ti tps 6\nlead   7......~7.......\nchords 0\n', 200);
  assert(tie[0][1] === H && tie[1][1] === (S | GL(60)) && tie[1][2] === tie[1][3], 'a tie: HOLD, then SLIDE with f0 == f1 and the 60 ms default glide: ' + JSON.stringify(tie.slice(0, 2)));
  const w8 = recs('tune w8 tps 8\nlead   0..............~\nchords 0\n', 500), w6 = recs('tune w6 tps 6\nlead   0..............~\nchords 0\n', 500);
  assert(w8[0][1] === 0 && w8[1][1] === 0 && w8[0][4] === 2000, 'a 2,113 ms note slurs into nothing: plain records, ms 2000');
  assert(w6[0][1] === H && w6[1][1] === (H | S | GL(60)), 'a 1,580 ms note slurs onward');
  // glide is clamped to the note: glide 1000 on a 180 ms note
  const gl = recs('tune gl tps 6 glide 1000\nlead   0.~3.-..........\nchords 0\n', 100);
  assert(gl[1][4] === 180 && ((gl[1][1] >> 12) & 1023) === 180, 'the glide is min(glide, ms): ' + JSON.stringify(gl[1]));
  // (T5) the rejects equal the table, and validate() reports the same text
  for (const [n, want2, text] of TEMPLATES.filter((t) => t[0] === 26 || t[0] === 27 || t[0] === 24)) assert(M.parseText(text).error === want2, 'T' + n + ': ' + M.parseText(text).error);
  const tn = M.parseText(SLUR).tune;
  assert(M.validate(tn).length === 0, 'the slur tune validates');
  assert(M.validate(Object.assign({}, tn, { lead: '~...............|................' })).some((e) => /'~' must follow a note/.test(e.msg)), 'validate: T26');
  assert(M.validate(Object.assign({}, tn, { lead: '0.~.............|................' })).some((e) => /'~' must come right before a note/.test(e.msg)), 'validate: T27');
  assert(M.validate(Object.assign({}, tn, { glide: 1001 })).some((e) => e.lane === 'glide'), 'validate: glide range');
  // (T6) round trip: glide prints only when it is not 60; a section prints its own only when it differs from main's; old tunes print as before
  assert(/^tune sl tps 6 key E mode phrygian lead square 6 glide 50\nlead   0\.\.\.\.\.~4\.\.\.1\.0\.-\|--3\.5\.\.~8\.\.\.\.\.\.\.\nbass /.test(M.printText(M.parseText(SLUR).tune)), 'the slur tune prints with its glide word and its rows as written');
  assert(!/glide/.test(M.printText(M.parseText(SLUR.replace(' glide 50', ' glide 60')).tune)), 'glide 60 is the default and is not printed');
  const sec = 'tune a glide 80\nlead   0.~4............\nbass   r...............\narp    4...............\ndrums  1...............\nchords 0\nsection b\nlead   0.~5............\nsection c glide 20\nlead   0.~6............\nsection d glide 80\nlead   0.~7............\n';
  const st = M.parseText(sec).tune;
  eq(st.sections.map((x) => x.glide), [undefined, 20, 80], 'sections keep an explicit glide only');
  const pt = M.printText(st);
  assert(/^section b tps 8 key C mode major lead square 8\n/m.test(pt) && /^section c [^\n]* glide 20\n/m.test(pt) && /^section d tps 8 key C mode major lead square 8\n/m.test(pt) && /^tune a [^\n]* glide 80\n/.test(pt), 'the printed header words: ' + pt.split('\n').filter((l) => /^(tune|section)/.test(l)).join(' / '));
  eq(M.printText(M.parseText(pt).tune), pt, 'print(parse(print(t))) is stable');
  for (const t of SLIDE_TEXTS.concat(SLIDE_RANDOM)) { const p = M.printText(M.parseText(t).tune); eq(M.printText(M.parseText(p).tune), p, 'stable print of a slide text'); }
  // the old texts carry no ~, no glide word and no flag: the printed form and the records are what they were
  assert(!/glide|~/.test(M.printText(GOLDEN_TUNES[0])), 'a generated tune prints without the new words');
  assert(M.simulate(GOLDEN_TUNES[0], 600).every((r) => r.ev.every((e) => e[0] <= 4)), 'generated tunes play flagless records');
  // vary_fix_slurs: a ~ whose next step in a varied bar is not a degree becomes a plain hold, and never turns up on its own
  const vt = M.parseText('tune v tps 5 glide 40\nlead   0.....~4...1.0.-\nvary lead every 1 mode scramble\nchords 0\n').tune;
  const flagged = M.simulate(vt, 3000).filter((r) => r.ev.some((e) => e[0] > 4)).length;
  assert(flagged > 0, 'varied lead bars still carry slides');
  return '(8 hand-checked records, tie, wrap, 2 s rule, glide clamp, 3 templates, validate, round trip, ' + SLIDE_TEXTS.length + ' + ' + SLIDE_RANDOM.length + ' texts print stable)';
});

// ---- insert (2.8): exact before/after strings ----
function apply(src, r) { return src.slice(0, r.at) + r.ins + src.slice(r.at + r.del.length); }
function clone2(t) { return JSON.parse(JSON.stringify(t)); }
section('insert', () => {
  const mk = (name) => M.generate({ name: name || 'town', mood: 'calm', key: 5, mode: 6, tps: 10, bars: 1, seed: 1 });
  const T = mk(), PRINT = M.print(T);
  const plan = (src, caret, tune, opts) => M.planInsert(src, caret, tune || T, Object.assign({ sym: EPX.Sym.index(src) }, opts));
  const expectEq = (what, got, want) => { if (got !== want) throw new Error(what + ':\n--- got ---\n' + got + '\n--- want ---\n' + want); };
  let r, n = 0;
  const run = (what, src, caret, opts, want, tune) => { r = plan(src, caret, tune, opts); assert(r.ok, what + ': refused: ' + r.msg); expectEq(what, apply(src, r), want); n++; return r; };
  const refuse = (what, src, caret, opts, re, tune) => { r = plan(src, caret, tune, opts); assert(!r.ok && re.test(r.msg), what + ': ' + JSON.stringify(r)); assert(r.del === '' && r.ins === '', what + ': refusal carries an edit'); n++; };
  const START = { start: true };
  const ENTRY = '@entry\nfn start_music() -> i64 {\n    tune_town();\n    return 1;\n}\n\n';
  const RELOAD = '@on_reload\nfn reload_music() {\n    tune_town();\n}\n\n';

  // case 2: new tune, "start it" ticked, the cart is safe
  run('empty cart', '', 0, START, PRINT + '\n' + ENTRY + RELOAD);
  assert(r.kase === 2 && r.at === 0 && r.del === '' && r.caret === 0, 'empty cart: case, range and caret');
  assert(r.msg === 'Added tune_town and started it in @entry and @on_reload', 'case 2 message: ' + r.msg);
  const full = '@entry\nfn boot() -> i64 {\n    cls(1);\n    return 1;\n}\n\n// after a swap\n@on_reload\nfn reloaded() {\n    cls(2);\n}\n\n@on_tick\nfn tick() {\n}\n';
  run('entry and on_reload, multi-line bodies', full, 0, START,
    PRINT + '\n' + full.replace('    cls(1);', '    tune_town();\n    cls(1);').replace('    cls(2);', '    tune_town();\n    cls(2);'));
  assert(r.kase === 2 && r.at === 0, 'the block lands before @entry, the range starts there');
  const range = (src, out) => { // the changed span is one range: everything outside [at, at + ins.length) is unchanged
    assert(out.slice(0, r.at) === src.slice(0, r.at) && out.slice(out.length - (src.length - r.at - r.del.length)) === src.slice(r.at + r.del.length), 'outside the range');
  };
  range(full, apply(full, r));
  const oneLine = '@entry fn boot() -> i64 { return 1; }\n@on_reload fn reloaded() { cls(2); }\n';
  run('one-line bodies', oneLine, 0, START, PRINT + '\n@entry fn boot() -> i64 { tune_town(); return 1; }\n@on_reload fn reloaded() { tune_town(); cls(2); }\n');
  const indent2 = '@entry\nfn boot() -> i64 {\n  load();\n  return 1;\n}\n@on_reload\nfn reloaded() {\n\t// note\n\tcls(2);\n}\n';
  run('the indent of the first body line (two spaces, a tab after a comment)', indent2, 0, START,
    PRINT + '\n' + indent2.replace('  load();', '  tune_town();\n  load();').replace('\t// note', '\ttune_town();\n\t// note'));
  run('empty bodies take four spaces', '@entry\nfn boot() -> i64 {\n}\n@on_reload\nfn reloaded() {\n}\n', 0, START,
    PRINT + '\n@entry\nfn boot() -> i64 {\n    tune_town();\n}\n@on_reload\nfn reloaded() {\n    tune_town();\n}\n');
  run('only @entry: on_reload is created after the block', '@entry\nfn boot() -> i64 {\n    return 1;\n}\n', 0, START,
    PRINT + '\n' + RELOAD + '@entry\nfn boot() -> i64 {\n    tune_town();\n    return 1;\n}\n');
  run('only @on_reload: entry is created after the block', '@on_reload\nfn reloaded() {\n    cls(2);\n}\n', 0, START,
    PRINT + '\n' + ENTRY + '@on_reload\nfn reloaded() {\n    tune_town();\n    cls(2);\n}\n');
  run('only @on_tick: both hooks are created before it', '@on_tick\nfn tick() {\n    cls(1);\n}\n', 0, START,
    PRINT + '\n' + ENTRY + RELOAD + '@on_tick\nfn tick() {\n    cls(1);\n}\n');
  run('the comment lines above the first hook stay with it', 'const A: i64 = 1;\n\n// draws\n@on_tick\nfn tick() {\n}\n', 0, START,
    'const A: i64 = 1;\n\n' + PRINT + '\n' + ENTRY + RELOAD + '// draws\n@on_tick\nfn tick() {\n}\n');
  run('no hook: the block and both hooks go at the end', 'fn a() {\n}\n', 0, START, 'fn a() {\n}\n\n' + PRINT + '\n' + ENTRY + RELOAD);
  run('no hook, no final newline', 'fn a() {\n}', 0, START, 'fn a() {\n}\n\n' + PRINT + '\n' + ENTRY + RELOAD);
  run('start_music is taken: the new hook gets a digit', 'fn start_music() {\n}\n@on_tick\nfn tick() {\n}\n', 0, START,
    'fn start_music() {\n}\n\n' + PRINT + '\n' + ENTRY.replace('start_music', 'start_music2') + RELOAD + '@on_tick\nfn tick() {\n}\n');
  run('start_music and start_music2 are taken', 'fn start_music() {\n}\nfn start_music2() {\n}\n@on_tick\nfn tick() {\n}\n', 0, START,
    'fn start_music() {\n}\nfn start_music2() {\n}\n\n' + PRINT + '\n' + ENTRY.replace('start_music', 'start_music3') + RELOAD + '@on_tick\nfn tick() {\n}\n');
  run('reload_music is taken by a global', 'global reload_music: i64 = 0;\n@on_tick\nfn tick() {\n}\n', 0, START,
    'global reload_music: i64 = 0;\n\n' + PRINT + '\n' + ENTRY + RELOAD.replace('reload_music', 'reload_music2') + '@on_tick\nfn tick() {\n}\n');
  const CAVE = M.print(mk('cave'));
  run('a previous block does not count as a call', CAVE + '\n@entry\nfn boot() -> i64 {\n    return 1;\n}\n', 0, START,
    CAVE + '\n' + PRINT + '\n' + RELOAD + '@entry\nfn boot() -> i64 {\n    tune_town();\n    return 1;\n}\n');
  assert(r.kase === 2, 'case 2 with another block present');

  // an unsafe cart gets case 3 and its own message: it already starts its own music
  const UNSAFE = 'This cart already starts its own music; add tune_town(); where it should start';
  run('a music native is called', '@entry\nfn boot() -> i64 {\n    music_stop();\n    return 1;\n}\n', 0, START,
    PRINT + '\n@entry\nfn boot() -> i64 {\n    music_stop();\n    return 1;\n}\n');
  assert(r.kase === 3 && r.msg === UNSAFE, 'music_stop() message: ' + r.msg);
  run('music_pos is read', '@on_tick\nfn tick() {\n    let p = music_pos();\n}\n', 0, START, PRINT + '\n@on_tick\nfn tick() {\n    let p = music_pos();\n}\n');
  assert(r.kase === 3, 'music_pos() makes the cart unsafe');
  run('a tune_ function is called', '@entry\nfn boot() -> i64 {\n    tune_old();\n    return 1;\n}\n', 0, START,
    PRINT + '\n@entry\nfn boot() -> i64 {\n    tune_old();\n    return 1;\n}\n');
  assert(r.kase === 3 && r.msg === UNSAFE, 'tune_old() message: ' + r.msg);
  run('a namespaced hook', 'namespace foo {\n    @entry\n    fn boot() -> i64 {\n        return 1;\n    }\n}\n', 0, START,
    PRINT + '\nnamespace foo {\n    @entry\n    fn boot() -> i64 {\n        return 1;\n    }\n}\n');
  assert(r.kase === 3 && r.msg === UNSAFE, 'namespaced hook message');
  // comments and strings never count
  run('a call in a comment and in a string', '// music_stop();\n@entry\nfn boot() -> i64 {\n    let s: u8[] = "tune_old(); music()";\n    return 1;\n}\n', 0, START,
    PRINT + '\n' + RELOAD + '// music_stop();\n@entry\nfn boot() -> i64 {\n    tune_town();\n    let s: u8[] = "tune_old(); music()";\n    return 1;\n}\n');
  assert(r.kase === 2, 'comments and strings do not make a cart unsafe');

  // case 3: the block only, at the caret's anchor (the box unticked)
  const PLAIN = 'Added tune_town. Call tune_town(); where it should start';
  const decls = 'fn a() {\n    let x = 1;\n}\n\nfn b() {\n}\n';
  run('caret inside a function', decls, decls.indexOf('let x'), {}, PRINT + '\n' + decls);
  assert(r.kase === 3 && r.msg === PLAIN && r.caret === 0, 'case 3 message and caret: ' + r.msg);
  run('the box unticked leaves the hooks alone', '@entry\nfn boot() -> i64 {\n    return 1;\n}\n', 0, { start: false }, PRINT + '\n@entry\nfn boot() -> i64 {\n    return 1;\n}\n');
  const withCom = 'fn a() {\n}\n\n/* a comment\n   over two lines */\nfn b() {\n}\n';
  run('caret inside a block comment', withCom, withCom.indexOf('over two'), {}, 'fn a() {\n}\n\n/* a comment\n   over two lines */\n\n' + PRINT + '\nfn b() {\n}\n');
  const raw = 'const S: u8[] = r"""\nline\n""";\n\nfn b() {\n}\n';
  run('caret inside a raw string', raw, raw.indexOf('line'), {}, PRINT + '\n' + raw);
  const sprite = 'fn a() {\n}\n\nconst SPR: u8[] = r"""\nrow one\nrow two\n""";\n\nfn b() {\n}\n';
  run('caret inside a sprite raw string', sprite, sprite.indexOf('row two'), {}, 'fn a() {\n}\n\n' + PRINT + '\nconst SPR: u8[] = r"""\nrow one\nrow two\n""";\n\nfn b() {\n}\n');
  run('doc comments stay with the function', '// does a\n@inline\nfn a() {\n}\n', 0, {}, PRINT + '\n// does a\n@inline\nfn a() {\n}\n');
  run('caret after everything', 'fn a() {\n}\n', 11, {}, 'fn a() {\n}\n\n' + PRINT + '\n');
  run('end of text without a newline', 'fn a() {\n}\n// end', 20, {}, 'fn a() {\n}\n// end\n\n' + PRINT + '\n');
  run('caret at the end of a declaration is still inside it', 'fn a() {\n}', 10, {}, PRINT + '\nfn a() {\n}');
  const ns = 'namespace foo {\n    fn a() {}\n}\nfn z() {}\n';
  run('caret inside a namespace', ns, ns.indexOf('fn a'), {}, PRINT + '\n' + ns);
  run('code after a closing brace on its line', 'fn a() {\n    cls(1);\n} fn b() {\n    cls(2);\n}\n', 30, {},
    'fn a() {\n    cls(1);\n} \n\n' + PRINT + '\nfn b() {\n    cls(2);\n}\n');
  run('annotation on the shared line stays with its function', '@on_tick\nfn a() {\n    cls(1);\n} @on_tick fn b() {\n    cls(2);\n}\n', 40, {},
    '@on_tick\nfn a() {\n    cls(1);\n} \n\n' + PRINT + '\n@on_tick fn b() {\n    cls(2);\n}\n');
  const afterBlock = CAVE + '\nfn a() {\n}\n';
  run('a block already in the cart: the new block lands at the caret anchor', afterBlock, CAVE.length + 3, {}, CAVE + '\n' + PRINT + '\nfn a() {\n}\n');
  const inside = CAVE + 'fn a() {\n}\n';
  run('caret inside another block moves to the block start', inside, 40, {}, PRINT + '\n' + inside);

  // case 1: update, only the block changes
  const base = '@entry\nfn boot() -> i64 {\n    tune_town();\n    return 1;\n}\n\n' + PRINT + '\n@on_tick\nfn tick() {\n}\n';
  const T2 = M.revoice(T, { key: 7, tps: 8 });
  const upd = run('update in place', base, 5, START, base.replace(PRINT, M.print(T2)), T2);
  assert(upd.kase === 1 && upd.del === PRINT && upd.ins === M.print(T2), 'update replaces exactly the block');
  assert(/^Updated tune_town\. It plays at the next hot swap if @on_reload calls tune_town\(\); otherwise press Restart\.$/.test(upd.msg), 'update message: ' + upd.msg);
  run('update to identical text', base, 0, {}, base);
  const rr = M.reroll(T, 1);
  run('update after a re-roll writes the counters', base, 0, {}, base.replace(PRINT, M.print(rr)), rr);
  assert(/rolls=0\.1\.0\.0\.0/.test(r.ins), 'rolls in the marker line');

  // the name
  refuse('user fn tune_town', 'fn tune_town() {\n}\n', 0, START, /already used by your code \(line 1\)/);
  refuse('global tune_town after the block (byName keeps only the first)', PRINT + '\nglobal tune_town: i64 = 0;\n', 0, {}, /tune_town/);
  refuse('const tune_town', 'const tune_town: i64 = 1;\n', 0, {}, /tune_town/);
  r = plan('namespace a {\n    fn tune_town() {}\n}\n', 0, T, {});
  assert(r.ok, 'a namespaced tune_town is not a collision: ' + r.msg); n++;
  r = plan('fn tune_engine() {\n}\n@on_tick\nfn tick() {\n    tune_engine();\n}\n', 0, T, {});
  assert(r.ok, 'another tune_ function is not a collision (only the exact name is): ' + r.msg); n++;
  const oldBlock = M.print(mk('old')).split('tune_old').join('tune_town');
  refuse('tune_town inside another block', oldBlock, 0, {}, /already used by your code/);
  refuse('two blocks named town', PRINT + PRINT, 0, {}, /used by two blocks/);
  refuse('invalid tune', '', 0, {}, /not valid/, Object.assign({}, T, { lv: 0 }));
  refuse('invalid name', '', 0, {}, /name must be/, Object.assign({}, T, { name: 'Town' }));
  refuse('invalid row', '', 0, {}, /not valid: Lead, bar 1 step 1/, Object.assign({}, T, { lead: '!' + T.lead.slice(1) }));
  // broken blocks
  refuse('tune block without an end', 'fn a() {\n}\n// @tune lost begin  gen=1\nfn tune_lost() {\n}\n', 0, {}, /Line 3: the tune block 'lost' has no end line/);
  refuse('update of an unreadable block', PRINT.replace('tps 10', 'tps 99'), 0, {}, /cannot be read \(line 4: tps must be 2\.\.30/);
  const unreadable = M.print(mk('cave')).replace('tps 10', 'tps 99');
  assert(!M.findBlocks(unreadable)[0].ok, 'the unreadable block is listed with ok false');
  run('an unreadable block of another name does not stop a new tune', unreadable, 0, {}, PRINT + '\n' + unreadable);
  // markers that do not count
  const inCom = 'fn a() {\n}\n/*\n' + PRINT + '*/\n';
  assert(M.findBlocks(inCom).length === 0, 'a block inside a /* */ comment is not listed');
  const inRaw = 'const S: u8[] = r"""\n' + PRINT + '""";\n';
  assert(M.findBlocks(inRaw).length === 0, 'a block inside a raw string is not listed');
  run('a block in a comment is not an update', inCom, 0, {}, PRINT + '\n' + inCom);
  assert(M.findBlocks(PRINT).length === 1 && M.findBlocks(PRINT)[0].ok, 'a real block is listed and ok');
  // block list fields
  const fb = M.findBlocks('x\n' + PRINT)[0];
  assert(fb.name === 'town' && fb.start === 2 && fb.end === 2 + PRINT.length && fb.line === 2 && fb.ok && fb.error === null && !('id' in fb), 'findBlocks fields ' + JSON.stringify(fb));
  eq(M.findBlocks(CAVE + PRINT).map((b) => b.name), ['cave', 'town'], 'two blocks in order');

  // HOMEFIRE and LAST EMBER themselves (case 2 on carts of their size, with their own hooks)
  for (const cart of ['homefire', 'last_ember', 'warmlings']) {
    const f = path.join(REPO, 'console', 'carts', cart + '.ember');
    if (!fs.existsSync(f)) throw new Error(f + ' is missing');
    let src = fs.readFileSync(f, 'utf8');
    if (M.findBlocks(src).length) {                    // a cart with music of its own (G1, G2): the insert is tested on its bare copy
      r = plan(src, 0, T, START);
      assert(r.ok && r.kase === 3 && r.msg === UNSAFE, cart + ': with its own music the insert takes case 3 and says so: ' + JSON.stringify({ ok: r.ok, kase: r.kase, msg: r.msg }));
      for (const b of M.findBlocks(src).slice().reverse()) src = src.slice(0, b.start) + src.slice(b.end);
      src = src.replace(/\btune_[a-z][a-z0-9_]*\(\);[ \t]*/g, '').replace(/\bmusic_(?:stop|pause|volume|duck|lane|filter|tempo|transpose|vary|section|queue|cue)\((?:[^()]|\([^()]*\))*\);[ \t]*/g, '');
    }
    r = plan(src, 0, T, START);
    assert(r.ok && r.kase === 2, cart + ': ' + JSON.stringify({ ok: r.ok, kase: r.kase, msg: r.msg }));
    const out = apply(src, r);
    range(src, out);
    const sy = EPX.Sym.index(out);
    const fns = sy.syms.filter((s) => s.kind === 'fn' && s.name === 'tune_town');
    assert(fns.length === 1, cart + ': tune_town is declared ' + fns.length + ' times');
    const calls = out.split('tune_town();').length - 1;
    assert(calls === 3, cart + ': ' + calls + ' mentions of tune_town();, want 3 (the block comment, entry and reload)');
    for (const hook of ['@entry', '@on_reload']) {
      const fn = sy.syms.find((s) => s.kind === 'fn' && s.anns.indexOf(hook) >= 0);
      assert(fn, cart + ': no ' + hook);
      const body = out.slice(fn.body[0], fn.body[1]);
      assert(/^\{\s*(\/\/[^\n]*\n\s*)*tune_town\(\);/.test(body.replace(/\{\s*\n/, '{\n')) || /^\{ ?\n?\s*tune_town\(\);/.test(body), cart + ' ' + hook + ' body does not start with the call: ' + body.slice(0, 60));
    }
    assert(M.findBlocks(out).length === 1 && M.findBlocks(out)[0].ok, cart + ': the block is listed');
    assert(out.length - src.length === r.ins.length - r.del.length, cart + ': length bookkeeping');
    n++;
  }
  return '(' + n + ' cases)';
});

section('injection', () => {
  const T = M.generate({ name: 'town', mood: 'calm', key: 5, mode: 6, tps: 10, bars: 1, seed: 1 });
  const refused = (t, what) => {
    for (const fn of [M.print, M.printText]) {
      let threw = false; try { fn(t); } catch (e) { threw = true; }
      assert(threw, fn === M.print ? 'print accepted ' + what : 'printText accepted ' + what);
    }
    for (const opts of [{ start: true }, { start: false }]) {
      const r = M.planInsert('', 0, t, Object.assign({ sym: EPX.Sym.index('') }, opts));
      assert(!r.ok && r.ins === '' && r.del === '', 'planInsert accepted ' + what);
    }
  };
  for (const name of ['a"b', 'x(); evil', 'Town', 'a'.repeat(25), '', '1abc', 'a-b', 'a b', 'a\nb', 'tune_x"""']) refused(Object.assign({}, T, { name }), 'the name ' + JSON.stringify(name));
  M.print(Object.assign({}, T, { name: 'a'.repeat(24) }));
  for (const bad of ['"', '\\', '\n', '/*', ')', ';', '"""', '\r', '\t', ' ']) {
    const row = '0' + bad + T.lead.slice(2);
    for (const lane of ['lead', 'bass', 'arp', 'drums']) refused(Object.assign({}, T, { [lane]: row }), JSON.stringify(bad) + ' in ' + lane);
    refused(Object.assign({}, T, { chords: bad }), JSON.stringify(bad) + ' in chords');
  }
  // the numbers cannot carry text either
  for (const [f, v] of [['tps', '8"'], ['key', '1; evil'], ['mode', '"'], ['lw', 'x'], ['lv', '9)']]) refused(Object.assign({}, T, { [f]: v }), f + ' ' + JSON.stringify(v));
  // the marker line: a bad mood, seed or rolls are refused by print as well
  for (const [f, v] of [['mood', 'calm\n'], ['mood', 'loud'], ['seed', -1], ['seed', 1000000], ['rolls', [0, 0, 0, 0]], ['rolls', [0, 0, 0, 0, 1000]], ['gen', 100]]) refused(Object.assign({}, T, { [f]: v }), f + ' ' + JSON.stringify(v));
  return '(names, rows, chords, numbers and marker fields)';
});

section('edits', () => {
  const T0 = M.generate({ name: 'town', id: 1, mood: 'calm', key: 5, mode: 6, tps: 10, bars: 2, seed: 1 });
  const dots = '................|................';
  const base = M.setRow(M.setRow(M.setRow(M.setRow(T0, 0, dots), 1, dots), 2, dots), 3, dots);
  const rowName = { lead: 'lead', bass: 'bass', arp: 'arp', kick: 'drums', snare: 'drums', hat: 'drums' };
  const at = (row, ch, step) => { const idx = step + Math.floor(step / 16); return dots.slice(0, idx) + ch + dots.slice(idx + 1); };
  // [row, start char, tool, deg, expected char]
  const table = [
    ['lead', '.', 'note', 3, '3'], ['lead', '-', 'note', 12, 'c'], ['lead', '5', 'note', 0, '0'], ['lead', 'x', 'note', 14, 'e'], ['lead', '9', 'note', 10, 'a'],
    ['lead', '.', 'hold', 3, '.'], ['lead', '4', 'hold', 3, '.'], ['lead', 'x', 'hold', 3, '.'],
    ['lead', '.', 'erase', 3, '-'], ['lead', '4', 'erase', 3, '-'], ['lead', '-', 'erase', 3, '-'],
    ['bass', '-', 'note', 0, 'r'], ['bass', 'r', 'note', 0, 't'], ['bass', 't', 'note', 0, 'f'], ['bass', 'f', 'note', 0, 'o'], ['bass', 'o', 'note', 0, '-'],
    ['bass', '.', 'note', 0, 'r'], ['bass', 'x', 'note', 0, 'r'], ['bass', 'r', 'hold', 0, '.'], ['bass', '.', 'hold', 0, '.'], ['bass', 'f', 'erase', 0, '-'], ['bass', '-', 'erase', 0, '-'],
    ['arp', '.', 'note', 0, '2'], ['arp', '2', 'note', 0, '3'], ['arp', '3', 'note', 0, '4'], ['arp', '4', 'note', 0, '-'], ['arp', '-', 'note', 0, '.'],
    ['arp', 'x', 'note', 0, '2'], ['arp', '3', 'hold', 0, '.'], ['arp', '.', 'hold', 0, '.'], ['arp', '3', 'erase', 0, '-'], ['arp', '-', 'erase', 0, '-'],
    ['kick', '.', 'note', 0, '1'], ['kick', '1', 'note', 0, '.'], ['kick', '5', 'note', 0, '4'], ['kick', '2', 'note', 0, '3'], ['kick', 'x', 'note', 0, '1'], ['kick', '0', 'note', 0, '1'],
    ['kick', '.', 'hold', 0, '1'], ['kick', '3', 'hold', 0, '2'], ['kick', '5', 'erase', 0, '4'], ['kick', '2', 'erase', 0, '2'], ['kick', '1', 'erase', 0, '.'], ['kick', '.', 'erase', 0, '.'],
    ['snare', '.', 'note', 0, '2'], ['snare', '2', 'note', 0, '.'], ['snare', '7', 'note', 0, '5'], ['snare', '6', 'erase', 0, '4'], ['snare', '1', 'hold', 0, '3'],
    ['hat', '.', 'note', 0, '4'], ['hat', '4', 'note', 0, '.'], ['hat', '5', 'note', 0, '1'], ['hat', '7', 'erase', 0, '3'], ['hat', '1', 'hold', 0, '5']
  ];
  for (const [row, start, tool, d, want] of table) {
    for (const step of [5, 16, 31]) {
      const lane = rowName[row], t = M.setRow(base, ['lead', 'bass', 'arp', 'drums'].indexOf(lane), at(null, start, step));
      const out = M.editCell(t, { row, step, deg: d }, tool), idx = step + Math.floor(step / 16);
      assert(out[lane] === at(null, want, step), row + ' ' + tool + ' ' + JSON.stringify(start) + ' step ' + step + ': got ' + out[lane] + ' want ' + at(null, want, step));
      assert(out[lane].charAt(16) === '|', row + ': the bar line moved');
      for (const other of ['lead', 'bass', 'arp', 'drums']) if (other !== lane) assert(out[other] === t[other], other + ' changed');
      assert(t[lane].charAt(idx) === start, 'editCell mutated its input');
    }
  }
  // cycles come back to the start
  let t = M.setRow(base, 1, at(null, '-', 7));
  for (let i = 0; i < 5; i++) t = M.editCell(t, { row: 'bass', step: 7 }, 'note');
  assert(t.bass === at(null, '-', 7), 'five bass clicks from - return to -');
  t = M.setRow(base, 2, at(null, '.', 7));
  for (let i = 0; i < 5; i++) t = M.editCell(t, { row: 'arp', step: 7 }, 'note');
  assert(t.arp === at(null, '.', 7), 'five arp clicks from . return to .');
  t = M.setRow(base, 3, at(null, '.', 7));
  const t2 = M.editCell(M.editCell(t, { row: 'kick', step: 7 }, 'note'), { row: 'kick', step: 7 }, 'note');
  assert(t2.drums === t.drums, 'two kick toggles restore the row');
  // steps 15 and 16 are either side of the bar line, which never changes
  t = M.editCell(M.editCell(base, { row: 'lead', step: 15, deg: 4 }, 'note'), { row: 'lead', step: 16, deg: 5 }, 'note');
  assert(t.lead.charAt(15) === '4' && t.lead.charAt(16) === '|' && t.lead.charAt(17) === '5', 'steps 15 and 16 straddle the bar line: ' + t.lead);
  // setChord and setRow
  const c = M.setChord(base, 1, 4);
  assert(c.chords.charAt(1) === '4' && c.chords.charAt(0) === base.chords.charAt(0) && c.chords.length === 2 && c.lead === base.lead && c.bass === base.bass, 'setChord changes one chord only');
  assert(M.setRow(base, 0, 'anything at all').lead === 'anything at all' && M.setRow(base, 4, '3').chords === '3', 'setRow stores the text as given');
  // undo stack
  const U = M.makeUndo(50);
  for (let i = 0; i < 60; i++) U.push(Object.assign({}, base, { id: i + 1 }));
  assert(U.size() === 50, 'size is capped at 50: ' + U.size());
  assert(U.undo().id === 59 && U.undo().id === 58, 'undo walks back one snapshot at a time');
  assert(U.redo().id === 59, 'redo returns the next snapshot');
  U.push(Object.assign({}, base, { id: 500 }));
  assert(U.redo() === null, 'a push after an undo clears the redo side');
  assert(U.undo().id === 59, 'undo after the push returns the previous snapshot');
  const U2 = M.makeUndo(3);
  U2.push(base); assert(U2.undo() === null && U2.redo() === null, 'a single snapshot has nothing to undo');
  return '(' + table.length * 3 + ' cell cases)';
});

section('fit_voices', () => {
  GOLDEN_TUNES.forEach((t, i) => {
    const f = M.fitVoices(t);
    assert(f.ok && f.removed === 0 && M.print(f.tune) === M.print(t), GSETS[i][0] + ' is not already fitted (removed ' + f.removed + ')');
  });
  const mkTune = (o) => Object.assign({ name: 'fit', id: 'fit', gen: 1, mood: 'calm', seed: 1, rolls: [0, 0, 0, 0, 0], tps: 5, key: 0, mode: 0, lw: 1, lv: 7, chords: '0' }, o);
  const row16 = (c) => c.repeat(16);
  // (a) an arpeggio digit at step 5 (step 0 is '.'), a hat and a snare on every step, tps 5
  const a = mkTune({ lead: '0...............', bass: 'r.......f.......', arp: '.....3..........', drums: row16('6'), tps: 5 });
  assert(M.voices(M.simulate(a, 2 * 16 * 5)).max > 5, '(a) must start over budget');
  // (b) tps 2, a lead and a bass onset on every step, a snare on every step except the fill steps 14 and 15
  const b = mkTune({ lead: row16('0'), bass: row16('r'), arp: row16('.'), drums: '2222222222222222'.slice(0, 14) + '..', tps: 2 });
  // (c) tps 2, a lead and a bass onset and all three drum bits on every step
  const c = mkTune({ lead: row16('0'), bass: row16('r'), arp: row16('.'), drums: row16('7'), tps: 2 });
  for (const [label, t] of [['a', a], ['b', b], ['c', c]]) {
    assert(M.voices(M.simulate(t, 2 * 16 * t.tps)).max > 5, '(' + label + ') must start over budget');
    const f = M.fitVoices(t);
    assert(f.ok, '(' + label + ') not fitted: ' + f.msg);
    assert(f.removed > 0, '(' + label + ') nothing removed');
    assert(f.tune.lead === t.lead && f.tune.bass === t.bass, '(' + label + ') lead or bass changed');
    const mx = M.voices(M.simulate(f.tune, 2 * 16 * t.tps)).max;
    assert(mx <= 5, '(' + label + ') still ' + mx + ' voices');
    assert(M.validate(f.tune).length === 0, '(' + label + ') invalid result');
  }
  const stop = M.fitVoices(c, { maxRounds: 1 });
  assert(stop.ok === false && /^Could not fit: \d+ voices at bar \d+ step \d+; remove a note there$/.test(stop.msg), 'maxRounds stop message: ' + JSON.stringify(stop.msg));
  assert(stop.removed === 1, 'maxRounds 1 removes one event: ' + stop.removed);
  // a mood with no drums to give up: lead and bass alone never exceed 4
  const e = mkTune({ lead: row16('0'), bass: row16('r'), arp: row16('-'), drums: row16('.'), tps: 2 });
  assert(M.fitVoices(e).ok, 'lead and bass alone fit');
  return '(16 golden already fitted; 3 hand-made tunes fitted; stop path)';
});

section('reroll_revoice', () => {
  const t = GOLDEN_TUNES[5];       // g06: tense, 8 bars, drums on
  const lanes = ['lead', 'bass', 'arp', 'drums', 'chords'];
  const changed = [0, 0, 0, 0, 0];
  for (let lane = 0; lane < 5; lane++) {
    for (const g of GOLDEN_TUNES) {
      const r = M.reroll(g, lane);
      eq(r.rolls.map((x, i) => x - g.rolls[i]), [0, 0, 0, 0, 0].map((x, i) => i === lane ? 1 : 0), 'only rolls[' + lane + '] is bumped');
      assert(M.validate(r).length === 0, 'reroll ' + lane + ' result is valid');
      assert(M.voices(M.simulate(r, 2 * g.chords.length * 16 * r.tps)).max <= 5, 'reroll ' + lane + ' stays within the voice budget');
      for (let o = 0; o < 5; o++) {
        if (o === lane) continue;
        if (o === 0 && lane === 4) continue;                         // a new chord loop re-snaps the lead
        if (o === 2 || o === 3) {
          // only the voice pass may touch these two lanes: it deletes events (an arp digit becomes '-', a drum bit clears)
          const a = g[lanes[o]], b = r[lanes[o]];
          for (let i = 0; i < a.length; i++) {
            if (a[i] === b[i]) continue;
            const ok = o === 2 ? (b[i] === '-' && /[234]/.test(a[i])) : (/[1-7]/.test(a[i]) && ((b[i] === '.' ? 0 : +b[i]) & ~+a[i]) === 0);
            assert(ok, g.name + ': reroll ' + lane + ' changed lane ' + o + ' at ' + i + ': ' + a[i] + ' -> ' + b[i]);
          }
          continue;
        }
        assert(r[lanes[o]] === g[lanes[o]], g.name + ': reroll ' + lane + ' changed lane ' + o);
      }
      if (r[lanes[lane]] !== g[lanes[lane]]) changed[lane]++;
    }
  }
  assert(changed[0] > 8 && changed[1] > 3 && changed[3] > 0 && changed[4] > 3, 'rerolls rarely change their lane: ' + changed.join(','));
  const w = M.reroll(Object.assign({}, t, { rolls: [999, 0, 0, 0, 0] }), 0);
  assert(w.rolls[0] === 0, 'a counter at 999 wraps to 0');
  // re-roll is defined for 1, 2, 4 and 8 bars only; other lengths (valid under 2.1) are refused
  for (const nb of [3, 5, 6, 7]) {
    const odd = Object.assign({}, t, { chords: t.chords.slice(0, nb) });
    assert(!M.canReroll(odd), nb + ' bars: canReroll must be false');
    let threw = false;
    try { M.reroll(odd, 4); } catch (e) { threw = e && e.name === 'RangeError'; }
    assert(threw, nb + ' bars: reroll must throw a RangeError');
  }
  for (const nb of [1, 2, 4, 8]) assert(M.canReroll(M.generate({ bars: nb })), nb + ' bars: canReroll');
  // determinism of re-roll: the same input gives the same tune
  eq(M.reroll(t, 1), M.reroll(t, 1), 'reroll is deterministic');
  const rv = M.revoice(t, { key: 3, mode: 1, tps: 9, lw: 2, lv: 3 });
  assert(rv.key === 3 && rv.mode === 1 && rv.tps === 9 && rv.lw === 2 && rv.lv === 3, 'revoice sets the numbers');
  for (const k of lanes) assert(rv[k] === t[k], 'revoice must not touch ' + k);
  assert(t.key === 9 && t.mode === 5, 'revoice must not mutate its input');
  // the stream is per lane: a re-roll of the bass leaves the lead stream alone
  const b2 = M.generate(Object.assign(goldenParams(5), { rolls: [0, 7, 0, 0, 0] }));
  assert(b2.lead === t.lead && b2.chords === t.chords, 'rolls[1] only touches the bass stream');
  return '';
});

section('presets', () => {
  assert(M.PRESETS.length === 6, 'six presets');
  const want = [['Hearth', 5, 6, 'calm', 10, 4, false, true], ['Night Walk', 2, 1, 'wistful', 10, 4, true, true], ['Trailhead', 7, 4, 'upbeat', 6, 4, true, true],
    ['Danger', 4, 2, 'tense', 7, 4, true, false], ['Deep Cave', 9, 5, 'wistful', 9, 8, false, true], ['Title Screen', 0, 0, 'upbeat', 7, 8, true, true]];
  // the frozen event hashes of the six presets (2.10): seed 1, rolls 0.0.0.0.0
  const PRESET_EVENTS = ['2fb99783', 'f36837b9', '9dc441b0', '4dd4b3a7', 'e6f4880c', 'ddf862d6'];
  want.forEach((w, i) => {
    const p = M.PRESETS[i];
    assert(p.label.indexOf(w[0]) === 0 && p.key === w[1] && p.mode === w[2] && p.mood === w[3] && p.tps === w[4] && p.bars === w[5] && p.drums === w[6] && p.arp === w[7], 'preset ' + i + ' differs from 2.10');
    assert(p.seed === 1, 'preset ' + i + ' has seed ' + p.seed + ', want 1');
    // presetParams(i) with no extra fields carries the seed; generate then gives the frozen hash
    assert(M.presetParams(i).seed === 1, 'presetParams(' + i + ') has no seed');
    const g = M.generate(M.presetParams(i));
    assert(hex8(fnv1a(eventText(M.simulate(g, 3600)))) === PRESET_EVENTS[i], 'preset ' + i + ' eventsFnv');
    eq(g.rolls, [0, 0, 0, 0, 0], 'preset ' + i + ' rolls');
    assert(M.presetParams(i, { seed: 7 }).seed === 7, 'extra fields are laid over the preset');
    for (const seed of [1, 7, 1234, 999999]) {
      const t = M.generate(M.presetParams(i, { name: 'p', seed }));
      checkFormat(t, 'preset ' + i + ' seed ' + seed);
      rulesCheck(t, 'preset ' + i + ' seed ' + seed);
    }
  });
  eq(M.MODES.map((m) => m.minor), [false, true, true, false, false, true, false, true], 'MODES minor flags');
  eq(M.MODES.map((m) => m.mask), [127, 127, 127, 127, 127, 127, 55, 93], 'MODES masks');
  eq(M.MODES.map((m) => m.word), ['major', 'dorian', 'phrygian', 'lydian', 'mixolydian', 'minor', 'pentatonic', 'minor_pentatonic'], 'MODES words');
  eq(M.WAVES, ['square', 'pulse', 'triangle', 'saw'], 'WAVES');
  eq(M.KEYS.length, 12, 'KEYS');
  eq(M.MOODS.map((m) => [m.name, m.wave, m.vol, m.tps]), [['calm', 1, 7, 10], ['tense', 3, 5, 7], ['upbeat', 0, 6, 6], ['wistful', 1, 6, 10]], 'MOODS');
  return '(6 presets: seed 1, frozen hashes, x 4 seeds)';
});

section('vary_directives', () => {
  const base = [
    'tune vkit tps 4 key D mode dorian lead pulse 7',
    'lead   0...2.4.5...4...|7...5.4.2...0...',
    'bass   r.......f.......|r.......o.......',
    'arp    3...............|2...............',
    'drums  5...4...3...4...|5...4...3...4...',
    'chords 03', ''
  ].join('\n');

  // 1. Backwards compatibility: plain tune has no vary property and prints identically
  const p0 = M.parseText(base);
  assert(!p0.error && p0.tune && p0.tune.vary === undefined, 'plain tune has no vary property');
  eq(M.printText(p0.tune), base, 'plain tune printText unchanged');

  // 2. Valid vary parsing, default seed (FNV-1a of tune name % 10000), and round-trip printText/parseText & print/parse
  const vtxt = base + 'vary lead every 2 for 2 mode motif seed 42\nvary drums every 4 mode fill\n';
  const pv = M.parseText(vtxt);
  assert(!pv.error && pv.tune && Array.isArray(pv.tune.vary) && pv.tune.vary.length === 2, 'parsed 2 vary rules: ' + JSON.stringify(pv.error));
  eq(pv.tune.vary[0], { lane: 0, every: 2, forBars: 2, mode: 1, seed: 42, hasSeed: true }, 'vary lead rule');
  eq(pv.tune.vary[1], { lane: 3, every: 4, forBars: 0, mode: 3, seed: fnv1a('vkit') % 10000, hasSeed: false }, 'vary drums rule with default name FNV seed');
  eq(M.validate(pv.tune), [], 'vary tune validates');
  eq(M.printText(pv.tune), vtxt, 'printText round-trips vary lines');
  eq(M.parseText(M.printText(pv.tune)).tune, pv.tune, 'parseText(printText) deep equal with vary');
  const blk = M.print(pv.tune);
  const pb = M.parse(blk);
  assert(!pb.error, 'parse(print) with vary: ' + JSON.stringify(pb.error));
  eq(pb.tune.vary, pv.tune.vary, 'block parse preserves vary');
  eq(M.revoice(pv.tune, { key: 5 }).vary, pv.tune.vary, 'revoice preserves vary');
  eq(M.editCell(pv.tune, { row: 'lead', step: 1, deg: 4 }, 'note').vary, pv.tune.vary, 'editCell preserves vary');
  eq(M.setChord(pv.tune, 0, 4).vary, pv.tune.vary, 'setChord preserves vary');

  // 3. Syntax error validation matches C++ parse_tune
  const badVary = [
    ['missing lane', 'vary\n', 'line 7: vary lane must be lead, bass, arp or drums'],
    ['chords lane', 'vary chords every 4\n', 'line 7: vary lane must be lead, bass, arp or drums'],
    ['duplicate lane', 'vary lead every 2\nvary lead every 4\n', 'line 8: vary lead is given twice'],
    ['missing every', 'vary lead mode motif\n', "line 7: vary needs 'every <1..64>'"],
    ['dangling keyword', 'vary lead every\n', 'line 7: a vary word needs a value'],
    ['every 0', 'vary lead every 0\n', 'line 7: vary every must be 1..64'],
    ['every 65', 'vary lead every 65\n', 'line 7: vary every must be 1..64'],
    ['for 65', 'vary lead every 4 for 65\n', 'line 7: vary for must be 0..64'],
    ['bad mode', 'vary lead every 4 mode jazz\n', 'line 7: vary mode must be scramble motif ornament fill drift (or 0..4)'],
    ['seed 10000', 'vary lead every 4 seed 10000\n', 'line 7: vary seed must be 0..9999'],
    ['unknown word', 'vary lead every 4 rate 2\n', 'line 7: unknown vary word (use every, for, mode, seed)']
  ];
  for (const [what, extra, want] of badVary) {
    const r = M.parseText(base + extra);
    assert(r.tune === null && r.error === want, 'bad vary ' + what + ': got ' + JSON.stringify(r.error) + ' want ' + JSON.stringify(want));
  }

  // 4. Deterministic variation without Math.random, periodic return to piano roll, and perpetual evolution
  const kitMath = vm.runInContext('Math', ctx), savedRandom = kitMath.random;
  kitMath.random = () => { throw new Error('Math.random called in vary'); };
  try {
    const sliceEvents = (sim, a, b) => eventText(sim.filter((r) => r.t >= a && r.t <= b));
    const plainSim = M.simulate(p0.tune, 640);
    const cycTune = M.parseText(base + 'vary lead every 2 for 2 mode scramble seed 42\n').tune;
    const cycSimA = M.simulate(cycTune, 640);
    const cycSimB = M.simulate(cycTune, 640);
    eq(eventText(cycSimA), eventText(cycSimB), 'vary simulation is deterministic');
    eq(sliceEvents(cycSimA, 1, 128), sliceEvents(plainSim, 1, 128), 'bars 0..1 match piano roll');
    assert(sliceEvents(cycSimA, 129, 256) !== sliceEvents(plainSim, 129, 256), 'bars 2..3 (gen 1) vary');
    eq(sliceEvents(cycSimA, 257, 384), sliceEvents(plainSim, 257, 384), 'bars 4..5 return cleanly to piano roll');
    assert(sliceEvents(cycSimA, 385, 512) !== sliceEvents(plainSim, 385, 512), 'bars 6..7 (gen 2) vary');
    assert(sliceEvents(cycSimA, 385, 512) !== sliceEvents(cycSimA, 129, 256), 'gen 2 differs from gen 1');
    eq(sliceEvents(cycSimA, 513, 640), sliceEvents(plainSim, 513, 640), 'bars 8..9 return to piano roll again');

    // All 5 modes x all 4 lanes produce valid lane characters and return cleanly on bar 2
    const laneSets = [/^[0-9a-e.-]+$/, /^[rtfo.-]+$/, /^[234.-]+$/, /^[0-7.]+$/];
    for (let mi = 0; mi < 5; mi++) {
      for (let li = 0; li < 4; li++) {
        const vt = M.parseText(base + 'vary ' + ['lead', 'bass', 'arp', 'drums'][li] + ' every 1 for 1 mode ' + M.VARY_MODES[mi] + ' seed 123\n').tune;
        const vb = M.varyBar(vt, li, 1, 1);
        assert(vb.length === 16 && laneSets[li].test(vb), 'varyBar valid chars for lane ' + li + ' mode ' + mi + ': ' + vb);
        const sim = M.simulate(vt, 256);
        eq(sliceEvents(sim, 1, 64), sliceEvents(plainSim, 1, 64), 'lane ' + li + ' mode ' + mi + ' bar 0 original');
        assert(sliceEvents(sim, 65, 128) !== sliceEvents(plainSim, 65, 128), 'lane ' + li + ' mode ' + mi + ' bar 1 varied');
        eq(sliceEvents(sim, 129, 192), sliceEvents(plainSim, 129, 192), 'lane ' + li + ' mode ' + mi + ' bar 2 returned');
      }
    }

    // Pentatonic scale mask compliance across all 5 modes
    for (const modeWord of ['pentatonic', 'minor_pentatonic']) {
      const mIdx = modeWord === 'pentatonic' ? 6 : 7;
      const mask = M.MODES[mIdx].mask;
      const pTxt = [
        'tune ptest tps 6 key F mode ' + modeWord + ' lead pulse 7',
        'lead   0...2.4.7...4...|2...0.4.7...9...',
        'chords 03',
        'vary lead every 1 mode scramble seed 77', ''
      ].join('\n');
      for (let mi = 0; mi < 5; mi++) {
        const pt = M.parseText(pTxt.replace('scramble', M.VARY_MODES[mi])).tune;
        for (let g = 1; g <= 4; g++) {
          const row = M.varyBar(pt, 0, 0, g);
          for (let s = 0; s < 16; s++) {
            const c = row.charAt(s);
            if (/[0-9a-e]/.test(c)) {
              const d = c <= '9' ? +c : c.charCodeAt(0) - 87;
              assert(((mask >> (d % 7)) & 1) !== 0, modeWord + ' mode ' + mi + ' gen ' + g + ' degree ' + d + ' outside scale mask');
            }
          }
        }
      }
    }
  } finally { kitMath.random = savedRandom; }
  return '(parsing, round-trip, 11 rejects, 5 modes x 4 lanes, periodic return, pentatonic mask)';
});

section('ui_load', () => {
  const f = path.join(WEB, 'ide_music.js');
  if (!fs.existsSync(f)) { console.log('skip ui_load: web/console/ide_music.js is not in the tree yet (it lands with the Music panel, M4)'); return 'skip'; }
  // a plain context whose `window` holds only EP, and no `document`
  const g = { console, window: { EP: { Music: M } } };
  vm.createContext(g);
  const before = Object.keys(g.window).concat(Object.keys(g.window.EP)).sort();
  vm.runInContext(fs.readFileSync(f, 'utf8'), g, { filename: 'ide_music.js' });
  assert(g.window.EP.MusicUI && typeof g.window.EP.MusicUI.mount === 'function', 'EP.MusicUI.mount is not defined');
  const after = Object.keys(g.window).concat(Object.keys(g.window.EP)).sort();
  eq(after.filter((k) => !before.includes(k)), ['MusicUI'], 'keys added');
  assert(!('document' in g), 'document appeared');
});

// the forbidden APIs and non-ASCII bytes of the page files (the 4.6 greps, as a test), and the v1 player names
section('source_hygiene', () => {
  const RE = /innerHTML|insertAdjacentHTML|outerHTML *=|document\.write|eval\(|new Function|alert\(|confirm\(|prompt\(|window\.open\(/;
  for (const f of ['music_kit.js', 'ide_music.js']) {
    const p = path.join(WEB, f);
    if (!fs.existsSync(p)) { if (f === 'ide_music.js') continue; throw new Error(f + ' is missing'); }
    const b = fs.readFileSync(p);
    for (let i = 0; i < b.length; i++) if (b[i] > 126 || (b[i] < 32 && b[i] !== 10 && b[i] !== 9)) throw new Error(f + ': non-ASCII byte at ' + i);
    const text = b.toString('latin1'), m = RE.exec(text);
    if (m) throw new Error(f + ': forbidden API ' + m[0]);
    if (!/^\/\*[\s\S]*?\*\/\s*\(function \(\) \{\s*'use strict';/.test(text)) throw new Error(f + ': must be a classic IIFE with use strict');
    for (const gone of ['PLAYER', 'mu_wait']) if (text.indexOf(gone) >= 0) throw new Error(f + ': holds the removed name ' + gone);
  }
});

// timing lines (information)
section('timing_generate', () => {
  const ps = GSETS.map((g, i) => goldenParams(i)).concat(RANDOM_PARAMS.slice(0, 40));
  let total = 0, worst = 0;
  for (const p of ps) { const t0 = process.hrtime.bigint(); M.print(M.generate(p)); const ms = Number(process.hrtime.bigint() - t0) / 1e6; total += ms; if (ms > worst) worst = ms; }
  return '(generate+print: avg ' + (total / ps.length).toFixed(2) + ' ms, worst ' + worst.toFixed(2) + ' ms over ' + ps.length + ' tunes; information, gate 20 ms)';
});

// ---- lifecycle_model (2.6): the model of the natives on scripted lifecycles. Each scenario is a list of
// [tick, op, arg]; a tick's natives run first, then the sequencer (as @on_tick and the core do). The stream hash is
// the FNV-1a 32 of `t,wave,f0,f1,ms,vol` lines. The core's own hashes (console_headless_test sec_music 4) are
// copied into LIFE_PINS when the core is in the tree; until then a scenario checks the rules it names, not a hash.
const MODEL = require('./music_model.cjs');
const TXT = (name, o) => {
  o = o || {};
  const h = 'tune ' + name + ' tps ' + (o.tps || 4) + ' key ' + (o.key || 'C') + ' mode major lead square ' + (o.vol || 8) + '\n';
  return h + 'lead   ' + (o.lead || '0...2...4...5...') + '\n' + 'bass   ' + (o.bass || 'r.......f.......') + '\n' +
    'arp    ' + (o.arp || '3...............') + '\n' + 'drums  ' + (o.drums || '1...2...1...2.4.') + '\nchords ' + (o.chords || '0') + '\n';
};
const TA = TXT('aaa'), TB = TXT('bbb', { key: 'G', lead: '4...2...0...----' }), TA2 = TXT('aaa', { lead: '7...7...7...7...' });
function runLife(script, ticks) {
  const model = MODEL.createModel(M);
  const byTick = new Map(), log = [], pos = [], posBefore = [], skip = new Set();
  for (const [t, op, arg] of script) { if (!byTick.has(t)) byTick.set(t, []); byTick.get(t).push([op, arg]); }
  let s = '';
  const recs = [[]];
  for (let t = 0; t <= ticks; t++) {
    for (const [op, arg] of (byTick.get(t) || [])) {
      if (op === 'music') log.push(t + ':music=' + model.music(arg));
      else if (op === 'stop') model.stop();
      else if (op === 'pause') model.pause(arg);
      else if (op === 'volume') model.volume(arg);
      else if (op === 'duck') model.duck(arg);
      else if (op === 'skip') skip.add(t);                // a tick that traps runs no sequencer step
      else throw new Error('op ' + op);
    }
    posBefore[t] = model.pos();                           // what music_pos() returns inside the cart's tick t
    if (t >= 1 && skip.has(t)) recs[t] = [];
    else if (t >= 1) {
      const ev = model.tick(t);
      recs[t] = ev;
      for (const e of ev) s += t + ',' + e.join(',') + '\n';
    }
    pos[t] = model.pos();
  }
  return { hash: hex8(fnv1a(s)), recs, pos, posBefore, log, model };
}
const kinds = (ev) => ev.map((e) => e[0]).join('');      // the waves of a tick: lead 'x', bass 2, arp 1, kick 2, snare 4, hat 4
const LIFE_PINS = {};                                     // name -> stream hash of the scenarios below (none pinned: CORE_PINS carry the core's)
const LIFE = [];
const life = (name, ticks, script, check) => LIFE.push({ name, ticks, script, check });
const upTo = (r, a, b) => { let n = 0; for (let t = a; t <= b; t++) n += r.recs[t].length; return n; };
const arpAt = (r, a, b) => { let n = 0; for (let t = a; t <= b; t++) for (const e of r.recs[t]) if (e[0] === 1) n++; return n; };
const drumsAt = (r, a, b) => { let n = 0; for (let t = a; t <= b; t++) for (const e of r.recs[t]) if ((e[0] === 4) || (e[0] === 2 && e[1] === 140)) n++; return n; };
life('start_t1', 40, [[0, 'music', TA]], (r) => {
  eq(r.pos.slice(0, 13), [-1, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2], 'music_pos after each tick at tps 4');
  assert(r.recs[1].length >= 2, 'step 0 plays on tick 1: ' + JSON.stringify(r.recs[1]));
});
life('same_name_new_rows', 120, [[0, 'music', TA], [50, 'music', TA2]], (r) => {
  const ref = runLife([[0, 'music', TA2]], 120);
  // the step does not restart: music_pos has no drop at tick 50
  assert(r.pos[51] >= r.pos[49], 'the same name keeps its place: ' + r.pos[49] + ' -> ' + r.pos[51]);
  eq(r.recs[64], ref.recs[64], 'from the swap on the new rows play at the same step as a fresh run of them');
});
life('other_name_restarts', 120, [[0, 'music', TA], [50, 'music', TB]], (r) => {
  const fresh = runLife([[0, 'music', TB]], 120);
  eq(r.pos[50], 0, 'another name restarts at step 0');
  eq(r.recs[50], fresh.recs[1], 'the step 0 records of the new tune');
  eq(r.recs[53], fresh.recs[4], 'and its next tick');
});
life('bad_text_changes_nothing', 60, [[0, 'music', TA], [20, 'music', 'tune a\nchords x\n']], (r) => {
  eq(r.log, ['0:music=1', '20:music=0'], 'the rejected text returns 0');
  eq(r.recs, runLife([[0, 'music', TA]], 60).recs, 'the music plays on as it was');
});
life('stop_then_same_name', 100, [[0, 'music', TA], [30, 'stop', 0], [60, 'music', TA]], (r) => {
  eq(upTo(r, 30, 59), 0, 'no records between a stop and the next music()');
  eq(r.pos[40], -1, 'music_pos is -1 while stopped');
  eq(r.recs[60], r.recs[1], 'the same name after a stop starts at step 0');
});
life('pause', 100, [[0, 'music', TA], [30, 'pause', 1], [60, 'pause', 0]], (r) => {
  eq(upTo(r, 30, 59), 0, 'a paused tune makes no records');
  eq(r.pos[30], r.pos[59], 'music_pos is frozen while paused');
  assert(upTo(r, 60, 64) > 0, 'it resumes within one step of the pause(0)');
});
life('pause_kept_by_same_name_cleared_by_other', 140, [[0, 'music', TA], [20, 'pause', 1], [40, 'music', TA2], [60, 'music', TB]], (r) => {
  eq(upTo(r, 20, 59), 0, 'the same name keeps the pause');
  assert(upTo(r, 60, 70) > 0, 'another name clears it and starts at step 0');
});
life('pause_with_nothing_playing', 40, [[0, 'pause', 1], [5, 'music', TA]], (r) => {
  assert(upTo(r, 6, 20) > 0, 'a pause with nothing playing does nothing');
});
life('duck', 140, [[0, 'music', TA], [20, 'duck', 900]], (r) => {
  // 900 ms -> 54 ticks of rest counting the current one: ticks 20..73 have no arpeggio and no drums
  eq(arpAt(r, 20, 73) + drumsAt(r, 20, 73), 0, 'arpeggio and drums rest for 54 ticks');
  assert(upTo(r, 20, 73) > 0, 'lead and bass play on');
  assert(arpAt(r, 74, 140) + drumsAt(r, 74, 140) > 0, 'they come back');
});
life('duck_short', 80, [[0, 'music', TA], [10, 'duck', 16]], (r) => {
  eq(r.recs, runLife([[0, 'music', TA]], 80).recs, 'a duck under 17 ms does nothing');
});
life('duck_while_paused', 80, [[0, 'music', TA], [10, 'pause', 1], [12, 'duck', 900], [14, 'pause', 0]], (r) => {
  const arp = arpAt(r, 14, 30) + drumsAt(r, 14, 30);
  assert(arp > 0, 'a duck called while paused stores nothing: the arpeggio and drums play at once after resume');
});
life('duck_runs_when_pause_starts', 140, [[0, 'music', TA], [20, 'duck', 900], [30, 'pause', 1], [50, 'pause', 0]], (r) => {
  // 54 ticks counted: 20..29 ran (10 ticks); 44 remain after the resume, so the rest ends at tick 50 + 44 = 94
  eq(arpAt(r, 50, 93) + drumsAt(r, 50, 93), 0, 'the frozen duck finishes after the resume');
  assert(arpAt(r, 94, 140) + drumsAt(r, 94, 140) > 0, 'and the arpeggio and drums return after it');
});
life('duck_while_stopped_then_new_tune', 60, [[0, 'music', TA], [10, 'stop', 0], [12, 'duck', 900], [20, 'music', TA]], (r) => {
  const fresh = runLife([[0, 'music', TA]], 60);
  eq(r.recs[20], fresh.recs[1], 'a duck while stopped is not stored: the new tune starts with its arpeggio and drums');
});
life('stop_during_duck_then_same_name', 80, [[0, 'music', TA], [10, 'duck', 900], [20, 'stop', 0], [30, 'music', TA]], (r) => {
  eq(r.recs[30], runLife([[0, 'music', TA]], 80).recs[1], 'a stop clears the duck');
});
life('duck_spans_a_switch', 120, [[0, 'music', TA], [10, 'duck', 900], [20, 'music', TB]], (r) => {
  assert(upTo(r, 20, 40) > 0, 'the new tune plays its lead and bass at once');
  eq(arpAt(r, 20, 63) + drumsAt(r, 20, 63), 0, 'its arpeggio and drums wait for the duck that keeps counting (until tick 63)');
  assert(arpAt(r, 64, 120) + drumsAt(r, 64, 120) > 0, 'and then play');
});
life('volume', 60, [[0, 'volume', 7], [1, 'music', TA]], (r) => {
  const vols = [].concat(...r.recs.map((x) => x || [])).map((e) => e[4]);
  assert(vols.length > 0 && Math.max(...vols) <= 10, 'every volume is scaled by 7/15 (max ' + Math.max(...vols) + ')');
  const full = runLife([[1, 'music', TA]], 60), fv = [].concat(...full.recs.map((x) => x || [])).map((e) => e[4]);
  assert(Math.max(...fv) === 12 && Math.max(...vols) === Math.trunc(12 * 7 / 15), 'full volume peaks at 12 (kick), 7/15 of it at ' + Math.max(...vols));
});
life('volume_zero_and_kept_across_stop', 60, [[0, 'volume', 0], [1, 'music', TA], [30, 'volume', 15]], (r) => {
  eq(upTo(r, 1, 29), 0, 'volume 0 queues nothing');
  assert(upTo(r, 30, 60) > 0, 'volume 15 sounds again');
});
// a lane at volume 15 sounds at music_volume(1) (15 * 1 / 15 = 1) and is silent at music_volume(0): a model that clamps
// the volume to 1..15 instead of 0..15 fails here (the quieter lanes of TA scale to 0 at volume 1 either way)
const TLOUD = TXT('loud', { vol: 15 });
life('volume_zero_against_one_on_a_loud_lane', 80, [[0, 'volume', 0], [1, 'music', TLOUD], [30, 'volume', 1], [60, 'volume', 15]], (r) => {
  eq(upTo(r, 1, 29), 0, 'volume 0 queues nothing, even for a lane at volume 15');
  assert(upTo(r, 30, 59) > 0, 'volume 1 lets the lane at 15 through (' + upTo(r, 30, 59) + ' records)');
  const peak = (a, b) => { let m = 0; for (let t = a; t <= b; t++) for (const e of r.recs[t]) m = Math.max(m, e[4]); return m; };
  assert(peak(30, 59) <= 1, 'volume 1 scales every record to 1 at most (' + peak(30, 59) + ')');
  assert(peak(60, 80) > 8, 'volume 15 plays the lane at full strength (' + peak(60, 80) + ')');
});
life('volume_kept_by_stop', 60, [[0, 'volume', 5], [1, 'music', TA], [10, 'stop', 0], [20, 'music', TA]], (r) => {
  eq(r.recs[20], runLife([[0, 'volume', 5], [1, 'music', TA]], 60).recs[1], 'the volume is kept across a stop');
});
life('several_calls_one_tick', 40, [[0, 'music', TA], [10, 'music', TB], [10, 'music', TA2]], (r) => {
  eq(r.pos[10], 0, 'the last call wins and every call that changes the name restarts: step 0 at tick 10 -> ' + r.pos[10]);
  eq(r.recs[10], runLife([[0, 'music', TA2]], 10).recs[1], 'with the rows of the last call');
});
life('ghost_rule_is_a_stop', 80, [[0, 'volume', 9], [1, 'music', TA], [10, 'duck', 900], [20, 'stop', 0], [30, 'music', TA]], (r) => {
  eq(upTo(r, 20, 29), 0, 'no records after the ghost stop');
  eq(r.recs[30], runLife([[0, 'volume', 9], [1, 'music', TA]], 40).recs[1], 'volume kept, duck cleared');
});
// The core's stream hashes of sec_music 4 (plan_MUSIC_KIT 5.3), on the life_*.ember fixtures (3600 ticks, the tune of the
// first preset): the model must give them. A load or a swap "at 1800" is made before that tick runs (the headless test calls it ahead of ec_tick(1800)).
function fixtureText(file) {
  const m = /music\(r\"\"\"([\s\S]*?)\"\"\"\)/.exec(fs.readFileSync(path.join(REPO, 'console', 'tests', 'music', file), 'utf8'));
  if (!m) throw new Error(file + ': no music() literal');
  return m[1];
}
const CORE_PINS = (() => {
  const H = fixtureText('life_frame.ember'), E = fixtureText('life_frame_edit.ember'), C = fixtureText('life_frame_cave.ember');
  return [
    ['base (music in @entry, and every tick)', [[0, 'music', H]], '2fb99783'],
    ['hot swap of the same source', [[0, 'music', H], [1800, 'music', H]], '2fb99783'],
    ['edited rows, called at the swap', [[0, 'music', H], [1800, 'music', E]], 'c2e01887'],
    ['edited rows, no call: the old rows play on', [[0, 'music', H]], '2fb99783'],
    ['another name restarts', [[0, 'music', H], [1800, 'music', C]], 'a85a3b59'],
    ['cold load or reset at 1800', [[0, 'music', H], [1800, 'stop', 0], [1800, 'music', H]], 'b03b8ba6'],
    ['trap at tick 100, then resume', [[0, 'music', H], [100, 'skip', 0]], 'd756425c'],
    ['music_volume(7)', [[0, 'music', H], [0, 'volume', 7]], '4b531766'],
    ['music_duck(900) at tick 200', [[0, 'music', H], [200, 'duck', 900]], 'ff0ab16f'],
    ['music_stop() at 500', [[0, 'music', H], [500, 'stop', 0]], 'd6f0334d']
  ];
})();
section('lifecycle_model', () => {
  for (const [what, script, want] of CORE_PINS) {
    const r = runLife(script, 3600);
    assert(r.hash === want, 'core pin "' + what + '": model ' + r.hash + ' core ' + want);
  }
  const out = [];
  for (const sc of LIFE) {
    const r = runLife(sc.script, sc.ticks);
    try { sc.check(r); } catch (e) { throw new Error(sc.name + ': ' + e.message); }
    const again = runLife(sc.script, sc.ticks);
    assert(again.hash === r.hash, sc.name + ': not deterministic');
    if (LIFE_PINS[sc.name] !== undefined) assert(LIFE_PINS[sc.name] === r.hash, sc.name + ': stream ' + r.hash + ' want ' + LIFE_PINS[sc.name]);
    out.push(sc.name + ' ' + r.hash);
  }
  const pinned = Object.keys(LIFE_PINS).length;
  if (process.env.MK_PRINT_LIFE === '1') console.log('  life: ' + out.join(' '));
  return '(' + LIFE.length + ' scenarios; ' + CORE_PINS.length + ' stream hashes equal the core\'s' + (pinned ? '; ' + pinned + ' own pins' : '') + ')';
});

// =================================================================================================================
// 5.2 module sections: run once per module argument, against the real core (the wasm EH build and the wasm2js
// fallback). Carts are built in memory and loaded in the module; nothing is written to disk.
// =================================================================================================================
const enc = new TextEncoder();
const ERROR_KINDS = new Set(['lex', 'parse', 'sema', 'load', 'lower', 'internal']);
function parseDiag(text) {
  return text.split('\n').filter(Boolean).map((row) => { const a = row.split('\t'); return { kind: a[0], line: +a[1] || 0, col: +a[2] || 0, msg: a.slice(3).join(' ') }; });
}
const errorsOf = (d) => d.filter((r) => ERROR_KINDS.has(r.kind));
// a cart source as bytes: strings are UTF-8, a Uint8Array is taken as it is (the ragged texts hold bytes that are not UTF-8)
const bytesJoin = (...parts) => Buffer.concat(parts.map((p) => (typeof p === 'string' ? Buffer.from(p, 'utf8') : Buffer.from(p))));
const rawLit = (text) => bytesJoin('r"""', text, '"""');
function makeRunner(M2) {
  return {
    load(src, flags) {
      const bytes = typeof src === 'string' ? enc.encode(src) : src, p = M2._ec_src_buffer(bytes.length);
      if (!p) return { rc: -1, diag: parseDiag('load\t0\t0\tsource too large\n') };
      M2.HEAPU8.set(bytes, p);
      const rc = M2._ec_load(bytes.length, flags);
      return { rc, diag: parseDiag(M2.UTF8ToString(M2._ec_diag_ptr(), M2._ec_diag_len())) };
    },
    fresh() { const p = M2._ec_saves() >> 2, n = M2._ec_save_count(); for (let i = 0; i < n; i++) M2.HEAP32[p + i] = 0; M2._ec_saves_dirty(); M2._ec_set_limits(2000000, 10000000, 256); M2._ec_set_seed(0xC0FFEE); M2._ec_log_clear(); },
    save0() { return M2.HEAP32[M2._ec_saves() >> 2]; },
    // the records of the last window: [cart records, music records], each as 'wave,f0,f1,ms,vol' strings
    audio() {
      const p = M2._ec_audio_ptr() >> 2, n = M2._ec_audio_count(), m = M2._ec_audio_music(), a = [];
      for (let i = 0; i < n; i++) a.push(Array.from(M2.HEAP32.slice(p + i * 5, p + i * 5 + 5)).join(','));
      return { cart: a.slice(0, m), music: a.slice(m), count: n, split: m };
    },
    filters() { const p = M2._ec_audio_filters() >> 2; return Array.from(M2.HEAP32.slice(p, p + 24)); },
    // the log since the last call, as lines, and then cleared
    takeLog() { const n = M2._ec_log_len(); if (n <= 0) return []; const t = M2.UTF8ToString(M2._ec_log_ptr(), n); M2._ec_log_clear(); return t.split('\n').filter((l) => l.length); },
    diagNow() { return parseDiag(M2.UTF8ToString(M2._ec_diag_ptr(), M2._ec_diag_len())); },
    cartName(i) { return M2.UTF8ToString(M2._ec_cart_name_ptr(i), M2._ec_cart_name_len(i)); },
    cartSrc(i) { const CT = require('./cart_text.cjs'); return CT.indented(CT.cartSource(M2, i)); }
  };
}
const tick = (M2, R, mask) => {
  const rc = M2._ec_tick(mask || 0);
  if (rc !== 0) throw new Error('tick returned ' + rc + ' ' + JSON.stringify(R.diagNow().filter((x) => x.kind === 'trap')));
};
const entryCart = (body, tickBody) => '@entry\nfn boot() -> i64 {\n' + body + '    return 1;\n}\n\n@on_tick\nfn tick() {\n' + (tickBody || '') + '}\n';
const callMusic = (text) => '    music(' + rawLit(text).toString('utf8') + ');\n';
// the 22 pinned tunes: texts as the core's fixtures hold them, with the event FNV pinned in pinned.txt
const PINNED = (() => {
  const rows = fs.readFileSync(path.join(REPO, 'console', 'tests', 'music', 'pinned.txt'), 'utf8').split('\n').filter((l) => l && l[0] !== '#');
  return rows.map((l) => { const [name, fnvv] = l.split(' '); return { name, fnv: fnvv, text: fs.readFileSync(path.join(REPO, 'console', 'tests', 'music', name + '.tune'), 'latin1') }; });
})();
// 8 edge tunes, as text (they are not all producible by the generator): tps 2 and 30, silent and absent lanes, the
// arpeggio at tps 5 (rate 4), rests, holds across a bar line (edge 6: 8 steps from the end of bar 1 into bar 2;
// edge 7: exactly 16 steps, from the middle of bar 1 to the middle of bar 2; edge 5 tries 17 at tps 7, where the cut shows (1846 ms, not 1963): the note is cut at the 16-step cap and the next onset lands on step 17; every hold is a '.'), CRLF and tab indentation
const EDGE_TEXTS = (() => {
  const B = (c) => c.repeat(16);
  const full = (l, b, a, d, ch, head) => 'tune edge ' + head + '\nlead   ' + l + '\nbass   ' + b + '\narp    ' + a + '\ndrums  ' + d + '\nchords ' + ch + '\n';
  return [
    full('0.2.4.5.7.9.b.d.|1.3.5.7.9.b.d.0.', 'r.t.f.o.r.t.f.o.|r.t.f.o.r.t.f.o.', '3...............|2...............', '1.2.4.1.2.4.1.2.|1.2.4.1.2.4.1.3.', '03', 'tps 2 key A mode minor lead saw 15'),
    full('0...............|4...............', 'r...............|f...............', '4...............|3...............', '5...............|6...............', '45', 'tps 30 key D# mode lydian lead triangle 1'),
    'tune edge tps 7 key G mode mixolydian lead pulse 9\nlead   0.2.4.5.7.9.b.d.\nchords 0\n',
    'tune edge tps 5 key E mode phrygian lead square 6\nbass   r.......f.......|r.......o.......\narp    4...............|2...............\ndrums  1.2.4.1.2.4.1.2.|1.2.4.1.2.4.1.2.\nchords 61\n',
    full('0...............|.4..............', 'r...............|.f..............', '3---------------|-...............', '................|................', '03', 'tps 7 key B mode dorian lead pulse 8').replace(/\n/g, '\r\n'),
    full('............0...|....------------', '............r...|....------------', '............3...|....------------', '1...2...1...2.4.|1...2...1...2.4.', '03', 'tps 6 key C mode major lead pulse 10'),
    full('........0.......|........--------', '........r.......|........--------', '........3.......|........--------', '1...2...1...2.4.|1...2...1...2.4.', '03', 'tps 8 key C mode major lead saw 12'),
    full('0...2...4...5...', 'r...............', '3...............', '1...2...1...2.4.', '0', 'tps 9 key F# mode pentatonic lead saw 12').replace(/\n/g, '\n').replace(/lead   /, '\tlead\t').replace(/bass   /, '  bass\t').replace(/arp    /, '\tarp ').replace(/drums  /, '    drums\t')
  ];
})();
const hexT = (t, ev) => ev.map((e) => t + ',' + e.join(',')).join('\n');

async function moduleSections(modPath) {
  const label = path.basename(modPath);
  const fallback = /_js\.js$/.test(modPath);
  const M2 = await require(modPath)();
  const R = makeRunner(M2);
  const tag = (n) => n + ' [' + label + ']';
  assert(typeof M2._ec_audio_music === 'function', label + ' has no _ec_audio_music export (the module predates M1)');

  // ---- module_equal -------------------------------------------------------------------------------------------
  await asection(tag('module_equal'), async () => {
    const sets = [];
    PINNED.forEach((p) => sets.push({ name: p.name, text: p.text, ticks: 3600, pin: p.fnv }));
    const rnd = RANDOM_TUNES.map((t, i) => ({ name: 'random_' + i, text: M.printText(t), ticks: 1200 }));
    (fallback ? rnd.filter((x, i) => i % 5 === 0) : rnd).forEach((x) => sets.push(x));
    EDGE_TEXTS.forEach((t, i) => { sets.push({ name: 'edge_' + (i + 1), text: t, ticks: 1200 }); });
    SLIDE_TEXTS.forEach((t, i) => { sets.push({ name: 'slide_' + (i + 1), text: t, ticks: 1200 }); });
    (fallback ? SLIDE_RANDOM.filter((x, i) => i % 4 === 0) : SLIDE_RANDOM).forEach((t, i) => { sets.push({ name: 'slide_random_' + (i + 1), text: t, ticks: 900 }); });
    // the pinned texts are exactly what the kit prints (the generator, the printer and the core agree on bytes)
    GSETS.forEach((g, i) => assert(PINNED.find((p) => p.name === g[0]).text === M.printText(GOLDEN_TUNES[i]), g[0] + ': the fixture text is not printText of the golden tune'));
    let nEvents = 0;
    for (const set of sets) {
      const parsed = M.parseText(set.text);
      assert(!parsed.error, set.name + ': the twin rejects its own text: ' + parsed.error);
      for (const mode of ['entry', 'every tick']) {
        R.fresh();
        const lr = mode === 'entry' ? R.load(entryCart(callMusic(set.text)), 1) : R.load(entryCart('', callMusic(set.text)), 1);
        assert(lr.rc === 0 && lr.diag.length === 0, set.name + ': load rc ' + lr.rc + ' ' + JSON.stringify(lr.diag.slice(0, 2)));
        assert(R.takeLog().length === 0, set.name + ': the core logged a line for an accepted text');
        assert(R.audio().music.length === 0 && R.audio().cart.length === 0, set.name + ': the load window holds records');
        const model = MODEL.createModel(M);
        if (mode === 'entry') assert(model.music(set.text) === 1, set.name + ': the model rejects the text');
        let s = '';
        const ticks = set.ticks;
        for (let t = 1; t <= ticks; t++) {
          if (mode !== 'entry') model.music(set.text);
          tick(M2, R);
          const a = R.audio(), got = a.music.join('|'), want = model.tick(t).map((e) => e.join(',')).join('|');
          if (got !== want) throw new Error(set.name + ' (' + mode + '): tick ' + t + ' core ' + JSON.stringify(a.music) + ' model ' + JSON.stringify(want.split('|')));
          assert(a.cart.length === a.split && a.split === 0 && a.music.length <= 6, set.name + ': the music window (' + a.music.length + ' records, cart ' + a.split + ')');
          if (a.music.length) { s += a.music.map((e) => t + ',' + e).join('\n') + '\n'; nEvents += a.music.length; }
        }
        if (set.pin) assert(hex8(fnv1a(s)) === set.pin, set.name + ' (' + mode + '): the stream ' + hex8(fnv1a(s)) + ' is not the pinned ' + set.pin);
      }
    }
    // the cart's own records: ec_audio_music() is their count, the music follows them
    R.fresh();
    assert(R.load(entryCart(callMusic(PINNED[0].text), '    if (frame() % 3 == 0) { tone(440, 440, 30); tone(220, 220, 30); }\n'), 1).rc === 0, 'tone cart load');
    const model = MODEL.createModel(M);
    model.music(PINNED[0].text);
    for (let t = 1; t <= 300; t++) {
      tick(M2, R);
      const a = R.audio(), nTone = t % 3 === 0 ? 2 : 0;
      assert(a.cart.length === nTone && a.split === nTone, 'tick ' + t + ': ec_audio_music() is ' + a.split + ', the cart made ' + nTone);
      eq(a.music.join('|'), model.tick(t).map((e) => e.join(',')).join('|'), 'tick ' + t + ' music with the cart\'s tones');
    }
    return '(' + sets.length + ' tunes x 2 call styles' + (fallback ? ', every fifth random tune' : '') + ', ' + nEvents + ' records equal the model; the 22 equal their pinned FNV)';
  });

  // ---- plan_MUSIC_SLIDE T4: slurs through every native (tempo, lane, pause, stop, sections, vary, queue, cue), core against model ----
  await asection(tag('slides_dynamic'), async () => {
    const mainText =
      'tune sd tps 4 key C mode major lead square 8 glide 70\n' +
      'lead   0..~4.~7...4.~2.|0.~3.5~7...~9.4.\n' + 'bass   r.......f.......|r.......o.......\n' +
      'arp    4...............|2...............\ndrums  1...2...1...4...|1...2...1...4...\nchords 01\n' +
      'section hi tps 5 key E mode phrygian lead saw 10 glide 20\nlead   7.~b.5~9..9.~c..|7...~9.~3.~c....\nchords 10\n' +
      'order  main:2 hi:2\n';
    const nextText = 'tune sq tps 5 key G mode dorian lead triangle 9\nlead   0.~4.7.~9.7.4.2~\nbass   r...f...r...o...\ndrums  1.4.2.4.1.4.2.6.\nchords 0\n';
    const cueText = 'tune sc tps 4 key C mode major lead pulse 12\nlead   7.~9.c.e~c.~7...\nchords 0\n';
    const ops = [
      [10, 'music_lane(0, 0);', (m) => m.lane(0, 0)], [14, 'music_lane(0, 15);', (m) => m.lane(0, 15)],
      [40, 'music_transpose(2, 1);', (m) => m.transpose(2, 1)], [60, 'music_pause(1);', (m) => m.pause(1)], [75, 'music_pause(0);', (m) => m.pause(0)],
      [100, 'music_tempo(7);', (m) => m.tempo(7)], [140, 'music_tempo(0); music_transpose(0, -1);', (m) => { m.tempo(0); m.transpose(0, -1); }],
      [170, 'music_vary(0, 1, 1, 344);', (m) => m.vary(0, 1, 1, 344)], [230, 'music_section("hi", 0);', (m) => m.section('hi', 0)],
      [280, 'music_cue(' + rawLit(cueText) + ', 1);', (m) => m.cue(cueText, 1)], [380, 'music_queue(' + rawLit(nextText) + ');', (m) => m.queue(nextText)],
      [520, 'music_stop();', (m) => m.stop()], [540, callMusic(mainText).trim(), (m) => m.music(mainText)], [600, 'music_section("main", 1);', (m) => m.section('main', 1)]
    ];
    let body = '';
    for (const [t, src] of ops) body += '    if (frame() == ' + t + ') { ' + src + ' }\n';
    R.fresh();
    const lr = R.load(entryCart('    ' + callMusic(mainText), body), 1);
    assert(lr.rc === 0 && lr.diag.length === 0, 'the cart loads: ' + JSON.stringify(lr.diag));
    assert(R.takeLog().length === 0, 'the core logged a line for the slide texts');
    const mod = MODEL.createModel(M);
    assert(mod.music(mainText) === 1, 'the model accepts the tune');
    let slides = 0, holds = 0;
    for (let t = 1; t <= 760; t++) {
      for (const [at, , f] of ops) if (at === t) f(mod);
      tick(M2, R);
      const a = R.audio().music.join('|'), want = mod.tick(t).map((e) => e.join(',')).join('|');
      assert(a === want, 'tick ' + t + ': core ' + a + ' != model ' + want);
      for (const e of R.audio().music) { const w0 = +String(e).split(',')[0]; if (w0 & 16) slides++; if (w0 & 8) holds++; }
    }
    assert(slides > 20 && holds > 20, 'the run plays slides (' + slides + ') and holds (' + holds + ')');
    return '(760 ticks equal through lane, transpose, pause, tempo, vary, section, cue, queue, stop; ' + slides + ' SLIDE and ' + holds + ' HOLD records)';
  });

  // ---- plan_FILTER_LAB 6.1: filter lines, the bass wave, lane bits, music_filter: core against the twin and its model ----
  await asection(tag('filters_dynamic'), async () => {
    assert(typeof M2._ec_audio_filters === 'function', 'the module has no _ec_audio_filters export');
    const rows = 'lead   0.2.4.2.0.2.4.7.\nbass   r.r.t.r.r.f.r.o.\narp    2...............\ndrums  5.5.5.5.5.5.5.5.\nchords 0\n';
    const mainText =
      'tune fm tps 5 key A mode minor lead saw 7 bass saw 9\nfallback square 6\n' +
      'filter lead howl cut 1800 res 6 env 8 dec 220 key 6\nfilter bass squelch cut 300 res 11 env 10 dec 160 drive 4\n' + rows +
      'section b tps 5 bass triangle 10\nfallback pulse 4\nfilter lead off\nfilter bass cascade cut 200 res 3\nfilter arp prism_bp cut 2500 res 5 key 15\n' + rows +
      'order  main:1 b:1\n';
    const plain = 'tune fp tps 5 key A mode minor lead saw 7\n' + rows;
    const cueText = 'tune fc tps 5 key C mode major lead pulse 12\nfilter lead cascade12 cut 900 res 2\nlead   7.~9.c.e~c.~7...\nchords 0\n';
    const ops = [
      [30, 'music_filter(1, 600, 12);', (m) => m.filter(1, 600, 12)], [60, 'music_filter(1, 0, 0);', (m) => m.filter(1, 0, 0)],
      [90, 'music_filter(1, -1, 0);', (m) => m.filter(1, -1, 0)], [110, 'music_filter(-1, 3000, 4);', (m) => m.filter(-1, 3000, 4)],
      [150, 'music_filter(-1, -1, 0);', (m) => m.filter(-1, -1, 0)], [170, 'music_filter(1, 450, 7);', (m) => m.filter(1, 450, 7)],   // held across the section change at 240
      [200, 'music_cue(' + rawLit(cueText) + ', 1);', (m) => m.cue(cueText, 1)],
      [330, 'music_stop();', (m) => m.stop()], [340, callMusic(plain).trim(), (m) => m.music(plain)],
      [360, 'music_filter(0, 1200, 9);', (m) => m.filter(0, 1200, 9)], [420, 'music_filter(0, 0, 0);', (m) => m.filter(0, 0, 0)]
    ];
    let body = '';
    for (const [t, src] of ops) body += '    if (frame() == ' + t + ') { ' + src + ' }\n';
    R.fresh();
    const lr = R.load(entryCart('    ' + callMusic(mainText), body), 1);
    assert(lr.rc === 0 && lr.diag.length === 0, 'the cart loads: ' + JSON.stringify(lr.diag));
    assert(R.takeLog().length === 0, 'the core logged a line for the filter texts');
    const mod = MODEL.createModel(M);
    assert(mod.music(mainText) === 1, 'the model accepts the tune');
    let laned = 0, rowsSeen = 0, drybits = 0;
    for (let t = 1; t <= 480; t++) {
      for (const [at, , f] of ops) if (at === t) f(mod);
      tick(M2, R);
      const a = R.audio().music.join('|'), want = mod.tick(t).map((e) => e.join(',')).join('|');
      assert(a === want, 'tick ' + t + ': core ' + a + ' != model ' + want);
      const cf = R.filters().join(','), mf = mod.filters().join(',');
      assert(cf === mf, 'tick ' + t + ': core filters ' + cf + ' != model ' + mf);
      for (const e of R.audio().music) if ((+String(e).split(',')[0]) >> 22) laned++;
      for (const e of R.audio().music) if ((+String(e).split(',')[0]) >> 24) drybits++;
      if (R.filters().some((x) => x !== 0)) rowsSeen++;
    }
    assert(drybits > 20, 'the run carries fallback bits (' + drybits + ')');
    assert(laned > 40 && rowsSeen > 100, 'the run carries lane bits (' + laned + ') and filter rows (' + rowsSeen + ')');
    // the texts: the core and the twin accept and print the same, and reject the same
    const bad = ['filter drums howl', 'filter lead gizmo', 'filter lead howl res 16', 'filter lead howl cut 19', 'filter lead howl cut 20001', 'filter lead howl dec 0',
      'filter lead howl wobble 3', 'filter lead howl cut', 'filter lead howl\nfilter lead prism', 'filter', 'filter lead', 'filter bass off cut 5000 x 1', 'tune bad bass',
      'filter lead howl drive 16', 'filter lead howl key 16', 'filter lead howl env 16', 'filter lead howl cut 100000', 'fallback saw 16', 'fallback gizmo', 'fallback', 'fallback saw 6 3', 'fallback saw 6\nfallback saw 7'];
    for (const b of bad) {
      const text = b === 'tune bad bass' ? 'tune a bass\n' + rows : 'tune a tps 5 lead saw 7\n' + b + '\n' + rows;
      const want = M.parseText(text);
      R.fresh();
      R.load(bytesJoin('@entry\nfn boot() -> i64 {\n    save(0, music(', rawLit(text), '));\n    return 1;\n}\n\n@on_tick\nfn tick() { }\n'), 1);
      const lines = R.takeLog().filter((l) => l.startsWith('music: '));
      assert(want.error !== null && lines.length === 1 && lines[0] === 'music: ' + want.error && R.save0() === 0, JSON.stringify(b) + ': the twin says ' + JSON.stringify(want.error) + ', the core logged ' + JSON.stringify(lines));
    }
    // print then parse is the identity, and the printed text is accepted by the core
    const pr = M.parseText(mainText);
    assert(pr.error === null, 'the twin parses the tune');
    const printed = M.printText(pr.tune), again = M.parseText(printed);
    assert(again.error === null && JSON.stringify(again.tune) === JSON.stringify(pr.tune), 'print then parse gives the same tune');
    assert(printed.indexOf('fallback square 6') >= 0 && printed.indexOf('fallback pulse 4') >= 0 && printed.indexOf('filter lead off') >= 0 && printed.indexOf('filter bass squelch cut 300 res 11 env 10 dec 160 drive 4') >= 0, 'the printed text carries the bass word and the filter lines');
    return '(480 ticks of ' + laned + ' lane-bit records and ' + rowsSeen + ' filter rows equal the model through music_filter, sections, a cue, stop and a plain tune; ' + bad.length + ' rejects equal the core)';
  });

  // ---- parse_text on the module -------------------------------------------------------------------------------
  await asection(tag('parse_text'), async () => {
    let n = 0, rejected = 0;
    const cases = RAGGED.map((r) => ['ragged ' + r[0], r[1]]).concat(TEMPLATES.map((t, i) => ['template ' + t[0] + ' text ' + i, t[2]])).concat(['\ud800', '\udc00'].map((x, i) => ['lone surrogate ' + i, 'tune a\nlead 4.' + x + '...........\nchords 0\n']));
    for (const [name, text] of cases) {
      const want = M.parseText(text);
      R.fresh();
      const lr = R.load(bytesJoin('@entry\nfn boot() -> i64 {\n    save(0, music(', rawLit(text), '));\n    return 1;\n}\n\n@on_tick\nfn tick() { }\n'), 1);
      assert(lr.rc === 0, name + ': the cart does not load (rc ' + lr.rc + ' ' + JSON.stringify(lr.diag.slice(0, 2)) + ')');
      const lines = R.takeLog().filter((l) => l.startsWith('music: '));
      if (want.error === null) {
        assert(lines.length === 0 && R.save0() === 1, name + ': the twin accepts; the core returned ' + R.save0() + ' and logged ' + JSON.stringify(lines));
      } else {
        rejected++;
        assert(lines.length === 1 && lines[0] === 'music: ' + want.error && R.save0() === 0, name + ': the twin says ' + JSON.stringify(want.error) + '; the core returned ' + R.save0() + ' and logged ' + JSON.stringify(lines));
        for (let t = 1; t <= 20; t++) { tick(M2, R); assert(R.audio().music.length === 0, name + ': a rejected text made a record'); }
      }
      n++;
    }
    // a log line never holds a byte outside 0x20..0x7e, whatever the text held
    R.fresh();
    R.load(bytesJoin('@entry\nfn boot() -> i64 {\n    music(', rawLit(bytesJoin('tune a\nlead   0.', [0xe2, 0x82, 0xac], '...........\nchords 0\n')), ');\n    return 1;\n}\n'), 1);
    const l = R.takeLog();
    assert(l.length === 1 && l[0] === 'music: lead, bar 1 step 3: byte 0xe2 is not a degree (use 0-9, a-e, ., ~ or -)', 'the high byte is echoed as byte 0xe2: ' + JSON.stringify(l));
    return '(' + n + ' texts, ' + rejected + ' rejected: every error line equals the core\'s)';
  });

  // ---- the lifecycle (ghost rule excepted: it needs a swap, see hot_swap) -----------------------------------
  await asection(tag('lifecycle'), async () => {
    let n = 0;
    for (const sc of LIFE) {
      // the same script as a cart: tick 0 ops in @entry, the rest at their frame, music_pos() traced every tick
      const op = (o, a) => (o === 'music' ? callMusic(a).trim() : o === 'stop' ? 'music_stop();' : o === 'pause' ? 'music_pause(' + a + ');' : o === 'volume' ? 'music_volume(' + a + ');' : 'music_duck(' + a + ');');
      const at = new Map();
      for (const [t, o, a] of sc.script) { if (!at.has(t)) at.set(t, []); at.get(t).push(op(o, a)); }
      let body = '';
      for (const [t, ops] of at) if (t >= 1) body += '    if (frame() == ' + t + ') { ' + ops.join(' ') + ' }\n';
      body += '    tracen(music_pos());\n';
      R.fresh();
      const lr = R.load(entryCart((at.get(0) || []).map((x) => '    ' + x + '\n').join(''), body), 1);
      assert(lr.rc === 0 && lr.diag.length === 0, sc.name + ': load rc ' + lr.rc + ' ' + JSON.stringify(lr.diag.slice(0, 2)));
      R.takeLog();
      const r = runLife(sc.script, sc.ticks);
      let s = '';
      for (let t = 1; t <= sc.ticks; t++) {
        tick(M2, R);
        const a = R.audio(), want = r.recs[t].map((e) => e.join(',')).join('|');
        if (a.music.join('|') !== want) throw new Error(sc.name + ': tick ' + t + ' core ' + JSON.stringify(a.music) + ' model ' + JSON.stringify(want.split('|')));
        const lines = R.takeLog().filter((l) => !l.startsWith('music: '));
        if (lines.join(',') !== String(r.posBefore[t])) throw new Error(sc.name + ': tick ' + t + ' music_pos() is ' + lines.join(',') + ', the model says ' + r.posBefore[t]);
        if (a.music.length) s += a.music.map((e) => t + ',' + e).join('\n') + '\n';
      }
      assert(hex8(fnv1a(s)) === r.hash, sc.name + ': stream hash ' + hex8(fnv1a(s)) + ' model ' + r.hash);
      n++;
    }
    // the bad-text ring (4 entries): lines logged for bad texts called every tick over 60 ticks
    const bad = (k) => 'tune a tps ' + (90 + k) + '\nchords 0\n';
    const ringLines = (cycle, swapAt, swapFlags, ticks) => {
      let every = '';
      for (let k = 0; k < cycle; k++) every += '    if (frame() % ' + cycle + ' == ' + k + ') { ' + callMusic(bad(k)).trim() + ' }\n';
      const src = entryCart('', every);
      R.fresh(); assert(R.load(src, 1).rc === 0, 'ring cart load');
      let count = R.takeLog().filter((l) => l.startsWith('music: ')).length;
      for (let t = 1; t <= ticks; t++) {
        if (t === swapAt) { assert(R.load(src, swapFlags).rc >= 0, 'ring swap'); count += R.takeLog().filter((l) => l.startsWith('music: ')).length; }
        tick(M2, R);
        count += R.takeLog().filter((l) => l.startsWith('music: ')).length;
      }
      return count;
    };
    eq(ringLines(1, 0, 0, 60), 1, 'one bad text called every tick logs once');
    eq(ringLines(2, 0, 0, 60), 2, 'two alternating bad texts log twice');
    eq(ringLines(4, 0, 0, 60), 4, 'four cycling bad texts fit the ring of 4 and log once each');
    eq(ringLines(5, 0, 0, 60), 60, 'five cycling bad texts overflow the ring and log on every call');
    eq(ringLines(1, 30, 0, 60), 2, 'a hot swap of the same source empties the ring: it logs again once');
    eq(ringLines(1, 30, 1, 60), 2, 'a cold load empties the ring: it logs again once');
    return '(' + n + ' lifecycle scenarios: records, music_pos() and stream hash equal the model; the ring of 4: 6 cases)';
  });

  // ---- budget: exact rows fail; the time rows only print -------------------------------------------------------
  await asection(tag('budget'), async () => {
    // exact: units per tick of a music-only cart equal its muted copy's (the sequencer charges nothing; music() charges len >> 3 either way)
    let maxEv = 0;
    for (let i = 0; i < 6; i++) {
      const text = PINNED[i].text, muted = 'tunx' + text.slice(4);
      for (const style of ['entry', 'tick']) {
        const mk = (x) => (style === 'entry' ? entryCart(callMusic(x)) : entryCart('', callMusic(x)));
        const run = (src) => {
          R.fresh(); assert(R.load(src, 1).rc === 0, 'budget cart load');
          const u = [], e13 = M2._ec_stat(13);
          for (let t = 1; t <= 600; t++) { tick(M2, R); u.push(M2._ec_stat(1)); const a = R.audio(); if (a.music.length > maxEv) maxEv = a.music.length; assert(a.split <= 32 && a.count <= 40, 'queue limits'); }
          return { u, e13 };
        };
        R.takeLog();
        const a = run(mk(text)), b = run(mk(muted));
        eq(a.u, b.u, PINNED[i].name + ' (' + style + '): units per tick against the muted copy');
        assert(a.e13 === b.e13, PINNED[i].name + ': @entry units ' + a.e13 + ' against ' + b.e13);
      }
    }
    assert(maxEv <= 6, maxEv + ' music records in one tick');
    // exact: a cart that fills its 32 records, with music: the music's records follow, 40 at most
    R.fresh();
    assert(R.load(fs.readFileSync(path.join(REPO, 'console', 'tests', 'music', 'life_full.ember'), 'utf8'), 1).rc === 0, 'life_full load');
    let maxAll = 0;
    for (let t = 1; t <= 300; t++) { tick(M2, R); const a = R.audio(); assert(a.split === 32 && a.count <= 40 && a.music.length <= 6, 'full cart: cart ' + a.split + ' total ' + a.count); maxAll = Math.max(maxAll, a.count); }
    // time rows (print only): cases a and b of 2.5 on the six presets (the first six of pinned.txt), warm minimum of 3
    const key = (fallback ? 'wasm2js' : 'wasm') + '/node' + process.versions.node.split('.')[0];
    const LIM = { 'wasm/node26': [0.001, 0.006], 'wasm/node20': [0.001, 0.008], 'wasm2js/node26': [0.002, 0.012], 'wasm2js/node20': [0.003, 0.053] }[key];
    const timeCase = (mk) => {
      let sum = 0;
      for (let i = 0; i < 6; i++) {
        let best = Infinity;
        for (let r = 0; r < 3; r++) {
          R.fresh(); assert(R.load(mk(PINNED[i].text), 1).rc === 0, 'timing load');
          const a = process.hrtime.bigint();
          for (let t = 0; t < 1200; t++) M2._ec_tick(0);
          best = Math.min(best, Number(process.hrtime.bigint() - a) / 1e6 / 1200);
        }
        sum += best;
      }
      return sum / 6;
    };
    // absolute ms per tick (the mean over the six presets, as music_bench.cjs measures and checks cases a and b), not
    // minus the bare cart's cost; the bare cart is printed beside them so the two can be read together
    const floor = timeCase(() => entryCart(''));
    console.log('  budget: bare cart ' + label + ' ' + floor.toFixed(4) + ' ms per tick (the floor, for reading cases a and b)  [load ' + require('os').loadavg()[0].toFixed(1) + ']');
    const rows = [['a', timeCase((x) => entryCart(callMusic(x))), 0], ['b', timeCase((x) => entryCart('', callMusic(x))), 1]];
    for (const [c, ms, k] of rows) {
      const lim = LIM ? LIM[k] : null, msg = 'budget: case ' + c + ' ' + label + ' ' + ms.toFixed(4) + ' ms per tick (limit ' + (lim === null ? 'none for this node' : lim) + ')';
      console.log('  ' + msg + '  [load ' + require('os').loadavg()[0].toFixed(1) + ']');
      if (lim !== null && ms > lim) console.log('  WARNING: ' + msg + ' is over the limit pinned by M1 (information only; music_bench.cjs decides on a quiet machine)');
    }
    return '(units per tick equal the muted copy on 6 presets x 2 call styles; <= 6 music records a tick; the music window starts at the cart\'s count; <= 40 in all, max seen ' + maxAll + ')';
  });

  // ---- hot_swap and the ghost rule -----------------------------------------------------------------------------
  await asection(tag('hot_swap'), async () => {
    const t8 = GOLDEN_TUNES[9];                          // g10: 8 bars, tps 6
    const cut = (t, bars) => { const o = clone2(t); for (const k of ['lead', 'bass', 'arp', 'drums']) o[k] = t[k].slice(0, bars * 17 - 1); o.chords = t.chords.slice(0, bars); return o; };
    const txt8 = M.printText(t8), txt2 = M.printText(cut(t8, 2));
    const everyCart = (text, extra) => entryCart('', callMusic(text) + (extra || ''));
    const trace = (src, ticks, model, ops) => {         // run `ticks` ticks of the loaded cart against the model; ops: tick -> () before the tick
      let n = 0;
      for (let k = 0; k < ticks; k++) {
        const t = ++trace.t;
        if (ops && ops[t]) ops[t]();
        tick(M2, R);
        const a = R.audio(), want = model.tick(t).map((e) => e.join(',')).join('|');
        if (a.music.join('|') !== want) throw new Error('tick ' + t + ': core ' + JSON.stringify(a.music) + ' model ' + JSON.stringify(want.split('|')));
        n += a.music.length;
      }
      return n;
    };
    // 1. the tune cut to 2 bars at step 100: the step wraps, no trap, the stream equals the model
    trace.t = 0;
    R.fresh(); assert(R.load(everyCart(txt8), 1).rc === 0, 'fresh load');
    const model = MODEL.createModel(M);
    model.music(txt8);
    const swapAt = 100 * t8.tps + 1;
    const swapTo = (src, flags) => { const r = R.load(src, flags); assert(r.rc >= -1, 'swap rc ' + r.rc); const a = R.audio(); assert(a.split === a.count, 'a load window holds a music record'); return r; };
    trace(null, swapAt - 1, model);
    // the model keeps its player: the swap is a music() of the 2-bar text before the next tick
    assert(swapTo(everyCart(txt2), 0).rc >= 0, 'swap to 2 bars');
    model.music(txt2);
    const e1 = trace(null, 300, model, {});
    assert(e1 > 0, 'records continue after the swap to 2 bars');
    // 2. a source that fails to compile: unchanged stream (the old program and its music play on)
    const bad = swapTo(everyCart(txt2).replace('fn tick() {', 'fn tick() { let x: i64 = "no";'), 0);
    assert(bad.rc === -1 && errorsOf(bad.diag).length > 0, 'the broken source is refused (rc ' + bad.rc + ')');
    const e2 = trace(null, 120, model, {});
    assert(e2 > 0, 'the old program and its music play on after a failed swap');
    // 3. the block deleted: the ghost rule stops the music at the swap (music records stop from the next tick)
    assert(swapTo(entryCart('', '    tracen(1);\n'), 0).rc >= 0, 'swap to a cart with no tune');
    model.stop();
    const e3 = trace(null, 120, model, {});
    eq(e3, 0, 'no music record after the swap that deleted the tune');
    // 4. the name left in a comment keeps the music; @on_reload may start another tune after the stop
    trace.t = 0;
    R.fresh(); assert(R.load(entryCart(callMusic(txt8)), 1).rc === 0, 'entry-only load');
    const m4 = MODEL.createModel(M); m4.music(txt8);
    trace(null, 200, m4);
    assert(swapTo('// tune g10 stays named\n' + entryCart('', '    tracen(1);\n'), 0).rc >= 0, 'swap with the name in a comment');
    assert(trace(null, 200, m4) > 0, 'the name in a comment keeps the music');
    const other = M.printText(GOLDEN_TUNES[4]);
    assert(swapTo('@on_reload\nfn re() {\n' + callMusic(other) + '}\n' + entryCart('', '    tracen(1);\n'), 0).rc >= 0, 'swap with an @on_reload tune');
    m4.stop(); m4.music(other);
    assert(trace(null, 300, m4) > 0, 'the tune started by @on_reload after the ghost stop plays from its first step');
    // 5. duck, pause and volume survive a swap that keeps the tune; the ghost rule clears the duck
    trace.t = 0;
    R.fresh(); assert(R.load(entryCart(callMusic(txt8) + '    music_volume(9);\n', '    if (frame() == 50) { music_duck(900); }\n    if (frame() == 70) { music_pause(1); }\n'), 1).rc === 0, 'duck cart');
    const m5 = MODEL.createModel(M); m5.music(txt8); m5.volume(9);
    trace(null, 70, m5, { 50: () => m5.duck(900), 70: () => m5.pause(1) });
    assert(swapTo(entryCart(callMusic(txt8)), 0).rc >= 0, 'swap keeping the tune while paused');
    assert(trace(null, 60, m5) === 0, 'the pause survives a swap that keeps the tune');
    return '(8 bars -> 2 bars at step 100 -> failed compile -> block deleted -> comment keeps it -> @on_reload tune -> pause across a swap; every tick equals the model; stats kept=' + M2._ec_stat(7) + ' added=' + M2._ec_stat(8) + ' reset=' + M2._ec_stat(9) + ')';
  });

  // ---- dynamic_audio_and_sections (pure JS + C++ core vs model tick-by-tick parity) ----------------------------
  await asection(tag('dynamic_audio_and_sections'), async () => {
    // 1. pure transforms: transposeTune, remapMode, retargetTune (with locked lead), section/order round-trip
    const base = M.generate(M.presetParams(0, { name: 'dyn_js' }));
    const tr = M.transposeTune(base, 3);
    eq(tr.key, (base.key + 3) % 12, 'transposeTune shifts key +3');
    eq(tr.lead, base.lead, 'transposeTune leaves scale-degree roll intact');
    const rm = M.remapMode(Object.assign({}, base, { lead: '0.1.3.5.7.9.b.d.' }), 7, { snap: true });
    eq(rm.mode, 7, 'remapMode updates mode to minor_pentatonic (7)');
    assert(!/[158c]/.test(rm.lead), 'remapMode snaps degrees out of minor_pentatonic scale: ' + rm.lead);
    const customLead = '7...9...a...c...';
    const base1 = M.generate({ name: 'rt_test', mood: 'calm', bars: 1, seed: 1, key: 0, mode: 0 });
    const edited = M.setRow(base1, 0, customLead);
    const ret = M.retargetTune(edited, { mood: 'tense', seed: 9, tps: 6, mode: 2, drums: true, arp: false, lock: { lead: true } });
    eq(ret.lead, customLead, 'retargetTune keeps locked lead melody intact');
    assert(ret.bass !== edited.bass || ret.drums !== edited.drums, 'retargetTune regenerates unlocked accompaniment');
    let ms = M.addSection(base1, 'storm', { from: 'main' });
    ms = M.setSectionTune(ms, 'storm', M.revoice(M.getSectionTune(ms, 'storm'), { mode: 2, tps: 5 }));
    const txt = M.printText(ms);
    const reparsed = M.parseText(txt);
    assert(!reparsed.error && reparsed.tune.sections && reparsed.tune.sections.length === 1 && reparsed.tune.sections[0].name === 'storm', 'multi-section round-trip parses cleanly');
    const mBadSec = M.parseText('tune a\nchords 0\nsection main\n');
    eq(mBadSec.error, "line 3: section name 'main' is reserved", 'reserved main section name rejected identically to core');

    // 2. tick-by-tick parity between core (WASM/wasm2js) and MODEL across sections, order, queue, cue, transpose, tempo, lane, vary
    const multiText =
      'tune dpair tps 4 key C mode major lead square 8\n' +
      'lead   0...2.4.7...4...\n' +
      'bass   r.......f.......\n' +
      'arp    4...............\n' +
      'drums  1...2...1...4...\n' +
      'chords 0\n' +
      'section storm tps 4 key E mode phrygian lead saw 10\n' +
      'lead   7...b.9.7...5...\n' +
      'chords 1\n' +
      'order  main:1 storm:1\n';
    const nextText =
      'tune qnext tps 5 key G mode dorian lead triangle 9\n' +
      'lead   0.4.7.9.7.4.2.0.\n' +
      'bass   r...f...r...o...\n' +
      'drums  1.4.2.4.1.4.2.6.\n' +
      'chords 0\n';
    const cueText =
      'tune cue1 tps 4 key C mode major lead triangle 12\n' +
      'lead   7.9.c.e.c.......\n' +
      'chords 0\n';
    const body =
      '    if (frame() == 10) { music_lane(3, 0); }\n' +
      '    if (frame() == 40) { music_lane(3, 15); music_transpose(2, 1); }\n' +
      '    if (frame() == 80) { music_section("main", 1); music_tempo(6); }\n' +
      '    if (frame() == 140) { music_tempo(0); music_transpose(0, -1); music_vary(0, 1, 1, 344); }\n' +
      '    if (frame() == 220) { music_cue(' + rawLit(cueText) + ', 1); }\n' +
      '    if (frame() == 320) { music_queue(' + rawLit(nextText) + '); }\n';
    R.fresh();
    const lr = R.load(entryCart('    ' + callMusic(multiText), body), 1);
    assert(lr.rc === 0 && lr.diag.length === 0, 'dynamic audio parity cart loads: ' + JSON.stringify(lr.diag));
    const mod = MODEL.createModel(M);
    assert(mod.music(multiText) === 1, 'model accepts multi-section tune');
    let checkedTicks = 0;
    for (let t = 1; t <= 420; t++) {
      if (t === 10) mod.lane(3, 0);
      if (t === 40) { mod.lane(3, 15); mod.transpose(2, 1); }
      if (t === 80) { mod.section('main', 1); mod.tempo(6); }
      if (t === 140) { mod.tempo(0); mod.transpose(0, -1); mod.vary(0, 1, 1, 344); }
      if (t === 220) mod.cue(cueText, 1);
      if (t === 320) mod.queue(nextText);
      tick(M2, R);
      const a = R.audio().music.join('|'), want = mod.tick(t).map((e) => e.join(',')).join('|');
      assert(a === want, 'dynamic parity tick ' + t + ': core ' + a + ' != model ' + want);
      checkedTicks++;
    }
    return '(' + checkedTicks + ' ticks exact core/model parity + transforms + section round-trip)';
  });

  // Shared tracing & music_model.cjs replay helpers for shipped_carts and trace_queue_cue_parity
  const decodeStrLit = (s) => s.replace(/\\(n|r|t|\\|")/g, (_, c) => (c === 'n' ? '\n' : c === 'r' ? '\r' : c === 't' ? '\t' : c));
  const traceCartMusic = (src, blocks, label) => {
    const tuneText = {}, queueTexts = [], cueTexts = [];
    for (const b of blocks) {
      const mt = /music\(r"""([\s\S]*?)"""\)/.exec(src.slice(b.start, b.end));
      assert(mt, label + ': block ' + b.name + ' has no music call');
      tuneText[b.name] = mt[1];
    }
    let traced = src;
    traced = traced.replace(/\btune_([a-z][a-z0-9_]*)\(\);/g, (m0, n1) => m0 + ' trace("M tune ' + n1 + '");');
    traced = traced.replace(/\bmusic_stop\(\);/g, (m0) => m0 + ' trace("M stop");');
    traced = traced.replace(/\bmusic_pause\(([0-9]+)\);/g, (m0, a) => m0 + ' trace("M pause ' + a + '");');
    traced = traced.replace(/\bmusic_volume\(((?:[^()]|\([^()]*\))*)\);/g, (m0, a) => 'trace("M vol"); tracen(' + a + '); ' + m0);
    traced = traced.replace(/\bmusic_duck\(((?:[^()]|\([^()]*\))*)\);/g, (m0, a) => 'trace("M duck"); tracen(' + a + '); ' + m0);
    traced = traced.replace(/\bmusic_volume\(((?:[^()]|\([^()]*\))*)\);/g, (m0, a) => 'trace("M volume"); tracen(' + a + '); ' + m0);
    traced = traced.replace(/\bmusic_tempo\(((?:[^()]|\([^()]*\))*)\);/g, (m0, a) => 'trace("M tempo"); tracen(' + a + '); ' + m0);
    traced = traced.replace(/\bmusic_lane\(((?:[^(),]|\([^()]*\))*),((?:[^()]|\([^()]*\))*)\);/g, (m0, a, b) => 'trace("M lane"); tracen(' + a + '); tracen(' + b + '); ' + m0);
    traced = traced.replace(/\bmusic_transpose\(((?:[^(),]|\([^()]*\))*),((?:[^()]|\([^()]*\))*)\);/g, (m0, a, b) => 'trace("M trans"); tracen(' + a + '); tracen(' + b + '); ' + m0);
    traced = traced.replace(/\bmusic_vary\(((?:[^(),]|\([^()]*\))*),((?:[^(),]|\([^()]*\))*),((?:[^(),]|\([^()]*\))*),((?:[^()]|\([^()]*\))*)\);/g, (m0, a, b, c, d) => 'trace("M vary"); tracen(' + a + '); tracen(' + b + '); tracen(' + c + '); tracen(' + d + '); ' + m0);
    traced = traced.replace(/\bmusic_section\("([^"]*)",((?:[^()]|\([^()]*\))*)\);/g, (m0, a, b) => 'trace("M sec ' + a + '"); tracen(' + b + '); ' + m0);
    traced = traced.replace(/\bmusic_queue\(\s*r"""([\s\S]*?)"""\s*\);/g, (m0, body) => {
      const id = queueTexts.push(body) - 1;
      return 'trace("M queue ' + id + '"); ' + m0;
    });
    traced = traced.replace(/\bmusic_queue\(\s*"((?:[^"\\]|\\.)*)"\s*\);/g, (m0, body) => {
      const id = queueTexts.push(decodeStrLit(body)) - 1;
      return 'trace("M queue ' + id + '"); ' + m0;
    });
    traced = traced.replace(/\bmusic_cue\(\s*r"""([\s\S]*?)"""\s*,((?:[^()]|\([^()]*\))*)\);/g, (m0, body, q) => {
      const id = cueTexts.push(body) - 1;
      return 'trace("M cue ' + id + '"); tracen(' + q + '); ' + m0;
    });
    traced = traced.replace(/\bmusic_cue\(\s*"((?:[^"\\]|\\.)*)"\s*,((?:[^()]|\([^()]*\))*)\);/g, (m0, body, q) => {
      const id = cueTexts.push(decodeStrLit(body)) - 1;
      return 'trace("M cue ' + id + '"); tracen(' + q + '); ' + m0;
    });
    return { traced, tuneText, queueTexts, cueTexts };
  };
  const replayModelStream = (tr, tables, ticks, label) => {
    const model = MODEL.createModel(M), out = [];
    const feed = (lines) => {
      for (let i = 0; i < lines.length; i++) {
        const l = lines[i]; let mm;
        if ((mm = /^M tune (\S+)$/.exec(l))) { assert(tables.tuneText[mm[1]] !== undefined, label + ': a call of tune ' + mm[1] + ', which has no block'); model.music(tables.tuneText[mm[1]]); }
        else if (l === 'M stop') model.stop();
        else if ((mm = /^M pause (\d+)$/.exec(l))) model.pause(+mm[1]);
        else if (l === 'M duck') { assert(/^-?\d+$/.test(lines[i + 1] || ''), label + ': the duck line is followed by ' + JSON.stringify(lines[i + 1])); model.duck(+lines[++i]); }
        else if (l === 'M vol') { model.volume(+lines[++i]); }
        else if (l === 'M tempo') { model.tempo(+lines[++i]); }
        else if (l === 'M volume') { model.volume(+lines[++i]); }
        else if (l === 'M lane') { model.lane(+lines[i + 1], +lines[i + 2]); i += 2; }
        else if (l === 'M trans') { model.transpose(+lines[i + 1], +lines[i + 2]); i += 2; }
        else if (l === 'M vary') { model.vary(+lines[i + 1], +lines[i + 2], +lines[i + 3], +lines[i + 4]); i += 4; }
        else if ((mm = /^M sec (.*)$/.exec(l))) { model.section(mm[1], +lines[++i]); }
        else if ((mm = /^M queue (\d+)$/.exec(l))) { assert(tables.queueTexts[+mm[1]] !== undefined, label + ': missing queued tune #' + mm[1]); model.queue(tables.queueTexts[+mm[1]]); }
        else if ((mm = /^M cue (\d+)$/.exec(l))) { assert(tables.cueTexts[+mm[1]] !== undefined, label + ': missing cue tune #' + mm[1]); assert(/^-?\d+$/.test(lines[i + 1] || ''), label + ': cue line missing quantized arg'); model.cue(tables.cueTexts[+mm[1]], +lines[++i]); }
      }
    };
    feed(tr.tl[0] || []);
    for (let t = 1; t <= ticks; t++) { feed(tr.tl[t] || []); out.push(model.tick(t).map((e) => e.slice(0, 5).join(',')).join('|')); }
    return out;
  };

  // ---- trace_queue_cue_parity ----------------------------------------------------------------------------------
  await asection(tag('trace_queue_cue_parity'), async () => {
    const baseText =
      'tune base tps 4 key D mode dorian lead pulse 8\n' +
      'lead   0...2.4.6...4.2.\n' +
      'bass   r.......f...o.--\n' +
      'drums  5...4.2.1...4.2.\n' +
      'chords 0\n';
    const cueBarText =
      'tune sting_bar tps 4 key C mode major lead triangle 11\n' +
      'lead   0.2.4.7.9...----\n' +
      'chords 0\n';
    const cueNowText =
      'tune sting_now tps 4 key G mode minor lead saw 10\n' +
      'lead   7.5.3.0.--------\n' +
      'chords 0\n';
    const queuedText =
      'tune next_area tps 5 key E mode phrygian lead square 9\n' +
      'lead   0.1.3.4.7.4.3.1.\n' +
      'bass   r...f...r...o...\n' +
      'drums  1.4.2.4.5.1.2.6.\n' +
      'chords 0\n';
    const cartSrc =
      '// @tune base begin  gen=1 mood=upbeat seed=1 rolls=0.0.0.0.0\n' +
      'fn tune_base() {\n' +
      '    music(' + rawLit(baseText) + ');\n' +
      '}\n' +
      '// @tune base end\n' +
      'fn play_bar_cue() {\n' +
      '    music_cue(' + rawLit(cueBarText) + ', 1);\n' +
      '}\n' +
      'fn queue_next_area() {\n' +
      '    music_queue(' + rawLit(queuedText) + ');\n' +
      '}\n' +
      '@entry fn boot() -> i64 {\n' +
      '    tune_base();\n' +
      '    return 1;\n' +
      '}\n' +
      '@on_tick fn tick() {\n' +
      '    cls(0);\n' +
      '    if (frame() == 40) { play_bar_cue(); }\n' +
      '    if (frame() == 160) { music_cue(' + rawLit(cueNowText) + ', 0); }\n' +
      '    if (frame() == 260) { queue_next_area(); }\n' +
      '    if (frame() == 350) { music_vary(0, 1, 1, 17); }\n' +
      '}\n';
    const TICKS = 440;
    const blocks = M.findBlocks(cartSrc);
    assert(blocks.length === 1 && blocks[0].name === 'base', 'trace_queue_cue_parity: expected 1 @tune block');
    const tables = traceCartMusic(cartSrc, blocks, 'trace_queue_cue_parity');
    assert(tables.cueTexts.length === 2 && tables.queueTexts.length === 1, 'trace_queue_cue_parity: captured 2 cues and 1 queue');
    const runCart = (text) => {
      R.fresh();
      const lr = R.load(text, 1);
      assert(lr.rc === 0 && lr.diag.length === 0, 'trace_queue_cue_parity load failed: ' + JSON.stringify(lr.diag.slice(0, 3)));
      const musicRecs = [], logs = R.takeLog(), tl = { 0: logs.slice() }, all = logs.slice();
      for (let t = 1; t <= TICKS; t++) {
        assert(M2._ec_tick(0) === 0, 'trace_queue_cue_parity trap at tick ' + t);
        musicRecs.push(R.audio().music);
        const l = R.takeLog();
        if (l.length) { tl[t] = l; for (const x of l) all.push(x); }
      }
      return { musicRecs, tl, logs: all };
    };
    const mu = runCart(cartSrc), tr = runCart(tables.traced);
    const wantStream = replayModelStream(tr, tables, TICKS, 'trace_queue_cue_parity');
    for (let t = 0; t < TICKS; t++) {
      assert(tr.musicRecs[t].join('|') === mu.musicRecs[t].join('|'), 'trace_queue_cue_parity: traced differs at tick ' + (t + 1));
      assert(mu.musicRecs[t].join('|') === wantStream[t], 'trace_queue_cue_parity: tick ' + (t + 1) + ' core ' + mu.musicRecs[t].join('|') + ' != model ' + wantStream[t]);
    }
    const saw = {};
    for (const l of tr.logs) { const m1 = /^M (tune|cue|queue|vary)\b/.exec(l); if (m1) saw[m1[1]] = (saw[m1[1]] || 0) + 1; }
    assert(saw.tune === 1 && saw.cue === 2 && saw.queue === 1 && saw.vary === 1, 'trace_queue_cue_parity: trace counts ' + JSON.stringify(saw));
    return '(' + TICKS + ' ticks 0-diff parity; traced ' + JSON.stringify(saw) + ')';
  });

  // ---- shipped_carts -------------------------------------------------------------------------------------------
  await asection(tag('shipped_carts'), async () => {
    const n = M2._ec_cart_count(), notes = [];
    assert(n >= 1, 'no embedded carts');
    const hearth = M.generate(M.presetParams(0, { name: 'town', id: 1, seed: 1 }));
    const scripted = (ticks) => {                         // 1-tick presses and a few holds; the same mask for every copy
      const m = new Array(ticks + 1).fill(0);
      const set = (from, to, mask) => { for (let t = from; t <= to && t <= ticks; t++) m[t] = mask; };
      set(30, 30, 64);
      for (let t = 100; t <= ticks; t += 50) set(t, t + 12, [16, 32, 16, 128, 8, 16][Math.trunc(t / 50) % 6]);
      return m;
    };
    // "tick:mask,..." as console_run --input takes it: a mask holds from its tick until the next entry
    const scriptMask = (spec, ticks) => {
      const m = new Array(ticks + 1).fill(0), ents = spec.split(',').map((x) => x.split(':').map(Number));
      for (let k = 0; k < ents.length; k++) { const to = k + 1 < ents.length ? ents[k + 1][0] - 1 : ticks; for (let t = ents[k][0]; t <= to && t <= ticks; t++) m[t] = ents[k][1]; }
      return m;
    };
    // the shipped games that carry their own music: scripts that reach the title, play, a pause, game over and a restart (G1), and the
    // day, a jingle, design mode (G2); the longer scene scripts of plan_PHASE2 section 5 run in the local V gate
    const HOME_TAPS = [[30, 64], [90, 16], [100, 16], [400, 16], [430, 16], [460, 16], [490, 16], [520, 16], [550, 16], [580, 16], [640, 32], [700, 128],
      [720, 32], [740, 16], [760, 16], [780, 8], [800, 8], [820, 16], [840, 128]];      // the pinned `home` script of audio_test (title, day, design mode)
    const WARM_TAPS = [[30, 64], [60, 16], [95, 16], [400, 16], [430, 2], [460, 16], [490, 4], [520, 16], [550, 64], [610, 64], [640, 8], [670, 16], [700, 1], [730, 16]];   // the pinned `warm` script of plan_CART3 6.5: title, lane, goal card, the board, a pause
    const GAME_SCRIPT = { last_ember: '30:64,31:0,200:64,201:0,320:64,321:0,700:16,701:0', homefire: HOME_TAPS.map(([t, m]) => t + ':' + m + ',' + (t + 1) + ':0').join(','), warmlings: WARM_TAPS.map(([t, m]) => t + ':' + m + ',' + (t + 1) + ':0').join(',') };
    const TICKS = 1300;
    const SHOWCASE_PLAIN_MUSIC = new Set(['wyrm_grid', 'lantern_cross', 'kiln_stack', 'drift_rock', 'prism_break', 'room_404']);
    const FALLBACK_CARTS = new Set(['hello', 'last_ember', 'cinder_run', 'launcher']);
    // The games that read music_pos(). The comparison below (the game with its music, muted, and without it) needs a game that goes the same way whether music plays or not, so a game that asks where its
    // tune stands cannot be held to it as it is. The panel is right with it all the same: it never touches such a game's own calls (planInsert: a cart that calls a music native takes case 3, the block alone,
    // or case 1, its own block renewed in place), which is proven here on the whole text. Then the part that does not ask is compared like every other game.
    // CAIRNLIGHT asks in its endless world only, where the tune of the next land comes in at a bar line (long_voices.ember): its islands and their ten tune blocks are compared.
    const ASKS_THE_PLACE = { cairnlight: [['global g_world: i64 = 3;', 'global g_world: i64 = 1;'], [/\bmusic_pos\(\)/g, '(0 - 1)']] };
    for (let i = 0; i < n; i++) {
      const name = R.cartName(i); let src = R.cartSrc(i);
      const plan = M.planInsert(src, 0, hearth, { start: true, sym: EPX.Sym.index(src) });
      assert(plan.ok, name + ': planInsert refused: ' + plan.msg);
      // MK 5.2: a cart with no music of its own takes case 2 (block, call in @entry, call in @on_reload), and the music copy is that insert.
      // A cart that carries its own music (LAST EMBER from G1, HOMEFIRE from G2) takes case 3 (the block only, the cart already starts its
      // own music) and is its own music copy.
      const hasOwn = M.findBlocks(src).length > 0;
      // the five showcase games and room_404 start their music with a plain music(r"""tune ...""") call in their own functions, with no tune block markers:
      // planInsert must see that (case 3, the cart already starts its own music); the block-based copies and parity runs below do not apply
      if (!hasOwn && SHOWCASE_PLAIN_MUSIC.has(name)) {
        assert(plan.kase === 3 && /^This cart already starts its own music; add tune_town\(\); where it should start/.test(plan.msg), name + ': planInsert took case ' + plan.kase + ', want 3 (' + plan.msg + ')');
        notes.push(name + ' (own music() calls, no tune block: plan checked)');
        continue;
      }
      if (hasOwn) {
        assert(plan.kase === 3 && /^This cart already starts its own music; add tune_town\(\); where it should start/.test(plan.msg), name + ': planInsert took case ' + plan.kase + ', want 3 (' + plan.msg + ')');
        assert(!/^[ \t]*tune_town\(\);/m.test(apply(src, plan)), name + ': case 3 inserted a tune_town(); call');
      } else {
        assert(plan.kase === 2, name + ': planInsert took case ' + plan.kase + ', want 2 (' + plan.msg + ')');
        assert(/^[ \t]*tune_town\(\);/m.test(apply(src, plan)), name + ': case 2 inserted no tune_town(); call');
      }
      if (ASKS_THE_PLACE[name]) {
        assert(hasOwn && /\bmusic_pos\(\)/.test(src), name + ': it does not read music_pos() any more: take it out of ASKS_THE_PLACE');
        assert(plan.del === '' && plan.ins.replace(M.print(hearth), '').trim() === '', name + ': the panel puts in more than the block');
        for (const b of M.findBlocks(src)) {
          const t = M.parse(src.slice(b.start, b.end)).tune, up = M.planInsert(src, 0, t, { start: true, sym: EPX.Sym.index(src) });
          assert(up.ok && up.kase === 1 && up.at === b.start && up.del === src.slice(b.start, b.end), name + ': renewing the block ' + b.name + ' touches more than the block');
        }
        for (const [from, to] of ASKS_THE_PLACE[name]) { const was = src; src = src.replace(from, to); assert(src !== was, name + ': not found: ' + from); }
      }
      const music = hasOwn ? src : apply(src, plan);
      const blocks = M.findBlocks(music);
      assert(blocks.length >= 1, name + ': the music copy holds no tune block');
      if (fallback && !FALLBACK_CARTS.has(name)) {
        notes.push(name + ' (plan checked; full run on wasm)');
        continue;
      }
      let muted = music, count = 0;
      muted = muted.replace(/\bmusic\(r"""tune /g, () => { count++; return 'music(r"""tunx '; });
      muted = muted.replace(/\b(music_queue|music_cue)\(\s*r"""tune /g, (m0) => m0.slice(0, -5) + 'tunx ');
      assert(count === blocks.length && muted.length === music.length, name + ': the muted copy changed ' + count + ' of ' + blocks.length + ' tune texts or its length');
      // bare: the tune blocks, the tune_<name>(); statements and the music-native call statements removed
      let bare = music;
      for (const b of M.findBlocks(bare).slice().reverse()) bare = bare.slice(0, b.start) + bare.slice(b.end);
      bare = bare.replace(/\btune_[a-z][a-z0-9_]*\(\);[ \t]*/g, '')
        .replace(/\bmusic_(?:stop|pause|volume|duck|lane|filter|tempo|transpose|vary|section|queue|cue)\((?:[^()]|\([^()]*\))*\);[ \t]*/g, '');
      assert(!/\btune_[a-z]|\bmusic_(?:stop|pause|volume|duck|lane|filter|tempo|transpose|vary|section|queue|cue)\(|\bmusic\(/.test(bare.replace(/\/\/[^\n]*/g, '')), name + ': the bare copy still holds a tune call or a music native');
      // the comparison is valid only if the cart never branches on music() or music_pos(): no music_pos token, and music( only inside a tune block
      const toks = EPX.Sym.index(music).toks || [];
      assert(toks.length > 0, name + ': the symbol index holds no tokens');
      assert(!toks.some((t) => t.k === 'id' && t.t === 'music_pos'), name + ': the cart reads music_pos()');
      for (const t of toks) {
        if (t.k !== 'id' || t.t !== 'music') continue;
        const bl = blocks.find((b) => t.s >= b.start && t.e <= b.end);
        assert(bl && /^\s*\(\s*r"""tune /.test(music.slice(t.e, t.e + 40)) && /(^|\n)\s*$/.test(music.slice(bl.start, t.s).split('\n').pop() || '') , name + ': music( outside a tune block, or not as a statement, at ' + t.s);
      }
      // the traced copy: every music call also writes a log line, so the lifecycle model can be fed the calls the cart really made
      const traceTables = traceCartMusic(music, blocks, name);
      const traced = traceTables.traced;
      const run = (text, inputs) => {
        R.fresh();
        const lr = R.load(text, 1);
        assert(lr.rc === 0 && lr.diag.length === 0, name + ': load rc ' + lr.rc + ' ' + JSON.stringify(lr.diag.slice(0, 3)));
        const e13 = M2._ec_stat(13), units = [], fbs = [], cartRecs = [], musicRecs = [], ids = [];
        const logs = R.takeLog(), tl = { 0: logs.slice() }, all = logs.slice();
        for (let t = 1; t <= TICKS; t++) {
          const rc = M2._ec_tick(inputs ? inputs[t] : 0);
          assert(rc === 0, name + ': trap at tick ' + t + ' ' + JSON.stringify(R.diagNow().filter((x) => x.kind === 'trap')));
          const a = R.audio();
          units.push(M2._ec_stat(1)); fbs.push(M2._ec_stat(3)); cartRecs.push(a.cart); musicRecs.push(a.music);
          const l = R.takeLog();
          if (l.length) { tl[t] = l; for (const x of l) all.push(x); }
        }
        return { e13, units, fbs, cartRecs, musicRecs, logs: all, tl };
      };
      const sim = M.simulate(hearth, TICKS), byTick = {};
      for (const r of sim) byTick[r.t] = r.ev.map((e) => e.slice(0, 5).join(','));
      // a cart with its own music is driven through its scenes (the title, play, a pause, game over, a restart): the games' own scripts
      const passes = [['scripted input', hasOwn && GAME_SCRIPT[name] ? scriptMask(GAME_SCRIPT[name], TICKS) : scripted(TICKS)]].concat(fallback ? [] : [['no input', null]]);
      // the lifecycle model fed with the calls the traced copy logged on each tick (the natives of a tick run first, then the sequencer)
      const modelStream = (tr) => replayModelStream(tr, traceTables, TICKS, name);
      const kinds = {};
      let own = 0;
      for (const [pn, inputs] of passes) {
        const mu = run(music, inputs), mt = run(muted, inputs), br = run(bare, inputs);
        let wantStream = null;
        const called = new Set();                                      // the tunes the run called; each muted text logs its rejection once (the ring)
        if (hasOwn) {
          const tr = run(traced, inputs);
          wantStream = modelStream(tr);
          for (let t = 0; t < TICKS; t++) if (tr.cartRecs[t].join('|') !== mu.cartRecs[t].join('|') || tr.musicRecs[t].join('|') !== mu.musicRecs[t].join('|')) throw new Error(name + ' (' + pn + '): the traced copy differs from the cart at tick ' + (t + 1));
          for (const l of tr.logs) {
            const m1 = /^M (tune|stop|pause|duck|tempo|volume|lane|trans|vary|sec|queue|cue)\b/.exec(l);
            if (m1) kinds[m1[1]] = (kinds[m1[1]] || 0) + 1;
            const m2 = /^M tune (\S+)$/.exec(l);
            if (m2) called.add(traceTables.tuneText[m2[1]] !== undefined ? traceTables.tuneText[m2[1]] : m2[1]);
            const m3 = /^M queue (\d+)$/.exec(l);
            if (m3 && traceTables.queueTexts[+m3[1]] !== undefined) called.add(traceTables.queueTexts[+m3[1]]);
            const m4 = /^M cue (\d+)$/.exec(l);
            if (m4 && traceTables.cueTexts[+m4[1]] !== undefined) called.add(traceTables.cueTexts[+m4[1]]);
          }
        }
        const expectLines = hasOwn ? called.size : blocks.length;
        eq(mt.logs.filter((l) => l.startsWith('music: ')), expectLines ? Array(mt.logs.filter((l) => l.startsWith('music: ')).length).fill("music: line 1: the first line must start with 'tune <name>'") : [], name + ' (' + pn + '): the muted copy logs only the line-1 rejection');
        assert(mt.logs.filter((l) => l.startsWith('music: ')).length === expectLines, name + ' (' + pn + '): the muted copy logged ' + mt.logs.filter((l) => l.startsWith('music: ')).length + ' lines, want one per tune text the run called (' + expectLines + ')');
        assert(mu.logs.filter((l) => l.startsWith('music: ')).length === 0, name + ' (' + pn + '): the music copy logged ' + JSON.stringify(mu.logs.slice(0, 2)));
        assert(mu.e13 === mt.e13, name + ' (' + pn + '): @entry units ' + mu.e13 + ' against the muted copy\'s ' + mt.e13);
        for (let t = 0; t < TICKS; t++) {
          if (mu.units[t] !== mt.units[t]) throw new Error(name + ' (' + pn + '): tick ' + (t + 1) + ' units ' + mu.units[t] + ' against the muted copy\'s ' + mt.units[t]);
          if (mu.fbs[t] !== mt.fbs[t] || mu.fbs[t] !== br.fbs[t]) throw new Error(name + ' (' + pn + '): the framebuffer differs at tick ' + (t + 1));
          if (mu.cartRecs[t].join('|') !== mt.cartRecs[t].join('|') || mu.cartRecs[t].join('|') !== br.cartRecs[t].join('|')) throw new Error(name + ' (' + pn + '): the cart records differ at tick ' + (t + 1));
          if (mt.musicRecs[t].length || br.musicRecs[t].length) throw new Error(name + ' (' + pn + '): a copy without music made a music record at tick ' + (t + 1));
          const want = hasOwn ? wantStream[t] : (byTick[t + 1] || []).join('|'), got = mu.musicRecs[t].join('|');
          if (got !== want) throw new Error(name + ' (' + pn + '): tick ' + (t + 1) + ' music ' + got + ' against the model ' + want);
          own += mu.cartRecs[t].length;
        }
      }
      notes.push(name + ' (' + (hasOwn ? 'its own music, ' + blocks.length + ' tunes, calls ' + JSON.stringify(kinds) : 'case 2: block and calls inserted, +' + (music.length - src.length) + ' bytes') + ', ' + own + ' cart records)');
    }
    return '(' + notes.join('; ') + ')';
  });
}

(async function main() {
  if (!MODULES.length) console.log('note: no module argument, so the 5.2 module sections are not run');
  for (const m of MODULES) {
    try { await moduleSections(m); }
    catch (e) { fail('module ' + path.basename(m), (e && e.stack) || String(e)); }
  }
  console.log('music_kit_test: ' + (failures ? 'FAIL' : 'PASS'));
  process.exit(failures ? 1 : 0);
})();
