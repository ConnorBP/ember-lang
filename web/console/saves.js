/* EP.Saves (pure, no DOM, no storage, no clock): the Ember Pocket save file (spec RC 4.B.14). Builds, reads and plans
 * save files; app.js owns storage, the download, the file picker, the pasted text and the Saves panel. ASCII only. */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};
  var FORMAT = 'ember-pocket-saves', VERSION = 1, MAX_CHARS = 65536, MAX_SLOTS = 64, MAX_CARTS = 64;
  var ID_RE = /^[a-z][a-z0-9_]{0,31}$/;
  var SLUG_RE = /^[a-z][a-z0-9_-]{0,31}$/;
  var ORIGINS = ['official', 'market', 'local'];
  var PREVIEW_ID = '#link';
  var TOO_BIG = 'it is too big to be a save file (over 64 KB)';

  function validOrigin(o) { return typeof o === 'string' && ORIGINS.indexOf(o) >= 0 ? o : ''; }
  function sanitizeId(raw) {
    var s = String(raw || '').toLowerCase().replace(/-/g, '_').replace(/[^a-z0-9_]/g, '');
    if (!s) return 'cart';
    if (!/^[a-z]/.test(s)) s = 'c' + s;
    return s.slice(0, 32);
  }
  function cartOrigin(cart) {
    if (!cart) return 'official';
    if (typeof cart === 'string') {
      if (cart === PREVIEW_ID) return 'preview';
      if (cart.indexOf('my_') === 0) return 'local';
      return 'official';
    }
    if (cart.preview || cart.id === PREVIEW_ID) return 'preview';
    var explicit = validOrigin(cart.origin);
    if (explicit) return explicit;
    if (cart.user) return 'local';
    if (cart.market && !cart.official) return 'market';
    return 'official';
  }
  function marketSaveSlug(cart) {
    if (cart && typeof cart === 'object' && typeof cart.slug === 'string' && SLUG_RE.test(cart.slug)) return cart.slug;
    var id = typeof cart === 'string' ? cart : (cart && cart.id ? String(cart.id) : 'cart');
    return SLUG_RE.test(id) ? id : sanitizeId(id);
  }
  // A game opened from a link keeps its small saves in the browser under the check value of the link (the same text has the same check), so that a best score
  // survives a reload. They are kept for a number of games (LINK_SAVES_MAX): touchLink() throws the least recently used one out.
  var LINK_SAVES_MAX = 30, LINK_CHECK_RE = /^[0-9a-f]{8}$/;
  function linkCheckOf(cart) { return cart && typeof cart === 'object' && cartOrigin(cart) === 'preview' && LINK_CHECK_RE.test(String(cart.linkCheck || '')) ? String(cart.linkCheck) : ''; }
  function touchLink(store, ns, check, max) {
    if (!store || !LINK_CHECK_RE.test(String(check))) return [];
    var key = (ns || '') + 'saves-link-index', list = [], dropped = [];
    try { list = JSON.parse(store.get(key) || '[]'); } catch (e) { list = []; }
    if (!Array.isArray(list)) list = [];
    list = list.filter(function (c) { return LINK_CHECK_RE.test(String(c)) && c !== check; });
    list.push(check);
    var cap = Math.max(1, max || LINK_SAVES_MAX);
    while (list.length > cap) dropped.push(list.shift());
    dropped.forEach(function (c) { store.del((ns || '') + 'saves:link:' + c); store.del((ns || '') + 'saves-stamp:link:' + c); });
    store.set(key, JSON.stringify(list));
    return dropped;
  }
  function saveKey(ns, cart) {
    var prefix = ns || '';
    var orig = cartOrigin(cart);
    var id = typeof cart === 'string' ? cart : (cart && cart.id ? String(cart.id) : '');
    if (orig === 'preview' && linkCheckOf(cart)) return prefix + 'saves:link:' + linkCheckOf(cart);
    if (orig === 'preview') return prefix + 'saves:' + PREVIEW_ID;
    if (orig === 'market') return prefix + 'saves:market:' + marketSaveSlug(cart);
    if (orig === 'local') return prefix + 'saves:local:' + id;
    return prefix + 'saves:official:' + id;
  }
  function legacySaveKey(ns, cart) {
    var prefix = ns || '';
    var orig = cartOrigin(cart);
    if (orig === 'preview' || orig === 'market') return null;
    var id = typeof cart === 'string' ? cart : (cart && cart.id ? String(cart.id) : '');
    return id ? prefix + 'saves:' + id : null;
  }
  function stampKey(ns, cart) {
    var prefix = ns || '';
    var orig = cartOrigin(cart);
    var id = typeof cart === 'string' ? cart : (cart && cart.id ? String(cart.id) : '');
    if (orig === 'preview' && linkCheckOf(cart)) return prefix + 'saves-stamp:link:' + linkCheckOf(cart);
    if (orig === 'preview') return prefix + 'saves-stamp:' + PREVIEW_ID;
    if (orig === 'market') return prefix + 'saves-stamp:market:' + marketSaveSlug(cart);
    if (orig === 'local') return prefix + 'saves-stamp:local:' + id;
    return prefix + 'saves-stamp:official:' + id;
  }
  function readSlots(store, ns, cart) {
    if (!store) return [];
    var raw = store.get(saveKey(ns, cart));
    if (raw === null) {
      var leg = legacySaveKey(ns, cart);
      if (leg) raw = store.get(leg);
    }
    var a = null;
    try { a = JSON.parse(raw || 'null'); } catch (e) { a = null; }
    return Array.isArray(a) ? a : [];
  }
  function writeSlots(store, ns, cart, slots) {
    if (!store) return;
    store.set(saveKey(ns, cart), JSON.stringify(slots));
  }
  function uniquePrefixedId(prefix, base, taken) {
    var stem = prefix + base.slice(0, Math.max(1, 32 - prefix.length));
    if (!taken[stem]) return stem;
    var n = 2;
    while (n < 1000) {
      var tail = '_' + n;
      var cand = prefix + base.slice(0, Math.max(1, 32 - prefix.length - tail.length)).replace(/_+$/, '') + tail;
      if (!taken[cand]) return cand;
      n++;
    }
    return stem;
  }
  // Upserts a Market cart record into carts[] without ever allowing an unofficial community cart to overwrite
  // a built-in/official/user cart. Official signed releases update their linked built-in cart in place.
  function resolveMarketUpsert(carts, rec) {
    var list = Array.isArray(carts) ? carts : [];
    var isOfficial = !!(rec && rec.official);
    var baseId = sanitizeId((rec && rec.id) || (rec && rec.slug) || 'cart');
    var slug = (rec && typeof rec.slug === 'string' && SLUG_RE.test(rec.slug)) ? rec.slug : baseId;
    var title = (rec && rec.title) || baseId.toUpperCase();
    var src = (rec && rec.src) || '';
    var i, x, taken = Object.create(null);
    for (i = 0; i < list.length; i++) if (list[i] && list[i].id) taken[list[i].id] = true;

    if (isOfficial) {
      for (i = 0; i < list.length; i++) {
        x = list[i];
        if (!x || x.user || x.preview) continue;
        if ((!x.market || x.official) && (x.id === baseId || (x.slug && x.slug === slug))) {
          x.title = title || x.title;
          x.orig = src;
          x.official = true;
          x.slug = slug;
          delete x.origFiles;
          return { cart: x, created: false };
        }
      }
      var offId = taken[baseId] || baseId.indexOf('my_') === 0 ? uniquePrefixedId('off_', baseId, taken) : baseId;
      var offCart = { id: offId, slug: slug, title: title, orig: src, market: true, official: true };
      list.push(offCart);
      return { cart: offCart, created: true };
    }

    // Community (non-official) Market cart: update existing community install for the same slug if present.
    for (i = 0; i < list.length; i++) {
      x = list[i];
      if (x && !x.user && !x.preview && x.market && !x.official && (x.slug === slug || x.id === baseId)) {
        x.title = title || x.title;
        x.orig = src;
        x.slug = slug;
        delete x.origFiles;
        return { cart: x, created: false };
      }
    }
    var mktId = (taken[baseId] || baseId.indexOf('my_') === 0) ? uniquePrefixedId('mkt_', baseId, taken) : baseId;
    var mktCart = { id: mktId, slug: slug, title: title, orig: src, market: true, official: false };
    list.push(mktCart);
    return { cart: mktCart, created: true };
  }

  function trimZeros(a) { var n = a.length; while (n > 0 && a[n - 1] === 0) n--; return a.slice(0, n); }
  // a stored array exactly as writeSaves hands it to the cart (a[i] | 0): at most 64 entries, trailing zeros cut
  function clean(a) {
    if (!Array.isArray(a)) return [];
    var out = [];
    for (var i = 0; i < a.length && i < MAX_SLOTS; i++) out.push(a[i] | 0);
    return trimZeros(out);
  }
  function isBlank(a) { return clean(a).length === 0; }
  function same(a, b) {
    var x = clean(a), y = clean(b);
    if (x.length !== y.length) return false;
    for (var i = 0; i < x.length; i++) if (x[i] !== y[i]) return false;
    return true;
  }
  function printable(s) { return typeof s === 'string' ? s.slice(0, 64).replace(/[^\x20-\x7e]/g, '?') : ''; }

  // list: [{ id, title, slots, origin?, slug? }] in page order; meta: { saved, change } (change is written only in the page's own copy of
  // replaced saves); opts.keepBlank keeps carts with nothing saved (that copy). Returns { text, ids, titles }.
  function build(list, meta, opts) {
    var keep = !!(opts && opts.keepBlank), rows = [], ids = [], titles = [], seen = Object.create(null);
    for (var i = 0; i < list.length && ids.length < MAX_CARTS; i++) {
      var c = list[i], s = clean(c.slots), id = String(c.id);
      var orig = validOrigin(c.origin);
      var dedup = (orig ? orig + ':' : '') + id;
      if (!ID_RE.test(id) || seen[dedup] || (!keep && !s.length)) continue;
      seen[dedup] = true;
      var t = printable(c.title) || id;
      ids.push(id); titles.push(t);
      var extra = '';
      if (orig) extra += ', "origin": ' + JSON.stringify(orig);
      if (orig === 'market' && typeof c.slug === 'string' && SLUG_RE.test(c.slug) && c.slug !== id) {
        extra += ', "slug": ' + JSON.stringify(c.slug);
      }
      rows.push('    { "id": ' + JSON.stringify(id) + extra + ', "title": ' + JSON.stringify(t) + ', "slots": [' + s.join(', ') + '] }');
    }
    var change = printable(meta && meta.change);
    var text = '{\n  "format": "' + FORMAT + '",\n  "version": ' + VERSION + ',\n' +
      '  "saved": ' + JSON.stringify(printable(meta && meta.saved)) + ',\n' +
      (change ? '  "change": ' + JSON.stringify(change) + ',\n' : '') +
      '  "carts": [' + (rows.length ? '\n' + rows.join(',\n') + '\n  ' : '') + ']\n}\n';
    return { text: text, ids: ids, titles: titles };
  }

  function fail(m) { return { ok: false, error: m, file: null }; }
  // text -> { ok, error, file: { version, saved, change, carts: [{ id, slots, origin?, slug? }] } }; all or nothing
  function read(text) {
    if (typeof text !== 'string') return fail('it is not text');
    if (text.length > MAX_CHARS) return fail(TOO_BIG);
    if (text.charCodeAt(0) === 0xfeff) text = text.slice(1);
    var o;
    try { o = JSON.parse(text); } catch (e) { return fail('it is not a save file (not valid JSON)'); }
    if (!o || typeof o !== 'object' || Array.isArray(o) || o.format !== FORMAT) return fail('it is not an Ember Pocket save file');
    var v = o.version;
    if (typeof v !== 'number' || !isFinite(v) || Math.floor(v) !== v || v < 1) return fail('its format version is missing or not a whole number');
    if (v > VERSION) return fail('it was made by a newer Ember Pocket (save format ' + v + '); this page reads format ' + VERSION);
    if (!Array.isArray(o.carts)) return fail('it has no list of carts');
    if (o.carts.length > MAX_CARTS) return fail('it lists more than ' + MAX_CARTS + ' carts');
    var carts = [], seen = Object.create(null);
    for (var i = 0; i < o.carts.length; i++) {
      var c = o.carts[i], n = i + 1;
      if (!c || typeof c !== 'object' || Array.isArray(c)) return fail('cart entry ' + n + ' is not an object');
      if (typeof c.id !== 'string' || !ID_RE.test(c.id)) return fail('cart entry ' + n + ' has a bad cart id');
      var orig = validOrigin(c.origin);
      var dedup = (orig ? orig + ':' : '') + c.id;
      if (seen[dedup]) return fail('it lists ' + c.id + ' twice');
      seen[dedup] = true;
      var s = c.slots;
      if (!Array.isArray(s)) return fail(c.id + ': its slots are not a list');
      if (s.length > MAX_SLOTS) return fail(c.id + ': more than ' + MAX_SLOTS + ' slots');
      for (var j = 0; j < s.length; j++) {
        var x = s[j];
        if (typeof x !== 'number' || Math.floor(x) !== x || x < -2147483648 || x > 2147483647) return fail(c.id + ': slot ' + j + ' is not a 32-bit whole number');
      }
      var entry = { id: c.id, slots: clean(s) };
      if (orig) entry.origin = orig;
      if (typeof c.slug === 'string' && SLUG_RE.test(c.slug)) entry.slug = c.slug;
      carts.push(entry);
    }
    return { ok: true, error: '', file: { version: v, saved: printable(o.saved), change: printable(o.change), carts: carts } };
  }

  function matchCart(fc, sc) {
    if (!fc || !sc) return false;
    var fOrig = validOrigin(fc.origin);
    var sOrig = validOrigin(sc.origin) || cartOrigin(sc);
    if (fOrig) {
      if (fOrig !== sOrig) return false;
      if (fc.id === sc.id) return true;
      if (fOrig === 'market') {
        var fSlug = fc.slug || fc.id;
        var sSlug = sc.slug || sc.id;
        if (fSlug && sSlug && fSlug === sSlug) return true;
      }
      return false;
    }
    // Legacy v1 file entry without origin: match by exact id (never cross-match market slug).
    return fc.id === sc.id;
  }

  // file: read().file; shipped: [{ id, title, origin?, slug? }] in page order; have(id): that cart's stored slots.
  // rows (page order): carts whose slots would change, { id, title, slots, was, replaces, clears };
  // same: shipped ids whose slots already match; unknown: ids the page does not ship (file order).
  function plan(file, shipped, have) {
    var rows = [], sameIds = [], unknown = [];
    file.carts.forEach(function (fc) {
      var found = shipped.some(function (sc) { return matchCart(fc, sc); });
      if (!found) unknown.push(fc.origin ? fc.origin + ':' + fc.id : fc.id);
    });
    shipped.forEach(function (sc) {
      var fc = null;
      file.carts.forEach(function (c) { if (!fc && matchCart(c, sc)) fc = c; });
      if (!fc) return;
      var was = clean(have(sc.id));
      if (same(was, fc.slots)) { sameIds.push(sc.id); return; }
      rows.push({ id: sc.id, title: sc.title, slots: fc.slots, was: was, replaces: was.length > 0, clears: was.length > 0 && fc.slots.length === 0 });
    });
    return { rows: rows, same: sameIds, unknown: unknown };
  }

  function joinAnd(list) { return list.length < 2 ? (list[0] || '') : list.slice(0, -1).join(', ') + ' and ' + list[list.length - 1]; }
  function two(n) { return (n < 10 ? '0' : '') + n; }
  // the download name for a local Date
  function fileName(d) {
    return 'ember-pocket-saves-' + d.getFullYear() + '-' + two(d.getMonth() + 1) + '-' + two(d.getDate()) + '-' + two(d.getHours()) + two(d.getMinutes()) + '.json';
  }
  // 'YYYY-MM-DD HH:MM' in local time from an ISO time string, or '' when it is not one
  function stamp(saved) {
    if (typeof saved !== 'string' || !/^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}/.test(saved)) return '';
    var d = new Date(saved);
    if (isNaN(d.getTime())) return '';
    return d.getFullYear() + '-' + two(d.getMonth() + 1) + '-' + two(d.getDate()) + ' ' + two(d.getHours()) + ':' + two(d.getMinutes());
  }

  EP.Saves = { FORMAT: FORMAT, VERSION: VERSION, MAX_CHARS: MAX_CHARS, MAX_SLOTS: MAX_SLOTS, MAX_CARTS: MAX_CARTS, ID_RE: ID_RE,
    SLUG_RE: SLUG_RE, ORIGINS: ORIGINS, TOO_BIG: TOO_BIG, cartOrigin: cartOrigin, saveKey: saveKey, legacySaveKey: legacySaveKey,
    stampKey: stampKey, readSlots: readSlots, writeSlots: writeSlots, resolveMarketUpsert: resolveMarketUpsert, matchCart: matchCart,
    clean: clean, isBlank: isBlank, same: same, build: build, read: read, plan: plan, joinAnd: joinAnd,
    fileName: fileName, stamp: stamp, touchLink: touchLink, linkCheckOf: linkCheckOf, LINK_SAVES_MAX: LINK_SAVES_MAX };
  if (typeof module === 'object' && module && module.exports) module.exports = EP.Saves;
})();
