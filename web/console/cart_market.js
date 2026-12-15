/* EP.CartMarket: Browser Cart Market client and bootloader self-update bridge.
 * Pure 7-bit ASCII, dual-exported for browser (window.EP.CartMarket) and Node CommonJS tests.
 * Uses WASM _ec_market_* exports for deterministic SHA-256, Ed25519, and dry-run compile checks. */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};

  var OFFICIAL_PUBKEY_HEX = 'a6a67077476a058332ad81d2e7d6e40ca5b1b6a225df6d4fb330c9b052d62acf';
  var MAX_SOURCE_BYTES = 1048576;
  var MAX_ICON_BYTES = 262144;
  var MAX_INDEX_BYTES = 524288;

  var ERR_NETWORK = 1;
  var ERR_BAD_JSON = 2;
  var ERR_STORAGE = 8;

  var enc = new TextEncoder();
  var dec = new TextDecoder();

  function isValidSlug(slug) {
    return typeof slug === 'string' && /^[a-z][a-z0-9_-]{0,31}$/.test(slug);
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

  function isAllowedMarketUrl(raw) {
    if (typeof raw !== 'string' || !raw.length || raw.length > 512) return false;
    if (raw.indexOf('..') >= 0 || raw.indexOf('\0') >= 0) return false;
    if (raw.charAt(0) === '/' && raw.charAt(1) !== '/') return true;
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

  function resolveBaseUrl(explicitUrl, loc) {
    if (explicitUrl) {
      if (!isAllowedMarketUrl(explicitUrl)) return null;
      return explicitUrl.replace(/\/+$/, '');
    }
    if (loc && (loc.protocol === 'http:' || loc.protocol === 'https:')) {
      try {
        var q = new URLSearchParams(loc.search || '');
        var qm = q.get('market');
        if (qm) {
          return isAllowedMarketUrl(qm) ? qm.replace(/\/+$/, '') : null;
        }
      } catch (e) { /* ignore */ }
      return '/api/v1';
    }
    return null;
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

  async function fetchBounded(fetchFn, url, maxBytes, onProgress) {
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
        if (onProgress && cl > 0) {
          onProgress(Math.min(75, Math.floor((total * 75) / cl)));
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
    var baseUrl = resolveBaseUrl(opts.baseUrl, opts.location || (typeof location !== 'undefined' ? location : null));
    var onInstallCart = typeof opts.onInstallCart === 'function' ? opts.onInstallCart : null;
    var onInstallBootloader = typeof opts.onInstallBootloader === 'function' ? opts.onInstallBootloader : null;
    var onLog = typeof opts.onLog === 'function' ? opts.onLog : function () {};

    var K_MCARTS = ns + 'mcarts';
    var K_BOOT_OVR = ns + 'bootloader:override';
    var K_BOOT_WATCHDOG = ns + 'bootloader:booting';

    var busy = false;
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

    function restoreInstalled() {
      var map = readInstalledMap();
      var slugs = Object.keys(map);
      var restored = [];
      for (var i = 0; i < slugs.length; i++) {
        var rec = map[slugs[i]];
        if (!rec || !isValidSlug(rec.slug) || typeof rec.src !== 'string' || !rec.src.length) continue;
        var iconU8 = rec.icon_b64 ? base64ToBytes(rec.icon_b64) : null;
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

    async function refresh() {
      if (!enabled || !M || !fetchFn || !baseUrl) return false;
      busy = true;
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
            var item = Object.assign({}, c, { _idx: idx, _iconBytes: null });
            if (c.has_icon) {
              try {
                var ib = await fetchBounded(fetchFn, baseUrl + '/carts/' + c.slug + '/icon.bmp', MAX_ICON_BYTES, null);
                var ip = M._ec_market_buffer(ib.length);
                if (ip) {
                  M.HEAPU8.set(ib, ip);
                  if (M._ec_market_set_entry_icon(idx, ip, ib.length) === 1) {
                    item._iconBytes = ib;
                  }
                }
              } catch (e) { /* fallback icon will be shown */ }
            }
            entriesCache.push(item);
          }
        }
        M._ec_market_set_progress(100);
        M._ec_market_set_state(2, 0);
        return true;
      } catch (e) {
        M._ec_market_set_state(3, (e && e.code) ? e.code : ERR_NETWORK);
        return false;
      } finally {
        busy = false;
      }
    }

    async function install(idx) {
      if (!enabled || !M || !fetchFn || !baseUrl) return false;
      var entry = entriesCache[idx];
      if (!entry || !isValidSlug(entry.slug)) {
        M._ec_market_set_state(3, ERR_BAD_JSON);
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
          function (pct) { M._ec_market_set_progress(pct); }
        );
        M._ec_market_set_progress(80);
        var p = M._ec_market_buffer(srcU8.length);
        if (!p) {
          M._ec_market_set_state(3, ERR_STORAGE);
          return false;
        }
        M.HEAPU8.set(srcU8, p);
        var vrc = M._ec_market_verify_download(idx, p, srcU8.length);
        if (vrc !== 0) {
          M._ec_market_set_state(3, vrc);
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
              M._ec_market_set_state(3, ERR_STORAGE);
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
          src: srcText,
          icon_b64: entry._iconBytes ? bytesToBase64(entry._iconBytes) : '',
        };
        var map = readInstalledMap();
        map[entry.slug] = rec;
        if (store && !writeInstalledMap(map)) {
          M._ec_market_set_state(3, ERR_STORAGE);
          return false;
        }
        upsertCartInCore(M, entry.slug, rec.title, srcText, vc, entry._iconBytes);
        if (onInstallCart) onInstallCart(rec, false);
        M._ec_market_set_progress(100);
        M._ec_market_set_state(2, 0);
        return true;
      } catch (e) {
        M._ec_market_set_state(3, (e && e.code) ? e.code : ERR_NETWORK);
        return false;
      } finally {
        busy = false;
      }
    }

    function poll() {
      if (!enabled || !M || busy) return;
      if (M._ec_market_take_refresh_request && M._ec_market_take_refresh_request() === 1) {
        refresh();
        return;
      }
      if (M._ec_market_take_install_request) {
        var idx = M._ec_market_take_install_request();
        if (idx >= 0) install(idx);
      }
    }

    return {
      enabled: function () { return enabled; },
      baseUrl: function () { return baseUrl; },
      entries: function () { return entriesCache.slice(); },
      restoreInstalled: restoreInstalled,
      getBootloaderOverride: getBootloaderOverride,
      armBootloaderWatchdog: armBootloaderWatchdog,
      clearBootloaderWatchdog: clearBootloaderWatchdog,
      quarantineBootloaderOverride: quarantineBootloaderOverride,
      refresh: refresh,
      install: install,
      poll: poll,
    };
  }

  var api = {
    OFFICIAL_PUBKEY_HEX: OFFICIAL_PUBKEY_HEX,
    MAX_SOURCE_BYTES: MAX_SOURCE_BYTES,
    MAX_ICON_BYTES: MAX_ICON_BYTES,
    isValidSlug: isValidSlug,
    sanitizeCartId: sanitizeCartId,
    isAllowedMarketUrl: isAllowedMarketUrl,
    resolveBaseUrl: resolveBaseUrl,
    create: create,
  };

  EP.CartMarket = api;
  if (typeof module === 'object' && module && module.exports) module.exports = api;
})();
