/* EP.AuthPublishUi: the Market in the page (the list of games, scoreboards, My games) and the account (signing in and out). Publishing itself is ui_publish.js,
 * which asks here who is signed in and how a game looks in the Market. Pure 7-bit ASCII, DOM-only textContent rendering. */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};

  var MAX_SOURCE_BYTES = 1048576;
  var MAX_ICON_BYTES = 262144;

  // EP.CartMarket owns the pure deep link and remix helpers; resolved lazily because the page loads it before this file
  var CartMarketMod = null;
  if (typeof module === 'object' && module && module.exports && typeof require === 'function') {
    try { CartMarketMod = require('./cart_market.js'); } catch (e) { CartMarketMod = null; }
  }
  function CM() { return CartMarketMod || EP.CartMarket || null; }

  function h(tag, cls, text) {
    var el = document.createElement(tag);
    if (cls) el.className = cls;
    if (text !== undefined) el.textContent = text;
    return el;
  }

  function btn(label, cls, fn) {
    var b = h('button', 'tb-btn ' + (cls || ''), label);
    b.type = 'button';
    if (fn) b.addEventListener('click', fn);
    return b;
  }

  function isValidSlug(s) {
    return typeof s === 'string' && /^[a-z][a-z0-9_-]{0,31}$/.test(s);
  }

  function isValidSemver(v) {
    if (typeof v !== 'string') return false;
    var m = /^(\d{1,3})\.(\d{1,3})\.(\d{1,3})$/.exec(v);
    return !!m && Number(m[1]) <= 99 && Number(m[2]) <= 99 && Number(m[3]) <= 99;
  }

  function parseVersionCode(v) {
    if (!isValidSemver(v)) return 0;
    var p = v.split('.').map(Number);
    return p[0] * 10000 + p[1] * 100 + p[2];
  }

  function encodeBmp24x24(rgba) {
    if (!rgba || rgba.length < 24 * 24 * 4) return null;
    var rowBytes = 24 * 3; // 72, already 4-byte aligned
    var imgBytes = rowBytes * 24; // 1728
    var fileSize = 54 + imgBytes; // 1782
    var buf = new Uint8Array(fileSize);
    function wr16(o, v) { buf[o] = v & 0xff; buf[o + 1] = (v >> 8) & 0xff; }
    function wr32(o, v) {
      buf[o] = v & 0xff; buf[o + 1] = (v >> 8) & 0xff;
      buf[o + 2] = (v >> 16) & 0xff; buf[o + 3] = (v >>> 24) & 0xff;
    }
    buf[0] = 0x42; buf[1] = 0x4d;
    wr32(2, fileSize);
    wr32(10, 54);
    wr32(14, 40);
    wr32(18, 24);
    wr32(22, 24);
    wr16(26, 1);
    wr16(28, 24);
    wr32(30, 0);
    wr32(34, imgBytes);
    for (var y = 0; y < 24; y++) {
      var dstRow = 54 + (23 - y) * rowBytes;
      for (var x = 0; x < 24; x++) {
        var sp = (y * 24 + x) * 4;
        var dp = dstRow + x * 3;
        buf[dp] = rgba[sp + 2];     // B
        buf[dp + 1] = rgba[sp + 1]; // G
        buf[dp + 2] = rgba[sp];     // R
      }
    }
    return buf;
  }

  function parseCartHeaders(src) {
    var out = {};
    if (typeof src !== 'string') return out;
    var lines = src.split(/\r?\n/, 32);
    for (var i = 0; i < lines.length; i++) {
      var m = /^\s*\/\/\s*@cart\.([a-z_]+)\s*:\s*(.+?)\s*$/.exec(lines[i]);
      if (!m) continue;
      var k = m[1], v = m[2].trim();
      if (k === 'version_code' || k === 'min_runtime_version') {
        if (/^\d+$/.test(v)) out[k] = parseInt(v, 10);
      } else if (k === 'shell') {
        var sh = v.toLowerCase();
        if (sh === 'pocket' || sh === 'plus') out.shell = sh;
      } else if (['title', 'author', 'tag', 'summary', 'changelog', 'version', 'slug'].indexOf(k) >= 0) {
        out[k] = v;
      }
    }
    return out;
  }

  function safeReturnTo(loc) {
    if (!loc || typeof loc.pathname !== 'string') return '/';
    var p = loc.pathname + (loc.search || '');
    if (p.charAt(0) !== '/' || p.charAt(1) === '/' || p.indexOf('..') >= 0 || p.indexOf('\\') >= 0 || p.length > 256) {
      return '/';
    }
    return p;
  }

  function rdU16(u8, o) { return u8[o] | (u8[o + 1] << 8); }
  function rdU32(u8, o) { return (u8[o] | (u8[o + 1] << 8) | (u8[o + 2] << 16) | (u8[o + 3] << 24)) >>> 0; }
  function rdI32(u8, o) { return (u8[o] | (u8[o + 1] << 8) | (u8[o + 2] << 16) | (u8[o + 3] << 24)) | 0; }

  function validateBmp24x24(u8) {
    if (!u8 || u8.length < 54 || u8.length > MAX_ICON_BYTES) return { ok: false, error: 'BMP must be 54..262144 bytes' };
    if (u8[0] !== 0x42 || u8[1] !== 0x4d) return { ok: false, error: 'Not a BMP file (missing BM header)' };
    var bfOff = rdU32(u8, 10);
    var biSize = rdU32(u8, 14);
    if (biSize < 40 || 14 + biSize > u8.length || bfOff < 14 + biSize || bfOff >= u8.length) {
      return { ok: false, error: 'Invalid BMP DIB header' };
    }
    var w = rdI32(u8, 18);
    var hRaw = rdI32(u8, 22);
    if (hRaw === -2147483648) return { ok: false, error: 'Invalid BMP height' };
    var hAbs = Math.abs(hRaw);
    if (w !== 24 || hAbs !== 24) return { ok: false, error: 'Icon BMP must be exactly 24x24 (got ' + w + 'x' + hAbs + ')' };
    var planes = rdU16(u8, 26);
    var bpp = rdU16(u8, 28);
    var comp = rdU32(u8, 30);
    if (planes !== 1 || (bpp !== 8 && bpp !== 24 && bpp !== 32) || comp !== 0) {
      return { ok: false, error: 'BMP must be uncompressed 8/24/32-bit BI_RGB' };
    }
    var rowBytes = Math.floor((w * bpp + 31) / 32) * 4;
    if (bfOff + rowBytes * hAbs > u8.length) return { ok: false, error: 'Truncated BMP pixel data' };
    return { ok: true, width: w, height: hAbs, topDown: hRaw < 0, bpp: bpp, bfOff: bfOff, biSize: biSize, rowBytes: rowBytes };
  }

  // The launcher draws an icon in the console colours: each pixel becomes the nearest console colour (the weights and the
  // tie rule of map_rgb_to_palette in console/core/console_catalog.cpp; console/tests/icon_quant_vectors.json pins both), and
  // magenta (255, 0, 255) is transparent. A game that sets its own palette() has no green or purple here, so an icon taken from
  // its screen turns grey and amber: the publish page shows the launcher's version before you publish (plan_CART_PALETTES 2.3).
  var CONSOLE_RGB = [
    [0x0b, 0x0e, 0x14], [0x15, 0x1b, 0x27], [0x21, 0x2a, 0x3a], [0x32, 0x3e, 0x53], [0x4b, 0x5a, 0x70], [0x71, 0x81, 0x9a],
    [0xa5, 0xb2, 0xc4], [0xdd, 0xe5, 0xee], [0x3e, 0x13, 0x16], [0x8e, 0x1d, 0x19], [0xd4, 0x40, 0x1c], [0xf4, 0x7b, 0x1b],
    [0xff, 0xb5, 0x3d], [0xff, 0xe3, 0x8b], [0xff, 0xf8, 0xe7], [0x4b, 0x9b, 0xc9],
  ];
  // the console colour the launcher draws for this colour: { idx 0..15 or 255 (transparent), dist 0 when it is exact }
  function nearestConsoleColour(r, g, b) {
    if (r === 255 && g === 0 && b === 255) return { idx: 255, dist: 0 };
    var best = 0, bestD = 0x7fffffff;
    for (var i = 0; i < 16; i++) {
      var dr = r - CONSOLE_RGB[i][0], dg = g - CONSOLE_RGB[i][1], db = b - CONSOLE_RGB[i][2];
      var d = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
      if (d < bestD) { bestD = d; best = i; if (d === 0) break; }
    }
    return { idx: best, dist: bestD };
  }
  // rgba (24 x 24 x 4 bytes) -> the launcher's version of it, in place; returns how many pixels were not console colours
  function launcherIconInPlace(d) {
    var off = 0;
    for (var p = 0; p + 3 < d.length; p += 4) {
      var q = nearestConsoleColour(d[p], d[p + 1], d[p + 2]);
      if (q.idx === 255) { d[p + 3] = 0; continue; }
      if (q.dist !== 0) off++;
      d[p] = CONSOLE_RGB[q.idx][0]; d[p + 1] = CONSOLE_RGB[q.idx][1]; d[p + 2] = CONSOLE_RGB[q.idx][2];
    }
    return off;
  }

  // the 24 x 24 picture of a game as RGBA bytes, or null when the file is none
  function bmpPixels(u8) {
    var info = validateBmp24x24(u8);
    if (!info.ok) return null;
    var d = new Uint8ClampedArray(24 * 24 * 4), palOff = 14 + info.biSize;
    for (var y = 0; y < 24; y++) {
      var row = info.bfOff + (info.topDown ? y : 23 - y) * info.rowBytes;
      for (var x = 0; x < 24; x++) {
        var at = info.bpp === 8 ? palOff + u8[row + x] * 4 : row + x * (info.bpp / 8), p = (y * 24 + x) * 4;
        d[p] = u8[at + 2]; d[p + 1] = u8[at + 1]; d[p + 2] = u8[at]; d[p + 3] = d[p] === 255 && d[p + 1] === 0 && d[p + 2] === 255 ? 0 : 255;   // (magenta is see-through)
      }
    }
    return d;
  }

  function bytesToHex(u8) {
    var out = '';
    for (var i = 0; i < u8.length; i++) {
      var s = u8[i].toString(16);
      out += s.length < 2 ? '0' + s : s;
    }
    return out;
  }

  function bytesToBase64(u8) {
    if (typeof Buffer !== 'undefined' && typeof Buffer.from === 'function') {
      return Buffer.from(u8).toString('base64');
    }
    var bin = '';
    for (var i = 0; i < u8.length; i++) bin += String.fromCharCode(u8[i]);
    return btoa(bin);
  }

  function base64ToBytes(text) {
    var bin = atob(text), u8 = new Uint8Array(bin.length);
    for (var i = 0; i < bin.length; i++) u8[i] = bin.charCodeAt(i);
    return u8;
  }

  // Pure-JS SHA-256 fallback when crypto.subtle is unavailable (e.g. non-localhost HTTP)
  var K256 = [
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
  ];
  function sha256Fallback(u8) {
    var len = u8.length, bitLen = len * 8;
    var padLen = ((len + 9 + 63) >> 6) << 6;
    var buf = new Uint8Array(padLen);
    buf.set(u8);
    buf[len] = 0x80;
    var hi = Math.floor(bitLen / 0x100000000), lo = bitLen >>> 0;
    buf[padLen - 8] = (hi >>> 24) & 255; buf[padLen - 7] = (hi >>> 16) & 255;
    buf[padLen - 6] = (hi >>> 8) & 255;  buf[padLen - 5] = hi & 255;
    buf[padLen - 4] = (lo >>> 24) & 255; buf[padLen - 3] = (lo >>> 16) & 255;
    buf[padLen - 2] = (lo >>> 8) & 255;  buf[padLen - 1] = lo & 255;
    var H = [0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19];
    var W = new Int32Array(64);
    for (var off = 0; off < padLen; off += 64) {
      for (var i = 0; i < 16; i++) {
        W[i] = (buf[off + i * 4] << 24) | (buf[off + i * 4 + 1] << 16) | (buf[off + i * 4 + 2] << 8) | buf[off + i * 4 + 3];
      }
      for (var j = 16; j < 64; j++) {
        var s0 = ((W[j - 15] >>> 7) | (W[j - 15] << 25)) ^ ((W[j - 15] >>> 18) | (W[j - 15] << 14)) ^ (W[j - 15] >>> 3);
        var s1 = ((W[j - 2] >>> 17) | (W[j - 2] << 15)) ^ ((W[j - 2] >>> 19) | (W[j - 2] << 13)) ^ (W[j - 2] >>> 10);
        W[j] = (W[j - 16] + s0 + W[j - 7] + s1) | 0;
      }
      var a = H[0], b = H[1], c = H[2], d = H[3], e = H[4], f = H[5], g = H[6], hh = H[7];
      for (var t = 0; t < 64; t++) {
        var S1 = ((e >>> 6) | (e << 26)) ^ ((e >>> 11) | (e << 21)) ^ ((e >>> 25) | (e << 7));
        var ch = (e & f) ^ ((~e) & g);
        var t1 = (hh + S1 + ch + K256[t] + W[t]) | 0;
        var S0 = ((a >>> 2) | (a << 30)) ^ ((a >>> 13) | (a << 19)) ^ ((a >>> 22) | (a << 10));
        var maj = (a & b) ^ (a & c) ^ (b & c);
        var t2 = (S0 + maj) | 0;
        hh = g; g = f; f = e; e = (d + t1) | 0; d = c; c = b; b = a; a = (t1 + t2) | 0;
      }
      H[0] = (H[0] + a) | 0; H[1] = (H[1] + b) | 0; H[2] = (H[2] + c) | 0; H[3] = (H[3] + d) | 0;
      H[4] = (H[4] + e) | 0; H[5] = (H[5] + f) | 0; H[6] = (H[6] + g) | 0; H[7] = (H[7] + hh) | 0;
    }
    var out = new Uint8Array(32);
    for (var k = 0; k < 8; k++) {
      out[k * 4] = (H[k] >>> 24) & 255; out[k * 4 + 1] = (H[k] >>> 16) & 255;
      out[k * 4 + 2] = (H[k] >>> 8) & 255; out[k * 4 + 3] = H[k] & 255;
    }
    return bytesToHex(out);
  }

  async function sha256Hex(u8) {
    if (typeof crypto !== 'undefined' && crypto.subtle && typeof crypto.subtle.digest === 'function') {
      try {
        var dig = await crypto.subtle.digest('SHA-256', u8);
        return bytesToHex(new Uint8Array(dig));
      } catch (e) { /* fallback */ }
    }
    return sha256Fallback(u8);
  }

  // author: when non-empty, only carts whose author equals it (case-insensitive, trimmed) are kept
  function filterMarketCatalog(carts, query, filter, author) {
    var list = Array.isArray(carts) ? carts : [];
    var q = String(query || '').trim().toLowerCase();
    var f = String(filter || 'ALL').toUpperCase();
    var a = String(author || '').trim().toLowerCase();
    return list.filter(function (c) {
      if (!c || c.kind === 'bootloader') return false;
      if (a && String(c.author || '').trim().toLowerCase() !== a) return false;
      if (f === 'OFFICIAL' && !c.official) return false;
      if (f === 'COMMUNITY' && c.official) return false;
      if (f === 'STARRED' && !c.starred_by_me) return false;
      if (f !== 'ALL' && f !== 'OFFICIAL' && f !== 'COMMUNITY' && f !== 'STARRED' && String(c.tag || '').toUpperCase() !== f) return false;
      if (q) {
        var hay = (String(c.slug || '') + ' ' + String(c.title || '') + ' ' + String(c.author || '') + ' ' + String(c.summary || '') + ' ' + String(c.tag || '')).toLowerCase();
        if (hay.indexOf(q) < 0) return false;
      }
      return true;
    });
  }

  // distinct author names of the browsable carts (bootloaders excluded), compared without case, sorted A-Z
  function listMarketAuthors(carts) {
    var seen = {};
    var out = [];
    (Array.isArray(carts) ? carts : []).forEach(function (c) {
      if (!c || c.kind === 'bootloader') return;
      var name = String(c.author || '').trim();
      if (!name) return;
      var key = name.toLowerCase();
      if (seen[key]) return;
      seen[key] = true;
      out.push(name);
    });
    return out.sort(function (x, y) {
      var a = x.toLowerCase();
      var b = y.toLowerCase();
      return a < b ? -1 : (a > b ? 1 : 0);
    });
  }

  function num0(v) { return (typeof v === 'number' && isFinite(v)) ? v : 0; }

  // mode: 'default' (catalog order), 'stars' (most starred first), 'installs', 'title'. Returns a new array; ties keep catalog order.
  function sortMarketCatalog(carts, mode) {
    var list = (Array.isArray(carts) ? carts : []).map(function (c, i) { return { c: c, i: i }; });
    var m = String(mode || 'default');
    var cmp = null;
    if (m === 'stars') cmp = function (x, y) { return num0(y.c.star_count) - num0(x.c.star_count) || num0(y.c.installs) - num0(x.c.installs); };
    else if (m === 'installs') cmp = function (x, y) { return num0(y.c.installs) - num0(x.c.installs) || num0(y.c.star_count) - num0(x.c.star_count); };
    else if (m === 'title') {
      cmp = function (x, y) {
        var a = String(x.c.title || x.c.slug || '').toLowerCase();
        var b = String(y.c.title || y.c.slug || '').toLowerCase();
        return a < b ? -1 : (a > b ? 1 : 0);
      };
    }
    if (cmp) list.sort(function (x, y) { return cmp(x, y) || (x.i - y.i); });
    return list.map(function (e) { return e.c; });
  }

  function hasUnconditionalTickLbSubmit(src) {
    if (typeof src !== 'string' || src.indexOf('lb_submit') < 0) return false;
    var stripped = src
      .replace(/\/\*[\s\S]*?\*\//g, ' ')
      .replace(/\/\/[^\n]*/g, ' ');
    var m = /@on_tick[\s\S]*?fn\s+[a-zA-Z0-9_]+\s*\([^)]*\)\s*(?:->\s*[a-zA-Z0-9_]+\s*)?\{([\s\S]{0,4000})/.exec(stripped);
    return !!(m && /\blb_submit\s*\(/.test(m[1]) && !/\bif\s*\(/.test(m[1]));
  }

  // Keep in sync with tools/market/crypto.cjs and functions/api/v1/[[route]].js.
  var RESERVED_AUTHOR_NAMES = {
    emberteam: true,
    ember: true,
    emberpocket: true,
    emberlang: true,
    emberofficial: true,
    official: true,
    embermarket: true,
  };
  function isReservedAuthorName(name) {
    return !!RESERVED_AUTHOR_NAMES[String(name || '').toLowerCase().replace(/[^a-z0-9]/g, '')];
  }

  // How a game looks in the Market: its picture, title, author, one sentence. Used for the list, for My games and for the preview while publishing.
  function card(c, picture, o) {
    o = o || {};
    var P = EP.Publish, el = h('article', 'gm-card'), t = h('div', 'gm-t');
    if (picture) el.appendChild(picture);
    t.appendChild(h('strong', 'gm-title', c.title || c.slug));
    var by = h('p', 'gm-by');
    by.appendChild(document.createTextNode('by '));
    by.appendChild(o.author || h('span', '', c.author || 'somebody'));
    t.appendChild(by);
    if (c.summary) t.appendChild(h('p', 'gm-sum', c.summary));
    var tags = h('p', 'gm-tags');
    if (c.official) tags.appendChild(h('span', 'gm-tag is-official', 'Ember Pocket team'));
    if (c.tag && String(c.tag).toUpperCase() !== 'GAME') tags.appendChild(h('span', 'gm-tag', P.kindWord(c.tag)));
    if (c.shell === 'plus') tags.appendChild(h('span', 'gm-tag', 'Two sticks'));
    (o.facts || ['Version ' + P.sayVersion(c.version)]).forEach(function (f) { tags.appendChild(h('span', 'gm-fact', f)); });
    t.appendChild(tags);
    el.appendChild(t);
    return el;
  }

  function create(opts) {
    var authBar = opts.authBar;
    var apiBase = (opts.apiBase || '/api/v1').replace(/\/+$/, '');
    var fetchFn = opts.fetchFn || (typeof fetch === 'function' ? fetch.bind(window) : null);
    var onPlayMarketCart = typeof opts.onPlayMarketCart === 'function' ? opts.onPlayMarketCart : null;
    var onRemixCart = typeof opts.onRemixCart === 'function' ? opts.onRemixCart : null;
    var getLocation = typeof opts.getLocation === 'function' ? opts.getLocation : function () { return (typeof window !== 'undefined' ? window.location : null); };
    var onPublished = opts.onPublished || function () {};
    var onLog = opts.onLog || function () {};

    var state = {
      online: false,
      marketOnline: false,
      providers: [],
      authenticated: false,
      user: null,
      csrfToken: '',
      myCarts: [],
    };

    function consumeAuthErrorParam() {
      if (typeof window === 'undefined' || !window.location) return;
      try {
        var u = new URL(window.location.href);
        var err = u.searchParams.get('auth_error');
        if (!err) return;
        u.searchParams.delete('auth_error');
        if (window.history && window.history.replaceState) {
          window.history.replaceState(window.history.state, '', u.pathname + (u.search || '') + (u.hash || ''));
        }
        var msg = err === 'access_denied' ? 'You did not sign in: it was cancelled.' : 'Signing in did not work (' + err + '). Try it once more.';
        onLog(msg, 'warn');
      } catch (e) { /* ignore */ }
    }

    // one dialog at a time, in the page's one look (ui_kit.js)
    var activeModal = null;
    function closeModal() { if (activeModal) activeModal.close('quiet'); }
    function openModal(title, buildBody, cls) {
      EP.Ui.closeAll('quiet');
      activeModal = EP.Ui.open({ title: title, cls: 'dlg-market' + (cls ? ' ' + cls : ''), build: function (body, close) { buildBody(body, close); }, onClose: function () { activeModal = null; } });
    }

    var lastAuthSig = null;
    var authBarDown = false;
    var authBarPending = false;
    var authBarTimer = 0;

    function authBarSig() {
      var u = state.authenticated && state.user ? (String(state.user.handle || '') + '|' + String(state.user.role || 'author')) : '';
      return (state.marketOnline ? '1' : '0') + '|' + (state.online ? '1' : '0') + '|' + (state.providers.length > 0 ? '1' : '0') + '|' + u;
    }

    function clearAuthBarTimer() {
      if (authBarTimer && typeof clearTimeout === 'function') clearTimeout(authBarTimer);
      authBarTimer = 0;
    }

    function endAuthBarPress(defer) {
      if (!authBarDown) return;
      authBarDown = false;
      if (!authBarPending) return;
      if (defer && typeof setTimeout === 'function') {
        clearAuthBarTimer();
        authBarTimer = setTimeout(function () {
          authBarTimer = 0;
          if (!authBarDown && authBarPending) {
            authBarPending = false;
            renderAuthBar();
          }
        }, 0);
        return;
      }
      authBarPending = false;
      renderAuthBar();
    }

    if (authBar && typeof authBar.addEventListener === 'function') {
      authBar.addEventListener('pointerdown', function () { authBarDown = true; clearAuthBarTimer(); });
      authBar.addEventListener('click', function () {
        if (!authBarDown && authBarPending) {
          clearAuthBarTimer();
          authBarPending = false;
          renderAuthBar();
        }
      });
      var upTarget = (typeof window !== 'undefined' && typeof window.addEventListener === 'function') ? window : ((typeof document !== 'undefined' && typeof document.addEventListener === 'function') ? document : null);
      if (upTarget) {
        upTarget.addEventListener('pointerup', function () { endAuthBarPress(true); });
        upTarget.addEventListener('pointercancel', function () { endAuthBarPress(false); });
        if (typeof window !== 'undefined' && upTarget === window) {
          window.addEventListener('blur', function () { endAuthBarPress(false); });
        }
      }
    }

    function renderAuthBar() {
      if (!authBar) return;
      var sig = authBarSig();
      if (sig === lastAuthSig) return;
      if (authBarDown) {
        authBarPending = true;
        return;
      }
      lastAuthSig = sig;
      authBar.textContent = '';
      if (state.marketOnline) authBar.appendChild(btn('Market', 'tb-quiet auth-btn auth-market-btn', openMarketModal));
      if (state.authenticated && state.user) {
        var wrap = h('span', 'acc'), who = btn(undefined, 'tb-quiet auth-btn acc-btn'), list = h('div', 'pop menu acc-menu');
        who.appendChild(EP.Ui.icon('user')); who.appendChild(h('span', 'acc-name', state.user.handle));
        who.setAttribute('aria-label', 'Account of ' + state.user.handle);
        list.hidden = true; list.setAttribute('role', 'group'); list.setAttribute('aria-label', 'Account');
        list.appendChild(btn('My games in the Market', 'menu-i', openMyCartsModal));
        if (state.user.role === 'admin') {
          var adminLink = h('a', 'tb-btn menu-i auth-admin-link', 'Admin');
          adminLink.href = 'admin/';
          list.appendChild(adminLink);
        }
        list.appendChild(btn('Sign out', 'menu-i', doLogout));
        wrap.appendChild(who); wrap.appendChild(list); authBar.appendChild(wrap);
        EP.Ui.menu(who, list);
        return;
      }
      if (state.online && state.providers.length > 0) authBar.appendChild(btn('Sign in', 'auth-btn auth-signin', function () { openLoginModal(); }));
    }

    async function refreshAuth() {
      if (!fetchFn) return;
      try {
        var pRes = await fetchFn(apiBase + '/auth/providers', { method: 'GET', credentials: 'same-origin', cache: 'no-store' });
        if (!pRes.ok) {
          state.online = false;
          state.providers = [];
          try {
            var idxProbe = await fetchFn(apiBase + '/index.json', { method: 'GET', cache: 'no-store' });
            state.marketOnline = !!(idxProbe && idxProbe.ok);
          } catch (e2) {
            state.marketOnline = false;
          }
          renderAuthBar();
          return;
        }
        var pDoc = await pRes.json();
        state.online = true;
        state.marketOnline = true;
        state.providers = Array.isArray(pDoc.providers) ? pDoc.providers : [];

        var mRes = await fetchFn(apiBase + '/auth/me', { method: 'GET', credentials: 'same-origin', cache: 'no-store' });
        if (mRes.ok) {
          var mDoc = await mRes.json();
          state.authenticated = !!mDoc.authenticated && !!mDoc.user;
          state.user = state.authenticated ? mDoc.user : null;
          state.csrfToken = mDoc.csrf_token || '';
        } else if (mRes.status === 401 || mRes.status === 403) {
          state.authenticated = false;
          state.user = null;
          state.csrfToken = '';
        }
        renderAuthBar();
        if (state.authenticated) {
          await fetchMyCarts();
        } else {
          state.myCarts = [];
        }
      } catch (e) {
        state.online = false;
        state.marketOnline = false;
        state.providers = [];
        state.myCarts = [];
      }
      renderAuthBar();
    }

    async function fetchMyCarts() {
      if (!fetchFn || !state.authenticated) {
        state.myCarts = [];
        return [];
      }
      try {
        var r = await fetchFn(apiBase + '/my-carts', { method: 'GET', credentials: 'same-origin', cache: 'no-store' });
        if (!r.ok) return state.myCarts;
        var d = await r.json();
        if (d && d.ok && Array.isArray(d.carts)) {
          state.myCarts = d.carts;
        }
      } catch (e) { /* ignore */ }
      return state.myCarts;
    }

    // What one has in the Market, asked now: { state: 'in', carts }, { state: 'out', ways } (nobody is signed in; how many ways there are to) or { state: 'away', text? } (no answer)
    async function askMine() {
      var late = function (ms) { return new Promise(function (ok) { setTimeout(function () { ok(null); }, ms); }); };
      var ask = async function () {
        await authReady;
        if (!state.online) await refreshAuth();
        if (!state.online) return { state: 'away' };
        for (var i = 0; i < 2; i++) {
          if (!state.authenticated) return { state: 'out', ways: state.providers.length };
          var r = await fetchFn(apiBase + '/my-carts', { method: 'GET', credentials: 'same-origin', cache: 'no-store' }), d = null;
          try { d = await r.json(); } catch (e) { d = null; }
          if (r.ok && d && d.ok && Array.isArray(d.carts)) { state.myCarts = d.carts; return { state: 'in', carts: d.carts }; }
          if (r.status !== 401) return { state: 'away', text: r.status === 403 ? EP.Publish.words(r.status, d && d.error).text : '' };
          await refreshAuth();                       // (signed out meanwhile, in another window)
        }
        return { state: 'away' };
      };
      try { return await Promise.race([ask(), late(12000)]) || { state: 'away' }; } catch (e) { return { state: 'away' }; }
    }
    // The text of one's own game, in any state (my-carts); a server that does not know that address yet gives what everybody gets. -> { ok, text } or { ok: false, error }
    async function ownText(c, onBytes) {
      var r = await fetchFn(apiBase + '/my-carts/' + encodeURIComponent(c.slug) + '/cart.ember', { method: 'GET', credentials: 'same-origin', cache: 'no-store' });
      return r && r.ok ? readSource(r, c, onBytes) : fetchCartSource(c, onBytes);
    }

    function findOwnedCart(slug) {
      for (var i = 0; i < state.myCarts.length; i++) {
        if (state.myCarts[i] && state.myCarts[i].slug === slug) return state.myCarts[i];
      }
      return null;
    }

    async function doLogout() {
      if (!fetchFn) return;
      try {
        await fetchFn(apiBase + '/auth/logout', {
          method: 'POST',
          credentials: 'same-origin',
          headers: { 'X-CSRF-Token': state.csrfToken },
        });
      } catch (e) { /* ignore */ }
      state.authenticated = false;
      state.user = null;
      state.csrfToken = '';
      renderAuthBar();
      onLog('Signed out.', 'ok');
    }

    function startSsoLogin(providerId) {
      if (opts.beforeSignIn) opts.beforeSignIn();
      var ret = encodeURIComponent(safeReturnTo(window.location));
      window.location.assign(apiBase + '/auth/login?provider=' + encodeURIComponent(providerId) + '&return_to=' + ret);
    }

    // The boards of a game as the server names them (the table of boards, or the game's own `// @board` lines): [{ board, label }], or null when nobody has named them.
    function boardsFrom(doc) {
      if (!doc || !Array.isArray(doc.boards)) return null;
      return doc.boards.filter(function (b) { return b && /^[a-z0-9_-]{1,16}$/.test(b.board); })
        .map(function (b) { return { board: b.board, label: typeof b.label === 'string' && b.label ? b.label.slice(0, 24) : b.board }; });
    }

    function openScoreboardModal(cart, returnToMarket) {
      var slug = cart && cart.slug ? cart.slug : '';
      var title = (cart && cart.title) || slug || 'Cart';
      openModal(title + ': scores', function (body) {
        var topRow = h('div', 'ep-mkt-controls');
        if (returnToMarket) {
          topRow.appendChild(btn('Back to the Market', '', openMarketModal));
        }
        var defBoard = (CM() && CM().defaultBoardFor) ? CM().defaultBoardFor(slug) : 'main';
        var board = defBoard;      // the one that is shown or asked for
        var names = null;          // board -> the name a player knows; null: nobody told this page (then the name is typed, as before)
        var typed = false;         // the field is there (until an answer names the boards)
        var choice = h('span', 'ep-mkt-choice');
        var asked = 0;             // only the last question counts: a late answer never stands under another board's name
        var host = h('div', 'ep-mkt-lb-host');

        // a list for a game with several boards, nothing for one with a single board, the field for a game whose boards nobody knows
        function showChoice(boards) {
          if (names || (typed && !boards)) return;
          if (boards) {
            var held = typed && choice.contains && choice.contains(document.activeElement);
            typed = false;
            choice.textContent = '';
            names = Object.create(null);      // (a game may call a board what it likes, constructor too)
            boards.forEach(function (b) { names[b.board] = b.label; });
            if (boards.length && !names[board]) board = boards[0].board;
            if (boards.length < 2) return;
            var pick = h('label', 'ep-mkt-board-pick');
            pick.appendChild(h('span', '', 'Board'));
            var sel = h('select', 'dlg-input');
            boards.forEach(function (b) {
              var o = h('option', '', b.label);
              o.value = b.board;
              sel.appendChild(o);
            });
            sel.value = board;
            sel.addEventListener('change', function () { board = sel.value; loadBoard(); });
            pick.appendChild(sel);
            choice.appendChild(pick);
            if (held) sel.focus();
            return;
          }
          typed = true;
          var field = h('label', 'ep-mkt-board-pick');
          field.appendChild(h('span', '', 'Board'));
          var inBoard = h('input', 'dlg-input mono');
          inBoard.type = 'text';
          inBoard.maxLength = 16;
          inBoard.value = board;
          inBoard.placeholder = defBoard;
          field.appendChild(inBoard);
          choice.appendChild(field);
          choice.appendChild(btn('Show', '', function () {
            board = inBoard.value.trim().toLowerCase().replace(/[^a-z0-9_-]/g, '') || defBoard;
            inBoard.value = board;
            loadBoard();
          }));
        }
        // ' on HEARTH LANE', ' on board "lap"', or nothing where there is only one
        function onBoard() {
          if (!names) return typed ? ' on board "' + board + '"' : '';
          return Object.keys(names).length > 1 ? ' on ' + (names[board] || board) : '';
        }

        async function loadBoard() {
          var mine = ++asked, of = board;
          host.textContent = '';
          host.appendChild(h('p', 'dlg-text', 'Loading the scores' + onBoard() + '...'));
          try {
            var r = await fetchFn(apiBase + '/leaderboards/' + encodeURIComponent(slug) + '?board=' + encodeURIComponent(board) + '&limit=20', {
              method: 'GET',
              cache: 'no-store',
            });
            var doc = null;
            try { doc = await r.json(); } catch (e) { doc = null; }
            if (mine !== asked) return;
            showChoice(boardsFrom(doc));
            if (board !== of) { loadBoard(); return; }      // the game has no board of the name asked for first: its own first one
            host.textContent = '';
            if (!r.ok || !doc || !doc.ok) {
              host.appendChild(h('p', 'dlg-text is-bad', r.status === 404 ? 'This game is not in the Market any more.' : 'The scores of this game cannot be shown right now. Try it again in a moment.'));
              return;
            }
            var entries = Array.isArray(doc.entries) ? doc.entries : [];
            if (!entries.length) {
              host.appendChild(h('p', 'dlg-text', 'No scores' + onBoard() + ' yet. Play the game, then press SELECT to send yours.'));
              return;
            }
            var tbl = h('table', 'ep-pub-table');
            var thead = h('thead');
            var trH = h('tr');
            // the values as the game writes them: the server says how (the table of boards), so a game with a display of its own needs nothing here
            var show = doc.show || null;
            ['#', 'Player', show && show.as === 'time' ? 'Time' : 'Score'].forEach(function (lbl) { trH.appendChild(h('th', '', lbl)); });
            thead.appendChild(trH);
            tbl.appendChild(thead);
            var tbody = h('tbody');
            entries.forEach(function (e, idx) {
              var tr = h('tr', idx < 3 ? ('ep-mkt-rank-' + (idx + 1)) : '');
              tr.appendChild(h('td', 'mono', '#' + (e.rank || (idx + 1))));
              tr.appendChild(h('td', 'mono', String(e.tag || '---')));
              tr.appendChild(h('td', 'mono', CM() && CM().scoreWords ? CM().scoreWords(e.score, show) : String(e.score || 0)));
              tbody.appendChild(tr);
            });
            tbl.appendChild(tbody);
            host.appendChild(tbl);
          } catch (e) {
            if (mine !== asked) return;
            showChoice(null);
            host.textContent = '';
            host.appendChild(h('p', 'dlg-text is-bad', 'The scores cannot be reached. Are you online?'));
          }
        }

        topRow.appendChild(choice);
        body.appendChild(topRow);
        body.appendChild(host);
        loadBoard();
      });
    }

    function cartLinkFor(slug, kind) {
      var cm = CM();
      return cm && typeof cm.buildCartLink === 'function' ? cm.buildCartLink(getLocation(), slug, kind) : '';
    }

    function copyText(text) {
      return (async function () {
        try {
          if (typeof navigator !== 'undefined' && navigator.clipboard && typeof navigator.clipboard.writeText === 'function') {
            await navigator.clipboard.writeText(text);
            return true;
          }
        } catch (e) { /* fall through to the legacy path */ }
        try {
          var ta = h('textarea');
          ta.value = text;
          ta.setAttribute('readonly', '');
          ta.style.position = 'fixed';
          ta.style.opacity = '0';
          document.body.appendChild(ta);
          ta.select();
          var ok = typeof document.execCommand === 'function' && document.execCommand('copy');
          ta.remove();
          return !!ok;
        } catch (e2) {
          return false;
        }
      })();
    }

    // Reads a published cart's source for Remix; verifies the catalog SHA-256 when it has one. Returns { ok, text } or { ok:false, error }.
    async function fetchCartSource(c, onBytes) {
      var r = await fetchFn(apiBase + '/carts/' + encodeURIComponent(c.slug) + '/cart.ember', { method: 'GET', cache: 'no-store' });
      return readSource(r, c, onBytes);
    }
    async function readSource(r, c, onBytes) {
      if (!r || !r.ok) return { ok: false, error: 'The code of this game could not be loaded. Try it again in a moment.' };
      var bytes = null, parts = [], n = 0;
      if (onBytes && r.body && r.body.getReader) {
        for (var rd = r.body.getReader(), x = await rd.read(); !x.done; x = await rd.read()) { parts.push(x.value); n += x.value.length; if (n > MAX_SOURCE_BYTES) break; onBytes(n, c.size_bytes || 0); }
        bytes = new Uint8Array(n); n = 0; parts.forEach(function (p) { bytes.set(p, n); n += p.length; });
      } else bytes = new Uint8Array(await r.arrayBuffer());
      if (!bytes.length || bytes.length > MAX_SOURCE_BYTES) return { ok: false, error: 'The code of this game is empty or too big.' };
      if (typeof c.sha256 === 'string' && /^[0-9a-f]{64}$/.test(c.sha256)) {
        var got = await sha256Hex(bytes);
        if (got !== c.sha256) return { ok: false, error: 'The code that arrived is not the one the Market promised, so no copy was made. Try it again.' };
      }
      return { ok: true, text: new TextDecoder().decode(bytes) };
    }

    async function toggleStar(c) {
      if (!state.authenticated) return { ok: false, error: 'Sign in to give a star.' };
      var want = !c.starred_by_me;
      try {
        var r = await fetchFn(apiBase + '/carts/' + encodeURIComponent(c.slug) + '/star', {
          method: want ? 'POST' : 'DELETE',
          credentials: 'same-origin',
          cache: 'no-store',
          headers: { 'X-CSRF-Token': state.csrfToken },
        });
        var doc = null;
        try { doc = await r.json(); } catch (e) { doc = null; }
        if (!r.ok || !doc || !doc.ok) {
          return { ok: false, error: EP.Publish.words(r.status, doc && doc.error, { title: c.title }).text };
        }
        c.starred_by_me = !!doc.starred;
        c.star_count = typeof doc.star_count === 'number' ? doc.star_count : c.star_count;
        return { ok: true };
      } catch (e2) {
        return { ok: false, error: 'The Market cannot be reached. Are you online?' };
      }
    }

    function starWord(c) { var n = typeof c.star_count === 'number' ? c.star_count : 0; return (c.starred_by_me ? '\u2605 ' : '\u2606 ') + n; }
    // the picture of a game in the Market (24 x 24, shown large), or its first letter
    function pictureOf(c) {
      if (!c.icon_url && !c.has_icon) return letter(c);
      var pic = h('canvas', 'gm-pic');
      pic.width = pic.height = 24;
      pictureBytes(c).then(function (b) { EP.Publish.drawPicture(pic, b); }).catch(function () { pic.replaceWith(letter(c)); });
      return pic;
    }
    function pictureBytes(c) {
      return fetchFn(apiBase + ((c.status || 'active') === 'active' ? '/carts/' : '/my-carts/') + encodeURIComponent(c.slug) + '/icon.bmp?v=' + (c.version_code || 0), { method: 'GET', credentials: 'same-origin' }).then(function (r) { if (!r.ok) throw new Error('no picture'); return r.arrayBuffer(); })
        .then(function (b) { return new Uint8Array(b); });
    }
    function letter(c) { var x = h('span', 'gm-pic gm-letter', String(c.title || c.slug || '?').charAt(0).toUpperCase()); x.setAttribute('aria-hidden', 'true'); return x; }

    function openMarketModal(openOpts) {
      var focusSlug = (openOpts && typeof openOpts.focus === 'string' && isValidSlug(openOpts.focus)) ? openOpts.focus : '';
      openModal('Market', function (body, close) {
        var allCarts = [];
        var query = '';
        var kind = 'ALL', who = 'ALL';
        var author = '';
        var sortMode = 'default';
        var focusPending = !!focusSlug;

        // the search, then one row: the kind of game, and the rest behind one button, which wears a dot while something of it is set
        var controls = h('div', 'ep-mkt-controls mk-find');
        var searchIn = h('input', 'dlg-input ep-mkt-search');
        searchIn.type = 'search';
        searchIn.placeholder = 'Find a game or an author';
        searchIn.setAttribute('aria-label', 'Find a game or an author');
        function choice(cls, label, pairs, set) {
          var sel = h('select', 'dlg-input ep-mkt-filter ' + cls);
          sel.setAttribute('aria-label', label);
          fill(sel, pairs);
          sel.addEventListener('change', function () { set(sel.value); changed(); });
          return sel;
        }
        function fill(sel, pairs) {
          sel.textContent = '';
          pairs.forEach(function (pair) { var o = h('option', '', pair[1]); o.value = pair[0]; sel.appendChild(o); });
        }
        function kinds() {                       // those one can publish under, then what else the games here call themselves
          var known = EP.Publish.KINDS, other = {};
          allCarts.forEach(function (c) { var t = String((c && c.kind !== 'bootloader' && c.tag) || '').toUpperCase(); if (t && !known.some(function (k) { return k[0] === t; })) other[t] = true; });
          return [['ALL', 'All kinds']].concat(known.filter(function (k) { return k[0] !== 'GAME'; }), Object.keys(other).sort().map(function (t) { return [t, EP.Publish.kindWord(t)]; }), [['GAME', 'Something else']]);
        }
        var kindSel = choice('ep-mkt-kind', 'Kind of game', kinds(), function (v) { kind = v; });
        var whoSel = choice('ep-mkt-who', 'Which games', [['ALL', 'All games'], ['OFFICIAL', 'From the team'], ['COMMUNITY', 'From players'], ['STARRED', 'With my star']], function (v) { who = v; });
        var authorSel = choice('ep-mkt-author-sel', 'By whom', [['', 'By anybody']], function (v) { author = v; });
        var sortSel = choice('ep-mkt-sort', 'Order', [['default', 'Picked for you'], ['stars', 'Most stars'], ['installs', 'Most played'], ['title', 'A to Z']], function (v) { sortMode = v; });
        var more = h('div', 'mk-filters'), moreBtn = btn(undefined, 'mk-filter-btn', function () { showFilters(more.hidden); }), dot = h('span', 'mk-dot');
        var all = btn('Show all', 'tb-quiet', function () { whoSel.value = who = 'ALL'; authorSel.value = author = ''; sortSel.value = sortMode = 'default'; changed(); });
        moreBtn.appendChild(h('span', '', 'Filter')); moreBtn.appendChild(dot);
        more.hidden = true; dot.hidden = true; more.id = 'mkFilters'; more.setAttribute('role', 'group'); more.setAttribute('aria-label', 'Filter');
        moreBtn.setAttribute('aria-controls', 'mkFilters');
        [whoSel, authorSel, sortSel, all].forEach(function (x) { more.appendChild(x); });
        function showFilters(on) { more.hidden = !on; moreBtn.setAttribute('aria-expanded', on ? 'true' : 'false'); }
        function changed() {
          var set = who !== 'ALL' || !!author || sortMode !== 'default';
          dot.hidden = !set; all.disabled = !set;
          moreBtn.setAttribute('aria-label', set ? 'Filter, something is set' : 'Filter');
          renderCards();
        }
        showFilters(false); all.disabled = true; moreBtn.setAttribute('aria-label', 'Filter');
        [searchIn, kindSel, moreBtn, more].forEach(function (x) { controls.appendChild(x); });
        body.appendChild(controls);

        if (opts.marketHost) {
          // whose Market this is stays on screen for as long as the window is open, with the way back to ours
          var strange = h('p', 'dlg-warn ep-mkt-strange', 'Another Market: ' + opts.marketHost + '. You came here by a link. It is not the Ember Market, and nobody here has looked at its games. ');
          if (opts.leaveMarketHost) { var back = h('button', 'link', 'Back to the Ember Market'); back.type = 'button'; back.addEventListener('click', opts.leaveMarketHost); strange.appendChild(back); }
          body.appendChild(strange);
        }
        var statusLine = h('p', 'dlg-note', 'Loading the games...');
        body.appendChild(statusLine);
        var noteLine = h('p', 'dlg-note ep-mkt-note', '');
        noteLine.setAttribute('role', 'status');
        body.appendChild(noteLine);
        var listHost = h('div', 'ep-mkt-list');
        body.appendChild(listHost);

        function note(msg, ok) {
          noteLine.className = 'dlg-note ep-mkt-note ' + (ok ? 'is-ok' : 'is-bad');
          noteLine.textContent = msg || '';
        }

        function syncChoices() {
          var names = listMarketAuthors(allCarts);
          fill(authorSel, [['', 'By anybody']].concat(names.map(function (n) { return [n, n]; })));
          if (author && !names.some(function (n) { return n.toLowerCase() === author.toLowerCase(); })) author = '';
          authorSel.value = author;
          fill(kindSel, kinds());
          kindSel.value = kind;
        }

        function setAuthorFilter(name) {
          author = name || '';
          authorSel.value = author;
          changed();
        }

        function showLinkField(el, link) {
          var old = el.querySelector('.ep-mkt-linkbox');
          if (old) old.remove();
          var box = h('input', 'dlg-input mono ep-mkt-linkbox');
          box.type = 'text';
          box.readOnly = true;
          box.value = link;
          box.setAttribute('aria-label', 'Link to copy');
          el.appendChild(box);
          try { box.focus(); box.select(); } catch (e) { /* ignore */ }
        }

        function renderCards() {
          listHost.textContent = '';
          var shown = sortMarketCatalog(filterMarketCatalog(filterMarketCatalog(allCarts, query, kind, author), '', who), sortMode);
          if (focusSlug) {
            var fi = -1;
            for (var k = 0; k < shown.length; k++) { if (shown[k].slug === focusSlug) { fi = k; break; } }
            if (fi > 0) shown.unshift(shown.splice(fi, 1)[0]);
          }
          statusLine.textContent = shown.length === 1 ? '1 game' : shown.length + ' games';
          if (!shown.length) {
            listHost.appendChild(h('p', 'dlg-text', 'No game fits that. Search for something else, or show all games.'));
            return;
          }
          var focusEl = null;
          shown.forEach(function (c) {
            var isFocus = !!focusSlug && c.slug === focusSlug;
            var authorName = c.author || 'somebody';
            var authBtn = h('button', 'link', authorName); authBtn.type = 'button';
            authBtn.addEventListener('click', function () { setAuthorFilter(authorName); });
            authBtn.title = 'Only games by ' + authorName;
            var stars = typeof c.star_count === 'number' ? c.star_count : 0;
            var facts = ['Version ' + EP.Publish.sayVersion(c.version)];
            if (c.installs > 0) facts.push('Played ' + (c.installs === 1 ? 'once' : c.installs + ' times'));
            var el = card(c, pictureOf(c), { author: authBtn, facts: facts });
            el.setAttribute('data-slug', c.slug);
            if (isFocus) { el.classList.add('gm-focus'); el.setAttribute('data-focus', '1'); focusEl = el; }
            var acts = h('div', 'ep-pub-row-acts');
            if (onPlayMarketCart) {
              var playBtn = btn('Play', 'tb-main', async function () {
                playBtn.disabled = true;
                playBtn.textContent = 'Loading...';
                try {
                  var res = await onPlayMarketCart(c.slug, { shell: c.shell === 'plus' ? 'plus' : 'pocket', cart: c });
                  if (res && res.ok) {
                    onLog('Loaded ' + (c.title || c.slug) + ' from the Market.', 'ok');
                    close();
                    return;
                  }
                  note((res && res.error) || 'This game could not be loaded. Try it again in a moment.', false);
                } catch (e) {
                  note('This game could not be loaded. Are you online?', false);
                }
                playBtn.disabled = false;
                playBtn.textContent = 'Play';
              });
              acts.appendChild(playBtn);
            }
            if (state.online || state.authenticated) {
              var starBtn = btn(starWord(c), 'tb-quiet ep-mkt-star' + (c.starred_by_me ? ' ep-mkt-star-on' : ''), async function () {
                starBtn.disabled = true;
                var res = await toggleStar(c);
                if (res.ok) note((c.title || c.slug) + (c.starred_by_me ? ' has your star.' : ' no longer has your star.'), true);
                else note(res.error, false);
                if (res.ok && (sortMode === 'stars' || who === 'STARRED')) renderCards();
                else {
                  starBtn.textContent = starWord(c);
                  starBtn.classList.toggle('ep-mkt-star-on', !!c.starred_by_me);
                  starBtn.setAttribute('aria-pressed', c.starred_by_me ? 'true' : 'false');
                  starBtn.disabled = false;
                }
              });
              starBtn.setAttribute('aria-pressed', c.starred_by_me ? 'true' : 'false');
              starBtn.title = 'Give ' + (c.title || c.slug) + ' a star';
              acts.appendChild(starBtn);
            }
            // the rest: beside them where there is room, behind one button on a phone (ui_kit.css .gm-rest)
            var rest = h('span', 'gm-rest'), dots = EP.Ui.iconBtn('more', 'More for ' + (c.title || c.slug)), list = h('div', 'pop menu');
            list.hidden = true; list.setAttribute('role', 'group'); list.setAttribute('aria-label', c.title || c.slug);
            list.appendChild(btn('Copy link', 'tb-quiet menu-i', async function () {
              var link = cartLinkFor(c.slug, 'market');
              if (!link) { note('There is no link for this game.', false); return; }
              if (await copyText(link)) note('Copied: ' + link, true);
              else { note('This browser did not copy it. Select the link and press Ctrl+C.', false); showLinkField(el, link); }
            })).title = 'A link that opens this game';
            if (opts.onOwn && findOwnedCart(c.slug)) list.appendChild(btn('Open it to change it', 'tb-quiet menu-i', function () { opts.onOwn(c.slug); }));
            else if (onRemixCart) {
              var remixBtn = btn('Remix', 'tb-quiet menu-i', async function () {
                remixBtn.disabled = true;
                remixBtn.textContent = 'Remixing...';
                try {
                  var src = await fetchCartSource(c);
                  if (!src.ok) { note(src.error, false); return; }
                  var text = CM() ? CM().buildRemixSource(src.text, { slug: c.slug, version: c.version, author: c.author }) : null;
                  if (!text) { note('This game cannot be remixed.', false); return; }
                  var res = await onRemixCart({
                    slug: c.slug, version: c.version || '1.0.0', author: c.author || '', title: c.title || c.slug,
                    shell: c.shell === 'plus' ? 'plus' : 'pocket', source: text,
                  });
                  if (res && res.ok) {
                    onLog('Remixed ' + (c.title || c.slug) + ': the copy is one of your games.', 'ok');
                    close();
                    return;
                  }
                  note((res && res.error) || 'The copy could not be made. Try it again in a moment.', false);
                } catch (e) {
                  note('The Market cannot be reached. Are you online?', false);
                } finally {
                  remixBtn.disabled = false;
                  remixBtn.textContent = 'Remix';
                }
              });
              remixBtn.title = 'Make a copy of this game that is yours to change';
              list.appendChild(remixBtn);
            }
            list.appendChild(btn('Scores', 'tb-quiet menu-i', function () {
              openScoreboardModal(c, true);
            }));
            rest.appendChild(dots); rest.appendChild(list); acts.appendChild(rest);
            EP.Ui.menu(dots, list);
            el.appendChild(acts);
            listHost.appendChild(el);
          });
          if (focusEl && focusPending) {
            focusPending = false;
            try { if (typeof focusEl.scrollIntoView === 'function') focusEl.scrollIntoView({ block: 'nearest' }); } catch (e) { /* ignore */ }
          }
        }

        async function loadCatalog() {
          statusLine.textContent = 'Loading the games...';
          listHost.textContent = '';
          try {
            var r = await fetchFn(apiBase + '/index.json', { method: 'GET', credentials: 'same-origin', cache: 'no-store' });
            if (!r.ok) {
              statusLine.textContent = 'The Market does not answer properly just now. Try it again in a minute.';
              return;
            }
            var doc = await r.json();
            allCarts = (doc && Array.isArray(doc.carts)) ? doc.carts : [];
            // The OFFICIAL badge comes from the console's own signature check, never from the server's field.
            if (typeof opts.whenMarketReady === 'function') {
              try { await opts.whenMarketReady(); } catch (e) { /* the catalog still shows as community */ }
            }
            allCarts = allCarts.map(function (c) {
              return Object.assign({}, c, { official: typeof opts.verifyOfficial === 'function' ? !!opts.verifyOfficial(c) : false });
            });
            syncChoices();
            if (focusSlug) {
              var found = allCarts.some(function (c) { return c && c.slug === focusSlug && c.kind !== 'bootloader'; });
              if (!found) {
                note('There is no game at this link any more. Its author may have taken it off, or it is still being looked at.', false);
                focusSlug = '';
              }
            }
            renderCards();
          } catch (e) {
            statusLine.textContent = 'The Market cannot be reached. Are you online? Close this and open it again to try once more.';
          }
        }

        searchIn.addEventListener('input', function () { query = searchIn.value; renderCards(); });
        loadCatalog();
      });
    }

    // What comes, in a sentence, and a button for each way in. told: the window one comes from has said it already (the publish page), so with one way in it goes straight there.
    function openLoginModal(why, told) {
      var ways = state.providers;
      if (told && ways.length === 1 && !opts.marketHost) { startSsoLogin(ways[0].id); return; }
      openModal('Sign in', function (body) {
        body.appendChild(h('p', 'dlg-text auth-how', 'You sign in with ' + ways.map(function (p) { return p.name; }).join(' or ') + ' and come back here.'));
        body.appendChild(h('p', 'dlg-text', why || 'Signed in, you can publish games and give stars. Playing and making games works without.'));
        if (opts.marketHost) body.appendChild(h('p', 'dlg-warn', 'This signs you in at ' + opts.marketHost + ', not at the Ember Market.'));
        var list = h('div', 'auth-provider-list');
        ways.forEach(function (p, i) {
          list.appendChild(btn('Sign in with ' + p.name, 'auth-provider-btn' + (i === 0 ? ' tb-main' : ''), function () { startSsoLogin(p.id); }));
        });
        body.appendChild(list);
      }, 'dlg-ask');
    }

    var STATE_WORDS = { active: 'In the Market', pending: 'Being looked at', rejected: 'Kept back', delisted: 'Taken off' };
    function openMyCartsModal() {
      openModal('My games in the Market', function (body) {
        var asking = '';
        function renderList(carts, said, ok) {
          body.textContent = '';
          if (said) { var line = h('p', 'dlg-note ' + (ok ? 'is-ok' : 'is-bad'), said); line.setAttribute('role', 'status'); body.appendChild(line); }
          if (!carts.length) {
            body.appendChild(h('p', 'dlg-text', 'You have no game in the Market yet. Open one of yours, press Share, then Publish.'));
            return;
          }
          carts.forEach(function (c) {
            var st = c.status || 'active', facts = ['Version ' + EP.Publish.sayVersion(c.version)];
            if (c.installs > 0) facts.push('Played ' + (c.installs === 1 ? 'once' : c.installs + ' times'));
            var el = card(Object.assign({}, c, { official: false }), pictureOf(c), { facts: [STATE_WORDS[st] || st].concat(facts) });
            el.setAttribute('data-slug', c.slug); el.setAttribute('data-status', st);
            if (!c.icon_url && !c.has_icon && opts.onUpdate && (st === 'active' || st === 'pending') && asking !== c.slug) {
              var bare = h('p', 'dlg-note gm-bare', 'It has no picture yet. ');
              bare.appendChild(btn('Take one', 'link', function () { closeModal(); opts.onUpdate(c); }));
              el.querySelector('.gm-t').appendChild(bare);
            }
            if (c.review_note) el.querySelector('.gm-t').appendChild(h('p', 'dlg-note', 'They wrote: "' + c.review_note + '"'));
            var acts = h('div', 'ep-pub-row-acts');
            if (asking === c.slug) {
              el.querySelector('.gm-t').appendChild(h('p', 'dlg-note', 'Take ' + (c.title || c.slug) + ' off the Market? Your own copy stays with you.'));
              acts.appendChild(btn('Keep it', 'tb-quiet', function () { asking = ''; renderList(state.myCarts); }));
              acts.appendChild(btn('Take it off', 'tb-danger', function () { asking = ''; remove(c); }));
            } else {
              if (opts.onOwn) acts.appendChild(btn('Open', '', function () { closeModal(); opts.onOwn(c.slug); }));
              if (opts.onUpdate) acts.appendChild(btn('Update', '', function () { closeModal(); opts.onUpdate(c); }));
              if ((!c.official && c.kind !== 'bootloader') || (state.user && state.user.role === 'admin')) acts.appendChild(btn('Take off', 'tb-quiet', function () { asking = c.slug; renderList(state.myCarts); }));
            }
            el.appendChild(acts);
            body.appendChild(el);
          });
        }
        async function remove(c) {
          var r = null, doc = null;
          try {
            r = await fetchFn(apiBase + '/my-carts/' + encodeURIComponent(c.slug), { method: 'DELETE', credentials: 'same-origin', headers: { 'X-CSRF-Token': state.csrfToken } });
            try { doc = await r.json(); } catch (e) { doc = null; }
          } catch (e) { renderList(state.myCarts, 'The Market cannot be reached, so the game is still there. Are you online?', false); return; }
          if (!r.ok || !doc || !doc.ok) { renderList(state.myCarts, EP.Publish.words(r.status, doc && doc.error, { title: c.title }).text, false); return; }
          await fetchMyCarts();
          onPublished(null);
          onLog('Took ' + (c.title || c.slug) + ' off the Market.', 'ok');
          renderList(state.myCarts, (c.title || c.slug) + ' is no longer in the Market.', true);
        }
        body.appendChild(h('p', 'dlg-note', 'Loading...'));
        fetchFn(apiBase + '/my-carts', { method: 'GET', credentials: 'same-origin', cache: 'no-store' })
          .then(function (r) { return r.json().then(function (d) { return { status: r.status, data: d }; }); })
          .then(function (res) {
            if (!res.data || !res.data.ok) { body.textContent = ''; body.appendChild(h('p', 'dlg-note is-bad', EP.Publish.words(res.status, res.data && res.data.error).text)); return; }
            state.myCarts = res.data.carts || [];
            renderList(state.myCarts);
          })
          .catch(function () { body.textContent = ''; body.appendChild(h('p', 'dlg-note is-bad', 'The Market cannot be reached. Are you online?')); });
      });
    }

    consumeAuthErrorParam();
    var authReady = refreshAuth();

    return {
      ready: authReady,
      refreshAuth: refreshAuth,
      openMarketModal: openMarketModal,
      openScoreboardModal: openScoreboardModal,
      openLoginModal: openLoginModal,
      openMyCartsModal: openMyCartsModal,
      fetchMyCarts: fetchMyCarts,
      askMine: askMine,
      ownText: ownText,
      cartLinkFor: cartLinkFor,
      pictureBytes: pictureBytes,
      send: function (payload) {
        return fetchFn(apiBase + '/carts', { method: 'POST', credentials: 'same-origin', headers: { 'Content-Type': 'application/json', 'X-CSRF-Token': state.csrfToken }, body: JSON.stringify(payload) });
      },
      getState: function () { return Object.assign({}, state); },
    };
  }

  var api = {
    create: create,
    isValidSlug: isValidSlug,
    isValidSemver: isValidSemver,
    parseVersionCode: parseVersionCode,
    encodeBmp24x24: encodeBmp24x24,
    parseCartHeaders: parseCartHeaders,
    safeReturnTo: safeReturnTo,
    validateBmp24x24: validateBmp24x24,
    nearestConsoleColour: nearestConsoleColour,
    launcherIconInPlace: launcherIconInPlace,
    bmpPixels: bmpPixels,
    bytesToBase64: bytesToBase64,
    base64ToBytes: base64ToBytes,
    isReservedAuthorName: isReservedAuthorName,
    card: card,
    hasUnconditionalTickLbSubmit: hasUnconditionalTickLbSubmit,
    filterMarketCatalog: filterMarketCatalog,
    sortMarketCatalog: sortMarketCatalog,
    listMarketAuthors: listMarketAuthors,
    sha256Hex: sha256Hex,
  };

  EP.AuthPublishUi = api;
  if (typeof module === 'object' && module && module.exports) module.exports = api;
})();
