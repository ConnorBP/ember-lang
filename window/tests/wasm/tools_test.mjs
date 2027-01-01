// The build's tools: what the bundler takes and what it refuses, and the stamp of the engine hash.
import fs from 'node:fs';
import path from 'node:path';
import { bundle } from '../../tools/bundle.mjs';
import { stamp, hashOf } from '../../tools/stamp_hash.mjs';
import { DIST, WINDOW } from './data.mjs';
import { ENGINE_MARK } from '../../web/ember_window_const.mjs';

const pack = (files) => bundle('/w/entry.mjs', (f) => { const t = files[path.basename(f)]; if (t === undefined) throw new Error('none'); return t; });
const why = (files) => { try { pack(files); } catch (e) { return e.message; } return 'taken'; };
const load = (code) => import('data:text/javascript;base64,' + Buffer.from(code).toString('base64'));

export async function toolsTests(s) {
  const good = pack({
    'entry.mjs': "import {\n  a,\n  b,\n} from './one.mjs';\nimport { c } from './two.mjs';\nexport { c, D } from './two.mjs';\nexport const sum = a + b() + c;\nexport async function later() { return import(address); }\nconst address = 'data:text/javascript,export const x = 5';\n",
    'one.mjs': "import { c } from './two.mjs';\n// import { z } from './none.mjs'; and export default are only words here\nexport const a = 1;\nexport function b() { return c * 10; }\nconst text = `\nimport { no } from './none.mjs';\n${`export default ${a}`}\n`;\nexport let words = text.length;\n",
    'two.mjs': 'export const c = 100;\n/*\nexport { nothing };\n*/\nexport class D { get n() { return c; } }\n',
  });
  const m = await load(good.text);
  s.eq([Object.keys(m).sort(), m.sum, new m.D().n, (await m.later()).x, good.files], [['D', 'c', 'later', 'sum'], 1101, 100, 5, ['two.mjs', 'one.mjs', 'entry.mjs']], 'the bundler: every file once, before the ones that need it; the entry\'s names and no others');
  s.ok(!/^\s*import\b[^(]*$/m.test(good.text.replace(/`[\s\S]*?`/g, '').replace(/\/\/.*/g, '')), 'nothing is imported any more');
  const one = { 'one.mjs': 'export const a = 1;\nexport const b = 2;\n' };
  for (const [what, files, says] of [
    ['as', { ...one, 'entry.mjs': "import { a as x } from './one.mjs';\n" }, 'entry.mjs:1: '],
    ['a default import', { ...one, 'entry.mjs': "\nimport a from './one.mjs';\n" }, 'entry.mjs:2: '],
    ['import *', { ...one, 'entry.mjs': "import * as a from './one.mjs';\n" }, 'entry.mjs:1: '],
    ['an import for its effect', { ...one, 'entry.mjs': "import './one.mjs';\n" }, 'entry.mjs:1: '],
    ['a package', { 'entry.mjs': "import { a } from 'three';\n" }, 'entry.mjs:1: '],
    ['node:fs', { 'entry.mjs': "import { a } from 'node:fs';\n" }, 'entry.mjs:1: '],
    ['a file that is not there', { 'entry.mjs': "import { a } from './none.mjs';\n" }, 'entry.mjs:1: '],
    ['a name the file does not have', { ...one, 'entry.mjs': "import { a,\n c } from './one.mjs';\n" }, 'entry.mjs:1: '],
    ['an import inside a line', { ...one, 'entry.mjs': "const x = 1;\n  import { a } from './one.mjs';\n" }, 'entry.mjs:2: '],
    ['a written address in import()', { ...one, 'entry.mjs': "\n\nexport const f = () => import('./one.mjs');\n" }, 'entry.mjs:3: '],
    ['import.meta', { 'entry.mjs': 'export const u = import.meta.url;\n' }, 'entry.mjs:1: '],
    ['export default', { 'entry.mjs': 'export default 5;\n' }, 'entry.mjs:1: '],
    ['export var', { 'entry.mjs': 'export var x = 5;\n' }, 'entry.mjs:1: '],
    ['export *', { ...one, 'entry.mjs': "export * from './one.mjs';\n" }, 'entry.mjs:1: '],
    ['export { } without from', { 'entry.mjs': 'const a = 1;\nexport { a };\n' }, 'entry.mjs:2: '],
    ['export { } from outside the entry', { ...one, 'mid.mjs': "export { a } from './one.mjs';\n", 'entry.mjs': "import { a } from './mid.mjs';\n" }, 'mid.mjs:1: '],
    ['one name in two files', { ...one, 'entry.mjs': "import { a } from './one.mjs';\n\nfunction b() { return a; }\n" }, 'entry.mjs:3: '],
    ['names out of an object', { 'entry.mjs': 'const { a } = globalThis;\n' }, 'entry.mjs:1: '],
    ['a ring', { 'entry.mjs': "import { a } from './one.mjs';\n", 'one.mjs': "import { b } from './two.mjs';\nexport const a = 1;\n", 'two.mjs': "import { a } from './one.mjs';\nexport const b = 1;\n" }, 'two.mjs:1: '],
    ['an export twice', { ...one, 'entry.mjs': "export { a } from './one.mjs';\nexport { a, b } from './one.mjs';\n" }, 'entry.mjs: '],
  ]) { const got = why(files); s.ok(got.startsWith(says), 'the bundler refuses ' + what + ', with the place', got); }
  for (const [entry, file] of [['web/ember_window.mjs', 'ember_window.mjs'], ['host/ember_window_host.mjs', 'ember_window_host.mjs']]) s.ok(bundle(path.join(WINDOW, entry)).text === fs.readFileSync(path.join(DIST, file), 'utf8'), 'dist/' + file + ' is made from the files as they are now');
  const host = await import(new URL('file://' + path.join(DIST, 'ember_window_host.mjs')).href);
  s.eq(Object.keys(host).sort(), ['mountHost', 'planFrame', 'toLogical', 'viewBox'], 'the built host can be imported without a page and exports its four names');

  const place = Buffer.concat([Buffer.from('some bytes '), Buffer.from(ENGINE_MARK + '\0'), Buffer.alloc(32, 0xee), Buffer.from(' more')]), refused = (b) => { try { stamp(b); } catch (e) { return e.message; } return 'taken'; };
  const done = stamp(place);
  s.eq([done.length, done.indexOf(hashOf(place)), hashOf(done).equals(hashOf(place)), place.includes(hashOf(place))], [place.length, 11 + 33, true, false], 'the stamp puts the hash behind the mark, leaves the rest and the file it was given alone, and can be checked');
  s.ok(refused(Buffer.from('nothing here')).includes('is not in the file'), 'a file without the mark is refused'); s.ok(refused(Buffer.concat([place, place])).includes('more than once'), 'a file with the mark twice is refused');
  s.ok(refused(done).includes('already'), 'a stamped file is refused'); s.ok(refused(place.subarray(0, 60)).includes('ends inside'), 'a file cut off in the hash is refused');
}
