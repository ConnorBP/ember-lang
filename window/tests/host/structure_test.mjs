// The host's files keep the rules of window/tools/bundle.mjs (plan section 9: what the bundler takes and no more), the entry exports exactly the names of
// ember_window_host.d.ts, importing it in Node touches no window, and the font table is the console's.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { FONT_3X5 } from '../../host/font.mjs';

const here = path.dirname(fileURLToPath(import.meta.url));
const HOST = path.join(here, '../../host');

/** files: { name: text }; entry: its name. Returns what breaks the bundler's rules. */
export function bundleProblems(files, entry) {
  const bad = [], names = new Map();
  const ALLOWED_OUTSIDE = '../web/ember_window_const.mjs';
  for (const [file, text] of Object.entries(files)) {
    const lines = text.split('\n');
    // imports: from the start of a line to the ;, relative, by name, no `as`
    const code = text.replace(/\/\*[\s\S]*?\*\//g, '').replace(/^\s*\/\/.*$/gm, '');
    for (const m of code.matchAll(/^import\b([\s\S]*?);/gm)) {
      const m2 = /^import\s*\{([^}]*)\}\s*from\s*'([^']+)'$/.exec(m[0].slice(0, -1).replace(/\s+/g, ' ').trim());
      if (!m2) { bad.push(`${file}: an import in a shape the bundler does not take: ${m[0].slice(0, 60)}`); continue; }
      if (/\bas\b/.test(m2[1])) bad.push(`${file}: an import with 'as'`);
      const target = m2[2];
      if (!target.startsWith('./') && target !== ALLOWED_OUTSIDE) bad.push(`${file}: imports ${target}`);
      if (target.startsWith('./') && !files[target.slice(2)] && !fs.existsSync(path.join(HOST, target))) bad.push(`${file}: imports ${target}, which is not there`);
    }
    if (/\bimport\s*\(/.test(code) && file !== 'audio_player.gen.mjs') bad.push(`${file}: a dynamic import`);
    for (const l of lines) {
      if (/^export\b/.test(l)) {
        const ok = /^export (const|let|function|async function|class) /.test(l) || (file === entry && /^export \{[^}]*\} from '\.\/[a-z_]+\.mjs';$/.test(l));
        if (!ok) bad.push(`${file}: an export in a shape the bundler does not take: ${l.slice(0, 70)}`);
      }
      const d = /^(?:export )?(?:async )?(?:const|let|function|class) ([A-Za-z_$][\w$]*)/.exec(l);
      if (d) { if (names.has(d[1]) && names.get(d[1]) !== file) bad.push(`the name ${d[1]} is at the top level of ${names.get(d[1])} and of ${file}`); names.set(d[1], file); }
    }
  }
  return bad;
}
const read = () => Object.fromEntries(fs.readdirSync(HOST).filter((f) => f.endsWith('.mjs') && f !== 'wrap_audio.mjs').map((f) => [f, fs.readFileSync(path.join(HOST, f), 'utf8')]));

export function structureTests(s) {
  const files = read();
  s.ok(Object.keys(files).length >= 7, 'the host files are there (' + Object.keys(files).join(', ') + ')');
  s.eq(bundleProblems(files, 'ember_window_host.mjs'), [], 'the host files keep the bundler\'s rules: import and export shapes, no `as`, one name once');
  const f2 = { ...files, 'x.mjs': files['view.mjs'].replace('export function viewBox', 'export function viewBoxx') };
  s.control(bundleProblems({ ...files, 'dup.mjs': 'export const clamp = 1;\n' }, 'ember_window_host.mjs'), 'a name at the top level twice');
  s.control(bundleProblems({ ...files, 'as.mjs': "import { a as b } from './view.mjs';\n" }, 'ember_window_host.mjs'), 'an import with `as`');
  s.control(bundleProblems({ ...files, 'out.mjs': "import { a } from '../tests/x.mjs';\n" }, 'ember_window_host.mjs'), 'an import from outside the folder');
  s.control(bundleProblems({ ...files, 'ex.mjs': 'const a = 1;\nexport { a };\n' }, 'ember_window_host.mjs'), 'an `export { a }` outside the entry');
  void f2;
  // the entry
  const entry = files['ember_window_host.mjs'];
  const names = [...entry.matchAll(/^export \{([^}]*)\} from/gm)].flatMap((m) => m[1].split(',').map((x) => x.trim())).sort();
  s.eq(names, ['mountHost', 'planFrame', 'toLogical', 'viewBox'], 'the entry exports exactly the names of ember_window_host.d.ts');
  const dts = fs.readFileSync(path.join(here, '../../web/ember_window_host.d.ts'), 'utf8');
  s.eq([...dts.matchAll(/^export declare function (\w+)/gm)].map((m) => m[1]).sort(), names, 'those are the functions of the .d.ts');
  s.eq(Object.keys(files).filter((f) => /^import .*from '\.\.\//m.test(files[f]) && !/from '\.\.\/web\/ember_window_const\.mjs'/.test(files[f])), [], 'the only import from outside the folder is the constants');
  s.ok(!Object.entries(files).some(([f, t]) => f !== 'audio_player.gen.mjs' && /\bfrom '\.\.\/web\/ember_window\.mjs'/.test(t)), 'the host never imports ember_window.mjs (the engine is handed in)');
}
// Importing the entry must not touch the page: every global of a page throws when it is read, then the entry is imported.
export async function importProblem() {
  const names = ['window', 'document', 'requestAnimationFrame', 'cancelAnimationFrame', 'AudioContext', 'webkitAudioContext', 'localStorage', 'HTMLCanvasElement'];
  for (const n of names) Object.defineProperty(globalThis, n, { configurable: true, get() { throw new Error('the host touched ' + n + ' at import time'); } });
  try { const m = await import('../../host/ember_window_host.mjs'); return Object.keys(m).sort(); }
  finally { for (const n of names) delete globalThis[n]; }
}

// the control of the import check: the same traps do stop code that reads a page global
export function importTrapFinds() {
  const n = 'window';
  Object.defineProperty(globalThis, n, { configurable: true, get() { throw new Error('touched'); } });
  try { return [() => globalThis.window].map((f) => { try { f(); return []; } catch (e) { return ['found']; } })[0]; } finally { delete globalThis[n]; }
}
