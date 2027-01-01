// hostile_sources.mjs - sources made to hurt the compiler: deep nesting, thousands of errors, names of a mile, tables that are searched
// again and again. None may crash, hang or stop the engine: each is refused with a line in the diagnostics, or it starts.
//   import { hostileSources } from ...; for (const [name, source] of hostileSources(65536)) ...
//   node hostile_sources.mjs FOLDER [BYTES]    writes one NAME.ember each into an existing folder (for the C++ tests)
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const letters = (i) => { let s = ''; for (let k = 0; k < 4; k++) { s = String.fromCharCode(97 + (i % 26)) + s; i = Math.floor(i / 26); } return 'q' + s; };   // no keyword begins with q
const step = (body) => '\n@on_step fn t() { ' + body + ' }\n';
const many = (n, f) => { let s = ''; for (let i = 0; i < n; i++) s += f(i); return s; };

// name: what it is made of for the number n, and how many bytes one more n adds
const SHAPES = {
  // nesting
  brackets: [2, (n) => step('let x: i64 = ' + '('.repeat(n) + '1' + ')'.repeat(n) + ';')],
  sum: [2, (n) => step('let x: i64 = 1' + '+1'.repeat(n) + ';')],
  blocks: [2, (n) => step('{'.repeat(n) + '}'.repeat(n))],
  ifs: [13, (n) => step('if (true) { '.repeat(n) + '}'.repeat(n))],
  else_ifs: [28, (n) => step('if (step() == 1) { }' + ' else if (step() == 2) { }'.repeat(n))],
  minus: [1, (n) => step('let x: i64 = ' + '-'.repeat(n) + '1;')],
  index: [3, (n) => 'global a: i64[4];' + step('let x: i64 = ' + 'a['.repeat(n) + '0' + ']'.repeat(n) + ';')],
  choices: [11, (n) => step('let x: i64 = ' + 'true ? 1 : '.repeat(n) + '1;')],
  array_of_array: [3, (n) => 'global a: i64' + '[2]'.repeat(n) + ';' + step('')],
  loops: [14, (n) => step('while(true){'.repeat(Math.min(n, 400)) + 'result(0,1);'.repeat(n) + '}'.repeat(Math.min(n, 400)))],
  // errors by the thousand (window/core/sema_guard.hpp)
  unknown_calls: [82, (n) => many(n, (i) => `fn some_long_function_name_${i}() -> i64 { return some_long_function_nam_${i}x(); }\n`) + step('')],
  unknown_short_calls: [22, (n) => many(n, (i) => `fn ${letters(i)}(){}\n`) + step(many(n, (i) => `b${letters(i)}();`))],
  unknown_variables: [70, (n) => step(many(n, (i) => `let some_long_variable_name_${i}: i64 = some_long_variable_nam_${i + 20000}x;`))],
  unknown_fields: [20, (n) => 'struct S { ' + many(n, (i) => letters(i) + ':u8;') + ' }\nglobal s: S;' + step(many(n, (i) => `s.b${letters(i)}=1;`))],
  long_name: [2, (n) => 'fn ' + 'a'.repeat(n) + 'b() {}' + step('c' + 'a'.repeat(n) + '();')],
  twice: [9, (n) => 'fn a(){}\n'.repeat(n) + step('')],
  unknown_annotations: [21, (n) => many(n, (i) => `@${letters(i)} fn ${letters(i)}(){}\n`) + step('')],
  // big tables and long functions
  locals: [21, (n) => step(many(n, (i) => `let ${letters(i)}:bool=true;`))],
  parameters: [12, (n) => 'fn f(' + many(n, (i) => letters(i) + ': bool,') + ' z: bool) {}' + step('')],
  cases: [23, (n) => step('switch (step()) { ' + many(n, (i) => `case ${i}: { break; } `) + ' }')],
  enum_names: [13, (n) => 'enum E: i64 { ' + many(n, (i) => letters(i) + ', ') + ' z }' + step(many(n >> 1, (i) => `E::${letters(i)};`))],
  functions: [14, (n) => many(n, (i) => `fn ${letters(i)}(){}\n`) + step('')],
  call_chain: [38, (n) => many(n, (i) => `fn ${letters(i)}()->i64{return ${i ? letters(i - 1) + '()' : '1'};}\n`) + step(`let x: i64 = ${letters(n - 1)}();`)],
  struct_chain: [28, (n) => many(n, (i) => `struct S${i} { a: ${i ? 'S' + (i - 1) : 'i64'}; }\n`) + step('')],
  constants: [28, (n) => 'const a0: i64 = 1;\n' + many(n, (i) => `const a${i + 1}: i64 = a${i}+1;\n`) + step('')],
  slices: [90, (n) => many(n, (i) => `fn ${letters(i)}(a: i64[], b: i64[]) -> i64[] { if (step()==1) { return ${letters((i + 1) % n)}(b,a); } return ${letters((i + 7) % n)}(a,b); }\n`) + step('')],
  statements: [17, (n) => step('result(0,step());'.repeat(n))],
  returns: [16, (n) => step('let mut a:i64=0;' + 'if(a==1){return;}'.repeat(n))],
  defers: [36, (n) => step('defer result(0,1);'.repeat(n) + 'if(step()==1){return;}'.repeat(n))],
  lists: [40, (n) => many(n, (i) => `global l${i}: i64[..];\n`) + step(many(n, (i) => `push(l${i}, 1);`))],
  local_lists: [18, (n) => step('{ let l: i64[..]; }'.repeat(n))],
  deep_frames: [1, () => 'fn f(n: i64) -> i64 { let mut a: i64[3500]; a[n % 10] = n; return f(n + 1) + a[3]; }' + step('let x: i64 = f(0);')],
  deep_calls: [1, () => 'fn f(n: i64) -> i64 { return f(n + 1) + 1; }' + step('let x: i64 = f(0);')],
};

/** [name, source] for every shape, each at most about `bytes` long. */
export function hostileSources(bytes) {
  return Object.entries(SHAPES).map(([name, [each, make]]) => {
    let n = Math.max(1, Math.floor(bytes / each)), s = make(n);
    while (s.length > bytes && n > 1) { n = Math.max(1, Math.floor(n * bytes / s.length * 0.99)); s = make(n); }
    return [name, s];
  });
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const [folder, bytes = '65536'] = process.argv.slice(2);
  if (!folder) { console.error('usage: node hostile_sources.mjs FOLDER [BYTES]'); process.exit(2); }
  for (const [name, source] of hostileSources(Number(bytes))) fs.writeFileSync(path.join(folder, name + '.ember'), source);
}
