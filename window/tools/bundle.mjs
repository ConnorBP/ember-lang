// node window/tools/bundle.mjs ENTRY OUT - puts a module and what it imports into one file that imports nothing. It takes exactly this much
// (docs/planning/plan_EMBER_WINDOW.md section 9) and refuses anything else with file and line:
//   import { a, b } from './x.mjs';            relative, by name, no `as`, from the start of a line to the ;, over several lines if need be
//   export const | let | function | async function | class NAME        at the start of a line
//   export { a, b } from './x.mjs';            in the entry only
// Every file is put in once, before the ones that import it. A name at the top level (at the start of a line) may be there once in all files. The
// finished file exports what the entry exports. import(address) with an address that is not written out there stays as it is.
import fs from 'node:fs';
import path from 'node:path';
import { execFileSync } from 'node:child_process';
import { fileURLToPath } from 'node:url';

const NAME = /^[A-Za-z_$][\w$]*$/;
const DECLARES = /^(?:async function|function|const|let|var|class)\s*\*?\s*([A-Za-z_$][\w$]*)/;

// The text with comments and what stands inside strings blanked out, letter for letter (line ends stay), so that a place in it is a place in the file.
// Regular expressions are not looked for: a quote or // in one would confuse it, and node --check on the finished file would say so.
function codeOnly(text) {
  let out = '', i = 0; const depth = [];       // depth: open ${ of template strings
  const blank = (to) => { for (; i < to; i++) out += text[i] === '\n' ? '\n' : ' '; };
  while (i < text.length) {
    const c = text[i], two = text.slice(i, i + 2);
    if (two === '//') { const e = text.indexOf('\n', i); blank(e < 0 ? text.length : e); continue; }
    if (two === '/*') { const e = text.indexOf('*/', i + 2); blank(e < 0 ? text.length : e + 2); continue; }
    if (c === "'" || c === '"') { let e = i + 1; while (e < text.length && text[e] !== c && text[e] !== '\n') e += text[e] === '\\' ? 2 : 1; out += c; i++; blank(Math.min(e, text.length)); if (text[i] === c) { out += c; i++; } continue; }
    if (c === '`' || (c === '}' && depth.length && depth[depth.length - 1] === 0)) {
      if (c === '}') depth.pop();
      out += c; i++; let e = i;
      while (e < text.length && text[e] !== '`' && text.slice(e, e + 2) !== '${') e += text[e] === '\\' ? 2 : 1;
      blank(Math.min(e, text.length));
      if (text[i] === '`') { out += '`'; i++; } else if (i < text.length) { out += '${'; i += 2; depth.push(0); }
      continue;
    }
    if (depth.length) { if (c === '{') depth[depth.length - 1]++; else if (c === '}') depth[depth.length - 1]--; }
    out += c; i++;
  }
  return out;
}

/** entry: a path. read: path -> text (for tests). Gives { text, exports, files } or throws an Error that begins with 'file:line: '. */
export function bundle(entry, read = (file) => fs.readFileSync(file, 'utf8')) {
  const done = new Map(), open = [], parts = [], where = new Map();
  let entryNames = [];
  const label = (file) => path.relative(path.dirname(path.resolve(entry)), file).split(path.sep).join('/') || path.basename(file);

  function take(file, from) {
    if (done.has(file)) return done.get(file);
    if (open.includes(file)) throw new Error(`${from}: the files import each other in a ring: ${[...open.slice(open.indexOf(file)), file].map(label).join(' -> ')}`);
    let text;
    try { text = read(file).replace(/\r\n/g, '\n'); } catch (e) { throw new Error(`${from}: cannot read ${label(file)}`); }
    open.push(file);
    const code = codeOnly(text), isEntry = open.length === 1, names = new Set(), out = [];
    const refuse = (at, why) => { throw new Error(`${label(file)}:${text.slice(0, at).split('\n').length}: ${why}`); };
    const source = (at, target) => {
      if (!/^\.\.?\//.test(target)) refuse(at, `'${target}' is not beside this file: only './x.mjs' and '../x.mjs' are put in`);
      return path.resolve(path.dirname(file), target);
    };
    const listed = (at, list) => {
      const got = list.split(',').map((n) => n.trim()).filter((n) => n !== '');
      if (!got.length) refuse(at, 'no name between the braces');
      for (const n of got) if (!NAME.test(n)) refuse(at, `'${n}' is not a plain name (no 'as')`);
      return got;
    };
    const known = (at, target, list) => { const has = take(target, `${label(file)}:${text.slice(0, at).split('\n').length}`); for (const n of list) if (!has.has(n)) refuse(at, `${label(target)} exports no '${n}'`); };

    for (const m of code.matchAll(/\bimport\s*\.\s*meta\b/g)) refuse(m.index, 'import.meta means another file after bundling');
    for (const m of code.matchAll(/\bimport\s*\(\s*(['"`])/g)) refuse(m.index, 'an import() with a written address would stay outside the file');
    for (const m of code.matchAll(/^[ \t]+(import\s*[{*\w'"]|export\b)/gm)) refuse(m.index, `'${m[1].trim().split(/\s/)[0]}' has to stand at the start of its line`);

    let at = 0; const line = /^(import|export)\b(?!\s*\()/gm; let m;
    while ((m = line.exec(code))) {
      const rest = code.slice(m.index), form = m[1] === 'import' || /^export\s*[{*]/.test(rest);
      if (form) {
        const end = code.indexOf(';', m.index);
        if (end < 0) refuse(m.index, `${m[1]} without a ;`);
        const whole = text.slice(m.index, end + 1), hit = /^(?:import|export)\s*\{([^{}]*)\}\s*from\s*'([^'\n]+)'\s*;$/.exec(whole);
        if (!hit) refuse(m.index, `only ${m[1]} { a, b } from './x.mjs'; is taken here`);
        const target = source(m.index, hit[2]), list = listed(m.index, hit[1]);
        if (m[1] === 'export' && !isEntry) refuse(m.index, 'export { } from belongs into the entry only');
        known(m.index, target, list);
        if (m[1] === 'export') entryNames.push(...list);
        out.push(text.slice(at, m.index)); at = end + 1; line.lastIndex = at;
        if (text[at] === '\n') at++;
      } else {
        const after = /^export\s+/.exec(rest), d = after && DECLARES.exec(rest.slice(after[0].length));
        if (!d || rest.startsWith('export var')) refuse(m.index, 'export goes before const, let, function, async function or class');
        names.add(d[1]); if (isEntry) entryNames.push(d[1]);
        out.push(text.slice(at, m.index)); at = m.index + after[0].length;
      }
    }
    out.push(text.slice(at));
    // names at the top level, by the start of a line
    for (const d of code.matchAll(/^(?:export\s+)?((?:async function|function|const|let|var|class)\b[^\n]*)/gm)) {
      const n = DECLARES.exec(d[1]);
      if (!n) refuse(d.index, 'a name at the top level is declared by itself, not taken out of an object or a list');
      if (where.has(n[1])) refuse(d.index, `the name '${n[1]}' is at the top level of ${where.get(n[1])} too`);
      where.set(n[1], label(file));
    }
    open.pop(); done.set(file, names);
    parts.push(`// ---- ${path.basename(file)}\n${out.join('').trim()}\n`);
    return names;
  }

  take(path.resolve(entry), 'the command line');
  for (const [i, n] of entryNames.entries()) if (entryNames.indexOf(n) !== i) throw new Error(`${path.basename(entry)}: '${n}' is exported twice`);
  const text = `// ${path.basename(entry)} - made by window/tools/bundle.mjs from ${done.size} files; the sources are in window/.\n\n${parts.join('\n')}\nexport { ${entryNames.join(', ')} };\n`;
  return { text, exports: entryNames, files: [...done.keys()].map(label) };
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const [entry, out] = process.argv.slice(2);
  if (!entry || !out) { console.error('usage: node bundle.mjs ENTRY OUT'); process.exit(2); }
  try {
    const b = bundle(entry); fs.writeFileSync(out, b.text);
    execFileSync(process.execPath, ['--check', out], { stdio: ['ignore', 'ignore', 'pipe'] });
    console.log(`${path.basename(out)}: ${b.files.length} files, ${b.text.length} letters, exports ${b.exports.join(', ')}`);
  } catch (e) { console.error('bundle: ' + (e.stderr ? e.stderr.toString() : e.message)); process.exit(1); }
}
