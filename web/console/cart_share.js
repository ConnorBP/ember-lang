/* EP.CartShare: a cart as text that travels (a link, a project file, a .ember file). Pure: no DOM, no storage, no network.
 * A shared link or imported file is untrusted, so every read here is size-capped before it decodes and checked after.
 *   Link: <base>#share=1.<z|p>.<bytes>.<fnv1a, 8 hex>.<base64url data>   z: raw DEFLATE, p: plain; data is the UTF-8 JSON payload
 *   Payload / project file: { format: 'ember-cart', v: 1, title, entry: 'main.ember', files: { path: text } } (a project file also
 *   names the cart it came from as id, with tabs and active)
 * decodeHash(hash) and readProject(object) return { ok, project | reason }; nothing from a failed read is ever used.
 * A link is read with this file's own inflate, so it opens in browsers that cannot decompress natively (Safari before 16.4);
 * only making a z link needs CompressionStream, and it is handed in as the deflate function of encode. */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};
  var Bundle = typeof module === 'object' && module && module.exports ? require('./cart_bundle.js') : EP.CartBundle;

  var SITE = 'https://ember.segfault.site/';
  var FORMAT = 'ember-cart', ENTRY = 'main.ember', TITLE_MAX = 48, DEFAULT_TITLE = 'Shared cart';
  // the console's limit is on the joined text, which leaves the indentation out where that is what it takes to fit (cart_bundle.js): files may be larger by that much
  var MAX_FILES = 128, MAX_SOURCE_BYTES = Bundle.MAX_BYTES, MAX_JSON_BYTES = MAX_SOURCE_BYTES + 524288, MAX_TAB_ENTRIES = 4 * MAX_FILES;
  var READ_FRAGMENT_MAX = 65536, MAX_LINES = 65536, LINK_MAX = 32000, FITS_ANYWHERE = 2000, MAX_IMPORT_BYTES = 2 * MAX_SOURCE_BYTES;
  var ID_RE = /^[a-z][a-z0-9_]{0,31}$/;
  var HASH_RE = /^#share=1\.([zp])\.(\d{1,7})\.([0-9a-f]{8})\.([A-Za-z0-9_-]+)$/;

  // ---- inflate (RFC 1951): stored, fixed and dynamic blocks, output capped at limit bytes ----
  var LBASE = [3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258];
  var LEXT = [0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0];
  var DBASE = [1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577];
  var DEXT = [0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13];
  var CLORDER = [16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15];

  function huffman(lengths, n) {
    var count = new Array(16).fill(0), symbol = new Array(n), offs = new Array(16), i, left = 1;
    for (i = 0; i < n; i++) count[lengths[i]]++;
    for (i = 1; i < 16; i++) { left = (left << 1) - count[i]; if (left < 0) throw new Error('over-subscribed code'); }
    offs[1] = 0;
    for (i = 1; i < 15; i++) offs[i + 1] = offs[i] + count[i];
    for (i = 0; i < n; i++) if (lengths[i] !== 0) symbol[offs[lengths[i]]++] = i;
    return { count: count, symbol: symbol };
  }
  var fixedTables = null;
  function fixed() {
    if (fixedTables) return fixedTables;
    var l = [], i;
    for (i = 0; i < 144; i++) l.push(8);
    for (; i < 256; i++) l.push(9);
    for (; i < 280; i++) l.push(7);
    for (; i < 288; i++) l.push(8);
    var d = []; for (i = 0; i < 30; i++) d.push(5);
    fixedTables = { lit: huffman(l, 288), dist: huffman(d, 30) };
    return fixedTables;
  }

  // The bytes a raw DEFLATE stream expands to; throws when the stream is malformed, truncated, a distance reaches before the start,
  // or the output would pass limit (a bomb, or a size that was lied about).
  function inflateRaw(src, limit) {
    var out = new Uint8Array(limit), pos = 0, at = 0, buf = 0, cnt = 0;
    function bits(need) {
      while (cnt < need) {
        if (at >= src.length) throw new Error('truncated');
        buf |= src[at++] << cnt; cnt += 8;
      }
      var v = buf & ((1 << need) - 1);
      buf >>>= need; cnt -= need;
      return v;
    }
    function decode(h) {
      var code = 0, first = 0, index = 0, len, c;
      for (len = 1; len <= 15; len++) {
        code |= bits(1);
        c = h.count[len];
        if (code - c < first) return h.symbol[index + (code - first)];
        index += c; first += c; first <<= 1; code <<= 1;
      }
      throw new Error('bad code');
    }
    function codes(lit, dist) {
      for (;;) {
        var sym = decode(lit), len, d, i;
        if (sym < 256) {
          if (pos >= limit) throw new Error('too long');
          out[pos++] = sym;
        } else if (sym === 256) return;
        else {
          sym -= 257;
          if (sym >= 29) throw new Error('bad length');
          len = LBASE[sym] + bits(LEXT[sym]);
          sym = decode(dist);
          if (sym >= 30) throw new Error('bad distance');
          d = DBASE[sym] + bits(DEXT[sym]);
          if (d > pos) throw new Error('distance too far');
          if (pos + len > limit) throw new Error('too long');
          for (i = 0; i < len; i++) { out[pos] = out[pos - d]; pos++; }
        }
      }
    }
    var last, type;
    do {
      last = bits(1); type = bits(2);
      if (type === 0) {
        buf = 0; cnt = 0;
        if (at + 4 > src.length) throw new Error('truncated');
        var n = src[at] | (src[at + 1] << 8), nn = src[at + 2] | (src[at + 3] << 8);
        at += 4;
        if (n !== (~nn & 0xffff)) throw new Error('bad stored block');
        if (at + n > src.length) throw new Error('truncated');
        if (pos + n > limit) throw new Error('too long');
        out.set(src.subarray(at, at + n), pos); pos += n; at += n;
      } else if (type === 1) {
        var f = fixed(); codes(f.lit, f.dist);
      } else if (type === 2) {
        var nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4, lengths = new Array(19).fill(0), i = 0;
        if (nlen > 286 || ndist > 30) throw new Error('bad counts');
        for (; i < ncode; i++) lengths[CLORDER[i]] = bits(3);
        var lencode = huffman(lengths, 19);
        var all = [];
        while (all.length < nlen + ndist) {
          var sym = decode(lencode), rep, val = 0;
          if (sym < 16) { all.push(sym); continue; }
          if (sym === 16) { if (!all.length) throw new Error('bad repeat'); val = all[all.length - 1]; rep = 3 + bits(2); }
          else if (sym === 17) rep = 3 + bits(3);
          else rep = 11 + bits(7);
          if (all.length + rep > nlen + ndist) throw new Error('bad repeat');
          while (rep--) all.push(val);
        }
        if (all[256] === 0) throw new Error('no end code');
        codes(huffman(all.slice(0, nlen), nlen), huffman(all.slice(nlen), ndist));
      } else throw new Error('bad block');
    } while (!last);
    return out.subarray(0, pos);
  }

  // ---- bytes <-> text ----
  var B64 = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_';
  function b64urlEncode(bytes) {
    var out = [], i, n = bytes.length, a, b, c;
    for (i = 0; i + 2 < n; i += 3) {
      a = bytes[i]; b = bytes[i + 1]; c = bytes[i + 2];
      out.push(B64.charAt(a >> 2) + B64.charAt(((a & 3) << 4) | (b >> 4)) + B64.charAt(((b & 15) << 2) | (c >> 6)) + B64.charAt(c & 63));
    }
    if (n - i === 1) { a = bytes[i]; out.push(B64.charAt(a >> 2) + B64.charAt((a & 3) << 4)); }
    else if (n - i === 2) { a = bytes[i]; b = bytes[i + 1]; out.push(B64.charAt(a >> 2) + B64.charAt(((a & 3) << 4) | (b >> 4)) + B64.charAt((b & 15) << 2)); }
    return out.join('');
  }
  // null when text is not base64url without padding
  function b64urlDecode(text) {
    if (text.length % 4 === 1) return null;
    var out = new Uint8Array(Math.floor(text.length * 3 / 4)), o = 0, acc = 0, nb = 0, i, v;
    for (i = 0; i < text.length; i++) {
      v = B64.indexOf(text.charAt(i));
      if (v < 0) return null;
      acc = (acc << 6) | v; nb += 6;
      if (nb >= 8) { nb -= 8; out[o++] = (acc >> nb) & 255; acc &= (1 << nb) - 1; }
    }
    return out.subarray(0, o);
  }
  function fnv1a(bytes) {
    var h = 0x811c9dc5, i;
    for (i = 0; i < bytes.length; i++) { h ^= bytes[i]; h = Math.imul(h, 0x01000193) >>> 0; }
    return h >>> 0;
  }
  function hex8(n) { return ('00000000' + (n >>> 0).toString(16)).slice(-8); }

  // ---- text rules ----
  // controls, bidi overrides and isolates, zero-width characters and the byte order mark are removed; 48 UTF-16 units at most
  var CONTROL_RE = /[\x00-\x1f\x7f-\x9f]/g;
  var BOM = String.fromCharCode(0xfeff);
  var INVISIBLE_RE = new RegExp('[' + [[0x200b, 0x200f], [0x202a, 0x202e], [0x2060, 0x2064], [0x2066, 0x2069], [0xfeff, 0xfeff]].map(function (r) {
    return String.fromCharCode(r[0]) + '-' + String.fromCharCode(r[1]);
  }).join('') + ']', 'g');
  function stripBom(text) { return text.charAt(0) === BOM ? text.slice(1) : text; }
  function cleanTitle(text) {
    var t = typeof text === 'string' ? text.replace(INVISIBLE_RE, '').replace(CONTROL_RE, ' ').replace(/\s+/g, ' ').trim() : '';
    if (t.length > TITLE_MAX) {
      var cut = t.charCodeAt(TITLE_MAX - 1);
      t = t.slice(0, cut >= 0xd800 && cut <= 0xdbff ? TITLE_MAX - 1 : TITLE_MAX).trim();
    }
    return t || DEFAULT_TITLE;
  }
  // the part of a My cart id after my_: at most 29 characters
  function slug(title) {
    var s = String(title).toLowerCase().replace(/[^a-z0-9]+/g, '_').replace(/^_+|_+$/g, '').slice(0, 29).replace(/_+$/, '');
    return s || 'cart';
  }

  // ---- the project schema ----
  function bad(reason) { return { ok: false, reason: reason }; }
  function utf8(text) { return new TextEncoder().encode(text); }
  function lineCount(text) {
    var n = 1, at = -1;
    while ((at = text.indexOf('\n', at + 1)) >= 0) n++;
    return n;
  }
  var TOO_LONG = 'The cart is over ' + MAX_LINES + ' lines.', TOO_BIG = 'The cart is over ' + MAX_SOURCE_BYTES + ' bytes.';
  // files of `total` bytes that are over the limit without their indentation, too
  function overLimit(files, total) {
    if (total <= MAX_SOURCE_BYTES) return false;
    return Object.keys(files).reduce(function (n, name) { return n + Bundle.utf8Len(Bundle.slim(files[name])); }, 0) > MAX_SOURCE_BYTES;
  }

  // One validator for a link payload, a project file and a pasted JSON. The result is a fresh object: nothing of the input is kept.
  var BAD_NAME = 'A file name in the cart is not valid (a name is lowercase letters, digits, _ and - followed by .ember, at most ' + Bundle.MAX_NAME_CHARS + ' characters).';
  function readProject(obj) {
    if (!obj || typeof obj !== 'object' || Array.isArray(obj)) return bad(NOT_A_CART);
    if (obj.format !== FORMAT || obj.v !== 1) return bad('This is not an Ember Pocket cart of a version this page reads.');
    if (obj.entry !== ENTRY) return bad('The cart does not start from main.ember.');
    var raw = obj.files;
    if (!raw || typeof raw !== 'object' || Array.isArray(raw)) return bad('The cart has no files.');
    var names = Object.keys(raw), files = {}, total = 0, lines = 0, i;
    if (names.length < 1 || names.length > MAX_FILES) return bad('A cart holds 1 to ' + MAX_FILES + ' files; this one holds ' + names.length + '.');
    for (i = 0; i < names.length; i++) {
      if (!Bundle.shareableName(names[i])) return bad(BAD_NAME);
      if (typeof raw[names[i]] !== 'string') return bad('A file of the cart is not text.');
      total += utf8(raw[names[i]]).length;
      if (total > MAX_JSON_BYTES) return bad(TOO_BIG);
      lines += lineCount(raw[names[i]]);
      if (lines > MAX_LINES) return bad(TOO_LONG);
      files[names[i]] = raw[names[i]];
    }
    if (!Object.prototype.hasOwnProperty.call(files, ENTRY)) return bad('The cart has no main.ember.');
    if (overLimit(files, total)) return bad(TOO_BIG);
    var tabs = [], seenTab = Object.create(null);
    if (Array.isArray(obj.tabs)) {
      for (i = 0; i < obj.tabs.length && i < MAX_TAB_ENTRIES && tabs.length < MAX_FILES; i++) {
        var tab = obj.tabs[i];
        if (typeof tab === 'string' && Object.prototype.hasOwnProperty.call(files, tab) && !seenTab[tab]) { seenTab[tab] = true; tabs.push(tab); }
      }
    }
    return { ok: true, project: {
      title: cleanTitle(obj.title), id: typeof obj.id === 'string' && ID_RE.test(obj.id) ? obj.id : '', entry: ENTRY, files: files,
      tabs: tabs, active: typeof obj.active === 'string' && tabs.indexOf(obj.active) >= 0 ? obj.active : ENTRY, bytes: total } };
  }

  function payloadOf(project) {
    return { format: FORMAT, v: 1, title: cleanTitle(project.title), entry: ENTRY, files: project.files };
  }
  // '' when every file name could travel in a link or a project file, else which file to rename (names of stored carts may be older than the cap); the caller adds what to do
  function nameProblem(project) {
    var names = Object.keys(project.files), i, shown;
    for (i = 0; i < names.length; i++) {
      if (Bundle.shareableName(names[i])) continue;
      shown = names[i].length > 40 ? names[i].slice(0, 40) + '...' : names[i];
      return shown + ' is not a file name a cart can carry (lowercase letters, digits, _ and - followed by .ember, at most ' + Bundle.MAX_NAME_CHARS + ' characters)';
    }
    return '';
  }
  // the project file: the payload plus where it came from and which tabs were open
  function projectFileText(project, extra) {
    var o = payloadOf(project);
    if (extra && extra.id) o.id = extra.id;
    if (extra && extra.tabs) o.tabs = extra.tabs;
    if (extra && extra.active) o.active = extra.active;
    return JSON.stringify(o, null, 1) + '\n';
  }

  // ---- the link ----
  // deflate(bytes) -> Promise<Uint8Array> (a raw DEFLATE), or null where the browser cannot: the link is then plain.
  // Resolves { fragment, codec, bytes, check } with fragment '#share=...'.
  function encode(project, deflate) {
    var json = utf8(JSON.stringify(payloadOf(project))), check = hex8(fnv1a(json));
    if (json.length > MAX_JSON_BYTES) return Promise.resolve({ fragment: '', codec: 'big', bytes: json.length, check: check, tooBig: true });
    var make = function (codec, data) {
      return { fragment: '#share=1.' + codec + '.' + json.length + '.' + check + '.' + b64urlEncode(data), codec: codec, bytes: json.length, check: check };
    };
    if (!deflate) return Promise.resolve(make('p', json));
    return deflate(json).then(function (z) { return z.length < json.length ? make('z', z) : make('p', json); }, function () { return make('p', json); });
  }

  // one pass over JSON text before it is parsed: a cart is shallow and has few separators, hostile nesting or swarms of tiny items are not worth parsing
  var MAX_JSON_DEPTH = 8, MAX_JSON_TOKENS = 4 * MAX_FILES + 2 * MAX_TAB_ENTRIES + 64;
  function jsonShapeOk(text) {
    var depth = 0, tokens = 0, inString = false, i, c;
    for (i = 0; i < text.length; i++) {
      c = text.charCodeAt(i);
      if (inString) { if (c === 92) i++; else if (c === 34) inString = false; continue; }
      if (c === 34) inString = true;
      else if (c === 123 || c === 91) { if (++depth > MAX_JSON_DEPTH) return false; tokens++; }
      else if (c === 125 || c === 93) depth--;
      else if (c === 44 || c === 58) tokens++;
      if (tokens > MAX_JSON_TOKENS) return false;
    }
    return true;
  }
  var NOT_A_CART = 'This is not an Ember Pocket cart.';

  // hash is location.hash. { ok:false, none:true } when it is no share link at all.
  function decodeHash(hash) {
    if (typeof hash !== 'string' || hash.indexOf('#share=') !== 0) return { ok: false, none: true, reason: '' };
    var cut = 'This link was cut short or changed on the way, so its cart does not check out. Ask for the link again, or for the .ember file.';
    if (hash.length > READ_FRAGMENT_MAX) return { ok: false, reason: 'This link is too long for this page to open. Ask for the .ember file instead.' };
    var m = HASH_RE.exec(hash);
    if (!m) return { ok: false, reason: 'This is not a link this page can read: ' + cut };
    var want = +m[2], data = b64urlDecode(m[4]), json;
    if (want > MAX_JSON_BYTES) return { ok: false, reason: 'This link says its cart is larger than a cart can be.' };
    if (!data) return { ok: false, reason: cut };
    if (m[1] === 'z') {
      try { json = inflateRaw(data, want); } catch (e) { return { ok: false, reason: cut }; }
    } else json = data;
    if (json.length !== want || hex8(fnv1a(json)) !== m[3]) return { ok: false, reason: cut };
    var obj;
    try {
      var jsonText = new TextDecoder('utf-8', { fatal: true }).decode(json);
      if (!jsonShapeOk(jsonText)) return { ok: false, reason: NOT_A_CART };
      obj = JSON.parse(jsonText);
    } catch (e) { return { ok: false, reason: cut }; }
    var r = readProject(obj);
    if (!r.ok) return r;
    r.project.id = '';                                // a link names no cart of this browser, whatever its text claims
    r.codec = m[1]; r.check = m[3]; r.bytes = want;
    return r;
  }

  function tier(chars) { return chars <= FITS_ANYWHERE ? 'fits' : chars <= LINK_MAX ? 'long' : 'big'; }
  function shareBase(loc, framed) {
    return !framed && loc && /^https?:$/.test(loc.protocol) ? loc.origin + loc.pathname : SITE;
  }
  function shippedLink(base, id) { return base + '?cart=' + encodeURIComponent(id); }

  function escapeAttr(s) {
    return String(s).replace(/&/g, '&amp;').replace(/"/g, '&quot;').replace(/</g, '&lt;').replace(/>/g, '&gt;');
  }
  // the address an iframe loads. fragment is '' for a stock cart, which names itself with cart=.
  // opts: { view: 'game'|'code', sound, shell, openLink, cart }; sound on is the page's default, so only sound off is written
  function embedUrl(base, fragment, opts) {
    var q = 'embed=1&view=' + (opts.view === 'code' ? 'code' : 'game');
    if (opts.sound === false) q += '&muted=1';
    if (opts.shell) q += '&shell=1';
    if (opts.openLink === false) q += '&link=0';
    if (!fragment && opts.cart) q += '&cart=' + encodeURIComponent(opts.cart);
    return base + '?' + q + (fragment || '');
  }
  // the iframe a visitor pastes into their own page; opts: { view, shell, title }
  function embedSnippet(url, opts) {
    var code = opts.view === 'code', size = opts.shell ? '1280" height="720' : code ? '1000" height="600' : '480" height="432';
    return '<iframe src="' + escapeAttr(url) + '" width="' + size + '" title="' +
      escapeAttr(cleanTitle(opts.title) + ' (Ember Pocket)') + '" allow="clipboard-write; fullscreen" loading="lazy"></iframe>';
  }

  // the id a stock link (shippedLink) names, or '' for any other address
  function shippedIdOf(address, base) {
    var q = address.indexOf('?');
    if (q < 0 || (address.slice(0, q) !== base && address.slice(0, q) !== SITE)) return '';
    var parts = address.slice(q + 1).split('#')[0].split('&'), id;
    for (var i = 0; i < parts.length; i++) {
      if (parts[i].slice(0, 5) !== 'cart=') continue;
      try { id = decodeURIComponent(parts[i].slice(5)); } catch (e) { return ''; }
      return ID_RE.test(id) ? id : '';
    }
    return '';
  }

  function countLinesUpTo(text, limit) {
    var n = 1, at = -1;
    while (n <= limit && (at = text.indexOf('\n', at + 1)) >= 0) n++;
    return n;
  }

  // what may stand before '#share=' in pasted text: an address (the query's groups cannot overlap, so matching stays linear) or nothing
  var LINK_HEAD_RE = /^(?:https?:\/\/[^\s#?]*)?(?:\?[^\s#]*)?$/i;

  // ---- text that was imported: a project file, a share link, or ember source ----
  // { kind: 'project'|'source'|'link', project } or { kind:'none', reason }. The size is checked before anything is parsed.
  function readImport(text, base) {
    if (typeof text !== 'string') return { kind: 'none', reason: 'Nothing to read.' };
    if (text.length > MAX_IMPORT_BYTES) return { kind: 'none', reason: 'This is larger than a cart can be (' + MAX_IMPORT_BYTES + ' characters at most).' };
    var t = stripBom(text).trim(), r;
    if (!t) return { kind: 'none', reason: 'There is nothing to import: the text is empty.' };
    if (t.charAt(0) === '{') {
      if (!jsonShapeOk(t)) return { kind: 'none', reason: NOT_A_CART };
      var obj = null;
      try { obj = JSON.parse(t); } catch (e) { obj = null; }
      if (obj && typeof obj === 'object' && obj.format === FORMAT) {
        r = readProject(obj);
        return r.ok ? { kind: 'project', project: r.project } : { kind: 'none', reason: r.reason };
      }
    }
    var at = t.indexOf('#share=');
    if (at >= 0 && !/\s/.test(t) && LINK_HEAD_RE.test(t.slice(0, at))) {
      r = decodeHash(t.slice(at));
      return r.ok ? { kind: 'link', project: r.project } : { kind: 'none', reason: r.reason };
    }
    if (/^https?:\/\/\S+$/i.test(t)) return { kind: 'none', shipped: shippedIdOf(t, base || SITE), reason: 'That is a web address, not an Ember Pocket link: a share link ends in #share= and a long run of letters.' };
    if (countLinesUpTo(text, MAX_LINES + MAX_FILES) > MAX_LINES + MAX_FILES) return { kind: 'none', reason: TOO_LONG };
    var s = Bundle.split(stripBom(text), ENTRY), names = Object.keys(s.files), total = 0, i;
    var lines = 0;
    for (i = 0; i < names.length; i++) { total += utf8(s.files[names[i]]).length; lines += lineCount(s.files[names[i]]); }
    if (names.length > MAX_FILES || overLimit(s.files, total)) return { kind: 'none', reason: 'This is larger than a cart can be.' };
    for (i = 0; i < names.length; i++) if (!Bundle.shareableName(names[i])) return { kind: 'none', reason: BAD_NAME };
    if (lines > MAX_LINES) return { kind: 'none', reason: TOO_LONG };
    return { kind: 'source', unlikely: !/\b(fn|struct|global|static_assert)\b/.test(text), project: { title: '', id: '', entry: ENTRY, files: s.files, tabs: [], active: ENTRY, bytes: total } };
  }

  EP.CartShare = {
    SITE: SITE, FORMAT: FORMAT, MAX_FILES: MAX_FILES, MAX_SOURCE_BYTES: MAX_SOURCE_BYTES, MAX_JSON_BYTES: MAX_JSON_BYTES,
    READ_FRAGMENT_MAX: READ_FRAGMENT_MAX, MAX_LINES: MAX_LINES, LINK_MAX: LINK_MAX, FITS_ANYWHERE: FITS_ANYWHERE, MAX_IMPORT_BYTES: MAX_IMPORT_BYTES, ID_RE: ID_RE,
    inflateRaw: inflateRaw, b64urlEncode: b64urlEncode, b64urlDecode: b64urlDecode, fnv1a: fnv1a,
    cleanTitle: cleanTitle, slug: slug, readProject: readProject, payloadOf: payloadOf, projectFileText: projectFileText, nameProblem: nameProblem,
    encode: encode, decodeHash: decodeHash, tier: tier, shareBase: shareBase, shippedLink: shippedLink,
    embedUrl: embedUrl, embedSnippet: embedSnippet, escapeAttr: escapeAttr, readImport: readImport
  };
  if (typeof module === 'object' && module && module.exports) module.exports = EP.CartShare;
})();
