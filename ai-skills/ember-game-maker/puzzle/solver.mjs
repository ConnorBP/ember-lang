// solver.mjs: a small breadth-first solver for puzzle levels. Copy it to tests/solver.mjs and import it from a test:
//   import { solve, solveAll, sortByPar } from './solver.mjs';
// The trick that makes it fast: a state is ONE whole number (pack the board into digits or bits), the queue is an array
// read with an index (never shift()), and what was seen is a Map from the number to where it came from. It is fine for
// a few hundred thousand states; the limit stops it before a level that is too big runs for minutes.
//
//   const r = solve({
//     start: 0,                                   // the start state, one number
//     moves: (s) => [[0, next0], [1, next1]],     // [name, state] for every move that is allowed from s (name: a number or a string)
//     won: (s) => s === goal,                     // or: a list of goal states in the field goals: [3, 9]
//     limit: 200000,                              // at most this many states are looked at
//   });
//   r.par     the fewest moves that win, or -1 when it cannot be won (see r.why)
//   r.path    the names of the moves, in order (play them in the game: that is the test of the level)
//   r.seen    how many states were looked at
//   r.why     'won' | 'unsolvable' (every state was seen, none won) | 'limit' (too big: no answer, do not trust par)
export function solve({ start, moves, won, goals, limit = 200000 }) {
  const isWon = won || ((s) => goals.includes(s));
  if (isWon(start)) return { par: 0, path: [], seen: 1, why: 'won' };
  const from = new Map([[start, null]]);      // state -> [the state before, the move]
  const queue = [start];
  for (let head = 0; head < queue.length; head++) {
    const s = queue[head];
    for (const [name, t] of moves(s)) {
      if (from.has(t)) continue;
      from.set(t, [s, name]);
      if (isWon(t)) {
        const path = [];
        for (let c = t; from.get(c); c = from.get(c)[0]) path.push(from.get(c)[1]);
        return { par: path.length, path: path.reverse(), seen: from.size, why: 'won' };
      }
      queue.push(t);
    }
    if (from.size > limit) return { par: -1, path: [], seen: from.size, why: 'limit' };
  }
  return { par: -1, path: [], seen: from.size, why: 'unsolvable' };
}

// How far every state is from the start: { depth: Map(state -> moves), farthest: [states] }. Use it to MAKE levels:
// start from the solved board, play the moves backwards (or forwards, if they can be undone) and take a far state as the
// start of a level: the farther, the harder.
export function solveAll({ start, moves, limit = 200000 }) {
  const depth = new Map([[start, 0]]);
  const queue = [start];
  for (let head = 0; head < queue.length && depth.size <= limit; head++) {
    const s = queue[head];
    for (const [, t] of moves(s)) if (!depth.has(t)) { depth.set(t, depth.get(s) + 1); queue.push(t); }
  }
  let top = 0;
  for (const d of depth.values()) if (d > top) top = d;   // (not Math.max(...): a big list overflows the stack)
  return { depth, top, farthest: [...depth].filter(([, d]) => d === top).map(([s]) => s), complete: queue.length === depth.size && depth.size <= limit };
}

// Levels in the order a person should meet them: the fewest moves first. Each level is { name, start, ... }; the solver
// is asked with the same `rules` ({ moves, won|goals, limit }) for all. Levels that cannot be won are returned apart.
export function sortByPar(levels, rules) {
  const solved = [], broken = [];
  for (const level of levels) {
    const r = solve({ ...rules, ...(level.rules || {}), start: level.start });
    (r.par < 0 ? broken : solved).push({ ...level, par: r.par, path: r.path, why: r.why });
  }
  solved.sort((a, b) => a.par - b.par);
  return { levels: solved, broken };
}
