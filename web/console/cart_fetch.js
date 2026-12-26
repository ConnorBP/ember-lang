// cart_fetch.js - the games the web module does not hold. The module keeps the launcher's text only; every other game is a file carts/NAME.ember
// that the page fetches when it is opened (and quietly afterwards, so that a page that stays open can play without a network). carts/index.json
// lists them with the length and SHA-256 of each; a text is used only when both match, so a half-updated site (a new list with an old file or the
// other way round) is refused and never mixes versions. Pure but for the fetch it is given; console/tests/cart_fetch_test.cjs checks it.
(function (root) {
  'use strict';
  const MAX_CART_BYTES = 4 * 1024 * 1024;
  function isHex64(s) { return typeof s === 'string' && /^[0-9a-f]{64}$/.test(s); }
  // fetchFn(url, opts) -> Promise<Response>; sha256Hex(Uint8Array) -> 64 hex digits, synchronous (EP.CartMarket.sha256Hex)
  function create(opts) {
    const fetchFn = opts.fetch, sha256Hex = opts.sha256Hex, base = opts.base || '';
    let listP = null;
    const texts = new Map();   // id -> Promise<string>
    function getBytes(url, init) {
      return Promise.resolve().then(function () { return fetchFn(url, init); }).then(function (r) {
        if (!r || !r.ok) throw new Error('the server answered ' + (r ? r.status : 'nothing') + ' for ' + url);
        return r.arrayBuffer();
      }).then(function (b) { return new Uint8Array(b); });
    }
    function list() {
      if (!listP) {
        listP = getBytes(base + 'carts/index.json', { cache: 'no-cache' }).then(function (u8) {
          const j = JSON.parse(new TextDecoder().decode(u8));
          if (!j || j.format !== 1 || !Array.isArray(j.carts)) throw new Error('the list of games is not in a form this page knows');
          const m = new Map();
          j.carts.forEach(function (c) {
            if (c && /^[a-z0-9_]{1,40}$/.test(c.id) && Number.isInteger(c.len) && c.len >= 0 && c.len <= MAX_CART_BYTES && isHex64(c.sha256)) m.set(c.id, { id: c.id, len: c.len, sha256: c.sha256 });
          });
          return m;
        });
        listP.catch(function () { listP = null; });   // a failed list is asked for again
      }
      return listP;
    }
    function text(id) {
      let p = texts.get(id);
      if (!p) {
        p = list().then(function (m) {
          const e = m.get(id);
          if (!e) throw new Error('the list of games does not hold ' + id);
          return getBytes(base + 'carts/' + id + '.ember?v=' + e.sha256.slice(0, 16)).then(function (u8) {
            if (u8.length !== e.len) throw new Error(id + ' has ' + u8.length + ' bytes, the list says ' + e.len + ': refused');
            if (sha256Hex(u8) !== e.sha256) throw new Error(id + ' does not match its SHA-256 in the list: refused');
            return new TextDecoder().decode(u8);
          });
        });
        texts.set(id, p);
        p.catch(function () { if (texts.get(id) === p) texts.delete(id); });   // a refused or failed text is fetched again at the next try
      }
      return p;
    }
    return { list: list, text: text, loaded: function (id) { return texts.has(id); } };
  }
  const api = { create: create };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.EmberCartFetch = api;
})(typeof window !== 'undefined' ? window : this);
