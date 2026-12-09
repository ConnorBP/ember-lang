/* EP.Saves (pure, no DOM, no storage, no clock): the Ember Pocket save file (spec RC 4.B.14). Builds, reads and plans
 * save files; app.js owns storage, the download, the file picker, the pasted text and the Saves panel. ASCII only. */
(function () {
  'use strict';
  var EP = (window.EP = window.EP || {});
  var FORMAT = 'ember-pocket-saves', VERSION = 1, MAX_CHARS = 65536, MAX_SLOTS = 64, MAX_CARTS = 64;
  var ID_RE = /^[a-z][a-z0-9_]{0,31}$/;
  var TOO_BIG = 'it is too big to be a save file (over 64 KB)';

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

  // list: [{ id, title, slots }] in page order; meta: { saved, change } (change is written only in the page's own copy of
  // replaced saves); opts.keepBlank keeps carts with nothing saved (that copy). Returns { text, ids, titles }.
  function build(list, meta, opts) {
    var keep = !!(opts && opts.keepBlank), rows = [], ids = [], titles = [];
    for (var i = 0; i < list.length && ids.length < MAX_CARTS; i++) {
      var c = list[i], s = clean(c.slots), id = String(c.id);
      if (!ID_RE.test(id) || ids.indexOf(id) >= 0 || (!keep && !s.length)) continue;
      var t = printable(c.title) || id;
      ids.push(id); titles.push(t);
      rows.push('    { "id": ' + JSON.stringify(id) + ', "title": ' + JSON.stringify(t) + ', "slots": [' + s.join(', ') + '] }');
    }
    var change = printable(meta && meta.change);
    var text = '{\n  "format": "' + FORMAT + '",\n  "version": ' + VERSION + ',\n' +
      '  "saved": ' + JSON.stringify(printable(meta && meta.saved)) + ',\n' +
      (change ? '  "change": ' + JSON.stringify(change) + ',\n' : '') +
      '  "carts": [' + (rows.length ? '\n' + rows.join(',\n') + '\n  ' : '') + ']\n}\n';
    return { text: text, ids: ids, titles: titles };
  }

  function fail(m) { return { ok: false, error: m, file: null }; }
  // text -> { ok, error, file: { version, saved, change, carts: [{ id, slots }] } }; all or nothing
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
    var carts = [], seen = [];
    for (var i = 0; i < o.carts.length; i++) {
      var c = o.carts[i], n = i + 1;
      if (!c || typeof c !== 'object' || Array.isArray(c)) return fail('cart entry ' + n + ' is not an object');
      if (typeof c.id !== 'string' || !ID_RE.test(c.id)) return fail('cart entry ' + n + ' has a bad cart id');
      if (seen.indexOf(c.id) >= 0) return fail('it lists ' + c.id + ' twice');
      seen.push(c.id);
      var s = c.slots;
      if (!Array.isArray(s)) return fail(c.id + ': its slots are not a list');
      if (s.length > MAX_SLOTS) return fail(c.id + ': more than ' + MAX_SLOTS + ' slots');
      for (var j = 0; j < s.length; j++) {
        var x = s[j];
        if (typeof x !== 'number' || Math.floor(x) !== x || x < -2147483648 || x > 2147483647) return fail(c.id + ': slot ' + j + ' is not a 32-bit whole number');
      }
      carts.push({ id: c.id, slots: clean(s) });
    }
    return { ok: true, error: '', file: { version: v, saved: printable(o.saved), change: printable(o.change), carts: carts } };
  }

  // file: read().file; shipped: [{ id, title }] in page order; have(id): that cart's stored slots.
  // rows (page order): carts whose slots would change, { id, title, slots, was, replaces, clears };
  // same: shipped ids whose slots already match; unknown: ids the page does not ship (file order).
  function plan(file, shipped, have) {
    var rows = [], sameIds = [], unknown = [], ids = shipped.map(function (c) { return c.id; });
    file.carts.forEach(function (c) { if (ids.indexOf(c.id) < 0) unknown.push(c.id); });
    shipped.forEach(function (sc) {
      var fc = null;
      file.carts.forEach(function (c) { if (c.id === sc.id) fc = c; });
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
    TOO_BIG: TOO_BIG, clean: clean, isBlank: isBlank, same: same, build: build, read: read, plan: plan, joinAnd: joinAnd,
    fileName: fileName, stamp: stamp };
})();
