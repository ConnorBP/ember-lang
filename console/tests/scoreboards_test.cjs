'use strict';
// scoreboards_test.cjs <repo root> <module.js>
// The Global Scoreboard on every game (docs/ROADMAP.md, "Global Scoreboards for Every Game").
//   1. the copies check: the overlay (console/carts/last_ember/scoreboard.ember) is byte-identical in every cart that
//      carries it (a market cart carries it between the BEGIN and END marker lines), every cart sets LB_SAV_TAG0 and
//      LB_BOARDS itself, and lb_submit( appears only inside the overlay's lb_ui_submit_now
//   2. every spec console/tests/scoreboards/<cart>.cjs (harness.cjs is the shared part). Each spec drives its cart
//      through the console ABI from node: offline, the title and the run-end screen, one submit per finished run,
//      the cart's metric, and a negative control for each check (the fix removed makes it fail).
// SCOREBOARDS_ONLY=<cart> runs one spec (and still the copies check). SCOREBOARDS_PARTIAL=1 lets a cart that has no
// overlay yet pass the copies check (for work in progress; the gate does not set it).
// The cart sources are read from console/carts and market/carts, so this does not need the module to be rebuilt.
const fs = require('fs');
const path = require('path');
const H = require('./scoreboards/harness.cjs');

const root = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const modulePath = path.resolve(process.argv[3] || path.join(root, 'web/console/ember_console.js'));
const ONLY = process.env.SCOREBOARDS_ONLY || '';
const PARTIAL = process.env.SCOREBOARDS_PARTIAL === '1';

const CONSOLE_CARTS = ['last_ember', 'ember_pong', 'iron_crater', 'tidewatch', 'sunward', 'mosskeep', 'homefire', 'warmlings',
  'ember_pinball', 'cinder_run', 'blaze_maze', 'ridge_run', 'updraft',
  'wyrm_grid', 'lantern_cross', 'kiln_stack', 'drift_rock', 'prism_break', 'steamworks', 'glasskey_hall',
  'ember_brawl', 'wildfire_karts'];   // the six before glasskey_hall set their own palette: overlay v3; glasskey_hall is Romi's: the overlay without colour 15; the last two draw their own values (scoreboard_own.cjs)
const MARKET_CARTS = ['glacier_slide', 'star_hopper', 'ember_spark'];
const TAG0 = { homefire: 57, warmlings: 57 };   // slot 63 is their checksum
const BEGIN = '// ---- BEGIN scoreboard.ember (copy of console/carts/last_ember/scoreboard.ember) ----\n';
const END = '// ---- END scoreboard.ember ----\n';
const canonicalPath = path.join(root, 'console/carts/last_ember/scoreboard.ember');
const canonicalV3Path = path.join(root, 'console/shared/scoreboard_v3.ember');   // overlay v3: the carts that set their own palette
const Own = require(path.join(root, 'console/shared/scoreboard_own.cjs'));   // the rule that makes the overlay of the games that draw their own values from v3
const marketLegacyV2Path = path.join(root, 'console/tests/scoreboards/market_legacy_v2.ember'); // frozen signed overlay for legacy Market carts until re-signed

const failures = [];
const check = (ok, what) => { if (!ok) { failures.push(what); console.log('  FAIL ' + what); } else console.log('  ok   ' + what); };

// ---- 1. the copies check, on a map { id: { overlay: string|null, rest: string } } so it can also run on mutated copies
function loadSources(id) {
  const dir = path.join(root, 'console/carts', id);
  if (fs.existsSync(dir)) {
    const ov = path.join(dir, 'scoreboard.ember');
    const files = fs.readdirSync(dir).filter((f) => f.endsWith('.ember') && f !== 'scoreboard.ember').sort();
    return {
      id,
      overlay: fs.existsSync(ov) ? fs.readFileSync(ov, 'utf8') : null,
      rest: files.map((f) => fs.readFileSync(path.join(dir, f), 'utf8')).join('\n'),
    };
  }
  const src = fs.readFileSync(path.join(root, 'market/carts', id, 'cart.ember'), 'utf8');
  const b = src.indexOf(BEGIN);
  const e = src.indexOf(END);
  if (b < 0 || e < b) return { id, overlay: null, rest: src };
  return { id, overlay: src.slice(b + BEGIN.length, e), rest: src.slice(0, b) + src.slice(e + END.length) };
}

// A cart takes overlay v3 exactly when its own text calls palette(, palette_fade( or palette_set( (the calls that make the
// device drop a palette on a hot swap, console_device.cpp), and keeps v2 otherwise, so a cart that does not set colours keeps its
// text, its hash and its scoreboard entries.
function usesV3(s) { return /\bpalette(_fade|_set)?\(/.test(s.rest); }
// Romi's games keep the colour 15 (TIDE, Romi's wings) for Romi: their overlay is the canonical v2 with every use of colour 15
// turned into colour 14, so a copy that is not exactly that, or still draws a 15, is wrong
const ROMI_CARTS = ['glasskey_hall'];
function noTide(t) { return t.replace(/color\(15\)/g, 'color(14)').replace(/is_me \? 15 :/g, 'is_me ? 14 :'); }
function drawsTide(t) { return /color\(15\)|\? 15 :/.test(t); }
function copiesProblems(canonical, sources, canonicalV3, marketLegacyV2) {
  const problems = [];
  for (const s of sources) {
    if (s.overlay === null) { problems.push(s.id + ': no overlay copy'); continue; }
    if (Own.GAMES.includes(s.id)) {
      if (s.overlay !== Own.ownOverlay(canonicalV3 || '')) problems.push(s.id + ': the game draws its own values: the overlay must be what console/shared/scoreboard_own.cjs makes of v3, byte for byte');
      for (const need of [/^const LB_LOW: bool = (true|false);/m, /^fn lb_cart_value\(v: i64\) \{/m, /^fn lb_cart_value_w\(v: i64\) -> i64 \{/m, /^fn lb_cart_unit\(\) \{/m]) if (!need.test(s.rest)) problems.push(s.id + ': the game does not say how its values are drawn (' + need.source.slice(1, 26) + ')');
    } else if (ROMI_CARTS.includes(s.id)) {
      if (s.overlay !== noTide(canonical)) problems.push(s.id + ': Romi\'s game: the overlay must be the canonical one with colour 15 turned into 14, byte for byte');
      if (drawsTide(s.overlay)) problems.push(s.id + ': the overlay draws colour 15 (Romi\'s)');
    } else if (MARKET_CARTS.includes(s.id) && marketLegacyV2 !== undefined) {
      if (s.overlay !== canonical && s.overlay !== marketLegacyV2) problems.push(s.id + ': the signed market cart overlay matches neither canonical v2 nor frozen legacy v2');
    } else if (canonicalV3 !== undefined && usesV3(s)) {
      if (s.overlay !== canonicalV3) problems.push(s.id + ': the cart sets its own palette and must carry overlay v3 byte for byte');
    } else if (s.overlay !== canonical) problems.push(s.id + ': the overlay is not byte-identical to the canonical copy' + (canonicalV3 !== undefined && s.overlay === canonicalV3 ? ' (it carries v3 but does not call palette()' + ')' : ''));
    const want = TAG0[s.id] || 58;
    const m = /^const LB_SAV_TAG0: i64 = (\d+);/m.exec(s.rest);
    if (!m) problems.push(s.id + ': LB_SAV_TAG0 is not defined by the cart');
    else if (Number(m[1]) !== want) problems.push(s.id + ': LB_SAV_TAG0 is ' + m[1] + ', want ' + want);
    if (!/^const LB_BOARDS: i64 = [1-8];/m.test(s.rest)) problems.push(s.id + ': LB_BOARDS (1..8) is not defined by the cart');
    if (s.rest.includes('lb_submit(')) problems.push(s.id + ': lb_submit( appears outside the overlay');
    const at = s.overlay.indexOf('fn lb_ui_submit_now');
    const end = s.overlay.indexOf('\nfn ', at + 1);
    const before = s.overlay.slice(0, at), inside = s.overlay.slice(at, end), after = s.overlay.slice(end);
    if (before.includes('lb_submit(') || after.includes('lb_submit(')) problems.push(s.id + ': lb_submit( appears outside lb_ui_submit_now');
  }
  return problems;
}

console.log('-- 1. copies check');
if (!fs.existsSync(canonicalPath)) throw new Error('missing ' + canonicalPath);
const canonical = fs.readFileSync(canonicalPath, 'utf8');
const present = [];
for (const id of CONSOLE_CARTS.concat(MARKET_CARTS)) {
  const s = loadSources(id);
  if (s.overlay === null && PARTIAL) { console.log('  skip ' + id + ' (no overlay yet; SCOREBOARDS_PARTIAL=1)'); continue; }
  present.push(s);
}
if (!fs.existsSync(canonicalV3Path)) throw new Error('missing ' + canonicalV3Path);
const canonicalV3 = fs.readFileSync(canonicalV3Path, 'utf8');
const marketLegacyV2 = fs.existsSync(marketLegacyV2Path) ? fs.readFileSync(marketLegacyV2Path, 'utf8') : undefined;
const problems = copiesProblems(canonical, present, canonicalV3, marketLegacyV2);
check(problems.length === 0, 'every in-scope cart carries the canonical overlay and its own settings (' + present.length + ' carts)');
for (const p of problems) console.log('       ' + p);

// the copies check has teeth: one flipped byte in one copy, a wrong tag slot for homefire, a stray lb_submit(, a missing setting
{
  const good = { id: 'homefire', overlay: canonical, rest: 'const LB_SAV_TAG0: i64 = 57;\nconst LB_BOARDS: i64 = 4;\n' };
  check(copiesProblems(canonical, [good], canonicalV3).length === 0, 'control: a synthetic good copy passes the copies check');
  // v3 is v2 with the colours routed through palette_ui: everything before the draw function is the same text
  const body = (t) => t.slice(t.indexOf('const LB_ALPHA_COUNT'), t.indexOf(t.includes('// v3: every colour') ? '// v3: every colour' : 'fn lb_ui_draw'));
  check(body(canonical).length > 5000 && body(canonical) === body(canonicalV3), 'overlay v3 equals v2 up to its draw function (' + body(canonical).length + ' bytes)');
  check(/fn lb_c\(slot: i64\) \{ color\(palette_ui\(slot\)\); \}/.test(canonicalV3) && !/^\s*color\(/m.test(canonicalV3.slice(canonicalV3.indexOf('fn lb_ui_draw'))), 'overlay v3 draws only through lb_c (palette_ui), never color( directly');
  const pal = { id: 'blockish', overlay: canonicalV3, rest: 'const LB_SAV_TAG0: i64 = 58;\nconst LB_BOARDS: i64 = 1;\nfn boot() { palette("default"); }\n' };
  check(copiesProblems(canonical, [pal], canonicalV3).length === 0, 'control: a cart that calls palette( with overlay v3 passes the copies check');
  check(copiesProblems(canonical, [Object.assign({}, pal, { overlay: canonical })], canonicalV3).length > 0, 'mutation: a cart that calls palette( with overlay v2 fails the copies check');
  check(copiesProblems(canonical, [Object.assign({}, pal, { rest: pal.rest.replace('palette("default")', 'light(3)') })], canonicalV3).length > 0, 'mutation: a cart that does not call palette( with overlay v3 fails the copies check');
  check(copiesProblems(canonical, [Object.assign({}, pal, { rest: pal.rest.replace('palette("default")', 'palette_fade(x, 3)') })], canonicalV3).length === 0, 'control: palette_fade( counts as setting a palette');
  check(!drawsTide(noTide(canonical)) && drawsTide(canonical), 'Romi: the colour-15 transform removes every colour 15 from the overlay (and the canonical overlay has them)');
  const romi = { id: 'glasskey_hall', overlay: noTide(canonical), rest: good.rest.replace('= 57', '= 58') };
  check(copiesProblems(canonical, [romi], canonicalV3).length === 0, 'control: Romi\'s game with the colour-15-free overlay passes the copies check');
  check(copiesProblems(canonical, [Object.assign({}, romi, { overlay: canonical })], canonicalV3).length > 0, 'mutation: Romi\'s game with the canonical overlay (it draws colour 15) fails the copies check');
  check(copiesProblems(canonical, [Object.assign({}, romi, { overlay: noTide(canonical).replace('color(14); cursor(48, 28); text("SUBMITTED!")', 'color(15); cursor(48, 28); text("SUBMITTED!")') })], canonicalV3).length > 0, 'mutation: Romi\'s game with one colour 15 put back fails the copies check');
  // the games that draw their own values: what the rule gives passes, v3 itself and a copy with one byte changed do not, nor does a game that does not say how
  const own = { id: Own.GAMES[0], overlay: Own.ownOverlay(canonicalV3), rest: pal.rest + 'const LB_LOW: bool = true;\nfn lb_cart_value(v: i64) { num(v); }\nfn lb_cart_value_w(v: i64) -> i64 { return 4; }\nfn lb_cart_unit() { }\n' };
  check(copiesProblems(canonical, [own], canonicalV3).length === 0, 'control: a game that draws its own values with the overlay of the rule passes the copies check');
  check(!/lb_c\(15\)|\? 15 :|\blight\(/.test(own.overlay) && /lb_c\(15\)/.test(canonicalV3), 'the overlay of the rule draws no colour 15 and lights nothing');
  check(copiesProblems(canonical, [Object.assign({}, own, { overlay: canonicalV3 })], canonicalV3).length > 0, 'mutation: such a game with overlay v3 as it is fails the copies check');
  check(copiesProblems(canonical, [Object.assign({}, own, { overlay: own.overlay.replace('"POSTED! RANK #"', '"POSTED! RANG #"') })], canonicalV3).length > 0, 'mutation: one changed letter in such a copy fails the copies check');
  check(copiesProblems(canonical, [Object.assign({}, own, { rest: own.rest.replace('const LB_LOW', 'const LB_LAW') })], canonicalV3).length > 0, 'mutation: a game that does not say which value is the best one fails the copies check');
  let stale = false; try { Own.ownOverlay(canonicalV3.replace('text("PTS ");', 'text("POINTS ");')); } catch (e) { stale = /overlay v3 has changed/.test(e.message); }
  check(stale, 'mutation: a v3 in which the rule does not find its place any more is noticed');
  const flipped = canonical.slice(0, 100) + String.fromCharCode(canonical.charCodeAt(100) ^ 1) + canonical.slice(101);
  check(copiesProblems(canonical, [Object.assign({}, good, { overlay: flipped })]).length > 0, 'mutation: one flipped byte in a copy fails the copies check');
  check(copiesProblems(canonical, [Object.assign({}, good, { rest: good.rest.replace('= 57', '= 58') })]).length > 0, 'mutation: homefire with LB_SAV_TAG0 = 58 fails the copies check');
  check(copiesProblems(canonical, [Object.assign({}, good, { id: 'ember_pong', rest: good.rest + 'fn x() { lb_submit(b, 1); }' })]).length > 0, 'mutation: a stray lb_submit( outside the overlay fails the copies check');
  check(copiesProblems(canonical, [Object.assign({}, good, { rest: 'const LB_SAV_TAG0: i64 = 57;\n' })]).length > 0, 'mutation: a cart without LB_BOARDS fails the copies check');
}

// ---- 2. the specs
// Every in-scope cart has a spec, and SCOREBOARDS_ONLY names exactly one of them: a deleted spec file or a misspelt
// selector must fail the run, not pass it with nothing run.
function specProblems(specFiles, only) {
  const problems = [];
  const have = new Set(specFiles.map((f) => f.replace(/\.cjs$/, '')));
  for (const id of CONSOLE_CARTS.concat(MARKET_CARTS)) {
    if (!have.has(id)) problems.push(id + ': no spec console/tests/scoreboards/' + id + '.cjs');
  }
  if (only && !have.has(only)) problems.push('SCOREBOARDS_ONLY=' + only + ' matches no spec');
  return problems;
}
const everySpec = CONSOLE_CARTS.concat(MARKET_CARTS).map((id) => id + '.cjs');
check(specProblems(everySpec, '').length === 0 && specProblems(everySpec, 'last_ember').length === 0, 'control: a full spec list and a real SCOREBOARDS_ONLY pass the spec check');
check(specProblems(everySpec.filter((f) => f !== 'tidewatch.cjs'), '').length > 0, 'mutation: a deleted spec file fails the spec check');
check(specProblems(everySpec, 'no_such_cart').length > 0, 'mutation: SCOREBOARDS_ONLY naming no spec fails the spec check');

async function main() {
  const specs = fs.readdirSync(path.join(__dirname, 'scoreboards')).filter((f) => f.endsWith('.cjs') && f !== 'harness.cjs').sort();
  const specProbs = specProblems(specs, ONLY);
  check(specProbs.length === 0, 'every in-scope cart has a spec' + (ONLY ? ' and SCOREBOARDS_ONLY=' + ONLY + ' matches one' : ''));
  for (const p of specProbs) console.log('       ' + p);
  const M = await H.openModule(modulePath);
  // the harness has teeth: a negative control whose patched cart does not compile must not count as biting
  {
    const src = H.readCart(root, 'last_ember');
    const loads = (s, say) => { H.loadCart(M, { src: s, online: true, seed: 42 }); say(true, 'loaded'); };
    const broken = H.patchSource(src, ['fn lb_ui_tag_len() -> i64 {', 'fn lb_ui_tag_len() -> i64 {\n    sbx_no_such_name();']);
    const rb = H.runCheck(loads, broken);
    check(!rb.ok && !H.controlBites(rb), 'harness: a control whose patched cart does not compile is not accepted as biting (' + (rb.fails[0] || '').slice(0, 60) + ')');
    const ok = H.runCheck(loads, src);
    check(ok.ok, 'harness: the unpatched cart loads');
    const behaviour = H.runCheck((s, say) => say(false, 'a behaviour failure'), src);
    check(H.controlBites(behaviour), 'harness: a behaviour failure counts as a control biting');
  }
  for (const f of specs) {
    const id = f.replace(/\.cjs$/, '');
    if (ONLY && ONLY !== id) continue;
    console.log('-- 2. ' + id);
    const t0 = Date.now();
    await require('./scoreboards/' + f)({ root, M, H, check, id });
    console.log('   (' + id + ': ' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
  }
  if (failures.length) {
    console.log('scoreboards_test: FAIL (' + failures.length + ')');
    for (const x of failures) console.log('  - ' + x);
    process.exit(1);
  }
  console.log('scoreboards_test: PASS');
}
main().catch((e) => { console.error(e); process.exit(2); });
