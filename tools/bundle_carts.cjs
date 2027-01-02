#!/usr/bin/env node
// bundle_carts.cjs [--check] [REPO]
// A shipped cart may be a directory console/carts/<id>/ with main.ember and its part files (flat names, imported with
// `import "part.ember";`). This writes the single file console/carts/<id>.ember that the console module embeds, joining the
// directory with web/console/cart_bundle.js, the bundler the page itself uses. A cart with no directory (hello.ember) is left
// alone. The bundle is slim: the spaces its lines begin with are left out, and its last line lets the page put them back (cart_bundle.js).
// With --check nothing is written: exit 1 when a committed bundle is stale or missing, 2 when a directory is not a
// well-formed cart (a bundler row, a file nothing imports, a name that is not a cart file name, a CR). Node only.
'use strict';
const fs = require('fs');
const path = require('path');
const Bundle = require('../web/console/cart_bundle.js');

const ENTRY = 'main.ember';

// the cart directories under console/carts: [{ id, dir }]
// Also console/examples/<id>/ (a cart that is not in the launcher or the embedded list, like the voxel cart): its bundle is console/examples/<id>.ember.
function cartDirs(repo) {
  const out = [];
  for (const sub of ['carts', 'examples']) {
    const carts = path.join(repo, 'console', sub);
    if (!fs.existsSync(carts)) continue;
    fs.readdirSync(carts, { withFileTypes: true }).filter((e) => e.isDirectory() && e.name !== 'shaders').forEach((e) => out.push({ id: e.name, dir: path.join(carts, e.name), sub }));
  }
  return out.sort((a, b) => (a.id < b.id ? -1 : (a.id > b.id ? 1 : 0)));
}

// the files of one cart directory as { name: text }; throws a message when the directory is not a cart
function readParts(dir) {
  const files = {};
  for (const e of fs.readdirSync(dir, { withFileTypes: true }).sort((a, b) => (a.name < b.name ? -1 : (a.name > b.name ? 1 : 0)))) {
    if (e.isFile() && e.name === 'icon.bmp') continue;
    if (!e.isFile() || !Bundle.validName(e.name)) throw new Error(e.name + ': a cart file is a flat file named in lowercase letters, digits, _ and - followed by .ember');
    if (e.name.length > Bundle.MAX_NAME_CHARS) throw new Error(e.name + ': a cart file name is at most ' + Bundle.MAX_NAME_CHARS + ' characters');
    const text = fs.readFileSync(path.join(dir, e.name), 'utf8');
    if (text.indexOf('\r') >= 0) throw new Error(e.name + ': has a CR; cart files use LF line endings');
    if (text !== '' && !text.endsWith('\n')) throw new Error(e.name + ': does not end with a newline');
    files[e.name] = text;
  }
  if (!Object.prototype.hasOwnProperty.call(files, ENTRY)) throw new Error('there is no ' + ENTRY);
  return files;
}

// { id, text, files } for one cart directory; throws a message when the cart is not well formed
function bundleCart(cart) {
  const files = readParts(cart.dir);
  const b = Bundle.bundle({ files, entry: ENTRY, slim: true });
  if (b.rows.length) throw new Error(b.rows.map((r) => r.path + ':' + r.line + ': ' + r.msg).join('\n'));
  const unused = Object.keys(files).filter((n) => b.included.indexOf(n) < 0);
  if (unused.length) throw new Error(unused.join(', ') + ': imported by no file of the cart');
  const back = Bundle.split(b.text, ENTRY);
  const names = Object.keys(files);
  const bare = Bundle.wantsBare(files[ENTRY]);        // (// @cart.bundle: bare: the joined text leaves the // comments out, line by line: cart_bundle.js)
  if (!back.split || Object.keys(back.files).length !== names.length || names.some((n) => back.files[n] !== (bare ? Bundle.bareText(files[n], n === ENTRY) : files[n]))) {
    throw new Error('the bundle does not split back into the files of the directory (an import line must read exactly import "name.ember";, and the last line of main.ember cannot be one that says "indentation left out")');
  }
  return { id: cart.id, text: b.text, files, sub: cart.sub || 'carts' };
}

function bundleAll(repo) {
  return cartDirs(repo).map((c) => {
    try { return bundleCart(c); } catch (e) { throw new Error('console/' + (c.sub || 'carts') + '/' + c.id + ': ' + e.message); }
  });
}

module.exports = { bundleAll, bundleCart, cartDirs, readParts };

if (require.main === module) {
  const usage = () => { console.error('usage: bundle_carts.cjs [--check] [REPO]'); process.exit(2); };
  let check = false, repo = null;
  for (const a of process.argv.slice(2)) {
    if (a === '--check') check = true;
    else if (a.startsWith('-')) usage();
    else if (repo === null) repo = a;
    else usage();
  }
  repo = path.resolve(repo === null ? path.join(__dirname, '..') : repo);
  let built;
  try { built = bundleAll(repo); } catch (e) { console.error(String((e && e.message) || e)); process.exit(2); }
  let stale = 0;
  for (const c of built) {
    const out = path.join(repo, 'console', c.sub, c.id + '.ember');
    let cur = null;
    try { cur = fs.readFileSync(out, 'utf8'); } catch (e) { cur = null; }
    const n = Object.keys(c.files).length;
    if (check) {
      if (cur !== c.text) { console.error('console/' + c.sub + '/' + c.id + '.ember is stale: run node tools/bundle_carts.cjs'); stale++; }
      else console.log('console/' + c.sub + '/' + c.id + '.ember is current (' + n + ' files)');
    } else if (cur === c.text) console.log('console/' + c.sub + '/' + c.id + '.ember is current (' + n + ' files)');
    else { fs.writeFileSync(out, c.text); console.log('wrote console/' + c.sub + '/' + c.id + '.ember (' + n + ' files, ' + Buffer.byteLength(c.text) + ' bytes)'); }
  }
  process.exit(stale ? 1 : 0);
}
