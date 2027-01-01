// node window/tools/stamp_hash.mjs IN.wasm OUT.wasm - puts the engine hash into the module: the SHA-256 of the file in which the 32 bytes behind the mark
// (EW_ENGINE_MARK in window/core/ember_window.hpp, then a 0) are all 0xEE. So the hash names exactly these bytes, and anyone can work it out again.
// A file in which the mark does not stand exactly once, or that has a hash already, is refused.
//      window/tools/stamp_hash.mjs IN.wasm OUT.wasm ENGINE.wasm - puts the engine hash of ENGINE.wasm there instead: for ember_window_compile.wasm, which makes games for it.
import fs from 'node:fs';
import crypto from 'node:crypto';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import { ENGINE_MARK, HASH_MARK } from '../web/ember_window_const.mjs';

const mark = Buffer.concat([Buffer.from(ENGINE_MARK, 'latin1'), Buffer.from([0])]);

/** Where the 32 bytes of the hash stand. */
export function hashPlace(bytes) {
  const file = Buffer.from(bytes.buffer, bytes.byteOffset, bytes.byteLength), at = file.indexOf(mark);
  if (at < 0) throw new Error('the mark of the engine hash is not in the file: this is not the module of window/core');
  if (file.indexOf(mark, at + 1) >= 0) throw new Error('the mark of the engine hash stands in the file more than once');
  if (at + mark.length + 32 > file.length) throw new Error('the file ends inside the engine hash');
  return at + mark.length;
}
/** The hash a file ought to have, stamped or not: 32 bytes. */
export function hashOf(bytes) {
  const at = hashPlace(bytes), copy = Buffer.from(bytes); copy.fill(HASH_MARK, at, at + 32);
  return crypto.createHash('sha256').update(copy).digest();
}
/** A copy of the file with its hash in place; `hash`: another one instead (ember_window_compile.wasm bears the hash of the engine that it makes games for). */
export function stamp(bytes, hash = hashOf(bytes)) {
  const at = hashPlace(bytes), out = Buffer.from(bytes);
  if (!out.subarray(at, at + 32).every((b) => b === HASH_MARK)) throw new Error('the file has an engine hash already');
  hash.copy(out, at);
  return out;
}

if (process.argv[1] && path.resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  const [from, to, engine] = process.argv.slice(2);
  if (!from || !to) { console.error('usage: node stamp_hash.mjs IN.wasm OUT.wasm [ENGINE.wasm]'); process.exit(2); }
  try { const bytes = fs.readFileSync(from), hash = hashOf(engine ? fs.readFileSync(engine) : bytes); fs.writeFileSync(to, stamp(bytes, hash)); console.log(hash.toString('hex')); } catch (e) { console.error(`stamp_hash: ${from}: ${e.message}`); process.exit(1); }
}
