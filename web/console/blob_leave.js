// blob_leave.js - the save of the last moment. A page that is being left (reload, closed tab, another game) cannot be sure that the browser finishes an IndexedDB write that was
// started in its last moment: on a busy machine it can be dropped for good. localStorage is written in the very call. So the bytes of a big save (blob_save) that still
// wait, or whose write has not answered yet, are also put there when the page is left, one entry for each slot of the game, and the next start of the game takes them if they
// follow what the store holds. Pure rules over a localStorage-like object (getItem, setItem, removeItem, key, length): no page, no IndexedDB. app.js uses it;
// console/tests/blob_leave_test.cjs checks it (console/tests/blob_leave_page_test.cjs checks the wiring).
//
// An entry (key: <base>ls:<slot>, base = the page's prefix + "blob:" + the game's id + ":") is the JSON text {"v":1,"c":counter,"n":length,"k":crc32,"p":line,"f":from,"b":base64}. The
// counter is the number the save has in the store (what blobPut writes). from: the number of the first save the game made while this page was being left (0 or missing: not known); when
// the store's newest copy is one of those, the entry takes its place there, and the copy from before the leaving stays.
//
// The line: [[counter, crc32], ...], what the store may hold when this entry is the next save of the same game: what it held when the page read it ([0, 0]: nothing) and every save the
// page has given to it since. A number alone does not say "newer": another tab, an older version of this page or an import (whose saves count from 1) may have saved after this
// entry was made, under a lower number. So an entry is taken only over a store that holds one of its line; over anything else it is of another line, and then no entry of the
// game is taken (its slots belong together). What is refused costs the last moment, as if there were no entries; what would be taken wrongly could cost a world.
//
// All or nothing: the slots of one leave are put together or not at all, for the same reason.
//
// Limits, chosen: localStorage holds about 5 MB for the whole page (as UTF-16: roughly 5 million characters of text) and the drafts, the small saves and the region journal live
// there too. An entry may hold what a big save may hold at all (131072 bytes, the most blob_save takes), which is 175 thousand characters of text. All entries of the page together
// take at most 655360 characters (an eighth of the room: three saves of the largest size, or many small ones). A write that localStorage refuses (full, switched off) costs this
// safety and nothing else: nothing is thrown, no other key is removed to make room. The other way round every other key goes first: app.js takes all entries out (dropAll) when a
// text, a small save or a region does not fit beside them.
(function (root) {
  'use strict';
  const VERSION = 1, MAX_BYTES = 131072, MAX_CHARS = 655360, SLOTS = 16, LINE = 16;
  let crcTable = null;
  function crc32(u8) {
    if (!crcTable) { crcTable = new Uint32Array(256); for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320 ^ (c >>> 1)) : (c >>> 1); crcTable[n] = c >>> 0; } }
    let c = 0xFFFFFFFF;
    for (let i = 0; i < u8.length; i++) c = crcTable[(c ^ u8[i]) & 255] ^ (c >>> 8);
    return (c ^ 0xFFFFFFFF) >>> 0;
  }
  function toText(u8) { let s = ''; for (let i = 0; i < u8.length; i += 8192) s += String.fromCharCode.apply(null, u8.subarray(i, i + 8192)); return btoa(s); }
  function toBytes(b64) { const s = atob(b64), u = new Uint8Array(s.length); for (let i = 0; i < s.length; i++) u[i] = s.charCodeAt(i); return u; }
  function u32(v) { return typeof v === 'number' && (v >>> 0) === v; }
  function key(base, slot) { return base + 'ls:' + slot; }
  // crc: the checksum when the caller has it already
  function encode(counter, bytes, line, crc, from) { return JSON.stringify({ v: VERSION, c: counter, n: bytes.length, k: crc === undefined ? crc32(bytes) : crc, p: line, f: from || 0, b: toText(bytes) }); }
  // the entry a text holds ({ counter, crc, line, bytes, from }), or null when it does not check out (damaged, cut, from another version)
  function decode(text) {
    try {
      const o = JSON.parse(text);
      if (!o || o.v !== VERSION || !u32(o.c) || o.c < 1 || typeof o.b !== 'string' || !u32(o.n) || o.n > MAX_BYTES) return null;
      if (!Array.isArray(o.p) || o.p.length < 1 || o.p.length > LINE || !o.p.every(function (x) { return Array.isArray(x) && x.length === 2 && u32(x[0]) && u32(x[1]); })) return null;
      const u = toBytes(o.b);
      if (u.length !== o.n || crc32(u) !== o.k) return null;
      return { counter: o.c, crc: o.k, line: o.p, bytes: u, from: u32(o.f) ? o.f : 0 };
    } catch (e) { return null; }
  }
  function slotOk(slot) { return (slot >>> 0) === slot && slot < SLOTS; }
  function read(ls, base, slot) { try { return ls.getItem(key(base, slot)); } catch (e) { return null; } }
  function remove(ls, base, slot) { try { ls.removeItem(key(base, slot)); } catch (e) { /* ignore */ } }
  // the keys of all entries of the page, every game: keys that begin with pageBase and end in ":ls:<n>"
  function keysOf(ls, pageBase) {
    const out = [];
    try { for (let i = 0; i < ls.length; i++) { const k = ls.key(i); if (k && k.indexOf(pageBase) === 0 && /:ls:\d+$/.test(k)) out.push(k); } } catch (e) { /* what cannot be listed is not there */ }
    return out;
  }
  // ---- the line (a list the page keeps for each slot it plays) ----
  function pair(rec) { return rec ? [rec.counter, rec.crc] : [0, 0]; }   // rec: { counter, crc }, or null for a store that holds nothing
  function lineAdd(line, rec) { line.push(pair(rec)); if (line.length > LINE) line.shift(); return line; }
  // Put the saves of one leave there, parts: [{ slot, counter, bytes, line, crc, from }], all of them or none. true: they are there. false: they are not, and none of the game's slots has
  // an entry any more (one that stayed from an earlier leave would stand beside slots of a later moment). Never throws, never removes a key of anything else.
  // A slot whose entry holds this very save already keeps it (the page leaves twice: hidden, then closed).
  function putAll(ls, pageBase, base, parts) {
    if (!ls || !parts.length) return false;
    let ok = true;
    try {
      const todo = [];
      let chars = 0;
      const mine = {};
      for (const p of parts) {
        if (!slotOk(p.slot) || !u32(p.counter) || p.counter < 1 || !(p.bytes instanceof Uint8Array) || p.bytes.length > MAX_BYTES || !Array.isArray(p.line) || !p.line.length) { ok = false; break; }
        const k = key(base, p.slot), crc = p.crc === undefined ? crc32(p.bytes) : p.crc, was = ls.getItem(k);
        const m = was === null ? null : /^\{"v":1,"c":(\d+),"n":(\d+),"k":(\d+),/.exec(was);
        mine[k] = true;
        if (m && +m[1] === p.counter && +m[2] === p.bytes.length && +m[3] === crc) { chars += was.length; continue; }
        const text = encode(p.counter, p.bytes, p.line, crc, p.from);
        chars += text.length; todo.push([k, text]);
      }
      if (ok) keysOf(ls, pageBase).forEach(function (k) { if (!mine[k]) chars += (ls.getItem(k) || '').length; });
      if (chars > MAX_CHARS) ok = false;
      if (ok) todo.forEach(function (x) { ls.setItem(x[0], x[1]); });
    } catch (e) { ok = false; }
    if (!ok) dropGame(ls, base);
    return ok;
  }
  // The entry of a slot: { counter, crc, line, bytes }, or null (none; a damaged one is removed here and counts as none).
  function take(ls, base, slot) {
    if (!ls || !slotOk(slot)) return null;
    const t = read(ls, base, slot);
    if (t === null) return null;
    const e = decode(t);
    if (!e) remove(ls, base, slot);
    return e;
  }
  // The write of `counter` was answered: the entry goes when it is not newer than that (a newer entry is a save that has not been answered yet). counter undefined: it goes.
  function drop(ls, base, slot, counter) {
    if (!ls || !slotOk(slot)) return;
    const t = read(ls, base, slot);
    if (t === null) return;
    const m = counter === undefined ? null : /^\{"v":1,"c":(\d+),/.exec(t);
    if (!m || +m[1] <= counter) remove(ls, base, slot);
  }
  function dropGame(ls, base) { for (let s = 0; s < SLOTS; s++) drop(ls, base, s); }
  // every entry of the page: another key needs the room. The number of entries taken out
  function dropAll(ls, pageBase) {
    const ks = keysOf(ls, pageBase);
    ks.forEach(function (k) { try { ls.removeItem(k); } catch (e) { /* ignore */ } });
    return ks.length;
  }
  // What the next start does with the entry of a slot, given the best copy of the store ({ counter, crc }; null: the store holds nothing for the slot): 'use' (it follows that copy: give
  // it to the game and write it), 'drop' (the store has this very save), 'other' (the store holds something this entry does not know: no entry of the game may be used), 'none'.
  function decide(entry, best) {
    if (!entry) return 'none';
    const c = best ? best.counter : 0, k = best ? best.crc : 0;
    if (best && c === entry.counter && k === entry.crc) return 'drop';
    return c < entry.counter && entry.line.some(function (x) { return x[0] === c && x[1] === k; }) ? 'use' : 'other';
  }
  const api = { putAll: putAll, take: take, drop: drop, dropGame: dropGame, dropAll: dropAll, decide: decide, lineAdd: lineAdd, pair: pair, key: key, encode: encode, decode: decode, crc32: crc32, MAX_BYTES: MAX_BYTES, MAX_CHARS: MAX_CHARS, SLOTS: SLOTS, LINE: LINE };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.EmberBlobLeave = api;
})(typeof window !== 'undefined' ? window : this);
