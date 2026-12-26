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
const { Player } = require('./lantern_wall_bots/buttons.cjs');
const Words = require('./lantern_wall_bots/lint_words.cjs');
const { A, B, ST, U, D, SE, R } = lib;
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


// ---- 5: the rules this polish changed, one by one, on fresh sessions ----
async function rules(modjs, bundle) {
  const S = await lib.open(modjs);
  S.start(lib.instrument(bundle));
  S.idle(5);
  const hpOf = (k) => { const r = S.foe(k), o = []; for (let i = 0; i < r.length; i += 4) o.push(r[i + 2]); return o; };
  // the beam burns at most 4 / 6 / 8 foes a pulse (night 3, where the lantern is unlocked; a pile of dustlings with 5 HP)
  for (const [lv, cap] of [[1, 4], [2, 6], [3, 8]]) {
    S.setupNight(2, false); S.idle(1);
    S.build(26, 3, lv, 0, false); S.beginNight();
    S.spawn(1, 16, 12); S.steps(1);
    const hurt = hpOf(1).filter((h) => h < 5).length;
    ok(hurt === cap, 'beam cap: a level ' + lv + ' Glow Lantern burns ' + hurt + ' of 12 foes in a pulse (cap ' + cap + ')');
  }
  // nights 3 and 6 are no longer won by a handful of Dusk builds and then watching
  for (const [n, dusk] of [[2, [[26, 1], [59, 3, 1, 3], [44, 2]]], [5, [[11, 3, 1, 1], [61, 3, 1, 1], [32, 2], [22, 1]]]]) {
    S.setupNight(n, false); S.idle(1);
    const r = P.playPlan(S, { dusk });
    ok(!r.win, 'night ' + (n + 1) + ': a few Dusk builds and then only watching lose (glow ' + r.glow + ', ' + r.gold + ' glimmers unspent)');
  }
  // a level 1 loft cannot hurt a Thimble Guard; level 2 can
  for (const [lv, hurts] of [[1, false], [2, true]]) {
    S.setupNight(0, false); S.idle(1);
    S.build(26, 1, lv, 0, false); S.beginNight();
    S.spawn(3, 16, 1); S.steps(40);
    const h = hpOf(3);
    ok(h.length === 1 && (h[0] < 12) === hurts, 'armour: a level ' + lv + ' loft ' + (hurts ? 'hurts' : 'cannot hurt') + ' a Thimble Guard (hp ' + h[0] + ')');
  }
  // night 4 (the twin stairs) rows are the tightened ones
  S.setupNight(3, false); S.idle(1);
  const rows = S.rows().map((r) => [r[1], r[5]].join('/')).join(' ');
  ok(rows === '60/40 60/40 500/36 900/40 1400/90 1400/90 1400/36', 'night 4: tightened rows (start/spacing) ' + rows);
  // a row's first foe names the gate: one gate says its wave, two say so, and the Ram has its own line
  S.setupNight(0, false); S.idle(1); S.beginNight(); S.steps(70);
  ok(S.st(0).msg === 20, 'gate line: night 1 wave 1 announces itself (msg ' + S.st(0).msg + ')');
  S.setupNight(3, false); S.idle(1); S.beginNight(); S.steps(70);
  ok(S.st(0).msg === 18, 'gate line: two gates on one tick say so (msg ' + S.st(0).msg + ')');
  let ramMsg = -1, beat = 0, endT = -1;
  const plan = Object.assign({}, refs[7], { hook: (SS, t) => { if (t >= 2310 && t < 2400 && ramMsg < 0) ramMsg = SS.st(0).msg; } });
  S.setupNight(7, false); S.idle(1);
  const r8 = P.playPlan(S, plan);
  ok(ramMsg === 17, 'the Ram: its gate has its own line (msg ' + ramMsg + ')');
  ok(r8.win && S.st(0).msg === 16, 'the Ram: its end has its own line (msg ' + S.st(0).msg + ')');
  // the dawn card waits a beat after the last foe
  S.setupNight(0, false); S.idle(1);
  const plan1 = Object.assign({}, refs[0], { hook: (SS) => { const s = SS.st(0); if (s.ph === 1 && s.left === 0 && s.alive === 0) { beat++; endT = SS.endInfo()[0]; } } });
  const r1 = P.playPlan(S, plan1);
  ok(r1.win && beat >= 1 && endT > 0 && endT <= 75, 'dawn beat: the night idles ' + beat + ' samples with nothing left before the card (end timer ' + endT + ')');
  // a lost night 1 with a lazy plan: the card tells how many glimmers were left, and the number blinks when a loft is affordable
  S.setupNight(0, false); S.idle(1);
  const lazy = P.playPlan(S, { dusk: [[26, 1], [47, 1], [44, 1]] });
  ok(!lazy.win && lazy.gold >= 38, 'lost card: three lofts and no more builds lose night 1 with ' + lazy.gold + ' glimmers unspent');
  const rowInk = () => { let n = 0; for (let y = 71; y < 77; y++) for (let x = 22; x < 130; x++) if (S.px(x, y) === 7) n++; return n; };
  S.idle(40);
  const withTip = rowInk();
  S.setGold(5); S.idle(2);
  ok(withTip > 20 && rowInk() === 0, 'lost card: the "YOU HAD n GLIMMERS LEFT" lines show only with a loft affordable (' + withTip + ' lit pixels vs ' + rowInk() + ')');
  const blinkSet = (g) => {
    S.setupNight(0, false); S.idle(1); S.beginNight(); S.setGold(g); S.idle(1);
    const seen = new Set();
    for (let i = 0; i < 40; i++) { S.idle(1); for (let y = 3; y < 10; y++) for (let x = 12; x < 40; x++) seen.add(S.px(x, y)); }
    return seen;
  };
  const rich = blinkSet(60), poor = blinkSet(10);
  ok(rich.has(12) && rich.has(13) && !poor.has(12), 'HUD: the glimmer number blinks AMBER/GLOW at night when a loft is affordable, and not when it is not');
  // the dawn score: glow x 1000 plus a part of 0..999 that early kills raise; unspent glimmers count for nothing
  S.setupNight(2, false); S.idle(1);
  const sc = (glow, gold, early, spawned) => S.dawnScore(glow, gold, early, spawned);
  ok(sc(7, 0, 0, 40) === 7000 && sc(7, 900, 0, 40) === 7000, 'score: glimmers left unspent add nothing (0 foes early: ' + sc(7, 0, 0, 40) + ' with none left, ' + sc(7, 900, 0, 40) + ' with 900)');
  ok(sc(7, 0, 4000, 40) === 7000 + Math.floor(Math.floor(4000 / 40) * 999 / 100), 'score: the early part is the average percent of the way left, scaled to 999 (' + sc(7, 0, 4000, 40) + ')');
  ok(sc(7, 0, 0, 40) < sc(7, 0, 2000, 40) && sc(7, 0, 2000, 40) < sc(7, 0, 4000, 40) && sc(10, 0, 0, 40) > sc(7, 0, 4000, 40), 'score: earlier kills pay more, and one more glow still outweighs the whole early part');
  // a ram's escorts are measured against the ram's own way: dust shed beside the lantern and put out there is not "stopped early"
  // (so letting the ram walk in to farm escorts cannot raise the score)
  S.setupNight(0, false); S.idle(1);
  const near = S.ramEscorts(18, 51), far = S.ramEscorts(18, 17);
  ok(near[1] === 3 && near[2] > 0 && near[2] < 50 && near[0] === 2 * near[2], 'score: two escorts shed with ' + near[2] + ' pct of the ram\'s way left pay that share each, not the full 100 (early sum ' + near[0] + ' of ' + near[1] + ' foes)');
  ok(far[0] > near[0] && far[0] <= 200, 'score: escorts shed farther out pay more (' + far[0] + ' against ' + near[0] + ')');
  // every night: the reference plan's early part is a real reward (at least 100 of 999), and the points are the glow plus exactly that part
  for (let n = 0; n < 8; n++) {
    S.setupNight(n, false); S.idle(1);
    const r = P.playPlan(S, refs[n]);
    const st = S.st(0), e = S.earlyCount(), part = st.score - r.glow * 1000;
    const hoard = S.dawnScore(r.glow, 999, 0, e[1]);   // the same glow, 999 glimmers left unspent, no foe put out early (what not building earns)
    ok(st.score > hoard, 'night ' + (n + 1) + ': the reference plan (' + st.score + ') scores above the same glow without building (' + hoard + ')');
    ok(r.win && part >= 100 && part <= 999, 'night ' + (n + 1) + ': the reference plan scores its glow plus ' + part + ' for early kills (' + Math.round(e[0] / e[1]) + ' pct of the way left), above the same glow without building');
  }
}

// the ending's sunrise and lanterns
async function ending(modjs, bundle) {
  const S = await lib.open(modjs);
  S.start(lib.instrument(bundle), { saves: lib.validBlock({ 1: 1, 2: 8 }) });
  S.idle(5);
  S.setupNight(7, false); S.idle(1);
  const r = P.playPlan(S, refs[7]);
  let s = S.idle(40);
  for (let i = 0; i < 6 && s.mode !== 1; i++) { S.press(A); s = S.idle(6); }
  ok(r.win && s.mode === 1 && s.scene === 1, 'ending: night 8 won and the ending scene shows');
  const lantern = (i) => S.px((i < 4 ? 8 + i * 18 : 98 + (i - 4) * 18) + 2, 49);
  S.idle(30);
  const early = [lantern(0), lantern(7), S.px(1, 40)];
  S.idle(70);
  const mid = [lantern(0), lantern(7)];
  S.idle(330);
  const late = [lantern(0), lantern(7), S.px(1, 40), S.px(1, 52)];
  ok(early[0] === 3 && early[1] === 3 && early[2] !== 9, 'ending: at the start every wall lantern is dark and the dawn has not risen');
  ok(mid[0] === 12 && mid[1] === 3, 'ending: lantern 1 comes on first, lantern 8 is still dark');
  ok(late[0] === 12 && late[1] === 12 && late[2] === 9 && late[3] === 13, 'ending: later all eight are lit and the dawn band shows EMBER over AMBER over GLOW');
}

// ---- 6: the whole game with the buttons only: title, list, cards, wheel, building cards, aim, night menu, dawn cards, ending ----
async function buttons(modjs, bundle) {
  const S = await lib.open(modjs);
  S.start(lib.instrument(bundle));
  const pl = new Player(S);
  pl.s = S.st(0);
  const padsOf = (n) => new Set(P.MAPS[[0, 0, 0, 1, 1, 2, 2, 2][n]].pads);
  // the wheel opens on the first build, then on the kind built last, and B cancels
  S.setupNight(2, false); S.idle(2); pl.s = S.st(0);
  pl.goto(26); pl.press(A);
  ok(pl.s.ui === 1 && pl.s.sel === 1, 'wheel: opens on the first build, not on CANCEL (sel ' + pl.s.sel + ')');
  pl.press(B);
  ok(pl.s.ui === 0 && S.board().length === 0, 'wheel: B cancels and builds nothing');
  pl.goto(59); pl.press(A); pl.press(R); pl.press(R); pl.press(A); pl.press(A);   // a Glow Lantern, aim set
  ok(S.board().length === 1 && S.board()[0].k === 3, 'wheel: RIGHT RIGHT A builds the third kind (' + JSON.stringify(S.board()) + ')');
  pl.goto(26); pl.press(A);
  ok(pl.s.ui === 1 && pl.s.sel === 3, 'wheel: the next wheel opens on the kind built last (sel ' + pl.s.sel + ')');
  pl.press(A);
  ok(S.board().length === 2, 'wheel: A, A builds the same kind again');
  // the full run
  S.start(lib.instrument(bundle)); pl.s = S.st(0); pl.log.length = 0; pl.t = 0;
  for (let g = 0; g < 60 && pl.s.mode !== 3; g++) pl.press(A, 2, 28);
  let lost = 0;
  for (let guard = 0; guard < 200; guard++) {
    const s = pl.s;
    if (s.mode === 3 && s.brief) { pl.press(A); continue; }
    if (s.mode === 3 && s.ph === 0 && s.ui === 0) { pl.playNight(refs[s.night], padsOf(s.night)); continue; }
    if (s.mode === 3 && s.ph === 2) { pl.wait(40); if (pl.s.win === 2) lost++; pl.press(A, 2, 10); continue; }
    if (s.lbopen) break;
    pl.press(A, 2, 28);
  }
  ok(pl.s.cleared === 8 && pl.s.lbopen === 1, 'buttons only: all eight nights cleared and the scoreboard reached (' + lost + ' lost attempts, ' + pl.t + ' ticks)');
  ok(S.other.length === 0, 'buttons only: no trap and no stray log line');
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

  await rules(modjs, bundle);
  await ending(modjs, bundle);
  await buttons(modjs, bundle);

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
