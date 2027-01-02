// readers.mjs: automatic readers for a story game. Copy it to tests/readers.mjs.
// The reader plays the game again and again from the start, giving each time another list of answers, and writes down which ending
// each list reached. Then a test can prove: every ending can be reached, and one answer changes the ending.
//
// You write ONE function, `read(game, picks)`: it plays the story from its start, answering the n-th question with picks[n], and
// gives back { ending, offered }:
//   ending   0 while the story is not over, else the number of the ending the game shows (a global the game keeps, read with game.get)
//   offered  how many answers the LAST question had (0 when the story ended or the list ran out before a question came)
// It plays through the game's own buttons: game.press('a'), game.hold('b', 10), game.until((g) => g.get('asking') === 1), ...
//
//   import { explore, everyEnding, answersThatMatter } from './readers.mjs';
//   const r = await explore(game, (g, picks) => readStory(g, picks));   // game.restart() is done for you between the runs
//   expect(everyEnding(r, [1, 2, 3, 4]).missing).toEqual([]);
//   expect(answersThatMatter(r).idle).toEqual([]);                       // every question changes something somewhere
export async function explore(game, read, { maxRuns = 500, maxQuestions = 12 } = {}) {
  const results = [];
  let runs = 0;
  async function go(picks) {
    if (runs++ >= maxRuns) throw new Error('the reader needed more than ' + maxRuns + ' runs: the story branches too much for it (raise maxRuns, or join branches)');
    if (runs > 1) await game.restart();
    const r = read(game, picks);
    if (r.ending) { results.push({ picks, ending: r.ending }); return; }
    if (r.offered > 0 && picks.length < maxQuestions) for (let i = 0; i < r.offered; i++) await go([...picks, i]);
    else results.push({ picks, ending: 0 });   // it stopped without an ending: a story that is stuck
  }
  await go([]);
  return { results, runs };
}

/** Which of the numbered endings were reached, and which were not ({ reached, missing, stuck }); `stuck` lists answer lists that ended nowhere. */
export function everyEnding(r, endings) {
  const reached = [...new Set(r.results.filter((x) => x.ending).map((x) => x.ending))].sort((a, b) => a - b);
  return { reached, missing: endings.filter((e) => !reached.includes(e)), stuck: r.results.filter((x) => !x.ending).map((x) => x.picks) };
}

/** Which questions (by their place in the list of answers) change the ending when only that answer changes ({ matter, idle }). */
export function answersThatMatter(r) {
  const byPrefix = new Map();
  for (const x of r.results) if (x.ending) byPrefix.set(x.picks.join(','), x.ending);
  const matter = new Set(), seen = new Set();
  for (const x of r.results) {
    if (!x.ending) continue;
    x.picks.forEach((p, at) => {
      seen.add(at);
      for (const other of r.results) {
        if (!other.ending || other.picks.length !== x.picks.length || other.ending === x.ending) continue;
        const diff = other.picks.filter((q, i) => q !== x.picks[i]);
        if (diff.length === 1 && other.picks[at] !== p) matter.add(at);
      }
    });
  }
  return { matter: [...matter].sort((a, b) => a - b), idle: [...seen].filter((i) => !matter.has(i)).sort((a, b) => a - b) };
}
