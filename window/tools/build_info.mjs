// node window/tools/build_info.mjs DIST COMPILER - writes DIST/build.json (engine hash, interface version, compiler, SHA-256 and size of every file, plain and
// compressed) and refuses a folder that holds anything but the files of a build.
import fs from 'node:fs';
import path from 'node:path';
import zlib from 'node:zlib';
import crypto from 'node:crypto';
import { fileURLToPath } from 'node:url';
import { ABI_VERSION } from '../web/ember_window_const.mjs';
import { hashOf } from './stamp_hash.mjs';

export const DIST_FILES = Object.freeze(['build.json', 'ember_window.d.mts', 'ember_window.mjs', 'ember_window.wasm', 'ember_window_compile.d.mts',
  'ember_window_compile.mjs', 'ember_window_compile.wasm', 'ember_window_host.d.mts', 'ember_window_host.mjs']);

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const [dist, compiler = ''] = process.argv.slice(2);
  if (!dist) { console.error('usage: node build_info.mjs DIST COMPILER'); process.exit(2); }
  const strange = fs.readdirSync(dist).filter((f) => !DIST_FILES.includes(f));
  if (strange.length) { console.error(`build_info: ${dist} holds files that are not of this build: ${strange.join(', ')}`); process.exit(1); }
  const files = {};
  for (const f of DIST_FILES) {
    if (f === 'build.json') continue;
    const b = fs.readFileSync(path.join(dist, f));
    files[f] = { bytes: b.length, gzip: zlib.gzipSync(b, { level: 9 }).length, sha256: crypto.createHash('sha256').update(b).digest('hex') };
  }
  const info = { engine: hashOf(fs.readFileSync(path.join(dist, 'ember_window.wasm'))).toString('hex'), abiVersion: ABI_VERSION, compiler, files };
  fs.writeFileSync(path.join(dist, 'build.json'), JSON.stringify(info, null, 1) + '\n');
}
