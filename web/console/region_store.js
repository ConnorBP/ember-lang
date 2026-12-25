// region_store.js - the web side of the regions of an endless block world (console/core/console_vox_region.hpp; the native twin is console/native/region_store.hpp).
// The core hands over opaque bytes for a key (world, rx, rz); this keeps two records of each region ("a" and "b") with a check sum, in a key-value store: IndexedDB in
// the page (app.js), a model with cut-off points in the test (console/tests/region_store_test.cjs). A write replaces the record with the lower counter, in one put (a
// record is whole or not there), so a store cut off between its steps costs at most the save being made. Reading takes the newest record that checks out and is for this
// key; records that exist and none checks out make the region DAMAGED, and a damaged region is never written over. Backend: { get(key) -> Promise<{ok, v}>,
// put(key, value) -> Promise<0 stored | 1 failed | 2 full>, keys(prefix) -> Promise<[key]>, del(key) -> Promise<bool> }.
(function (root) {
  'use strict';
  const MAX_BYTES = 2 * 1024 * 1024;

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
    constructor(backend, ns) { this.b = backend; this.ns = (ns || '') + 'reg:'; this.chain = Promise.resolve(); }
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
      const ra = await this.b.get(this.key(world, rx, rz, 'a')), rb = await this.b.get(this.key(world, rx, rz, 'b'));
      const a = ra.ok ? this.good(ra.v, world, rx, rz) : null, b = rb.ok ? this.good(rb.v, world, rx, rz) : null;
      const any = (ra.ok && ra.v != null) || (rb.ok && rb.v != null);
      const failed = !ra.ok || !rb.ok;
      const best = a && (!b || a.counter >= b.counter) ? a : b;
      // status for the core: 0 none stored, 1 stored, 2 damaged, 3 could not be read
      return { best: best, a: a, b: b, status: best ? 1 : (any ? 2 : (failed ? 3 : 0)) };
    }
    read(world, rx, rz) { return this.run(() => this.readNow(world, rx, rz)); }
    // status for the core: 1 safe, 0 failed, 2 the store is full, 3 refused (damaged)
    write(world, rx, rz, bytes) {
      return this.run(async () => {
        const r = await this.readNow(world, rx, rz);
        if (r.status === 2 || r.status === 3) return r.status === 2 ? 3 : 0;
        const target = !r.a ? 'a' : (!r.b ? 'b' : (r.a.counter < r.b.counter ? 'a' : 'b'));
        const counter = r.best ? r.best.counter + 1 : 1;
        const copy = Uint8Array.from(bytes);
        const res = await this.b.put(this.key(world, rx, rz, target), { world: world, rx: rx, rz: rz, counter: counter, crc: crc32(copy), bytes: copy });
        return res === 0 ? 1 : (res === 2 ? 2 : 0);
      });
    }
    // every record of one world, by the exact shape of its keys
    erase(world) {
      return this.run(async () => {
        const prefix = this.ns + world + ':';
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

  // The conversation with the core (ec_reg_*): `M` is the module. Answers come back through promises, on the page's thread.
  class RegionDriver {
    constructor(M, store) { this.M = M; this.store = store; this.open = 0; this.gen = 0; }
    ok() { return this.M && typeof this.M._ec_reg_pull === 'function'; }
    bind() { if (!this.ok()) return; this.gen++; this.M._ec_reg_attach(1); }
    unbind() { if (!this.ok()) return; this.gen++; this.M._ec_reg_attach(0); }
    idle() { return this.open === 0; }
    poll() {
      if (!this.ok()) return;
      const M = this.M, gen = this.gen;
      for (let guard = 0; guard < 64; guard++) {
        const kind = M._ec_reg_pull();
        if (!kind) break;
        const o = M._ec_reg_req() >> 2, I = M.HEAP32;
        const lo = I[o], hi = I[o + 1], rx = I[o + 2], rz = I[o + 3], counter = I[o + 4], len = I[o + 5];
        const world = worldString(lo, hi);
        let job;
        if (kind === 1) {
          job = this.store.read(world, rx, rz).then(function (r) {
            if (gen !== this.gen) return;
            let n = 0;
            if (r.status === 1) {
              if (r.best.bytes.length > 0 && r.best.bytes.length <= MAX_BYTES) { M.HEAPU8.set(r.best.bytes, M._ec_reg_buffer()); n = r.best.bytes.length; }
              else r.status = 2;
            }
            M._ec_reg_loaded(lo, hi, rx, rz, r.status, n);
          }.bind(this));
        } else if (kind === 2) {
          const p = M._ec_reg_data(), bytes = len > 0 ? M.HEAPU8.slice(p, p + len) : new Uint8Array(0);
          job = this.store.write(world, rx, rz, bytes).then(function (st) {
            if (gen === this.gen) M._ec_reg_written(lo, hi, rx, rz, counter, st);
          }.bind(this));
        } else {
          job = this.store.erase(world).then(function (okk) {
            if (gen === this.gen) M._ec_reg_erased(lo, hi, okk ? 1 : 0);
          }.bind(this));
        }
        this.open++;
        job.then(function () { this.open--; }.bind(this), function () { this.open--; }.bind(this));
      }
    }
    // the page is hidden, paused or closing: every region that changed is handed to the store now (the transactions are started; the browser finishes them if it can)
    flush() { if (!this.ok()) return; this.M._ec_reg_flush(); this.poll(); }
    busy() { return this.ok() ? !!this.M._ec_reg_busy() : false; }
  }

  const api = { RegionStore: RegionStore, RegionDriver: RegionDriver, crc32: crc32, worldString: worldString, MAX_BYTES: MAX_BYTES };
  if (typeof module !== 'undefined' && module.exports) module.exports = api;
  else root.EmberRegionStore = api;
})(typeof window !== 'undefined' ? window : this);
