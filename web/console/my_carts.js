/* EP.MyCarts: the visitor's own carts, beside the shipped ones. Pure: the page hands in the key-value store of CartStore.
 *   create(kv, ns) with kv = { get, set, del, keys(prefix), durable?(key) }
 * The registry is ns + 'mycarts' = { v: 1, carts: [{ id, title, from, at }] } (from: new, copy, import, link, remix or market: one's own, fetched from there). A My cart is stored by CartStore like any cart (a
 * cart whose original is the empty text); its id is my_<slug>, which passes the save file's id rule and holds no ':' or '#'.
 * Nothing is lost silently: a registry that does not parse moves to ns + 'bad:mycarts', and a cart whose keys are stored with
 * no registry entry is listed as recovered. Files are written before the entry names them, and the entry goes before the files. */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};
  var Share = typeof module === 'object' && module && module.exports ? require('./cart_share.js') : EP.CartShare;

  var PREFIX = 'my_', MAX_CARTS = 48;
  var FROM = ['new', 'copy', 'import', 'link', 'remix', 'market'];
  var OWN_KEY = /^(draft|files|fdraft|stuck|fstuck|saves|saves:local|saves-stamp|saves-stamp:local|prev|bad:files|bad:fstuck|who|publish|changed):(my_[a-z0-9_]*?)(?::.*|\.[0-9]+)?$/;

  function isText(v) { return typeof v === 'string'; }

  function create(kv, ns) {
    var regKey = ns + 'mycarts', trashKey = ns + 'trash:my';

    function stored(key, text) { kv.set(key, text); return !kv.durable || kv.durable(key); }

    function parseRegistry(raw) {
      var o;
      try { o = JSON.parse(raw); } catch (e) { return null; }
      if (!o || o.v !== 1 || !Array.isArray(o.carts)) return null;
      var seen = {}, out = [];
      o.carts.forEach(function (c) {
        if (!c || typeof c !== 'object' || !isText(c.id) || !Share.ID_RE.test(c.id) || c.id.indexOf(PREFIX) !== 0 || seen[c.id]) return;
        seen[c.id] = true;
        out.push({ id: c.id, title: Share.cleanTitle(c.title), from: FROM.indexOf(c.from) >= 0 ? c.from : 'import', at: typeof c.at === 'number' ? c.at : 0 });
      });
      return out.slice(0, MAX_CARTS);
    }

    // the ids that have stored keys
    function storedIds() {
      var ids = {};
      kv.keys(ns).forEach(function (key) {
        var m = OWN_KEY.exec(key.slice(ns.length));
        if (m && !/^(who|publish|changed)$/.test(m[1]) && Share.ID_RE.test(m[2])) ids[m[2]] = true;   // (who wrote a text, two_windows.js, is no text)
      });
      return Object.keys(ids).sort();
    }

    // { carts: [{ id, title, from, at, recovered? }], movedBad } ; a registry that does not parse is moved aside first
    function list() {
      var raw = kv.get(regKey), entries = [], movedBad = null;
      if (raw !== null) {
        var parsed = parseRegistry(raw);
        if (parsed) entries = parsed;
        else {
          var key = ns + 'bad:mycarts', n = 1;
          while (kv.get(key) !== null) { n++; key = ns + 'bad:mycarts.' + n; }
          if (stored(key, raw)) { kv.del(regKey); movedBad = key; } else kv.del(key);
        }
      }
      var known = {};
      entries.forEach(function (c) { known[c.id] = true; });
      storedIds().forEach(function (id) {
        if (!known[id] && id.indexOf(PREFIX) === 0 && entries.length < MAX_CARTS) entries.push({ id: id, title: 'Recovered ' + id, from: 'import', at: 0, recovered: true });
      });
      return { carts: entries, movedBad: movedBad };
    }

    function write(entries) {
      var plain = entries.map(function (c) { return { id: c.id, title: c.title, from: c.from, at: c.at }; });
      return stored(regKey, JSON.stringify({ v: 1, carts: plain }));
    }
    function registered() { var r = kv.get(regKey), p = r === null ? [] : parseRegistry(r); return p || []; }

    // whether the registry names the cart; one that cannot be read names nothing and denies nothing
    function has(id) {
      var r = kv.get(regKey), p = r === null ? [] : parseRegistry(r);
      return p === null || p.some(function (c) { return c.id === id; });
    }

    // the id a new My cart gets: my_<slug>, then my_<slug>_2, _3 ... (a clash is with any id in taken, with stored keys, or with the id the trash can put back)
    function freeId(title, taken) {
      var base = Share.slug(title), used = {}, id, n = 1, tail;
      taken.forEach(function (t) { used[t] = true; });
      storedIds().forEach(function (t) { used[t] = true; });
      var kept = trashed();
      if (kept) used[kept.id] = true;
      id = PREFIX + base;
      while (used[id]) { n++; tail = '_' + n; id = PREFIX + base.slice(0, 29 - tail.length + 0).replace(/_+$/, '') + tail; }
      return id;
    }

    // registers a cart whose files are already stored; false (nothing registered) when the entry did not stick or there is no room
    function add(entry) {
      var all = registered();
      if (all.length >= MAX_CARTS) return false;
      all.push({ id: entry.id, title: Share.cleanTitle(entry.title), from: entry.from, at: entry.at || 0 });
      if (write(all)) return true;
      all.pop();
      if (all.length) write(all); else kv.del(regKey);
      return false;
    }
    // the cart's code came from somewhere else now (Replace with an import or a shared cart): change where it is from, so a cart that ran compiled stops
    function setFrom(id, from) {
      if (FROM.indexOf(from) < 0) return false;
      var all = registered(), c = all.filter(function (x) { return x.id === id; })[0];
      if (!c) return false;
      var old = c.from;
      c.from = from;
      if (write(all)) return true;
      c.from = old; write(all);
      return false;
    }
    function rename(id, title) {
      var all = registered(), c = all.filter(function (x) { return x.id === id; })[0];
      if (!c) return false;
      var old = c.title;
      c.title = Share.cleanTitle(title);
      if (write(all)) return true;
      c.title = old; write(all);
      return false;
    }
    function keysOf(id) {
      return kv.keys(ns).filter(function (key) { var m = OWN_KEY.exec(key.slice(ns.length)); return m && m[2] === id; });
    }

    // Deletes a cart: its entry first, then its keys. The cart (entry, every key and its text) is kept as ns + 'trash:my' until the next
    // delete, so the Log can put it back. Returns false, deleting nothing, when the trash copy did not stick.
    function remove(id) {
      var all = registered(), c = all.filter(function (x) { return x.id === id; })[0], keys = keysOf(id), values = {};
      keys.forEach(function (key) { values[key.slice(ns.length)] = kv.get(key); });
      if (!stored(trashKey, JSON.stringify({ v: 1, entry: c || { id: id, title: id, from: 'import', at: 0 }, keys: values }))) return false;
      if (c) write(all.filter(function (x) { return x.id !== id; }));
      keys.forEach(function (key) { kv.del(key); });
      return true;
    }
    // { title, id } of the last deleted cart, or null
    function trashed() {
      var raw = kv.get(trashKey), o;
      if (!isText(raw)) return null;
      try { o = JSON.parse(raw); } catch (e) { return null; }
      return o && o.v === 1 && o.entry && Share.ID_RE.test(o.entry.id) ? { id: o.entry.id, title: Share.cleanTitle(o.entry.title) } : null;
    }
    // puts the trashed cart back; false when the trash holds another cart, its id is taken now or storage did not take it
    function putBack(id) {
      var raw = kv.get(trashKey), o;
      if (!isText(raw)) return false;
      try { o = JSON.parse(raw); } catch (e) { return false; }
      if (!o || o.v !== 1 || !o.entry || !Share.ID_RE.test(o.entry.id) || o.entry.id.indexOf(PREFIX) !== 0 || !o.keys || o.entry.id !== id) return false;
      if (registered().some(function (c) { return c.id === o.entry.id; }) || keysOf(o.entry.id).length) return false;
      var done = [], ok = Object.keys(o.keys).every(function (k) {
        var m = OWN_KEY.exec(k);
        if (!m || m[2] !== o.entry.id || !isText(o.keys[k])) return true;
        done.push(ns + k);
        return stored(ns + k, o.keys[k]);
      });
      if (ok && add({ id: o.entry.id, title: o.entry.title, from: FROM.indexOf(o.entry.from) >= 0 ? o.entry.from : 'import', at: o.entry.at })) { kv.del(trashKey); return true; }
      done.forEach(function (key) { kv.del(key); });
      return false;
    }

    return { list: list, has: has, freeId: freeId, add: add, setFrom: setFrom, rename: rename, remove: remove, trashed: trashed, putBack: putBack, keysOf: keysOf, registryKey: regKey, trashKey: trashKey };
  }

  EP.MyCarts = { create: create, PREFIX: PREFIX, MAX_CARTS: MAX_CARTS };
  if (typeof module === 'object' && module && module.exports) module.exports = EP.MyCarts;
})();
