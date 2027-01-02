/* EP.AuthPublishUi: Secure SSO login bar, My Carts drawer, and Publish-to-Market modal
 * for the Ember Pocket Web Code Editor. Pure 7-bit ASCII, DOM-only textContent rendering. */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};

  var MAX_SOURCE_BYTES = 1048576;
  var MAX_ICON_BYTES = 262144;
  var TAGS = ['GAME', 'ARCADE', 'PUZZLE', 'RPG', 'ACTION', 'DEMO', 'TOOL', 'MUSIC'];

  var enc = typeof TextEncoder === 'function' ? new TextEncoder() : null;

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

  function sanitizeSlug(raw) {
    var s = String(raw || '').toLowerCase().replace(/[^a-z0-9_-]+/g, '_').replace(/^[^a-z]+/, '').slice(0, 32);
    return s || 'my_cart';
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

  function bumpSemver(ver, prevCode) {
    var maj = 1, min = 0, pat = 0;
    if (isValidSemver(ver)) {
      var p = ver.split('.').map(Number);
      maj = p[0]; min = p[1]; pat = p[2] + 1;
      if (pat > 99) { pat = 0; min += 1; }
      if (min > 99) { min = 0; maj = Math.min(99, maj + 1); }
    }
    var nextVer = maj + '.' + min + '.' + pat;
    var vc = parseVersionCode(nextVer);
    var minCode = (typeof prevCode === 'number' && Number.isInteger(prevCode) && prevCode > 0) ? (prevCode + 1) : 10000;
    if (vc < minCode) vc = minCode;
    return { version: nextVer, version_code: vc };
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

  function captureCanvasToBmp24x24(srcCanvas) {
    if (!srcCanvas || typeof document === 'undefined') return null;
    var tmp = document.createElement('canvas');
    tmp.width = 24;
    tmp.height = 24;
    var ctx = tmp.getContext('2d');
    if (!ctx) return null;
    ctx.imageSmoothingEnabled = false;
    ctx.fillStyle = '#000000';
    ctx.fillRect(0, 0, 24, 24);
    try {
      ctx.drawImage(srcCanvas, 0, 0, srcCanvas.width || 160, srcCanvas.height || 144, 0, 0, 24, 24);
      var img = ctx.getImageData(0, 0, 24, 24);
      return encodeBmp24x24(img.data);
    } catch (e) {
      return null;
    }
  }

  function isPrintableAscii(str, minLen, maxLen) {
    if (typeof str !== 'string' || str.length < minLen || str.length > maxLen) return false;
    for (var i = 0; i < str.length; i++) {
      var c = str.charCodeAt(i);
      if (c < 0x20 || c > 0x7e) return false;
    }
    return true;
  }

  function isValidTag(tag) {
    return typeof tag === 'string' && /^[A-Z0-9_-]{1,10}$/.test(tag);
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
  // what to tell the author about an icon: null when the launcher shows it as it is
  function iconNote(off, livePaletteIsConsole) {
    var m = [];
    if (off > 0) m.push(off + ' of 576 pixels are not console colours: the launcher shows the nearest console colour, as drawn here');
    if (livePaletteIsConsole === false) m.push('the screen uses this game\'s own colours, but icons stay in the console colours (greens and purples turn grey and amber): draw the icon with the console palette');
    return m.length ? m.join('. ') : null;
  }

  function renderBmpToCanvas(u8, info, canvas) {
    if (!canvas || !canvas.getContext) return;
    var ctx = canvas.getContext('2d');
    if (!ctx) return;
    var img = ctx.createImageData(24, 24);
    var d = img.data;
    var palOff = 14 + info.biSize;
    for (var y = 0; y < 24; y++) {
      var srcY = info.topDown ? y : (23 - y);
      var row = info.bfOff + srcY * info.rowBytes;
      for (var x = 0; x < 24; x++) {
        var r = 0, g = 0, b = 0, a = 255;
        if (info.bpp === 8) {
          var idx = u8[row + x];
          b = u8[palOff + idx * 4];
          g = u8[palOff + idx * 4 + 1];
          r = u8[palOff + idx * 4 + 2];
        } else if (info.bpp === 24) {
          b = u8[row + x * 3];
          g = u8[row + x * 3 + 1];
          r = u8[row + x * 3 + 2];
        } else {
          b = u8[row + x * 4];
          g = u8[row + x * 4 + 1];
          r = u8[row + x * 4 + 2];
          a = 255;
        }
        var p = (y * 24 + x) * 4;
        d[p] = r; d[p + 1] = g; d[p + 2] = b; d[p + 3] = a;
      }
    }
    var off = launcherIconInPlace(d);                  // the canvas shows the launcher's version
    ctx.clearRect(0, 0, 24, 24);
    ctx.putImageData(img, 0, 0);
    return off;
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

  function validatePublishForm(fields, sourceBytes, opts) {
    if (!isValidSlug(fields.slug)) return 'Slug must match ^[a-z][a-z0-9_-]{0,31}$ (lowercase letters, digits, _ or -).';
    if (fields.slug === 'launcher' || fields.slug === 'bootloader') return 'Slugs "launcher" and "bootloader" are reserved.';
    if (!isPrintableAscii(fields.title, 1, 32)) return 'Title must be 1..32 printable ASCII characters.';
    if (!isPrintableAscii(fields.author, 1, 20)) return 'Author must be 1..20 printable ASCII characters.';
    if (!(opts && opts.isAdmin) && isReservedAuthorName(fields.author)) return 'This author name is reserved.';
    if (!isValidTag(fields.tag)) return 'Tag must be 1..10 uppercase letters, digits, _ or -.';
    if (!isValidSemver(fields.version)) return 'Version must be MAJOR.MINOR.PATCH (e.g. 1.0.0).';
    if (!(typeof fields.version_code === 'number' && Number.isInteger(fields.version_code) && fields.version_code > 0)) {
      return 'version_code must be a positive integer.';
    }
    if (!isPrintableAscii(fields.summary, 0, 140)) return 'Summary must be 0..140 printable ASCII characters.';
    if (!isPrintableAscii(fields.changelog, 0, 140)) return 'Changelog must be 0..140 printable ASCII characters.';
    if (fields.shell !== undefined && fields.shell !== '' && fields.shell !== 'pocket' && fields.shell !== 'plus') {
      return 'Shell must be "pocket" or "plus".';
    }
    if (!sourceBytes || sourceBytes <= 0) return 'Cart source is empty.';
    if (sourceBytes > MAX_SOURCE_BYTES) return 'Cart source exceeds 1 MiB limit (' + sourceBytes + ' bytes).';
    return null;
  }

  function create(opts) {
    var authBar = opts.authBar;
    var publishBtn = opts.publishBtn;
    var apiBase = (opts.apiBase || '/api/v1').replace(/\/+$/, '');
    var fetchFn = opts.fetchFn || (typeof fetch === 'function' ? fetch.bind(window) : null);
    var getProject = opts.getProject;
    var getCartMeta = opts.getCartMeta;
    var getScreenCanvas = opts.getScreenCanvas || function () { return null; };
    var livePaletteIsConsole = typeof opts.paletteIsConsole === 'function' ? opts.paletteIsConsole : function () { return true; };
    var getErrCount = opts.getErrCount || function () { return 0; };
    var getDevSandbox = opts.getDevSandbox || function () { return false; };
    var setDevSandbox = opts.setDevSandbox || null;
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
          window.history.replaceState(null, '', u.pathname + (u.search || '') + (u.hash || ''));
        }
        var msg = err === 'access_denied'
          ? 'Sign-in was cancelled at the SSO provider.'
          : ('SSO sign-in failed (' + err + ').');
        onLog(msg, 'warn');
      } catch (e) { /* ignore */ }
    }

    var activeModal = null;

    function closeModal() {
      if (activeModal) {
        activeModal.close();
        activeModal = null;
      }
    }

    function openModal(title, buildBody) {
      closeModal();
      var back = document.activeElement;
      var shade = h('div', 'ep-modal ep-pub-modal');
      var card = h('div', 'ep-modal-card ep-pub-card');
      card.setAttribute('role', 'dialog');
      card.setAttribute('aria-modal', 'true');
      card.setAttribute('aria-label', title);

      var head = h('div', 'ep-pub-head');
      head.appendChild(h('h3', '', title));
      var xBtn = btn('Close', 'ep-pub-x', function () { closeModal(); });
      xBtn.setAttribute('aria-label', 'Close dialog');
      head.appendChild(xBtn);
      card.appendChild(head);

      var body = h('div', 'ep-pub-body');
      card.appendChild(body);
      shade.appendChild(card);

      function onKey(e) {
        if (e.key === 'Escape') {
          e.preventDefault();
          e.stopPropagation();
          closeModal();
        }
      }
      shade.addEventListener('pointerdown', function (ev) {
        if (ev.target === shade) closeModal();
      });

      function close() {
        shade.remove();
        document.removeEventListener('keydown', onKey, true);
        try { if (back && back.focus) back.focus(); } catch (e) { /* ignore */ }
      }

      document.body.appendChild(shade);
      document.addEventListener('keydown', onKey, true);
      activeModal = { close: close, card: card, body: body };
      buildBody(body, close);
      var first = card.querySelector('input:not([type=hidden]), select, textarea, button');
      if (first) try { first.focus(); } catch (e) { /* ignore */ }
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
      if (state.marketOnline) {
        authBar.appendChild(btn('Market', 'auth-btn auth-market-btn', openMarketModal));
      }
      if (state.authenticated && state.user) {
        var pill = h('span', 'auth-pill');
        pill.appendChild(h('span', 'auth-handle', '@' + state.user.handle));
        var roleKind = state.user.role === 'admin' ? 'admin' : (state.user.role === 'trusted' ? 'trusted' : 'author');
        var roleLabel = roleKind === 'admin' ? 'ADMIN' : (roleKind === 'trusted' ? 'TRUSTED' : 'AUTHOR');
        var badge = h('span', 'auth-role auth-role-' + roleKind, roleLabel);
        pill.appendChild(badge);
        authBar.appendChild(pill);

        authBar.appendChild(btn('My Carts', 'auth-btn', openMyCartsModal));

        if (state.user.role === 'admin') {
          var adminLink = h('a', 'tb-btn auth-btn auth-admin-link', 'Admin');
          adminLink.href = 'admin/';
          authBar.appendChild(adminLink);
        }

        authBar.appendChild(btn('Sign Out', 'auth-btn', doLogout));
        return;
      }

      if (state.online && state.providers.length > 0) {
        authBar.appendChild(btn('Sign In (SSO)', 'auth-btn auth-signin', openLoginModal));
      } else if (state.online) {
        authBar.appendChild(h('span', 'auth-offline-note', 'Market Read-Only'));
      }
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
      onLog('Signed out of Ember Market.', 'ok');
    }

    function startSsoLogin(providerId) {
      var ret = encodeURIComponent(safeReturnTo(window.location));
      window.location.assign(apiBase + '/auth/login?provider=' + encodeURIComponent(providerId) + '&return_to=' + ret);
    }

    // The boards of a game as the server names them (the table of boards): [{ board, label }], or null when it does not know them (a community cart).
    function boardsFrom(doc) {
      if (!doc || !Array.isArray(doc.boards)) return null;
      return doc.boards.filter(function (b) { return b && /^[a-z0-9_-]{1,16}$/.test(b.board); })
        .map(function (b) { return { board: b.board, label: typeof b.label === 'string' && b.label ? b.label.slice(0, 24) : b.board }; });
    }

    function openScoreboardModal(cart, returnToMarket) {
      var slug = cart && cart.slug ? cart.slug : '';
      var title = (cart && cart.title) || slug || 'Cart';
      openModal(title + ' - Global Scoreboard', function (body) {
        var topRow = h('div', 'ep-mkt-controls ep-mkt-lb-top');
        if (returnToMarket) {
          topRow.appendChild(btn('Back to Market', 'auth-btn', openMarketModal));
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
            names = {};
            boards.forEach(function (b) { names[b.board] = b.label; });
            if (boards.length && !names[board]) board = boards[0].board;
            if (boards.length < 2) return;
            var pick = h('label', 'ep-mkt-board-pick');
            pick.appendChild(h('span', '', 'Board'));
            var sel = h('select', 'ep-modal-input');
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
          var inBoard = h('input', 'ep-modal-input mono ep-mkt-board-in');
          inBoard.type = 'text';
          inBoard.maxLength = 16;
          inBoard.value = board;
          inBoard.placeholder = 'board (default: ' + defBoard + ')';
          inBoard.setAttribute('aria-label', 'Board');
          choice.appendChild(inBoard);
          choice.appendChild(btn('Load', 'auth-btn', function () {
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
          host.appendChild(h('p', 'ep-modal-text', 'Loading scores' + onBoard() + '...'));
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
              host.appendChild(h('p', 'ep-pub-err', (doc && doc.error) || 'Scoreboard unavailable for this cart (HTTP ' + r.status + ').'));
              return;
            }
            var entries = Array.isArray(doc.entries) ? doc.entries : [];
            if (!entries.length) {
              host.appendChild(h('p', 'ep-modal-text', 'No scores posted' + onBoard() + ' yet. Play this cart and press SELECT to submit!'));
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
            host.appendChild(h('p', 'ep-pub-err', 'Could not reach the leaderboard API.'));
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
    async function fetchCartSource(c) {
      var r = await fetchFn(apiBase + '/carts/' + encodeURIComponent(c.slug) + '/cart.ember', { method: 'GET', cache: 'no-store' });
      if (!r || !r.ok) return { ok: false, error: 'Could not download the cart source (HTTP ' + (r ? r.status : 0) + ').' };
      var bytes = new Uint8Array(await r.arrayBuffer());
      if (!bytes.length || bytes.length > MAX_SOURCE_BYTES) return { ok: false, error: 'The cart source is empty or larger than 1 MiB.' };
      if (typeof c.sha256 === 'string' && /^[0-9a-f]{64}$/.test(c.sha256)) {
        var got = await sha256Hex(bytes);
        if (got !== c.sha256) return { ok: false, error: 'The downloaded source failed its SHA-256 check; remix cancelled.' };
      }
      return { ok: true, text: new TextDecoder().decode(bytes) };
    }

    async function toggleStar(c) {
      if (!state.authenticated) return { ok: false, error: 'Sign in (SSO) to star carts.' };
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
          return { ok: false, error: (doc && doc.error) ? ('Star failed: ' + doc.error) : ('Star failed (HTTP ' + r.status + ').') };
        }
        c.starred_by_me = !!doc.starred;
        c.star_count = typeof doc.star_count === 'number' ? doc.star_count : c.star_count;
        return { ok: true };
      } catch (e2) {
        return { ok: false, error: 'Could not reach the Market to update your star.' };
      }
    }

    function openMarketModal(openOpts) {
      var focusSlug = (openOpts && typeof openOpts.focus === 'string' && isValidSlug(openOpts.focus)) ? openOpts.focus : '';
      openModal('Ember Cart Market', function (body, close) {
        var allCarts = [];
        var query = '';
        var filter = 'ALL';
        var author = '';
        var sortMode = 'default';
        var focusPending = !!focusSlug;

        var controls = h('div', 'ep-mkt-controls');
        var searchIn = h('input', 'ep-modal-input ep-mkt-search');
        searchIn.type = 'search';
        searchIn.placeholder = 'Search carts, authors, tags...';
        var filtSel = h('select', 'ep-modal-input ep-mkt-filter');
        ['ALL', 'OFFICIAL', 'COMMUNITY', 'STARRED'].concat(TAGS).forEach(function (opt) {
          var o = h('option', '', opt === 'ALL' ? 'All carts' : (opt === 'STARRED' ? 'Starred by me' : opt));
          o.value = opt;
          filtSel.appendChild(o);
        });
        var authorSel = h('select', 'ep-modal-input ep-mkt-filter ep-mkt-author-sel');
        authorSel.setAttribute('aria-label', 'Filter by author');
        var sortSel = h('select', 'ep-modal-input ep-mkt-filter ep-mkt-sort');
        sortSel.setAttribute('aria-label', 'Sort carts');
        [['default', 'Sort: featured'], ['stars', 'Sort: most starred'], ['installs', 'Sort: most installs'], ['title', 'Sort: title A-Z']].forEach(function (pair) {
          var o = h('option', '', pair[1]);
          o.value = pair[0];
          sortSel.appendChild(o);
        });
        controls.appendChild(searchIn);
        controls.appendChild(filtSel);
        controls.appendChild(authorSel);
        controls.appendChild(sortSel);
        var refBtn = btn('Refresh', 'auth-btn', function () { loadCatalog(); });
        controls.appendChild(refBtn);
        body.appendChild(controls);

        if (opts.marketHost) {
          // the name of a Market that came from a link stays on screen for as long as the window is open
          body.appendChild(h('p', 'ep-pub-hint', 'Market host: ' + opts.marketHost + ' (from the link; this is not the Ember Market)'));
        }
        var statusLine = h('p', 'ep-pub-hint', 'Loading catalog...');
        body.appendChild(statusLine);
        var noteLine = h('p', 'ep-pub-hint ep-mkt-note', '');
        noteLine.setAttribute('role', 'status');
        body.appendChild(noteLine);
        var listHost = h('div', 'ep-mkt-list');
        body.appendChild(listHost);

        function note(msg, ok) {
          noteLine.className = 'ep-mkt-note ' + (ok ? 'ep-pub-ok' : 'ep-pub-err');
          noteLine.textContent = msg || '';
        }

        function syncAuthorOptions() {
          authorSel.textContent = '';
          var allOpt = h('option', '', 'All authors');
          allOpt.value = '';
          authorSel.appendChild(allOpt);
          listMarketAuthors(allCarts).forEach(function (name) {
            var o = h('option', '', name);
            o.value = name;
            authorSel.appendChild(o);
          });
          if (author && listMarketAuthors(allCarts).map(function (n) { return n.toLowerCase(); }).indexOf(author.toLowerCase()) < 0) author = '';
          authorSel.value = author;
        }

        function setAuthorFilter(name) {
          author = name || '';
          authorSel.value = author;
          renderCards();
        }

        function showLinkField(card, link) {
          var old = card.querySelector('.ep-mkt-linkbox');
          if (old) old.remove();
          var box = h('input', 'ep-modal-input mono ep-mkt-linkbox');
          box.type = 'text';
          box.readOnly = true;
          box.value = link;
          box.setAttribute('aria-label', 'Link to copy');
          card.appendChild(box);
          try { box.focus(); box.select(); } catch (e) { /* ignore */ }
        }

        function renderCards() {
          listHost.textContent = '';
          var shown = sortMarketCatalog(filterMarketCatalog(allCarts, query, filter, author), sortMode);
          if (focusSlug) {
            var fi = -1;
            for (var k = 0; k < shown.length; k++) { if (shown[k].slug === focusSlug) { fi = k; break; } }
            if (fi > 0) shown.unshift(shown.splice(fi, 1)[0]);
          }
          statusLine.textContent = shown.length + ' cart' + (shown.length === 1 ? '' : 's') + ' shown';
          if (!shown.length) {
            listHost.appendChild(h('p', 'ep-modal-text', 'No matching carts found.'));
            return;
          }
          var focusEl = null;
          shown.forEach(function (c) {
            var isFocus = !!focusSlug && c.slug === focusSlug;
            var card = h('div', 'ep-mkt-card' + (isFocus ? ' ep-mkt-focus' : ''));
            if (isFocus) { card.setAttribute('data-focus', '1'); focusEl = card; }
            var top = h('div', 'ep-mkt-card-top');
            var titleWrap = h('div', 'ep-mkt-title-wrap');
            titleWrap.appendChild(h('strong', '', c.title || c.slug));
            titleWrap.appendChild(h('span', 'ep-pub-hint mono', ' v' + (c.version || '1.0.0') + ' by '));
            var authorName = c.author || 'Community';
            var authBtn = btn(authorName, 'ep-mkt-author-btn', function () { setAuthorFilter(authorName); });
            authBtn.title = 'Show only carts by ' + authorName;
            titleWrap.appendChild(authBtn);
            top.appendChild(titleWrap);

            var badges = h('div', 'ep-mkt-badges');
            badges.appendChild(h('span', 'ep-pub-status ' + (c.official ? 'ep-pub-status-active' : ''), c.official ? 'OFFICIAL' : 'COMMUNITY'));
            if (c.tag) badges.appendChild(h('span', 'ep-pub-status', c.tag));
            if (c.shell === 'plus') badges.appendChild(h('span', 'ep-pub-status ep-pub-status-plus', 'PLUS'));
            top.appendChild(badges);
            card.appendChild(top);

            if (c.summary) card.appendChild(h('p', 'ep-mkt-sum', c.summary));

            var foot = h('div', 'ep-mkt-foot');
            var stars = typeof c.star_count === 'number' ? c.star_count : 0;
            var metaTxt = c.slug + (typeof c.installs === 'number' ? (' | ' + c.installs + ' installs') : '') + ' | ' + stars + (stars === 1 ? ' star' : ' stars');
            foot.appendChild(h('span', 'ep-pub-hint mono', metaTxt));

            var acts = h('div', 'ep-pub-row-acts');
            if (onPlayMarketCart) {
              var playBtn = btn('Play / Install', 'share-primary auth-btn', async function () {
                playBtn.disabled = true;
                playBtn.textContent = 'Loading...';
                try {
                  var res = await onPlayMarketCart(c.slug, { shell: c.shell === 'plus' ? 'plus' : 'pocket', cart: c });
                  if (res && res.ok) {
                    onLog('Loaded market cart: ' + (c.title || c.slug), 'ok');
                    close();
                    return;
                  }
                  statusLine.textContent = (res && res.error) || 'Failed to install cart.';
                } catch (e) {
                  statusLine.textContent = 'Error installing cart.';
                }
                playBtn.disabled = false;
                playBtn.textContent = 'Play / Install';
              });
              acts.appendChild(playBtn);
            }
            if (state.online || state.authenticated) {
              var starBtn = btn((c.starred_by_me ? 'Starred' : 'Star') + ' (' + stars + ')', 'auth-btn ep-mkt-star' + (c.starred_by_me ? ' ep-mkt-star-on' : ''), async function () {
                starBtn.disabled = true;
                var res = await toggleStar(c);
                if (res.ok) note(c.starred_by_me ? ('Starred ' + (c.title || c.slug) + '.') : ('Removed your star from ' + (c.title || c.slug) + '.'), true);
                else note(res.error, false);
                if (res.ok && (sortMode === 'stars' || filter === 'STARRED')) renderCards();
                else {
                  var n = typeof c.star_count === 'number' ? c.star_count : 0;
                  starBtn.textContent = (c.starred_by_me ? 'Starred' : 'Star') + ' (' + n + ')';
                  starBtn.className = 'tb-btn auth-btn ep-mkt-star' + (c.starred_by_me ? ' ep-mkt-star-on' : '');
                  starBtn.setAttribute('aria-pressed', c.starred_by_me ? 'true' : 'false');
                  starBtn.disabled = false;
                }
              });
              starBtn.setAttribute('aria-pressed', c.starred_by_me ? 'true' : 'false');
              acts.appendChild(starBtn);
            }
            acts.appendChild(btn('Copy Link', 'auth-btn', async function () {
              var link = cartLinkFor(c.slug, 'market');
              if (!link) { note('Could not build a link for this cart.', false); return; }
              if (await copyText(link)) note('Copied link: ' + link, true);
              else { note('Copy failed; select the link below.', false); showLinkField(card, link); }
            }));
            acts.appendChild(btn('Copy Play Link', 'auth-btn', async function () {
              var link = cartLinkFor(c.slug, 'play');
              if (!link) { note('Could not build a link for this cart.', false); return; }
              if (await copyText(link)) note('Copied play link: ' + link, true);
              else { note('Copy failed; select the link below.', false); showLinkField(card, link); }
            }));
            if (onRemixCart) {
              var remixBtn = btn('Remix', 'auth-btn', async function () {
                remixBtn.disabled = true;
                remixBtn.textContent = 'Remixing...';
                try {
                  var src = await fetchCartSource(c);
                  if (!src.ok) { note(src.error, false); return; }
                  var text = CM() ? CM().buildRemixSource(src.text, { slug: c.slug, version: c.version, author: c.author }) : null;
                  if (!text) { note('This cart cannot be remixed.', false); return; }
                  var res = await onRemixCart({
                    slug: c.slug, version: c.version || '1.0.0', author: c.author || '', title: c.title || c.slug,
                    shell: c.shell === 'plus' ? 'plus' : 'pocket', source: text,
                  });
                  if (res && res.ok) {
                    onLog('Remixed ' + (c.title || c.slug) + ' into your carts.', 'ok');
                    close();
                    return;
                  }
                  note((res && res.error) || 'Remix failed.', false);
                } catch (e) {
                  note('Remix failed: could not reach the Market.', false);
                } finally {
                  remixBtn.disabled = false;
                  remixBtn.textContent = 'Remix';
                }
              });
              remixBtn.title = 'Copy this cart into an editable draft of your own';
              acts.appendChild(remixBtn);
            }
            acts.appendChild(btn('Scores', 'auth-btn', function () {
              openScoreboardModal(c, true);
            }));
            foot.appendChild(acts);
            card.appendChild(foot);
            listHost.appendChild(card);
          });
          if (focusEl && focusPending) {
            focusPending = false;
            try { if (typeof focusEl.scrollIntoView === 'function') focusEl.scrollIntoView({ block: 'nearest' }); } catch (e) { /* ignore */ }
          }
        }

        async function loadCatalog() {
          statusLine.textContent = 'Loading catalog...';
          listHost.textContent = '';
          try {
            var r = await fetchFn(apiBase + '/index.json', { method: 'GET', credentials: 'same-origin', cache: 'no-store' });
            if (!r.ok) {
              statusLine.textContent = 'Catalog unavailable (HTTP ' + r.status + ').';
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
            syncAuthorOptions();
            if (focusSlug) {
              var found = allCarts.some(function (c) { return c && c.slug === focusSlug && c.kind !== 'bootloader'; });
              if (!found) {
                note('Cart "' + focusSlug + '" was not found in the Market (it may have been removed or is awaiting review).', false);
                focusSlug = '';
              }
            }
            renderCards();
          } catch (e) {
            statusLine.textContent = 'Could not reach Cart Market catalog.';
          }
        }

        searchIn.addEventListener('input', function () { query = searchIn.value; renderCards(); });
        filtSel.addEventListener('change', function () { filter = filtSel.value; renderCards(); });
        authorSel.addEventListener('change', function () { author = authorSel.value; renderCards(); });
        sortSel.addEventListener('change', function () { sortMode = sortSel.value; renderCards(); });
        loadCatalog();
      });
    }

    function openLoginModal() {
      openModal('Sign In to Ember Market', function (body) {
        body.appendChild(h('p', 'ep-modal-text', 'Choose a Single Sign-On provider to publish carts and manage your releases.'));
        if (!state.providers.length) {
          body.appendChild(h('p', 'ep-pub-err', 'No SSO providers are configured on this server. You can still export Market Bundles offline from the Publish dialog.'));
          return;
        }
        var list = h('div', 'auth-provider-list');
        state.providers.forEach(function (p) {
          var b = btn('Continue with ' + p.name, 'share-primary auth-provider-btn', function () {
            startSsoLogin(p.id);
          });
          list.appendChild(b);
        });
        body.appendChild(list);
      });
    }

    function openMyCartsModal() {
      openModal('My Published Carts', function (body) {
        var pendingDeleteSlug = '';

        function renderList(carts, msgText, msgCls) {
          body.textContent = '';
          if (msgText) {
            body.appendChild(h('p', msgCls || 'ep-pub-ok', msgText));
          }
          if (!carts.length) {
            body.appendChild(h('p', 'ep-modal-text', 'You have not published any carts yet. Click Publish in the toolbar to share your first cart!'));
            return;
          }
          var tbl = h('table', 'ep-pub-table');
          var thead = h('thead');
          var trH = h('tr');
          ['Slug', 'Version', 'Status', 'Installs', 'Actions'].forEach(function (lbl) { trH.appendChild(h('th', '', lbl)); });
          thead.appendChild(trH);
          tbl.appendChild(thead);
          var tbody = h('tbody');
          carts.forEach(function (c) {
            var tr = h('tr');
            tr.appendChild(h('td', 'mono', c.slug));
            tr.appendChild(h('td', 'mono', c.version + ' (' + c.version_code + ')'));
            var tdSt = h('td', '');
            var stVal = c.status || 'active';
            tdSt.appendChild(h('span', 'ep-pub-status ep-pub-status-' + stVal, stVal));
            if (c.review_note) {
              tdSt.appendChild(h('div', 'ep-pub-note', 'Note: ' + c.review_note));
            } else if (stVal === 'pending') {
              tdSt.appendChild(h('div', 'ep-pub-note', 'Awaiting review'));
            }
            tr.appendChild(tdSt);
            tr.appendChild(h('td', 'mono', String(c.installs || 0)));
            var tdAct = h('td', 'ep-pub-row-acts');
            tdAct.appendChild(btn('Update', 'auth-btn', function () {
              openPublishModal(c);
            }));
            var canDel = (!c.official && c.kind !== 'bootloader') || (state.user && state.user.role === 'admin');
            if (canDel) {
              if (pendingDeleteSlug === c.slug) {
                tdAct.appendChild(btn('Confirm Delete', 'tb-danger auth-btn', async function () {
                  try {
                    var delRes = await fetchFn(apiBase + '/my-carts/' + encodeURIComponent(c.slug), {
                      method: 'DELETE',
                      credentials: 'same-origin',
                      headers: { 'X-CSRF-Token': state.csrfToken },
                    });
                    var delDoc = await delRes.json();
                    if (!delRes.ok || !delDoc.ok) {
                      pendingDeleteSlug = '';
                      renderList(state.myCarts, (delDoc && delDoc.error) || ('Delete failed (HTTP ' + delRes.status + ')'), 'ep-pub-err');
                      return;
                    }
                    pendingDeleteSlug = '';
                    await fetchMyCarts();
                    onPublished(null);
                    onLog('Removed ' + c.slug + ' from Ember Market.', 'ok');
                    renderList(state.myCarts, 'Removed ' + c.slug + ' from the market.', 'ep-pub-ok');
                  } catch (e) {
                    pendingDeleteSlug = '';
                    renderList(state.myCarts, 'Network error deleting cart.', 'ep-pub-err');
                  }
                }));
                tdAct.appendChild(btn('Cancel', 'auth-btn', function () {
                  pendingDeleteSlug = '';
                  renderList(state.myCarts);
                }));
              } else {
                tdAct.appendChild(btn('Delete', 'auth-btn', function () {
                  pendingDeleteSlug = c.slug;
                  renderList(state.myCarts);
                }));
              }
            }
            tr.appendChild(tdAct);
            tbody.appendChild(tr);
          });
          tbl.appendChild(tbody);
          body.appendChild(tbl);
        }

        body.appendChild(h('p', 'ep-modal-text', 'Loading your published carts...'));
        fetchFn(apiBase + '/my-carts', { method: 'GET', credentials: 'same-origin', cache: 'no-store' })
          .then(function (r) { return r.json().then(function (d) { return { ok: r.ok, data: d }; }); })
          .then(function (res) {
            if (!res.ok || !res.data || !res.data.ok) {
              body.textContent = '';
              body.appendChild(h('p', 'ep-pub-err', (res.data && res.data.error) || 'Failed to load carts.'));
              return;
            }
            state.myCarts = res.data.carts || [];
            renderList(state.myCarts);
          })
          .catch(function () {
            body.textContent = '';
            body.appendChild(h('p', 'ep-pub-err', 'Could not reach the market backend.'));
          });
      });
    }

    function downloadBundleJson(slug, payload) {
      var blob = new Blob([JSON.stringify(payload, null, 2) + '\n'], { type: 'application/json' });
      var url = URL.createObjectURL(blob);
      var a = document.createElement('a');
      a.href = url;
      a.download = slug + '-market.json';
      document.body.appendChild(a);
      a.click();
      a.remove();
      setTimeout(function () { URL.revokeObjectURL(url); }, 1000);
    }

    async function openPublishModal(prefill) {
      var proj = getProject ? getProject() : null;
      var meta = getCartMeta ? getCartMeta() : { id: 'my_cart', title: 'My Cart' };
      if (!proj || !EP.CartBundle) {
        onLog('Cannot publish: cart bundler unavailable.', 'err');
        return;
      }
      if (state.authenticated && !state.myCarts.length) {
        await fetchMyCarts();
      }
      var entryPath = proj.entry || (EP.CartFiles && EP.CartFiles.ENTRY) || (proj.files && Object.keys(proj.files)[0]) || 'cart.ember';
      var bundled = EP.CartBundle.bundle({ files: proj.files, entry: entryPath });
      var srcText = bundled.text || '';
      var srcBytes = enc ? enc.encode(srcText) : new Uint8Array(0);
      var srcSha = await sha256Hex(srcBytes);
      var hdrs = parseCartHeaders(srcText);
      var errCount = getErrCount();
      var initSlug = sanitizeSlug((prefill && prefill.slug) || hdrs.slug || meta.id || meta.title);
      var owned = (prefill && prefill.slug) ? prefill : findOwnedCart(initSlug);

      openModal('Publish Cart to Market', function (body, close) {
        if (!bundled.ok) {
          var firstErr = bundled.rows && bundled.rows.find(function (r) { return r && r.kind === 'import'; });
          var detail = firstErr ? (' (' + firstErr.path + ':' + firstErr.line + ': ' + firstErr.msg + ')') : '';
          body.appendChild(h('p', 'ep-pub-err', 'Bundling failed due to import errors' + detail + '. Fix imports before publishing.'));
          return;
        }
        if (errCount > 0) {
          body.appendChild(h('p', 'ep-pub-warn', 'Warning: this cart currently has ' + errCount + ' compiler error(s).'));
        }
        if (hasUnconditionalTickLbSubmit(srcText)) {
          body.appendChild(h('p', 'ep-pub-warn', 'Warning: unconditional lb_submit() inside @on_tick will trigger the market anti-spam pre-gate. Guard lb_submit() with an if (...) condition (e.g. on game over or button press).'));
        }
        if (setDevSandbox) {
          var sbLabel = h('label', 'ep-modal-choice');
          var sbChk = document.createElement('input');
          sbChk.type = 'checkbox';
          sbChk.checked = !!getDevSandbox();
          sbChk.addEventListener('change', function () {
            var on = setDevSandbox(sbChk.checked);
            onLog(on
              ? 'Local Scoreboard Sandbox ON: lb_* runs against offline demo scores for draft testing.'
              : 'Local Scoreboard Sandbox OFF: lb_* uses live market leaderboards.', 'ok');
          });
          sbLabel.appendChild(sbChk);
          sbLabel.appendChild(h('span', '', 'Local Scoreboard Sandbox (test lb_* on drafts offline)'));
          body.appendChild(sbLabel);
        }
        if (!state.online) {
          body.appendChild(h('p', 'ep-pub-hint', 'Market API is offline; you can export a signed-ready Market Bundle JSON locally.'));
        } else if (!state.authenticated && state.providers.length === 0) {
          body.appendChild(h('p', 'ep-pub-hint', 'This host is in read-only catalog mode (no SSO/KV storage configured). Export a Market Bundle to submit via PR or self-hosted server.'));
        }

        var metaBar = h('div', 'ep-pub-meta');
        metaBar.appendChild(h('span', '', 'Files: ' + bundled.included.length));
        metaBar.appendChild(h('span', '', 'Size: ' + srcBytes.length + ' B'));
        metaBar.appendChild(h('span', 'mono', 'SHA-256: ' + srcSha.slice(0, 16) + '...'));
        body.appendChild(metaBar);

        var form = h('form', 'ep-pub-form');
        form.setAttribute('novalidate', 'novalidate');

        function mkField(label, inputEl, hint) {
          var wrap = h('label', 'ep-pub-field');
          wrap.appendChild(h('span', 'ep-pub-label', label));
          wrap.appendChild(inputEl);
          if (hint) wrap.appendChild(h('small', 'ep-pub-hint', hint));
          return wrap;
        }

        var inSlug = h('input', 'ep-modal-input mono');
        inSlug.type = 'text';
        inSlug.maxLength = 32;
        inSlug.value = initSlug;

        var inTitle = h('input', 'ep-modal-input');
        inTitle.type = 'text';
        inTitle.maxLength = 32;
        inTitle.value = ((prefill && prefill.title) || hdrs.title || meta.title || 'My Cart').replace(/[^\x20-\x7e]/g, '').slice(0, 32);

        var inAuthor = h('input', 'ep-modal-input');
        inAuthor.type = 'text';
        inAuthor.maxLength = 20;
        inAuthor.value = ((state.user && state.user.handle) || (prefill && prefill.author) || hdrs.author || 'Author').replace(/[^\x20-\x7e]/g, '').slice(0, 20);

        var inTag = h('select', 'ep-modal-input');
        TAGS.forEach(function (t) {
          var o = h('option', '', t);
          o.value = t;
          inTag.appendChild(o);
        });
        var initTag = ((prefill && prefill.tag) || hdrs.tag || '').toUpperCase();
        if (initTag && TAGS.indexOf(initTag) >= 0) inTag.value = initTag;

        var inShell = h('select', 'ep-modal-input');
        [['', 'Auto (from @cart.shell)'], ['pocket', 'Ember Pocket'], ['plus', 'Ember Pocket Plus']].forEach(function (pair) {
          var o = h('option', '', pair[1]);
          o.value = pair[0];
          inShell.appendChild(o);
        });
        if (!hdrs.shell && prefill && (prefill.shell === 'pocket' || prefill.shell === 'plus')) {
          inShell.value = prefill.shell;
        }
        var shellHint = hdrs.shell
          ? ('Detected @cart.shell: ' + hdrs.shell)
          : 'Defaults to Ember Pocket (pocket)';

        var initVer = isValidSemver(hdrs.version) ? hdrs.version : '1.0.0';
        var initVCode = hdrs.version_code || parseVersionCode(initVer) || 10000;
        if (owned && owned.version_code >= initVCode) {
          var bumped = bumpSemver(owned.version, owned.version_code);
          initVer = bumped.version;
          initVCode = bumped.version_code;
        }

        var inVer = h('input', 'ep-modal-input mono');
        inVer.type = 'text';
        inVer.maxLength = 11;
        inVer.value = initVer;

        var inVCode = h('input', 'ep-modal-input mono');
        inVCode.type = 'number';
        inVCode.min = '1';
        inVCode.value = String(initVCode);
        inVer.addEventListener('input', function () {
          var vc = parseVersionCode(inVer.value.trim());
          if (vc > 0) inVCode.value = String(vc);
        });

        var ownedNote = h('p', 'ep-pub-hint', '');
        function refreshOwnedNote() {
          var hit = findOwnedCart(inSlug.value.trim());
          if (hit) {
            ownedNote.textContent = 'Updating existing cart "' + hit.slug + '" (published v' + hit.version + ', code ' + hit.version_code + ').';
            var curVc = parseInt(inVCode.value, 10) || 0;
            if (curVc <= hit.version_code) {
              var next = bumpSemver(hit.version, hit.version_code);
              inVer.value = next.version;
              inVCode.value = String(next.version_code);
            }
          } else {
            ownedNote.textContent = '';
          }
        }
        inSlug.addEventListener('input', refreshOwnedNote);
        refreshOwnedNote();

        var inSummary = h('input', 'ep-modal-input');
        inSummary.type = 'text';
        inSummary.maxLength = 140;
        inSummary.value = ((prefill && prefill.summary) || hdrs.summary || '').replace(/[^\x20-\x7e]/g, '').slice(0, 140);
        inSummary.placeholder = 'Short description (up to 140 ASCII chars)';

        var inChangelog = h('input', 'ep-modal-input');
        inChangelog.type = 'text';
        inChangelog.maxLength = 140;
        inChangelog.value = (hdrs.changelog || '').replace(/[^\x20-\x7e]/g, '').slice(0, 140);
        inChangelog.placeholder = 'What changed in this version?';

        var row1 = h('div', 'ep-pub-row');
        row1.appendChild(mkField('Slug', inSlug, 'lowercase a-z, 0-9, _ or -'));
        row1.appendChild(mkField('Title', inTitle, '1..32 ASCII chars'));
        form.appendChild(row1);
        form.appendChild(ownedNote);

        var row2 = h('div', 'ep-pub-row');
        row2.appendChild(mkField('Author', inAuthor, '1..20 ASCII chars'));
        row2.appendChild(mkField('Tag', inTag));
        form.appendChild(row2);

        var row3 = h('div', 'ep-pub-row');
        row3.appendChild(mkField('Version', inVer, 'MAJOR.MINOR.PATCH'));
        row3.appendChild(mkField('Version Code', inVCode, 'Must increase per release'));
        form.appendChild(row3);

        form.appendChild(mkField('Console shell', inShell, shellHint));
        form.appendChild(mkField('Summary', inSummary));
        form.appendChild(mkField('Changelog', inChangelog));

        // Optional 24x24 BMP icon upload OR 1-click capture from live console screen
        var iconState = { bytes: null, b64: '', sha: 'none' };
        var iconRow = h('div', 'ep-pub-icon-row');
        var iconFile = h('input', '');
        iconFile.type = 'file';
        iconFile.accept = '.bmp,image/bmp';
        var iconCanvas = h('canvas', 'ep-pub-icon-prev');
        iconCanvas.width = 24;
        iconCanvas.height = 24;
        iconCanvas.hidden = true;
        var iconMsg = h('span', 'ep-pub-hint', 'Optional 24x24 uncompressed BMP');
        async function applyIconBytes(u8, label, fromScreen) {
          var chk = validateBmp24x24(u8);
          if (!chk.ok) {
            iconState.bytes = null; iconState.b64 = ''; iconState.sha = 'none';
            iconCanvas.hidden = true;
            iconMsg.textContent = 'Error: ' + chk.error;
            return;
          }
          iconState.bytes = u8;
          iconState.b64 = bytesToBase64(u8);
          iconState.sha = await sha256Hex(u8);
          var off = renderBmpToCanvas(u8, chk, iconCanvas);
          iconCanvas.hidden = false;
          var note = iconNote(off, fromScreen ? livePaletteIsConsole() : true);
          iconMsg.textContent = label + ' (' + u8.length + ' B)' + (note ? '. Launcher preview: ' + note : '. Launcher preview: exact');
        }
        iconFile.addEventListener('change', function () {
          var f = iconFile.files && iconFile.files[0];
          if (!f) {
            iconState.bytes = null; iconState.b64 = ''; iconState.sha = 'none';
            iconCanvas.hidden = true;
            iconMsg.textContent = 'Optional 24x24 uncompressed BMP';
            return;
          }
          f.arrayBuffer().then(function (ab) {
            applyIconBytes(new Uint8Array(ab), '24x24 BMP valid');
          });
        });
        iconRow.appendChild(iconCanvas);
        iconRow.appendChild(iconFile);
        var liveCanvas = getScreenCanvas();
        if (liveCanvas) {
          iconRow.appendChild(btn('Capture Screen', 'auth-btn', function () {
            var bmp = captureCanvasToBmp24x24(getScreenCanvas());
            if (!bmp) {
              iconMsg.textContent = 'Error: could not capture console screen';
              return;
            }
            applyIconBytes(bmp, 'Captured 24x24 BMP', true);
          }));
        }
        iconRow.appendChild(iconMsg);
        form.appendChild(mkField('Cart Icon (24x24 BMP)', iconRow));

        var feedback = h('p', 'ep-pub-feedback', '');
        form.appendChild(feedback);

        function buildPayload() {
          var fields = {
            kind: 'game',
            slug: inSlug.value.trim(),
            title: inTitle.value.trim(),
            author: inAuthor.value.trim(),
            tag: inTag.value.trim().toUpperCase(),
            version: inVer.value.trim(),
            version_code: parseInt(inVCode.value, 10),
            min_runtime_version: (typeof hdrs.min_runtime_version === 'number' && hdrs.min_runtime_version > 0) ? hdrs.min_runtime_version : 10000,
            summary: inSummary.value.trim(),
            changelog: inChangelog.value.trim(),
            source: srcText,
            sha256: srcSha,
          };
          var chosenShell = inShell.value;
          if (chosenShell === 'pocket' || chosenShell === 'plus') {
            fields.shell = chosenShell;
          } else if (hdrs.shell === 'pocket' || hdrs.shell === 'plus') {
            fields.shell = hdrs.shell;
          }
          if (iconState.b64) {
            fields.icon_bmp_base64 = iconState.b64;
            fields.icon_sha256 = iconState.sha;
          }
          var err = validatePublishForm(fields, srcBytes.length, { isAdmin: !!(state.user && state.user.role === 'admin') });
          return { err: err, payload: fields };
        }

        var acts = h('div', 'pop-actions ep-pub-actions');

        if (state.online && state.authenticated) {
          var pubBtn = btn('Publish to Market', 'share-primary', async function () {
            var built = buildPayload();
            if (built.err) {
              feedback.className = 'ep-pub-err';
              feedback.textContent = built.err;
              return;
            }
            pubBtn.disabled = true;
            feedback.className = 'ep-pub-hint';
            feedback.textContent = 'Publishing to market...';
            try {
              var resp = await fetchFn(apiBase + '/carts', {
                method: 'POST',
                credentials: 'same-origin',
                headers: {
                  'Content-Type': 'application/json',
                  'X-CSRF-Token': state.csrfToken,
                },
                body: JSON.stringify(built.payload),
              });
              var doc = await resp.json();
              if (!resp.ok || !doc.ok) {
                feedback.className = 'ep-pub-err';
                feedback.textContent = (doc && doc.error) ? ('Publish failed: ' + doc.error) : ('HTTP ' + resp.status);
                pubBtn.disabled = false;
                return;
              }
              var isPending = doc.cart && doc.cart.status === 'pending';
              if (isPending) {
                feedback.className = 'ep-pub-warn';
                feedback.textContent = 'Submitted ' + doc.cart.slug + ' v' + doc.cart.version + ' for review! Track its status in My Carts.';
                onLog('Submitted ' + doc.cart.slug + ' v' + doc.cart.version + ' to Ember Market review queue.', 'ok');
              } else {
                feedback.className = 'ep-pub-ok';
                feedback.textContent = 'Published ' + doc.cart.slug + ' v' + doc.cart.version + '!';
                onLog('Published ' + doc.cart.slug + ' v' + doc.cart.version + ' to Ember Market.', 'ok');
              }
              await fetchMyCarts();
              onPublished(doc.cart);
              setTimeout(close, isPending ? 1800 : 900);
            } catch (e) {
              feedback.className = 'ep-pub-err';
              feedback.textContent = 'Network error while publishing. You can export the Market Bundle offline.';
              pubBtn.disabled = false;
            }
          });
          acts.appendChild(pubBtn);
        } else if (state.online && state.providers.length > 0) {
          acts.appendChild(btn('Sign In (SSO) to Publish', 'share-primary', function () {
            openLoginModal();
          }));
        }

        acts.appendChild(btn('Export Market Bundle', '', function () {
          var built = buildPayload();
          if (built.err) {
            feedback.className = 'ep-pub-err';
            feedback.textContent = built.err;
            return;
          }
          downloadBundleJson(built.payload.slug, built.payload);
          feedback.className = 'ep-pub-ok';
          feedback.textContent = 'Exported ' + built.payload.slug + '-market.json for offline upload/signing.';
        }));

        acts.appendChild(btn('Cancel', '', close));
        form.appendChild(acts);
        body.appendChild(form);
      });
    }

    if (publishBtn) {
      publishBtn.addEventListener('click', function () { openPublishModal(); });
    }

    consumeAuthErrorParam();
    var authReady = refreshAuth();

    return {
      ready: authReady,
      refreshAuth: refreshAuth,
      openMarketModal: openMarketModal,
      openScoreboardModal: openScoreboardModal,
      openLoginModal: openLoginModal,
      openPublishModal: openPublishModal,
      openMyCartsModal: openMyCartsModal,
      getState: function () { return Object.assign({}, state); },
    };
  }

  var api = {
    create: create,
    isValidSlug: isValidSlug,
    sanitizeSlug: sanitizeSlug,
    isValidSemver: isValidSemver,
    parseVersionCode: parseVersionCode,
    bumpSemver: bumpSemver,
    encodeBmp24x24: encodeBmp24x24,
    isPrintableAscii: isPrintableAscii,
    isValidTag: isValidTag,
    parseCartHeaders: parseCartHeaders,
    safeReturnTo: safeReturnTo,
    validateBmp24x24: validateBmp24x24,
    nearestConsoleColour: nearestConsoleColour,
    launcherIconInPlace: launcherIconInPlace,
    iconNote: iconNote,
    validatePublishForm: validatePublishForm,
    hasUnconditionalTickLbSubmit: hasUnconditionalTickLbSubmit,
    filterMarketCatalog: filterMarketCatalog,
    sortMarketCatalog: sortMarketCatalog,
    listMarketAuthors: listMarketAuthors,
    sha256Hex: sha256Hex,
  };

  EP.AuthPublishUi = api;
  if (typeof module === 'object' && module && module.exports) module.exports = api;
})();
