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

const CONSOLE_CARTS = ['last_ember', 'ember_pong', 'iron_crater', 'tidewatch', 'sunward', 'mosskeep', 'homefire', 'warmlings'];
const MARKET_CARTS = ['glacier_slide', 'star_hopper', 'ember_spark'];
const TAG0 = { homefire: 57, warmlings: 57 };   // slot 63 is their checksum
const BEGIN = '// ---- BEGIN scoreboard.ember (copy of console/carts/last_ember/scoreboard.ember) ----\n';
const END = '// ---- END scoreboard.ember ----\n';
const canonicalPath = path.join(root, 'console/carts/last_ember/scoreboard.ember');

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

function copiesProblems(canonical, sources) {
  const problems = [];
  for (const s of sources) {
    if (s.overlay === null) { problems.push(s.id + ': no overlay copy'); continue; }
    if (s.overlay !== canonical) problems.push(s.id + ': the overlay is not byte-identical to the canonical copy');
    const want = TAG0[s.id] || 58;
    const m = /^const LB_SAV_TAG0: i64 = (\d+);/m.exec(s.rest);
    if (!m) problems.push(s.id + ': LB_SAV_TAG0 is not defined by the cart');
    else if (Number(m[1]) !== want) problems.push(s.id + ': LB_SAV_TAG0 is ' + m[1] + ', want ' + want);
    if (!/^const LB_BOARDS: i64 = [1-4];/m.test(s.rest)) problems.push(s.id + ': LB_BOARDS (1..4) is not defined by the cart');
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
const problems = copiesProblems(canonical, present);
check(problems.length === 0, 'every in-scope cart carries the canonical overlay and its own settings (' + present.length + ' carts)');
for (const p of problems) console.log('       ' + p);

// the copies check has teeth: one flipped byte in one copy, a wrong tag slot for homefire, a stray lb_submit(, a missing setting
{
  const good = { id: 'homefire', overlay: canonical, rest: 'const LB_SAV_TAG0: i64 = 57;\nconst LB_BOARDS: i64 = 4;\n' };
  check(copiesProblems(canonical, [good]).length === 0, 'control: a synthetic good copy passes the copies check');
  const flipped = canonical.slice(0, 100) + String.fromCharCode(canonical.charCodeAt(100) ^ 1) + canonical.slice(101);
  check(copiesProblems(canonical, [Object.assign({}, good, { overlay: flipped })]).length > 0, 'mutation: one flipped byte in a copy fails the copies check');
  check(copiesProblems(canonical, [Object.assign({}, good, { rest: good.rest.replace('= 57', '= 58') })]).length > 0, 'mutation: homefire with LB_SAV_TAG0 = 58 fails the copies check');
  check(copiesProblems(canonical, [Object.assign({}, good, { id: 'ember_pong', rest: good.rest + 'fn x() { lb_submit(b, 1); }' })]).length > 0, 'mutation: a stray lb_submit( outside the overlay fails the copies check');
  check(copiesProblems(canonical, [Object.assign({}, good, { rest: 'const LB_SAV_TAG0: i64 = 57;\n' })]).length > 0, 'mutation: a cart without LB_BOARDS fails the copies check');
}

// ---- 2. the specs
async function main() {
  const specs = fs.readdirSync(path.join(__dirname, 'scoreboards')).filter((f) => f.endsWith('.cjs') && f !== 'harness.cjs').sort();
  const M = await H.openModule(modulePath);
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
