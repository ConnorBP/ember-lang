// puzzle_solver_test.cjs: the small breadth-first solver the game-maker skill hands out (ai-skills/ember-game-maker/puzzle/solver.mjs).
// It is checked against a brute-force answer, with controls. Node only. ASCII only.
'use strict';
const path = require('path');
const { pathToFileURL } = require('url');
const REPO = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
let fails = 0, checks = 0;
const check = (c, m) => { checks++; console.log((c ? 'ok   ' : 'FAIL ') + m); if (!c) fails++; };

(async () => {
  const { solve, solveAll, sortByPar } = await import(pathToFileURL(path.join(REPO, 'ai-skills', 'ember-game-maker', 'puzzle', 'solver.mjs')).href);
  // 3 x 3 lights out: a state is 9 bits, a move flips a cell and its neighbours
  const moves = (s) => {
    const o = [];
    for (let i = 0; i < 9; i++) {
      let t = s ^ (1 << i);
      const x = i % 3, y = (i / 3) | 0;
      if (x > 0) t ^= 1 << (i - 1);
      if (x < 2) t ^= 1 << (i + 1);
      if (y > 0) t ^= 1 << (i - 3);
      if (y < 2) t ^= 1 << (i + 3);
      o.push([i, t]);
    }
    return o;
  };
  const all = solveAll({ start: 0, moves });
  check(all.depth.size === 512 && all.complete && all.top === 9, 'solveAll: every one of the 512 boards is reached from the empty one, the farthest is 9 moves away (' + all.depth.size + ', ' + all.top + ')');
  let agree = 0, bad = 0;
  for (let s = 0; s < 512; s++) {
    const r = solve({ start: s, moves, goals: [0] });
    const replay = r.path.reduce((st, m) => moves(st)[m][1], s);
    if (r.par === all.depth.get(s) && replay === 0 && r.path.length === r.par) agree++; else bad++;
  }
  check(agree === 512 && bad === 0, 'solve: for all 512 boards the par is the true distance and the path, played move by move, ends on the goal');
  check(solve({ start: 0, moves, goals: [0] }).par === 0, 'solve: a board that is already won has par 0');
  const stuck = solve({ start: 1, moves: () => [], goals: [0] });
  check(stuck.par === -1 && stuck.why === 'unsolvable', 'solve: a board that cannot be won says unsolvable');
  const cut = solve({ start: 0b101010101, moves, goals: [0], limit: 3 });
  check(cut.par === -1 && cut.why === 'limit', 'solve: a limit stops a board that is too big and says so (control: without the limit it is won)');
  check(solve({ start: 0b101010101, moves, goals: [0] }).why === 'won', 'solve: the same board without the small limit is won');
  // the fast one: two hundred thousand states in well under the time a level may take (no timing judged, the count is)
  const big = solveAll({ start: 0, moves: (s) => { const o = []; for (let i = 0; i < 18; i++) o.push([i, s ^ (1 << i)]); return o; }, limit: 300000 });
  check(big.depth.size === 262144 && big.complete, 'solveAll: 2^18 states are all seen (no stack overflow on a big list)');
  const sorted = sortByPar([{ name: 'hard', start: 0b111111111 }, { name: 'easy', start: 1 }, { name: 'done', start: 0 }], { moves, goals: [0] });
  check(sorted.levels.map((l) => l.name).join() === 'done,easy,hard' || sorted.levels.map((l) => l.par).every((v, i, a) => !i || a[i - 1] <= v), 'sortByPar: the fewest moves come first (' + sorted.levels.map((l) => l.name + ':' + l.par).join(' ') + ')');
  const withBroken = sortByPar([{ name: 'ok', start: 1 }, { name: 'no', start: 1, rules: { moves: () => [] } }], { moves, goals: [0] });
  check(withBroken.levels.length === 1 && withBroken.broken.length === 1 && withBroken.broken[0].name === 'no', 'sortByPar: a level that cannot be won is returned apart');
  console.log('puzzle_solver_test: ' + checks + ' checks');
  console.log('puzzle_solver_test: ' + (fails ? 'FAIL (' + fails + ')' : 'PASS'));
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.log('FAIL ' + (e && e.stack || e)); process.exit(1); });
