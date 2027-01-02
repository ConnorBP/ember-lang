// cart_fetch.js - the games the web module does not hold. The module keeps the launcher's text only; every other game is a file carts/NAME.ember
// that the page fetches when it is opened (and quietly afterwards, so that a page that stays open can play without a network). carts/index.json
// lists them with the length and SHA-256 of each; a text is used only when both match, so a half-updated site (a new list with an old file or the
// other way round) is refused and never mixes versions. Pure but for the fetch it is given; console/tests/cart_fetch_test.cjs checks it.
(function (root) {
  'use strict';
  const MAX_CART_BYTES = 4 * 1024 * 1024;
  function isHex64(s) { return typeof s === 'string' && /^[0-9a-f]{64}$/.test(s); }
  // fetchFn(url, opts) -> Promise<Response>; sha256Hex(Uint8Array) -> 64 hex digits, or a promise of them (the browser's own, off the page's thread)
  // stamp: the published page's own (meta ember-build). The list is asked for under it, like the page's scripts: the page's worker then gives the list of this very page's
  // version, and lets a page of any other version ask the network (tools/pwa/sw_template.js). A server takes no notice of it.
  function create(opts) {
    const fetchFn = opts.fetch, sha256Hex = opts.sha256Hex, base = opts.base || '', dir = opts.dir || 'carts', listUrl = base + dir + '/index.json' + (opts.stamp ? '?v=' + opts.stamp : '');   // dir: the folder of the list and the texts (examples/ for the editor's examples)
    let listP = null;
    const texts = new Map();   // id -> Promise<string>: checked and read
    const raw = new Map();     // id -> Promise<Uint8Array>: fetched, not checked yet
    function getBytes(url, init) {
      return Promise.resolve().then(function () { return fetchFn(url, init); }).then(function (r) {
        if (!r || !r.ok) throw new Error('the server answered ' + (r ? r.status : 'nothing') + ' for ' + url);
        return r.arrayBuffer();
      }).then(function (b) { return new Uint8Array(b); });
    }
    function list() {
      if (!listP) {
        listP = getBytes(listUrl, { cache: 'no-cache' }).then(function (u8) {
          const j = JSON.parse(new TextDecoder().decode(u8));
          if (!j || j.format !== 1 || !Array.isArray(j.carts)) throw new Error('the list of games is not in a form this page knows');
          const m = new Map();
          j.carts.forEach(function (c) {
            if (c && /^[a-z0-9_]{1,40}$/.test(c.id) && Number.isInteger(c.len) && c.len >= 0 && c.len <= MAX_CART_BYTES && isHex64(c.sha256)) m.set(c.id, { id: c.id, len: c.len, sha256: c.sha256, title: typeof c.title === 'string' ? c.title.slice(0, 80) : c.id, group: typeof c.group === 'string' ? c.group.slice(0, 20) : '', boards: c.boards && typeof c.boards === 'object' ? c.boards : null });
          });
          return m;
        });
        listP.catch(function () { listP = null; });   // a failed list is asked for again
      }
      return listP;
    }
    // the bytes of a game as they came, checked by nobody yet
    function bytes(id) {
      let p = raw.get(id);
      if (!p) {
        p = list().then(function (m) {
          const e = m.get(id);
          if (!e) throw new Error('the list of games does not hold ' + id);
          return getBytes(urlOf(e));
        });
        raw.set(id, p);
        p.catch(function () { if (raw.get(id) === p) raw.delete(id); });   // a failed game is fetched again at the next try
      }
      return p;
    }
    // Fetches a game for later and does nothing else with it: hashing and reading every game of the list took the page's thread from the game on screen
    // (100 to 490 ms at a time on a slow phone). text() checks it when it is opened.
    function ahead(id) { return texts.has(id) ? Promise.resolve() : bytes(id).then(function () { /* kept */ }); }
    function urlOf(e) { return base + dir + '/' + e.id + '.ember?v=' + e.sha256.slice(0, 16); }
    function text(id) {
      let p = texts.get(id);
      if (!p) {
        p = list().then(function (m) {
          const e = m.get(id);
          if (!e) throw new Error('the list of games does not hold ' + id);
          // a text that fails the check is asked for once more under another address (the worker's cache and the browser's hold nothing under it) and past the browser's cache (one of them may hold a bad copy), and refused when that fails too
          const check = function (u8) {
            if (u8.length !== e.len) throw new Error(id + ' has ' + u8.length + ' bytes, the list says ' + e.len + ': refused');
            return Promise.resolve(sha256Hex(u8)).then(function (h) {
              if (h !== e.sha256) throw new Error(id + ' does not match its SHA-256 in the list: refused');
              return u8;
            });
          };
          return bytes(id).then(check).catch(function (first) {
            raw.delete(id);
            if (!/refused/.test(String(first && first.message))) throw first;
            return getBytes(urlOf(e) + '&again=1', { cache: 'reload' }).then(check).catch(function () { throw first; });
          }).then(function (u8) { raw.delete(id); return new TextDecoder().decode(u8); });
        });
        texts.set(id, p);
        p.catch(function () { if (texts.get(id) === p) texts.delete(id); });   // a refused or failed text is fetched again at the next try
      }
      return p;
    }
    // the addresses the page asks for, for a worker that keeps them (the list, and each game with the start of its hash)
    function urls() {
      return list().then(function (m) {
        const out = [listUrl];
        m.forEach(function (e) { out.push(urlOf(e)); });
        return out;
      });
    }
    return { list: list, text: text, ahead: ahead, urls: urls, loaded: function (id) { return texts.has(id); } };
  }
  const api = { create: create };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.EmberCartFetch = api;
})(typeof window !== 'undefined' ? window : this);
