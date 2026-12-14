/* EP.CartFiles: a cart is a project { id, entry, files }; every load keeps its own line map.
 * A one-file project is sent verbatim (the core judges its imports until the bundler takes over); its map is the identity.
 * load(project, send) builds the text (bundled only past one file), calls send(text) -> { rc, diag } | null, and returns { rc, diag, map, text }.
 * A bundle with an import error is not sent: the result is rc -1 with the bundler's rows (already in file coordinates, kind 'import').
 * The bundler's warnings (an import cycle) join the rows of a result that was sent.
 * rc 0 and 1 set lastGood = { text, map }; rc 0, 1 and -2 install a build, so they also set the live map. */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};
  var Bundle = typeof module === 'object' && module && module.exports ? require('./cart_bundle.js') : EP.CartBundle;

  var ENTRY = 'main.ember';

  function project(id, entryText) {
    var files = {};
    files[ENTRY] = entryText;
    return { id: id, entry: ENTRY, files: files };
  }

  // a line past the last mapped one continues the last segment, so an error at end of file stays in the file that ends the bundle
  function whereIn(map, bundleLine, entry) {
    if (!(bundleLine >= 1) || !map || !map.length) return { path: entry, line: bundleLine > 0 ? bundleLine : 0 };
    var at = Bundle.lookup(map, bundleLine);
    if (at) return at;
    var last = map[map.length - 1];
    return { path: last.path, line: last.fileLine + (bundleLine - last.bundleLine) };
  }

  function mapRows(rows, map, entry) {
    return rows.map(function (r) {
      var at = whereIn(map, r.line, entry);
      return { kind: r.kind, line: at.line, col: r.col, msg: r.msg, path: at.path };
    });
  }

  function bundleOf(proj) {
    var names = Object.keys(proj.files);
    if (names.length === 1) {
      var text = proj.files[proj.entry], n = Bundle.splitLines(text).length;
      return { text: text, map: n ? [{ bundleLine: 1, path: proj.entry, fileLine: 1, count: n }] : [] };
    }
    var b = Bundle.bundle(proj);
    return { text: b.text, map: b.map, rows: b.rows, ok: b.ok, included: b.included };
  }

  function seam() {
    var live = null, good = null;
    function loadBuilt(built, entry, send) {
      if (built.ok === false) return { rc: -1, diag: built.rows.slice(), map: built.map, text: built.text };
      var sent = send(built.text);
      if (!sent) return null;
      var res = { rc: sent.rc, diag: mapRows(sent.diag, built.map, entry), map: built.map, text: built.text };
      if (built.rows && built.rows.length) res.diag = res.diag.concat(built.rows);
      if (res.rc === 0 || res.rc === 1) good = { text: built.text, map: built.map };
      if (res.rc === 0 || res.rc === 1 || res.rc === -2) live = built.map;
      return res;
    }
    return {
      load: function (proj, send) {
        return loadBuilt(bundleOf(proj), proj.entry, send);
      },
      loadBuilt: loadBuilt,
      whereLive: function (bundleLine) { return whereIn(live, bundleLine, ENTRY); },
      get lastGood() { return good; },
      get live() { return live; }
    };
  }

  EP.CartFiles = { ENTRY: ENTRY, project: project, bundleOf: bundleOf, mapRows: mapRows, whereIn: whereIn, seam: seam };
  if (typeof module === 'object' && module && module.exports) module.exports = EP.CartFiles;
})();
