// T8: Ember Pocket is what it was. Nothing its web modules are built from has changed: tools/console_inputs_hash.sh gives the two committed lines.
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { execFileSync } from 'node:child_process';
import { ROOT } from './data.mjs';
import tidy from '../../../tools/test_tmp/tidy.cjs';

const hash = (root, mode) => execFileSync('bash', [path.join(ROOT, 'tools/console_inputs_hash.sh'), root, mode], { encoding: 'utf8' }).trim();
export async function consoleTests(s) {
  const lines = Object.fromEntries(fs.readFileSync(path.join(ROOT, 'console/web_module_inputs.txt'), 'utf8').trim().split('\n').map((l) => l.split(' ')));
  s.eq([hash(ROOT, 'wasm'), hash(ROOT, 'wasm2js')], [lines.ember_console, lines.ember_console_js], 'T8 the two hashes of what the console is built from are the committed ones');
  // control: a small tree of one file of each kind (left lying in the folder for temporary files); one byte of a source, of the build file and of a console file
  const t = tidy.mk('ew-console-'), put = (f, text) => { fs.mkdirSync(path.join(t, path.dirname(f)), { recursive: true }); fs.writeFileSync(path.join(t, f), text); };
  execFileSync('git', ['init', '-q', t]);
  const files = { 'src/a.cpp': 'int a;\n', 'src/a.hpp': '\n', 'extensions/math/m.cpp': 'int m;\n', 'thirdparty/ed25519/e.h': '\n', 'thirdparty/musl_libm/l.c': '\n', 'console/core/c.cpp': 'int c;\n', 'console/kern/k.hpp': '\n', 'console/carts/launcher.ember': 'fn tick() {}\n', 'console/embed_carts.cmake': 'e\n', 'CMakeLists.txt': 'x\n', 'tools/console_inputs_hash.sh': '1\n', 'tools/build_console_web.sh': '2\n' };
  for (const [f, text] of Object.entries(files)) put(f, text);
  const base = hash(t, 'wasm');
  s.eq(hash(t, 'wasm'), base, 'the same tree gives the same hash');
  for (const f of ['src/a.cpp', 'src/a.hpp', 'CMakeLists.txt', 'console/core/c.cpp', 'console/carts/launcher.ember']) { put(f, files[f] + ' '); s.control(hash(t, 'wasm') === base ? [] : [1], 'T8 one byte more in ' + f); put(f, files[f]); }
}
