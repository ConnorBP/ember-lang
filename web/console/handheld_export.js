/* EP.HandheldExport: "Export for handheld". Builds, in the browser, the zip a player unpacks onto the SD card of an ArkOS or EmuELEC
 * handheld: the Ember Pocket program, its launchers, the chosen games and their pictures. No server takes part in the zip.
 *   zip(entries, deflate?) -> Promise<Uint8Array>            entries: [{ name, data: Uint8Array, mode? }]
 *   loadManifest(io) / loadRuntime(io) / loadKit(io)         io: { fetch(url) -> Promise<{ok,status,json(),arrayBuffer()}>, digest(bytes) -> Promise<hex>, base }
 *   gameNames(titles | [{ title, name }]) -> [name]          unique file names (never "launcher")
 *   bmpFromIndexed(fb, w, h, palette16) / bmpFlat(rgb)       the 24 x 24 picture of a game
 *   build({ games: [{ title, source, name?, icon?, market?, marketRecord? }], marketOthers?, sha256Hex?, kit, runtime, gamesOnly, deflate }) -> Promise<Uint8Array>
 *   A game with `market: true` is from the Market: the zip also holds ports/emberpocket/scripts/.market_meta.export.json, records in the format of the handheld's own .market_meta.json (one
 *   entry for each such game, and one for each other Market game the page has, in marketOthers: [{ name, record }], so that a later export does not drop the record of an earlier one). The
 *   handheld reads both files; the zip never holds .market_meta.json itself, because unpacking would replace the records of the games installed on the handheld. A record is written as official only when the page proved it
 *   (marketRecord.official), its slug is the file name, and the hash of the exported source is the signed one (sha256Hex); every other Market game is written as a community game. The handheld
 *   checks both signatures again on every start. The user's own games get no record.
 * The zip is unpacked at the TOP of the games partition (the folder with gba, snes, ports ...):
 *   ports/Ember Pocket.sh, ports/emberpocket/..., ports_scripts/Ember Pocket.sh   (ArkOS reads ports, EmuELEC ports_scripts)
 * It holds no gamelist.xml (that would replace the card's whole Ports list) and no save, so a second export unpacked over the first adds
 * games and keeps every save. The program is refused unless its size, its SHA-256 and its ELF header (AArch64) match runtime.json. */
(function () {
  'use strict';
  var EP = typeof window !== 'undefined' ? (window.EP = window.EP || {}) : {};

  var RUNTIME_FILE = 'ember_pocket_arkos';
  var ELF_MIN = 1000000, ELF_MAX = 25 * 1024 * 1024;        // a real program is about 10 MB; the host's file limit is 25 MiB
  var KIT_MAX_FILES = 40, KIT_MAX_BYTES = 2 * 1024 * 1024;        // of the files; the pictures are limited one by one
  var GAME_MAX_BYTES = 1048576;                              // kMaxSourceBytes: a cart is at most 1 MiB
  var DIR = 'ports/emberpocket/';
  var NAME_RE = /^[a-z0-9_-]+$/;

  // ---- crc32 and the zip writer (store or deflate; names are UTF-8; fixed time so the same input gives the same bytes) ----
  var CRC = null;
  function crc32(u8) {
    if (!CRC) { CRC = new Uint32Array(256); for (var n = 0; n < 256; n++) { var c = n; for (var k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1; CRC[n] = c >>> 0; } }
    var crc = 0xffffffff;
    for (var i = 0; i < u8.length; i++) crc = CRC[(crc ^ u8[i]) & 0xff] ^ (crc >>> 8);
    return (crc ^ 0xffffffff) >>> 0;
  }
  function u16(v, o, x) { v[o] = x & 255; v[o + 1] = (x >>> 8) & 255; }
  function u32(v, o, x) { v[o] = x & 255; v[o + 1] = (x >>> 8) & 255; v[o + 2] = (x >>> 16) & 255; v[o + 3] = (x >>> 24) & 255; }
  function utf8(s) { return new TextEncoder().encode(s); }

  function zip(entries, deflate) {
    var prepared = entries.map(function (e) {
      var crc = crc32(e.data);
      if (deflate && e.data.length >= 512) {
        return deflate(e.data).then(function (z) { return { e: e, crc: crc, packed: z.length < e.data.length ? z : e.data, method: z.length < e.data.length ? 8 : 0 }; });
      }
      return Promise.resolve({ e: e, crc: crc, packed: e.data, method: 0 });
    });
    return Promise.all(prepared).then(function (list) {
      var parts = [], central = [], offset = 0;
      list.forEach(function (p) {
        var name = utf8(p.e.name), isDir = /\/$/.test(p.e.name), mode = p.e.mode || (isDir ? 0o40755 : 0o100644);
        if (name.length > 65535 || p.e.data.length > 0xfffffffe) throw new Error('too big for a zip');
        var lh = new Uint8Array(30 + name.length);
        u32(lh, 0, 0x04034b50); u16(lh, 4, 20); u16(lh, 6, 0x0800); u16(lh, 8, p.method); u16(lh, 10, 0); u16(lh, 12, 0x21);
        u32(lh, 14, p.crc); u32(lh, 18, p.packed.length); u32(lh, 22, p.e.data.length); u16(lh, 26, name.length); u16(lh, 28, 0);
        lh.set(name, 30);
        var ch = new Uint8Array(46 + name.length);
        u32(ch, 0, 0x02014b50); u16(ch, 4, (3 << 8) | 20); u16(ch, 6, 20); u16(ch, 8, 0x0800); u16(ch, 10, p.method); u16(ch, 12, 0); u16(ch, 14, 0x21);
        u32(ch, 16, p.crc); u32(ch, 20, p.packed.length); u32(ch, 24, p.e.data.length); u16(ch, 28, name.length);
        u32(ch, 38, ((mode << 16) | (isDir ? 0x10 : 0)) >>> 0); u32(ch, 42, offset);
        ch.set(name, 46);
        parts.push(lh, p.packed); central.push(ch);
        offset += lh.length + p.packed.length;
      });
      var csize = 0; central.forEach(function (c) { csize += c.length; });
      var end = new Uint8Array(22);
      u32(end, 0, 0x06054b50); u16(end, 8, list.length); u16(end, 10, list.length); u32(end, 12, csize); u32(end, 16, offset);
      var all = parts.concat(central, [end]), total = 0;
      all.forEach(function (a) { total += a.length; });
      var out = new Uint8Array(total), at = 0;
      all.forEach(function (a) { out.set(a, at); at += a.length; });
      return out;
    });
  }

  // ---- what may be in the kit and in the zip ----
  // a path is refused when it could reach a save, the card's gamelist, a folder above the root or a file that is not ours
  function pathProblem(p) {
    if (typeof p !== 'string' || !p || p.length > 120) return 'a path';
    if (p.charAt(0) === '/' || p.indexOf('\\') >= 0 || p.indexOf('\0') >= 0 || /(^|\/)\.\.?(\/|$)/.test(p) || /[^\x20-\x7e]/.test(p)) return 'the path ' + p;
    if (!/^(ports|ports_scripts)\//.test(p)) return 'the path ' + p;
    if (/\.(sav|epsav)$/i.test(p) || /(^|\/)saves\//.test(p) || /(^|\/)gamelist\.xml$/i.test(p) || /(^|\/)ember\.conf$/i.test(p)) return 'the path ' + p;
    if (p === DIR + 'ember_pocket_native' || p.indexOf(DIR + 'scripts/') === 0) return 'the path ' + p;
    return null;
  }
  function b64ToBytes(s) {
    var bin = atob(s), out = new Uint8Array(bin.length);
    for (var i = 0; i < bin.length; i++) out[i] = bin.charCodeAt(i);
    return out;
  }
  // the kit is { format: 1, files: [{ path, mode?, text | b64 }], defaultIcon: b64 } written by tools/stage_handheld.sh
  function checkKit(doc) {
    if (!doc || typeof doc !== 'object' || doc.format !== 1 || !Array.isArray(doc.files) || doc.files.length < 1 || doc.files.length > KIT_MAX_FILES) return { ok: false, reason: 'The launcher files of this site are not readable.' };
    var out = [], seen = {}, total = 0, hasEntry = false, hasEmu = false;
    for (var i = 0; i < doc.files.length; i++) {
      var f = doc.files[i];
      if (!f || typeof f !== 'object') return { ok: false, reason: 'The launcher files of this site are not readable.' };
      var bad = pathProblem(f.path);
      if (bad || seen[f.path]) return { ok: false, reason: 'The launcher files of this site hold ' + (bad || 'a path twice') + ' that is not allowed.' };
      seen[f.path] = true;
      var data;
      try { data = typeof f.text === 'string' ? utf8(f.text) : b64ToBytes(String(f.b64)); } catch (e) { return { ok: false, reason: 'The launcher files of this site are not readable.' }; }
      total += data.length;
      if (total > KIT_MAX_BYTES) return { ok: false, reason: 'The launcher files of this site are too big.' };
      var mode = /\.sh$/.test(f.path) ? 0o100755 : 0o100644;
      out.push({ name: f.path, data: data, mode: mode });
      if (f.path === 'ports/Ember Pocket.sh') hasEntry = true;
      if (f.path === 'ports_scripts/Ember Pocket.sh') hasEmu = true;
    }
    if (!hasEntry || !hasEmu) return { ok: false, reason: 'The launcher files of this site are incomplete.' };
    var icon = null, icons = {};
    if (typeof doc.defaultIcon === 'string') { try { icon = b64ToBytes(doc.defaultIcon); } catch (e) { icon = null; } }
    if (doc.icons && typeof doc.icons === 'object') {
      Object.keys(doc.icons).slice(0, 200).forEach(function (id) {
        if (!NAME_RE.test(id)) return;
        try { var b = b64ToBytes(String(doc.icons[id])); if (b.length > 54 && b.length <= 8192 && b[0] === 0x42 && b[1] === 0x4d) icons[id] = b; } catch (e) { /* that picture is skipped */ }
      });
    }
    return { ok: true, files: out, defaultIcon: icon, icons: icons };
  }

  // ---- the program (runtime) ----
  var NOT_THERE = 'The handheld program is not on this site yet, so a handheld export cannot be made here. Download the .ember file instead and ask for the program on the Ember page.';
  function fetchOk(io, url) {
    return io.fetch(url).then(function (r) { return r && r.ok ? r : null; }, function () { return null; });
  }
  function readManifest(doc) {
    if (!doc || typeof doc !== 'object' || doc.format !== 1 || doc.file !== RUNTIME_FILE || doc.arch !== 'aarch64') return null;
    if (typeof doc.size !== 'number' || doc.size % 1 !== 0 || doc.size < ELF_MIN || doc.size > ELF_MAX) return null;
    if (typeof doc.sha256 !== 'string' || !/^[0-9a-f]{64}$/.test(doc.sha256)) return null;
    return { file: doc.file, size: doc.size, sha256: doc.sha256, version: String(doc.version || '').slice(0, 80), commit: String(doc.commit || '').slice(0, 40) };
  }
  // -> { ok, manifest } | { ok: false, reason }. A page answers 200 with HTML for a wrong path: that is "not there", not a crash.
  function loadManifest(io) {
    return fetchOk(io, io.base + 'runtime.json').then(function (r) {
      if (!r) return { ok: false, reason: NOT_THERE };
      return r.json().then(function (doc) {
        var m = readManifest(doc);
        return m ? { ok: true, manifest: m } : { ok: false, reason: NOT_THERE };
      }, function () { return { ok: false, reason: NOT_THERE }; });
    });
  }
  function isArm64Elf(b) {
    return b.length > 20 && b[0] === 0x7f && b[1] === 0x45 && b[2] === 0x4c && b[3] === 0x46 && b[4] === 2 && b[5] === 1 && b[18] === 0xb7 && b[19] === 0;
  }
  // -> { ok, bytes, manifest } | { ok: false, reason }. Nothing of a damaged file is used.
  function loadRuntime(io) {
    return loadManifest(io).then(function (m) {
      if (!m.ok) return m;
      return fetchOk(io, io.base + m.manifest.file).then(function (r) {
        if (!r) return { ok: false, reason: NOT_THERE };
        return r.arrayBuffer().then(function (buf) {
          var bytes = new Uint8Array(buf);
          var damaged = { ok: false, reason: 'The handheld program arrived damaged (it does not match its checksum), so nothing was exported. Reload the page and try again.' };
          if (bytes.length !== m.manifest.size || !isArm64Elf(bytes)) return damaged;
          return io.digest(bytes).then(function (hex) {
            return hex === m.manifest.sha256 ? { ok: true, bytes: bytes, manifest: m.manifest } : damaged;
          }, function () { return { ok: false, reason: 'This browser cannot check the handheld program (it needs a secure page, https), so nothing was exported.' }; });
        }, function () { return { ok: false, reason: NOT_THERE }; });
      });
    });
  }
  function loadKit(io) {
    return fetchOk(io, io.base + 'kit.json').then(function (r) {
      if (!r) return { ok: false, reason: NOT_THERE };
      return r.json().then(checkKit, function () { return { ok: false, reason: NOT_THERE }; });
    });
  }

  // ---- the games ----
  // names: the slug of each title, made unique; "launcher" is the name of the console's own menu and is never used
  function slug(title) {
    var s = String(title).toLowerCase().replace(/[^a-z0-9]+/g, '_').replace(/^_+|_+$/g, '').slice(0, 29).replace(/_+$/, '');
    return s || 'game';
  }
  // items: titles, or { title, name } where name is the file name wanted (a ready-made game keeps its id, so its saves and menu entry are the ones
  // of a card that holds the packaged games already); a name that is not valid, or is taken, is made from the title
  function gameNames(items) {
    var used = { launcher: true, main: true }, out = [];
    items.forEach(function (it) {
      var title = typeof it === 'string' ? it : it.title, want = typeof it === 'string' ? '' : it.name;
      var base = want && NAME_RE.test(want) && want.length <= 29 && want !== 'launcher' && want !== 'main' ? want : slug(title), name = base, i = 2;
      while (used[name]) name = base.slice(0, 26) + '_' + (i++);
      used[name] = true; out.push(name);
    });
    return out;
  }
  // a 24 x 24, 24 bit, bottom-up BMP from rgb (a Uint8Array of 24 * 24 * 3, top row first)
  function bmpFlat(rgb) {
    var W = 24, out = new Uint8Array(54 + W * W * 3);
    out[0] = 0x42; out[1] = 0x4d; u32(out, 2, out.length); u32(out, 10, 54); u32(out, 14, 40); u32(out, 18, W); u32(out, 22, W);
    u16(out, 26, 1); u16(out, 28, 24); u32(out, 34, W * W * 3); u32(out, 38, 2835); u32(out, 42, 2835);
    for (var y = 0; y < W; y++) for (var x = 0; x < W; x++) {
      var s = (y * W + x) * 3, d = 54 + ((W - 1 - y) * W + x) * 3;
      out[d] = rgb[s + 2]; out[d + 1] = rgb[s + 1]; out[d + 2] = rgb[s];
    }
    return out;
  }
  // the picture of the game on screen: the console's w x h frame of palette indices (0..15), squeezed to 24 x 24 by averaging.
  // null for a blank frame (one colour all over): the caller uses the shared picture then
  function bmpFromIndexed(fb, w, h, palette) {
    var first = fb[0], blank = true, i;
    for (i = 1; i < w * h; i++) if (fb[i] !== first) { blank = false; break; }
    if (blank) return null;
    var rgb = new Uint8Array(24 * 24 * 3);
    for (var y = 0; y < 24; y++) for (var x = 0; x < 24; x++) {
      var x0 = Math.floor(x * w / 24), x1 = Math.max(x0 + 1, Math.floor((x + 1) * w / 24)), y0 = Math.floor(y * h / 24), y1 = Math.max(y0 + 1, Math.floor((y + 1) * h / 24));
      var r = 0, g = 0, b = 0, n = 0;
      for (var yy = y0; yy < y1; yy++) for (var xx = x0; xx < x1; xx++) { var c = palette[fb[yy * w + xx] & 15]; r += (c >> 16) & 255; g += (c >> 8) & 255; b += c & 255; n++; }
      var o = (y * 24 + x) * 3; rgb[o] = Math.round(r / n); rgb[o + 1] = Math.round(g / n); rgb[o + 2] = Math.round(b / n);
    }
    return bmpFlat(rgb);
  }

  // ---- the record of the Market games (a file the handheld's player reads beside its own .market_meta.json: .market_meta.export.json in the games folder) ----
  var RECORD_FILE = '.market_meta.export.json';
  var HEX64 = /^[0-9a-f]{64}$/, HEX128 = /^[0-9a-f]{128}$/;
  function recordVersion(rec) { return rec && typeof rec.version === 'string' && /^[0-9A-Za-z.+-]{1,16}$/.test(rec.version) ? rec.version : '1.0.0'; }
  function recordCode(rec) { return rec && Number.isInteger(rec.version_code) && rec.version_code > 0 && rec.version_code < 2147483647 ? rec.version_code : 1; }
  function ascii(v) { return typeof v === 'string' && v.length <= 4096 && !/[^\x20-\x7e]/.test(v); }
  // the entry of one game: official with its proof and words, or a community game (when proof is false, or the record does not hold a whole proof)
  function marketEntry(name, rec, proved) {
    var out = { version: recordVersion(rec), version_code: recordCode(rec), official: false };
    if (!proved || !rec || rec.official !== true || rec.slug !== name) return out;
    var w = ['title', 'author', 'tag', 'summary', 'changelog'];
    if (!HEX64.test(rec.sha256 || '') || !HEX64.test(rec.pubkey || '') || !HEX128.test(rec.signature || '') || !(rec.icon_sha256 === 'none' || HEX64.test(rec.icon_sha256 || ''))) return out;
    if (!Number.isInteger(rec.min_runtime_version) || !w.every(function (k) { return ascii(rec[k]); })) return out;
    out.official = true;
    out.kind = 0;
    out.min_runtime_version = rec.min_runtime_version;
    out.sha256 = rec.sha256; out.icon_sha256 = rec.icon_sha256; out.pubkey = rec.pubkey; out.signature = rec.signature;
    w.forEach(function (k) { out[k] = rec[k]; });
    out.shell = rec.shell === 'plus' ? 'plus' : 'pocket';
    if (HEX128.test(rec.meta_signature || '')) out.meta_signature = rec.meta_signature;
    return out;
  }
  function marketRecords(games, names, spec) {
    var rec = {}, count = 0, i;
    for (i = 0; i < games.length; i++) {
      if (!games[i].market) continue;
      var r = games[i].marketRecord, proved = !!(r && r.official && typeof spec.sha256Hex === 'function' && r.sha256 === spec.sha256Hex(utf8(String(games[i].source))));
      rec[names[i]] = marketEntry(names[i], r, proved); count++;
    }
    (spec.marketOthers || []).slice(0, 200).forEach(function (o) {
      if (!o || typeof o.name !== 'string' || !NAME_RE.test(o.name) || o.name.length > 29 || o.name === 'launcher' || o.name === 'main' || rec[o.name] || names.indexOf(o.name) >= 0) return;
      rec[o.name] = marketEntry(o.name, o.record, !!(o.record && o.record.official)); count++;
    });
    return count ? rec : null;
  }

  // ---- the zip of an export ----
  function build(spec) {
    var games = spec.games || [];
    if (!games.length) return Promise.reject(new Error('no game chosen'));
    var names = gameNames(games), entries = [], i;
    for (i = 0; i < games.length; i++) {
      var src = utf8(String(games[i].source));
      if (!src.length || src.length > GAME_MAX_BYTES) return Promise.reject(new Error(games[i].title + ' is empty or over 1 MiB'));
      entries.push({ name: DIR + 'scripts/' + names[i] + '.ember', data: src });
      var icon = games[i].icon || (spec.kit && spec.kit.icons && games[i].name && spec.kit.icons[games[i].name]) || (spec.kit && spec.kit.defaultIcon);
      if (icon) entries.push({ name: DIR + 'scripts/' + names[i] + '.bmp', data: icon });
    }
    var records = marketRecords(games, names, spec);
    if (records) entries.push({ name: DIR + 'scripts/' + RECORD_FILE, data: utf8(JSON.stringify(records, null, 2) + '\n') });
    if (!spec.gamesOnly) {
      if (!spec.kit || !spec.runtime) return Promise.reject(new Error('the program or the launcher files are missing'));
      spec.kit.files.forEach(function (f) { entries.push(f); });
      entries.push({ name: DIR + 'ember_pocket_native', data: spec.runtime, mode: 0o100755 });
      entries.push({ name: DIR + 'saves/', data: new Uint8Array(0) });          // the folder only: unpacking over a card never touches what is in it
    }
    return zip(entries, spec.deflate).then(function (bytes) { return { bytes: bytes, names: names, files: entries.map(function (e) { return e.name; }), records: records }; });
  }

  // ---- the browser's side: where the files are, the digest, the compression ----
  function browserIo(base) {
    return {
      base: base,
      fetch: function (url) { return fetch(url, { cache: 'no-cache', credentials: 'same-origin' }); },
      digest: function (bytes) {
        if (typeof crypto === 'undefined' || !crypto.subtle || typeof crypto.subtle.digest !== 'function') return Promise.reject(new Error('no subtle crypto'));
        return crypto.subtle.digest('SHA-256', bytes).then(function (d) {
          return Array.prototype.map.call(new Uint8Array(d), function (b) { return (b < 16 ? '0' : '') + b.toString(16); }).join('');
        });
      }
    };
  }
  // CompressionStream is feature-detected: without it every entry is stored (the zip is bigger and as valid)
  function browserDeflate() {
    try {
      if (typeof CompressionStream !== 'function' || typeof Response !== 'function') return null;
      void new CompressionStream('deflate-raw');
    } catch (e) { return null; }
    return function (bytes) {
      var cs = new CompressionStream('deflate-raw'), w = cs.writable.getWriter();
      w.write(bytes); w.close();
      return new Response(cs.readable).arrayBuffer().then(function (b) { return new Uint8Array(b); });
    };
  }

  var api = { browserIo: browserIo, browserDeflate: browserDeflate, zip: zip, crc32: crc32, checkKit: checkKit, loadManifest: loadManifest, loadRuntime: loadRuntime, loadKit: loadKit, gameNames: gameNames,
    bmpFlat: bmpFlat, bmpFromIndexed: bmpFromIndexed, build: build, pathProblem: pathProblem, isArm64Elf: isArm64Elf, NOT_THERE: NOT_THERE };
  EP.HandheldExport = api;
  if (typeof module === 'object' && module && module.exports) module.exports = api;
})();
