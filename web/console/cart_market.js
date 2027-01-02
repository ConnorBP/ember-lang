/* EP.CartMarket: Browser Cart Market client and bootloader self-update bridge.
 * Pure 7-bit ASCII, dual-exported for browser (window.EP.CartMarket) and Node CommonJS tests.
 * Uses WASM _ec_market_* exports for deterministic SHA-256, Ed25519, and dry-run compile checks. */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};
  var Bundle = typeof module === 'object' && module && module.exports ? require('./cart_bundle.js') : EP.CartBundle;

  var OFFICIAL_PUBKEY_HEX = '2ed6aa1a25f9c56eac83ff62da85bc542d291921929f669b0768525bedd31a56';
  var MAX_SOURCE_BYTES = 1048576;
  var MAX_ICON_BYTES = 262144;
  var MAX_INDEX_BYTES = 524288;
  var MAX_LB_BYTES = 65536;
  var LB_MIN_SCORE = -2000000000;
  var LB_MAX_SCORE = 2000000000;

  var ERR_NETWORK = 1;
  var ERR_BAD_JSON = 2;
  var ERR_STORAGE = 8;

  var enc = new TextEncoder();
  var dec = new TextDecoder();

  function isValidSlug(slug) {
    return typeof slug === 'string' && /^[a-z][a-z0-9_-]{0,31}$/.test(slug);
  }

  function isValidLeaderboardSlug(slug) {
    return isValidSlug(slug) && slug !== 'launcher' && slug !== 'bootloader';
  }

  function normalizePlayerTag(raw) {
    if (typeof raw !== 'string' || raw.length < 3 || raw.length > 8) return null;
    var up = raw.toUpperCase();
    return /^[A-Z0-9_-]{3,8}$/.test(up) ? up : null;
  }

  function isValidBoard(board) {
    return typeof board === 'string' && /^[a-z0-9_-]{1,16}$/.test(board);
  }

  function parseShellHeader(src) {
    if (typeof src !== 'string') return '';
    var lines = src.split(/\r?\n/, 32);
    for (var i = 0; i < lines.length; i++) {
      var m = /^\s*\/\/\s*@cart\.shell\s*:\s*(.+?)\s*$/.exec(lines[i].slice(0, 200));   // as the Market reads it (tools/market/rules.cjs)
      if (!m) continue;
      var val = m[1].trim().toLowerCase();
      if (val === 'pocket' || val === 'plus') return val;
    }
    return '';
  }

  function normalizeShell(raw, src) {
    if (raw === 'plus' || raw === 'pocket') return raw;
    return parseShellHeader(src) || 'pocket';
  }

  // The board a cart's scoreboard is shown on when the viewer opens it without a board name. Most carts use "main";
  // Ember Pinball moved to "table2" with its real table model (the old "main" board stays in the data, unused).
  var DEFAULT_BOARDS = { ember_pinball: 'table2' };
  function defaultBoardFor(slug) {
    return Object.prototype.hasOwnProperty.call(DEFAULT_BOARDS, slug) ? DEFAULT_BOARDS[slug] : 'main';
  }

  // A value of a scoreboard in the words of its game. `show` comes from the table of boards (tools/market/board_table.cjs, with the answer of the server):
  //   { as: 'time', per_second: 60 }                                                     4457 -> 1:14.28
  //   { as: 'steps', step: 100000, word: 'WON', last: 5, last_word: 'KING', digits: 5 }  304120 -> 3 WON 04120, 506355 -> KING 06355
  // Anything else (no display, one this page does not know, a value that does not fit) is the bare number.
  function scoreWords(score, show) {
    var v = Number(score), s = show && typeof show === 'object' ? show : {};
    var bare = String(score === undefined || score === null ? 0 : score);
    if (!Number.isInteger(v) || v < 0) return bare;
    function pad(n, len) { var t = String(n); while (t.length < len) t = '0' + t; return t; }
    if (s.as === 'time' && Number.isInteger(s.per_second) && s.per_second > 0) {
      var secs = Math.floor(v / s.per_second);
      return Math.floor(secs / 60) + ':' + pad(secs % 60, 2) + '.' + pad(Math.floor((v % s.per_second) * 100 / s.per_second), 2);
    }
    if (s.as === 'steps' && Number.isInteger(s.step) && s.step > 1 && Number.isInteger(s.last) && Number.isInteger(s.digits) && s.digits > 0 && s.digits < 10) {
      var n = Math.floor(v / s.step);
      return (n >= s.last ? String(s.last_word || '').slice(0, 12) : n + ' ' + String(s.word || '').slice(0, 12)) + ' ' + pad(v % s.step, s.digits);
    }
    return bare;
  }

  function sanitizeCartId(slug) {
    var s = String(slug || '').toLowerCase().replace(/-/g, '_').replace(/[^a-z0-9_]/g, '');
    if (!s) return 'cart';
    if (!/^[a-z]/.test(s)) s = 'c' + s;
    return s.slice(0, 32);
  }

  function isValidHex(str, byteLen) {
    return typeof str === 'string' && str.length === byteLen * 2 && /^[0-9a-f]+$/.test(str);
  }

  function hexToBytes(hex) {
    var out = new Uint8Array(hex.length / 2);
    for (var i = 0; i < out.length; i++) {
      out[i] = parseInt(hex.slice(i * 2, i * 2 + 2), 16);
    }
    return out;
  }

  function bytesToBase64(u8) {
    if (typeof Buffer !== 'undefined' && typeof Buffer.from === 'function') {
      return Buffer.from(u8).toString('base64');
    }
    var s = '';
    for (var i = 0; i < u8.length; i++) s += String.fromCharCode(u8[i]);
    return btoa(s);
  }

  function base64ToBytes(b64) {
    if (!b64 || typeof b64 !== 'string') return null;
    try {
      if (typeof Buffer !== 'undefined' && typeof Buffer.from === 'function') {
        return new Uint8Array(Buffer.from(b64, 'base64'));
      }
      var bin = atob(b64);
      var out = new Uint8Array(bin.length);
      for (var i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
      return out;
    } catch (e) {
      return null;
    }
  }

  // A path on the page's own origin: one leading slash, then plain path characters only. A browser drops tabs and line
  // breaks from an address and reads a backslash as a slash, so "/<tab>/host" or "/\host" would name another host.
  function isPlainPath(raw) {
    return /^\/(?!\/)[A-Za-z0-9._~\/-]*$/.test(raw);
  }

  function isAllowedMarketUrl(raw) {
    if (typeof raw !== 'string' || !raw.length || raw.length > 512) return false;
    if (raw.indexOf('..') >= 0 || raw.indexOf('\0') >= 0) return false;
    if (raw.charAt(0) === '/') return isPlainPath(raw);
    try {
      var u = new URL(raw);
      if (u.protocol === 'https:') return true;
      if (u.protocol === 'http:') {
        var h = u.hostname;
        return h === '127.0.0.1' || h === 'localhost' || h === '[::1]' || h === '::1';
      }
      return false;
    } catch (e) {
      return false;
    }
  }

  function isLoopbackHost(h) {
    return h === '127.0.0.1' || h === 'localhost' || h === '[::1]' || h === '::1';
  }

  // The origin of a Location-like object: loc.origin, or protocol + host.
  function locOrigin(loc) {
    if (!loc) return '';
    if (loc.origin && loc.origin !== 'null') return String(loc.origin);
    return (loc.protocol || '') + '//' + (loc.host || '');
  }

  // A market address that comes from a link (?market=) is trusted without a question only when it is this page's own
  // origin, a path on it, or the visitor's own machine. Any other host must be confirmed by the visitor first.
  function isOwnOrLoopbackMarket(raw, loc) {
    if (raw.charAt(0) === '/') return isPlainPath(raw);
    try {
      var u = new URL(raw);
      if (isLoopbackHost(u.hostname)) return true;
      return u.origin === locOrigin(loc);
    } catch (e) {
      return false;
    }
  }

  var foreignDecisions = {};   // market address -> the visitor's answer, so the question is asked once per page load

  // The host of a ?market= link that needs the visitor's answer first ('' when there is none: no link, an own or loopback
  // address, or an address that is not allowed at all).
  function foreignMarketHost(loc) {
    if (!loc || (loc.protocol !== 'http:' && loc.protocol !== 'https:')) return '';
    try {
      var qm = new URLSearchParams(loc.search || '').get('market');
      if (!qm || !isAllowedMarketUrl(qm)) return '';
      var base = qm.replace(/\/+$/, '');
      if (isOwnOrLoopbackMarket(base, loc)) return '';
      return new URL(base).host;
    } catch (e) {
      return '';
    }
  }

  // explicitUrl: an address the embedding code chose (kept as it was). A ?market= link in loc.search: own origin and
  // loopback pass; any other https host passes only if confirmForeign(host, address) returns true (asked once, never
  // stored); otherwise the page's own market is used.
  function resolveBaseUrl(explicitUrl, loc, confirmForeign) {
    if (explicitUrl) {
      if (!isAllowedMarketUrl(explicitUrl)) return null;
      return explicitUrl.replace(/\/+$/, '');
    }
    if (loc && (loc.protocol === 'http:' || loc.protocol === 'https:')) {
      try {
        var q = new URLSearchParams(loc.search || '');
        var qm = q.get('market');
        if (qm) {
          if (!isAllowedMarketUrl(qm)) return null;
          var base = qm.replace(/\/+$/, '');
          if (isOwnOrLoopbackMarket(base, loc)) return base;
          if (typeof confirmForeign !== 'function') return '/api/v1';
          if (!Object.prototype.hasOwnProperty.call(foreignDecisions, base)) {
            var host = '';
            try { host = new URL(base).host; } catch (e2) { host = base; }
            foreignDecisions[base] = !!confirmForeign(host, base);
          }
          return foreignDecisions[base] ? base : '/api/v1';
        }
      } catch (e) { /* ignore */ }
      return '/api/v1';
    }
    return null;
  }

  // ---- Shareable deep links (pure) --------------------------------------------------------------------------------
  // ?market_cart=<slug> opens the Market Browser focused on that cart; ?cart=<slug> plays the installed (or market) cart.
  // A slug that is not a valid market slug is dropped, never passed on.
  function parseDeepLink(search) {
    var out = { marketCart: '', cart: '' };
    if (typeof search !== 'string' || !search.length || search.length > 2048) return out;
    var q;
    try { q = new URLSearchParams(search); } catch (e) { return out; }
    var mc = q.get('market_cart');
    var pc = q.get('cart');
    if (isValidSlug(mc)) out.marketCart = mc;
    if (isValidSlug(pc)) out.cart = pc;
    return out;
  }

  // kind 'market' (default): ?market_cart=<slug>; kind 'play': ?cart=<slug>. loc: a Location-like { origin | protocol+host, pathname, search }.
  // A valid ?market=<url> override of the page is carried along so the link reaches the same market. Returns '' for a bad slug.
  function buildCartLink(loc, slug, kind) {
    if (!isValidSlug(slug) || !loc) return '';
    var origin = loc.origin && loc.origin !== 'null' ? loc.origin : ((loc.protocol || 'https:') + '//' + (loc.host || ''));
    var pathname = typeof loc.pathname === 'string' && loc.pathname.charAt(0) === '/' ? loc.pathname : '/';
    var key = kind === 'play' ? 'cart' : 'market_cart';
    var link = origin + pathname + '?' + key + '=' + encodeURIComponent(slug);
    try {
      var qm = new URLSearchParams(loc.search || '').get('market');
      // only an address that needs no question is carried along: a link never passes on a foreign host
      if (qm && isAllowedMarketUrl(qm) && isOwnOrLoopbackMarket(qm.replace(/\/+$/, ''), loc)) link += '&market=' + encodeURIComponent(qm);
    } catch (e) { /* ignore */ }
    return link;
  }

  // ---- Remix / Fork (pure) ------------------------------------------------------------------------------------------
  function cleanHeaderText(raw, maxLen, fallback) {
    var t = String(raw == null ? '' : raw).replace(/[^\x20-\x7e]+/g, ' ').replace(/\s+/g, ' ').trim().slice(0, maxLen).trim();
    return t || fallback;
  }

  // The first line of a remixed cart: // remix of <slug>@<version> by <author>
  function remixHeader(meta) {
    var m = meta || {};
    var slug = isValidSlug(m.slug) ? m.slug : 'unknown';
    var ver = String(m.version == null ? '' : m.version).replace(/[^0-9A-Za-z.+-]/g, '').slice(0, 24) || '0.0.0';
    var author = cleanHeaderText(m.author, 40, 'unknown');
    return '// remix of ' + slug + '@' + ver + ' by ' + author;
  }

  // The editable draft text of a remix: the header line, then the published source unchanged. null when the source is empty or too big.
  function buildRemixSource(src, meta) {
    if (typeof src !== 'string') return null;
    var body = src.charCodeAt(0) === 0xfeff ? src.slice(1) : src;
    if (!body.length || body.length > MAX_SOURCE_BYTES) return null;
    body = Bundle.unslim(body);                          // the lines go in again as their author wrote them (the header line would change what the slim text says of itself)
    var nl = body.indexOf('\r\n') >= 0 ? '\r\n' : '\n';
    return remixHeader(meta) + nl + body;
  }

  function packCStringArgs(M, list) {
    var encoded = [];
    var total = 0;
    for (var i = 0; i < list.length; i++) {
      var u8 = enc.encode(String(list[i] == null ? '' : list[i]));
      encoded.push(u8);
      total += u8.length + 1;
    }
    var base = M._ec_market_buffer(total);
    if (!base) return null;
    var ptrs = [];
    var off = 0;
    for (var j = 0; j < encoded.length; j++) {
      M.HEAPU8.set(encoded[j], base + off);
      M.HEAPU8[base + off + encoded[j].length] = 0;
      ptrs.push(base + off);
      off += encoded[j].length + 1;
    }
    return ptrs;
  }

  // SHA-256 of a byte array as 64 lower case hex digits (synchronous: the check of an installed record runs while the page starts, before any await).
  var SHA_K = null;
  function sha256Hex(u8) {
    if (!SHA_K) {
      SHA_K = [];
      var cand = 2;
      while (SHA_K.length < 64) {
        var prime = true;
        for (var d = 2; d * d <= cand; d++) if (cand % d === 0) { prime = false; break; }
        if (prime) SHA_K.push(Math.floor((Math.pow(cand, 1 / 3) % 1) * 4294967296) >>> 0);
        cand++;
      }
    }
    var H = [], c = 2, n = 0;
    while (n < 8) {
      var pr = true;
      for (var e = 2; e * e <= c; e++) if (c % e === 0) { pr = false; break; }
      if (pr) { H.push(Math.floor((Math.sqrt(c) % 1) * 4294967296) >>> 0); n++; }
      c++;
    }
    var len = u8.length, total = ((len + 9 + 63) >> 6) << 6;
    var m = new Uint8Array(total);
    m.set(u8);
    m[len] = 0x80;
    var bits = len * 8;
    m[total - 4] = (bits >>> 24) & 255; m[total - 3] = (bits >>> 16) & 255; m[total - 2] = (bits >>> 8) & 255; m[total - 1] = bits & 255;
    m[total - 5] = Math.floor(len / 536870912) & 255;
    var w = new Array(64);
    function rotr(x, k) { return (x >>> k) | (x << (32 - k)); }
    for (var off = 0; off < total; off += 64) {
      for (var i = 0; i < 16; i++) w[i] = ((m[off + 4 * i] << 24) | (m[off + 4 * i + 1] << 16) | (m[off + 4 * i + 2] << 8) | m[off + 4 * i + 3]) >>> 0;
      for (i = 16; i < 64; i++) {
        var s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >>> 3);
        var s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >>> 10);
        w[i] = (w[i - 16] + s0 + w[i - 7] + s1) >>> 0;
      }
      var a = H[0], b = H[1], cc = H[2], dd = H[3], ee = H[4], f = H[5], g = H[6], h = H[7];
      for (i = 0; i < 64; i++) {
        var S1 = rotr(ee, 6) ^ rotr(ee, 11) ^ rotr(ee, 25);
        var ch = (ee & f) ^ (~ee & g);
        var t1 = (h + S1 + ch + SHA_K[i] + w[i]) >>> 0;
        var S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        var mj = (a & b) ^ (a & cc) ^ (b & cc);
        var t2 = (S0 + mj) >>> 0;
        h = g; g = f; f = ee; ee = (dd + t1) >>> 0; dd = cc; cc = b; b = a; a = (t1 + t2) >>> 0;
      }
      H[0] = (H[0] + a) >>> 0; H[1] = (H[1] + b) >>> 0; H[2] = (H[2] + cc) >>> 0; H[3] = (H[3] + dd) >>> 0;
      H[4] = (H[4] + ee) >>> 0; H[5] = (H[5] + f) >>> 0; H[6] = (H[6] + g) >>> 0; H[7] = (H[7] + h) >>> 0;
    }
    var out = '';
    for (var k = 0; k < 8; k++) out += ('00000000' + H[k].toString(16)).slice(-8);
    return out;
  }

  function upsertCartInCore(M, slug, title, srcText, versionCode, iconBytes) {
    if (!M || typeof M._ec_catalog_upsert_cart !== 'function') return false;
    var nameU8 = enc.encode(slug);
    var titleU8 = enc.encode(title || slug);
    var srcU8 = enc.encode(srcText);
    var iconLen = iconBytes ? iconBytes.length : 0;
    var total = nameU8.length + 1 + titleU8.length + 1 + srcU8.length + 1 + iconLen;
    var base = M._ec_market_buffer(total);
    if (!base) return false;
    var off = 0;
    var namePtr = base + off;
    M.HEAPU8.set(nameU8, namePtr);
    M.HEAPU8[namePtr + nameU8.length] = 0;
    off += nameU8.length + 1;

    var titlePtr = base + off;
    M.HEAPU8.set(titleU8, titlePtr);
    M.HEAPU8[titlePtr + titleU8.length] = 0;
    off += titleU8.length + 1;

    var srcPtr = base + off;
    M.HEAPU8.set(srcU8, srcPtr);
    M.HEAPU8[srcPtr + srcU8.length] = 0;
    off += srcU8.length + 1;

    var iconPtr = 0;
    if (iconLen > 0) {
      iconPtr = base + off;
      M.HEAPU8.set(iconBytes, iconPtr);
    }
    return M._ec_catalog_upsert_cart(namePtr, titlePtr, srcPtr, srcU8.length, versionCode | 0, iconPtr, iconLen) === 1;
  }

  // size: how long it will be, where the list says so (a packed answer has no length, or the packed one's); onProgress(per cent up to 75, bytes)
  async function fetchBounded(fetchFn, url, maxBytes, onProgress, size) {
    var resp = await fetchFn(url, { method: 'GET', cache: 'no-store' });
    if (!resp || !resp.ok) {
      var err = new Error('HTTP ' + (resp ? resp.status : 0));
      err.code = ERR_NETWORK;
      throw err;
    }
    var cl = 0;
    if (resp.headers && typeof resp.headers.get === 'function') {
      var clStr = resp.headers.get('content-length');
      if (clStr) cl = parseInt(clStr, 10) || 0;
      if (cl > maxBytes) {
        var eBig = new Error('payload too large');
        eBig.code = ERR_NETWORK;
        throw eBig;
      }
    }
    if (resp.body && typeof resp.body.getReader === 'function') {
      var reader = resp.body.getReader();
      var chunks = [];
      var total = 0;
      while (true) {
        var step = await reader.read();
        if (step.done) break;
        var val = step.value;
        total += val.byteLength;
        if (total > maxBytes) {
          try { await reader.cancel(); } catch (e) { /* ignore */ }
          var eOver = new Error('stream exceeds max bytes');
          eOver.code = ERR_NETWORK;
          throw eOver;
        }
        chunks.push(val);
        if (onProgress && (size > 0 || cl > 0)) {
          onProgress(Math.min(75, Math.floor((total * 75) / (size > 0 ? size : cl))), total);
        }
      }
      var merged = new Uint8Array(total);
      var pos = 0;
      for (var i = 0; i < chunks.length; i++) {
        merged.set(chunks[i], pos);
        pos += chunks[i].byteLength;
      }
      return merged;
    }
    var ab = await resp.arrayBuffer();
    if (ab.byteLength > maxBytes) {
      var eLen = new Error('response exceeds max bytes');
      eLen.code = ERR_NETWORK;
      throw eLen;
    }
    return new Uint8Array(ab);
  }

  function create(opts) {
    var M = opts.M;
    var store = opts.store;
    var ns = opts.ns || 'ember-pocket:v1:';
    var fetchFn = opts.fetchFn || (typeof fetch === 'function' ? fetch.bind(globalThis) : null);
    var baseUrl = resolveBaseUrl(opts.baseUrl, opts.location || (typeof location !== 'undefined' ? location : null), opts.confirmForeignMarket);
    var onInstallCart = typeof opts.onInstallCart === 'function' ? opts.onInstallCart : null;
    var onInstallBootloader = typeof opts.onInstallBootloader === 'function' ? opts.onInstallBootloader : null;
    var onCatalogReady = typeof opts.onCatalogReady === 'function' ? opts.onCatalogReady : null;
    var onBytes = typeof opts.onBytes === 'function' ? opts.onBytes : null;          // (slug, bytes, size): a game is arriving
    var onLog = typeof opts.onLog === 'function' ? opts.onLog : function () {};

    var K_MCARTS = ns + 'mcarts';
    var K_BOOT_OVR = ns + 'bootloader:override';
    var K_BOOT_WATCHDOG = ns + 'bootloader:booting';

    var busy = false;
    var lbBusy = false;
    var lbEpoch = 0;
    var devSandbox = false;
    // what is known of a board ({ best, show }, and of a game that names its boards itself also min, max and closed: board_words.js), or null: the practice
    // scoreboard is the same way round as the real one and takes what the real one would take
    var boardFacts = typeof opts.boardFacts === 'function' ? opts.boardFacts : function () { return null; };
    var sandboxBoards = {};
    var entriesCache = [];
    var enabled = false;

    if (M && typeof M._ec_market_reset === 'function') {
      M._ec_market_reset();
      if (opts.devPubkeyHex && isValidHex(opts.devPubkeyHex, 32) && typeof M._ec_market_set_dev_pubkey === 'function') {
        var pubU8 = hexToBytes(opts.devPubkeyHex);
        var p = M._ec_market_buffer(32);
        if (p) {
          M.HEAPU8.set(pubU8, p);
          M._ec_market_set_dev_pubkey(p);
        }
      }
      if (baseUrl && fetchFn) {
        M._ec_market_set_enabled(1);
        enabled = true;
      } else {
        M._ec_market_set_enabled(0);
      }
    }
    if (M && typeof M._ec_lb_reset === 'function') {
      M._ec_lb_reset();
      if (typeof M._ec_lb_set_enabled === 'function') {
        M._ec_lb_set_enabled(enabled ? 1 : 0);
      }
    }

    function readInstalledMap() {
      if (!store) return {};
      var raw = store.get(K_MCARTS);
      if (!raw) return {};
      try {
        var obj = JSON.parse(raw);
        return (obj && typeof obj === 'object') ? obj : {};
      } catch (e) {
        return {};
      }
    }

    function writeInstalledMap(map) {
      if (!store) return false;
      try {
        store.set(K_MCARTS, JSON.stringify(map));
        return !store.durable || store.durable(K_MCARTS);
      } catch (e) {
        return false;
      }
    }

    function getBootloaderOverride() {
      if (!store) return null;
      if (store.get(K_BOOT_WATCHDOG) === '1') {
        quarantineBootloaderOverride('previous bootloader override did not finish booting');
        return null;
      }
      var raw = store.get(K_BOOT_OVR);
      if (!raw) return null;
      try {
        var o = JSON.parse(raw);
        if (o && typeof o.src === 'string' && o.src.length > 0 && typeof o.version_code === 'number' && o.version_code > 0) {
          return o;
        }
      } catch (e) { /* corrupt */ }
      quarantineBootloaderOverride('corrupt bootloader override');
      return null;
    }

    function armBootloaderWatchdog() {
      if (store) store.set(K_BOOT_WATCHDOG, '1');
    }

    function clearBootloaderWatchdog() {
      if (store) store.del(K_BOOT_WATCHDOG);
    }

    function quarantineBootloaderOverride(reason) {
      if (store) {
        store.del(K_BOOT_OVR);
        store.del(K_BOOT_WATCHDOG);
      }
      if (M && typeof M._ec_set_bootloader_version_code === 'function') {
        M._ec_set_bootloader_version_code(120);
      }
      onLog('bootloader fallback: ' + (reason || 'override quarantined') + '; running built-in launcher', 'warn');
    }

    // What an official record keeps of the entry it came from, so that every start can check both signatures again over what is stored (checkRecord).
    function recordProofOf(rec, entry) {
      rec.proof = { pubkey: entry.pubkey || '', signature: entry.signature || '', min_runtime_version: (entry.min_runtime_version | 0) || 10000, icon_sha256: entry.icon_sha256 || 'none' };
      rec.words = { title: entry.title || '', author: entry.author || '', tag: entry.tag || '', summary: entry.summary || '', changelog: entry.changelog || '', shell: entry.shell === 'plus' ? 'plus' : 'pocket' };
    }

    // The record of an installed game proves itself each time it is read: the first signature over the stored source (its hash is computed here, not taken from the
    // record) and, when the record keeps one, the second signature over its words. Returns { official, words }. Uses two temporary entries of the console, so it runs
    // only while the catalog is empty (the start); anything else is not proven.
    var verdicts = {};   // slug -> what checkRecord (or the install) found for the record as it was then; an export uses it only while the record is still that one
    function recordKey(rec) {
      return [rec.sha256, rec.version, rec.version_code, JSON.stringify(rec.proof || null), rec.meta_signature || '', JSON.stringify(rec.words || null)].join('|');
    }
    function checkRecord(rec) {
      var out = { official: false, words: false };
      if (!rec || !rec.official || !M || entriesCache.length) return out;
      if (typeof M._ec_market_add_entry !== 'function' || typeof M._ec_market_entry_official !== 'function' || typeof M._ec_market_clear_entries !== 'function') return out;
      var pr = rec.proof, wd = rec.words;
      if (!pr || typeof pr !== 'object' || typeof rec.src !== 'string' || !isValidHex(rec.sha256, 32)) return out;
      if (typeof pr.pubkey !== 'string' || typeof pr.signature !== 'string' || !isValidSlug(rec.slug)) return out;
      try {
        var bytes = enc.encode(rec.src);
        if (sha256Hex(bytes) !== rec.sha256) return out;
        var icon = typeof pr.icon_sha256 === 'string' && pr.icon_sha256 ? pr.icon_sha256 : 'none';
        var one = function () {
          var ptrs = packCStringArgs(M, [rec.slug, (wd && wd.title) || rec.slug, (wd && wd.author) || '', (wd && wd.tag) || 'GAME', rec.version || '1.0.0', rec.sha256, icon, pr.pubkey, pr.signature]);
          if (!ptrs) return -1;
          return M._ec_market_add_entry(0, ptrs[0], ptrs[1], ptrs[2], ptrs[3], ptrs[4], (rec.version_code | 0), (pr.min_runtime_version | 0) || 10000, bytes.length, ptrs[5], ptrs[6], ptrs[7], ptrs[8]);
        };
        var i1 = one();
        if (i1 >= 0 && M._ec_market_entry_official(i1) === 1) {
          out.official = true;
          if (rec.meta_signature && wd && typeof M._ec_market_set_entry_words === 'function') {
            var i2 = one();
            var wp = i2 >= 0 ? packCStringArgs(M, [wd.title, wd.author, wd.tag, wd.summary, wd.changelog, wd.shell === 'plus' ? 'plus' : 'pocket', rec.meta_signature]) : null;
            if (wp) out.words = M._ec_market_set_entry_words(i2, wp[0], wp[1], wp[2], wp[3], wp[4], wp[5], wp[6]) === 1;
          }
        }
      } catch (e) { out.official = false; out.words = false; }
      M._ec_market_clear_entries();
      return out;
    }

    function restoreInstalled() {
      var map = readInstalledMap();
      var slugs = Object.keys(map);
      var restored = [];
      for (var i = 0; i < slugs.length; i++) {
        var rec = map[slugs[i]];
        if (!rec || !isValidSlug(rec.slug) || typeof rec.src !== 'string' || !rec.src.length) continue;
        var iconU8 = rec.icon_b64 ? base64ToBytes(rec.icon_b64) : null;
        rec.shell = normalizeShell(rec.shell, rec.src);
        if (rec.official && rec.proof) {
          // A record that keeps its proof is official only while both signatures check out over what is stored now (a page runs everything on the interpreter, so a record from
          // before the proof existed keeps its standing here; it gets its proof when the catalog is read, and is community in an export until then). Words that do not match
          // their signature are not shown.
          var proven = checkRecord(rec);
          var stored = recordKey(rec);   // of the record as it is stored (the changes below are made to the copy in memory only)
          if (!proven.official) {
            rec.official = false;
            onLog('market: ' + rec.slug + ': the installed record does not prove its signature (it was changed); it is a community game', 'warn');
          } else if (rec.meta_signature && !proven.words) {
            rec.title = rec.slug;
            delete rec.meta_signature;
            onLog('market: ' + rec.slug + ': the words kept with the record do not match their signature; the game is shown without them', 'warn');
          }
          verdicts[rec.slug] = { key: stored, official: proven.official, words: proven.official && !!rec.meta_signature };
        }
        upsertCartInCore(M, rec.slug, rec.title || rec.slug, rec.src, rec.version_code || 1, iconU8);
        restored.push(rec);
        if (onInstallCart) onInstallCart(rec, true);
      }
      var ovr = getBootloaderOverride();
      if (ovr && M && typeof M._ec_set_bootloader_version_code === 'function') {
        M._ec_set_bootloader_version_code(ovr.version_code | 0);
      }
      return { carts: restored, bootloaderOverride: ovr };
    }

    // A record made before it kept its proof says official but is run as a community game. When the catalog names the same release as an official one and the stored source
    // is exactly the signed file, the record is written again with the proof: no new download.
    function renewOldRecords() {
      var map = readInstalledMap(), changed = [];
      for (var i = 0; i < entriesCache.length; i++) {
        var e = entriesCache[i];
        if (!e || e.kind === 'bootloader' || e.kind === 1 || e._idx == null || typeof M._ec_market_entry_official !== 'function' || M._ec_market_entry_official(e._idx) !== 1) continue;
        var rec = map[e.slug];
        if (!rec || !rec.official || rec.proof || typeof rec.src !== 'string' || (rec.version_code | 0) !== (e.version_code | 0) || rec.sha256 !== e.sha256) continue;
        if (sha256Hex(enc.encode(rec.src)) !== e.sha256) continue;
        recordProofOf(rec, e);
        rec.meta_signature = e.meta_signature || '';
        if (!rec.meta_signature) delete rec.meta_signature;
        verdicts[rec.slug] = { key: recordKey(rec), official: true, words: !!rec.meta_signature };
        changed.push(rec);
      }
      if (!changed.length || !writeInstalledMap(map)) return;
      for (var j = 0; j < changed.length; j++) {
        onLog('market: ' + changed[j].slug + ': the record was made before it kept its proof; the file is the signed one, the record is written again', 'info');
      }
    }

    // The record of an installed Market game for the handheld export (the native file .market_meta.json): the proof and the words when the record proved itself (at the start,
    // at the install, or when the catalog renewed it) and is still the record that was proven; otherwise a community record. null when nothing is installed under the slug.
    function exportRecord(slug) {
      var rec = readInstalledMap()[slug];
      if (!rec || typeof rec !== 'object') return null;
      var ver = typeof rec.version === 'string' && /^[0-9A-Za-z.+-]{1,16}$/.test(rec.version) ? rec.version : '1.0.0';
      var out = { slug: slug, version: ver, version_code: rec.version_code | 0 || 1, official: false };
      var v = verdicts[slug];
      if (rec.official && rec.proof && v && v.official && v.key === recordKey(rec) && isValidHex(rec.sha256, 32)) {
        out.official = true;
        out.kind = 0;
        out.sha256 = rec.sha256;
        out.min_runtime_version = (rec.proof.min_runtime_version | 0) || 10000;
        out.icon_sha256 = rec.proof.icon_sha256 || 'none';
        out.pubkey = rec.proof.pubkey;
        out.signature = rec.proof.signature;
        var wd = rec.words || {};
        out.title = wd.title || ''; out.author = wd.author || ''; out.tag = wd.tag || ''; out.summary = wd.summary || ''; out.changelog = wd.changelog || ''; out.shell = wd.shell === 'plus' ? 'plus' : 'pocket';
        if (v.words && rec.meta_signature) out.meta_signature = rec.meta_signature;
      }
      return out;
    }

    // The pictures of the games come after the list, six at a time: nobody waits for them (a link's game starts as soon as the list is here; the start menu shows its
    // own picture until theirs is there). iconOf() asks for one picture once, whoever wants it first.
    var listed = null, round = 0;
    function iconOf(item) {
      if (!item.has_icon) return Promise.resolve(null);
      if (!item._icon) {
        item._icon = fetchBounded(fetchFn, baseUrl + '/carts/' + item.slug + '/icon.bmp', MAX_ICON_BYTES, null).then(function (ib) {
          var ip = entriesCache[item._at] === item ? M._ec_market_buffer(ib.length) : 0;
          if (ip) { M.HEAPU8.set(ib, ip); if (M._ec_market_set_entry_icon(item._idx, ip, ib.length) === 1) item._iconBytes = ib; }
          return item._iconBytes;
        }).catch(function () { return null; /* its own picture stays */ });
      }
      return item._icon;
    }
    async function icons(mine) {
      var todo = entriesCache.slice();
      async function some() { while (todo.length && mine === round) await iconOf(todo.shift()); }
      await Promise.all([some(), some(), some(), some(), some(), some()]);
    }
    function refresh() {
      var mine = null;
      if (!enabled || !M || !fetchFn || !baseUrl || busy) return Promise.resolve(false);
      listed = readList();
      return listed.then(function (ok) { mine = round; return ok ? icons(mine).then(function () { return true; }) : false; });
    }
    async function readList() {
      busy = true; round++;
      M._ec_market_set_state(1, 0);
      M._ec_market_set_progress(10);
      try {
        var raw = await fetchBounded(fetchFn, baseUrl + '/index.json', MAX_INDEX_BYTES, null);
        var doc;
        try {
          doc = JSON.parse(dec.decode(raw));
        } catch (e) {
          M._ec_market_set_state(3, ERR_BAD_JSON);
          return false;
        }
        if (!doc || typeof doc !== 'object' || !Array.isArray(doc.carts)) {
          M._ec_market_set_state(3, ERR_BAD_JSON);
          return false;
        }
        M._ec_market_clear_entries();
        entriesCache = [];
        if (doc.latest_runtime && typeof doc.latest_runtime.version_code === 'number') {
          M._ec_market_set_latest_runtime(doc.latest_runtime.version_code | 0);
        }
        for (var i = 0; i < doc.carts.length; i++) {
          var c = doc.carts[i];
          if (!c || !isValidSlug(c.slug)) continue;
          var kind = c.kind === 'bootloader' ? 1 : 0;
          var ptrs = packCStringArgs(M, [
            c.slug,
            c.title || c.slug,
            c.author || 'Community',
            c.tag || (kind === 1 ? 'SYSTEM' : 'GAME'),
            c.version || '1.0.0',
            c.sha256 || '',
            c.icon_sha256 || 'none',
            c.pubkey || '',
            c.signature || '',
          ]);
          if (!ptrs) continue;
          var idx = M._ec_market_add_entry(
            kind, ptrs[0], ptrs[1], ptrs[2], ptrs[3], ptrs[4],
            (c.version_code | 0), (c.min_runtime_version | 0) || 10000,
            (c.size_bytes | 0), ptrs[5], ptrs[6], ptrs[7], ptrs[8]
          );
          if (idx >= 0) {
            var item = Object.assign({}, c, { _idx: idx, _iconBytes: null, shell: c.shell === 'plus' ? 'plus' : 'pocket' });
            // The second signature (over the words), when the entry has one: right or none, as it was; present and wrong, the entry is no longer official and the log says why.
            // A module built before this call exists is left as it was.
            var wordsState = 0;
            if (typeof M._ec_market_set_entry_words === 'function' && typeof c.meta_signature === 'string' && c.meta_signature) {
              var wp = packCStringArgs(M, [c.title, c.author, c.tag || (kind === 1 ? 'SYSTEM' : 'GAME'), c.summary, c.changelog, c.shell === 'plus' ? 'plus' : 'pocket', c.meta_signature]);
              if (wp) wordsState = M._ec_market_set_entry_words(idx, wp[0], wp[1], wp[2], wp[3], wp[4], wp[5], wp[6]);
            }
            item.meta_signature = wordsState === 1 ? c.meta_signature : '';
            if (wordsState === 2) onLog('market: ' + c.slug + ': the signature over its title, author, tag, summary, changelog and shell does not match what the Market sent; the game is not shown as official', 'warn');
            item._at = entriesCache.length;
            entriesCache.push(item);
          }
        }
        M._ec_market_set_progress(100);
        M._ec_market_set_state(2, 0);
        renewOldRecords();
        if (onCatalogReady) onCatalogReady(entriesCache.slice());
        return true;
      } catch (e) {
        M._ec_market_set_state(3, (e && e.code) ? e.code : ERR_NETWORK);
        return false;
      } finally {
        busy = false;
      }
    }

    var why = 0;                                               // why the last install() failed, as the start menu's numbers
    function failed(code) { why = code; M._ec_market_set_state(3, code); }
    async function install(idx) {
      why = 0;
      if (!enabled || !M || !fetchFn || !baseUrl) return false;
      var entry = entriesCache[idx];
      if (!entry || !isValidSlug(entry.slug)) {
        failed(ERR_BAD_JSON);
        return false;
      }
      busy = true;
      M._ec_market_set_state(4, 0);
      M._ec_market_set_progress(10);
      try {
        var srcU8 = await fetchBounded(
          fetchFn,
          baseUrl + '/carts/' + entry.slug + '/cart.ember',
          MAX_SOURCE_BYTES,
          function (pct, bytes) { M._ec_market_set_progress(pct); if (onBytes) onBytes(entry.slug, bytes, entry.size_bytes | 0); },
          entry.size_bytes | 0
        );
        await iconOf(entry);
        M._ec_market_set_progress(80);
        var p = M._ec_market_buffer(srcU8.length);
        if (!p) {
          failed(ERR_STORAGE);
          return false;
        }
        M.HEAPU8.set(srcU8, p);
        var vrc = M._ec_market_verify_download(idx, p, srcU8.length);
        if (vrc !== 0) {
          failed(vrc);
          return false;
        }
        M._ec_market_set_progress(92);
        var srcText = dec.decode(srcU8);
        var kind = M._ec_market_entry_kind(idx);
        var vc = M._ec_market_entry_version_code(idx);

        if (kind === 1) {
          var ovr = { version: entry.version, version_code: vc, src: srcText };
          if (store) {
            store.set(K_BOOT_OVR, JSON.stringify(ovr));
            if (store.durable && !store.durable(K_BOOT_OVR)) {
              failed(ERR_STORAGE);
              return false;
            }
          }
          M._ec_set_bootloader_version_code(vc);
          M._ec_market_set_progress(100);
          M._ec_market_set_state(2, 0);
          if (onInstallBootloader) onInstallBootloader(ovr);
          return true;
        }

        var isOfficial = typeof M._ec_market_entry_official === 'function' ? M._ec_market_entry_official(idx) === 1 : false;
        var id = sanitizeCartId(entry.slug);
        var rec = {
          id: id,
          slug: entry.slug,
          title: entry.title || entry.slug,
          version: entry.version || '1.0.0',
          version_code: vc,
          official: isOfficial,
          meta_signature: isOfficial && entry.meta_signature ? entry.meta_signature : '',
          shell: normalizeShell(entry.shell, srcText),
          sha256: entry.sha256 || '',
          src: srcText,
          icon_b64: entry._iconBytes ? bytesToBase64(entry._iconBytes) : '',
        };
        if (!rec.meta_signature) delete rec.meta_signature;   // a record without the second signature looks as it always did
        if (isOfficial) { recordProofOf(rec, entry); verdicts[rec.slug] = { key: recordKey(rec), official: true, words: !!rec.meta_signature }; }
        var map = readInstalledMap();
        map[entry.slug] = rec;
        if (store && !writeInstalledMap(map)) {
          failed(ERR_STORAGE);
          return false;
        }
        upsertCartInCore(M, entry.slug, rec.title, srcText, vc, entry._iconBytes);
        if (onInstallCart) onInstallCart(rec, false);
        M._ec_market_set_progress(100);
        M._ec_market_set_state(2, 0);
        if (onCatalogReady) onCatalogReady(entriesCache.slice());
        return true;
      } catch (e) {
        failed((e && e.code) ? e.code : ERR_NETWORK);
        return false;
      } finally {
        busy = false;
      }
    }

    function setActiveCart(slug, sha256Hex, versionCode) {
      lbEpoch++;
      if (!M || typeof M._ec_lb_set_cart !== 'function') return false;
      if (!isValidLeaderboardSlug(slug)) {
        if (typeof M._ec_lb_clear_cart === 'function') M._ec_lb_clear_cart();
        return false;
      }
      var ptrs = packCStringArgs(M, [slug, isValidHex(sha256Hex, 32) ? sha256Hex : '']);
      if (!ptrs) {
        if (typeof M._ec_lb_clear_cart === 'function') M._ec_lb_clear_cart();
        return false;
      }
      return M._ec_lb_set_cart(ptrs[0], ptrs[1], (versionCode | 0)) === 1;
    }

    function clearActiveCart() {
      lbEpoch++;
      if (M && typeof M._ec_lb_clear_cart === 'function') M._ec_lb_clear_cart();
    }

    function hasMarketSlug(slug) {
      if (!isValidLeaderboardSlug(slug)) return false;
      for (var i = 0; i < entriesCache.length; i++) {
        if (entriesCache[i] && entriesCache[i].slug === slug && entriesCache[i].kind !== 'bootloader') return true;
      }
      var map = readInstalledMap();
      return !!map[slug];
    }

    function pushLbEntries(entries) {
      if (!M || typeof M._ec_lb_clear_entries !== 'function' || typeof M._ec_lb_add_entry !== 'function') return;
      M._ec_lb_clear_entries();
      if (!Array.isArray(entries)) return;
      var maxN = Math.min(entries.length, 50);
      for (var i = 0; i < maxN; i++) {
        var e = entries[i];
        if (!e || typeof e !== 'object') continue;
        var normTag = normalizePlayerTag(e.tag);
        if (!normTag) continue;
        var rank = Number(e.rank);
        var score = Number(e.score);
        if (!Number.isInteger(rank) || rank <= 0) rank = i + 1;
        if (!Number.isInteger(score) || score < LB_MIN_SCORE || score > LB_MAX_SCORE) continue;
        var ptrs = packCStringArgs(M, [normTag]);
        if (!ptrs) break;
        M._ec_lb_add_entry(rank | 0, ptrs[0], score | 0);
      }
    }

    // three made-up players, best first: numbers that the game of the board can show, within what it says is possible
    function defaultSandboxEntries(facts) {
      var show = (facts && facts.show) || {}, low = facts && facts.min > 0 ? facts.min : 0, high = facts && typeof facts.max === 'number' ? facts.max : LB_MAX_SCORE;
      var scores = lowIsBest(facts) ? (facts.kind === 'fewest' ? [10, 20, 30] : [5000, 10000, 15000]) : (show.as === 'steps' ? [show.last * show.step + 5000, 3 * show.step + 3000, show.step + 1000] : [15000, 10000, 5000]);
      scores = scores.map(function (v) { return Math.min(low + v, high); });
      return ['ACE', 'EMB', 'PKT'].map(function (tag, i) { return { rank: i + 1, tag: tag, score: scores[i] }; });
    }
    function lowIsBest(facts) { return !!facts && facts.best === 'low'; }
    function ranked(list, low) {
      list.sort(function (x, y) { return low ? x.score - y.score : y.score - x.score; });
      for (var i = 0; i < list.length; i++) list[i].rank = i + 1;
      return list;
    }

    // (the lists are kept by game and board: two games with a board of the same name have nothing to do with each other)
    function getSandboxList(slug, board) {
      var key = slug + ':' + board;
      var facts = boardFacts(slug, board);
      if (!sandboxBoards[key]) sandboxBoards[key] = defaultSandboxEntries(facts);
      return ranked(sandboxBoards[key], lowIsBest(facts));
    }

    function setDevSandbox(on, slug) {
      devSandbox = !!on;
      if (!M) return devSandbox;
      if (devSandbox) {
        if (typeof M._ec_lb_set_enabled === 'function') M._ec_lb_set_enabled(1);
        var safeSlug = isValidLeaderboardSlug(slug) ? slug : 'local_sandbox';
        setActiveCart(safeSlug, '', 0);
      } else {
        if (typeof M._ec_lb_set_enabled === 'function') M._ec_lb_set_enabled(enabled ? 1 : 0);
      }
      return devSandbox;
    }

    function resetDevSandbox() {
      sandboxBoards = {};
    }

    async function lbFetch(slug, board) {
      var b = isValidBoard(board) ? board : 'main';
      if (devSandbox && M) {
        var list = getSandboxList(slug, b);
        pushLbEntries(list);
        if (typeof M._ec_lb_set_status === 'function') M._ec_lb_set_status(2);
        return true;
      }
      if (!enabled || !M || !fetchFn || !baseUrl || !isValidLeaderboardSlug(slug)) {
        if (M && typeof M._ec_lb_set_status === 'function') M._ec_lb_set_status(3);
        return false;
      }
      var myEpoch = lbEpoch;
      lbBusy = true;
      if (typeof M._ec_lb_set_status === 'function') M._ec_lb_set_status(1);
      try {
        var raw = await fetchBounded(
          fetchFn,
          baseUrl + '/leaderboards/' + slug + '?board=' + encodeURIComponent(b) + '&limit=20',
          MAX_LB_BYTES,
          null
        );
        if (myEpoch !== lbEpoch) return false;
        var doc = JSON.parse(dec.decode(raw));
        if (!doc || !doc.ok || !Array.isArray(doc.entries)) {
          if (typeof M._ec_lb_set_status === 'function') M._ec_lb_set_status(3);
          return false;
        }
        pushLbEntries(doc.entries);
        if (typeof M._ec_lb_set_status === 'function') M._ec_lb_set_status(2);
        return true;
      } catch (e) {
        if (myEpoch === lbEpoch && typeof M._ec_lb_set_status === 'function') M._ec_lb_set_status(3);
        return false;
      } finally {
        lbBusy = false;
      }
    }

    async function lbSubmit(slug, board, tag, score, cartSha256, versionCode) {
      var normTag = normalizePlayerTag(tag);
      var b = isValidBoard(board) ? board : 'main';
      if (devSandbox && M) {
        if (!normTag || !Number.isInteger(score) || score < LB_MIN_SCORE || score > LB_MAX_SCORE) {
          if (typeof M._ec_lb_set_status === 'function') M._ec_lb_set_status(3);
          return false;
        }
        var facts = boardFacts(slug, b) || {};
        var no = facts.closed ? 'the lines // @board of this game do not name it' : facts.min !== undefined && score < facts.min ? 'the lowest it can be is ' + facts.min
          : facts.max !== undefined && facts.max !== null && score > facts.max ? 'the highest it can be is ' + facts.max : '';
        if (no) {
          if (typeof M._ec_lb_set_status === 'function') M._ec_lb_set_status(3);
          onLog('Made-up scores, board ' + b + ': ' + score + ' is refused, as the Market would: ' + no + '.', 'warn');
          return false;
        }
        var low = lowIsBest(facts);
        var list = getSandboxList(slug, b).slice();
        var rec = { rank: 0, tag: normTag, score: score, _new: true };
        list.push(rec);
        ranked(list, low);
        if (list.length > 20) list.length = 20;
        var myRank = 0;
        for (var k = 0; k < list.length; k++) {
          list[k].rank = k + 1;
          if (list[k]._new) {
            myRank = k + 1;
            delete list[k]._new;
          }
        }
        sandboxBoards[slug + ':' + b] = list;
        pushLbEntries(list);
        if (typeof M._ec_lb_set_my_rank === 'function') M._ec_lb_set_my_rank(myRank);
        if (typeof M._ec_lb_set_status === 'function') M._ec_lb_set_status(2);
        onLog('Made-up scores, board ' + b + ': ' + normTag + ' ' + scoreWords(score, facts.show) + (myRank ? ', place ' + myRank : '') + '.', 'ok');
        return true;
      }
      if (!enabled || !M || !fetchFn || !baseUrl || !isValidLeaderboardSlug(slug)) {
        if (M && typeof M._ec_lb_set_status === 'function') M._ec_lb_set_status(3);
        return false;
      }
      if (!normTag || !Number.isInteger(score) || score < LB_MIN_SCORE || score > LB_MAX_SCORE) {
        if (typeof M._ec_lb_set_status === 'function') M._ec_lb_set_status(3);
        return false;
      }
      var myEpoch = lbEpoch;
      lbBusy = true;
      if (typeof M._ec_lb_set_status === 'function') M._ec_lb_set_status(1);
      try {
        var bodyObj = { tag: normTag, score: score, board: b };
        if (isValidHex(cartSha256, 32)) bodyObj.cart_sha256 = cartSha256;
        if (Number.isInteger(versionCode) && versionCode > 0) bodyObj.version_code = versionCode;
        var resp = await fetchFn(baseUrl + '/leaderboards/' + slug, {
          method: 'POST',
          cache: 'no-store',
          headers: { 'Content-Type': 'application/json' },
          body: JSON.stringify(bodyObj),
        });
        if (myEpoch !== lbEpoch) return false;
        if (!resp || !resp.ok) {
          if (typeof M._ec_lb_set_status === 'function') M._ec_lb_set_status(3);
          return false;
        }
        var ab = await resp.arrayBuffer();
        if (myEpoch !== lbEpoch) return false;
        if (ab.byteLength > MAX_LB_BYTES) {
          if (typeof M._ec_lb_set_status === 'function') M._ec_lb_set_status(3);
          return false;
        }
        var doc = JSON.parse(dec.decode(new Uint8Array(ab)));
        if (!doc || !doc.ok) {
          if (typeof M._ec_lb_set_status === 'function') M._ec_lb_set_status(3);
          return false;
        }
        if (Array.isArray(doc.entries)) pushLbEntries(doc.entries);
        if (typeof M._ec_lb_set_my_rank === 'function') {
          M._ec_lb_set_my_rank((Number.isInteger(doc.rank) && doc.rank > 0) ? (doc.rank | 0) : 0);
        }
        if (typeof M._ec_lb_set_status === 'function') M._ec_lb_set_status(2);
        return true;
      } catch (e) {
        if (myEpoch === lbEpoch && typeof M._ec_lb_set_status === 'function') M._ec_lb_set_status(3);
        return false;
      } finally {
        lbBusy = false;
      }
    }

    function pollLeaderboard() {
      if ((!enabled && !devSandbox) || !M || lbBusy || typeof M._ec_lb_take_request !== 'function') return null;
      var reqType = M._ec_lb_take_request();
      if (reqType !== 1 && reqType !== 2) return null;
      var slug = M.UTF8ToString(M._ec_lb_req_slug_ptr(), M._ec_lb_req_slug_len());
      var board = M.UTF8ToString(M._ec_lb_req_board_ptr(), M._ec_lb_req_board_len()) || 'main';
      if (reqType === 1) {
        return lbFetch(slug, board);
      }
      var tag = M.UTF8ToString(M._ec_lb_req_tag_ptr(), M._ec_lb_req_tag_len());
      var score = M._ec_lb_req_score();
      var sha = (typeof M._ec_lb_req_sha256_ptr === 'function')
        ? M.UTF8ToString(M._ec_lb_req_sha256_ptr(), M._ec_lb_req_sha256_len())
        : '';
      var vc = (typeof M._ec_lb_req_version_code === 'function') ? M._ec_lb_req_version_code() : 0;
      return lbSubmit(slug, board, tag, score, sha, vc);
    }

    function poll() {
      if (!M) return;
      if (enabled && !busy) {
        if (M._ec_market_take_refresh_request && M._ec_market_take_refresh_request() === 1) {
          refresh();
        } else if (M._ec_market_take_install_request) {
          var idx = M._ec_market_take_install_request();
          if (idx >= 0) install(idx);
        }
      }
      if (enabled || devSandbox) pollLeaderboard();
    }

    return {
      enabled: function () { return enabled; },
      baseUrl: function () { return baseUrl; },
      entries: function () { return entriesCache.slice(); },
      why: function () { return why; },
      listed: function () { return listed || Promise.resolve(false); },      // the list of the last refresh() is here (true), or did not come (false); its pictures may still be on their way
      // True only when the console's own signature check (the pinned official key) accepted this exact catalog entry.
      // The server's "official" field is never used.
      verifiedOfficial: function (c) {
        if (!c || !M || typeof M._ec_market_entry_official !== 'function') return false;
        for (var i = 0; i < entriesCache.length; i++) {
          var e = entriesCache[i];
          if (e.slug === c.slug && e.sha256 === c.sha256 && (e.version_code | 0) === (c.version_code | 0) && e.kind === c.kind) {
            return M._ec_market_entry_official(e._idx) === 1;
          }
        }
        return false;
      },
      restoreInstalled: restoreInstalled,
      exportRecord: exportRecord,
      installedSlugs: function () { return Object.keys(readInstalledMap()); },
      getBootloaderOverride: getBootloaderOverride,
      armBootloaderWatchdog: armBootloaderWatchdog,
      clearBootloaderWatchdog: clearBootloaderWatchdog,
      quarantineBootloaderOverride: quarantineBootloaderOverride,
      refresh: refresh,
      install: install,
      setActiveCart: setActiveCart,
      clearActiveCart: clearActiveCart,
      hasMarketSlug: hasMarketSlug,
      setDevSandbox: setDevSandbox,
      isDevSandbox: function () { return devSandbox; },
      resetDevSandbox: resetDevSandbox,
      lbFetch: lbFetch,
      lbSubmit: lbSubmit,
      pollLeaderboard: pollLeaderboard,
      poll: poll,
    };
  }

  var api = {
    OFFICIAL_PUBKEY_HEX: OFFICIAL_PUBKEY_HEX,
    MAX_SOURCE_BYTES: MAX_SOURCE_BYTES,
    MAX_ICON_BYTES: MAX_ICON_BYTES,
    isValidSlug: isValidSlug,
    isValidLeaderboardSlug: isValidLeaderboardSlug,
    normalizePlayerTag: normalizePlayerTag,
    isValidBoard: isValidBoard,
    parseShellHeader: parseShellHeader,
    normalizeShell: normalizeShell,
    defaultBoardFor: defaultBoardFor,
    scoreWords: scoreWords,
    sanitizeCartId: sanitizeCartId,
    sha256Hex: sha256Hex,
    isAllowedMarketUrl: isAllowedMarketUrl,
    resolveBaseUrl: resolveBaseUrl,
    foreignMarketHost: foreignMarketHost,
    parseDeepLink: parseDeepLink,
    buildCartLink: buildCartLink,
    remixHeader: remixHeader,
    buildRemixSource: buildRemixSource,
    create: create,
  };

  EP.CartMarket = api;
  if (typeof module === 'object' && module && module.exports) module.exports = api;
})();
