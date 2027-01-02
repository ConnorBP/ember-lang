#!/usr/bin/env node
// romis_castle_test.cjs <REPO> [module.js]
// ROMI'S CASTLE (console/carts/romis_castle.ember): the shared core of step 1a and the Castle hub of step 1b (plan 8.3). Bundle and files,
// the construct, pronoun and forbidden-word lints, the save layout and its checksum (100 random blocks), the input layer, the title and its
// menus by button masks, the scoreboard path of leaderboard_test.cjs (LIST-1), the erase hold, the input-layer mash runs and the
// hardware-legal mash family (from the title and from the erase prompt), the Castle (physics numbers, the G0 hedge and its takeoff window,
// the Dustlings, the route G0 -> G1 -> H0, the lantern, death and the wake point, the pause menu and the map, the first-tick input, what is
// on screen: the HUD band for the name card and the toasts, the lantern, the chalk), the seed invariance of the title and of the recorded
// route under the four pinned seeds, the lag and jitter adapters on a mash replay, the view probe of plan 9.7 (A11), the several-boards
// check of A8, and the budget replay (the flip ticks included). Later steps extend this file.
//
// The cart is instrumented the way updraft_test does it: '@on_tick\nfn tick() {' is renamed and a driver is appended (a state dump after
// every tick, and ops that run INSTEAD of the tick, selected through save slot 54, the harness channel the cart itself never touches).
// Mash and budget runs use the real, un-instrumented bundle. Nothing here writes a file. ROMI_SWEEP=full runs the long mash lengths.
// ASCII only. Prints "romis_castle_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');
const cp = require('child_process');

const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const FULL = process.env.ROMI_SWEEP === 'full';
// ROMI_GATE=1 (set by tools/check_console_web.sh) skips the three long controls of 8b (the walker margin, the Dustling landing matrix and the release-lag matrix, about 90 s):
// the gate stays near a minute (plan 8.9 shrink-first rule); the console-romis-castle CI job runs this file without it
const GATE = process.env.ROMI_GATE === '1';
const Words = require('./romis_castle_bots/lint_words.cjs');
const CartMarket = require(path.join(REPO, 'web', 'console', 'cart_market.js'));
const LB = require(path.join(REPO, 'tools', 'market', 'leaderboards.cjs'));
const enc = new TextEncoder();
let failures = 0, checks = 0;
const check = (c, msg) => { checks++; if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const t0 = Date.now();
const maxOf = (a) => a.reduce((m, x) => (x > m ? x : m), 0);   // not Math.max(...a): full mode holds 450,000 samples and the spread overflows the stack
const LIM = 1000000;   // plan 8.2: the real per-tick limit (1,000,000 units, 10,000,000 for the entry); the scratch runs use it too
const section = (name) => console.log('-- ' + name + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');

const CART_DIR = path.join(REPO, 'console', 'carts', 'romis_castle');
const BUNDLE = path.join(REPO, 'console', 'carts', 'romis_castle.ember');
const TESTS_DIR = path.join(REPO, 'console', 'tests');
const BOTS_DIR = path.join(TESTS_DIR, 'romis_castle_bots');
const CHECKPOINT_BYTES = 373000;   // the plan's KB is 1,000 bytes   // the whole of game 1 (2026-12-30: 370,000 became 371,000 for the auto-submit scoreboard overlay, ~0.9 KB; 2027-01-02: 373,000 for the line SELECT: SCORES with a place of its own, the bundle is 371.1 KB; the guide's budget is 400 KB) (2026-12-26: 366,000 became 370,000 for the clarity round, 3.8 KB: the roof's east line, the Cobweb Hall first-slam rule, the amber pot, the sleeping Dustling and their comments; the bundle is about 368.6 KB; the guide's budget is 400 KB) (2026-12-25: 364,000 became 366,000 for the shallow-water veil and rings, 2 KB more; 360,000 became 364,000 for the moat's water shader, hub_moat.ember, 3 KB; the bundle is about 361 KB) (2026-12-23: 350,000 became 360,000 for the title logo, 11.4 KB of generated sprite text in title_logo.ember; the bundle is about 357 KB) (2026-12-23: 345,000 became 350,000 for the polish fixes (a wake column, the goal line); 330,000 became 345,000 for the look pass, which added 26 KB of art: seven decor banks, three mid walls, the Cobwarden's two steps; the bundle is about 336 KB, the 450 KB fuzz ceiling is unchanged) (2026-12-22: the kit is 223 KB with the 11 stand-ins; the Undercroft, the Roof and the Crown are about 25 KB each, the Throne 20); OUR number, not the console's: the real limit is kMaxSourceBytes 1,048,576 (console/core/ember_console.hpp); the 450 KB fuzz ceiling and the stop rule (plan 9.2) are unchanged
const cartSrc = require('./cart_text.cjs').readCartFile(BUNDLE);
// the neighbours of each room (HUB_EXITS: room * 4 + d), to tell an edge flip from a hub entry in the room-change logs
const FLIP_EXITS = fs.readFileSync(path.join(CART_DIR, 'hub_rooms.ember'), 'utf8').match(/const HUB_EXITS: i64\[\d+\] = \[([\s\S]*?)\];/)[1].replace(/\/\/.*$/gm, '').split(',').map((x) => x.trim()).filter((x) => x).map(Number);
const partNames = fs.readdirSync(CART_DIR).filter((n) => n.endsWith('.ember')).sort();
const parts = {};
partNames.forEach((n) => { parts[n] = fs.readFileSync(path.join(CART_DIR, n), 'utf8'); });

// the masks
const L = 1, R = 2, U = 4, D = 8, A = 16, B = 32, ST = 64, SE = 128;

// ---- text helpers ----
const SPANS = /\/\*[\s\S]*?\*\/|\/\/[^\n]*|r?"""[\s\S]*?"""|"(?:[^"\\\n]|\\.)*"|'(?:[^'\\\n]|\\.)*'/g;
const stripCode = (code) => code.replace(SPANS, (t) => t.replace(/[^\n]/g, ' '));
const lineOf = (text, idx) => text.slice(0, idx).split('\n').length;

// ---- the constants of the cart, for the slot lint ----
function cartConsts() {
  const env = {};
  const evalExpr = (e) => {
    const t = e.replace(/\b0x[0-9A-Fa-f]+\b/g, (h) => String(parseInt(h, 16))).replace(/\b[A-Za-z_][A-Za-z0-9_]*\b/g, (n) => {
      if (!(n in env)) throw new Error('unknown name ' + n);
      return String(env[n]);
    });
    if (!/^[0-9+\-*<> ()]*$/.test(t)) throw new Error('cannot evaluate ' + e);
    return Function('"use strict"; return (' + t + ');')();
  };
  Object.keys(parts).forEach((n) => {
    for (const m of stripCode(parts[n]).matchAll(/^const\s+([A-Za-z_][A-Za-z0-9_]*)\s*:\s*i64\s*=\s*([^;]+);/gm)) {
      try { env[m[1]] = evalExpr(m[2]); } catch (e) { /* not an integer const */ }
    }
  });
  return { env, evalExpr };
}

// =====================================================================================================================
// 1. Bundle and files
// =====================================================================================================================
section('1. bundle and files');
{
  let rc = 0;
  try { cp.execFileSync('node', [path.join(REPO, 'tools', 'bundle_carts.cjs'), REPO, '--check'], { stdio: 'pipe' }); } catch (e) { rc = e.status || 1; }
  check(rc === 0, 'bundle_carts.cjs --check is clean (exit ' + rc + ')');
  check(fs.existsSync(path.join(CART_DIR, 'main.ember')) && fs.statSync(path.join(CART_DIR, 'icon.bmp')).size === 1782, 'main.ember and a 24x24 24-bit icon.bmp exist');
  partNames.forEach((n) => {
    const t = parts[n];
    check(t.split('\n').length - 1 <= 600, n + ': at most 600 lines');
    check(t.indexOf('\r') < 0 && t.endsWith('\n'), n + ': LF only and ends in a newline');
    check(/^[a-z0-9_-]+\.ember$/.test(n), n + ': a flat lowercase part name');
  });
  const main = parts['main.ember'];
  const mainCode = main.split('\n').filter((l) => l.trim() !== '' && !l.startsWith('//'));
  check(mainCode.length > 0 && mainCode.every((l) => /^import "[a-z0-9_-]+\.ember";$/.test(l)), 'main.ember holds only the header comment and the flat import list');
  const ticks1 = cartSrc.split('@on_tick\nfn tick() {').length - 1;
  check(ticks1 === 1, 'exactly one "@on_tick\\nfn tick() {" in the bundle (' + ticks1 + ')');
  check(cartSrc.length <= CHECKPOINT_BYTES, 'bundle is ' + cartSrc.length + ' bytes, at or under ' + CHECKPOINT_BYTES);
  console.log('   bundle ' + cartSrc.length + ' bytes in ' + partNames.length + ' parts');
  check(/^const WINGS_ON: i64 = 0;$/m.test(parts['constants.ember']) && /^const FINALE_ON: i64 = 0;$/m.test(parts['constants.ember']), 'WINGS_ON and FINALE_ON are pinned at 0 (12.1)');
  const emb = fs.readFileSync(path.join(REPO, 'CMakeLists.txt'), 'utf8');
  check(/carts\/spire_flight\.ember\n\s*\$\{CMAKE_CURRENT_SOURCE_DIR\}\/console\/carts\/romis_castle\.ember\n(\s*\$\{CMAKE_CURRENT_SOURCE_DIR\}\/console\/carts\/[a-z0-9_]+\.ember\n)*\s*\$\{CMAKE_CURRENT_SOURCE_DIR\}\/console\/carts\/launcher\.ember/.test(emb), 'CMakeLists.txt embeds romis_castle after spire_flight and before launcher');
}

// =====================================================================================================================
// 2. Lints
// =====================================================================================================================
section('2. lints');
{
  const code = {};
  partNames.forEach((n) => { code[n] = stripCode(parts[n]); });
  // pronouns and forbidden words read everything (code, strings, comments)
  partNames.forEach((n) => {
    check(Words.scanPronouns(parts[n]).length === 0, n + ': no gendered pronoun ' + JSON.stringify(Words.scanPronouns(parts[n])));
    check(Words.scanForbidden(parts[n]).length === 0, n + ': no forbidden word ' + JSON.stringify(Words.scanForbidden(parts[n])));
  });
  // construct and slot lints (code only): a function that returns the problems of one stripped part, so a planted violation can be shown caught
  const { env, evalExpr } = cartConsts();
  const SPAN = { SAV_BASE: [0, env.SAV_LEN - 1], LB_SAV_TAG0: [0, 5] };   // a base plus a variable offset: the offset ranges proven by the loops
  let calls = 0;
  const lintCode = (n, c) => {
    const bad = [];
    if (/\b(switch|match)\b/.test(c)) bad.push('switch or match');
    if (/\b(struct|enum)\b/.test(c)) bad.push('struct or enum');
    if (/=>|\bfn\s*\(/.test(c)) bad.push('lambda');
    c.split('\n').forEach((ln, i) => { if (/^\s*fn\b/.test(ln) && (ln.match(/\{/g) || []).length >= 2) bad.push('line ' + (i + 1) + ': a one-line function with a nested block'); });
    if (/\bframe\s*\(/.test(c)) bad.push('frame()');
    if (/\brnd\s*\(/.test(c)) bad.push('rnd(');
    if (/^k_/.test(n) && /\bmusic_(cue|tempo|transpose|section|queue|duck)\b/.test(c)) bad.push('a Glasskey-forbidden music call');
    for (const m of c.matchAll(/\b(save|load)\s*\(/g)) {
      let depth = 1, i = m.index + m[0].length, arg = '';
      for (; i < c.length && depth > 0; i++) {
        const ch = c[i];
        if (ch === '(') depth++;
        if (ch === ')') { depth--; if (depth === 0) break; }
        if (ch === ',' && depth === 1) break;
        arg += ch;
      }
      arg = arg.trim(); calls++;
      let lo, hi;
      const named = /^([A-Za-z_][A-Za-z0-9_]*)\s*\+\s*([A-Za-z_][A-Za-z0-9_]*)$/.exec(arg);
      try {
        if (named && SPAN[named[1]] && !(named[2] in env)) { lo = env[named[1]] + SPAN[named[1]][0]; hi = env[named[1]] + SPAN[named[1]][1]; }
        else { lo = hi = evalExpr(arg); }
      } catch (e) { bad.push('the slot of ' + m[1] + '(' + arg + ' cannot be proven'); continue; }
      if (!(hi < 54 || lo > 57)) bad.push(m[1] + '(' + arg + ') reaches the harness slots 54..57');
      if (!(lo >= 0 && hi <= 63)) bad.push(m[1] + '(' + arg + ') is outside 0..63');
      // 32..53 are free for remixers and 58..63 belong to the scoreboard tag: the cart itself writes neither except through the tag
      if (m[1] === 'save' && !(hi <= env.SAV_SUM || lo >= env.LB_SAV_TAG0)) bad.push('save(' + arg + ') writes outside 0..31 and the tag 58..63');
    }
    return bad;
  };
  partNames.forEach((n) => {
    const bad = lintCode(n, code[n]);
    check(bad.length === 0, n + ': construct, frame/rnd and slot lints ' + JSON.stringify(bad));
    if (/^k_/.test(n)) check(!/^\s*vary\b/m.test(parts[n]), n + ': no vary line in a rhythm tune');
  });
  check(calls > 0, 'the slot lint saw ' + calls + ' save/load calls');
  check(env.SAV_HARNESS0 === 54 && env.LB_SAV_TAG0 === 58 && env.SAV_SUM === 31, 'the slot constants are 54, 58 and 31');
  // controls: planted violations are caught
  const planted = ['fn f() { switch (1) { } }', 'fn f() {\n save(54, 1);\n}', 'fn f() {\n let x: i64 = load(SAV_HARNESS0 + 1);\n}', 'fn f() { if (a) { b(); } }', 'fn f() {\n let x: i64 = rnd(5);\n}', 'fn f() {\n let x: i64 = frame();\n}', 'fn f() {\n save(40, 1);\n}', 'fn f() {\n let g = fn (x) { return x; };\n}'];
  planted.forEach((src) => check(lintCode('x.ember', stripCode(src)).length > 0, 'the lints catch a planted violation: ' + JSON.stringify(src)));
  check(lintCode('k_x.ember', stripCode('fn f() {\n music_cue("a");\n}')).length > 0, 'the Glasskey lint catches a planted music_cue');
  check(lintCode('x.ember', stripCode('// a switch in a comment and "match" in a string\nfn f() {\n let s: u8[] = "frame()";\n save(SAV_BASE + 3, 1);\n}')).length === 0, 'comments and strings are stripped before the construct lints read the code');
  // TIDE is Romi's: no sprite text outside romi_art.ember (and the generated title_logo.ember, which draws Romi) holds palette index f, and the constant stays in romi_art and the Romi helpers of ui
  partNames.forEach((n) => {
    for (const m of parts[n].matchAll(/sprite\s*\(\s*r"""([\s\S]*?)"""/g)) {
      if (n !== 'romi_art.ember' && n !== 'title_logo.ember') check(!/f/i.test(m[1].replace(/\s/g, '')), n + ': sprite text holds the TIDE index f');
    }
    if (n !== 'romi_art.ember' && n !== 'ui.ember' && n !== 'constants.ember') check(!/\bTIDE\b/.test(code[n]) && !/\bcolor\(\s*15\s*\)/.test(code[n]), n + ': no TIDE colour outside romi_art and the Romi helpers of ui');
  });

  // the lints over the text around the cart (LINT-1)
  const testFiles = fs.readdirSync(TESTS_DIR).filter((f) => /^romis_castle/.test(f) && fs.statSync(path.join(TESTS_DIR, f)).isFile()).map((f) => path.join(TESTS_DIR, f));
  const botFiles = fs.readdirSync(BOTS_DIR).filter((f) => f !== 'lint_words.cjs').map((f) => path.join(BOTS_DIR, f));
  testFiles.concat(botFiles).forEach((f) => {
    const t = fs.readFileSync(f, 'utf8'), rel = path.relative(REPO, f);
    check(Words.scanPronouns(t).length === 0, rel + ': no gendered pronoun ' + JSON.stringify(Words.scanPronouns(t)));
    check(Words.scanForbidden(t).length === 0, rel + ': no forbidden word ' + JSON.stringify(Words.scanForbidden(t)));
  });
  const idx = fs.readFileSync(path.join(REPO, 'tools', 'market', 'build_index.cjs'), 'utf8').split('\n').filter((l) => /^\s*romis_castle:/.test(l)).join('\n');
  check(idx !== '', 'the market index has a romis_castle entry');
  check(Words.scanPronouns(idx).length === 0 && Words.scanForbidden(idx).length === 0, 'the market entry: no pronoun, no forbidden word');
  const todo = fs.readFileSync(path.join(REPO, 'TODO.md'), 'utf8').split('\n');
  const todoLines = [];
  todo.forEach((l, i) => { if (/Romi's Castle/.test(l) && /^- \[/.test(l)) { todoLines.push(l); for (let j = i + 1; j < todo.length && !/^- \[/.test(todo[j]) && !/^#/.test(todo[j]); j++) todoLines.push(todo[j]); } });
  check(todoLines.length > 0, 'TODO.md has the Romi\'s Castle entry');
  check(Words.scanPronouns(todoLines.join('\n')).length === 0, 'the TODO entry: no pronoun ' + JSON.stringify(Words.scanPronouns(todoLines.join('\n'))));
  check(Words.scanForbidden(todoLines.join('\n')).length === 0, 'the TODO entry: no forbidden word ' + JSON.stringify(Words.scanForbidden(todoLines.join('\n'))));
  const road = fs.readFileSync(path.join(REPO, 'docs', 'ROADMAP.md'), 'utf8');
  const rs = road.indexOf("## Romi's Castle");
  const re = road.indexOf('\n## ', rs + 4);
  check(rs >= 0, 'ROADMAP.md has the Romi\'s Castle section');
  const roadSec = road.slice(rs, re < 0 ? road.length : re);
  check(Words.scanPronouns(roadSec).length === 0, 'the ROADMAP section: no pronoun ' + JSON.stringify(Words.scanPronouns(roadSec)));
  // no exemption for the user's quoted request: the section paraphrases it (the plan is the one text the forbidden lint skips, plan 8.3)
  check(Words.scanForbidden(roadSec).length === 0, 'the ROADMAP section: no forbidden word ' + JSON.stringify(Words.scanForbidden(roadSec)));
  const plan = fs.readFileSync(path.join(REPO, 'docs', 'planning', 'plan_ROMIS_CASTLE.md'), 'utf8');
  check(Words.scanPronouns(plan).length === 0, 'the plan: no pronoun ' + JSON.stringify(Words.scanPronouns(plan)));
  // the guide's remix section arrives in step 6 (11, item 20); its heading is checked then
  const guide = fs.readFileSync(path.join(REPO, 'docs', 'guide', '40-console', '00-ember-pocket.md'), 'utf8');
  const gs = guide.indexOf("Romi's Castle");
  if (gs >= 0) {
    check(Words.scanPronouns(guide.slice(gs)).length === 0, 'the guide section: no pronoun');
    check(Words.scanForbidden(guide.slice(gs)).length === 0, 'the guide section: no forbidden word ' + JSON.stringify(Words.scanForbidden(guide.slice(gs))));
  }
  // the word lists themselves are sane: a planted pronoun and a planted forbidden word are caught, and ordinary words are not
  check(Words.scanPronouns('the hero said hi\nthey went on').length === 0 && Words.scanPronouns('and ' + 'H' + 'er wings').length === 1 && Words.scanPronouns('h' + 'is').length === 1, 'the pronoun lint catches a planted word and spares "the", "they" and "other"');
  // the boundary is letters and digits only: contractions, quotes and snake_case do not hide a pronoun (planted by pieces so this file stays clean)
  const hide = ["sh" + "e'd fly", "h" + "e'll go", "sh" + "e'll go", "h" + "e'd go", "'h" + "er wings'", "h" + "er_x", "H" + "ER'S", "(h" + "is)", "a_sh" + "e_b"];
  check(hide.every((t) => Words.scanPronouns(t).length >= 1), 'the pronoun lint catches contractions, quoted words and snake_case: ' + hide.map((t) => Words.scanPronouns(t).length).join(','));
  check(Words.scanForbidden('a plain castle').length === 0 && Words.scanForbidden('the ' + 'Ma' + 'rio pipe').length === 1, 'the forbidden-word lint catches a planted word');
  // the counts of the map and the toasts: HUB_NMOTES and HUB_NHEARTS equal the starmotes and dew hearts placed in HUB_ENTS (no count the build cannot reach)
  {
    const rs = parts['hub_rooms.ember'];
    const ents = [['hub_rooms.ember', 'HUB_ENTS'], ['hub_rooms_c.ember', 'HUB_ENTS_C'], ['hub_rooms_d.ember', 'HUB_ENTS_D'], ['hub_rooms_e.ember', 'HUB_ENTS_E']].map(([f, t]) => new RegExp('const ' + t + ': i64\\[\\d+\\] = \\[([^\\]]*)\\]').exec(parts[f])[1]).join('\n');
    const nOf = (k) => (ents.match(new RegExp('\\b' + k + '\\b', 'g')) || []).length;
    const cOf = (n) => +new RegExp('const ' + n + ': i64 = (\\d+);').exec(rs)[1];
    check(nOf('EK_MOTE') === cOf('HUB_NMOTES') && nOf('EK_HEART') === cOf('HUB_NHEARTS'), 'HUB_NMOTES and HUB_NHEARTS equal the starmotes (' + nOf('EK_MOTE') + ') and dew hearts (' + nOf('EK_HEART') + ') in HUB_ENTS');
  }
  // the intro: every line at most 40 columns, and INTRO_CHARS is the sum of the nine lines
  const introLines = [...parts['title.ember'].matchAll(/ui_typed_line\("([^"]*)"/g)].map((m) => m[1]);
  check(introLines.length === 9 && introLines.every((l) => l.length <= 37), 'the intro is nine lines of at most 37 columns (x = 10 and 4 px glyphs fit 37 in 160 px)');
  check(+/const INTRO_CHARS: i64 = (\d+);/.exec(parts['title.ember'])[1] === introLines.reduce((s, l) => s + l.length, 0), 'INTRO_CHARS is the sum of the intro lines');
}

// =====================================================================================================================
// the driver: the instrumented cart
// =====================================================================================================================
const Lib = require('./romis_castle_bots/lib.cjs');
const { instrument, jsChecksum, Sess, stats, lagMasks, jitterMasks } = Lib;
const HEAD = Lib.HEAD;
const INSTR = instrument(cartSrc);

// tick idle to the title and press a button for one tick
const tap = (S, mask) => { const a = S.st(mask); const b = S.st(0); return [a, b]; };
const pctl = (arr, p) => { const s = arr.slice().sort((a, b) => a - b); return s[Math.min(s.length - 1, Math.floor(s.length * p))]; };

(async () => {
  const factory = require(MODULE);
  const S = new Sess(await factory());     // instrumented cart
  const Rl = new Sess(await factory());    // the real, un-instrumented bundle
  const SLOT = { PROGRESS: 1, OPT: 23, SUM: 31 };
  // a valid save block with a given progress word (slots 0..30 then the checksum)
  const validBlock = (over) => {
    const b = new Array(32).fill(0); b[0] = 0x524D4301; b[23] = 12; b[11] = 12 << 12;
    Object.keys(over || {}).forEach((k) => { b[+k] = over[k]; });
    b[31] = jsChecksum(b);
    return b.map((v, i) => [i, v | 0]);
  };

  // ===================================================================================================================
  section('3. boot, the title, and a save that is never written until an event');
  // ===================================================================================================================
  S.start(INSTR);
  check(S.entryUnits <= 2000000, '@entry uses ' + S.entryUnits + ' units, at most 2,000,000');
  let s0 = S.st(0);
  check(s0.mode === 0 && s0.scr === 0 && s0.svstatus === 1 && s0.fade === 0 && s0.row === 0, 'a cold boot with an empty save opens the title menu on NEW GAME, status FRESH');
  check(s0.notice === 0, 'an empty save shows no NEW SAVE notice');
  check(S.slots().every((v) => v === 0), 'nothing is written at boot');
  // navigate: down, up, options in, volume change, SELECT board and back (game 1 of the series has no WING SELECT row)
  [D, U].forEach((m) => tap(S, m));
  const sNav = S.play([[1, D], [1, 0], [1, A], [1, 0]]);     // OPTIONS
  check(sNav.scr === 1 && sNav.fade === 0, 'OPTIONS opens from the second row of a fresh title (there is no WING SELECT row)');
  const sOpt = S.play([[1, R], [1, 0], [1, R], [1, 0]]);
  check(sOpt.scr === 1 && sOpt.vol === 14, 'OPTIONS: RIGHT twice raises the music volume 12 to 14 (' + sOpt.vol + ')');
  check(S.slots().every((v) => v === 0), 'a volume change alone writes nothing until the screen is left');
  S.play([[1, B], [1, 0]]);
  check(S.slot(0) === 0x524D4301 && S.slot(SLOT.OPT) === 14, 'leaving OPTIONS writes the block: magic and volume 14');
  check(S.slot(31) === jsChecksum(S.slots()), 'the checksum in slot 31 equals the JS copy');
  const mir = S.mirror();
  check(mir.length === 32 && mir.every((v, i) => v === S.slot(i)), 'the cart\'s mirror equals the saved slots');
  check(S.cartSum() === S.slot(31), 'the cart computes the same checksum');
  S.slots().forEach((v, i) => check(v >= 0 && v <= 2147483647, 'slot ' + i + ' is in 0..2^31-1'));
  check(S.slots().slice(32).every((v) => v === 0), 'slots 32..63 stay zero (no scoreboard tag is written until a submit)');
  // the in-cart apostrophe: the title string compiles (the load above had no diag) and measures 102 px at scale 2 (13 chars)
  S.setSlot(54, 4); const tw = S.tick(0); S.setSlot(54, 0);
  check(tw[0] === 102 && tw[1] === 51, 'the apostrophe in ROMI\'S CASTLE has a glyph: textw is 102 at scale 2 and 51 at scale 1 (' + tw.join(',') + ')');
  // the title has no splash and no fade-in: tick 1 is already the interactive menu (checked above); SELECT on tick 2 is section 6

  // ===================================================================================================================
  section('4. saves: layout, bit flips, clamps');
  // ===================================================================================================================
  // a boot over a valid block
  S.start(INSTR, { saves: validBlock({ 1: 1 << 10 }) });
  s0 = S.st(0);
  check(s0.svstatus === 0 && s0.row === 1, 'a valid save with the intro seen boots VALID on CONTINUE (row ' + s0.row + ')');
  // every single-bit flip in slots 0..30 fails the checksum: the JS copy over all 31 x 31 flips, the cart over a spread of them (bit 31 is the negative-slot rule)
  const base = validBlock({ 1: 0x2345, 3: 0x155555, 4: 0x0f0f0f0, 5: 777, 11: 0x1abcd, 12: 0x35, 14: 0x1234567, 23: 0x5c }).map((p) => p[1]);
  let flipsOk = true;
  for (let s = 0; s < 31; s++) for (let b = 0; b < 31; b++) {
    const f = base.slice(); f[s] ^= (1 << b);
    if (jsChecksum(f) === base[31]) flipsOk = false;
  }
  check(flipsOk, 'every one of the 961 single-bit flips in slots 0..30 changes the JS checksum');
  let badOk = true, badN = 0;
  for (let s = 0; s <= 31; s++) {
    // bit 31 of every slot is covered by the negative-slot rule (the checksum hashes bits 0..30); a spread of the other bits,
    // and every one of the 32 bits for three slots
    for (const b of ((s === 5 || s === 7 || s === 20) ? Array.from({ length: 32 }, (_, k) => k) : [0, 5, 15, 30, 31])) {
      const blk = base.slice(); blk[s] ^= (1 << b);
      S.start(INSTR, { saves: blk.map((v, i) => [i, v]) });
      const st = S.st(0);
      badN++;
      if (!(st.svstatus === 2 && st.notice > 0 && st.row === 0 && st.mode === 0)) { badOk = false; console.log('   flip slot ' + s + ' bit ' + b + ' -> status ' + st.svstatus); }
      S.play([[1, D], [1, 0], [1, A], [1, 0], [30, 0]]);
    }
  }
  check(badOk, 'a one-bit flip in slots 0..31 boots "NEW SAVE" (status BAD) without a trap, over ' + badN + ' flips');
  // an old (valid-magic, bad-checksum) block is replaced by the first event, not at boot
  S.start(INSTR, { saves: [[0, 0x524D4301], [1, 5], [31, 12345]] });
  s0 = S.st(0);
  check(s0.svstatus === 2 && S.slot(1) === 5 && S.slot(31) === 12345, 'a bad block is left untouched at boot');
  // the clamps: junk in every field of a block with a valid checksum comes back in range
  const junk = (v) => { const b = new Array(32).fill(v); b[0] = 0x524D4301; b[31] = 0; b[31] = jsChecksum(b); return b; };
  const expectClamp = (b) => {
    const o = b.slice(), cap = (i, c) => { if (o[i] < 0 || o[i] > c) o[i] = 0; };
    o[1] &= 0x7fffffff; if (o[1] & (1 << 20)) o[1] |= 1 << 19;
    if ((o[2] & 7) > 4) o[2] &= ~7;
    if (((o[2] >> 3) & 7) > 4) o[2] &= ~56;
    o[2] &= 0xffff; o[3] &= 0x3fffff; o[4] &= 0x0fffffff;
    cap(5, 359999); cap(6, 359999);
    for (let i = 7; i <= 10; i++) cap(i, 999999);
    o[11] &= 0x1ffff; if (((o[11] >> 12) & 31) > 24) o[11] = (o[11] & 0xfff) | (12 << 12);
    if ((o[12] & 15) > 8) o[12] = (o[12] & ~15) | 8;
    o[12] &= 0xff; o[13] &= 0xffff;
    for (let i = 14; i <= 17; i++) o[i] &= 0x3fffffff;
    o[18] = 0;
    if ((o[19] & 3) > 2) o[19] = (o[19] & ~3) | 2;
    o[19] &= 0x3f; cap(20, 999999); cap(21, 999999); o[22] = 0;
    if (((o[23] >> 4) & 7) > 4) o[23] &= 15;
    o[23] &= 0x7f;
    o[24] &= 15; o[25] &= 3; if (o[25] === 3 && ((o[1] >> 18) & 1) === 0) o[25] = 2; o[26] &= 0x7fffffff;      // the wing words: C keeps the four toast bits, D the two crack bits (three cracks are a win: progress bit 18), E its 31 bits
    for (let i = 27; i < 31; i++) o[i] = 0;
    return o.slice(0, 31);
  };
  let clampOk = true;
  for (const v of [0x7fffffff, 0x55555555, 0x2aaaaaaa, 123456789, 1000000, 1000001, 5]) {
    const blk = junk(v);
    S.start(INSTR, { saves: blk.map((x, i) => [i, x | 0]) });
    const st = S.st(0);
    const m = S.mirror(), want = expectClamp(blk);
    const inRange = m.every((x) => x >= 0 && x <= 2147483647);
    const same = want.slice(1).every((x, i) => m[i + 1] === x);
    if (!(st.svstatus === 0 && inRange && same)) { clampOk = false; console.log('   clamp ' + v + ' status ' + st.svstatus + ' mismatch at ' + want.findIndex((x, i) => i > 0 && m[i] !== x)); }
  }
  check(clampOk, 'every field is clamped on load: planted out-of-range values come back in range, as the layout says');
  // a negative slot (bit 31 set) is a bad save, whatever the checksum says: the cart only writes 0..2^31-1
  {
    const blk = junk(0); for (let i = 1; i < 31; i++) blk[i] = -1 - i; blk[31] = jsChecksum(blk);
    S.start(INSTR, { saves: blk.map((x, i) => [i, x | 0]) });
    const stn = S.st(0);
    const m = S.mirror();
    check(stn.svstatus === 2 && m.every((x) => x >= 0 && x <= 2147483647), 'negative planted slots boot BAD (NEW SAVE) and the mirror is a clean new save');
  }
  // the checksum of the cart equals the JS copy over random blocks (op 2 reads the mirror after the load clamp: use a clamp-stable block)
  {
    let seed = 7, same = true, bad1 = false;
    const rnd = () => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return seed; };
    for (let k = 0; k < 100; k++) {
      // every slot 1..30 varied inside its clamp range (slots 18, 22 and 24..30 clamp to 0, so they stay 0)
      const v = { 1: (() => { let p = rnd() & 0x7fffff; if (p & (1 << 20)) p |= 1 << 19; return p; })(), 2: (rnd() % 5) | ((rnd() % 5) << 3) | ((rnd() & 1023) << 6), 3: rnd() & 0x3fffff, 4: rnd() & 0x0fffffff, 5: rnd() % 360000, 6: rnd() % 360000,
        11: (rnd() & 0xfff) | ((rnd() % 25) << 12), 12: (rnd() & 0xf0) | (rnd() % 9), 13: rnd() & 0xffff, 19: (rnd() & 0x3c) | (rnd() % 3), 20: rnd() % 1000000, 21: rnd() % 1000000,
        23: (rnd() & 15) | ((rnd() % 5) << 4) };
      for (let i = 7; i <= 10; i++) v[i] = rnd() % 1000000;
      for (let i = 14; i <= 17; i++) v[i] = rnd() & 0x3fffffff;
      const blk = validBlock(v);
      S.start(INSTR, { saves: blk });
      S.st(0);
      const m = S.mirror();
      if (S.cartSum() !== jsChecksum(m)) same = false;
      if (!blk.slice(1, 31).every((p, i) => m[i + 1] === p[1])) { same = false; if (!bad1) { bad1 = true; console.log("   block moved at slot " + (blk.slice(1, 31).findIndex((p, i) => m[i + 1] !== p[1]) + 1)); } }   // the block is clamp-stable: nothing moved
    }
    check(same, 'the cart\'s checksum equals the JS copy over 100 random valid blocks (every slot 1..30 varied inside its clamp range)');
  }

  // ===================================================================================================================
  section('5. the input layer');
  // ===================================================================================================================
  S.start(INSTR);
  S.st(0);
  let s = S.st(L | R);
  check(s.dx === 0, 'opposite directions cancel (LEFT+RIGHT: dx ' + s.dx + ')');
  s = S.st(U | D); check(s.dy === 0, 'UP+DOWN cancels (dy ' + s.dy + ')');
  s = S.st(R | U); check(s.dx === 1 && s.dy === -1, 'a diagonal is two axes (dx ' + s.dx + ', dy ' + s.dy + ')');
  s = S.st(L); check(s.dx === -1, 'LEFT alone gives dx -1');
  // a press held across a mode change does not fire in the new mode
  S.start(INSTR);
  S.st(0);
  S.play([[1, A]]);                                     // NEW GAME confirmed: the curtain starts
  s = S.play([[60, A]]);                                // A stays down through the fade and well into the intro
  check(s.mode === 6 && s.scene === 0 && s.fade === 0, 'NEW GAME leads to the intro through the curtain');
  check(s.skip === 0 && s.scenet >= 20 && (s.arm & 16) === 0, 'A held across the mode change does not fire in the intro (armed bits ' + s.arm + ')');
  s = S.play([[1, 0], [1, A]]);
  check(s.skip === 1, 'after a release, A fires in the intro (the typing is finished)');
  S.play([[1, 0]]);
  // B wins over A on the same tick in a menu
  S.start(INSTR);
  S.st(0);
  s = S.play([[1, A | B], [1, 0]]);
  check(s.mode === 0 && s.fade === 0 && s.scr === 0, 'title: A and B together do nothing (B wins over A)');
  S.play([[1, D], [1, 0], [1, A], [1, 0]]);
  s = S.play([[1, A | B], [1, 0]]);
  check(s.scr === 0 && s.msgt === 0, 'options: A and B together go back (B wins)');
  // the repeat: a held direction steps once, again after 16 ticks, then every 8
  S.start(INSTR);
  S.st(0);
  S.play([[1, D], [1, 0], [1, A], [1, 0]]);   // OPTIONS
  const v0 = S.st(0).vol;
  s = S.play([[41, L]]);
  check(s.vol === v0 - 5, 'a held direction repeats at ticks 1, 16, 24, 32 and 40: 5 steps (volume ' + v0 + ' -> ' + s.vol + ')');

  // a press on the last fade tick, or the first tick after it, is not lost (FADE-DROPPED-PRESS): the fade keeps collecting arms
  for (const gap of [23, 24, 25]) {   // the tap lands on tick 26 (the last fade tick), 27 and 28
    S.start(INSTR);
    S.st(0);
    S.play([[1, A], [1, 0]]);                           // NEW GAME on tick 2; tick 3 idle
    const sb = S.play([[gap - 1, 0]]);
    const sa = S.play([[1, A], [1, 0]]);
    check(sa.skip === 1 && sa.mode === 6, 'a fresh A tap on tick ' + (gap + 3) + ' after NEW GAME (fade ' + sb.fade + ' before it) registers in the intro (skip ' + sa.skip + ')');
  }
  // the erase prompt: the toggle and the confirm are exclusive in a tick, and the confirm answers what the last frame showed
  {
    const prog = validBlock({ 1: (1 << 10) | 0x35, 5: 1234, 7: 4242, 23: 9 });
    S.start(INSTR, { saves: prog });
    S.st(0);
    s = S.play([[1, U], [1, 0], [1, A], [1, 0]]);
    check(s.scr === 3 && s.erase === 0, 'the START OVER? prompt is up on NO');
    s = S.play([[1, D | A]]);
    check(s.fade === 0 && s.scr === 0 && s.erase === 0, 'DOWN and A together on the prompt confirm NO (what the frame showed), they do not flip it and erase (scr ' + s.scr + ', erase ' + s.erase + ', fade ' + s.fade + ')');
    s = S.play([[1, 0], [40, 0], [1, ST], [1, 0], [10, 0]]);
    check(S.slot(5) === 1234 && S.slot(7) === 4242, 'the save is intact after that tap');
    // a held DOWN repeats the toggle on tick 1, 16, 24 of the hold; A on a repeat tick answers the frame before
    S.start(INSTR, { saves: prog });
    S.st(0);
    S.play([[1, U], [1, 0], [1, A], [1, 0]]);
    let shown = 0, confirmed = null;
    for (let i = 1; i <= 24; i++) {
      const prev = S.st(D | (i === 24 ? A : 0));
      if (i === 23) shown = prev.erase;
      if (i === 24) confirmed = prev;
    }
    check(confirmed.fade === 0 || shown === 1, 'A on a repeat tick of a held DOWN confirms what the frame before showed (shown ' + shown + ', fade ' + confirmed.fade + ', scr ' + confirmed.scr + ')');
  }

  // ===================================================================================================================
  section('6. the title and its menus by masks; the scoreboard path (LIST-1)');
  // ===================================================================================================================
  // NEW GAME -> intro -> START skips -> the Castle -> the title; the save is written when the intro ends
  S.start(INSTR);
  S.st(0);
  S.play([[1, A], [1, 0]]);
  s = S.play([[13, 0]]);
  check(s.mode === 6 && s.scene === 0, 'NEW GAME: the intro is up within 14 ticks');
  check(S.slots().every((v) => v === 0), 'the intro itself writes nothing');
  const sc0 = S.st(0).scenet;
  s = S.play([[39, 0]]);
  check(s.scenet === sc0 + 39 && s.skip === 0, 'the intro types out');
  s = S.play([[1, ST], [1, 0]]);
  s = S.play([[30, 0]]);
  check(s.mode === 1 && s.room === 0 && s.fade === 0 && (S.slot(1) & (1 << 10)) !== 0 && S.slot(0) === 0x524D4301, 'START skips the intro: the intro-seen bit is saved and the way on is the hub, in G0 (mode ' + s.mode + ', room ' + s.room + ')');
  // the pause menu: START, two DOWN to QUIT TO TITLE, A: the title again, with CONTINUE
  s = S.play([[40, 0], [1, ST], [1, 0], [1, D], [1, 0], [1, D], [1, 0], [1, A], [1, 0], [30, 0]]);
  check(s.mode === 0 && s.scr === 0 && s.row === 1, 'QUIT TO TITLE leaves the hub for the title, now with CONTINUE (row ' + s.row + ')');
  // CONTINUE
  s = S.play([[1, A], [1, 0], [30, 0]]);
  check(s.mode === 1 && s.room === 0 && s.hp === 3 && s.maxhp === 3, 'CONTINUE leads to the hub: Romi wakes in G0 with three hearts (the first lantern is not yet visited)');
  // typing to the end, A twice
  S.start(INSTR);
  S.st(0);
  S.play([[1, A], [1, 0], [14, 0]]);
  S.play([[2 * 301 + 30, 0]]);
  s = S.play([[1, A], [1, 0], [30, 0]]);
  check(s.mode === 1 && s.room === 0, 'the intro, typed to its end, A moves on to the hub');
  // NEW GAME over a save with progress asks first; the default is NO
  S.start(INSTR, { saves: validBlock({ 1: 1 << 10, 5: 1234, 23: 9 }) });
  S.st(0);
  s = S.play([[1, U], [1, 0], [1, A], [1, 0]]);
  check(s.scr === 3 && s.erase === 0, 'NEW GAME over a save asks "START OVER?" and the default is NO');
  s = S.play([[1, A], [1, 0]]);
  check(s.scr === 0 && S.slot(5) === 1234, 'NO keeps the save');
  // YES needs a hold: DOWN shows YES, a tap of A does nothing, A held alone for 90 ticks starts the intro
  S.play([[1, A], [1, 0], [1, D], [1, 0]]);
  check(S.st(0).erase === 1, 'DOWN shows YES');
  s = S.play([[1, A], [1, 0], [5, 0]]);
  check(s.scr === 3 && s.mode === 0 && s.ehold === 0, 'a tap of A on YES does nothing (the hold resets)');
  s = S.play([[1, ST], [1, 0], [5, 0]]);
  check(s.scr === 3 && s.mode === 0 && s.erase === 1, 'START on YES does nothing');
  s = S.play([[89, A]]);
  check(s.scr === 3 && s.mode === 0 && s.ehold === 89 && s.fade === 0, 'A held alone for 89 ticks has not confirmed yet (hold ' + s.ehold + ', fade ' + s.fade + ')');
  s = S.play([[1, A], [1, 0], [26, 0]]);
  check(s.mode === 6 && S.slot(5) === 1234 && S.slot(23) === 9, 'YES held for 90 ticks starts the intro; the old save stays until the intro ends');
  S.play([[1, ST], [1, 0], [30, 0]]);
  check(S.slot(5) === 0 && S.slot(23) === 9 && (S.slot(1) & (1 << 10)) !== 0, 'the new game wipes the progress and keeps the music volume');
  // OPTIONS: volume persists across a boot
  S.start(INSTR);
  S.st(0);
  S.play([[1, D], [1, 0], [1, A], [1, 0], [1, L], [1, 0], [1, L], [1, 0], [1, L], [1, 0], [1, B], [1, 0]]);
  check(S.slot(23) === 9, 'OPTIONS: volume 9 saved on leaving');
  s = S.play([[0, 0]]);
  S.start(INSTR, { saves: S.slots().map((v, i) => [i, v]) });
  check(S.st(0).vol === 9, 'the volume survives a reboot');
  // no WING SELECT (game 1 of the series, plan 16): three rows on a fresh title, four with CONTINUE; DOWN wraps after SCORES
  S.start(INSTR);
  S.st(0);
  s = S.play([[1, D], [1, 0], [1, D], [1, 0], [1, D], [1, 0]]);
  check(s.row === 0 && s.scr === 0, 'a fresh title has three rows: DOWN three times wraps to NEW GAME (row ' + s.row + ')');
  S.start(INSTR, { saves: validBlock({ 1: 1 << 10 }) });
  S.st(0);
  s = S.play([[1, D], [1, 0], [1, D], [1, 0], [1, D], [1, 0]]);
  check(s.row === 0 && s.scr === 0, 'with CONTINUE the title has four rows: DOWN three times from CONTINUE wraps to NEW GAME (row ' + s.row + ')');

  // the scoreboard path, exactly as leaderboard_test.cjs:449-467 runs it for every cart in arcadeCarts
  const M = Rl.M;
  const mkt = CartMarket.create({ M, fetchFn: () => Promise.reject(new Error('offline')), baseUrl: 'http://127.0.0.1:9/api/v1' });
  Rl.start(cartSrc, { lim: LIM });
  check(mkt.setActiveCart('romis_castle', '', 100) === true && M._ec_lb_available() === 1, 'the cart can be linked to the leaderboards (lb_available 1)');
  M._ec_lb_take_request();
  Rl.tick(0);
  Rl.tick(128);
  check(M._ec_lb_take_request() === 1, 'SELECT on tick 2 of a cold boot queues a fetch');
  check(M.UTF8ToString(M._ec_lb_req_board_ptr(), M._ec_lb_req_board_len()) === 'main', 'the fetch is for the main board');
  M._ec_lb_clear_entries();
  const tp = M._ec_market_buffer(16); M.HEAPU8.set(Buffer.from('ACE\0'), tp);
  M._ec_lb_add_entry(1, tp, 25000); M._ec_lb_set_status(2);
  check(Rl.tick(0) !== null && Rl.tick(0) !== null, 'a live entry draws the board without a trap');
  const fbOpen = Buffer.from(Rl.fb());
  Rl.tick(32); Rl.tick(0);
  check(!Buffer.from(Rl.fb()).equals(fbOpen), 'B closes the board (the frame changes)');
  // the same path on the instrumented cart reads the board state
  const mktS = CartMarket.create({ M: S.M, fetchFn: () => Promise.reject(new Error('offline')), baseUrl: 'http://127.0.0.1:9/api/v1' });
  // boards by screen: SCORES and SELECT on the title are main (no other board is reachable: game 1 of the series has one board)
  const boardOf = () => { const r = S.M._ec_lb_take_request(); return r === 1 ? S.M.UTF8ToString(S.M._ec_lb_req_board_ptr(), S.M._ec_lb_req_board_len()) : ('req' + r); };
  const wantBoards = [];
  S.start(INSTR);
  mktS.setActiveCart('romis_castle', '', 100);
  S.st(0);
  s = S.play([[1, SE], [1, 0]]);
  wantBoards.push(boardOf());
  check(s.lbopen === 1, 'SELECT opens the board');
  S.M._ec_lb_set_status(2);
  s = S.play([[1, B], [1, 0]]);
  check(s.lbopen === 0, 'B closes it');
  check(JSON.stringify(wantBoards) === JSON.stringify(['main']), 'the boards asked for: ' + wantBoards.join(', '));
  S.play([[1, D], [1, 0], [1, D], [1, 0], [1, A], [1, 0]]);   // SCORES from the title (the third row)
  check(boardOf() === 'main', 'the SCORES row opens main');
  // a submit goes to the board that was open: op 3 opens the scoreboard with a score on the wall board
  S.start(INSTR);
  mktS.setActiveCart('romis_castle', '', 100);
  S.st(0);
  S.setSlot(54, 3); S.setSlot(55, 4321); S.setSlot(56, 2); S.tick(0); S.setSlot(54, 0); S.setSlot(55, 0); S.setSlot(56, 0);
  S.M._ec_lb_take_request();
  S.M._ec_lb_set_status(2);
  S.play([[12, 0], [1, A], [1, 0]]);
  const sub = S.M._ec_lb_take_request();
  check(sub === 2 && S.M.UTF8ToString(S.M._ec_lb_req_board_ptr(), S.M._ec_lb_req_board_len()) === 'wall' && S.M._ec_lb_req_score() === 4321, 'a submit from the open scoreboard goes to its own board with its score (type ' + sub + ')');

  // A8: the backend keeps one board per name, several per cart
  {
    const store = LB.createLeaderboardStore({});
    const names = ['main', 'keys', 'wall', 'flight'];
    names.forEach((b, i) => { const r = store.submitScore('10.0.0.' + (i + 1), 'romis_castle', { tag: 'ROMI', board: b, score: 100 * (i + 1) }); check(r.ok, 'the store accepts a submit to board ' + b); });
    names.forEach((b, i) => { const e = store.getEntries('romis_castle', b, 10); check(e.length === 1 && e[0].score === 100 * (i + 1), 'board ' + b + ' keeps its own entries'); });
    check(LB.isValidLeaderboardSlug('romis_castle'), 'romis_castle is a valid leaderboard slug');
  }

  // text never lands on other text or art (UI-OVERLAPS): counted in the framebuffer, palette indexes
  {
    const C = cartConsts().env;
    const px = (rect, cols) => { const f = S.fb(); let n = 0; for (let y = rect[1]; y < rect[1] + rect[3]; y++) for (let x = rect[0]; x < rect[0] + rect[2]; x++) if (cols.indexOf(f[y * 160 + x]) >= 0) n++; return n; };
    // 1. NEW SAVE takes the subtitle's line: with the notice up the subtitle (FOG) is gone from its rows and AMBER glyphs are there
    S.start(INSTR, { saves: [[0, 0x524D4301], [1, 5], [31, 12345]] });
    S.st(0);
    const band = [40, 61, 80, 9];
    const withNotice = { amber: px(band, [C.AMBER]), fog: px(band, [C.FOG]) };
    S.start(INSTR);
    S.st(0);
    const plain = { amber: px(band, [C.AMBER]), fog: px(band, [C.FOG]) };
    check(withNotice.amber >= 20 && withNotice.fog <= plain.fog - 20 && plain.amber === 0, 'NEW SAVE and the subtitle do not share pixels: the notice shows amber ' + withNotice.amber + ' and FOG ' + withNotice.fog + ' against the subtitle\'s FOG ' + plain.fog);
    // 2. the SEL: SCORES hint is gone (SCORES is a row): nothing is drawn under the panel, with three rows or four
    S.start(INSTR);
    S.st(0);
    const under3 = px([36, 137, 88, 6], [C.STEEL]);
    S.start(INSTR, { saves: validBlock({ 1: 1 << 10 }) });
    S.st(0);
    check(under3 === 0 && px([36, 137, 88, 6], [C.STEEL]) === 0, 'nothing is drawn under the title panel, with three rows or four (the hint is gone)');
    // 4. the intro: no star pixel between the glyphs of the typed text
    S.start(INSTR);
    S.st(0);
    S.play([[1, A], [1, 0], [40, 0], [1, A], [1, 0]]);
    const sI = S.st(0);
    check(sI.mode === 6 && sI.skip === 1 && px([8, 10, 150, 84], [C.FOG, C.MIST, C.SPARK]) === 0 && px([8, 10, 150, 84], [C.FROST]) > 500, 'the intro text has no star pixel between its glyphs');
    // 5. Romi sleeps on frame 13 while the intro types and wakes on its last line
    {
      const patch = () => { const f = S.fb(), o = []; for (let y = 108; y < 120; y++) for (let x = 64; x < 76; x++) o.push(f[y * 160 + x]); return o.join(','); };
      S.start(INSTR);
      S.st(0);
      S.play([[1, A], [1, 0], [40, 0]]);
      const asleep = patch();
      S.play([[100, 0]]);
      check(patch() === asleep, 'Romi sleeps through the first lines of the intro (the rest frame)');
      S.play([[2 * 301 + 20, 0]]);
      const awake1 = patch();
      S.play([[12, 0]]);
      check(awake1 !== asleep && patch() !== awake1, 'Romi wakes on the last line of the intro (the picture changes, and breathes)');
    }
    // 5b. A that finishes the typing wakes Romi too: all nine lines are on screen, so the last line has started
    {
      const patch = () => { const f = S.fb(), o = []; for (let y = 108; y < 120; y++) for (let x = 64; x < 76; x++) o.push(f[y * 160 + x]); return o.join(','); };
      S.start(INSTR);
      S.st(0);
      S.play([[1, A], [1, 0], [40, 0]]);
      const asleep = patch();
      S.play([[1, A], [1, 0], [10, 0]]);
      const sk = S.st(0);
      const awake2 = patch();
      S.play([[12, 0]]);
      check(sk.skip === 1 && sk.scenet < 200 && awake2 !== asleep && patch() !== awake2, 'A that finishes the typing wakes Romi at once (scene tick ' + sk.scenet + ': the picture changes, and breathes)');
    }
    // 6. the erase prompt on YES: the label HOLD A is under the bar, never on it (text over art), with the bar empty and half full
    {
      S.start(INSTR, { saves: validBlock({ 1: 1 << 10, 6: 1234 }) });
      S.st(0);
      S.play([[1, U], [1, 0], [1, A], [1, 0], [1, D], [1, 0]]);
      check(px([40, 96, 80, 4], [C.STEEL]) === 0 && px([60, 102, 40, 7], [C.STEEL]) > 10, 'HOLD A is drawn below the fill bar (no label pixel on the bar, label glyphs present)');
      S.play([[60, A]]);
      check(px([40, 96, 80, 4], [C.STEEL]) === 0 && px([60, 102, 40, 7], [C.STEEL]) > 10, 'HOLD A is still below the bar with the bar two thirds full');
    }
  }

  // ===================================================================================================================
  section('7. the A11 view probe, the build-cost numbers and hot reload');
  // ===================================================================================================================
  {
    const probe = fs.readFileSync(path.join(BOTS_DIR, 'view_probe.ember'), 'utf8');
    const P = new Sess(await factory());
    P.clearSaves(); P.M._ec_set_limits(50000000, 50000000, 256); P.M._ec_log_clear();
    const r = P.load(probe, 1);
    check(r.rc === 0 && r.diag.trim() === '', 'the view probe (i16, u8, i32, i64 views over a global and a const table, two calls down) compiles with zero warnings (rc ' + r.rc + ', diag "' + r.diag.trim() + '")');
    P.M._ec_log_clear();
    const rc = P.M._ec_tick(0);
    const log = P.M.UTF8ToString(P.M._ec_log_ptr(), P.M._ec_log_len()).split('\n').filter((x) => x);
    check(rc === 0 && log.length === 1 && log[0] === '39999821188', 'the view probe runs and its sum is right (' + log.join('|') + ')');
  }
  {
    const t1 = Date.now();
    Rl.start(cartSrc, { lim: LIM });
    const loadMs = Date.now() - t1;
    console.log('   load (compile) ' + loadMs + ' ms, @entry ' + Rl.entryUnits + ' units');
    check(Rl.entryUnits <= 2000000, '@entry at most 2,000,000 units (' + Rl.entryUnits + ')');
    Rl.start(cartSrc, { lim: LIM, saves: validBlock({ 1: 1 << 10, 23: 9 }) });
    for (let i = 0; i < 5; i++) Rl.tick(0);
    const rl = Rl.load(cartSrc, 0);
    check(rl.rc === 1 && rl.diag.trim() === '', 'a hot swap of the same source is PRESERVED (rc ' + rl.rc + ')');
    for (let i = 0; i < 5; i++) Rl.tick(0);
    // the state carries over a hot swap on the instrumented cart: the title row, the open options and the tick clock continue
    S.start(INSTR, { saves: validBlock({ 1: 1 << 10, 23: 9 }) });
    S.play([[2, 0], [1, D], [1, 0], [1, A], [1, 0]]);     // OPTIONS, the row under CONTINUE
    const pre = S.st(0);
    const hs = S.load(INSTR, 0);
    const post = S.st(0);
    check(hs.rc === 1 && post.scr === pre.scr && post.optrow === pre.optrow && post.t === pre.t + 1 && post.vol === 9, 'after a hot swap the options screen and the clock continue (scr ' + post.scr + ', t ' + pre.t + ' -> ' + post.t + ')');
  }

  // ===================================================================================================================
  section('8. the input-layer mash runs and the hardware-legal mash family, from the title');
  // ===================================================================================================================
  const saveValid = (sess) => {
    const sl = sess.slots();
    if (sl.slice(0, 32).every((v) => v === 0)) return true;
    return sl[0] === 0x524D4301 && sl[31] === jsChecksum(sl) && sl.slice(0, 32).every((v) => v >= 0) && sl.slice(32, 54).every((v) => v === 0) && sl.slice(54).every((v, i) => i + 54 >= 58 || v === 0);
  };
  const MASH = FULL ? 20000 : 5000;
  Rl.units = [];
  const mashRun = (name, maskAt) => {
    Rl.start(cartSrc, { lim: LIM });
    let trapped = null;
    try { for (let i = 0; i < MASH; i++) Rl.tick(maskAt(i)); } catch (e) { trapped = e.message; }
    check(trapped === null && Rl.other.length === 0, 'input-layer mash ' + name + ': no trap and no log line' + (trapped ? ' (' + trapped + ')' : ''));
    check(saveValid(Rl), 'input-layer mash ' + name + ': the save is valid');
    check((Rl.slot(1) & 15) === 0, 'input-layer mash ' + name + ': no ability was obtained');
  };
  mashRun('all 8 toggled every tick', (i) => (i & 1 ? 255 : 0));
  mashRun('all 8 held', () => 255);
  mashRun('all but START and SELECT toggled', (i) => (i & 1 ? 63 : 0));
  mashRun('all but START and SELECT held', () => 63);

  // the hardware-legal family: one horizontal and one vertical bit at most, any of A and B, never START or SELECT
  const DIRS = { none: 0, R, L, U, D, UR: U | R, UL: U | L, DR: D | R, DL: D | L };
  const LEGAL_LEN = FULL ? 4000 : 500;
  // a save with progress: the intro seen, a plant of fields a wipe would zero (the CONTINUE row and the erase prompt are then reachable)
  const PROGRESS = validBlock({ 1: (1 << 10) | 0x35, 6: 1234, 7: 4242, 23: 9 });
  const legalStats = { runs: 0, never: 0, wiped: 0, earliest: -1, earliestName: '', farthest: 0, closest: 1e9, hubTicks: 0, deaths: 0, eholdMax: 0, minFeet: 1e9 };
  const ARCH_X = 128;   // the sealed arch of H0: the nearest thing to a shrine until step 2a
  const legalMasks = [];
  // pre: false = a cold title, true = a save with progress (the title opens on CONTINUE), 'prompt' = a save with progress and the START OVER? prompt up on YES
  const legalRun = (name, maskAt, pre) => {
    S.start(INSTR, pre ? { saves: PROGRESS } : {});
    let trapped = null, lost = -1, last = null;
    const masks = [];
    try {
      if (pre === 'prompt') {
        S.st(0); S.play([[1, U], [1, 0], [1, A], [1, 0], [1, D], [1, 0]]);
        if (S.st(0).erase !== 1) throw new Error('the prompt is not on YES');
      }
      for (let i = 0; i < LEGAL_LEN; i++) {
        const m = maskAt(i); masks.push(m);
        last = S.st(m);
        if (pre && last.ehold > legalStats.eholdMax) legalStats.eholdMax = last.ehold;
        if (last.mode === 1) {
          legalStats.hubTicks++;
          if (last.room === 1 && last.ground === 1 && last.y / 256 + 10 < legalStats.minFeet) { legalStats.minFeet = last.y / 256 + 10; legalStats.minFeetRun = name + (pre ? (pre === 'prompt' ? ' from the prompt' : ' from CONTINUE') : ' from the title') + ' at tick ' + i; }
          if (last.room > legalStats.farthest) legalStats.farthest = last.room;
          if (last.room === 3) legalStats.closest = Math.min(legalStats.closest, Math.abs(last.x / 256 - ARCH_X));
        }
        if (pre && lost < 0 && (S.slot(6) !== 1234 || S.slot(7) !== 4242)) lost = i + 1;
      }
    } catch (e) { trapped = e.message; }
    check(trapped === null && S.other.length === 0, 'legal mash ' + name + ': no trap and no log line' + (trapped ? ' (' + trapped + ')' : ''));
    if (!pre) {
      check(saveValid(S) && (S.slot(1) & 15) === 0, 'legal mash ' + name + ': the save is valid and no ability is obtained');
    } else {
      check(saveValid(S) && ((S.slot(1) & 15) & ~5) === 0, 'legal mash from a save with progress ' + name + ': the save is valid and no ability is gained');
      legalStats.runs++;
      if (lost >= 0) { legalStats.wiped++; if (legalStats.earliest < 0 || lost < legalStats.earliest) { legalStats.earliest = lost; legalStats.earliestName = name + (pre === 'prompt' ? ' from the prompt' : ''); } }
      else legalStats.never++;
    }
    if (legalMasks.length < 24 && legalStats.runs % 6 === 1) legalMasks.push({ name, masks, pre });
  };
  const family = (pre) => {
    Object.keys(DIRS).forEach((dn) => legalRun('held ' + dn, () => DIRS[dn], pre));
    const periods = [2, 4, 8, 16];
    const toggleDirs = FULL ? Object.keys(DIRS) : ['none', 'R', 'L', 'UR'];
    periods.forEach((P) => {
      if (!FULL && P !== 2 && P !== 8) return;
      toggleDirs.forEach((dn) => legalRun('A+B toggled at period ' + P + ' with ' + dn, (i) => DIRS[dn] | (((i % P) < P / 2) ? (A | B) : 0), pre));
    });
    // A alone and B alone toggled (B wins over A, so A+B above can never confirm anything: these two can), and A and B alternating
    [2, 8].forEach((P) => {
      legalRun('A only toggled at period ' + P, (i) => ((i % P) < P / 2 ? A : 0), pre);
      legalRun('B only toggled at period ' + P, (i) => ((i % P) < P / 2 ? B : 0), pre);
      legalRun('A then B alternating at period ' + P, (i) => ((i % P) < P / 2 ? A : B), pre);
      legalRun('A toggled with DOWN held at period ' + P, (i) => D | ((i % P) < P / 2 ? A : 0), pre);
    });
    [4, 15, 60].forEach((N) => {
      for (let seed = 1; seed <= (FULL ? 16 : 4); seed++) {
        let x = seed * 7919 + N, cur = 0;
        const next = () => { x = (x * 1103515245 + 12345) & 0x7fffffff; return x >> 8; };
        legalRun('walker N=' + N + ' seed ' + seed, (i) => {
          if (i % N === 0) { const h = [0, L, R][next() % 3], v = [0, U, D][next() % 3]; cur = h | v | (next() & 3 ? (next() & 3) << 4 : 0); }
          return cur;
        }, pre);
      }
    });
  };
  family(false);
  family(true);
  family('prompt');
  // G1's two east doors (feet 40 and 120): a hardware-legal mash from the title never gets as far as G1 (G0's hedge stops it), so the family also starts there: the held
  // directions and the walkers, from a save with progress, placed at each door by the harness. This is a measurement of how far luck carries a player who has already beaten
  // the hedge, not a claim about the opening: it is reported per door, and the checks (no trap, a valid save, no ability, no wipe) are on every run.
  const doorStats = {};
  {
    const g1Run = (name, maskAt, feet) => {
      const ds = doorStats[feet] || (doorStats[feet] = { runs: 0, top: 0, h0: 0, minFeet: 1e9, tops: [] });
      S.start(INSTR, { saves: PROGRESS });
      S.st(0); S.st(A); S.st(0); for (let i = 0; i < 40; i++) S.st(0);
      let last = S.tp(1, 150, feet), trapped = null, top = false, h0 = false;
      try {
        for (let i = 0; i < LEGAL_LEN; i++) {
          last = S.st(maskAt(i));
          if (last.mode !== 1) break;
          if (last.room === 1 && last.ground === 1 && last.y / 256 + 10 < ds.minFeet) ds.minFeet = last.y / 256 + 10;
          if (last.room === 1 && last.ground === 1 && last.y / 256 + 10 <= 16) top = true;
          if (last.room === 3) h0 = true;
        }
      } catch (e) { trapped = e.message; }
      ds.runs++; if (top) { ds.top++; if (ds.tops.length < 3) ds.tops.push(name); } if (h0) ds.h0++;
      check(trapped === null && saveValid(S) && (S.slot(1) & 15 & ~5) === 0 && S.slot(6) === 1234 && S.other.length === 0, 'legal mash ' + name + ' from the G1 door at feet ' + feet + ': no trap, a valid save, no ability gained, nothing wiped');
    };
    for (const feet of [40, 120]) {
      Object.keys(DIRS).forEach((dn) => g1Run('held ' + dn, () => DIRS[dn], feet));
      [4, 15, 60].forEach((N) => {
        for (let seed = 1; seed <= (FULL ? 16 : 4); seed++) {
          let x = seed * 7919 + N, cur = 0;
          const next = () => { x = (x * 1103515245 + 12345) & 0x7fffffff; return x >> 8; };
          g1Run('walker N=' + N + ' seed ' + seed, (i) => {
            if (i % N === 0) { const h = [0, L, R][next() % 3], v = [0, U, D][next() % 3]; cur = h | v | (next() & 3 ? (next() & 3) << 4 : 0); }
            return cur;
          }, feet);
        }
      });
    }
    for (const feet of [40, 120]) {
      const ds = doorStats[feet];
      console.log('   mash from the G1 door at feet ' + feet + ': ' + ds.runs + ' runs of ' + LEGAL_LEN + ' ticks, ' + ds.top + ' stand on the plank under the ceiling gap (feet 16)' + (ds.top ? ' (' + ds.tops.join(', ') + ')' : '') + ', ' + ds.h0 + ' reach the Foyer, highest standing feet y ' + ds.minFeet.toFixed(0));
    }
  }
  console.log('   save margin (a hardware-legal mash from a save with progress, ' + LEGAL_LEN + ' ticks, from the title and from the START OVER? prompt on YES): ' + legalStats.runs + ' runs, progress kept in ' + legalStats.never + ', lost in ' + legalStats.wiped +
    (legalStats.wiped ? ', earliest at tick ' + legalStats.earliest + ' (' + legalStats.earliestName + ')' : ''));
  check(legalStats.wiped === 0, 'the erase prompt needs a deliberate hold: 0 wipes across the whole mash family (' + legalStats.runs + ' runs, ' + legalStats.wiped + ' wiped' + (legalStats.wiped ? ', first ' + legalStats.earliestName : '') + ')');
  // the near-miss pair: A alone toggled with a half period of 89 ticks (period 178) holds 89 of the 90 ticks and confirms nothing; a half period of 90 (period 180) confirms
  {
    const holdRun = (P) => {
      S.start(INSTR, { saves: PROGRESS });
      S.st(0); S.play([[1, U], [1, 0], [1, A], [1, 0], [1, D], [1, 0]]);
      let top = 0, wiped = false;
      for (let i = 0; i < 400; i++) { const st = S.st((i % P) < P / 2 ? A : 0); top = Math.max(top, st.ehold); if (S.slot(6) !== 1234) { wiped = true; break; } }
      return { top, wiped };
    };
    const n178 = holdRun(178), n180 = holdRun(180);
    check(n178.top === 89 && !n178.wiped && n180.wiped, 'the erase hold near miss: A held 89 ticks (period 178) reaches ' + n178.top + ' of 90 and wipes nothing; held 90 (period 180) confirms (wiped ' + n180.wiped + ')');
  }
  check(legalStats.farthest < 3, 'no mash reaches the Foyer: the farthest room index reached is ' + legalStats.farthest + ' (G1 at most)');
  // G1's rungs stand at feet y 120 (the culvert floor), 64 (the roof), 48, 40 (the upper door) and 16 (the plank under the ceiling gap): a mash must never stand on the top rung. The runs
  // that start at G1's two east doors (above) are what reach G1 at all; the check reports who holds the highest rung
  check(legalStats.minFeet > 16, 'no mash stands on the top rung of G1 (one jump under the ceiling gap): the highest standing feet y in G1 is ' + (legalStats.minFeet < 1e9 ? legalStats.minFeet.toFixed(1) : 'none') + ' (rungs 120, 64, 48, 40, 16; lower is higher; the highest is ' + (legalStats.minFeetRun || 'none') + ')');
  // the same family never reaches G1 at all (default mode, measured: the farthest room index is 0, G0), so the check above passes on 'none': pin that, so a mash that gets out of G0 is a failure
  // here and the check above starts to measure
  if (!FULL) check(legalStats.farthest === 0 && legalStats.minFeet === 1e9, 'no mash from the title, CONTINUE or the START OVER? prompt leaves G0 (farthest room index ' + legalStats.farthest + ', G1 standing feet y ' + (legalStats.minFeet < 1e9 ? legalStats.minFeet.toFixed(1) : 'none') + ')');
  // the runs placed at G1's two east doors (measured, default mode: 21 runs each; from feet 40 and from feet 120 none stands on the plank under the ceiling gap or reaches the Foyer)
  if (!FULL) check(doorStats[40].runs === 21 && doorStats[40].top === 0 && doorStats[40].h0 === 0 && doorStats[120].runs === 21 && doorStats[120].top === 0 && doorStats[120].h0 === 0,
    'mash from the G1 doors, measured: feet 40 ' + doorStats[40].top + ' of ' + doorStats[40].runs + ' stand on the top plank and ' + doorStats[40].h0 + ' reach the Foyer (pinned 0 and 0); feet 120 ' + doorStats[120].top + ' of ' + doorStats[120].runs + ' and ' + doorStats[120].h0 + ' (pinned 0 and 0)');
  console.log('   erase hold: the family\'s longest hold was ' + legalStats.eholdMax + ' of 90 ticks (the confirm needs 90 with no other button)');
  console.log('   margins: ' + legalStats.hubTicks + ' mash ticks spent in the Castle; the farthest room index reached is ' + legalStats.farthest + ' (0 G0, 1 G1, 3 H0); the closest approach to the sealed arch of H0 is ' + (legalStats.closest < 1e9 ? legalStats.closest.toFixed(1) + ' px' : 'never in H0') + '; the dump peaked at ' + S.dumpMax + ' bytes (bound 512)');

  // ===================================================================================================================
  section('8b. the Castle: physics, rooms, hazards, the sparkle, the lantern, death, the pause menu and the map');
  // ===================================================================================================================
  const { makeWalk } = require('./romis_castle_bots/hub_walk.cjs');
  const replays = legalMasks.map((m) => ({ name: 'mash ' + m.name, masks: m.masks, saves: m.pre ? PROGRESS : null, prompt: m.pre === 'prompt' }));
  const SAVE0 = validBlock({ 1: 1 << 10 });
  // CONTINUE from a save with progress: Romi in the hub with the curtain open
  const hubStart = (saves, opts) => {
    S.start(INSTR, Object.assign({ saves: saves || SAVE0 }, opts || {}));
    const W = makeWalk(S);
    W.step(0); W.step(A); W.step(0);
    W.wait(30);
    return W;
  };
  const px = (W) => W.s.x / 256, py = (W) => W.s.y / 256;
  const HEDGE_X = 111;   // the takeoff x of the route bot (the middle of the hedge's window)
  let physics = {};
  {
    const W = hubStart();
    check(W.s.mode === 1 && W.s.room === 0 && W.s.fade === 0 && W.s.ground === 1 && W.s.hp === 3 && W.s.maxhp === 3, 'CONTINUE: Romi is standing in G0 with three hearts');
    check(px(W) === 144 && py(W) === 62 && W.s.face === 1, 'Romi wakes on the terrace at the east end of G0, standing, facing west (' + px(W) + ', ' + py(W) + ')');
    // run: 8 ticks to top speed, 7 to stop (plan 2.3)
    const vxs = []; for (let i = 0; i < 9; i++) vxs.push(W.step(L).vx);
    check(vxs[7] === -320 && vxs[6] === -280 && vxs[8] === -320, 'run: ACC_G 40 reaches VX_MAX 320 on the 8th tick (' + vxs.join(',') + ')');
    let n = 0; while (W.s.vx !== 0 && n < 20) { W.step(0); n++; }
    check(n === 7, 'friction FRIC_G 48 stops from top speed in 7 ticks (' + n + ')');
    // the full jump apex is 30.2 px (3.8 tiles); a tap hop is much lower
    W.wait(4);
    const full = W.jumpUp(0, 0);
    check(Math.abs(full - 30.19) < 0.1, 'a full jump (A held) rises 30.2 px (' + full.toFixed(2) + ')');
    W.wait(4);
    const yTake = py(W);   // the terrace, feet 72 (y 62)
    let tap = 0; W.step(A); for (let i = 0; i < 40; i++) { W.step(0); tap = Math.max(tap, yTake - py(W)); if (W.s.ground && i > 2) break; }
    check(tap > 11 && tap < 15, 'a tap hop (A released at once) rises ' + tap.toFixed(2) + ' px, nowhere near the 3 tiles of a jump-only ledge (plan 2.3 says 12.5: the press tick here still applies the rising gravity)');
    physics = { full, tap };
    // the jump buffer: A pressed 5 ticks before landing jumps on landing; 8 ticks before it does not
    W.wait(4); W.step(A);
    let air = 1; while (!(W.s.ground && air > 3) && air < 80) { W.step(0); air++; }   // ticks from the tap to landing
    for (const [early, want] of [[5, true], [6, true], [7, false], [8, false]]) {
      W.wait(4); W.step(A);
      for (let i = 1; i < air - early; i++) W.step(0);
      W.step(A);   // the early press
      let jumped = false;
      for (let i = 0; i < early + 4; i++) { W.step(0); if (W.s.ground === 0 && W.s.vy < -300) { jumped = true; break; } }
      check(jumped === want, 'jump buffer (6 ticks): an A press ' + early + ' ticks before landing ' + (want ? 'jumps on landing' : 'does not jump') + ' (jumped ' + jumped + ')');
      W.until((s) => s.ground === 1, 0, 80);
    }
    console.log('   physics: full jump apex ' + full.toFixed(2) + ' px, tap hop apex ' + tap.toFixed(2) + ' px, run 8 ticks to 1.25 px/t, stop in 7, buffer 6 ticks (jumps at 6, not at 7)');
  }

  // MASH-WALKER-MARGIN: a random walker from the open hub (CONTINUE, then the family's LCG every N ticks) must not wander out of the Castle's
  // opening by luck. The test reports the margin over a wider sample: how many runs reach G1, how many stand on G1's top rung (feet y 16, one jump
  // under the ceiling gap) and how many enter H0. Default mode samples N 10 and 15; full mode N 8, 10, 12, 15 and 20 over more seeds and ticks.
  if (!GATE) {
    const Ns = FULL ? [8, 10, 12, 15, 20] : [10, 15], SEEDS = FULL ? 40 : 6, LEN = FULL ? 5000 : 2500;
    let runs = 0, g1 = 0, top = 0, h0 = 0, minFeet = 1e9; const tops = [], h0s = [];
    for (const N of Ns) for (let seed = 1; seed <= SEEDS; seed++) {
      let x = seed * 7919 + N, cur = 0;
      const next = () => { x = (x * 1103515245 + 12345) & 0x7fffffff; return x >> 8; };
      const W = hubStart();
      let far = 0, feet = 1e9, h0at = -1;
      for (let i = 0; i < LEN; i++) {
        if (i % N === 0) { const h = [0, L, R][next() % 3], v = [0, U, D][next() % 3]; cur = h | v | (next() & 3 ? (next() & 3) << 4 : 0); }
        W.step(cur);
        if (W.s.mode !== 1) break;
        if (W.s.room > far) far = W.s.room;
        if (W.s.room === 3 && h0at < 0) { h0at = i; break; }
        if (W.s.room === 1 && W.s.ground === 1) feet = Math.min(feet, W.s.y / 256 + 10);
      }
      runs++; if (far >= 1) g1++; if (feet <= 16) { top++; tops.push('N' + N + ' s' + seed); } if (h0at >= 0) { h0++; h0s.push('N' + N + ' s' + seed + '@' + h0at); }
      minFeet = Math.min(minFeet, feet);
    }
    console.log('   mash walker margin (CONTINUE, N ' + Ns.join(',') + ' x ' + SEEDS + ' seeds x ' + LEN + ' ticks): ' + runs + ' runs, ' + g1 + ' reach G1, ' + top + ' stand on the top rung of G1' + (top ? ' (' + tops.join(', ') + ')' : '') + ', ' + h0 + ' enter H0' + (h0 ? ' (' + h0s.join(', ') + ')' : '') + ', highest standing feet y ' + (minFeet < 1e9 ? minFeet.toFixed(1) : 'none'));
    // measured, default mode: 12 runs, none reaches G1 (the walker is stopped in G0), so the top-rung count is 0 because G1 is never entered; pinned, so a walker that leaves G0 fails here
    if (!FULL) check(g1 === 0 && top === 0, 'no walker from CONTINUE leaves G0 in the default sample: ' + g1 + ' of ' + runs + ' runs reach G1 and ' + top + ' stand on its top rung');
    check(h0 * 50 <= runs, 'a walker from CONTINUE almost never leaves the opening: ' + h0 + ' of ' + runs + ' runs enter H0 (at most 2 percent) and ' + top + ' reach the top rung');
  }

  // G0: the thorn hedge (column 7, rows 6 to 8, x 56..63) stands on the deck, west of a 16 px gap in the terrace. A tap hop from the deck lands in it (a heart lost, a bounce
  // back to the room's safe point); a full jump from x 80..94 clears it; the bounce ignores i-frames (plan 2.1): walking into the hedge straight after a hit bounces again
  // and costs nothing. The Paper Kite flies over the garden the whole time and is left alone.
  const kiteGap = (s) => { let g = 1e9; for (let i = 0; i < 6; i++) if (s['e' + i + 'k'] === 6) g = Math.min(g, Math.max(Math.abs(s['e' + i + 'x'] + 5 - s.x / 256 - 3) - 8, Math.abs(s['e' + i + 'y'] + 4 - (s.y / 256 + 5)) - 9)); return g; };
  {
    const W = hubStart();
    W.deckHop();
    check(W.s.room === 0 && W.s.hp === 3 && W.s.ground === 1 && px(W) < 112 && py(W) === 62, 'the 16 px gap in the terrace is hopped unhurt: Romi stands on the deck (x ' + px(W).toFixed(1) + ', y ' + py(W) + ', hp ' + W.s.hp + ')');
    W.s = S.tp(0, 104, 72); W.step(0);   // the harness puts Romi on the deck at x 104: the safe point is then known and near, so the second touch below comes inside the i-frames
    W.until((s) => s.x / 256 <= W.HEDGE_TAKEOFF, L, 100);
    W.step(A | L); W.step(L);   // a tap hop: A is let go after one tick
    W.until((s) => s.hp < 3 || s.x / 256 < 40, L, 80);
    const sp = S.safePoint();
    check(W.s.hp === 2 && W.s.inv > 50 && px(W) === sp[0] && py(W) === sp[1], 'a tap hop into the hedge from the deck: one heart lost, i-frames up, and Romi is back at the safe point (hp ' + W.s.hp + ', inv ' + W.s.inv + ', at ' + px(W) + ',' + py(W) + ', safe point ' + sp[0] + ',' + sp[1] + ')');
    W.step(0);   // after a bounce LEFT does nothing until it is pressed again
    W.until((s) => s.x / 256 <= 90, L, 100);
    W.until((s) => s.x / 256 >= sp[0], L, 150);   // west into the hedge again and back from it
    check(W.s.hp === 2 && W.s.inv > 0 && px(W) === sp[0], 'the bounce ignores i-frames: the second touch bounces Romi back and costs nothing (hp ' + W.s.hp + ', inv ' + W.s.inv + ')');
    W.wait(70);
    // the Paper Kite flies over the garden, never over the landing: the hedge is jumped with it alive
    const hp0 = W.s.hp;
    W.hedgeJump();
    W.wait(30);
    check(W.s.room === 0 && W.s.hp === hp0 && px(W) < 56 && px(W) > 24 && W.s.ground === 1, 'a full jump from the deck clears the hedge unhurt with the Paper Kite alive, and Romi lands west of it (x ' + px(W).toFixed(1) + ', hp ' + W.s.hp + ', room ' + W.s.room + ')');
    // the room edge: two ways west, the upper door (feet 40) and the culvert (feet 120); both arrive in G1 at its east edge at the same height
    for (const f of [40, 120]) {
      const H = hubStart();
      H.s = S.tp(0, 4, f);
      H.until((s) => s.room !== 0, L, 80);
      check(H.s.room === 1 && px(H) > 150 && py(H) + 10 === f && H.s.hp === 3, 'the west exit of G0 at feet ' + f + ' enters G1 at its east edge at the same height (' + px(H).toFixed(1) + ', feet ' + (py(H) + 10) + ', hp ' + H.s.hp + ')');
    }
    // the save changes only on an event: the upper route over the hedge and out through the upper door touches no pickup and writes nothing; taking mote 0 (the control) does
    {
      const V = hubStart();
      const before = S.slots();
      V.hedgeJump(); V.gotoNode(1, undefined, 20);
      check(V.s.room === 1 && S.slots().every((v, i) => v === before[i]), 'visiting rooms writes nothing (the upper route G0 -> G1, no pickup: the save is unchanged; room ' + V.s.room + ')');
      const M = hubStart();
      const b4 = S.slots();
      M.s = S.tp(0, 70, 120); M.wait(4);
      check(!S.slots().every((v, i) => v === b4[i]) && [0, 1, 2, 3, 4, 5].every((i) => M.s['e' + i + 'k'] !== 11), 'the control: taking mote 0 in the moat does write the save');
    }
  }

  // the route G0 -> G1 -> H0 by masks, the sparkle, the plank rungs, the ceiling-gap corner nudge, the lantern, the sealed arch and the chalk wall
  {
    {   // the hand-walked hedge crossing (a full jump in the middle of the takeoff window): the hedge is jumped with all three hearts
      const H = hubStart(); H.hedgeJump(); H.wait(30);
      check(H.s.room === 0 && H.s.hp === 3 && px(H) < 56, 'G0 is crossed unhurt by a hand-walked full jump (the gap hopped, the hedge jumped; hp ' + H.s.hp + ', x ' + px(H).toFixed(1) + ')');
    }
    // the corner nudge (plan 2.3), in a lab: H2's block (cols 13-18, rows 10-11) hangs 24 px over the floor. A jump from under its west corner with 4 px of the
    // hitbox overlapping it is a bump (the jump is stopped); with 2 px it slides round into the gap and goes on up
    hubStart();
    for (const [x, nudged] of [[102, false], [100, true]]) {
      S.tpClear(5, x, 120); let sn = S.st(0), top = 999;
      sn = S.st(A); for (let i = 0; i < 60; i++) { sn = S.st(A); top = Math.min(top, Math.floor(sn.y / 256) + 10); if (sn.ground && i > 3) break; }
      const nxp = sn.x / 256;
      check(nudged ? (top < 100 && nxp <= 98.5) : (top > 104 && nxp > 100.5), 'a head bump ' + (nudged ? '2 px under the corner is slid round: the jump goes on up into the gap (apex feet ' + top + ', now x ' + nxp.toFixed(1) + ')' : '4 px under the corner stops the jump (apex feet ' + top + ', x ' + nxp.toFixed(1) + ')'));
    }
    const W = hubStart();
    const startMasks = W.masks.length;
    W.crossG0();
    check(W.s.room === 1 && W.s.hp >= 2, 'G0 is crossed by the route bot with at most one heart lost (hp ' + W.s.hp + ')');

    // the sparkle: 18-tick cooldown, 24 ticks of life (48 px), bolts die on stone
    W.until((s) => s.x / 256 <= 120, L, 100);
    for (let i = 0; i < 24; i++) W.step(0);      // the route bot may have cast just before: let the 18-tick cooldown run out
    W.step(B); const b1 = W.s.b0l; W.step(0); W.step(B);
    check(b1 === 23 && W.s.b1l === 0, 'the sparkle: one bolt of 24 ticks of life (23 left after the cast tick); a second press inside the 18-tick cooldown casts nothing (' + b1 + ',' + W.s.b1l + ')');
    W.wait(30);
    check(W.s.b0l === 0, 'the bolt is gone after 24 ticks');
    W.climb(64);
    check(W.s.room === 1 && W.s.ground === 1 && py(W) === 54, 'G1: the climb from the culvert floor reaches the roof (feet 64) by real jumps (y ' + py(W) + ')');
    // the first fight: Dustling A walks the roof (x 24..72); the route bot comes in through the upper door and sparkles it on the way
    const roofDust = () => [0, 1, 2, 3, 4, 5].some((i) => W.s['e' + i + 'k'] === 1 && W.s['e' + i + 'y'] === 56);
    const roofHp = W.s.hp;
    W.killDust(6, 900);
    let roofCasts = 0; for (let i = startMasks + 1; i < W.masks.length; i++) if ((W.masks[i] & B) && !(W.masks[i - 1] & B)) roofCasts++;   // the bot's own casts count too
    check(!roofDust() && roofCasts >= 1 && roofCasts <= 6 && W.s.hp >= roofHp - 1, 'the roof Dustling is sparkled in 1 to 6 casts (' + roofCasts + ' casts, hp ' + roofHp + ' -> ' + W.s.hp + ')');
    // DOWN+A on a plank drops through it: the row-6 plank (feet 48)
    W.climb(48);
    const y0 = py(W);
    W.step(D | A); W.wait(2);
    check(py(W) > y0 && W.s.ground === 0 && W.s.vy >= 0, 'DOWN+A on a plank drops Romi through it without a jump');
    W.until((s) => s.ground === 1, 0, 80);
    W.climb(40);
    check(W.s.ground === 1 && py(W) === 30, 'the way up goes on from the plank to the upper door ledge (feet 40, y ' + py(W) + ')');
    // the top plank (feet 16) sits under the 16 px ceiling gap: the climb out of G1 goes through it into H0
    W.climb(16);
    check(W.s.ground === 1 && py(W) === 6, 'the top plank under the ceiling gap is reached (feet 16, y ' + py(W) + ')');
    W.upToH0();
    check(W.s.room === 3 && W.s.ground === 1, 'the ceiling gap leads up into H0: the climb out of G1 lands on the Foyer floor (room ' + W.s.room + ')');
    // the coyote window (6 ticks): walk west off the terrace's edge (G0, feet 72) and press A k ticks later
    for (const [k, want] of [[6, true], [7, false]]) {
      W.s = S.tpClear(0, 132, 72);
      W.until((s) => s.ground === 0, L, 60);
      for (let i = 1; i < k; i++) W.step(L);
      W.step(A | L);
      const jumped = W.s.vy < -300;
      check(jumped === want, 'coyote time: an A press ' + k + ' ticks after walking off the terrace ' + (want ? 'still jumps' : 'does not jump') + ' (vy ' + W.s.vy + ')');
    }
    W.wait(60);
    W.upToH0();
    check(W.s.room === 3 && W.s.ground === 1, 'Romi is in the Foyer (H0) again');
    // the chalk wall: two sparkles break it
    W.walkTo(40);
    W.step(L); W.step(0);
    W.until((s) => s.x / 256 < 36, L, 40);
    W.step(L); W.step(0);
    W.step(B); W.wait(19); W.step(B); W.wait(8);
    const chalkGone = W.s.e2k === 4 ? false : true;
    W.wait(10);
    check(chalkGone && W.s.e2k === 0 || W.s.e2k === 0 || [W.s.e0k, W.s.e1k, W.s.e2k, W.s.e3k, W.s.e4k, W.s.e5k].indexOf(4) < 0, 'two sparkles break the chalk wall in the Foyer');
    check((S.slot(4) >> 16 & 1) === 0, 'a broken chalk wall is not written until the next event');
    // the chalk hid the cellar door (the arch of the Undercroft's Wine Cellar): UP at it goes down to room 11 (U2); the way back to the Foyer is the same arch in U2, tested by the walk test
    check([W.s.e0k, W.s.e1k, W.s.e2k, W.s.e3k, W.s.e4k, W.s.e5k].indexOf(3) >= 0, 'the broken chalk wall shows the hidden arch');
    // (UP at the arch now goes down to the Wine Cellar: the walk test plays that door; it is not part of the recorded masks here)
    W.wait(30);
    // the lantern: UP saves (lantern 0, the rooms visited, the chalk), refills the hearts, writes a valid block
    W.walkTo(42);
    W.step(U); W.step(0); W.wait(4);
    check(W.s.lit === 1 && W.s.hmsg > 0, 'UP at the lantern lights it');
    const sl = S.slots();
    check((sl[2] & 7) === 0 && (sl[3] & 11) === 11 && ((sl[4] >> 16) & 1) === 1, 'the lantern saves: lantern 0, rooms G0, G1 and H0 visited, the chalk bit (slot 2 ' + sl[2] + ', slot 3 ' + sl[3] + ', slot 4 ' + sl[4] + ')');
    check(sl[31] === jsChecksum(sl) && sl[0] === 0x524D4301 && sl.every((v) => v >= 0) && sl.slice(32, 58).every((v) => v === 0), 'the save after the lantern is a valid block, and slots 32..57 are untouched');
    const lanternTicks = W.masks.length - startMasks;
    // on from the lantern through the Foyer into the Great Hall and the Gallery (H0 -> H1 -> H2), by the route bot: the flip budget below needs at least four room flips
    // and the route to the lantern has only two (G0 -> G1, G1 -> H0); these ticks are part of the recorded route
    W.gotoNode(5, undefined, 60);
    check(W.s.room === 5, 'the route goes on from the lantern to the Gallery (H2) by the route bot (room ' + W.s.room + ')');
    replays.push({ name: 'the route to the lantern', masks: W.masks.slice(), saves: SAVE0 });
    console.log('   route: CONTINUE to the lit lantern in ' + lanternTicks + ' ticks, on to the Gallery in ' + (W.masks.length - startMasks) + '; dump peaked at ' + S.dumpMax + ' bytes (bound 512)');
  }

  // the first lantern is the respawn point once H0 has been visited; CONTINUE wakes Romi beside it, the chalk stays broken
  {
    const saves = validBlock({ 1: 1 << 10, 2: 0, 3: 11, 4: 1 << 16 });
    const W = hubStart(saves);
    check(W.s.room === 3 && W.s.ground === 1 && px(W) >= 50 && px(W) <= 62 && W.s.hp === 3, 'CONTINUE with the Foyer visited wakes Romi beside the lantern in H0 (' + px(W).toFixed(1) + ')');
    check([W.s.e0k, W.s.e1k, W.s.e2k, W.s.e3k, W.s.e4k, W.s.e5k].indexOf(4) < 0, 'the chalk wall broken in the save stays broken');
    const before = S.slots(); W.walkTo(60); W.walkTo(20); W.walkTo(60); W.wait(10);
    check(S.slots().every((v, i) => v === before[i]), 'walking about the Foyer writes nothing');
  }

  // the lantern refills the hearts: Romi arrives hurt (a tap hop into the new hedge) and UP at the lantern restores every heart
  {
    const W = hubStart();
    W.deckHop();
    W.until((s) => s.x / 256 <= W.HEDGE_TAKEOFF, L, 100);
    W.step(A | L); W.step(L);
    W.until((s) => s.hp < 3 || s.x / 256 < 40, L, 80);
    W.wait(70);
    W.hedgeJump(); W.upToH0();
    W.walkTo(40);
    const hpBefore = W.s.hp;
    W.step(U); W.step(0);
    check(hpBefore >= 1 && hpBefore < 3 && W.s.hp === 3 && W.s.lit === 1, 'UP at the lantern refills the hearts (hp ' + hpBefore + ' before, ' + W.s.hp + ' after)');
  }

  // death with a lantern lit: the Foyer is visited (slot 3), so Romi wakes beside its lantern, not in G0; one death is counted
  {
    const W = hubStart(validBlock({ 1: 1 << 10, 2: 0, 3: 11 }));
    check(W.s.room === 3, 'a save with the Foyer visited wakes in H0');
    // the Foyer's floor gap is capped by two planks (x 16..31): walking across them does not fall; DOWN+A on the cap falls into G1
    W.walkTo(24);
    W.wait(10);
    check(W.s.room === 3 && W.s.ground === 1, 'walking across the plank cap of the Foyer floor does not fall (room ' + W.s.room + ', x ' + px(W).toFixed(1) + ')');
    W.step(D | A);
    W.until((s) => s.room !== 3, 0, 80);
    check(W.s.room === 1, 'DOWN+A on the cap drops Romi into G1 (room ' + W.s.room + ')');
    // placed on the deck of G0 (the way back from G1 is the exits test below), three hearts are lost to the hedge
    W.s = S.tp(0, 104, 72);
    const deaths0 = (S.slot(2) >> 6) & 1023;
    let died = false;
    for (let k = 0; k < 8 && !died; k++) {
      W.until((s) => s.inv === 0 || s.fade > 0, 0, 200);
      for (let i = 0; i < 400; i++) {
        const hp = W.s.hp;
        W.step(L);
        if (W.s.hp < hp || W.s.fade > 0) break;
      }
      if (W.s.fade > 0) died = true;
    }
    W.until((s) => s.fade === 0, 0, 120);
    check(died && W.s.mode === 1 && W.s.room === 3 && W.s.hp === 3 && W.s.ground === 1 && px(W) >= 50 && px(W) <= 62, 'dying at the hedge of G0 with a lit lantern wakes Romi beside the Foyer lantern with the hearts full (room ' + W.s.room + ', x ' + px(W).toFixed(1) + ', hp ' + W.s.hp + ')');
    check(((S.slot(2) >> 6) & 1023) === deaths0 + 1 && (S.slot(2) & 7) === 0, 'that death counts once and keeps lantern 0 (slot 2 ' + S.slot(2) + ')');
  }

  // the way back from G1 into G0 has two doors, the wall-walk (feet 40) and the culvert (feet 120): both arrive in G0 at the same height with the entry grace
  for (const f of [40, 120]) {
    const W = hubStart();
    W.s = S.tp(1, 140, f);
    W.until((s) => s.room !== 1, R, 80);
    check(W.s.room === 0 && py(W) + 10 === f && px(W) < 10 && W.s.inv >= 25, 'G1 east door at feet ' + f + ' leads back into G0 at the same height with i-frames (feet ' + (py(W) + 10) + ', x ' + px(W).toFixed(1) + ', inv ' + W.s.inv + ')');
  }

  // G0 is fair at the spawn: Romi pressing nothing loses no heart. The Paper Kite sweeps the garden; the margin is the closest it gets to Romi's box on the terrace.
  {
    const W = hubStart();
    let closest = 1e9;
    for (let t = 0; t < 4000; t++) { W.step(0); closest = Math.min(closest, kiteGap(W.s)); }
    check(W.s.hp === 3 && W.s.room === 0 && closest > 20 && closest < 1e8, 'idle at the spawn for 4,000 ticks loses no heart: the Paper Kite never comes closer than ' + closest.toFixed(1) + ' px');
    console.log('   G0 idle margin: closest Paper Kite approach ' + closest.toFixed(1) + ' px over 4,000 ticks on the terrace');
  }

  // the hedge's takeoff window (x of the A press while running west along the deck): where a full jump clears it, and the bot's margin.
  // The check judges the landing: A and LEFT are held until Romi is back on the ground, then 30 ticks pass; the jump clears the hedge if hp is
  // still 3 and Romi is west of it in G0 (not bounced back to the safe point, not in the thorns)
  const hedgeRun = (xt, wait0, lag) => {
    const W = hubStart();
    W.wait(wait0 || 0);
    W.deckHop();
    W.until((s) => s.x /256 <= xt, L, 200);
    W.step(A | L);
    let air = false, n = 0, gap = 1e9;
    for (; n < 120; n++) {
      if (W.s.ground === 0) air = true;
      if (air && W.s.ground === 1) break;
      if (W.s.x / 256 >= 100 || W.s.hp < 3) break;
      W.step(A | L);
      gap = Math.min(gap, kiteGap(W.s));
    }
    const landX = W.s.x / 256;
    if (lag !== undefined) {
      for (let i = 0; i < lag; i++) W.step(L);
      W.wait(60);
      return { W, landX, gap, ok: true };
    }
    W.wait(30);
    return { W, landX, gap, ok: air && W.s.hp === 3 && W.s.room === 0 && W.s.x / 256 < 56 && W.s.x / 256 > 24 };
  };
  let hedgeLo = null, hedgeHi = null, hedgeT = 0;
  {
    for (let xt = 70; xt <= 104; xt++) if (hedgeRun(xt).ok) { if (hedgeLo === null) hedgeLo = xt; hedgeHi = xt; }
    const W = hubStart(); const T = W.HEDGE_TAKEOFF; hedgeT = T;
    check(hedgeLo === 80 && hedgeHi === 94 && hedgeLo < T && hedgeHi > T, 'the hedge takeoff window is x ' + hedgeLo + '..' + hedgeHi + ' (judged at the landing, hp 3 and west of the hedge 30 ticks later; pinned to 80..94) and the route bot takes off at x ' + T);
    const ticks = (d) => Math.round(d / 1.25);
    console.log('   hedge takeoff window x ' + hedgeLo + '..' + hedgeHi + ' (' + ticks(hedgeHi - hedgeLo) + ' ticks wide at 1.25 px/t); the bot jumps at x ' + T + ': ' + ticks(T - hedgeLo) + ' ticks from the late edge and ' + ticks(hedgeHi - T) + ' from the early edge');
    check(ticks(T - hedgeLo) >= 4 && ticks(hedgeHi - T) >= 4, 'the bot has at least 4 ticks of margin on each side of the hedge window');
    // the control that the window is real: a tap hop from every takeoff of the window loses a heart
    let tapHurt = 0, tapN = 0;
    for (let xt = hedgeLo; xt <= hedgeHi; xt += 2) {
      const V = hubStart(); V.deckHop(); V.until((s) => s.x / 256 <= xt, L, 200); V.step(A | L); V.step(L);
      V.until((s) => s.hp < 3 || s.x / 256 < 40, L, 80);
      tapN++; if (V.s.hp < 3) tapHurt++;
    }
    check(tapN > 0 && tapHurt === tapN, 'the control: a tap hop from the same takeoffs always loses a heart (' + tapHurt + ' of ' + tapN + ')');
  }

  // G0-LANDING-AND-THE-KITE: the Paper Kite is alive and its sweep never reaches the landing, so the correct jump is never punished by where the Kite happens to be.
  // For every takeoff in the window and every phase of its 2,040-tick period (a wait of d ticks on the terrace; d step 136 in default mode, 40 in full mode),
  // LEFT+A held to the landing ends with all three hearts, and Romi is west of the hedge 30 ticks later.
  if (!GATE) {
    let n = 0, bad = 0, landMin = 1e9, gapMin = 1e9, worst = '';
    for (let xt = hedgeLo; xt <= hedgeHi; xt++) {
      for (let d = 0; d < 2040; d += (FULL ? 40 : 136)) {
        const r = hedgeRun(xt, d);
        n++;
        landMin = Math.min(landMin, r.landX); gapMin = Math.min(gapMin, r.gap);
        if (!r.ok) { bad++; worst = 'xt ' + xt + ' d ' + d + ' (hp ' + r.W.s.hp + ', x ' + (r.W.s.x / 256).toFixed(1) + ')'; }
      }
    }
    check(n > 0 && bad === 0, 'with the Paper Kite alive, ' + n + ' jumps (every takeoff x ' + hedgeLo + '..' + hedgeHi + ' x every phase of its period, step ' + (FULL ? 40 : 136) + ') end with hp 3 and Romi west of the hedge 30 ticks later' + (bad ? ' (' + bad + ' failed, e.g. ' + worst + ')' : ''));
    console.log('   G0 landing and the Kite: ' + n + ' jumps, landings from x ' + landMin.toFixed(1) + ', the Kite never closer than ' + gapMin.toFixed(1) + ' px in the air; ' + bad + ' hit');
    check(gapMin >= 3, 'the Paper Kite is never closer than ' + gapMin.toFixed(1) + ' px to Romi during the jump');
  }

  // G0-LANDING-STRIP-DEPTH: the landing is the deck's west end (x 32..35), against the wall: letting go of LEFT late is still safe.
  // For every release lag r = 0..12 ticks after touchdown (LEFT held r more ticks, then 60 ticks of no input) the hearts stay 3, over the takeoff
  // window and the Kite's phases (the end points and the bot's takeoff, phases 0 and 1,020 in default mode; every takeoff and step 136 in full mode)
  if (!GATE) {
    let n = 0, bad = 0, worst = '', landMin = 1e9;
    const xts = FULL ? Array.from({ length: hedgeHi - hedgeLo + 1 }, (_, i) => hedgeLo + i) : [hedgeLo, hedgeT, hedgeHi];
    for (const xt of xts) for (let d = 0; d < 2040; d += (FULL ? 136 : 1020)) for (let r = 0; r <= 12; r++) {
      const { W } = hedgeRun(xt, d, r);
      n++;
      if (!(W.s.hp === 3 && W.s.room === 0)) { bad++; worst = 'xt ' + xt + ' d ' + d + ' lag ' + r + ' (hp ' + W.s.hp + ')'; }
    }
    for (const xt of [hedgeLo, hedgeHi]) landMin = Math.min(landMin, hedgeRun(xt).landX);
    check(n > 0 && bad === 0, 'LEFT let go up to 12 ticks (0.2 s) after touchdown, then 60 ticks of no input, never costs a heart: ' + n + ' runs' + (bad ? ' (' + bad + ' hit, e.g. ' + worst + ')' : ''));
    console.log('   G0 landing strip: nearest landing x ' + landMin.toFixed(1) + ', ' + n + ' release-lag runs (lags 0..12), ' + bad + ' hit');
  }

  // G0-REENTRY-DUSTLING-AT-THE-DOOR: a room entered through an edge never costs a heart to what stands by the door. For every edge entry of every built
  // room the travel direction held 30 more ticks, and then 60 ticks of no input, end with the hearts unchanged (the entry's i-frames are the grace
  // and the lanes keep clear of the doors). The entries: G1 -> G0 (east), G0 -> G1 (west, both doors), G1 -> H0 (up), H0 -> G1 (down, through the plank cap).
  {
    const probe = (name, W, dir, enter, minInv) => {
      enter(W);
      const hp0 = W.s.hp, room = W.s.room;
      const inv0 = W.s.inv;
      for (let i = 0; i < 30; i++) W.step(dir);
      const hpHeld = W.s.hp;
      W.wait(60);
      check(hp0 > 0 && hpHeld === hp0 && W.s.hp === hp0 && W.s.mode === 1, 'edge entry ' + name + ': the travel direction held 30 ticks, then 60 ticks of no input, lose no heart (hp ' + hp0 + ' -> ' + hpHeld + ' -> ' + W.s.hp + ', i-frames on arrival ' + inv0 + ', room ' + room + ' -> ' + W.s.room + ')');
      check(inv0 >= (minInv || 25), 'edge entry ' + name + ' starts with i-frames (' + inv0 + (minInv ? '; an entry through a ceiling in the air gets ENTRY_AIR 90' : '') + ')');
    };
    {
      const W = hubStart();
      W.crossG0();
      for (const f of [40, 120]) {
        const G = hubStart();
        probe('G0 -> G1 (feet ' + f + ')', G, L, (X) => { X.s = S.tp(0, 3, f); X.until((s) => s.room === 1, L, 80); });   // read on the tick the room changes: the entry's i-frames are 30
      }
      const V = hubStart();
      V.crossG0();
      probe('G1 -> G0', V, R, (X) => { X.until((s) => s.room === 0, R, 400); });
      const U2 = hubStart();
      U2.crossG0();
      probe('G1 -> H0', U2, A, (X) => { X.s = S.tp(1, 28, 16); X.until((s) => s.room === 3, A, 80); }, 85);
    }
    {
      const W = hubStart(validBlock({ 1: 1 << 10, 2: 0, 3: 11 }));
      probe('H0 -> G1', W, D, (X) => { X.walkTo(24); X.step(D | A); X.until((s) => s.room !== 3, 0, 80); }, 85);   // DOWN+A on the plank cap: an entry through the floor in the air gets the 90 ticks of grace
    }
  }

  // Dustling contact: Romi walks into Dustling A on G1's roof (x 24..72, placed by the harness at x 60 on the roof, hearts full). One heart, a knock-back away from it,
  // 60 ticks of i-frames; three hearts gone sends Romi to the wake point (the terrace of G0)
  {
    const W = hubStart();
    W.s = S.tp(1, 60, 64);
    const hp = []; let kbSeen = 0, seenDeath = -1, deathsBefore = (S.slot(2) >> 6) & 1023;
    const hpAtStart = W.s.hp;
    let t = 0;
    for (; t < 2600; t++) {
      const x = px(W);
      // Romi keeps walking into the roof's Dustling: west to x 40, then back east to the plank end, over and over
      W.step(W.s.room !== 1 ? R : (x < 40 ? R : L));
      if (hp.length === 0 || hp[hp.length - 1][0] !== W.s.hp) hp.push([W.s.hp, t, W.s.inv, W.s.kb]);
      if (W.s.kb > 0) kbSeen++;
      if (W.s.fade > 0 && seenDeath < 0) seenDeath = t;
      if (seenDeath >= 0 && W.s.fade === 0 && t > seenDeath + 5) break;
    }
    const seq = hp.map((h) => h[0] + '@' + h[1]).join(' ');
    check(hpAtStart === 3, 'Romi meets the roof Dustling at full hearts (hp ' + hpAtStart + ')');
    check(hp.length >= 3 && hp[1][0] === 2 && hp[1][2] >= 55 && kbSeen >= 8 && hp[2][0] === 1, 'a Dustling touch costs one heart, starts the i-frames (' + (hp[1] && hp[1][2]) + ') and a knock-back (' + kbSeen + ' ticks); hearts over time ' + seq);
    check(hp.length >= 3 && hp[2][1] - hp[1][1] >= 58, 'the i-frames last 60 ticks: the next heart goes no sooner than that (' + (hp.length >= 3 ? hp[2][1] - hp[1][1] : '?') + ' ticks)');
    check(seenDeath >= 0 && W.s.mode === 1 && W.s.hp === 3 && W.s.room === 0 && W.s.inv === 0 && px(W) === 144 && py(W) === 62, 'the third heart sends Romi through the curtain back to the wake point on the terrace with the hearts full (hp ' + W.s.hp + ', room ' + W.s.room + ', at ' + px(W) + ',' + py(W) + ')');
    check(((S.slot(2) >> 6) & 1023) === deathsBefore + 1 && S.slots()[31] === jsChecksum(S.slots()), 'a death counts once in SAV_POS bits 6..15 and the save stays valid');
  }

  // the pause menu and the map
  {
    const W = hubStart();
    W.walkTo(140);
    const x0 = W.s.x;
    W.step(ST); W.step(0);
    check(W.s.hstate === 1 && W.s.hmenu === 0, 'START opens the pause menu on RESUME');
    W.step(R); W.step(0); W.step(L); W.step(0); W.wait(3);
    check(W.s.x === x0 && W.s.y === 62 * 256, 'the world stands still behind the pause menu (the terrace, x ' + (x0 / 256) + ', y 62)');
    W.step(D); W.step(0); W.step(D); W.step(0);
    check(W.s.hmenu === 2, 'DOWN moves the cursor down the rows');
    W.step(D); W.step(0);
    check(W.s.hmenu === 0, 'the cursor wraps from QUIT TO TITLE (the third row: there is no WING SELECT) to RESUME');
    W.step(A); W.step(0);
    check(W.s.hstate === 0 && W.s.mode === 1, 'RESUME returns to play');
    W.step(ST); W.step(0); W.step(ST); W.step(0);
    check(W.s.hstate === 0, 'START again closes the pause menu');
    W.step(ST); W.step(0); W.step(D); W.step(0); W.step(A); W.step(0);
    check(W.s.hstate === 2, 'MAP opens the map from the pause menu');
    W.step(B); W.step(0);
    check(W.s.hstate === 0, 'B closes the map');
    W.step(SE); W.step(0);
    check(W.s.hstate === 2, 'SELECT opens the map in play');
    W.step(SE); W.step(0);
    check(W.s.hstate === 0, 'SELECT closes the map');
    const sv = S.slots();
    W.step(ST); W.step(0); W.step(D); W.step(0); W.step(A); W.step(0); W.wait(3); W.step(B); W.step(0);
    check(W.s.hstate === 0 && W.s.mode === 1, 'the map from the pause menu and back: still in the Castle');
    check(S.slots().every((v, i) => v === sv[i]), 'pausing and the map write nothing');
    const W2 = hubStart();
    W2.step(ST); W2.step(0); W2.step(U); W2.step(0); W2.step(A);
    W2.until((s) => s.mode === 0 && s.fade === 0, 0, 120);
    check(W2.s.mode === 0 && W2.s.scr === 0, 'QUIT TO TITLE returns to the title menu');
    // the pause is not a mode change: no curtain
    const W3 = hubStart();
    W3.step(ST); 
    check(W3.s.fade === 0, 'the pause menu opens with no curtain');
  }

  // the Foyer on screen: the room-name card and the toasts live in the HUD band, never over the room's tile rows (the floor and its gap are what
  // the player steers by); the lantern is dim until it is first used; the chalk bricks show their mortar in the Halls
  {
    const FOYER = validBlock({ 1: 1 << 10, 3: 11 });
    const W = hubStart(FOYER);
    const rows = () => { const f = S.fb(); return Buffer.from(f.subarray(138 * 160, 144 * 160)); };   // room row 15 is screen y 136..143; 138..143 stays clear of Romi
    check(W.s.room === 3 && W.s.namet > 0, 'the Foyer is entered with the room-name card up (namet ' + W.s.namet + ')');
    const withCard = rows();
    const hud = Buffer.from(S.fb().subarray(0, 16 * 160));
    W.until((s) => s.namet === 0 && s.hmsg === 0, 0, 200);
    const noCard = rows();
    check(withCard.equals(noCard), 'the room-name card does not touch the Foyer floor and its gap (rows 138..143 of the room are the same with and without the card)');
    check(!hud.equals(Buffer.from(S.fb().subarray(0, 16 * 160))), 'the room-name card is drawn in the HUD band');
    W.walkTo(40);
    W.step(U); W.step(0);
    const nHud = Buffer.from(S.fb().subarray(0, 16 * 160));
    const withToast = rows();
    check(W.s.hmsg > 0 && withToast.equals(noCard), 'a toast ("SAVED", at the lantern) does not touch the floor rows either');
    W.until((s) => s.hmsg === 0, 0, 200);
    check(!nHud.equals(Buffer.from(S.fb().subarray(0, 16 * 160))), 'the toast is drawn in the HUD band and goes away');
    // the lantern: dim before it is used, lit after UP (and lit from the save once the first use is saved)
    const lamp = () => { const f = S.fb(), o = []; for (let y = 120; y < 136; y++) for (let x = 40; x < 48; x++) o.push(f[y * 160 + x]); return o.join(''); };
    const frames = (W, n) => { const set = new Set(); for (let i = 0; i < n; i++) { W.step(0); set.add(lamp()); } return set; };
    const W3 = hubStart(FOYER);
    const dim = frames(W3, 80);
    W3.walkTo(40); W3.step(U); W3.step(0);
    check(W3.s.lit === 1 && W3.s.hmsg > 0 && ((S.slot(1) >> 15) & 1) === 1, 'UP at the first lantern lights it and sets SAV_PROGRESS bit 15 (slot 1 ' + S.slot(1).toString(16) + ')');
    W3.walkTo(64);
    const lit = frames(W3, 80);
    let shared = 0; dim.forEach((v) => { if (lit.has(v)) shared++; });
    check(dim.size >= 1 && lit.size >= 2 && shared === 0, 'the lantern looks different before and after UP (' + dim.size + ' frames dim, ' + lit.size + ' lit, ' + shared + ' shared)');
    const W4 = hubStart(validBlock({ 1: (1 << 10) | (1 << 15), 3: 11 }));
    const lit2 = frames(W4, 80);
    let shared2 = 0; lit2.forEach((v) => { if (!lit.has(v)) shared2++; });
    check(shared2 === 0, 'a saved first use shows the lantern lit when the Foyer is entered again');
    // the chalk brick keeps two colours in the zone remap (the Halls remap palette 6 to 7)
    const seen = new Set();
    const W5 = hubStart(FOYER);
    const f5 = S.fb();
    for (let y = 120; y < 136; y++) for (let x = 8; x < 24; x++) seen.add(f5[y * 160 + x]);
    check(seen.size >= 2, 'the chalk wall of the Foyer shows its mortar: ' + seen.size + ' colours in the 16x16 square');
    const art = /sprite\(r"""([^"]*)""", 23\)/.exec(parts['hub_tiles.ember']);
    const cols = new Set(art[1].replace(/[^0-9a-f]/g, '').split('')), remapped = ['2', '3', '4', '6'];
    check(cols.size >= 2 && remapped.every((r) => !cols.has(r)), 'the chalk brick uses only palette indexes no zone remaps (' + Array.from(cols).join('') + ')');
  }

  // the wake point reads what was saved, never the mirror: poking into the Foyer and quitting to the title wakes where a cold boot of the same
  // 32 slots would (G0)
  {
    const W = hubStart();
    W.crossG0(); W.upToH0();
    check(W.s.room === 3 && (S.slot(3) & 8) === 0, 'Romi has been in the Foyer, which was not saved (slot 3 ' + S.slot(3) + ')');
    W.step(ST); W.step(0); W.step(U); W.step(0); W.step(A);
    W.until((s) => s.mode === 0 && s.fade === 0, 0, 120);
    W.step(0); W.step(A); W.step(0);
    W.until((s) => s.mode === 1 && s.fade === 0, 0, 200);
    W.wait(3);
    const viaTitle = [W.s.room, px(W)];
    const cold = hubStart(S.slots().slice(0, 32).map((v, i) => [i, v]));
    check(viaTitle[0] === 0 && cold.s.room === 0 && viaTitle[1] === 144 && px(cold) === 144, 'QUIT TO TITLE then CONTINUE wakes on the terrace of G0, as a cold boot of the same save does (room ' + viaTitle[0] + ', x ' + viaTitle[1] + '; cold room ' + cold.s.room + ')');
  }

  // FADE-DROPPED-PRESS (TODO line 55), checked against the hub's first tick: a button let go and pressed again during the curtain acts on the first
  // open tick; a button held straight through the curtain is ignored until it is let go (plan 9.5)
  {
    const first = (maskAt) => {
      S.start(INSTR, { saves: SAVE0 });
      const W = makeWalk(S);
      W.step(0);
      for (let i = 0; i < 90; i++) { W.step(maskAt(i)); if (W.s.mode === 1 && W.s.fade === 0) return { i, vx: W.s.vx, vy: W.s.vy, ground: W.s.ground }; }
      return null;
    };
    const heldA = first((i) => (i >= 1 ? A : 0)), repress = first((i) => (i === 1 ? A : (i >= 4 ? A : 0)));
    const heldR = first((i) => (i === 1 ? A : (i >= 2 ? R : 0))), lateR = first((i) => (i === 1 ? A : (i >= 20 ? R : 0)));
    check(heldA && heldA.ground === 1 && heldA.vy === 0, 'A held straight through the curtain does not jump on the first open tick');
    check(repress && repress.ground === 0 && repress.vy === -644, 'A let go and pressed again during the curtain jumps on the first open tick (vy ' + (repress && repress.vy) + ')');
    check(heldR && heldR.vx === 0, 'RIGHT held straight through the curtain does not move Romi on the first open tick (plan 9.5)');
    check(lateR && lateR.vx === 40, 'RIGHT pressed fresh during the curtain moves Romi on the first open tick (vx ' + (lateR && lateR.vx) + ')');
    console.log('   FADE-DROPPED-PRESS verdict: fixed in fade_step; a press made during the curtain is not dropped in the hub (first open tick at i=' + (repress && repress.i) + ')');
  }

  // FLIP-FREEZE-DROPS-PRESSES: a room flip freezes the sim for five ticks (c+1 .. c+5 after the crossing tick c, the first with Romi past the edge); a button pressed on a
  // frozen tick and still held acts on the first live tick (c+6), the same rule as the curtain. A, B, START and SELECT, on each of the five frozen ticks, tapped (down
  // for one tick: nothing fires, the press is gone) and held (fires on the first live tick).
  {
    const FROZEN = 5;
    const crossed = () => {
      const W = hubStart();
      W.s = S.tp(0, 10, 120);                         // at the culvert door (the harness places Romi on a real foothold)
      W.until((s) => s.x / 256 < -3, L, 400);      // the crossing tick c: Romi is past the edge and the flip starts
      return W;
    };
    const probe = (btn, frozen, hold) => {
      const W = crossed();
      const room0 = W.s.room;
      for (let k = 1; k <= FROZEN; k++) W.step(L | (hold ? (k >= frozen ? btn : 0) : (k === frozen ? btn : 0)));
      const inRoom = W.s.room !== room0;
      // the first live tick, and then the rest of the hold
      const out = { room: inRoom, fired: false };
      for (let k = 0; k < 8; k++) {
        W.step(L | (hold ? btn : 0));
        if (btn === A && W.s.vy < 0) out.fired = true;
        if (btn === B && W.s.b0l > 0) out.fired = true;
        if (btn === ST && W.s.hstate === 1) out.fired = true;
        if (btn === SE && W.s.hstate === 2) out.fired = true;
      }
      return out;
    };
    let ok = true, notes = [];
    for (const [name, btn] of [['A', A], ['B', B], ['START', ST], ['SELECT', SE]]) {
      for (const frozen of [1, 2, 3, 4, 5]) {
        const held = probe(btn, frozen, true), tapped = probe(btn, frozen, false);
        if (!held.room) { ok = false; notes.push(name + ' tick ' + frozen + ': the flip did not finish'); }
        if (!held.fired) { ok = false; notes.push(name + ' pressed on frozen tick ' + frozen + ' and held did not fire'); }
        if (tapped.fired) { ok = false; notes.push(name + ' tapped on frozen tick ' + frozen + ' fired'); }
      }
    }
    check(ok, 'a press made on any of the 5 frozen ticks of a room flip (A, B, START, SELECT) fires on the first live tick when it is still held, and a tap does nothing' + (ok ? '' : ': ' + notes.join('; ')));
    // the control: the same press on the live tick after the freeze fires the ordinary way
    const live = (() => { const W = crossed(); for (let k = 0; k < FROZEN; k++) W.step(L); W.step(L | A); let f = false; for (let k = 0; k < 4; k++) { W.step(L | A); if (W.s.vy < 0) f = true; } return f; })();
    check(live, 'an A press on the first live tick after a flip jumps (the control for the frozen-tick presses)');
  }

  // ===================================================================================================================
  section('9. cost: p99 and max units per tick on the title, wing select and the scenes');
  // ===================================================================================================================
  {
    const u = Rl.units;
    const p99 = pctl(u, 0.99), mx = maxOf(u);
    console.log('   ' + u.length + ' ticks: p99 ' + p99 + ', max ' + mx + ' units');
    check(p99 <= 150000 && mx <= 300000, 'title and scene ticks: p99 ' + p99 + ' <= 150,000 and max ' + mx + ' <= 300,000');
    // the Castle on the real bundle at the real limits (1M a tick): the scripted route and the mash replays, hub ticks only
    const hubUnits = [];
    let replayTraps = 0;
    for (const r of replays) {
      Rl.start(cartSrc, { lim: LIM, saves: r.saves || undefined });
      Rl.units = [];
      try {
        if (r.prompt) { Rl.tick(0); for (const m of [U, 0, A, 0, D, 0]) Rl.tick(m); }
        for (const m of r.masks) Rl.tick(m);
      } catch (e) { replayTraps++; }
      for (const x of Rl.units) hubUnits.push(x);
    }
    const hp99 = pctl(hubUnits, 0.99), hmx = maxOf(hubUnits);
    console.log('   Castle replays: ' + replays.length + ' scripts, ' + hubUnits.length + ' ticks on the real limits: p99 ' + hp99 + ', max ' + hmx + ' units');
    check(replayTraps === 0, 'every replay of the mash family and the lantern route runs inside the real 1M-unit limit');
    // the flip ticks: a room flip loads the next room over five frozen ticks outside any curtain. The wasm2js module measures about 0.28 ms per 1,000 units
    // on these ticks (4 repeats), so its 8 ms cutoff is about 28,000 units: none of the five frozen ticks may pass it, and they should be about even.
    // The hub-entry tick (behind the curtain) is exempt.
    {
      Rl.start(cartSrc, { lim: LIM, saves: SAVE0 });
      Rl.units = [];
      const route = replays.find((r) => r.name === 'the route to the lantern');
      for (const m of route.masks) Rl.tick(m);
      const u = Rl.units, big = [];
      u.forEach((x, i) => { if (x > 22000) big.push(i + ':' + x); });
      const entryTick = u.indexOf(maxOf(u.slice(0, 60)));
      // the flip ticks come from the room changes of the same masks on the instrumented session (not from a unit threshold): a flip freezes five
      // ticks and the room changes on the fifth, so the five are i - 4 .. i for every change i between two hub ticks
      const rooms = [], pend = [];
      S.start(INSTR, { saves: SAVE0 });
      // (v2 H0 and the draft-3c rooms: the lantern route holds two room flips, the rest of its room changes are doors or ceiling gaps)
      if (route.prompt) for (const m of [0, U, 0, A, 0, D, 0]) { const d = S.st(m); rooms.push(d.mode === 1 ? d.room : -1); pend.push(d.mode === 1 && d.pend >= 0); }
      for (const m of route.masks) { const d = S.st(m); rooms.push(d.mode === 1 ? d.room : -1); pend.push(d.mode === 1 && d.pend >= 0); }
      const isFlip = new Array(u.length).fill(false), pairs = [];
      for (let i = 1; i < rooms.length && i < u.length; i++) {
        if (rooms[i] >= 0 && rooms[i - 1] >= 0 && rooms[i] !== rooms[i - 1] && [0, 1, 2, 3].some((d) => FLIP_EXITS[rooms[i - 1] * 4 + d] === rooms[i]) && pend[i - 1]) { for (let k = i - 4; k <= i; k++) isFlip[k] = true; pairs.push(u.slice(i - 4, i + 1)); }
      }
      const flipMax = pairs.reduce((m, p) => Math.max(m, ...p), 0);
      const rest = u.filter((x, i) => i !== entryTick && !isFlip[i]);
      const restMax = maxOf(rest), restAt = u.indexOf(restMax);
      console.log('   lantern route ' + u.length + ' ticks: hub-entry tick ' + u[entryTick] + ' units (tick ' + entryTick + '); ' + pairs.length + ' flips, the largest frozen tick at most ' + flipMax + ' units (' + (flipMax * 0.28 / 1000).toFixed(1) + ' ms on wasm2js at 0.28 ms per 1,000); every other tick at most ' + restMax + ' (tick ' + restAt + ', the chalk break, a draw-list rebuild); ticks over 22,000: ' + big.join(' '));
      check(pairs.length >= 2 && flipMax <= 28000, 'all five frozen ticks of every room flip (found from the room changes) stay at or under the wasm2js 8 ms cutoff of about 28,000 units (' + pairs.length + ' flips, the larger tick ' + flipMax + ')');
      check(restMax <= 28000, 'every other tick of the route except the hub entry stays at or under 28,000 units, about 8 ms on wasm2js (the largest is ' + restMax + ')');
      check(pairs.every((p) => Math.max(...p) - Math.min(...p) <= 10000), 'the five frozen ticks of a flip are within 10,000 units of each other (measured spread at most 8,851; the room is decoded a part per tick, so the ticks cannot be even; ' + pairs.map((p) => p.join('/')).join(' ') + ')');
    }
    check(hp99 <= 150000 && hmx <= 300000, 'Castle and title ticks on the real bundle: p99 ' + hp99 + ' <= 150,000 and max ' + hmx + ' <= 300,000');
    // the screens one by one on the instrumented session
    S.start(INSTR); S.units = [];
    S.play([[2, 0], [1, D], [1, 0], [1, A], [10, 0], [1, R], [20, 0], [1, B], [30, 0]]);
    const u2 = S.units;
    check(maxOf(u2) <= 150000, 'a walk through the title and options peaks at ' + maxOf(u2) + ' units');
  }

  // ===================================================================================================================
  section('10. seed invariance over the title, the intro and the hub');
  // ===================================================================================================================
  {
    const script = [[2, 0], [1, D], [1, 0], [1, A], [1, 0], [1, R], [1, 0], [1, R], [1, 0], [1, B], [1, 0], [3, 0],
      [1, U], [1, 0], [1, A], [1, 0], [150, 0], [1, A], [1, 0], [200, 0], [1, ST], [1, 0], [60, 0], [30, L], [60, L | A], [40, R], [1, B], [1, 0], [40, 0]];
    const run = (seed, sc, saves) => {
      const X = new Sess(S.M);
      X.start(INSTR, { seed, saves });
      const hashes = [], dumps = [];
      for (const [n, m] of sc) for (let i = 0; i < n; i++) { dumps.push(X.tick(m).join(',')); hashes.push(X.fbHash()); }
      return { hashes, dumps };
    };
    const SEEDS = [1, 7, 1234, 99991];   // plan 8.2
    const runs = SEEDS.map((sd) => run(sd, script));
    const a = runs[0];
    check(runs.every((r) => r.hashes.join() === a.hashes.join()), 'the frames of the title, the intro and the hub are identical under the four pinned seeds (' + a.hashes.length + ' ticks)');
    check(runs.every((r) => r.dumps.join('|') === a.dumps.join('|')), 'the state is identical under the four pinned seeds');
    // the recorded G0 -> G1 -> H0 route to the lantern (plan 8.3): frames and state identical under the four seeds
    const route = replays.find((r) => r.name === 'the route to the lantern');
    const rseq = [];
    route.masks.forEach((m) => { if (rseq.length && rseq[rseq.length - 1][1] === m) rseq[rseq.length - 1][0]++; else rseq.push([1, m]); });
    const rr = SEEDS.map((sd) => run(sd, rseq, route.saves));
    check(rr.every((r) => r.hashes.join() === rr[0].hashes.join() && r.dumps.join('|') === rr[0].dumps.join('|')), 'the frames and the state of the G0..H0 route to the lantern are identical under the four pinned seeds (' + rr[0].hashes.length + ' ticks)');
    // the lag and jitter adapters on an open-loop mash replay: a delayed or jittered mash is still a legal mash (no trap, a valid save)
    {
      const mash = replays.find((r) => r.name.indexOf('mash') === 0 && !r.prompt && r.saves);
      if (!mash) throw new Error('no mash replay with a save');
      const variants = [['lag 2', lagMasks(mash.masks, 2)], ['lag 5', lagMasks(mash.masks, 5)], ['jitter seed 3', jitterMasks(mash.masks, 3)]];
      for (const [vn, vm] of variants) {
        let trapped = null;
        S.start(INSTR, { saves: mash.saves });
        try { for (const m of vm) S.tick(m); } catch (e) { trapped = e.message; }
        check(trapped === null && S.slot(6) === 1234 && saveValid(S), 'the mash replay "' + mash.name + '" with ' + vn + ': no trap, the save is valid and nothing is wiped' + (trapped ? ' (' + trapped + ')' : ''));
      }
    }
    const settled = a.dumps.length > 0 && a.dumps[a.dumps.length - 1].split(',')[0] === '1';
    check(settled, 'the scripted walk ends in the Castle (the hub)');
  }

  // ===================================================================================================================
  console.log('romis_castle_test: ' + checks + ' checks, ' + stats.ticks + ' ticks, ' + ((Date.now() - t0) / 1000).toFixed(1) + ' s' + (FULL ? ' (full)' : ' (default)'));
  if (failures) { console.log('romis_castle_test: FAIL (' + failures + ')'); process.exit(1); }
  console.log('romis_castle_test: PASS');
})().catch((e) => { console.log('romis_castle_test: crashed: ' + (e && e.stack || e)); process.exit(1); });
