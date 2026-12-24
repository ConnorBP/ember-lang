// wasm_worker.cjs - a long-lived helper of fuzz.py. Reads lines "<module.wasm>\t<case>" on stdin and answers one line each:
// the same text as run_wasm.cjs prints for the imported-memory module (without the leading "wasm <case> "), or "ERROR <text>".
'use strict';
const path = require('path');
const readline = require('readline');
const { load, runCaseImported } = require(path.join(__dirname, '..', '..', 'tests', 'backend_conf', 'run_wasm.cjs'));
const rl = readline.createInterface({ input: process.stdin });
rl.on('line', (line) => {
  const [file, c] = line.split('\t');
  let out;
  try {
    const { mod, meta } = load(file);
    out = runCaseImported(mod, meta, c, 0).replace(/^wasm \S+ /, '');
  } catch (e) {
    out = 'ERROR ' + String((e && e.message) || e).replace(/\s+/g, ' ').slice(0, 300);
  }
  process.stdout.write(out + '\n');
});
