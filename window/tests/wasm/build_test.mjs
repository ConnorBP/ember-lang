// The built folder: its files, the module's imports and exports, the engine hash, what the loader must not name, build.json.
import fs from 'node:fs';
import path from 'node:path';
import crypto from 'node:crypto';
import { hashOf, hashPlace } from '../../tools/stamp_hash.mjs';
import { DIST_FILES } from '../../tools/build_info.mjs';
import { DIST, api, module, text, wasmBytes } from './data.mjs';

const IMPORTS = ['ember_window.game_call', 'env.emscripten_notify_memory_growth', 'wasi_snapshot_preview1.environ_get', 'wasi_snapshot_preview1.environ_sizes_get', 'wasi_snapshot_preview1.fd_close',
  'wasi_snapshot_preview1.fd_seek', 'wasi_snapshot_preview1.fd_write'];
// Names of a page, of Node, and of making code at run time. Comments are not looked at. A name inside a longer one (ember_window) does not count.
const FORBIDDEN = [/\bfetch\b/, /\beval\b/, /\bnew\s+Function\b/, /\bFunction\s*\(/, /\bwindow\b/, /\bdocument\b/, /\brequire\b/, /\bprocess\b/, /\bimport\s*\(/, /^import\b/m, /WebAssembly\s*\.\s*(compile|instantiate|Module\s*\()/];
export const forbidden = (code) => { const c = code.replace(/\/\*[\s\S]*?\*\//g, '').replace(/(^|\s)\/\/.*$/gm, '$1'); return FORBIDDEN.filter((re) => re.test(c)).map(String); };
// a path of the machine that built it, in the bytes of the module
const pathsIn = (bytes) => [...bytes.toString('latin1').matchAll(/(\/home\/|\/Users\/|\/root\/|\/tmp\/|\/opt\/|\/runner\/|[A-Z]:\\)[\w./\\-]*/g)].map((m) => m[0]);

export async function buildTests(s) {
  s.eq(fs.readdirSync(DIST).sort(), [...DIST_FILES], 'dist holds the files of a build and nothing else');
  s.eq(WebAssembly.Module.imports(module).map((i) => i.module + '.' + i.name).sort(), IMPORTS, 'the module asks for the six functions of the plan and the one that calls a compiled game');
  const header = text('core/ember_window.hpp'), names = [...header.matchAll(/^EW_API [^(]*?\b(ew_\w+)\(/gm)].map((m) => m[1]).sort();
  const gives = WebAssembly.Module.exports(module).map((e) => e.name).sort();
  s.ok(names.length === 37, 'the header names 37 functions', String(names.length));
  // (the others are Emscripten's: the start of the module, its memory, the table of functions, tags and stack of the exceptions)
  s.eq(gives.filter((n) => !names.includes(n) && n !== 'memory' && n !== '_initialize' && !n.startsWith('__') && !n.startsWith('_emscripten_')), [], 'the module gives the functions of the header and nothing of its own');
  s.eq(names.filter((n) => !gives.includes(n)), [], 'and all of them');

  // the second module, for compiling games: the same functions and two more, and in the place of its own hash the hash of the engine it makes games for
  const compiler = fs.readFileSync(path.join(DIST, 'ember_window_compile.wasm')), has = WebAssembly.Module.exports(new WebAssembly.Module(compiler)).map((e) => e.name), extra = [...header.matchAll(/^EW_COMPILER_API [^(]*?\b(ew_\w+)\(/gm)].map((m) => m[1]).sort();
  s.eq([has.filter((n) => n.startsWith('ew_') && !names.includes(n)).sort(), names.filter((n) => !has.includes(n))], [extra, []], `ember_window_compile.wasm has ${extra.join(' and ')} more, which the engine has not`);
  s.eq(compiler.subarray(hashPlace(compiler), hashPlace(compiler) + 32).toString('hex'), hashOf(wasmBytes).toString('hex'), 'and names the engine of its build');
  s.eq(pathsIn(compiler), [], 'no path of the building machine is in it');
  const engine = await api.createEngine({ module }), at = hashPlace(wasmBytes);
  s.eq([wasmBytes.subarray(at, at + 32).toString('hex'), engine.hash], [hashOf(wasmBytes).toString('hex'), hashOf(wasmBytes).toString('hex')], 'the engine hash in the file is the SHA-256 of the file without it, and engine.hash says it');
  const other = Buffer.from(wasmBytes); other[other.length - 1] ^= 1;
  s.control(hashOf(other).equals(hashOf(wasmBytes)) ? [] : [1], 'one byte of the module changed gives another engine hash');
  s.eq(pathsIn(wasmBytes), [], 'no path of the building machine is in the module');
  s.control(pathsIn(Buffer.concat([wasmBytes, Buffer.from('/home/user/x.cpp')])), 'a path in the module');

  const code = fs.readFileSync(path.join(DIST, 'ember_window.mjs'), 'utf8');
  s.eq(forbidden(code), [], 'the built ember_window.mjs names nothing of a page or of Node, compiles nothing and imports nothing');
  for (const bad of ['fetch("x")', 'eval("1")', 'new Function("")', 'window.x', 'document.x', 'require("fs")', 'process.exit()', 'import("x")', '\nimport { a } from "./a.mjs";', 'WebAssembly.compile(b)']) s.control(forbidden(code + '\n' + bad), 'the name test: ' + JSON.stringify(bad));
  const types = text('web/ember_window.d.ts'), told = [...types.matchAll(/^export declare (?:const|function|class) (\w+)/gm)].map((m) => m[1]).sort();
  s.eq(Object.keys(api).sort(), told, 'it exports what its types name');
  s.eq([fs.readFileSync(path.join(DIST, 'ember_window.d.mts'), 'utf8') === types, fs.readFileSync(path.join(DIST, 'ember_window_host.d.mts'), 'utf8') === text('web/ember_window_host.d.ts'), fs.readFileSync(path.join(DIST, 'ember_window_compile.d.mts'), 'utf8') === text('web/ember_window_compile.d.ts')], [true, true, true], 'the types in dist are those of window/web');

  const info = JSON.parse(fs.readFileSync(path.join(DIST, 'build.json'), 'utf8'));
  s.eq([info.engine, info.abiVersion, info.compiler !== ''], [engine.hash, engine.abiVersion, true], 'build.json names the engine and the compiler');
  s.eq(Object.entries(info.files).filter(([f, v]) => { const b = fs.readFileSync(path.join(DIST, f)); return b.length !== v.bytes || crypto.createHash('sha256').update(b).digest('hex') !== v.sha256; }).map(([f]) => f), [], 'build.json has the size and the SHA-256 of every file');
}
