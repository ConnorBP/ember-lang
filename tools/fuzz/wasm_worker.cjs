// wasm_worker.cjs - a long-lived helper of fuzz.py. Reads lines "<module.wasm>\t<case>" on stdin and answers one line each:
// the same text as run_wasm.cjs prints for the imported-memory module (without the leading "wasm <case> "), or "ERROR <text>".
// An optional third field is the call-depth limit the host sets (0 or none: the module's own).
// An optional fourth field is the budget limit the host sets (0 or none: the runner's default).
'use strict';
const path = require('path');
const readline = require('readline');
const { load, runCaseImported } = require(path.join(__dirname, '..', '..', 'tests', 'backend_conf', 'run_wasm.cjs'));
const rl = readline.createInterface({ input: process.stdin });
rl.on('line', (line) => {
  const [file, c, depth, budget] = line.split('\t');
  let out;
  try {
    const { mod, meta } = load(file);
    let lists = [];   // where the growable lists of the program lie (backend_conf_runner writes it next to the module)
    try { lists = JSON.parse(require('fs').readFileSync(file + '.lists.json', 'utf8')); } catch (e) { /* none */ }
    out = runCaseImported(mod, meta, c, depth ? +depth : 0, lists, budget ? +budget : 0).replace(/^wasm \S+ /, '');
  } catch (e) {
    out = 'ERROR ' + String((e && e.message) || e).replace(/\s+/g, ' ').slice(0, 300);
  }
  process.stdout.write(out + '\n');
});
