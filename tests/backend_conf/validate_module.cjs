// validate_module.cjs FILE... - has the browser's engine (node's V8) accept each imported-memory module the WebAssembly emitter made?
// A module is accepted when it compiles, imports only env.memory and ember.* functions, and exports no memory or counters of its own.
// Prints one line per file; exit 1 on the first that is not.
'use strict';
const fs = require('fs');
let bad = 0;
for (const f of process.argv.slice(2)) {
  try {
    const mod = new WebAssembly.Module(fs.readFileSync(f));   // compiles and validates the whole module
    const imps = WebAssembly.Module.imports(mod), exps = WebAssembly.Module.exports(mod);
    const stray = imps.filter((i) => !((i.module === 'env' && i.name === 'memory' && i.kind === 'memory') || (i.module === 'ember' && i.kind === 'function')));
    if (stray.length) throw new Error('unexpected import ' + JSON.stringify(stray[0]));
    if (!imps.some((i) => i.module === 'env' && i.name === 'memory')) throw new Error('no memory import');
    const own = exps.filter((e) => e.kind === 'memory' || e.name === 'ember_budget');
    if (own.length) throw new Error('exports ' + own[0].name);
    console.log(`valid ${f} functions=${exps.filter((e) => e.kind === 'function').length} imports=${imps.length - 1}`);
  } catch (e) { console.log(`INVALID ${f}: ${e.message}`); bad = 1; }
}
process.exit(bad);
