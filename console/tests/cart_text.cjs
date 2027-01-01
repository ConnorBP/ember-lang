'use strict';
// The text of the shipped cart with index i of a web module, as it is delivered. The web module holds the whole text of the launcher only; for every other game it
// answers an empty text (ec_cart_src_len is 0: the page fetches the game from carts/NAME.ember), so a test that wants the text reads the file the
// page would fetch, console/carts/NAME.ember. A module that still holds every text (an older one) is read as before.
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(__dirname, '..', '..');
const Bundle = require('../../web/console/cart_bundle.js');
// The text of a shipped game with its lines indented as its author wrote them. The file console/carts/NAME.ember is slim (cart_bundle.js): a test that looks
// for several lines of a game, or changes them, takes the text from here. indented() does the same for a text that is there already.
function readCart(name, repo) { return indented(fs.readFileSync(path.join(repo || REPO, 'console', 'carts', name + '.ember'), 'utf8')); }
function readCartFile(file) { return indented(fs.readFileSync(file, 'utf8')); }
function indented(text) { return Bundle.unslim(text); }
// what a test sends to the console: a text that only its spaces bring over the limit goes without them, as the page sends it
function fit(text) { return Buffer.byteLength(text) > Bundle.MAX_BYTES ? Bundle.slim(text) : text; }
function cartSource(M, i, repo) {
  const n = M._ec_cart_src_len(i);
  if (n > 0) return M.UTF8ToString(M._ec_cart_src_ptr(i), n);
  const name = M.UTF8ToString(M._ec_cart_name_ptr(i), M._ec_cart_name_len(i));
  if (!name) return '';
  return fs.readFileSync(path.join(repo || REPO, 'console', 'carts', name + '.ember'), 'utf8');
}
// What the page does after it loads the list of games (app.js giveBaselines): hands the module the SHA-256 of each fetched game's baseline text, so that
// the Market's unsigned official entries of the shipped games read official by the module's own check. A module that holds every text needs nothing.
function giveBaselines(M, repo) {
  if (typeof M._ec_catalog_baseline_sha !== 'function') return 0;
  const idx = JSON.parse(fs.readFileSync(path.join(repo || REPO, 'web', 'console', 'carts', 'index.json'), 'utf8'));
  let n = 0;
  for (const c of idx.carts) {
    const a = Buffer.from(c.id + '\0' + c.sha256 + '\0', 'utf8'), p = M._ec_market_buffer(a.length);
    M.HEAPU8.set(a, p);
    n += M._ec_catalog_baseline_sha(p, p + Buffer.byteLength(c.id) + 1);
  }
  return n;
}
module.exports = { cartSource, giveBaselines, readCart, readCartFile, indented, fit };
