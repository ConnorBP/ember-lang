'use strict';
// steamworks_test.cjs <repo root> <module.js> [--full] [--levels 1,5,13]
// STEAMWORKS (19 chambers). Prints "steamworks_test: PASS" when everything held.
//   1. the same simulation: the cart and the reference (console/tests/steamworks_ref) agree step by step (diff.cjs, 13 scenes and every
//      solution and every obvious try)
//   2. every chamber, on the cart: the solution wins; every obvious try of the chamber loses; nothing moves before the first action
//      (900 idle steps, no win); the solution with human hands (6..50 steps between two moves, the waits of the solution jittered) wins
//      every time (8 runs, 40 with --full); a tick with the game's drawing stays under the pinned unit ceiling
//   3. the dull players (dull.cjs): open everything, dig everything, plug everything, do nothing, the known exploits of the review and
//      200 random players; a chamber marked `open` in the reference is a known design problem and is printed as OPEN
//   4. through the console ABI with real button masks and real saves: title, level select, a chamber won by hand (stars and mark
//      saved, the next two chambers open), take back (SELECT tap) and instant restart (SELECT hold), the hint menu, the old 30-chamber
//      save (stars kept, act open, the one-time note), the level-select pager
//   --full also runs the spot sweep (sweep.cjs: every other spot for every clay and dig of every solution).
const fs = require('fs');
const path = require('path');
const { spawnSync } = require('child_process');
const argv = process.argv.slice(2);
const flag = (n) => argv.includes(n);
const opt = (n) => { const i = argv.indexOf(n); return i >= 0 ? argv[i + 1] : null; };
const pos = argv.filter((a, i) => !a.startsWith('--') && !['--levels'].includes(argv[i - 1]));
const root = path.resolve(pos[0] || path.join(__dirname, '..', '..'));
const modulePath = path.resolve(pos[1] || path.join(root, 'web/console/ember_console.js'));
const FULL = flag('--full');
const bots = path.join(__dirname, 'steamworks_bots');
const CH = require(path.join(bots, 'chamber.cjs'));
const ABI = require(path.join(bots, 'abi.cjs'));
const pins = JSON.parse(fs.readFileSync(path.join(__dirname, 'steamworks_pins.json'), 'utf8'));
// the wasm2js fallback module is about ten times slower than the wasm one: its sub-runs get two hours, the wasm module fifteen minutes
const SUB_TIMEOUT = /_js\.js$/.test(modulePath) ? 7200000 : 2700000;   // a slow CI runner needs more than 15 minutes for one part
const failures = [];
const check = (ok, what) => { if (!ok) { failures.push(what); console.log('  FAIL ' + what); } else console.log('  ok   ' + what); };
const sub = (script, args) => { const r = spawnSync(process.execPath, [path.join(bots, script), root, ...args], { encoding: 'utf8', maxBuffer: 1 << 28, timeout: SUB_TIMEOUT }); if (r.error) console.log('  ' + script + ' did not finish: ' + (r.error.code === 'ETIMEDOUT' ? 'stopped after ' + SUB_TIMEOUT / 1000 + ' s (a slow machine, not a wrong answer)' : r.error.message)); return { rc: r.status, out: (r.stdout || '') + (r.stderr || '') }; };
let seed = 99; const rnd = (n) => { seed = (seed * 1103515245 + 12345) & 0x7fffffff; return Math.floor((seed / 0x80000000) * n); };

(async () => {
  const t0 = Date.now();
  const sel = opt('--levels') ? opt('--levels').split(',').map(Number) : CH.levels.map((l, i) => i + 1);
  // ---- 1. same simulation
  console.log('1. the cart equals the reference');
  { const r = sub('diff.cjs', [modulePath, '--levels', 'all']); const m = r.out.match(/(\d+) cases/); check(r.rc === 0 && /steamworks_diff: PASS/.test(r.out), 'diff.cjs: ' + (m ? m[1] : '?') + ' cases identical step by step'); if (r.rc !== 0) console.log(r.out.split('\n').filter((l) => /FAIL|DIFF|first difference/.test(l)).slice(0, 6).join('\n')); }
  // ---- 2. every chamber on the cart
  console.log('2. every chamber');
  const h = await CH.open({});
  console.log('   back end ' + (h.backend === 3 ? 'compiled' : 'interpreter'));
  const NR = CH.levels.length;                                                  // the practice pieces come after the chambers: n = NR + 1, ...
  for (const n of sel.concat(opt('--levels') ? [] : CH.pieces.map((p, i) => NR + i + 1))) {
    const L = CH.all[n - 1]; const tag = (n > NR ? 'P' + (n - NR) : 'L' + n) + ' ' + L.id;
    const sol = CH.playChamber(h, n, L.solution, false, 6);
    check(sol.won, tag + ': solution wins in ' + sol.steps + ' steps');
    if (L.noSign) check(sol.lost < 3, tag + ': no SPILLED sign on the winning line (' + sol.lost + ' cells lost, the sign needs 3)');
    for (const t in L.tries || {}) { const r = CH.playChamber(h, n, L.tries[t], false, 6); check(!r.won, tag + ': try "' + t + '" loses (' + r.goals.map((g) => g[0] + '/' + g[1]).join(' ') + ')'); }
    const idle = CH.playChamber(h, n, [900], false, 6); check(!idle.won && idle.hash0 === idle.hash1, tag + ': nothing moves and nothing wins before the first action (the grid after 20 steps equals the grid after ' + idle.steps + ')');
    let hands = 0; const runs = FULL ? 40 : 8;
    for (let k = 0; k < runs; k++) {
      const seq = []; L.solution.forEach((q) => { if (typeof q === 'number') seq.push(q + rnd(1 + (q >> 1)) - (q >> 3)); else if (q === 'rest' || /^g\d/.test(q)) seq.push(q); else { seq.push(rnd(45)); seq.push(q); } });
      if (CH.playChamber(h, n, seq, false, 6).won) hands++;
    }
    check(hands === runs, tag + ': solution with human hands wins ' + hands + '/' + runs);
    const d = CH.playChamber(h, n, L.solution, true, 6);
    const pin = pins[L.id];
    check(pin !== undefined && d.units.max <= pin, tag + ': whole tick with drawing, max ' + d.units.max + ' units' + (pin !== undefined ? ' (pin ' + pin + ', budget 2000000)' : ' (no pin)'));
  }
  // ---- 3. the dull players
  console.log('3. the dull players');
  { const r = sub('dull.cjs', [...(opt('--levels') && sel.length === 1 ? ['--level', String(sel[0])] : []), '--random', FULL ? '200' : '60', '--module', modulePath]); const open = r.out.split('\n').filter((l) => /^OPEN /.test(l)).map((l) => l.slice(5, 30).trim());
    console.log(r.out.split('\n').filter((l) => /^(FAIL|OPEN|ok)/.test(l)).map((l) => '   ' + l).join('\n'));
    check(r.rc === 0 && /dull: PASS/.test(r.out), 'dull players lose' + (open.length ? ' (known open design problems: ' + open.join(', ') + ')' : '')); }
  if (FULL) { const r = sub('sweep.cjs', ['--stride', '2']); console.log(r.out.split('\n').filter((l) => /^(FAIL|ok)/.test(l)).map((l) => '   ' + l).join('\n')); check(r.rc === 0, 'spot sweep'); }
  // ---- 4. the console ABI with real masks
  console.log('4. the console ABI');
  const src = ABI.instrument(fs.readFileSync(path.join(root, 'console/carts/steamworks.ember'), 'utf8'));
  const M = await require(modulePath)();
  const s = new ABI.Sess(M);
  const { BTN, MODE } = ABI;
  s.clearSaves(); s.setSlot(47, 1073741824 + (1023 << 20)); s.boot(src, true);          // all practice pieces skipped: section 5 tests them
  let st = s.ticks(3, 0);
  check(st.mode === MODE.title, 'boots to the title');
  check(st.unlocked === 2, 'fresh game: two chambers open');
  // title -> LEVEL SELECT -> chamber 1
  s.press(BTN.D); st = s.press(BTN.A);
  check(st.mode === MODE.select && st.sel === 0, 'title -> level select, cursor on the first unsolved chamber');
  s.press(BTN.R); st = s.press(BTN.R);
  check(st.sel === 2, 'the pager walks right (chamber 3 is locked)');
  s.press(BTN.A); st = s.tick(0);
  check(st.mode === MODE.select, 'a locked chamber does not start');
  s.press(BTN.L); s.press(BTN.L); st = s.press(BTN.A);
  check(st.mode === MODE.play && st.lv === 0, 'chamber 1 starts from the menu, entry tick ' + s.units[s.units.length - 2] + ' units');
  check(s.units[s.units.length - 2] < 900000, 'the entry tick is under 900,000 units (measured 765,000 after the cheaper array indexing; the console budget is 2,000,000)');
  // hint menu: START, DOWN, A shows the first hint, again the second
  s.ticks(20, 0); s.press(BTN.START); s.press(BTN.D); st = s.press(BTN.A);
  check(st.hintN === 1 && st.paused === 0, 'HINT shows the first line and returns to the chamber');
  s.press(BTN.START); s.press(BTN.D); st = s.press(BTN.A);
  check(st.hintN === 2, 'a second HINT shows the principle');
  // take back and restart
  const L1 = CH.levels[0]; const [kind, ax, ay] = L1.act.right;
  s.ticks(60, 0); s.goto(ax, ay);
  st = s.ticks(4, BTN.A); check(st.moves === 1, 'a dig is one move');
  st = s.press(BTN.SELECT); check(st.moves === 0 && st.tookBack === 1, 'SELECT tap takes the move back (and costs the third star)');
  st = s.ticks(30, BTN.SELECT); s.tick(0); st = s.s; check(st.moves === 0 && st.tookBack === 0 && st.lvT < 10, 'SELECT hold restarts the chamber at once');
  // win it by hand
  s.ticks(30, 0); s.goto(ax, ay); s.ticks(4, BTN.A); s.tick(0);
  let guard = 0; const pcts = []; let hold = 0;
  while (s.s.mode === MODE.play && guard++ < 1500) { s.tick(0); pcts.push(s.s.pct0); if (s.s.hold > hold) hold = s.s.hold; }
  st = s.s;
  // the goal meter (the bar at the top and the label under the basin read gl_pct): it climbs through the percents, sits at 100 when the basin is full, the 60-step hold counts
  check(pcts.some((p) => p > 0 && p < 100) && Math.max(...pcts) === 100 && pcts.every((p, i) => i === 0 || p >= pcts[i - 1] - 1), 'goal meter: climbs from 0 to 100 percent while the basin fills (' + pcts.filter((p, i) => i % 40 === 0).join(' ') + ')');
  check(hold >= 55, 'goal meter: the hold ring reaches ' + hold + ' of 60 before the chamber is won');
  check(st.mode === MODE.win, 'chamber 1 is won by hand (real masks) after ' + guard + ' ticks');
  check(s.slot(0) !== 0 && s.slot(2) >= 1 && s.slot(24) >= 100 && s.slot(1) >= 3, 'saved: magic, stars (' + s.slot(2) + '), mark (' + s.slot(24) + '), two unsolved chambers open (' + s.slot(1) + ')');
  check(s.slot(58) === 0 && s.slot(50) === 0, 'the scoreboard tag slots and the free slots were not touched');
  st = s.ticks(30, 0); s.press(BTN.A); st = s.tick(0);
  check(st.mode === MODE.play && st.lv === 1, 'A on the win screen enters chamber 2');
  // new save with a solved chamber far on: two unsolved chambers stay open
  s.setSlot(2 + 4, 3); s.boot(src, true); st = s.ticks(3, 0);
  check(st.unlocked >= 7, 'a solved chamber 5 opens up to chamber 7 (two unsolved are always open), unlocked ' + st.unlocked);
  // the old 30-chamber save
  s.clearSaves(); s.setSlot(0, 1398036273); s.setSlot(1, 12); for (let i = 2; i < 32; i++) s.setSlot(i, i < 22 ? 2 : 0);
  s.boot(src, true); st = s.ticks(3, 0);
  check(st.oldStars === 40 && st.unlocked === 7 && st.note === 1, 'old save: ' + st.oldStars + ' old stars kept, act 2 open (unlocked ' + st.unlocked + '), one-time note shown');
  check(s.slot(0) === 1398036276 && s.slot(46) === 40 && s.slot(2) === 0, 'old save: converted in place (new magic, old stars in slot 46, new stars start at 0)');
  s.press(BTN.A); st = s.tick(0); check(st.note === 0, 'the note goes away with A');
  s.clearSaves(); s.setSlot(0, 1398036273); s.setSlot(1, 25); for (let i = 2; i < 32; i++) s.setSlot(i, 1);
  s.boot(src, true); st = s.ticks(3, 0); check(st.unlocked === 11, 'old save with chamber 25 open: act 3 open too (unlocked ' + st.unlocked + ')');
  // the unreleased 21-chamber build: its stars follow their chambers (ONE BANG 10 and WATER LOCK 11 are parked, STONE SEAL 12 is 10 now)
  s.clearSaves(); s.setSlot(0, 1398036275); s.setSlot(1, 16); s.setSlot(46, 7);
  for (let j = 0; j < 21; j++) { s.setSlot(2 + j, j === 8 ? 1 : j === 9 ? 3 : j === 10 ? 2 : j === 11 ? 3 : j === 12 ? 1 : 0); s.setSlot(24 + j, 100 + j); }
  s.boot(src, true); st = s.ticks(3, 0);
  check(s.slot(0) === 1398036276 && s.slot(2 + 8) === 1 && s.slot(2 + 9) === 3 && s.slot(2 + 10) === 1 && s.slot(2 + 17) === 0 && s.slot(2 + 19) === 0 && s.slot(2 + 20) === 0, 'v21 save: stars follow their chambers (9:1 stone seal -> 10:3 -> wheel first 11:1 ...), no star left behind the end');
  check(s.slot(24 + 9) === 111 && s.slot(24 + 17) === 119 && s.slot(24 + 19) === 0 && s.slot(24 + 20) === 0 && s.slot(46) === 7 && st.unlocked === 14, 'v21 save: marks follow too, old stars kept, open count shifted by the two parked chambers (unlocked ' + st.unlocked + ')');
  // ---- 5. the practice pieces and the honest cuts
  await require(path.join(bots, 'primer_test.cjs')).primerTests({ check, M, src, root });
  console.log('steamworks_test: ' + ((Date.now() - t0) / 1000).toFixed(0) + ' s');
  if (failures.length) { console.log('steamworks_test: FAIL (' + failures.length + ')'); process.exit(1); }
  console.log('steamworks_test: PASS');
})().catch((e) => { console.error(e.stack || e); console.log('steamworks_test: FAIL (exception)'); process.exit(1); });
