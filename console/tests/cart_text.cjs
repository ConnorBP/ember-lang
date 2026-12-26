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
module.exports = { cartSource };
