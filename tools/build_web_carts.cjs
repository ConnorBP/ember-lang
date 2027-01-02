#!/usr/bin/env node
// build_web_carts.cjs [--check] [REPO] [OUT_DIR]
// The web module holds the whole text of the launcher only. Every other game is a file the page fetches when the game is opened:
// web/console/carts/NAME.ember (a byte-for-byte copy of console/carts/NAME.ember) and web/console/carts/index.json, the list of them with the
// length in bytes and the SHA-256 of each, and for a game with boards that are not plain numbers with the highest first (times, a ladder) what the page
// has to know of them (tools/market/boards.json), for its practice scoreboard, which asks no server. The page checks both before it runs a fetched text, so a half-updated site can never mix versions.
// The games are the ones the module lists: the EMBER_CONSOLE_CARTS block of CMakeLists.txt, minus the launcher.
// With --check nothing is written: exit 1 when a copy or the list is stale, missing or extra. Node only. Run it after a game changes
// (console/carts/NAME.ember, usually by node tools/bundle_carts.cjs); the module itself needs no rebuild for that.
'use strict';
const fs = require('fs');
const path = require('path');
const crypto = require('crypto');

const TABLE = 'tools/market/boards.json';
const KEEP = ['launcher'];   // whole text inside the module (console/embed_carts.cmake KEEP, CMakeLists.txt web block)

function cartIds(repo) {
  const cm = fs.readFileSync(path.join(repo, 'CMakeLists.txt'), 'utf8');
  const m = /set\(EMBER_CONSOLE_CARTS\b([\s\S]*?)\)/.exec(cm);
  if (!m) throw new Error('CMakeLists.txt has no set(EMBER_CONSOLE_CARTS ...)');
  const ids = [];
  const re = /console\/carts\/([a-z0-9_]+)\.ember/g;
  let x;
  while ((x = re.exec(m[1]))) ids.push(x[1]);
  if (!ids.length) throw new Error('no cart in EMBER_CONSOLE_CARTS');
  return ids;
}

// what the page has to know of a game's boards: { board: { best, show } }, only those that are not plain; null when there is none
function boardsOf(table, id) {
  const rows = (table.games || {})[id] || {}, out = {};
  for (const b of Object.keys(rows)) if (rows[b].best === 'low' || rows[b].show) out[b] = Object.assign({ best: rows[b].best }, rows[b].show ? { show: rows[b].show } : {});
  return Object.keys(out).length ? out : null;
}

// The console reads a cart's `// @cart.NAME: value` lines from its first 32 lines and first 4,096 bytes only (parse_cart_header_meta and its caller in
// console/core/console_catalog.cpp; the web module keeps no more of a game than that). A line behind that is silently no line at all: the game would show as
// version 1 and take the small shell. What is wrong with a text, or ''.
function lostHeader(bytes) {
  const text = bytes.toString('latin1');
  let at = 0, no = 0;
  for (const l of text.split('\n')) {
    no++;
    if (/^[ \t]*\/\/[ \t]*@cart\.[A-Za-z_]+[ \t]*:/.test(l) && (no > 32 || at + l.length > 4096)) return 'line ' + no + ' (`' + l.trim().slice(0, 40) + '`) stands behind the first 32 lines or 4,096 bytes, where the console does not look for it';
    at += l.length + 1;
  }
  return '';
}

// { files: { 'NAME.ember': Buffer, 'index.json': Buffer } } of what the carts folder holds
function build(repo) {
  const files = {}, list = [], table = JSON.parse(fs.readFileSync(path.join(repo, TABLE), 'utf8'));
  for (const id of cartIds(repo)) {
    if (KEEP.indexOf(id) >= 0) continue;
    const bytes = fs.readFileSync(path.join(repo, 'console', 'carts', id + '.ember'));
    const lost = lostHeader(bytes);
    if (lost) throw new Error('console/carts/' + id + '.ember: ' + lost);
    files[id + '.ember'] = bytes;
    const e = { id: id, len: bytes.length, sha256: crypto.createHash('sha256').update(bytes).digest('hex') }, boards = boardsOf(table, id);
    if (boards) e.boards = boards;
    list.push(e);
  }
  files['index.json'] = Buffer.from(JSON.stringify({ format: 1, carts: list }, null, 1) + '\n');
  return files;
}

function main() {
  const args = process.argv.slice(2);
  const check = args[0] === '--check'; if (check) args.shift();
  const repo = path.resolve(args[0] || path.join(__dirname, '..'));
  const out = path.resolve(args[1] || path.join(repo, 'web', 'console', 'carts'));
  if (!args[1]) {   // the examples (build_web_examples.cjs) are kept in step by the same command and the same gate
    const r = require('child_process').spawnSync(process.execPath, [path.join(__dirname, 'build_web_examples.cjs')].concat(check ? ['--check'] : [], [repo]), { stdio: 'inherit' });
    if (r.status !== 0) process.exit(r.status || 1);
  }
  const want = build(repo);
  const have = fs.existsSync(out) ? fs.readdirSync(out).filter((n) => !n.startsWith('.')) : [];
  const bad = [];
  for (const n of Object.keys(want)) {
    const f = path.join(out, n);
    if (!fs.existsSync(f) || !fs.readFileSync(f).equals(want[n])) bad.push(n + (fs.existsSync(f) ? ' differs' : ' is missing'));
  }
  for (const n of have) if (!want[n]) bad.push(n + ' is not a game of the module');
  if (check) {
    if (bad.length) { console.error('web/console/carts is stale: ' + bad.join('; ') + '. Run: node tools/build_web_carts.cjs'); process.exit(1); }
    console.log('web carts ok: ' + (Object.keys(want).length - 1) + ' games');
    return;
  }
  fs.mkdirSync(out, { recursive: true });
  for (const n of Object.keys(want)) if (bad.some((b) => b.startsWith(n + ' '))) fs.writeFileSync(path.join(out, n), want[n]);
  for (const n of have) if (!want[n]) console.error('left alone (delete it yourself): ' + path.join(out, n));
  console.log('web carts: ' + (Object.keys(want).length - 1) + ' games in ' + out + (bad.length ? ', ' + bad.length + ' written' : ', unchanged'));
}
if (require.main === module) main();
module.exports = { build, cartIds, boardsOf, lostHeader };
