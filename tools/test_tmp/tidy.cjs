'use strict';
// Scratch folders for tests that take away what they made when they pass.
//
//   const tidy = require('<path>/tools/test_tmp/tidy.cjs');      // from .mjs: import tidy from '...cjs'
//   const dir = tidy.mk('my_test-');                             // a new folder directly under the temp directory
//   ...                                                          // (a test that only gets a path: tidy.adopt(path))
//
// When the process ends with exit code 0 (or 77, skipped) every folder made here is emptied (its files are
// unlinked by name, links are unlinked and never followed, then the folders are taken out
// bottom up) and removed. On a failure, or with EMBER_KEEP_TMP=1, the folder is kept and
// its path is printed. Nothing is ever removed unless it is a folder this process made
// itself, with a unique name, directly under the temporary directory.
const fs = require('fs');
const os = require('os');
const path = require('path');

const made = new Set();
let hooked = false;

function tmpRoot() { return fs.realpathSync(os.tmpdir()); }

// Returns null when `dir` may be emptied and removed, or the reason it is refused.
function refusal(dir) {
  if (typeof dir !== 'string' || dir === '') return 'empty path';
  if (dir.includes('\0')) return 'bad path';
  const abs = path.resolve(dir);
  const root = tmpRoot();
  if (abs === path.parse(abs).root) return 'the root of the file system';
  let home = '';
  try { home = fs.realpathSync(os.homedir()); } catch (e) { home = os.homedir(); }
  if (abs === home || abs === os.homedir()) return 'the home folder';
  let parent = path.dirname(abs);
  try { parent = fs.realpathSync(parent); } catch (e) { /* keep the plain name */ }
  if (parent !== root) return 'not directly under the temporary directory (' + root + ')';
  let st;
  try { st = fs.lstatSync(abs); } catch (e) { return 'missing'; }
  if (st.isSymbolicLink()) return 'a link';
  if (!st.isDirectory()) return 'not a folder';
  return null;
}

// Unlinks files and links by name, takes out emptied folders bottom up. Never follows a link,
// never leaves `top`, stays on the device of `top`. Returns the number of entries it could not remove.
function emptyFolder(top, topDev) {
  let left = 0;
  let names;
  try { fs.chmodSync(top, 0o700); names = fs.readdirSync(top); } catch (e) { return 1; }
  for (const name of names) {
    const p = path.join(top, name);
    let st;
    try { st = fs.lstatSync(p); } catch (e) { continue; }
    if (st.isDirectory() && !st.isSymbolicLink()) {
      if (st.dev !== topDev) { left++; continue; }
      left += emptyFolder(p, topDev);
      try { fs.rmdirSync(p); } catch (e) { left++; }
    } else {
      try { fs.unlinkSync(p); } catch (e) { left++; }
    }
  }
  return left;
}

// Removes the folder and what the test wrote in it. Refuses anything unsafe (returns false and says why).
function remove(dir) {
  const why = refusal(dir);
  if (why) { if (why !== 'missing') process.stderr.write('tidy: not removing ' + JSON.stringify(dir) + ': ' + why + '\n'); return false; }
  const abs = path.resolve(dir);
  const dev = fs.lstatSync(abs).dev;
  // a browser that was just told to stop may still write for a moment: a few more rounds, a tenth of a second apart
  for (let round = 0; round < 6; round++) {
    const left = emptyFolder(abs, dev);
    try { fs.rmdirSync(abs); return left === 0; } catch (e) { if (e.code !== 'ENOTEMPTY' && e.code !== 'EBUSY') return false; }
    Atomics.wait(new Int32Array(new SharedArrayBuffer(4)), 0, 0, 100);
  }
  return false;
}

function keepRequested() { const v = process.env.EMBER_KEEP_TMP; return !!v && v !== '0'; }

function hook() {
  if (hooked) return;
  hooked = true;
  process.on('exit', (code) => {
    const rc = process.exitCode !== undefined && process.exitCode !== null ? Number(process.exitCode) : code;
    const keep = (rc !== 0 && rc !== 77) || keepRequested();
    for (const dir of made) {
      if (keep) process.stderr.write('kept scratch folder: ' + dir + '\n');
      else if (!remove(dir) && fs.existsSync(dir)) process.stderr.write('kept scratch folder (not fully removed): ' + dir + '\n');
    }
    made.clear();
  });
}

// A new, uniquely named folder directly under the temporary directory.
function mk(prefix) {
  const dir = fs.mkdtempSync(path.join(tmpRoot(), prefix || 'test-'));
  made.add(dir); hook();
  return dir;
}

// Takes over a folder this process made with its own unique name (it must be directly under the temp directory).
function adopt(dir) {
  const why = refusal(dir);
  if (why) throw new Error('tidy.adopt: ' + JSON.stringify(dir) + ': ' + why);
  made.add(path.resolve(dir)); hook();
  return dir;
}

// A folder that a test asks to keep in a run that fails is never listed twice; this lets a test
// drop one early (a profile folder it is done with) while the run goes on.
function release(dir) { if (remove(dir)) made.delete(path.resolve(dir)); }

module.exports = { mk, adopt, release, remove, refusal, tmpRoot };
