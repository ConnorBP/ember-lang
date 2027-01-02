// fallback_loop_size.cjs MODULE.js [LIMIT]: is the interpreter's loop in the JavaScript fallback small enough to be made fast?
//
// V8 gives a function of more than 61,440 bytes of its bytecode never to its optimising compiler (--max-optimized-bytecode-size). The loop of
// src/thin_interp.cpp is one function of the module; above that size every game runs about seven times slower there, and nothing else
// shows it. The loop is the function whose body has by far the most `case` labels that are followed by a `continue` (an instruction that is done).
// Its length in characters stands for its bytecode: a loop of 100,000 characters was over the limit, one of 23,000 is far below it. LIMIT: 50,000.
// Exit 0 when it is below the limit, 1 when it is not or when no such loop is found.
'use strict';
const fs = require('fs');
const file = process.argv[2], limit = +(process.argv[3] || 50000);
if (!file) { console.error('usage: node fallback_loop_size.cjs MODULE.js [LIMIT]'); process.exit(2); }
const s = fs.readFileSync(file, 'latin1');
const at = [];
const re = /\bfunction [\w$]+\(/g;
for (let m; (m = re.exec(s));) at.push(m.index);
let best = { n: 0, len: 0, name: '' };
for (let i = 0; i < at.length; i++) {
  const t = s.slice(at[i], i + 1 < at.length ? at[i + 1] : Math.min(s.length, at[i] + 400000));
  const n = (t.match(/continue[;}]+case \d/g) || []).length;
  if (n > best.n) best = { n, len: t.length, name: t.slice(9, t.indexOf('(')) };
}
const ok = best.n >= 40 && best.len <= limit;
console.log(`the interpreter's loop: function ${best.name}, ${best.n} instructions that end in continue, ${best.len} characters (limit ${limit}): ${ok ? 'ok' : best.n < 40 ? 'NOT FOUND' : 'TOO LARGE'}`);
process.exit(ok ? 0 : 1);
