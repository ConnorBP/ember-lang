/* EP.CartStore: what a cart project keeps in browser storage. Pure: the page hands in the key-value store.
 *   create(kv, ns) with kv = { get(key), set(key, text), del(key), keys(prefix), durable?(key) }, ns the key namespace
 * Keys (after ns): draft:<id> is the entry file's text (absent while it equals the original), files:<id> the manifest
 * { v:1, entry, files:[path], tabs:[path], active, view:{ path: { sel:[start,end], scroll:[x,y] } } }, fdraft:<id>:<path> the
 * text of every other file. A cart without a manifest is a one-file project: such a cart writes exactly the keys it always did.
 * `orig` is the cart's original: its entry text (a string), or the files of an original of several files ({ path: text }, the
 * shipped carts HOMEFIRE, LAST EMBER and WARMLINGS). A file of the original is not stored while it equals it; a cart whose original has
 * several files and that has no manifest is that original, and its manifest is written with the first draft of its entry so
 * that a stored entry is never taken for the one-file draft an older page kept (which has no manifest and opens as one file).
 * Nothing the user wrote is dropped silently: a stored file the manifest does not list is adopted as recovered, a manifest that
 * does not parse moves to bad:files:<id>, and a write that is interrupted leaves a file too many, never one too few
 * (a new file is written before the manifest names it, a removed one is unnamed before its text goes). These writes replace
 * another copy and are checked with kv.durable, and the other copy stays when storage did not take them: the bad: copy of an
 * unparsable manifest (until it sticks the manifest stays and read() reports badHeld, and writeManifest writes nothing for that
 * cart), the stuck pair and what it sets aside, the kept projects, and the copy a rename stages. */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};
  var Files = typeof module === 'object' && module && module.exports ? require('./cart_files.js') : EP.CartFiles;
  var Bundle = typeof module === 'object' && module && module.exports ? require('./cart_bundle.js') : EP.CartBundle;

  // each entry once, in order, in one pass (a stored list is read as untrusted)
  function onceEach(list, keep) {
    var seen = Object.create(null), out = [];
    list.forEach(function (t) { if (isText(t) && keep(t) && !seen[t]) { seen[t] = true; out.push(t); } });
    return out;
  }
  function isText(v) { return typeof v === 'string'; }
  function has(o, key) { return Object.prototype.hasOwnProperty.call(o, key); }
  // the original as { path: text } when it has several files, else null; entryOf is the text of its entry file
  function partsOf(orig) { return orig && typeof orig === 'object' && Object.keys(orig).length > 1 ? orig : null; }
  function entryOf(orig) { return orig && typeof orig === 'object' ? orig[Files.ENTRY] : orig; }
  function sameFiles(a, b) {
    var names = Object.keys(a);
    return names.length === Object.keys(b).length && names.every(function (p) { return has(b, p) && a[p] === b[p]; });
  }
  // whether the text a stands whole in b: b is a with something added in one place (or a itself)
  function within(a, b) {
    var n = a.length, d = b.length - n, p = 0;
    if (d < 0) return false;
    if (d === 0) return a === b;
    while (p < n && a.charCodeAt(p) === b.charCodeAt(p)) p++;
    return a.slice(p) === b.slice(p + d);
  }
  // a number of 15 figures for a text (below 2 to the 53rd, so that the keys after it can be counted on)
  function textNumber(t) {
    var a = 0x811c9dc5, b = 0x9e3779b9;
    for (var i = 0; i < t.length; i++) { var c = t.charCodeAt(i); a = Math.imul(a ^ c, 0x01000193); b = Math.imul(b ^ c, 0x85ebca6b); b ^= b >>> 13; }
    return ((a >>> 0) % 900000 + 100000) * 1e9 + (b >>> 0) % 1e9;
  }
  // whether the project big holds every file of small with all of its text
  function holds(big, small) { return Object.keys(small).every(function (p) { return has(big, p) && within(small[p], big[p]); }); }
  function sameNames(a, b) { return a.length === b.length && a.every(function (p) { return b.indexOf(p) >= 0; }); }
  function namesOf(orig) { return [Files.ENTRY].concat(Object.keys(orig).filter(function (p) { return p !== Files.ENTRY; })); }
  function isPair(a) { return Array.isArray(a) && a.length === 2 && typeof a[0] === 'number' && typeof a[1] === 'number' && a[0] >= 0 && a[1] >= 0; }

  // the manifest as stored, checked: null when it is not one this page wrote
  function parseManifest(raw) {
    var m;
    try { m = JSON.parse(raw); } catch (e) { return null; }
    if (!m || typeof m !== 'object' || m.v !== 1 || m.entry !== Files.ENTRY || !Array.isArray(m.files)) return null;
    var seen = {}, i;
    for (i = 0; i < m.files.length; i++) {
      if (!Bundle.validName(m.files[i]) || seen[m.files[i]]) return null;
      seen[m.files[i]] = true;
    }
    if (!seen[m.entry]) return null;
    var tabs = Array.isArray(m.tabs) ? onceEach(m.tabs, function (t) { return seen[t] === true; }) : [];
    var view = {};
    if (m.view && typeof m.view === 'object') {
      Object.keys(m.view).forEach(function (p) {
        var v = m.view[p];
        if (seen[p] && v && typeof v === 'object') view[p] = { sel: isPair(v.sel) ? v.sel : [0, 0], scroll: isPair(v.scroll) ? v.scroll : [0, 0] };
      });
    }
    return { entry: m.entry, files: m.files.slice(), tabs: tabs, active: isText(m.active) && seen[m.active] ? m.active : m.entry, view: view };
  }

  function create(kv, ns) {
    var k = {
      draft: function (id) { return ns + 'draft:' + id; },
      manifest: function (id) { return ns + 'files:' + id; },
      fdraftPrefix: function (id) { return ns + 'fdraft:' + id + ':'; },
      fdraft: function (id, path) { return ns + 'fdraft:' + id + ':' + path; },
      stuck: function (id) { return ns + 'stuck:' + id; },
      fstuck: function (id) { return ns + 'fstuck:' + id; },
      prevCart: function (id) { return ns + 'prev:' + id + ':cart'; },
      bad: function (id) { return ns + 'bad:files:' + id; },
      badStuck: function (id) { return ns + 'bad:fstuck:' + id; }
    };

    var held = {};
    function freeBadKey(id, base) {
      base = base || k.bad(id);
      var key = base, n = 1;
      while (kv.get(key) !== null) { n++; key = base + '.' + n; }
      return key;
    }
    function stored(key, text) { kv.set(key, text); return !kv.durable || kv.durable(key); }
    function isDurable(key) { return !kv.durable || kv.durable(key); }

    // Writes that must all stick before another copy goes: rollback puts every key back as it was.
    function journal() {
      var undo = [];
      function note(key) { undo.push([key, kv.get(key)]); }
      return {
        set: function (key, text) { note(key); return stored(key, text); },
        del: function (key) { note(key); kv.del(key); },
        entry: function (id, text, orig) { if (text === entryOf(orig)) { this.del(k.draft(id)); return true; } return this.set(k.draft(id), text); },
        rollback: function () {
          undo.reverse().forEach(function (u) { if (u[1] === null) kv.del(u[0]); else kv.set(u[0], u[1]); });
          undo = [];
        }
      };
    }

    // The project as a cold load sees it. Moves an unparsable manifest aside (the only write); badHeld: storage had no room for
    // the copy, so the manifest was left where it is and writeManifest writes nothing for this cart until the next read.
    //   { entry, files:{path:text}, order, tabs, active, view, hasDraft, hasManifest, recovered, missing, skipped, badKey, badHeld }
    // get (may be left out): where the texts are read, when it is not kv.get (two_windows.js: what the browser's storage itself holds)
    function read(id, orig, get) {
      get = get || kv.get;
      var draft = get(k.draft(id)), parts = partsOf(orig);
      var entryText = (isText(draft) && draft.length) ? draft : entryOf(orig);
      var raw = get(k.manifest(id)), man = null, badKey = null, badHeld = false;
      if (raw !== null) {
        man = parseManifest(raw);
        if (!man) {
          badKey = freeBadKey(id);
          if (stored(badKey, raw)) kv.del(k.manifest(id));
          else { kv.del(badKey); badKey = null; badHeld = true; }
        }
      }
      held[id] = badHeld;
      var files = {}, order = [Files.ENTRY], missing = [], recovered = [], skipped = [], hasDraft = isText(draft) && draft.length > 0;
      files[Files.ENTRY] = entryText;
      var listed = man ? man.files : (parts && !hasDraft ? namesOf(parts) : []);
      listed.forEach(function (p) {
        if (p === Files.ENTRY) return;
        var t = get(k.fdraft(id, p));
        if (isText(t)) { files[p] = t; order.push(p); hasDraft = true; }
        else if (parts && has(parts, p)) { files[p] = parts[p]; order.push(p); }
        else missing.push(p);
      });
      if (parts && man && !sameNames(order, namesOf(parts))) hasDraft = true;
      var prefix = k.fdraftPrefix(id);
      kv.keys(prefix).sort().forEach(function (key) {
        var p = key.slice(prefix.length), t;
        if (p !== Files.ENTRY && (Object.prototype.hasOwnProperty.call(files, p) || missing.indexOf(p) >= 0)) return;
        t = get(key);
        if (!isText(t)) return;
        if (!Bundle.validName(p) || p === Files.ENTRY) { skipped.push(p); return; }
        files[p] = t; order.push(p); recovered.push(p); hasDraft = true;
      });
      var tabs = man ? onceEach(man.tabs, function (t) { return files[t] !== undefined; }) : [];
      recovered.forEach(function (p) { if (tabs.indexOf(p) < 0) tabs.push(p); });
      if (tabs.indexOf(Files.ENTRY) < 0) tabs.unshift(Files.ENTRY);
      var active = man && files[man.active] !== undefined ? man.active : Files.ENTRY;
      return { entry: Files.ENTRY, files: files, order: order, tabs: tabs, active: active, view: man ? man.view : {},
        hasDraft: hasDraft, hasManifest: !!man, recovered: recovered, missing: missing, skipped: skipped, badKey: badKey, badHeld: badHeld };
    }

    function projectOf(id, r) {
      var files = {};
      r.order.forEach(function (p) { files[p] = r.files[p]; });
      return { id: id, entry: r.entry, files: files };
    }

    function writeEntry(id, text, orig) {
      if (text === entryOf(orig)) { kv.del(k.draft(id)); return; }
      var d = kv.get(k.draft(id));
      if (partsOf(orig) && kv.get(k.manifest(id)) === null && !(isText(d) && d.length)) {
        kv.set(k.manifest(id), JSON.stringify({ v: 1, entry: Files.ENTRY, files: namesOf(orig), tabs: [Files.ENTRY], active: Files.ENTRY, view: {} }));
      }
      kv.set(k.draft(id), text);
    }
    // a file of the original is not stored while it equals the original
    function writeFile(id, path, text, orig) {
      if (orig && typeof orig === 'object' && has(orig, path) && orig[path] === text) kv.del(k.fdraft(id, path));
      else kv.set(k.fdraft(id, path), text);
    }

    // the manifest of a project: gone while the project is the one entry file, so such a cart keeps today's keys. A cart
    // whose original has several files keeps it (a project of one file is not its original), except while the project is the
    // original with nothing stored and no tab opened but the entry.
    function writeManifest(id, m, orig) {
      if (held[id]) return;
      var parts = partsOf(orig);
      var untouched = parts && m.files.length === Object.keys(parts).length && sameNames(m.files, namesOf(parts)) && m.tabs.length <= 1 &&
        !(isText(kv.get(k.draft(id))) && kv.get(k.draft(id)).length) && kv.keys(k.fdraftPrefix(id)).length === 0;
      if (untouched || (!parts && m.files.length <= 1)) { kv.del(k.manifest(id)); return; }
      kv.set(k.manifest(id), JSON.stringify({ v: 1, entry: m.entry, files: m.files, tabs: m.tabs, active: m.active, view: m.view }));
    }

    function addFile(id, path, text, m, orig) { writeFile(id, path, text, orig); writeManifest(id, m, orig); }
    function removeFile(id, path, m, orig) { writeManifest(id, m, orig); kv.del(k.fdraft(id, path)); }
    // the copy a rename needs under the new name; false (and nothing left behind) when storage did not take it
    function stageFile(id, path, text) {
      var j = journal();
      if (j.set(k.fdraft(id, path), text)) return true;
      j.rollback();
      return false;
    }
    function renameFile(id, from, to, m, orig) { writeManifest(id, m, orig); kv.del(k.fdraft(id, from)); }

    // The stuck text and files that a new stuck pair would replace, set aside first so that an unrestored stuck project is not
    // lost: as a kept project (tagged hung) when there is an entry text, and an unparsable fstuck as bad:fstuck:<id>. False when storage did
    // not take it.
    function setAsideOldStuck(id, orig, oldText, oldRest) {
      var old = stuckFiles(id), files = {}, ok = true;
      if (isText(oldText)) {
        if (old) Object.keys(old.files).forEach(function (p) { files[p] = old.files[p]; });
        files[Files.ENTRY] = oldText;
        ok = keepProject(id, files, orig, true) !== 'failed';
      }
      if (ok && isText(oldRest) && !(old && isText(oldText))) ok = stored(freeBadKey(id, k.badStuck(id)), oldRest);
      return ok;
    }
    // When the guard says the stored project hung the compiler, its text moves to the stuck keys. Stored keys the page cannot
    // show (r.skipped) stay where they are, as read() leaves them. The sources go only after the stuck copy is durable.
    // match(bundleText) -> whether the hung-compile marker describes that text. Returns
    //   { moved:true, text, replaced, extra, badKey, badHeld }, { moved:false, notDurable:true, badKey, badHeld } (the drafts were not moved; an older stuck set may already be kept as a project),
    //   { moved:false, badKey, badHeld } (a manifest was moved aside, or left because storage had no room, while reading), or null.
    // replaced compares the entry text and the files only, not the tabs or the active tab.
    function moveToStuck(id, orig, match) {
      var r = read(id, orig);
      var unmoved = r.badKey || r.badHeld ? { moved: false, badKey: r.badKey, badHeld: r.badHeld } : null;
      if (!r.hasDraft) return unmoved;
      var b = Files.bundleOf(projectOf(id, r));
      if (b.ok === false || sameAsOriginal(projectOf(id, r).files, b.text, orig) || !match(b.text)) return unmoved;
      var rest = {}, count = 0;
      r.order.forEach(function (p) { if (p !== r.entry) { rest[p] = r.files[p]; count++; } });
      var entryText = r.files[r.entry];
      var oldText = kv.get(k.stuck(id)), oldRest = kv.get(k.fstuck(id));
      var restJson = count ? JSON.stringify({ v: 1, files: rest, tabs: r.tabs, active: r.active }) : null;
      var oldFiles = stuckFiles(id);
      var replaced = (isText(oldText) || isText(oldRest)) &&
        !(oldText === entryText && (isText(oldRest) ? !!oldFiles && sameFiles(oldFiles.files, rest) : count === 0));
      var j = journal();
      var ok = (!replaced || setAsideOldStuck(id, orig, oldText, oldRest)) &&
        j.set(k.stuck(id), entryText) && (restJson === null || j.set(k.fstuck(id), restJson));
      if (!ok) { j.rollback(); return { moved: false, notDurable: true, badKey: r.badKey, badHeld: r.badHeld }; }
      if (restJson === null) kv.del(k.fstuck(id));
      kv.del(k.draft(id));
      if (!r.badHeld) kv.del(k.manifest(id));
      Object.keys(rest).forEach(function (p) { kv.del(k.fdraft(id, p)); });
      return { moved: true, text: entryText, replaced: replaced, extra: count, badKey: r.badKey, badHeld: r.badHeld };
    }

    // the files kept beside stuck:<id>: { files:{path:text}, tabs, active } or null
    function stuckFiles(id) {
      var raw = kv.get(k.fstuck(id)), o;
      if (!isText(raw)) return null;
      try { o = JSON.parse(raw); } catch (e) { return null; }
      if (!o || o.v !== 1 || !o.files || typeof o.files !== 'object') return null;
      var files = {};
      Object.keys(o.files).forEach(function (p) { if (Bundle.validName(p) && isText(o.files[p])) files[p] = o.files[p]; });
      return Object.keys(files).length ? { files: files, tabs: Array.isArray(o.tabs) ? o.tabs : [], active: o.active } : null;
    }
    function dropStuck(id) { kv.del(k.stuck(id)); kv.del(k.fstuck(id)); }
    // whether the entry draft and the text of every given file are in storage for good (not only until the page closes)
    function draftsDurable(id, paths) {
      if (kv.get(k.draft(id)) !== null && !isDurable(k.draft(id))) return false;
      return paths.every(function (p) { return p === Files.ENTRY || isDurable(k.fdraft(id, p)); });
    }

    // Projects a Revert cart replaced: JSON { v:1, files:{path:text} } at prev:<id>:cart (the newest) and prev:<id>:cart.N (older
    // ones), apart from the plain text of prev:<id>; hung:true marks one that was set aside from a stuck draft. A kept project
    // is never overwritten by a different one, and the plain original is never kept (the cart has it).
    function keptKey(id, n) { return n > 1 ? k.prevCart(id) + '.' + n : k.prevCart(id); }
    function parseKept(raw) {
      var o;
      if (!isText(raw)) return null;
      try { o = JSON.parse(raw); } catch (e) { return null; }
      if (!o || o.v !== 1 || !o.files || typeof o.files !== 'object' || !isText(o.files[Files.ENTRY])) return null;
      var files = {};
      Object.keys(o.files).forEach(function (p) { if (Bundle.validName(p) && isText(o.files[p])) files[p] = o.files[p]; });
      return { files: files, hung: o.hung === true, other: o.other === true, spare: o.spare === true };
    }
    function keptJson(files, hung) { return JSON.stringify(hung ? { v: 1, files: files, hung: true } : { v: 1, files: files }); }
    function isPlainOriginal(files, orig) {
      if (partsOf(orig)) return sameFiles(files, orig);
      var names = Object.keys(files);
      return names.length === 1 && names[0] === Files.ENTRY && files[Files.ENTRY] === entryOf(orig);
    }
    // the stored project is the original (a one-file original is the bundle text itself)
    function sameAsOriginal(files, bundleText, orig) { return partsOf(orig) ? sameFiles(files, orig) : bundleText === entryOf(orig); }

    // [{ key, raw, files, hung, other }], the newest first, then the older ones
    function keptProjects(id) {
      var base = k.prevCart(id), out = [];
      kv.keys(base).forEach(function (key) {
        var rest = key.slice(base.length), n = rest === '' ? 1 : /^\.[0-9]+$/.test(rest) ? +rest.slice(1) : 0;
        if (n < 1) return;
        var raw = kv.get(key), parsed = parseKept(raw);
        if (parsed) out.push({ n: n, key: key, raw: raw, files: parsed.files, hung: parsed.hung, other: parsed.other, spare: parsed.spare });
      });
      return out.sort(function (x, y) { return (x.n === 1 ? -Infinity : -x.n) - (y.n === 1 ? -Infinity : -y.n); });
    }
    function freeKeptKey(id) {
      var n = 2;
      keptProjects(id).forEach(function (e) { if (e.n >= n) n = e.n + 1; });
      while (kv.get(keptKey(id, n)) !== null) n++;
      return keptKey(id, n);
    }
    function sameKept(a, b) { return JSON.stringify(a) === JSON.stringify(b); }

    // Keeps the project that is about to be replaced: 'plain' (nothing to keep), 'kept', or 'failed' (storage did not take it,
    // so the caller must not replace the project).
    // hung tags the project as one that hung the compiler, also when the same files are already kept untagged.
    function keepProject(id, files, orig, hung) {
      if (isPlainOriginal(files, orig)) return 'plain';
      var same = keptProjects(id).filter(function (e) { return sameKept(e.files, files); })[0];
      if (same) {
        if (!hung || same.hung) return 'kept';
        var tag = journal();
        if (tag.set(same.key, keptJson(files, true))) return 'kept';
        tag.rollback();
        return 'failed';
      }
      var newest = kv.get(keptKey(id, 1)), j = journal();
      if (newest !== null && !j.set(freeKeptKey(id), newest)) { j.rollback(); return 'failed'; }
      if (j.set(keptKey(id, 1), keptJson(files, hung))) return 'kept';
      j.rollback();
      return 'failed';
    }
    // Keeps a project that was typed in one window while another window's text takes its place (two_windows.js; other:true marks it): { key, raw } of the
    // kept copy, { plain: true } when it is the original, or null when storage did not take it. A project that a kept one holds already
    // is not kept twice, and a longer one takes the place of the shorter one it grew from, so that typing on in both windows leaves one copy
    // and not one a second. Its key is a number made of its text: two windows that put something aside in the same moment take two keys for two
    // texts, and one for the same text.
    // spare: a copy nobody was in danger of losing unseen (a text one window replaced knowingly): one for each cart, the next takes its place
    function keepOther(id, files, orig, spare) {
      if (isPlainOriginal(files, orig)) return { plain: true };
      var all = keptProjects(id), there = all.filter(function (e) { return holds(e.files, files) && (spare || !e.spare); })[0];
      if (there) return { key: there.key, raw: there.raw };
      var json = JSON.stringify(spare ? { v: 1, files: files, other: true, spare: true } : { v: 1, files: files, other: true }), n = textNumber(JSON.stringify(Object.keys(files).sort().map(function (p) { return [p, files[p]]; })));
      while (kv.get(keptKey(id, n)) !== null) n++;
      var shorter = all.filter(function (e) { return e.other && !e.hung && (holds(files, e.files) || (spare && e.spare)); }), key = keptKey(id, n), j = journal();
      if (j.set(key, json)) { shorter.forEach(function (e) { kv.del(e.key); }); return { key: key, raw: json }; }
      j.rollback();
      if (!shorter.length) return null;
      if (j.set(shorter[0].key, json)) return { key: shorter[0].key, raw: json };   // no room for both
      j.rollback();
      return null;
    }
    // the kept project at key replaced by the project given (a swap; hung tags it), or removed when that is the plain original; true when
    // the key was written durably. j is the journal that a caller rolls back when a later write of the same step fails.
    function swapKept(id, key, files, orig, j, hung) {
      j = j || journal();
      if (isPlainOriginal(files, orig)) { j.del(key); return true; }
      return j.set(key, keptJson(files, hung));
    }

    return { keys: k, read: read, projectOf: projectOf, writeEntry: writeEntry, writeFile: writeFile, writeManifest: writeManifest,
      addFile: addFile, removeFile: removeFile, stageFile: stageFile, renameFile: renameFile, journal: journal, moveToStuck: moveToStuck, stuckFiles: stuckFiles,
      dropStuck: dropStuck, draftsDurable: draftsDurable, keepProject: keepProject, keepOther: keepOther, keptProjects: keptProjects, swapKept: swapKept };
  }

  EP.CartStore = { create: create, parseManifest: parseManifest, within: within };
  if (typeof module === 'object' && module && module.exports) module.exports = EP.CartStore;
})();
