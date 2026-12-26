'use strict';
// The text of the shipped cart with index i of a web module. The web module holds the whole text of the launcher only; for every other game it
// answers an empty text (ec_cart_src_len is 0: the page fetches the game from carts/NAME.ember), so a test that wants the text reads the file the
// page would fetch, console/carts/NAME.ember. A module that still holds every text (an older one) is read as before.
const fs = require('fs');
const path = require('path');
const REPO = path.resolve(__dirname, '..', '..');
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
module.exports = { cartSource, giveBaselines };
