// blob_leave.js - the save of the last moment. A page that is being left (reload, closed tab, another game) cannot be sure that the browser finishes an IndexedDB write that was
// started in its last moment: on a busy machine it can be dropped for good. localStorage is written in the very call. So the bytes of a big save (blob_save) that still wait,
// or whose write has not answered yet, are also put there when the page is left, one entry for each game and slot, and the next start of the game takes them if they are newer
// than what the store holds. Pure rules over a localStorage-like object (getItem, setItem, removeItem, key, length): no page, no IndexedDB. app.js uses it, and
// console/tests/blob_leave_test.cjs checks it (console/tests/blob_leave_page_test.cjs checks the wiring).
//
// An entry (key: <base>ls:<slot>, base = the page's prefix + "blob:" + the game's id + ":") is the JSON text {"v":1,"c":counter,"n":length,"k":crc32,"b":base64}. The counter is the
// number the save has in the store (what blobPut writes), so "newer" is the same comparison the store makes between its two copies.
//
// Limits, chosen: localStorage holds about 5 MB for the whole page (as UTF-16: roughly 5 million characters of text) and the drafts, the small saves and the region journal live
// there too. An entry may hold what a big save may hold at all (131072 bytes, the most blob_save takes; the world of the block game is up to that size, so a smaller limit would
// leave out the very game that needs this), which is 175 thousand characters of text. All entries of the page together take at most 655360 characters (an eighth of the room:
// three saves of the largest size, or many small ones), so a game with many slots cannot crowd the rest. Entries are short-lived (taken out when their write has been answered),
// so the room is used for moments only. A write that localStorage refuses (full, switched off) costs this safety and nothing else: nothing is thrown, nothing else is removed to
// make room. An entry above its limit is left to IndexedDB as before.
(function (root) {
  'use strict';
  const VERSION = 1, MAX_BYTES = 131072, MAX_CHARS = 655360, SLOTS = 16;
  let crcTable = null;
  function crc32(u8) {
    if (!crcTable) { crcTable = new Uint32Array(256); for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320 ^ (c >>> 1)) : (c >>> 1); crcTable[n] = c >>> 0; } }
    let c = 0xFFFFFFFF;
    for (let i = 0; i < u8.length; i++) c = crcTable[(c ^ u8[i]) & 255] ^ (c >>> 8);
    return (c ^ 0xFFFFFFFF) >>> 0;
  }
  function toText(u8) { let s = ''; for (let i = 0; i < u8.length; i += 8192) s += String.fromCharCode.apply(null, u8.subarray(i, i + 8192)); return btoa(s); }
  function toBytes(b64) { const s = atob(b64), u = new Uint8Array(s.length); for (let i = 0; i < s.length; i++) u[i] = s.charCodeAt(i); return u; }
  function key(base, slot) { return base + 'ls:' + slot; }
  function encode(counter, bytes) { return JSON.stringify({ v: VERSION, c: counter, n: bytes.length, k: crc32(bytes), b: toText(bytes) }); }
  // the entry a text holds ({ counter, bytes }), or null when it does not check out (damaged, cut, from another version)
  function decode(text) {
    try {
      const o = JSON.parse(text);
      if (!o || o.v !== VERSION || (o.c >>> 0) !== o.c || o.c < 1 || typeof o.b !== 'string' || (o.n >>> 0) !== o.n || o.n > MAX_BYTES) return null;
      const u = toBytes(o.b);
      if (u.length !== o.n || crc32(u) !== o.k) return null;
      return { counter: o.c, bytes: u };
    } catch (e) { return null; }
  }
  function slotOk(slot) { return (slot >>> 0) === slot && slot < SLOTS; }
  function read(ls, base, slot) { try { return ls.getItem(key(base, slot)); } catch (e) { return null; } }
  function remove(ls, base, slot) { try { ls.removeItem(key(base, slot)); } catch (e) { /* ignore */ } }
  // the characters all entries of the page (every game: keys that begin with pageBase and end in ":ls:<n>") hold now, without the one of `except`
  function used(ls, pageBase, except) {
    let t = 0;
    try {
      for (let i = 0; i < ls.length; i++) {
        const k = ls.key(i);
        if (!k || k === except || k.indexOf(pageBase) !== 0 || !/:ls:\d+$/.test(k)) continue;
        const v = ls.getItem(k);
        if (v) t += v.length;
      }
    } catch (e) { /* what cannot be counted is not counted */ }
    return t;
  }
  // Put the save of this slot there. 'put': written; 'kept': an entry of this number or a newer one is there already; 'big': over the limit of one entry; 'full': over the limit of
  // the page or the browser refused; 'none': no localStorage or a slot that does not exist. Never throws, never removes any other key.
  // An entry that is there and older is replaced; when the write is refused, the older one stays (it is still a true save, only an older one).
  function put(ls, pageBase, base, slot, counter, bytes) {
    if (!ls || !slotOk(slot) || (counter >>> 0) !== counter || counter < 1 || !(bytes instanceof Uint8Array)) return 'none';
    if (bytes.length > MAX_BYTES) return 'big';
    try {
      const k = key(base, slot), was = ls.getItem(k);
      if (was !== null) { const m = /^\{"v":1,"c":(\d+),/.exec(was); if (m && +m[1] >= counter && decode(was)) return 'kept'; }   // (a quick look first: the page leaves up to thirty times in a row)
      const text = encode(counter, bytes);
      if (used(ls, pageBase, k) + text.length > MAX_CHARS) return 'full';
      ls.setItem(k, text);
      return 'put';
    } catch (e) { return 'full'; }
  }
  // The entry of a slot: { counter, bytes }, or null (none; a damaged one is removed here and counts as none).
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
    if (counter === undefined) { remove(ls, base, slot); return; }
    const e = decode(t);
    if (!e || e.counter <= counter) remove(ls, base, slot);
  }
  function dropGame(ls, base) { for (let s = 0; s < SLOTS; s++) drop(ls, base, s); }
  // What the next start does with the entry of a slot, given the best copy of the store (counter, -1: none): 'use' (give it to the game and write it), 'drop' (the store holds the
  // same or a newer save), 'none'.
  function decide(entry, storeCounter) {
    if (!entry) return 'none';
    return entry.counter > storeCounter ? 'use' : 'drop';
  }
  const api = { put: put, take: take, drop: drop, dropGame: dropGame, decide: decide, key: key, encode: encode, decode: decode, crc32: crc32, MAX_BYTES: MAX_BYTES, MAX_CHARS: MAX_CHARS, SLOTS: SLOTS };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.EmberBlobLeave = api;
})(typeof window !== 'undefined' ? window : this);
