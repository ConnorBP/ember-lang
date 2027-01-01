/* EP.TwoWindows: the same cart open in two windows (two tabs, the installed app beside a tab). Nothing that was typed in one of them
 * is ever overwritten unseen by the other. Pure: the page hands in the store and what to do.
 *   create({ kv, ns, peek, note, on, me?, hooks }) -> { kv, attach, open, close, settle, event, gone, owes, me }
 *     kv    the page's key-value store { get, set, del, keys, durable }; the returned kv is the one CartStore must write through: attach(CartStore.create(that kv, ns))
 *     peek(key)        what the browser's own storage holds under key now (null when nothing), not what this window remembers of it
 *     note(key, text)  writes one of this file's small records, text null takes it away; a write that does not fit is no error
 *     on()             false while there is no browser storage (an embedded page): then everything here stands aside
 *     hooks.mine(whole)  { files: {path: text}, order: [path], unsaved: {path: true} }: the cart as this window shows it, and which of its
 *                      files hold something typed here that is not stored (whole: all of them count, see settle)
 *     hooks.listed(id) whether the list of My carts names the cart
 *     hooks.stuck(id)  the text that is kept as the cart's stuck draft, or null
 *     hooks.show({ texts: {path: text}, gone: [path], order: [path], recovered: [path] })   take this over: nothing was typed here in these files
 *     hooks.again()    store the whole cart as this window shows it
 *     hooks.tell(what, x)  'there' (the other window's text was kept, x = the kept project), 'here' (the same for this window's text),
 *                      'spare' (a copy of the other window's text, of which a part was replaced here, x = the kept project),
 *                      'badlist' (the list of files could not be read and was set aside),
 *                      'back' (files that were removed there and typed in here stay, x = names), 'deleted', 'full' (no room to keep the other text)
 *
 * settle() is called before every write: it compares the store with what this window last read or wrote. What another window changed
 * is shown here when nothing was typed here in that file. When something was typed on both sides, the other text is put aside first
 * (CartStore.keepOther) and then the caller writes. It answers false when there was no room to put it aside: the caller must not write.
 * event(key, value) takes a storage event. Two windows that write in the same moment do not see each other's write before their own;
 * the one whose text stays learns the other text from the event and puts it aside.
 *
 * So that a window can tell "the other one built on my text" from "the other one never saw it", each write leaves a record under
 * ns + 'who:<cart>': { path: { h, by, w, k } } with h the hash of the stored text, by the window that wrote it, w how many writes of each
 * window it builds on, k how many of each were put aside. It is written before the text, so a text with an older record (cut off in
 * between, or written by a page from before this file) never passes for a known one: what this window showed is then kept. */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};
  var node = typeof module === 'object' && module && module.exports;
  var CartStore = node ? require('./cart_store.js') : EP.CartStore;
  var ENTRY = (node ? require('./cart_files.js') : EP.CartFiles).ENTRY;
  var MAX_WINDOWS = 12;                                // windows a record remembers; one that is forgotten counts as not seen, which only keeps a copy too many

  function isText(v) { return typeof v === 'string'; }
  function has(o, k) { return Object.prototype.hasOwnProperty.call(o, k); }
  function hash(t) {
    if (t === null || t === undefined) return '-';
    var a = 0x811c9dc5, b = 0x9e3779b9;
    for (var i = 0; i < t.length; i++) { var c = t.charCodeAt(i); a = Math.imul(a ^ c, 0x01000193); b = Math.imul(b ^ c, 0x85ebca6b); b ^= b >>> 13; }
    return t.length.toString(36) + '.' + (a >>> 0).toString(36) + (b >>> 0).toString(36);
  }
  function counts(o) {                                 // a stored { window: count }, read as untrusted
    var out = {};
    if (o && typeof o === 'object') Object.keys(o).slice(-MAX_WINDOWS).forEach(function (k) { if (/^[w#]/.test(k) && typeof o[k] === 'number' && o[k] > 0) out[k] = o[k]; });
    return out;
  }
  function parseWho(raw) {
    var out = {}, o;
    if (!isText(raw)) return out;
    try { o = JSON.parse(raw); } catch (e) { return out; }
    if (!o || typeof o !== 'object') return out;
    Object.keys(o).forEach(function (p) {
      var r = o[p];
      if (p !== '__proto__' && r && typeof r === 'object' && isText(r.h) && isText(r.by)) out[p] = { h: r.h, by: r.by, w: counts(r.w), k: counts(r.k) };
    });
    return out;
  }
  // the newest last, so that the oldest windows are the ones forgotten
  function raise(map, who, n) { if (!(map[who] >= n)) { delete map[who]; map[who] = n; } }
  function join(a, b) { var o = {}; [a, b].forEach(function (m) { Object.keys(m).forEach(function (k) { raise(o, k, m[k]); }); }); return o; }
  function newest(map) { var o = {}; Object.keys(map).slice(-MAX_WINDOWS).forEach(function (k) { o[k] = map[k]; }); return o; }

  function create(o) {
    var kv = o.kv, ns = o.ns, peek = o.peek, hooks = o.hooks;
    var me = o.me || 'w' + Math.floor(Math.random() * 2176782336).toString(36) + Math.floor(Math.random() * 1296).toString(36);
    var clock = 0, cart = null, busy = false;
    var owed = [];                                     // [{ id, orig, files }]: projects to put aside that found no room yet (whichever cart is on screen now)
    var shelf = null, K = null;                        // the page's CartStore (attach): one for both, for it remembers an unreadable list of files that must stay where it is
    function whoKey(id) { return ns + 'who:' + id; }

    // { id, path } of a key that holds a cart's text, else null (a shared link's keys, id '#...', are never stored)
    function textKey(key) {
      if (key.indexOf(ns) !== 0) return null;
      var rest = key.slice(ns.length), m = /^draft:([^:#]+)$/.exec(rest);
      if (m) return { id: m[1], path: ENTRY };
      m = /^fdraft:([^:#]+):(.+)$/.exec(rest);
      return m ? { id: m[1], path: m[2] } : null;
    }
    function keyOf(path) { return path === ENTRY ? K.draft(cart.id) : K.fdraft(cart.id, path); }
    function original(path) {                          // the cart's own text of a file, undefined when it has none
      var g = cart.orig;
      if (g && typeof g === 'object') return has(g, path) ? g[path] : undefined;
      return path === ENTRY ? g : undefined;
    }
    function textAt(path, raw) { return isText(raw) && (raw.length || path !== ENTRY) ? raw : original(path); }

    // who wrote the text raw and what it builds on, by the record rec (or nothing known of it)
    function identity(rec, raw) {
      var h = hash(raw);
      if (cart) cart.met[h] = true;
      if (rec && rec.h === h) return { by: rec.by, w: join(rec.w, {}), k: join(rec.k, {}) };
      var w = {};
      if (raw !== null) w['#' + h] = 1;
      return { by: raw === null ? '' : '#' + h, w: w, k: {} };
    }
    function knowOf(path) {
      if (!has(cart.know, path)) cart.know[path] = identity(parseWho(cart.who)[path], has(cart.raw, keyOf(path)) ? cart.raw[keyOf(path)] : null);
      return cart.know[path];
    }

    // ---- every write of a cart's text goes through here ----
    function write(key, text) {
      var put = function () { if (text === null) kv.del(key); else kv.set(key, text); };
      var at = o.on() ? textKey(key) : null, open = !!cart && o.on();
      if (!at) {
        put();
        if (open && key === K.manifest(cart.id)) { cart.raw[key] = peek(key); cart.order = storedFiles(); }
        return;
      }
      open = open && cart.id === at.id;
      var now = peek(key);
      if (now === text) { put(); if (open) cart.raw[key] = now; return; }
      var old = peek(whoKey(at.id)), all = parseWho(old);
      var base = open && cart.raw[key] === now ? knowOf(at.path) : identity(all[at.path], now);
      if (base.live && isText(now) && isText(text) && cut(now, text)) spare(at.path);
      var w = join(base.w, {}), n = ++clock;
      raise(w, me, n);
      all[at.path] = { h: hash(text), by: me, w: newest(w), k: newest(base.k) };
      o.note(whoKey(at.id), JSON.stringify(all));
      put();
      if (text !== null && !kv.durable(key)) { o.note(whoKey(at.id), old); return; }   // it did not fit: the store holds what it held
      if (open) { cart.raw[key] = peek(key); cart.know[at.path] = { by: me, w: w, k: base.k }; cart.order = storedFiles(); }
    }

    // The first write here over a text that came from another window while this one was open, and more than a few words of that text are gone in it
    // (everything marked and written over, a part cut out): a copy is put aside, one for each cart, with a line in the Log only. It may be hours of work.
    function cut(was, text) {
      var n = Math.min(was.length, text.length), p = 0, e = 0;
      while (p < n && was.charCodeAt(p) === text.charCodeAt(p)) p++;
      while (e < n - p && was.charCodeAt(was.length - 1 - e) === text.charCodeAt(text.length - 1 - e)) e++;
      return was.length - p - e >= 24;
    }
    function spare(path) {
      if (busy) return;
      var r = shelf.read(cart.id, cart.orig, peek), files = {};
      r.order.forEach(function (p) { files[p] = r.files[p]; });
      if (files[path] === original(path)) return;
      var kept = shelf.keepOther(cart.id, files, cart.orig, true);
      if (kept && !kept.plain) hooks.tell('spare', kept);
    }

    // the files the stored list names (or what stands for it while there is none), without reading their text
    function listNow() {
      var m = peek(K.manifest(cart.id)), man = isText(m) ? CartStore.parseManifest(m) : null, g = cart.orig, d;
      if (man) return man.files;
      d = peek(K.draft(cart.id));
      return g && typeof g === 'object' && !(isText(d) && d.length) ? [ENTRY].concat(Object.keys(g).filter(function (p) { return p !== ENTRY; })) : [ENTRY];
    }
    // and the files whose text is stored although the list does not name them (the list did not fit, or is written next): reading adopts them as well
    function storedFiles() {
      var list = listNow().slice(), prefix = K.fdraftPrefix(cart.id);
      Object.keys(cart.raw).forEach(function (key) { var p = key.slice(prefix.length); if (key.indexOf(prefix) === 0 && cart.raw[key] !== null && list.indexOf(p) < 0) list.push(p); });
      return list;
    }
    // from now on what the store holds is what this window knows
    function rebase(r) {
      cart.raw = {};
      cart.raw[K.manifest(cart.id)] = peek(K.manifest(cart.id));
      r.order.forEach(function (p) { cart.raw[keyOf(p)] = peek(keyOf(p)); });
      cart.raw[K.draft(cart.id)] = peek(K.draft(cart.id));
      cart.order = r.order.slice();
      cart.who = peek(whoKey(cart.id));
      cart.know = {};
    }
    // a cart comes on screen: what the store holds of it is what is shown. orig as CartStore takes it
    function open(id, orig) {
      cart = null;
      if (!o.on() || id.charAt(0) === '#') return;
      cart = { id: id, orig: orig, raw: {}, order: [], who: null, know: {}, met: {}, gone: '', listed: hooks.listed(id), stranger: false, full: false };
      rebase(shelf.read(id, orig, peek));
    }
    function close() { cart = null; }

    function changed() {
      if (Object.keys(cart.raw).some(function (key) { return peek(key) !== cart.raw[key]; })) return true;
      var prefix = K.fdraftPrefix(cart.id);
      return kv.keys(prefix).some(function (key) { return !has(cart.raw, key) && peek(key) !== null; });
    }
    function stored() { return peek(K.draft(cart.id)) !== null || kv.keys(K.fdraftPrefix(cart.id)).some(function (key) { return peek(key) !== null; }); }

    // what became of the text b that this window showed in path, now that the store holds raw: 'known' (the other window built on it, or it holds
    // all of it), 'aside' (the other window put it aside), 'lost' (the other window never saw it)
    function fate(path, rec, raw, t, b) {
      var mine = knowOf(path), n = mine.w[mine.by] || 0;
      var valid = !!rec && rec.h === hash(raw);
      if (valid && rec.k[mine.by] >= n && n) return 'aside';
      if (valid && rec.w[mine.by] >= n && n) return 'known';
      if (t !== undefined && CartStore.within(b, t)) return 'known';
      if (!valid) {                                    // a page from before this file writes without a word: its own next writes are not kept one by one
        if (mine.by.charAt(0) === '#' && cart.stranger) return 'known';
        cart.stranger = true;
      }
      return 'lost';
    }

    // puts a project aside; true when it is safe (or the original itself)
    function aside(files, what) {
      var kept = shelf.keepOther(cart.id, files, cart.orig);
      if (!kept) { if (!cart.full) { cart.full = true; hooks.tell('full'); } return false; }
      cart.full = false;
      if (!kept.plain) hooks.tell(what, kept);
      return true;
    }

    // whole: the caller is about to store the whole cart again, because the store holds nothing of it any more (gone())
    function settle(whole) {
      if (!cart || busy || !o.on()) return true;
      busy = true;
      try {
        owed = owed.filter(function (f) { return !shelf.keepOther(f.id, f.files, f.orig); });
        return look(!!whole);
      } finally { busy = false; }
    }
    function look(whole) {
      if (cart.listed && !hooks.listed(cart.id) && !stored()) {
        if (!cart.gone) { cart.gone = 'deleted'; hooks.tell('deleted'); }
        if (!whole) return true;
      } else if (cart.gone === 'deleted') cart.gone = '';   // it was put back there
      if (cart.gone && !whole) return true;
      if (!changed()) return true;
      var r = shelf.read(cart.id, cart.orig, peek), mine = hooks.mine(whole), who = parseWho(peek(whoKey(cart.id)));
      var texts = {}, gone = [], back = [], know = {}, seen = {}, theirs = false, here = '', again = false;
      var stuck = hooks.stuck(cart.id);
      var wasEntry = textAt(ENTRY, cart.raw[K.draft(cart.id)]);
      // a page that started while this one compiled took the text for one that hung the compiler, and set it aside. This window runs, so it did not
      if (isText(stuck) && stuck === wasEntry && stuck !== original(ENTRY) && peek(K.draft(cart.id)) === null) again = true;
      else cart.order.concat(r.order, mine.order).forEach(function (p) {
        if (seen['/' + p]) return;
        seen['/' + p] = true;
        var b = cart.order.indexOf(p) >= 0 ? textAt(p, has(cart.raw, keyOf(p)) ? cart.raw[keyOf(p)] : null) : undefined;
        var raw = peek(keyOf(p)), t = r.order.indexOf(p) >= 0 ? r.files[p] : undefined;
        if (t === b) { know[p] = knowOf(p); return; }
        var id = identity(who[p], raw);
        if (mine.unsaved[p]) {
          var m = knowOf(p);
          know[p] = { by: m.by, w: join(m.w, id.w), k: join(m.k, id.k) };
          if (t === undefined) back.push(p);
          else if (t !== mine.files[p] && t !== original(p)) { theirs = true; if (id.by) raise(know[p].k, id.by, id.w[id.by]); }
          return;
        }
        if (b !== undefined && b !== original(p)) { var f = fate(p, who[p], raw, t, b); if (f === 'lost' || (f === 'aside' && !here)) here = f; }
        know[p] = id;
        id.live = true;
        if (t === undefined) gone.push(p); else texts[p] = t;
      });
      if (r.badKey) hooks.tell('badlist');
      if (again) { rebase(r); hooks.again(); return true; }
      if (theirs) { var other = {}; r.order.forEach(function (p) { other[p] = r.files[p]; }); if (!aside(other, 'there')) return false; }
      if (here) { var own = {}; cart.order.forEach(function (p) { var t = textAt(p, cart.raw[keyOf(p)]); own[p] = isText(t) ? t : mine.files[p]; if (!isText(own[p])) delete own[p]; }); if (!aside(own, 'here')) return false; }
      var order = r.order.concat(mine.order.filter(function (p) { return r.order.indexOf(p) < 0 && mine.unsaved[p]; }));
      rebase(r);
      cart.know = know;
      if (Object.keys(texts).length || gone.length || !sameList(order, mine.order)) hooks.show({ texts: texts, gone: gone, order: order, recovered: r.recovered });
      if (back.length && !whole) hooks.tell('back', back);
      return true;
    }
    function sameList(a, b) { return a.length === b.length && a.every(function (p, i) { return b[i] === p; }); }

    // A storage event (key null: everything was cleared, value null: the key went). True when it is about the cart on screen: the page then calls
    // settle() as soon as it suits it.
    function event(key, value) {
      if (!cart || !o.on()) return false;
      if (key === null) { cart.gone = 'cleared'; return false; }
      if (key === K.manifest(cart.id)) return true;
      var at = textKey(key);
      if (!at || at.id !== cart.id) return false;
      var now = peek(key);
      if (isText(value) && value !== now && now === cart.raw[key] && knowOf(at.path).by === me && value !== original(at.path) && !cart.met[hash(value)]) {
        // this window's own write went over that text before it was seen here
        cart.met[hash(value)] = true;
        var r = shelf.read(cart.id, cart.orig, peek), files = {};
        r.order.forEach(function (p) { files[p] = r.files[p]; });
        files[at.path] = value;
        if (!aside(files, 'there')) owed.push({ id: cart.id, orig: cart.orig, files: files });
      }
      return true;
    }

    return {
      kv: { get: kv.get, keys: kv.keys, durable: kv.durable, set: function (key, text) { write(key, text); }, del: function (key) { write(key, null); } },
      attach: function (store) { shelf = store; K = store.keys; }, open: open, close: close, settle: settle, event: event, me: me,
      gone: function () { return cart ? cart.gone : ''; },       // '', 'deleted' (in the other window) or 'cleared' (the whole store): the store holds nothing of the cart on screen
      owes: function () { return owed.length > 0; }   // a text that is in no store yet
    };
  }

  EP.TwoWindows = { create: create, hash: hash };
  if (node) module.exports = EP.TwoWindows;
})();
