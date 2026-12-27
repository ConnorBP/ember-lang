#!/usr/bin/env node
// build_web_examples.cjs [--check] [REPO] [OUT_DIR]
// The examples of console/examples/ and console/examples/shaders/ as files the page fetches when an author opens one as a game of their own:
// web/console/examples/ID.ember (a byte-for-byte copy) and web/console/examples/index.json (format 1: id, title, group, length and SHA-256 of each;
// the same form as carts/index.json, read by cart_fetch.js). One file each: the part files of a folder (console/examples/voxel/) are not listed,
// the bundle console/examples/voxel.ember is. The ids: the file name for a game ("endless"), "shader_" + the file name for a shader ("shader_plasma"),
// "shader_lagoon_3" for the steps of the water guide. tools/build_web_carts.cjs runs this too, so the gate that checks the carts checks these.
// With --check nothing is written: exit 1 when a copy or the list is stale, missing or extra. Node only.
'use strict';
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');

const TITLES = { voxel: 'Block world (Cairnlight island)', endless: 'Endless block world', dialogue: 'Dialogue', inventory: 'Inventory', paint: 'Paint', trail: 'Trail' };
function pretty(s) { return s.replace(/_/g, ' ').replace(/^./, (c) => c.toUpperCase()); }

// [{ id, title, group, file }] in the order the page lists them: games, then shaders, then the water guide's steps
function entries(repo) {
  const ex = path.join(repo, 'console', 'examples');
  const ember = (dir) => fs.readdirSync(dir).filter((n) => /^[a-z0-9_]+\.ember$/.test(n)).sort();
  const out = [];
  for (const n of ember(ex)) { const b = n.slice(0, -6); out.push({ id: b, title: TITLES[b] || pretty(b), group: 'games', file: path.join(ex, n) }); }
  const sh = path.join(ex, 'shaders');
  for (const n of ember(sh)) { const b = n.slice(0, -6); out.push({ id: 'shader_' + b, title: pretty(b) + ' shader', group: 'shaders', file: path.join(sh, n) }); }
  const lg = path.join(sh, 'lagoon');
  if (fs.existsSync(lg)) for (const n of ember(lg)) { const b = n.slice(0, -6); out.push({ id: 'shader_' + b, title: pretty(b) + ' shader', group: 'water', file: path.join(lg, n) }); }
  return out;
}

function build(repo) {
  const files = {}, list = [];
  for (const e of entries(repo)) {
    const bytes = fs.readFileSync(e.file);
    files[e.id + '.ember'] = bytes;
    list.push({ id: e.id, title: e.title, group: e.group, len: bytes.length, sha256: crypto.createHash('sha256').update(bytes).digest('hex') });
  }
  files['index.json'] = Buffer.from(JSON.stringify({ format: 1, carts: list }, null, 1) + '\n');
  return files;
}

function main() {
  const args = process.argv.slice(2);
  const check = args[0] === '--check'; if (check) args.shift();
  const repo = path.resolve(args[0] || path.join(__dirname, '..'));
  const out = path.resolve(args[1] || path.join(repo, 'web', 'console', 'examples'));
  const want = build(repo);
  const have = fs.existsSync(out) ? fs.readdirSync(out).filter((n) => !n.startsWith('.')) : [];
  const bad = [];
  for (const n of Object.keys(want)) {
    const f = path.join(out, n);
    if (!fs.existsSync(f) || !fs.readFileSync(f).equals(want[n])) bad.push(n + (fs.existsSync(f) ? ' differs' : ' is missing'));
  }
  for (const n of have) if (!want[n]) bad.push(n + ' is not an example');
  if (check) {
    if (bad.length) { console.error('web/console/examples is stale: ' + bad.join('; ') + '. Run: node tools/build_web_examples.cjs'); process.exit(1); }
    console.log('web examples ok: ' + (Object.keys(want).length - 1));
    return;
  }
  fs.mkdirSync(out, { recursive: true });
  for (const n of Object.keys(want)) if (bad.some((b) => b.startsWith(n + ' '))) fs.writeFileSync(path.join(out, n), want[n]);
  for (const n of have) if (!want[n]) console.error('left alone (delete it yourself): ' + path.join(out, n));
  console.log('web examples: ' + (Object.keys(want).length - 1) + ' in ' + out + (bad.length ? ', ' + bad.length + ' written' : ', unchanged'));
}
if (require.main === module) main();
module.exports = { build, entries };
