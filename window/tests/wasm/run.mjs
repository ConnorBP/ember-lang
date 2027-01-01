// node window/tests/wasm/run.mjs [NAME...] - the built module and its loader in Node. EW_DIST names the folder of the built files (default build_window_web/dist).
// Exit code 0 or 1; the last line says how many passed. Names (build, loader, params, proof, state, log, stop, depth, hostile, tools, server, docs, console) pick single parts.
import { suite } from '../host/check.mjs';
import { api, module, proofData } from './data.mjs';
import { proof } from './proof.mjs';
import { buildTests } from './build_test.mjs';
import { loaderTests } from './loader_test.mjs';
import { paramsTests } from './params_test.mjs';
import { stateTests } from './state_test.mjs';
import { logTests } from './log_test.mjs';
import { stopTests } from './engine_stop_test.mjs';
import { depthTests } from './depth_test.mjs';
import { hostileTests } from './hostile_test.mjs';
import { toolsTests } from './tools_test.mjs';
import { serverTests } from './server_test.mjs';
import { docsTests } from './docs_test.mjs';
import { consoleTests } from './console_test.mjs';

async function proofTests(s) {
  const p = await proof(api, module, proofData());
  s.eq(p.problems, [], `T1 in Node: the vectors (${p.facts['bad logs']} bad logs), ${p.facts.types} type games, three games compared after every step (one with params), and the run played in the sample`);
  const d = proofData(), v = JSON.parse(JSON.stringify(d.vectors)); v.good[0].log = v.good[0].log.replace(/^(.{32})../, '$1ff');
  s.control((await proof(api, module, { ...d, vectors: v })).problems, 'T1 one byte of the seed in a log changed');
}
const parts = { build: buildTests, loader: loaderTests, params: paramsTests, proof: proofTests, state: stateTests, log: logTests, stop: stopTests, depth: depthTests, hostile: hostileTests, tools: toolsTests, server: serverTests, docs: docsTests, console: consoleTests };
const wanted = process.argv.slice(2);
for (const w of wanted) if (!parts[w]) { console.error('no part named ' + w); process.exit(2); }
const s = suite('window/tests/wasm');
for (const [name, test] of Object.entries(parts)) if (!wanted.length || wanted.includes(name)) {
  const t0 = performance.now(); console.log('---- ' + name);
  try { await test(s); } catch (e) { s.ok(false, name + ' ran to its end', String(e && e.stack || e)); }
  console.log(`     (${name}: ${((performance.now() - t0) / 1000).toFixed(1)} s)`);
}
process.exit(s.done(wanted.length ? 'only ' + wanted.join(', ') : 'Node ' + process.version) ? 0 : 1);
