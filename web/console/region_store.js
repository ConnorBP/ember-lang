// region_store.js - the web side of the regions of an endless block world (console/core/console_vox_region.hpp; the native twin is console/native/region_store.hpp).
// The core hands over opaque bytes for a key (world, rx, rz); this keeps two records of each region ("a" and "b") with a check sum, in a key-value store: IndexedDB in
// the page (app.js), a model with cut-off points in the test (console/tests/region_store_test.cjs). A write replaces the record with the lower counter, in one put (a
// record is whole or not there), so a store cut off between its steps costs at most the save being made. Reading takes the newest record that checks out and is for this
// key; records that exist and none checks out make the region DAMAGED, and a damaged region is never written over. Backend: { get(key) -> Promise<{ok, v}>,
// put(key, value) -> Promise<0 stored | 1 failed | 2 full>, keys(prefix) -> Promise<[key]>, del(key) -> Promise<bool> }.
(function (root) {
  'use strict';
  const MAX_BYTES = 2 * 1024 * 1024;
  const MAX_TOTAL = 64 * 1024 * 1024;   // the most all the records of one cart may hold (both copies of every region, all worlds); the number of kRegTotalBytes in console/core/console_vox_region.hpp
  const MAX_WORLDS = 1024;              // the most worlds a list holds (kWorldsMax in console/core/console_vox_region.hpp)
  const SAVED_LIMIT_STATUS = 6;         // what the core is told when a write would pass it

  function crc32(u8) {
    let t = crc32.t;
    if (!t) { t = crc32.t = new Uint32Array(256); for (let n = 0; n < 256; n++) { let c = n; for (let k = 0; k < 8; k++) c = (c & 1) ? (0xEDB88320 ^ (c >>> 1)) : (c >>> 1); t[n] = c >>> 0; } }
    let c = 0xFFFFFFFF;
    for (let i = 0; i < u8.length; i++) c = t[(c ^ u8[i]) & 255] ^ (c >>> 8);
    return (c ^ 0xFFFFFFFF) >>> 0;
  }
  // a world is a 64 bit number handed over as two halves
  function worldString(lo, hi) { return BigInt.asIntN(64, (BigInt(hi >>> 0) << 32n) | BigInt(lo >>> 0)).toString(); }

  class RegionStore {
    // journal (optional): a synchronous key-value store (localStorage). A browser may drop an IndexedDB transaction that is started while the page is being reloaded or closed,
    // so every write is put into the journal first, in the same task as the call, and taken out when the store has it. A region read finds an entry that is newer than
    // the records (the transaction was dropped), takes it and writes it into the records. Best effort: a journal that is full or refuses costs nothing but this safety.
    constructor(backend, ns, journal) { this.b = backend; this.ns = (ns || '') + 'reg:'; this.jns = (ns || '') + 'regj:'; this.chain = Promise.resolve(); this.known = new Map(); this.j = journal || null; this.cap = MAX_TOTAL; this.sizes = null; this.loose = new Map(); this.handNo = 0; }
    // The regions whose newest bytes were handed over (handed(), before anything is waited for) and lie neither in the journal nor in the store yet: key -> the number of that hand-over.
    // The page asks before it keeps a save of the last moment (app.js lsWrite): that save speaks of these blocks.
    handed(world, rx, rz) { const no = ++this.handNo; this.loose.set(this.key(world, rx, rz, ''), no); return no; }
    held(world, rx, rz, no) { const k = this.key(world, rx, rz, ''); if (no !== undefined && this.loose.get(k) === no) this.loose.delete(k); }
    // The bytes of every record of this cart, read once (by the first read of a region) and kept up to date by the puts and the erases. A put that would take the total past
    // this.cap is refused (status 6: a region that is not stored yet is not stored, one that is stored may not grow past it; nothing stored is touched).
    async scanSizes() {
      if (this.sizes) return;
      const sizes = new Map();
      try {
        const ks = await this.b.keys(this.ns);
        for (const k of ks) {
          if (!/^-?\d+:-?\d+:-?\d+:[ab]$/.test(k.slice(this.ns.length))) continue;
          const r = await this.b.get(k);
          const u = r.ok && r.v && (r.v.bytes instanceof Uint8Array ? r.v.bytes : (r.v.bytes instanceof ArrayBuffer ? new Uint8Array(r.v.bytes) : null));
          if (u) sizes.set(k, u.length);
        }
      } catch (e) { /* a store that cannot be listed: no total is known, nothing is refused for it */ }
      this.sizes = sizes;
    }
    total() { let t = 0; if (this.sizes) for (const v of this.sizes.values()) t += v; return t; }
    jkey(world, rx, rz) { return this.jns + world + ':' + rx + ':' + rz; }
    jput(world, rx, rz, counter, crc, bytes) {
      if (!this.j) return false;
      try {
        let bin = '';
        for (let i = 0; i < bytes.length; i += 8192) bin += String.fromCharCode.apply(null, bytes.subarray(i, i + 8192));
        this.j.setItem(this.jkey(world, rx, rz), JSON.stringify({ w: world, x: rx, z: rz, c: counter, k: crc, b: btoa(bin) }));
        return true;
      } catch (e) { return false; /* full or refused */ }
    }
    jdrop(world, rx, rz, counter) {
      if (!this.j) return;
      try {
        const v = this.j.getItem(this.jkey(world, rx, rz));
        if (v === null) return;
        let o = null; try { o = JSON.parse(v); } catch (e) { /* damaged: dropped */ }
        if (!o || o.c === counter) this.j.removeItem(this.jkey(world, rx, rz));
      } catch (e) { /* ignore */ }
    }
    jget(world, rx, rz) {
      if (!this.j) return null;
      try {
        const v = this.j.getItem(this.jkey(world, rx, rz));
        if (v === null) return null;
        const o = JSON.parse(v);
        if (!o || o.w !== world || o.x !== rx || o.z !== rz || (o.c >>> 0) !== o.c || typeof o.b !== 'string') return null;
        const bin = atob(o.b), u = new Uint8Array(bin.length);
        for (let i = 0; i < bin.length; i++) u[i] = bin.charCodeAt(i);
        if (u.length === 0 || u.length > MAX_BYTES || crc32(u) !== o.k) return null;
        return { counter: o.c, bytes: u };
      } catch (e) { return null; }
    }
    key(world, rx, rz, c) { return this.ns + world + ':' + rx + ':' + rz + ':' + c; }
    // one job at a time, in the order they were asked (as the native thread does)
    run(fn) { const p = this.chain.then(fn, fn); this.chain = p.then(function () {}, function () {}); return p; }
    good(rec, world, rx, rz) {
      if (!rec || typeof rec !== 'object') return null;
      const u = rec.bytes instanceof Uint8Array ? rec.bytes : (rec.bytes instanceof ArrayBuffer ? new Uint8Array(rec.bytes) : null);
      if (!u || u.length > MAX_BYTES || (rec.counter >>> 0) !== rec.counter || rec.world !== world || rec.rx !== rx || rec.rz !== rz || crc32(u) !== rec.crc) return null;
      return { counter: rec.counter, bytes: u };
    }
    async readNow(world, rx, rz) {
      await this.scanSizes();
      const ra = await this.b.get(this.key(world, rx, rz, 'a')), rb = await this.b.get(this.key(world, rx, rz, 'b'));
      const a = ra.ok ? this.good(ra.v, world, rx, rz) : null, b = rb.ok ? this.good(rb.v, world, rx, rz) : null;
      const any = (ra.ok && ra.v != null) || (rb.ok && rb.v != null);
      const failed = !ra.ok || !rb.ok;
      let best = a && (!b || a.counter >= b.counter) ? a : b;
      const kk = this.key(world, rx, rz, '');
      const jr = this.jget(world, rx, rz);
      let rescued = null;
      if (jr && (!best || jr.counter > best.counter)) { best = rescued = jr; }   // a write that the browser dropped: the journal has the newer bytes
      else if (jr) this.jdrop(world, rx, rz, jr.counter);                         // the store has it: the entry is old
      if (best || (!any && !failed)) this.known.set(kk, { a: a ? a.counter : 0, b: b ? b.counter : 0, top: rescued ? rescued.counter : 0 }); else this.known.delete(kk);
      if (rescued) this.putKnown(world, rx, rz, rescued.bytes, this.known.get(kk), true).then(function () {}, function () {});   // (into the records, then out of the journal)
      // status for the core: 0 none stored, 1 stored, 2 damaged, 3 could not be read
      return { best: best, a: a, b: b, status: best ? 1 : (any ? 2 : (failed ? 3 : 0)), rescued: !!rescued };
    }
    read(world, rx, rz) { return this.run(() => this.readNow(world, rx, rz)); }
    // status for the core: 1 safe, 0 failed, 2 the store is full, 3 refused (damaged)
    // A region this store has read or written is written without reading it again: the put is then started in the same task as the call, which matters when the page is
    // being closed (a promise chain of microtasks runs to its end before the page goes, a read of the store does not).
    // no: what handed() gave for these bytes (may be left out)
    write(world, rx, rz, bytes, no) {
      const k = this.known.get(this.key(world, rx, rz, ''));
      if (k) return this.putKnown(world, rx, rz, bytes, k, false, no);
      return this.run(async () => {
        const r = await this.readNow(world, rx, rz);
        if (r.status === 2 || r.status === 3) return r.status === 2 ? 3 : 0;
        return this.putKnown(world, rx, rz, bytes, this.known.get(this.key(world, rx, rz, '')) || { a: 0, b: 0, top: 0 }, false, no);
      });
    }
    async putKnown(world, rx, rz, bytes, k, fromJournal, no) {
      const target = !k.a ? 'a' : (!k.b ? 'b' : (k.a < k.b ? 'a' : 'b'));
      const counter = Math.max(k.a, k.b, k.top || 0) + 1;
      const copy = Uint8Array.from(bytes);
      const tkey = this.key(world, rx, rz, target);
      if (!fromJournal && this.sizes) {
        const replaced = this.sizes.get(tkey) || 0;
        if (copy.length > replaced && this.total() - replaced + copy.length > this.cap) return SAVED_LIMIT_STATUS;
      }
      const crc = crc32(copy);
      if (!fromJournal && this.jput(world, rx, rz, counter, crc, copy)) this.held(world, rx, rz, no);
      // The copy and the counter are taken in this very step, before the put is awaited: a second write that starts while this one is on its way (a save of the
      // same region, the rescue of a journal entry) must pick the other copy and the next counter, never the same ones. A put that fails gives them back.
      const was = k[target];
      k[target] = counter;
      let res = 1;
      try { res = await this.b.put(this.key(world, rx, rz, target), { world: world, rx: rx, rz: rz, counter: counter, crc: crc, bytes: copy }); }
      finally { if (res !== 0 && k[target] === counter) k[target] = was; }
      if (res === 0) { this.held(world, rx, rz, no); if (this.sizes) this.sizes.set(tkey, copy.length); this.jdrop(world, rx, rz, fromJournal ? k.top : counter); }
      return res === 0 ? 1 : (res === 2 ? 2 : 0);
    }
    // the worlds this cart has stored: the numbers in the exact shape of its keys, ascending, no number twice, at most MAX_WORLDS (an array of BigInt; null when the store cannot be listed)
    worlds() {
      return this.run(async () => {
        let ks;
        try { ks = await this.b.keys(this.ns); } catch (e) { return null; }
        const seen = new Set();
        for (const k of ks) {
          const m = /^(-?\d+):-?\d+:-?\d+:[ab]$/.exec(k.slice(this.ns.length));
          if (!m || m[1].length > 20) continue;
          const v = BigInt(m[1]);
          if (v >= -(2n ** 63n) && v < 2n ** 63n) seen.add(v);
        }
        const list = [...seen].sort(function (a, b) { return a < b ? -1 : (a > b ? 1 : 0); });
        return list.slice(0, MAX_WORLDS);
      });
    }
    // every record of one world, by the exact shape of its keys
    erase(world) {
      return this.run(async () => {
        const prefix = this.ns + world + ':';
        for (const kk of [...this.known.keys()]) if (kk.startsWith(prefix)) this.known.delete(kk);
        for (const kk of [...this.loose.keys()]) if (kk.startsWith(prefix)) this.loose.delete(kk);
        if (this.sizes) for (const kk of [...this.sizes.keys()]) if (kk.startsWith(prefix)) this.sizes.delete(kk);
        if (this.j) { try { const jp = this.jns + world + ':'; const del = []; for (let i = 0; i < this.j.length; i++) { const kj = this.j.key(i); if (kj && kj.startsWith(jp) && /^-?\d+:-?\d+$/.test(kj.slice(jp.length))) del.push(kj); } for (const kj of del) this.j.removeItem(kj); } catch (e) { /* ignore */ } }
        const ks = await this.b.keys(prefix);
        let ok = true;
        for (const k of ks) {
          const rest = k.slice(prefix.length);
          if (!/^-?\d+:-?\d+:[ab]$/.test(rest)) continue;
          ok = (await this.b.del(k)) && ok;
        }
        return ok;
      });
    }
  }

  // Two windows with the same world: the one that gets the lock of the world (navigator.locks, held until the window goes) is the only one that writes it. The other still
  // reads, plays and keeps its changes in memory, and is told so (status 4): its view of a region is not the newest one, so it must never write it over the other's.
  const releasing = new Map();   // lock name -> the promise that is done when this page has let the lock go (a cart that is loaded again asks for it again)
  class RegionDriver {
    // opts: { locks: navigator.locks or null, lockPrefix: string, unavailable: () => bool (this browser keeps nothing), unread: () => bool (the page's store has not answered since the
    // cart was started, or holds something the player has not decided about), onUnread: () => called when the first region cannot be read }
    // While unread() is true the land is made without its changes (a region is answered "none"), and nothing is written over what was not read: a write is answered "failed" (the core keeps
    // the changes and tries again a little later), an erase is kept in mind until the page says taken(), a list is not answered yet.
    constructor(M, store, opts) { this.M = M; this.store = store; this.open = 0; this.gen = 0; this.o = opts || {}; this.held = new Map(); this.erases = Promise.resolve(); this.read = false; this.owed = new Set(); }
    unread() { return !!(this.o.unread && this.o.unread()); }
    // the store holds nothing for this cart, or the player keeps the game that runs: the worlds the cart erased meanwhile are erased now, before anything is written
    taken() { const all = [...this.owed]; this.owed.clear(); for (const w of all) this.eraseWorld(w); }
    eraseWorld(world) {
      const self = this, job = this.haveLock(world).then(function (mine) { return mine ? self.store.erase(world) : false; });
      const done = job.then(function () {}, function () {}), before = this.erases;
      this.erases = before.then(function () { return done; });
      return job;
    }
    // The first region of a cart: a store that fails or does not answer here would keep the land from being made at all. It is asked once more, then the page is told and the land is made
    // without its changes. Later a region that cannot be read is waited for (status 3: the core asks again): the land that is there stays, and nothing wrong is shown.
    async readRegion(world, rx, rz, gen) {
      const none = { status: 0, best: null };
      if (this.unread()) return none;
      let r = await this.store.read(world, rx, rz);
      if (r.status === 3 && !this.read && this.o.onUnread) {
        await new Promise(function (ok) { setTimeout(ok, 300); });
        if (!this.unread()) r = await this.store.read(world, rx, rz);
        if (r.status === 3 && !this.read && gen === this.gen) { if (!this.unread()) this.o.onUnread(); return none; }
      }
      if (r.status !== 3) this.read = true;
      return this.unread() ? none : r;
    }
    ok() { return this.M && typeof this.M._ec_reg_pull === 'function'; }
    bind() { if (!this.ok()) return; this.gen++; this.read = false; this.owed.clear(); this.M._ec_reg_attach(1); }
    unbind() { if (!this.ok()) return; this.gen++; this.M._ec_reg_attach(0); this.release(); }
    release() { for (const h of this.held.values()) { h.gone = true; h.release(); } this.held.clear(); }
    idle() { return this.open === 0; }
    loose() { return !!this.store.loose && this.store.loose.size > 0; }   // a region that was handed over lies neither in the journal nor in the store
    // true when this window writes the world
    haveLock(world) {
      if (!this.o.locks) return Promise.resolve(true);
      let h = this.held.get(world);
      if (h) return h.got;
      const name = (this.o.lockPrefix || '') + world;
      h = { release: function () {}, got: null, gone: false };
      const locks = this.o.locks;
      const before = releasing.get(name) || Promise.resolve();
      let finished;
      const done = new Promise(function (r) { finished = r; });
      releasing.set(name, done);
      h.got = before.then(function () {
        return new Promise(function (resolve) {
          // asked for 2 seconds: a window that was closed or reloaded a moment ago may not have let go yet. The time is counted in pieces of a tenth of a second: a page that is busy (a big
          // game being compiled, a slow phone) hears the answer as late as the clock, and a refusal holds for the whole session (nothing that is built is stored)
          const ac = typeof AbortController === 'function' ? new AbortController() : null;
          let left = 20;
          const piece = function () { if (--left <= 0) ac.abort(); else timer = setTimeout(piece, 100); };
          let timer = ac ? setTimeout(piece, 100) : null;
          let req;
          try {
            req = locks.request(name, ac ? { signal: ac.signal } : { ifAvailable: true }, function (lock) {
              if (timer) clearTimeout(timer);
              if (!lock) { resolve(false); return undefined; }
              resolve(!h.gone);
              if (h.gone) return undefined;   // the cart was unloaded while the lock was being asked for: not held
              return new Promise(function (rel) { h.release = rel; });
            });
          } catch (e) { if (timer) clearTimeout(timer); resolve(true); finished(); return; }   // a browser that cannot lock: no guard
          req.then(finished, function (e) { if (timer) clearTimeout(timer); resolve(!(e && e.name === 'AbortError')); finished(); });
        });
      });
      this.held.set(world, h);
      h.got.then(function (mine) { h.mine = mine; });
      return h.got;
    }
    // is it known by now that this window writes the world? (no promise: a page that is being closed may have no time for its next step)
    lockHeld(world) { if (!this.o.locks) return true; const h = this.held.get(world); return !!h && h.mine === true && !h.gone; }
    poll() {
      if (!this.ok()) return;
      const M = this.M, gen = this.gen;
      for (let guard = 0; guard < 64; guard++) {
        const kind = M._ec_reg_pull();
        if (!kind) break;
        const o = M._ec_reg_req() >> 2, I = M.HEAP32;
        const lo = I[o], hi = I[o + 1], rx = I[o + 2], rz = I[o + 3], counter = I[o + 4], len = I[o + 5];
        const world = worldString(lo, hi);
        const self = this;
        let job;
        if (kind === 1) {
          this.haveLock(world);   // (asked at the first sight of a world, so that the first window to read it is the one that writes it)
          // after every erase asked for before it (as the list below): an erase waits for its lock first, and a read that overtook it brought the old world's houses into the new land
          job = this.erases.then(function () { return self.readRegion(world, rx, rz, gen); }).then(function (r) {
            if (gen !== self.gen) return;
            let n = 0;
            if (r.status === 1) {
              // the buffer is asked for first: the module may grow its memory for it, and a view taken before that is of the old memory (the copy would throw, no answer
              // would ever come, and the land would wait for this region for ever)
              if (r.best.bytes.length > 0 && r.best.bytes.length <= MAX_BYTES) { const at = M._ec_reg_buffer(); M.HEAPU8.set(r.best.bytes, at); n = r.best.bytes.length; }
              else r.status = 2;
            }
            M._ec_reg_loaded(lo, hi, rx, rz, r.status, n);
          }).catch(function () { if (gen === self.gen) M._ec_reg_loaded(lo, hi, rx, rz, 3, 0); });   // (whatever goes wrong here is answered, too: the module asks again a little later)
        } else if (kind === 2) {
          const p = M._ec_reg_data(), bytes = len > 0 ? M.HEAPU8.slice(p, p + len) : new Uint8Array(0);
          const no = this.store.handed ? this.store.handed(world, rx, rz) : undefined;   // (the model stores of the tests have none)
          const write = function (mine) {
            if (self.o.unavailable && self.o.unavailable()) { if (self.o.onNoStore) self.o.onNoStore(); return 5; }
            if (!mine) return 4;
            if (self.unread()) return 0;
            return self.store.write(world, rx, rz, bytes, no);
          };
          // With the lock in hand the write begins in this very step: the region is in the journal when the call that flushed it goes on to the save that speaks of it (app.js blobLeave),
          // and a page that is ended between the two has both or neither
          job = (this.lockHeld(world) ? Promise.resolve(write(true)) : this.haveLock(world).then(write)).then(function (st) { if (gen === self.gen) M._ec_reg_written(lo, hi, rx, rz, counter, st); });
        } else if (kind === 4) {   // the list of the stored worlds (asked by vox_world_count)
          // after every erase asked for before it: an erase waits for its lock first, and a list that overtook it would still name the erased world
          job = this.erases.then(function () { return self.unread() ? null : self.store.worlds(); }).then(function (ws) {
            if (gen !== self.gen) return;
            if (!ws) { M._ec_reg_listed(0, 0); return; }
            const p = M._ec_reg_buffer();
            const dv = new DataView(M.HEAPU8.buffer, p, ws.length * 8 || 8);
            for (let i = 0; i < ws.length; i++) dv.setBigInt64(i * 8, ws[i], true);
            M._ec_reg_listed(1, ws.length);
          });
        } else {
          const asked = this.unread() ? (this.owed.add(world), Promise.resolve(false)) : this.eraseWorld(world);
          job = asked.then(function (okk) { if (gen === self.gen) M._ec_reg_erased(lo, hi, okk ? 1 : 0); });
        }
        this.open++;
        job.then(function () { self.open--; }, function () { self.open--; });
      }
    }
    // the page is hidden, paused or closing: every region that changed is handed to the store now (the transactions are started; the browser finishes them if it can)
    flush() { if (!this.ok()) return; this.M._ec_reg_flush(); this.poll(); }
    busy() { return this.ok() ? !!this.M._ec_reg_busy() : false; }
  }

  const api = { RegionStore: RegionStore, RegionDriver: RegionDriver, crc32: crc32, worldString: worldString, MAX_BYTES: MAX_BYTES, MAX_TOTAL: MAX_TOTAL, MAX_WORLDS: MAX_WORLDS };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.EmberRegionStore = api;
})(typeof window !== 'undefined' ? window : this);
