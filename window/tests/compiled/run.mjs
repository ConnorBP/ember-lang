// node window/tests/compiled/run.mjs [NAME...] - games compiled ahead of time against the interpreter (docs/planning/plan_EMBER_WINDOW_COMPILED.md). EW_DIST names the folder of
// the built files. Parts: made, proof, traps, limits, turns, params, kept, wrong, memory, refused, texts, words, views, chains, random, stack, corpus, command, server, workers when EW_WRANGLER is set, browser when HS is. Exit code 0 or 1.
import { suite } from '../host/check.mjs';
import { madeTests, proofTests, trapTests, limitTests, turnTests, wrongTests, memoryTests, refusedTests } from './compiled_test.mjs';
import { paramsCompiledTests } from './params_test.mjs';
import { keptTests } from './kept_test.mjs';
import { serverCompiledTests } from './server_compiled_test.mjs';
import { textTests, wordTests, viewTests, chainTests, randomTests } from './games_test.mjs';
import { stackTests, corpusTests, commandTests } from './outside_test.mjs';

const parts = { made: madeTests, proof: proofTests, traps: trapTests, limits: limitTests, turns: turnTests, params: paramsCompiledTests, kept: keptTests, wrong: wrongTests, memory: memoryTests, refused: refusedTests, texts: textTests, words: wordTests, views: viewTests, chains: chainTests, random: randomTests, stack: stackTests, corpus: corpusTests, command: commandTests, server: serverCompiledTests };
if (process.env.EW_WRANGLER) parts.workers = async (s) => (await import('./workers_test.mjs')).workersTests(s);
if (process.env.HS) { parts.browser = async (s) => (await import('./browser_test.mjs')).browserTests(s); parts.sample = async (s) => (await import('./browser_test.mjs')).sampleCompiledTests(s); }
const missing = [['EW_WRANGLER', 'workerd'], ['HS', 'Chromium']].filter(([name]) => !process.env[name]).map(([name, what]) => `without ${what}: ${name} is not set`);
const wanted = process.argv.slice(2);
for (const w of wanted) if (!parts[w]) { console.error('no part named ' + w); process.exit(2); }
const s = suite('window/tests/compiled');
for (const [name, test] of Object.entries(parts)) if (!wanted.length || wanted.includes(name)) {
  const t0 = performance.now(); console.log('---- ' + name);
  try { await test(s); } catch (e) { s.ok(false, name + ' ran to its end', String(e && e.stack || e)); }
  console.log(`     (${name}: ${((performance.now() - t0) / 1000).toFixed(1)} s)`);
}
process.exit(s.done((wanted.length ? 'only ' + wanted.join(', ') : 'Node ' + process.version) + (missing.length ? ', ' + missing.join(', ') : '')) ? 0 : 1);
