/* EP.WorldFile: the worlds of one cart as a file. A cart's big saves (blob slots) and the regions of its endless block worlds lie in IndexedDB (app.js, region_store.js)
 * and are far too large for the save file of saves.js (64 KB, the small slots of every cart), so they travel in a file of their own, one cart to a file, with the cart's
 * small slots beside them: the three belong to one moment.
 *
 * The file is text. Line 1: {"format":"ember-pocket-worlds","version":1,"saved":...,"id":...,"origin":...,"slug":...,"title":...,"slots":[...]}. Then a line for each big
 * save, "B <slot> <crc32> <base64>", a line for each region, "R <world> <rx> <rz> <crc32> <base64>", and "END <number of these lines>". read() takes a file whole or not at
 * all: every number, every length and every check sum is looked at, for the file may come from a stranger. replace() is one transaction: the store holds the old worlds or
 * the new ones, never a mixture. Nothing here touches the page. ASCII only. */
(function (root) {
  'use strict';
  const FORMAT = 'ember-pocket-worlds', VERSION = 1, SLOTS = 16, MAX_BLOB = 131072, MAX_REGION = 2 * 1024 * 1024, MAX_TOTAL = 64 * 1024 * 1024, MAX_REGIONS = 65536, MAX_SLOTS = 64;
  const MAX_CHARS = 100 * 1024 * 1024;          // MAX_TOTAL and every slot in base64, and the lines round them
  const TOO_BIG = 'it is too big to be a worlds file';
  const KEY = /^(?:(1[0-5]|[0-9])([ab])|reg:(-?\d{1,19}):(-?\d{1,11}):(-?\d{1,11}):([ab]))$/;      // what a cart's worlds are kept under, after the cart's own prefix

  function crc32(u8) {
    let t = crc32.t;
    if (!t) { t = crc32.t = new Uint32Array(256); for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320 ^ (c >>> 1)) : (c >>> 1); t[n] = c >>> 0; } }
    let c = 0xFFFFFFFF;
    for (let i = 0; i < u8.length; i++) c = t[(c ^ u8[i]) & 255] ^ (c >>> 8);
    return (c ^ 0xFFFFFFFF) >>> 0;
  }
  function toText(u8) { let s = ''; for (let i = 0; i < u8.length; i += 8192) s += String.fromCharCode.apply(null, u8.subarray(i, i + 8192)); return btoa(s); }
  function toBytes(b64) { const s = atob(b64), u = new Uint8Array(s.length); for (let i = 0; i < s.length; i++) u[i] = s.charCodeAt(i); return u; }
  function whole(t, lo, hi) { if (!/^(?:0|-?[1-9]\d*)$/.test(t)) return null; const v = Number(t); return v >= lo && v <= hi ? v : null; }
  function worldNo(t) { if (!/^(?:0|-?[1-9]\d{0,18})$/.test(t)) return null; const v = BigInt(t); return v >= -(2n ** 63n) && v < 2n ** 63n ? t : null; }
  function bytesOf(rec) { const b = rec && rec.bytes; return b instanceof Uint8Array ? b : (b instanceof ArrayBuffer ? new Uint8Array(b) : null); }
  function good(rec, max) { const u = bytesOf(rec); return u && u.length <= max && (rec.counter >>> 0) === rec.counter && crc32(u) === rec.crc ? { counter: rec.counter, bytes: u } : null; }

  // cart: { id, origin, slug, title, slots }; what: { blobs: [{ slot, bytes }], regions: [{ world, rx, rz, bytes }] }. The parts of the text (joined they are the file)
  function build(cart, what, saved) {
    const head = { format: FORMAT, version: VERSION, saved: String(saved || ''), id: cart.id, origin: cart.origin, title: String(cart.title || cart.id).slice(0, 64), slots: cart.slots };
    if (cart.slug) head.slug = cart.slug;
    const out = [JSON.stringify(head) + '\n'];
    for (const b of what.blobs) out.push('B ' + b.slot + ' ' + crc32(b.bytes) + ' ' + toText(b.bytes) + '\n');
    for (const r of what.regions) out.push('R ' + r.world + ' ' + r.rx + ' ' + r.rz + ' ' + crc32(r.bytes) + ' ' + toText(r.bytes) + '\n');
    out.push('END ' + (what.blobs.length + what.regions.length) + '\n');
    return out;
  }

  function fail(m) { return { ok: false, error: m, file: null }; }
  function read(text) {
    if (typeof text !== 'string') return fail('it is not text');
    if (text.length > MAX_CHARS) return fail(TOO_BIG);
    let at = text.indexOf('\n'), o;
    if (at < 0 || at > 65536) return fail('it is not a worlds file');
    try { o = JSON.parse(text.slice(text.charCodeAt(0) === 0xfeff ? 1 : 0, at)); } catch (e) { return fail('it is not a worlds file'); }
    if (!o || typeof o !== 'object' || Array.isArray(o) || o.format !== FORMAT) return fail('it is not a worlds file');
    if (typeof o.version !== 'number' || Math.floor(o.version) !== o.version || o.version < 1) return fail('its format version is missing or not a whole number');
    if (o.version > VERSION) return fail('it was made by a newer Ember Pocket (worlds format ' + o.version + '); this page reads format ' + VERSION);
    if (typeof o.id !== 'string' || !/^[a-z][a-z0-9_]{0,31}$/.test(o.id)) return fail('it names no cart');
    if (!Array.isArray(o.slots) || o.slots.length > MAX_SLOTS || !o.slots.every(function (v) { return typeof v === 'number' && (v | 0) === v; })) return fail('its small slots are not a list of whole numbers');
    const f = { id: o.id, origin: String(o.origin || ''), slug: typeof o.slug === 'string' ? o.slug : '', title: String(o.title || o.id).slice(0, 64).replace(/[^\x20-\x7e]/g, '?'), saved: String(o.saved || '').slice(0, 40), slots: o.slots, blobs: [], regions: [] };
    const seen = new Set();
    let total = 0, n = 0;
    for (;;) {
      const from = at + 1;
      at = text.indexOf('\n', from);
      if (at < 0) return fail('it is cut off: its end is missing');
      if (at - from > 4 + Math.ceil(MAX_REGION / 3) * 4 + 64) return fail('line ' + (n + 2) + ' is too long');
      const w = text.slice(from, at).replace(/\r$/, '').split(' ');
      if (w[0] === 'END') { if (w.length !== 2 || w[1] !== String(n)) return fail('it is not whole: the number of its saves is not the one its end names'); break; }
      const blob = w[0] === 'B' && w.length === 4, reg = w[0] === 'R' && w.length === 6, line = 'line ' + (n + 2);
      if (!blob && !reg) return fail(line + ' is not a save');
      let u = null;
      try { u = toBytes(w[w.length - 1]); } catch (e) { return fail(line + ' is damaged'); }
      if (String(crc32(u)) !== w[w.length - 2]) return fail(line + ' is damaged');
      if (blob) {
        const slot = whole(w[1], 0, SLOTS - 1);
        if (slot === null || u.length > MAX_BLOB || seen.has('B' + slot)) return fail(line + ' is not a big save');
        seen.add('B' + slot); f.blobs.push({ slot: slot, bytes: u });
      } else {
        const world = worldNo(w[1]), rx = whole(w[2], -2147483648, 2147483647), rz = whole(w[3], -2147483648, 2147483647), k = 'R' + w[1] + ':' + w[2] + ':' + w[3];
        if (world === null || rx === null || rz === null || u.length === 0 || u.length > MAX_REGION || seen.has(k)) return fail(line + ' is not a piece of a world');
        total += u.length;
        if (total > MAX_TOTAL || f.regions.length >= MAX_REGIONS) return fail(TOO_BIG);
        seen.add(k); f.regions.push({ world: world, rx: rx, rz: rz, bytes: u });
      }
      n++;
    }
    if (text.slice(at + 1).trim() !== '') return fail('there is something after its end');
    return { ok: true, error: '', file: f };
  }

  // The worlds of the cart whose keys begin with `base`, out of one transaction (one moment of the store): the newer copy that checks out of every slot and region.
  // { blobs, regions, bad }: bad counts what has records and no good one (it is not in the file)
  function collect(db, base, range) {
    return new Promise(function (resolve, reject) {
      const tx = db.transaction('b', 'readonly'), os = tx.objectStore('b'), best = new Map();
      const cur = os.openCursor(range);
      cur.onsuccess = function () {
        const c = cur.result;
        if (!c) return;
        const m = KEY.exec(String(c.key).slice(base.length));
        if (m) {
          const blob = m[1] !== undefined, id = blob ? 'B' + m[1] : 'R' + m[3] + ':' + m[4] + ':' + m[5];
          const g = good(c.value, blob ? MAX_BLOB : MAX_REGION), was = best.get(id);
          if (!was) best.set(id, { m: m, blob: blob, rec: g });
          else if (g && (!was.rec || g.counter > was.rec.counter)) was.rec = g;
        }
        c.continue();
      };
      tx.onerror = tx.onabort = function () { reject(tx.error || new Error('the store could not be read')); };
      tx.oncomplete = function () {
        const o = { blobs: [], regions: [], bad: 0 };
        for (const e of best.values()) {
          if (!e.rec) { o.bad++; continue; }
          if (e.rec.bytes.length === 0) continue;                     // (a slot the cart has emptied)
          if (e.blob) o.blobs.push({ slot: +e.m[1], bytes: e.rec.bytes }); else o.regions.push({ world: e.m[3], rx: +e.m[4], rz: +e.m[5], counter: e.rec.counter, bytes: e.rec.bytes });
        }
        resolve(o);
      };
    });
  }
  // the worlds of the file in the place of the cart's own: one transaction, all or nothing
  function replace(db, base, range, file) {
    return new Promise(function (resolve, reject) {
      const tx = db.transaction('b', 'readwrite'), os = tx.objectStore('b'), keys = os.getAllKeys(range);
      keys.onsuccess = function () {
        for (const k of keys.result) if (KEY.test(String(k).slice(base.length))) os.delete(k);
        for (const b of file.blobs) os.put({ counter: 1, crc: crc32(b.bytes), bytes: b.bytes }, base + b.slot + 'a');
        for (const r of file.regions) os.put({ world: r.world, rx: r.rx, rz: r.rz, counter: 1, crc: crc32(r.bytes), bytes: r.bytes }, base + 'reg:' + r.world + ':' + r.rx + ':' + r.rz + ':a');
      };
      tx.oncomplete = function () { resolve(); };
      tx.onerror = tx.onabort = function () { reject(tx.error || new Error('the store refused')); };
    });
  }
  // Active world seed from an LWD1 directory blob (slot 4, 832 bytes) or HOME's legacy small slot 12.
  // Returns { text, seed, name, ver } or null. Pure ASCII output only.
  function readSeed(dirBytes, slots, cartId) {
    const u = dirBytes instanceof Uint8Array ? dirBytes : (dirBytes instanceof ArrayBuffer ? new Uint8Array(dirBytes) : null);
    if (u && u.length === 832) {
      const dv = new DataView(u.buffer, u.byteOffset, u.byteLength);
      const magic = dv.getInt32(0, true), ver = dv.getInt32(4, true), count = dv.getInt32(8, true);
      if (magic === 0x3144574C && ver === 1 && count >= 1 && count <= 12) {
        let h = 17;
        for (let i = 0; i < 208; i++) {
          if (i !== 7) { h = (h * 31 + dv.getInt32(i * 4, true) + i) % 2147483648; if (h < 0) h += 2147483648; }
        }
        if (dv.getInt32(28, true) === h) {
          let best = null, bestOrd = -2147483649;
          for (let i = 0; i < count; i++) {
            const base = 64 + i * 64, w = base >> 2;
            const wver = dv.getInt32((w + 2) * 4, true), seed = dv.getInt32((w + 3) * 4, true), ord = dv.getInt32((w + 4) * 4, true);
            const nlen = dv.getInt32((w + 7) * 4, true), slen = dv.getInt32((w + 8) * 4, true);
            if (wver < 1 || wver > 9999 || seed < -1 || seed >= 1073741824 || nlen < 0 || nlen > 12 || slen < 0 || slen > 12) { best = null; break; }
            if (ord > bestOrd) { bestOrd = ord; best = { base: base, ver: wver, seed: seed, nlen: nlen, slen: slen }; }
          }
          if (best && best.seed >= 0) {
            let name = '', text = '';
            for (let k = 0; k < best.nlen; k++) { const c = u[best.base + 36 + k]; if (c >= 0x20 && c <= 0x7e) name += String.fromCharCode(c); }
            for (let k = 0; k < best.slen; k++) { const c = u[best.base + 48 + k]; if (c >= 0x20 && c <= 0x7e) text += String.fromCharCode(c); }
            return { text: text || String(best.seed), seed: best.seed, name: name.trim() || 'WORLD', ver: best.ver };
          }
        }
      }
    }
    if (cartId === 'cairnlight' && Array.isArray(slots) && slots.length > 12) {
      const s12 = slots[12];
      if (typeof s12 === 'number' && (s12 | 0) === s12 && s12 > 0 && s12 < 1073741824) {
        return { text: String(s12), seed: s12, name: 'HOME', ver: 1 };
      }
    }
    return null;
  }
  function fileName(id, d) {
    const two = function (n) { return (n < 10 ? '0' : '') + n; };
    return id + '-worlds-' + d.getFullYear() + '-' + two(d.getMonth() + 1) + '-' + two(d.getDate()) + '-' + two(d.getHours()) + two(d.getMinutes()) + two(d.getSeconds()) + '.txt';
  }

  const api = { FORMAT: FORMAT, VERSION: VERSION, MAX_CHARS: MAX_CHARS, TOO_BIG: TOO_BIG, build: build, read: read, readSeed: readSeed, collect: collect, replace: replace, fileName: fileName };
  if (typeof module === 'object' && module && module.exports) module.exports = api;
  else { const EP = root.EP = root.EP || {}; EP.WorldFile = api; }
})(typeof window !== 'undefined' ? window : this);
