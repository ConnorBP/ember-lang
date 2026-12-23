// lantern_wall_test.cjs - LANTERN WALL, lean checks through the console ABI (node, the committed web module):
//   1. lint: forbidden words and pronouns in the cart, its tests and bots; palette index f (TIDE) only in romi_art
//   2. a scripted run from NEW GAME through all eight nights to the ending and the scoreboard, with real button presses for the menus
//   3. a long random-input run on the real (1M/10M) limits: no trap, every tick inside the per-tick budget
//   4. the save survives a restart (cold start with the same save slots): CONTINUE lands on the next night, the ending is remembered
// usage: node lantern_wall_test.cjs [root] [module.js]
'use strict';
const fs = require('fs');
const path = require('path');
const root = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const lib = require('./lantern_wall_bots/lib.cjs');
const P = require('./lantern_wall_bots/plans.cjs');
const refs = require('./lantern_wall_bots/refs.cjs');
const Words = require('./lantern_wall_bots/lint_words.cjs');
const { A, B, ST, U, D, SE } = lib;
const BUDGET = 1000000, TARGET = 300000;
let fails = 0;
const ok = (c, m) => { if (!c) { fails++; console.log('FAIL: ' + m); } else console.log('ok: ' + m); };

function lint() {
  const dir = path.join(root, 'console/carts/lantern_wall');
  const files = fs.readdirSync(dir).filter((f) => f.endsWith('.ember')).map((f) => path.join(dir, f));
  const bots = path.join(root, 'console/tests/lantern_wall_bots');
  fs.readdirSync(bots).filter((f) => f !== 'lint_words.cjs').forEach((f) => files.push(path.join(bots, f)));
  files.push(path.join(root, 'console/tests/lantern_wall_test.cjs'));
  let bad = 0;
  for (const f of files) {
    const t = fs.readFileSync(f, 'utf8');
    for (const h of [...Words.scanForbidden(t), ...Words.scanPronouns(t)]) { bad++; console.log('  word "' + h.word + '" in ' + path.basename(f) + ':' + h.line); }
    if (!f.endsWith('romi_art.ember') && f.endsWith('.ember')) {
      // sprite text: any row of palette characters containing f
      const m = t.match(/sprite\(r"""[\s\S]*?"""/g) || [];
      for (const s of m) if (/^[0-9a-f.]*f[0-9a-f.]*$/m.test(s.replace(/sprite\(r"""/, '').split('\n').filter((l) => /^[0-9a-f.]{4,}$/.test(l.trim())).map((l) => l.trim()).join('\n'))) { bad++; console.log('  TIDE (f) in a sprite in ' + path.basename(f)); break; }
    }
  }
  ok(bad === 0, 'lint: no forbidden word, pronoun or stray TIDE sprite in ' + files.length + ' files');
}

async function main() {
  lint();
  const modjs = path.resolve(process.argv[3] || path.join(root, 'web/console/ember_console.js'));
  const bundle = fs.readFileSync(path.join(root, 'console/carts/lantern_wall.ember'), 'utf8');

  // ---- 2 + 4: the scripted run, then a restart ----
  const S = await lib.open(modjs);
  S.start(lib.instrument(bundle));
  let s = S.idle(10), ticks = 10, last = '', sawEnding = false, sawBoard = false, lost = 0;
  let SS = S; const press = (m) => { s = SS.press(m); ticks += 4; };
  press(A); // NEW GAME
  const nightsWon = new Set();
  for (let guard = 0; guard < 400; guard++) {
    s = S.idle(30); ticks += 30;
    if (s.lbopen) { sawBoard = true; break; }
    if (s.mode === 1 && s.scene === 1) sawEnding = true;
    if (s.mode === 3 && s.brief) { press(A); continue; }
    if (s.mode === 3 && s.ph === 0 && s.ui === 0) {
      const n = s.night, r = P.playPlan(S, refs[n]); ticks += r.steps;
      if (r.win) nightsWon.add(n); else lost++;
      continue;
    }
    press(A);
  }
  ok(nightsWon.size === 8, 'scripted run: all eight nights won (' + nightsWon.size + ', ' + lost + ' lost attempts)');
  ok(sawEnding && sawBoard, 'scripted run: the ending scene and then the scoreboard are reached');
  ok(s.cleared === 8, 'scripted run: save says eight nights cleared');
  console.log('scripted run: ' + ticks + ' ticks (' + Math.round(ticks / 3600) + ' min of play at 60 per second), score ' + s.score);
  ok(Math.max(...S.units) <= BUDGET, 'scripted run: max units in a tick ' + Math.max(...S.units) + ' <= ' + BUDGET);

  // restart: a fresh module state with the same save slots
  const saved = S.slots();
  const S2 = await lib.open(modjs);
  S2.start(lib.instrument(bundle), { saves: saved.map((v, i) => [i, v]) });
  s = S2.idle(10);
  ok(s.mode === 0 || s.mode === 1 || s.mode === 2 || s.mode === 3, 'restart: the cart starts with the saved slots');
  SS = S2;
  const m = S2.slots();
  ok(m[0] === saved[0] && m[2] === saved[2] && m[3] === saved[3] && m[4] === saved[4], 'restart: the save slots survive (magic, nights, stars, best scores)');
  // CONTINUE from the title lands in the night list with every night cleared
  press(A); s = S2.idle(40);
  ok(s.mode === 2 && s.cleared === 8, 'restart: CONTINUE opens the night list with eight nights cleared');

  // ---- 3: a long random-input run on the real limits ----
  const S3 = await lib.open(modjs);
  S3.start(bundle, { real: true });
  let seed = 12345; const rnd = () => { seed = (Math.imul(seed, 1103515245) + 12345) >>> 0; return seed >>> 16; };
  let mask = 0, hold = 0, N = +process.env.LW_RANDOM_TICKS || 40000;
  for (let i = 0; i < N; i++) {
    if (hold-- <= 0) { hold = 1 + rnd() % 12; const r = rnd() % 10; mask = r < 3 ? 0 : (1 << (rnd() % 8)) | (rnd() % 3 === 0 ? 1 << (rnd() % 8) : 0); }
    S3.tick(mask);
  }
  const mx = Math.max(...S3.units);
  ok(S3.other.length === 0, 'random run: ' + N + ' ticks, no trap and no stray log line');
  ok(mx <= BUDGET, 'random run: max units in a tick ' + mx + ' (budget ' + BUDGET + ', aim ' + TARGET + ')');
  ok(mx <= TARGET, 'random run: inside the 300k aim');

  // ---- 3b: the biggest affordable hedge maze, sold at once and rebuilt, on the real limits ----
  {
    const S4 = await lib.open(modjs);
    S4.start(lib.instrument(bundle), { real: true });
    S4.idle(5); S4.setupNight(5, false); S4.idle(2);
    let hedges = 0;
    for (const x of [8, 7, 6, 5, 4, 3, 2, 1]) for (const y of [0, 1, 2, 3, 4, 5, 6, 7]) {
      if (hedges >= 32) break;
      const cc = y * 10 + x; S4.setGold(99999);
      if (S4.build(cc, 5, 1, 0, true) === 0) hedges++;
    }
    ok(hedges >= 28, 'big maze: ' + hedges + ' hedges placed on the court');
    S4.setGold(260); S4.idle(2);
    S4.remember(); S4.units.length = 0;
    S4.press(ST); S4.press(D); S4.press(D); S4.press(A); S4.idle(4);
    ok(S4.board().length === 0, 'big maze: SELL EVERYTHING cleared the board');
    ok(S4.other.length === 0 && Math.max(...S4.units) <= BUDGET, 'big maze: SELL EVERYTHING max ' + Math.max(...S4.units) + ' units');
    S4.units.length = 0; S4.setGold(260);
    S4.press(SE); S4.idle(4);
    ok(S4.board().length === hedges, 'big maze: REBUILD LAST BOARD put back ' + S4.board().length + ' of ' + hedges);
    ok(S4.other.length === 0 && Math.max(...S4.units) <= BUDGET, 'big maze: REBUILD max ' + Math.max(...S4.units) + ' units');
    S4.units.length = 0; S4.press(ST); S4.press(D); S4.press(D); S4.press(A); S4.idle(4);
    ok(S4.board().length === 0 && Math.max(...S4.units) <= BUDGET, 'big maze: SELL EVERYTHING after REBUILD max ' + Math.max(...S4.units) + ' units');
  }
}

main().then(() => { console.log(fails ? 'lantern_wall_test: FAIL' : 'lantern_wall_test: PASS'); process.exit(fails ? 1 : 0); }).catch((e) => { console.log('FAIL', e.stack); process.exit(1); });
