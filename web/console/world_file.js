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
  const WD_MAGIC = 0x3144574C, WD_VER = 1, WD_HOME_ID = 4000, WD_HOME_SLOT = 3, WD_DIR_SLOT = 4, WD_SLOT0 = 5, WD_SLOT_COUNT = 11, WD_MAX = 12, WD_REC = 64, WD_IMG = 832, WD_NAME = 12, WD_SEEDS = 1073741824, WD_ID_MAX = 1048576;
  const SAVE_MAGIC = 0x31474C43, EXT_MAGIC = 0x57444531, HDR_BYTES = 8192, EXT0 = 1900;
  const WF_ID = 0, WF_SLOT = 1, WF_VER = 2, WF_SEED = 3, WF_ORD = 4, WF_DAY = 5, WF_FLAGS = 6, WF_NLEN = 7, WF_SLEN = 8, WF_FIRES = 15;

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
  // A region names its world in its own bytes ("ER", the format, then the world's number in 8 bytes: console_vox_region.hpp), and the core takes none that names another world than the one it is kept under:
  // it calls it damaged, and the land there has neither its blocks nor its crates. So the number a world gets here is written into each of its regions; the check sum is made of these bytes, after that.
  // (A file made from a browser in which a world was once added without this has regions with the number from before: they come right the same way.)
  function regionFor(bytes, world) {
    const u = new Uint8Array(bytes);
    if (u.length >= 19 && u[0] === 0x45 && u[1] === 0x52) new DataView(u.buffer).setBigInt64(3, BigInt(world), true);
    return u;
  }
  function regionRec(r) { const b = regionFor(r.bytes, r.world); return { world: r.world, rx: r.rx, rz: r.rz, counter: 1, crc: crc32(b), bytes: b }; }
  // the worlds of the file in the place of the cart's own: one transaction, all or nothing
  // Every region is kept twice (region_store.js): the second copy is made by its first change. So a land needs twice its size, and what does not have that room here could never
  // be changed again, and nor could the land beside it. It is refused before anything is written, with what it needs and what there is (MAX_TOTAL of region_store.js, for all worlds of a cart).
  function landNeeds(regions) { let n = 0; for (const r of regions) n += 2 * r.bytes.length; return n; }
  function noRoom(needs, here) {
    if (needs + here <= MAX_TOTAL) return '';
    const mb = function (n) { return Math.ceil(n / 1048576) + ' MB'; };
    return 'it does not fit. ' + (here > 0 ? 'Together with the worlds that are here it needs ' : 'It needs ') + mb(needs + here) + ', and there is room for ' + mb(MAX_TOTAL) + ' (everything that is built is kept twice, for safety)';
  }
  // why the worlds of the file cannot take the place of all that is here, or ''
  function replaceProblem(file) { return noRoom(landNeeds(file.regions), 0); }
  function replace(db, base, range, file) {
    const problem = replaceProblem(file);
    if (problem) return Promise.reject(new Error(problem));
    return new Promise(function (resolve, reject) {
      const tx = db.transaction('b', 'readwrite'), os = tx.objectStore('b'), keys = os.getAllKeys(range);
      keys.onsuccess = function () {
        for (const k of keys.result) if (KEY.test(String(k).slice(base.length))) os.delete(k);
        for (const b of file.blobs) os.put({ counter: 1, crc: crc32(b.bytes), bytes: b.bytes }, base + b.slot + 'a');
        for (const r of file.regions) os.put(regionRec(r), base + 'reg:' + r.world + ':' + r.rx + ':' + r.rz + ':a');
      };
      tx.oncomplete = function () { resolve(); };
      tx.onerror = tx.onabort = function () { reject(tx.error || new Error('the store refused')); };
    });
  }
  function dirSum(dv) {
    let h = 17;
    for (let i = 0; i < WD_IMG / 4; i++) {
      if (i !== 7) { h = (h * 31 + dv.getInt32(i * 4, true) + i) % 2147483648; if (h < 0) h += 2147483648; }
    }
    return h;
  }
  function asBytes(b) { return b instanceof Uint8Array ? b : (b instanceof ArrayBuffer ? new Uint8Array(b) : null); }
  function asciiSlice(u, off, n) {
    let s = '';
    for (let k = 0; k < n; k++) { const c = u[off + k]; if (c >= 0x20 && c <= 0x7e) s += String.fromCharCode(c); }
    return s;
  }
  function dirHeaderStatus(dirBytes) {
    const u = asBytes(dirBytes);
    if (!u || u.length === 0) return 'none';
    if (u.length >= 8) {
      const dv = new DataView(u.buffer, u.byteOffset, u.byteLength);
      if (dv.getInt32(0, true) === WD_MAGIC && dv.getInt32(4, true) > WD_VER) return 'newer';
    }
    return parseDir(u) ? 'ok' : 'bad';
  }
  // Parse and validate an LWD1 directory blob (slot 4, 832 bytes). Returns structured info or null.
  function parseDir(dirBytes) {
    const u = asBytes(dirBytes);
    if (!u || u.length !== WD_IMG) return null;
    const dv = new DataView(u.buffer, u.byteOffset, u.byteLength);
    if (dv.getInt32(0, true) !== WD_MAGIC || dv.getInt32(4, true) !== WD_VER) return null;
    const count = dv.getInt32(8, true), nextId = dv.getInt32(12, true), clock = dv.getInt32(20, true);
    if (count < 1 || count > WD_MAX || nextId <= WD_HOME_ID || nextId > WD_HOME_ID + WD_ID_MAX) return null;
    if (dv.getInt32(28, true) !== dirSum(dv)) return null;
    const usedSlots = new Set(), seenIds = new Set(), records = [];
    for (let i = 0; i < count; i++) {
      const base = WD_REC + i * WD_REC, w = base >> 2;
      const id = dv.getInt32((w + WF_ID) * 4, true), slot = dv.getInt32((w + WF_SLOT) * 4, true);
      const ver = dv.getInt32((w + WF_VER) * 4, true), seed = dv.getInt32((w + WF_SEED) * 4, true);
      const ord = dv.getInt32((w + WF_ORD) * 4, true), day = dv.getInt32((w + WF_DAY) * 4, true);
      const flags = dv.getInt32((w + WF_FLAGS) * 4, true), nlen = dv.getInt32((w + WF_NLEN) * 4, true);
      const slen = dv.getInt32((w + WF_SLEN) * 4, true), fires = dv.getInt32((w + WF_FIRES) * 4, true);
      if (i === 0) { if (id !== WD_HOME_ID || slot !== WD_HOME_SLOT) return null; }
      else {
        if (id <= WD_HOME_ID || id >= nextId || slot < WD_SLOT0 || slot >= WD_SLOT0 + WD_SLOT_COUNT || usedSlots.has(slot) || seenIds.has(id) || seed < 0) return null;
        usedSlots.add(slot);
      }
      if (ver < 1 || ver > 9999 || seed < -1 || seed >= WD_SEEDS || nlen < 0 || nlen > WD_NAME || slen < 0 || slen > WD_NAME) return null;
      seenIds.add(id);
      records.push({ index: i, base: base, id: id, slot: slot, ver: ver, seed: seed, ord: ord, day: day, flags: flags, fires: fires, nlen: nlen, slen: slen,
        name: asciiSlice(u, base + 36, nlen), text: asciiSlice(u, base + 48, slen), isHome: i === 0 });
    }
    const eraseSlot = dv.getInt32(32, true), eraseId = dv.getInt32(36, true);
    if (eraseSlot === 0) { if (eraseId !== 0) return null; }
    else if (eraseSlot === WD_HOME_SLOT) { if (eraseId !== WD_HOME_ID) return null; }
    else if (eraseSlot < WD_SLOT0 || eraseSlot >= WD_SLOT0 + WD_SLOT_COUNT || usedSlots.has(eraseSlot) || eraseId <= WD_HOME_ID || eraseId >= nextId || seenIds.has(eraseId)) return null;
    return { bytes: u, count: count, nextId: nextId, clock: clock, eraseSlot: eraseSlot, eraseId: eraseId, records: records };
  }
  function isLongLandBlock(u) {
    if (!u || u.length < HDR_BYTES) return false;
    const dv = new DataView(u.buffer, u.byteOffset, u.byteLength);
    return dv.getInt32(0, true) === SAVE_MAGIC && dv.getInt32(4, true) === 4 && dv.getInt32((EXT0 - 1) * 4, true) === EXT_MAGIC && dv.getInt32(EXT0 * 4, true) === 3;
  }
  function makeEmptyDir(homeBlockBytes) {
    const u = new Uint8Array(WD_IMG), dv = new DataView(u.buffer);
    dv.setInt32(0, WD_MAGIC, true); dv.setInt32(4, WD_VER, true); dv.setInt32(8, 1, true); dv.setInt32(12, WD_HOME_ID + 1, true); dv.setInt32(20, 1, true);
    const w = WD_REC >> 2;
    let seed = -1, ver = 1;
    const hb = asBytes(homeBlockBytes);
    if (isLongLandBlock(hb)) {
      const hdv = new DataView(hb.buffer, hb.byteOffset, hb.byteLength);
      const bs = hdv.getInt32((EXT0 + 13) * 4, true), bv = hdv.getInt32((EXT0 + 14) * 4, true);
      if (bs >= 0 && bs < WD_SEEDS) seed = bs;
      if (bv >= 1 && bv <= 9999) ver = bv;
    }
    dv.setInt32((w + WF_ID) * 4, WD_HOME_ID, true); dv.setInt32((w + WF_SLOT) * 4, WD_HOME_SLOT, true);
    dv.setInt32((w + WF_VER) * 4, ver, true); dv.setInt32((w + WF_SEED) * 4, seed, true);
    dv.setInt32((w + WF_NLEN) * 4, 4, true);
    for (let k = 0; k < 4; k++) u[WD_REC + 36 + k] = 'HOME'.charCodeAt(k);
    if (seed >= 0) {
      const st = String(seed);
      dv.setInt32((w + WF_SLEN) * 4, st.length, true);
      for (let k = 0; k < st.length && k < WD_NAME; k++) u[WD_REC + 48 + k] = st.charCodeAt(k);
    }
    dv.setInt32(28, dirSum(dv), true);
    return u;
  }
  // List the worlds named in a parsed worlds file's LWD1 directory (slot 4), most recently played first.
  function listWorlds(file) {
    const dirRec = file && Array.isArray(file.blobs) ? file.blobs.find(function (b) { return b.slot === WD_DIR_SLOT; }) : null;
    const dir = dirRec ? parseDir(dirRec.bytes) : null;
    if (!dir) return [];
    return dir.records.slice().sort(function (a, b) { return b.ord !== a.ord ? b.ord - a.ord : a.index - b.index; }).map(function (r) {
      return { id: r.id, slot: r.slot, ver: r.ver, seed: r.seed, ord: r.ord, day: r.day, flags: r.flags, fires: r.fires,
        name: r.name.trim() || (r.isHome ? 'HOME' : 'WORLD'), text: r.text || (r.seed >= 0 ? String(r.seed) : ''), isHome: r.isHome };
    });
  }
  function mergeFail(m) { return { ok: false, error: m, plan: null }; }
  // Plan a single-world merge from `file` into `existing` ({ blobs, regions, needs? }) without modifying any existing world; needs: the room the land here needs (merge counts it).
  // Non-HOME worlds (and HOME when an existing HOME is already present) are assigned a fresh id and slot 5..15.
  function mergeWorld(existing, file, worldId) {
    const exBlobs = existing && Array.isArray(existing.blobs) ? existing.blobs : [];
    const exRegions = existing && Array.isArray(existing.regions) ? existing.regions : [];
    const fBlobs = file && Array.isArray(file.blobs) ? file.blobs : [];
    const fRegions = file && Array.isArray(file.regions) ? file.regions : [];
    const fileDirRec = fBlobs.find(function (b) { return b.slot === WD_DIR_SLOT; });
    const fileDir = fileDirRec ? parseDir(fileDirRec.bytes) : null;
    if (!fileDir) return mergeFail('the file does not contain a world list');
    if (typeof worldId !== 'number' || (worldId | 0) !== worldId) return mergeFail('that world id is not valid');
    const src = fileDir.records.find(function (r) { return r.id === worldId; });
    if (!src) return mergeFail('that world is not in the file');
    const exDirRec = exBlobs.find(function (b) { return b.slot === WD_DIR_SLOT; });
    let exDir = null;
    if (exDirRec && exDirRec.bytes && exDirRec.bytes.length > 0) {
      const st = dirHeaderStatus(exDirRec.bytes);
      if (st === 'newer') return mergeFail('this browser\'s world list was made by a newer version');
      exDir = parseDir(exDirRec.bytes);
      if (!exDir) return mergeFail('this browser\'s world list is damaged; use Replace import instead');
    } else {
      const homeRec = exBlobs.find(function (b) { return b.slot === WD_HOME_SLOT; });
      exDir = parseDir(makeEmptyDir(homeRec ? homeRec.bytes : null));
    }
    const srcBlobRec = fBlobs.find(function (b) { return b.slot === src.slot; });
    const hasExistingHome = exBlobs.some(function (b) { return b.slot === WD_HOME_SLOT && b.bytes && b.bytes.length > 0; }) ||
      exRegions.some(function (r) { return r.world === String(WD_HOME_ID); }) || exDir.records[0].seed >= 0;
    const replaceHome = src.isHome && !hasExistingHome;
    const outDir = new Uint8Array(exDir.bytes), dv = new DataView(outDir.buffer);
    let maxOrd = exDir.clock;
    for (const r of exDir.records) if (r.ord > maxOrd) maxOrd = r.ord;
    const newClock = maxOrd < 2147483647 ? maxOrd + 1 : 2147483647;
    let newId = WD_HOME_ID, newSlot = WD_HOME_SLOT, blobBytes = null;
    if (replaceHome) {
      if (srcBlobRec) {
        blobBytes = new Uint8Array(srcBlobRec.bytes);
        if (isLongLandBlock(blobBytes)) {
          const bdv = new DataView(blobBytes.buffer);
          if (src.seed >= 0 && bdv.getInt32((EXT0 + 13) * 4, true) !== src.seed) return mergeFail('the world save does not match its directory entry');
          bdv.setInt32((EXT0 + 17) * 4, WD_HOME_ID, true);
        }
      }
      outDir.set(fileDir.bytes.subarray(src.base, src.base + WD_REC), WD_REC);
      const w = WD_REC >> 2;
      dv.setInt32(20, newClock, true);
      dv.setInt32((w + WF_ID) * 4, WD_HOME_ID, true);
      dv.setInt32((w + WF_SLOT) * 4, WD_HOME_SLOT, true);
      dv.setInt32((w + WF_ORD) * 4, newClock, true);
    } else {
      if (src.seed < 0) return mergeFail('that world has not been started yet');
      if (exDir.count >= WD_MAX) return mergeFail('all 12 world slots are already full');
      const usedSlots = new Set();
      for (const r of exDir.records) usedSlots.add(r.slot);
      if (exDir.eraseSlot) usedSlots.add(exDir.eraseSlot);
      for (const b of exBlobs) if (b.slot >= WD_SLOT0 && b.slot < WD_SLOT0 + WD_SLOT_COUNT && b.bytes && b.bytes.length > 0) usedSlots.add(b.slot);
      newSlot = -1;
      for (let s = WD_SLOT0; s < WD_SLOT0 + WD_SLOT_COUNT; s++) { if (!usedSlots.has(s)) { newSlot = s; break; } }
      if (newSlot < 0) return mergeFail('no free world slot is available');
      newId = Math.max(exDir.nextId, WD_HOME_ID + 1);
      for (const r of exRegions) {
        if (/^[1-9]\d*$/.test(r.world)) {
          const wv = Number(r.world);
          if (wv > WD_HOME_ID && wv < WD_HOME_ID + WD_ID_MAX && wv >= newId) newId = wv + 1;
        }
      }
      if (newId >= WD_HOME_ID + WD_ID_MAX) return mergeFail('no free world id is available');
      if (srcBlobRec) {
        blobBytes = new Uint8Array(srcBlobRec.bytes);
        if (!isLongLandBlock(blobBytes)) return mergeFail('only Long Land v4 world saves can be added as a separate world; use Replace import instead');
        const bdv = new DataView(blobBytes.buffer);
        if (bdv.getInt32((EXT0 + 13) * 4, true) !== src.seed) return mergeFail('the world save does not match its directory entry');
        bdv.setInt32((EXT0 + 17) * 4, newId, true);
      }
      const dstBase = WD_REC + exDir.count * WD_REC, w = dstBase >> 2;
      outDir.set(fileDir.bytes.subarray(src.base, src.base + WD_REC), dstBase);
      dv.setInt32(8, exDir.count + 1, true);
      dv.setInt32(12, newId + 1, true);
      dv.setInt32(20, newClock, true);
      dv.setInt32((w + WF_ID) * 4, newId, true);
      dv.setInt32((w + WF_SLOT) * 4, newSlot, true);
      dv.setInt32((w + WF_ORD) * 4, newClock, true);
    }
    dv.setInt32(28, dirSum(dv), true);
    if (!parseDir(outDir)) return mergeFail('could not build a valid world list');
    const srcWorld = String(src.id), dstWorld = String(newId);
    const regions = [];
    for (const r of fRegions) if (r.world === srcWorld) regions.push({ world: dstWorld, rx: r.rx, rz: r.rz, bytes: regionFor(r.bytes, dstWorld) });
    const problem = noRoom(landNeeds(regions), existing && typeof existing.needs === 'number' ? existing.needs : landNeeds(exRegions));
    if (problem) return mergeFail(problem);
    return { ok: true, error: '', plan: { worldId: newId, oldId: src.id, newSlot: newSlot, replacedHome: replaceHome, name: src.name.trim() || (src.isHome ? 'HOME' : 'WORLD'), dirBytes: outDir, blob: blobBytes ? { slot: newSlot, bytes: blobBytes } : null, regions: regions } };
  }
  // Merge one world from `file` into the store in a single readwrite transaction, preserving all existing worlds and slot 4 ping-pong copies.
  function merge(db, base, range, file, worldId) {
    return new Promise(function (resolve, reject) {
      let settled = null, rejected = false;
      const tx = db.transaction('b', 'readwrite'), os = tx.objectStore('b'), best = new Map();
      const dirCopies = { aCounter: -1, bCounter: -1, maxCounter: 0, hasRaw: false };
      const slotCopies = new Map();
      const cur = os.openCursor(range);
      cur.onsuccess = function () {
        const c = cur.result;
        if (c) {
          const m = KEY.exec(String(c.key).slice(base.length));
          if (m) {
            const blob = m[1] !== undefined, id = blob ? 'B' + m[1] : 'R' + m[3] + ':' + m[4] + ':' + m[5];
            const rawBytes = bytesOf(c.value);
            const rawCounter = c.value && (c.value.counter >>> 0) === c.value.counter ? c.value.counter : 0;
            const g = good(c.value, blob ? MAX_BLOB : MAX_REGION), was = best.get(id);
            const len = rawBytes ? rawBytes.length : 0;
            if (!was) best.set(id, { m: m, blob: blob, rec: g, most: len, sum: len });
            else { if (g && (!was.rec || g.counter > was.rec.counter)) was.rec = g; was.most = Math.max(was.most, len); was.sum += len; }
            if (blob) {
              const s = +m[1];
              let sc = slotCopies.get(s);
              if (!sc) { sc = { maxCounter: 0, hasB: false }; slotCopies.set(s, sc); }
              if (rawCounter > sc.maxCounter) sc.maxCounter = rawCounter;
              if (m[2] === 'b') sc.hasB = true;
              if (s === WD_DIR_SLOT) {
                if (rawBytes && rawBytes.length > 0) dirCopies.hasRaw = true;
                if (rawCounter > dirCopies.maxCounter) dirCopies.maxCounter = rawCounter;
                if (g && m[2] === 'a') dirCopies.aCounter = g.counter;
                if (g && m[2] === 'b') dirCopies.bCounter = g.counter;
              }
            }
          }
          c.continue();
          return;
        }
        const existing = { blobs: [], regions: [], needs: 0 };
        for (const e of best.values()) {
          if (!e.blob) existing.needs += e.rec ? 2 * e.most : e.sum;               // (a damaged region stays as it is: it is never written over)
          if (!e.rec || e.rec.bytes.length === 0) continue;
          if (e.blob) existing.blobs.push({ slot: +e.m[1], bytes: e.rec.bytes });
          else existing.regions.push({ world: e.m[3], rx: +e.m[4], rz: +e.m[5], counter: e.rec.counter, bytes: e.rec.bytes });
        }
        if (dirCopies.hasRaw && !existing.blobs.some(function (b) { return b.slot === WD_DIR_SLOT; })) {
          rejected = true;
          if (typeof tx.abort === 'function') try { tx.abort(); } catch (e) {}
          reject(new Error('this browser\'s world list is damaged; use Replace import instead'));
          return;
        }
        const res = mergeWorld(existing, file, worldId);
        if (!res.ok) {
          rejected = true;
          if (typeof tx.abort === 'function') try { tx.abort(); } catch (e) {}
          reject(new Error(res.error));
          return;
        }
        const plan = res.plan;
        settled = plan;
        const dirTarget = dirCopies.aCounter <= dirCopies.bCounter ? 'a' : 'b';
        os.put({ counter: dirCopies.maxCounter + 1, crc: crc32(plan.dirBytes), bytes: plan.dirBytes }, base + WD_DIR_SLOT + dirTarget);
        if (plan.blob) {
          const sc = slotCopies.get(plan.blob.slot) || { maxCounter: 0, hasB: false };
          os.put({ counter: sc.maxCounter + 1, crc: crc32(plan.blob.bytes), bytes: plan.blob.bytes }, base + plan.blob.slot + 'a');
          if (sc.hasB) os.delete(base + plan.blob.slot + 'b');
        }
        for (const r of plan.regions) os.put({ world: r.world, rx: r.rx, rz: r.rz, counter: 1, crc: crc32(r.bytes), bytes: r.bytes }, base + 'reg:' + r.world + ':' + r.rx + ':' + r.rz + ':a');
      };
      tx.oncomplete = function () { if (!rejected) resolve(settled); };
      tx.onerror = tx.onabort = function () { if (!rejected) reject(tx.error || new Error('the store refused')); };
    });
  }
  // Active world seed from an LWD1 directory blob (slot 4, 832 bytes) or HOME's legacy small slot 12.
  // Returns { text, seed, name, ver } or null. Pure ASCII output only.
  function readSeed(dirBytes, slots, cartId) {
    const dir = parseDir(dirBytes);
    if (dir) {
      let best = null, bestOrd = -2147483649;
      for (const r of dir.records) if (r.ord > bestOrd) { bestOrd = r.ord; best = r; }
      if (best && best.seed >= 0) {
        return { text: best.text || String(best.seed), seed: best.seed, name: best.name.trim() || 'WORLD', ver: best.ver };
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

  const api = { FORMAT: FORMAT, VERSION: VERSION, MAX_CHARS: MAX_CHARS, MAX_TOTAL: MAX_TOTAL, replaceProblem: replaceProblem, TOO_BIG: TOO_BIG, build: build, read: read, readSeed: readSeed, listWorlds: listWorlds, mergeWorld: mergeWorld, collect: collect, replace: replace, merge: merge, fileName: fileName };
  if (typeof module === 'object' && module && module.exports) module.exports = api;
  else { const EP = root.EP = root.EP || {}; EP.WorldFile = api; }
})(typeof window !== 'undefined' ? window : this);
