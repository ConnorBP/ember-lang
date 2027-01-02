// run_wasm.cjs - runs the entry points of a module made by `ember_cli emit-wasm --profile script` (or backend_conf_runner) under
// node, printing one line per case in the form backend_conf_runner prints for the native backends:
//   wasm <fn> RESULT <hex> UNITS <n> GHASH <hash>
//   wasm <fn> TRAP <reason> LOC <line>:<col> OPS <a>,<b>|- UNITS <n> GHASH <hash>
// usage: node run_wasm.cjs module.wasm case1 [case2 ...]
'use strict';
const fs = require('fs');

const REASONS = ['none', 'bounds check', 'budget exceeded', 'stack overflow', 'illegal instruction', 'divide by zero', 'bad call target',
                 'unhandled throw', 'keyed dispatch padding', 'null dereference', 'integer overflow', 'division overflow', 'out of memory', 'assertion failed', 'missing return'];
const BUDGET = 50000000n;   // keep in step with kBudget in backend_conf_runner.cpp

function fnv(bytes) {
  let h = 0xcbf29ce484222325n;
  const mask = 0xffffffffffffffffn;
  for (let i = 0; i < bytes.length; ++i) { h ^= BigInt(bytes[i]); h = (h * 0x100000001b3n) & mask; }
  return h.toString(16).padStart(16, '0');
}

function load(path) {
  const bytes = fs.readFileSync(path);
  const mod = new WebAssembly.Module(bytes);
  const sec = WebAssembly.Module.customSections(mod, 'ember.meta');
  const meta = sec.length ? JSON.parse(Buffer.from(sec[0]).toString('utf8')) : {};
  return { mod, meta };
}

function runCase(mod, meta, name, imports, budgetLimit) {
  const runBudget = budgetLimit ? BigInt(budgetLimit) : BUDGET;
  const inst = new WebAssembly.Instance(mod, imports || {});
  const mem = inst.exports.memory;
  const ex = inst.exports[name];
  inst.exports.ember_budget.value = runBudget;
  let out;
  if (typeof ex !== 'function') return `wasm ${name} TRAP illegal instruction LOC 0:0 OPS - UNITS 0 GHASH ${'0'.repeat(16)}`;
  const gslice = () => new Uint8Array(mem.buffer, meta.globals_base, meta.globals_size);
  try {
    const r = ex();
    const bits = r === undefined ? 0n : BigInt.asUintN(64, r);
    const units = runBudget - inst.exports.ember_budget.value;
    out = `wasm ${name} RESULT 0x${bits.toString(16).padStart(16, '0')} UNITS ${units} GHASH ${fnv(gslice())}`;
  } catch (e) {
    if (!(e instanceof WebAssembly.RuntimeError)) throw e;
    const dv = new DataView(mem.buffer);
    const site = dv.getUint32(meta.trap_record, true);
    const units = runBudget - inst.exports.ember_budget.value;
    let reason = 'illegal instruction', line = 0, col = 0, ops = '-';
    if (site >= 1 && site <= meta.sites.length) {
      const s = meta.sites[site - 1];
      reason = REASONS[s[0]] || 'unknown'; line = s[3]; col = s[4];
      if (s[5]) ops = `${dv.getBigInt64(meta.trap_record + 8, true)},${dv.getBigInt64(meta.trap_record + 16, true)}`;
    } else {
      // not one of our checks: the engine's own trap (out-of-bounds memory access and so on)
      reason = 'illegal instruction';
    }
    out = `wasm ${name} TRAP ${reason} LOC ${line}:${col} OPS ${ops} UNITS ${units} GHASH ${fnv(gslice())}`;
  }
  return out;
}

function fnvStep(h, bytes) {
  const mask = 0xffffffffffffffffn;
  for (let i = 0; i < bytes.length; ++i) { h ^= BigInt(bytes[i]); h = (h * 0x100000001b3n) & mask; }
  return h;
}

// ----- growable lists T[..]: the JavaScript twin of src/list_store.cpp (plan_TYPED_CONTAINERS.md 4.7, 4.10) -----
// The same growth, the same refusals, the same work charged to the budget (bytes moved / 16), so a script that uses lists gives the
// same result, trap and units here as on the native back ends. Blocks come from a bump heap above the module's memory; a block is never
// freed (the real store keeps old blocks for the life of the module too). `places` is what backend_conf_runner wrote next to the module.
function makeListStore(meta, mem, places, host) {
  const byOff = new Map();
  for (const p of places) byOff.set(meta.globals_base + p.off, { p, addr: meta.globals_base + p.off, blk: 0, kblk: 0, cap: 0, len: 0, started: false, table: null, tcap: 0, buildProbes: 0,
    bblk: 0, bcap: 0, blen: 0, blive: 0, bspare: 0, found: -1 });
  let heapTop = mem.buffer.byteLength;
  const MAXE = 2147483647;
  const dv = () => new DataView(mem.buffer);
  const budget = () => dv().getBigInt64(meta.budget_addr, true);
  const raise = (reason) => {
    if (host.st.pending === null) { const left = budget(); host.st.pending = { reason, left }; dv().setBigInt64(meta.budget_addr, 0n, true); }
    return -1n;
  };
  const charge = (units) => {
    if (units <= 0) return true;
    const b = budget();
    if (BigInt(units) > b) { raise('budget exceeded'); return false; }
    dv().setBigInt64(meta.budget_addr, b - BigInt(units), true);
    return true;
  };
  const alloc = (bytes) => {
    heapTop = (heapTop + 15) & ~15;
    const at = heapTop;
    heapTop += bytes;
    const have = mem.buffer.byteLength;
    if (heapTop > have) mem.grow(Math.ceil((heapTop - have) / 65536));
    return at;
  };
  const isMap = (pl) => pl.p.ksz !== 0;
  const isText = (pl) => (pl.p.text & 1) !== 0;   // a map with words as keys: entries { a: u32, e: u32, h: u64 }
  const isTextVal = (pl) => (pl.p.text & 2) !== 0;   // a map with texts as values: entries { a: u32, e: u32 } in the values block
  const hasLetters = (pl) => pl.p.text !== 0;       // either one: a third pair for the letters
  const pairOf = (pl) => (pl.blk ? { ptr: BigInt(pl.blk), len: BigInt(pl.len) } : { ptr: 0n, len: 0n });
  // a list holds one pair {ptr, len}; a map two: the keys, then the values
  const publish = (pl) => {
    const d = dv(), q = pairOf(pl);
    if (isMap(pl)) {
      d.setBigUint64(pl.addr, q.ptr ? BigInt(pl.kblk) : 0n, true); d.setBigInt64(pl.addr + 8, q.len, true);
      d.setBigUint64(pl.addr + 16, q.ptr, true); d.setBigInt64(pl.addr + 24, q.len, true);
      if (hasLetters(pl)) { d.setBigUint64(pl.addr + 32, q.ptr ? BigInt(pl.bblk) : 0n, true); d.setBigInt64(pl.addr + 40, q.ptr ? BigInt(pl.blen) : 0n, true); }
    } else { d.setBigUint64(pl.addr, q.ptr, true); d.setBigInt64(pl.addr + 8, q.len, true); }
  };
  // kind: 'list' (default), 'map' (number keys), 'tmap' (text keys), 'anymap' (any map), 'tval' (a map with text values), 'any'
  const acquire = (place, plen, kind) => {
    kind = kind || 'list';
    if (plen !== 1n) { raise('bounds check'); return null; }
    const pl = byOff.get(place);
    if (!pl) { raise('bounds check'); return null; }
    if (kind !== 'any' && isMap(pl) !== (kind === 'map' || kind === 'tmap' || kind === 'anymap' || kind === 'tval')) { raise('bounds check'); return null; }
    if (kind === 'tval' && !isTextVal(pl)) { raise('bounds check'); return null; }
    if (isMap(pl) && (kind === 'map' || kind === 'tmap') && isText(pl) !== (kind === 'tmap')) { raise('bounds check'); return null; }
    const d = dv(), q = pairOf(pl);
    let same, zero;
    if (isMap(pl)) {
      const a = d.getBigUint64(place, true), b = d.getBigInt64(place + 8, true), c = d.getBigUint64(place + 16, true), e = d.getBigInt64(place + 24, true);
      same = a === (q.ptr ? BigInt(pl.kblk) : 0n) && b === q.len && c === q.ptr && e === q.len;
      zero = a === 0n && b === 0n && c === 0n && e === 0n;
      if (hasLetters(pl)) {
        same = same && d.getBigUint64(place + 32, true) === (q.ptr ? BigInt(pl.bblk) : 0n) && d.getBigInt64(place + 40, true) === (q.ptr ? BigInt(pl.blen) : 0n);
        zero = zero && d.getBigUint64(place + 32, true) === 0n && d.getBigInt64(place + 40, true) === 0n;
      }
    } else {
      const ptr = d.getBigUint64(place, true), len = d.getBigInt64(place + 8, true);
      same = ptr === q.ptr && len === q.len;
      zero = ptr === 0n && len === 0n;
    }
    if (!same) {
      if (zero) { pl.len = 0; pl.buildProbes = 0; pl.blen = 0; pl.blive = 0; pl.found = -1; if (pl.table) pl.table.fill(0); }      // the host reset its globals
      else { raise('bounds check'); return null; }
    }
    return pl;
  };
  const ensure = (pl, need, exact) => {
    if (need < 0 || need > MAXE) { raise('out of memory'); return false; }
    if (need <= pl.cap) return true;
    let ncap;
    if (pl.cap === 0) ncap = exact ? need : Math.max(8, need); else ncap = Math.max(need, pl.cap * 2);
    if (ncap > MAXE) ncap = MAXE;
    const esz = pl.p.esz, bytes = ncap * esz;
    if (!charge(Math.floor(pl.len * esz / 16))) return false;
    const nb = alloc(bytes);
    if (pl.blk && pl.len > 0) new Uint8Array(mem.buffer).copyWithin(nb, pl.blk, pl.blk + pl.len * esz);
    pl.blk = nb; pl.cap = ncap; pl.started = true;
    return true;
  };
  const oob = (pl) => raise('bounds check');
  // ---- maps: the same dense key and value arrays and index table as src/list_store.cpp (hash, probing, growth, charges) ----
  const M64 = 0xffffffffffffffffn, MAXM = 268435456;
  const mix = (k) => {
    let z = (k + 0x9E3779B97F4A7C15n) & M64;
    z = ((z ^ (z >> 30n)) * 0xBF58476D1CE4E5B9n) & M64;
    z = ((z ^ (z >> 27n)) * 0x94D049BB133111EBn) & M64;
    return z ^ (z >> 31n);
  };
  const tableSlotsFor = (cap) => { let t = 4; while (t < cap * 2) t *= 2; return t; };
  const canon = (pl, key) => BigInt.asUintN(8 * Math.min(pl.p.ksz, 8), key);
  const keyAt = (pl, i) => {
    const d = dv(), a = pl.kblk + i * pl.p.ksz;
    let v = 0n;
    for (let b = pl.p.ksz - 1; b >= 0; --b) v = (v << 8n) | BigInt(d.getUint8(a + b));
    return v;
  };
  const lookup = (pl, k) => {   // { at, slot, probes }
    if (!pl.table || pl.len === 0) return { at: -1, slot: pl.tcap ? Number(mix(k) & BigInt(pl.tcap - 1)) : 0, probes: 0 };
    const mask = pl.tcap - 1;
    let s = Number(mix(k) & BigInt(mask)), probes = 0;
    for (;;) {
      ++probes;
      const e = pl.table[s];
      if (e === 0) return { at: -1, slot: s, probes };
      if (keyAt(pl, e - 1) === k) return { at: e - 1, slot: s, probes };
      s = (s + 1) & mask;
    }
  };
  const chargeProbes = (probes) => charge(Math.floor(probes / 4));
  // puts the keys into `table` in order and returns the probes that took (every slot looked at), as build_table does
  const entryHash = (pl, i) => isText(pl) ? dv().getBigUint64(pl.kblk + i * 16 + 8, true) : mix(keyAt(pl, i));   // a text key stores its hash
  const buildTable = (pl, table, n) => {
    const mask = table.length - 1;
    let probes = 0;
    for (let i = 0; i < n; ++i) {
      let s = Number(entryHash(pl, i) & BigInt(mask));
      ++probes;
      while (table[s]) { s = (s + 1) & mask; ++probes; }
      table[s] = i + 1;
    }
    return probes;
  };
  const rebuild = (pl) => {
    if (!pl.table) return;
    pl.table.fill(0);
    pl.buildProbes = buildTable(pl, pl.table, pl.len);
  };
  const ensureMap = (pl, need, exact) => {
    if (need < 0 || need > MAXM) { raise('out of memory'); return false; }
    if (need <= pl.cap) return true;
    let ncap;
    if (pl.cap === 0) ncap = exact ? need : Math.max(8, need); else ncap = Math.max(need, pl.cap * 2);
    if (ncap > MAXM) ncap = MAXM;
    const esz = pl.p.esz, ksz = pl.p.ksz, ntab = tableSlotsFor(ncap);
    if (!charge(Math.floor(pl.len * (esz + ksz) / 16) + Math.floor(pl.len / 2))) return false;
    // the new index table is filled from the old keys and its probes are charged before anything is committed
    const ntable = new Uint32Array(ntab);
    const bp = pl.kblk && pl.len > 0 ? buildTable(pl, ntable, pl.len) : 0;
    if (!chargeProbes(bp)) return false;
    const nv = alloc(ncap * esz), nk = alloc(ncap * ksz);
    if (pl.blk && pl.len > 0) {
      const m = new Uint8Array(mem.buffer);
      m.copyWithin(nv, pl.blk, pl.blk + pl.len * esz);
      m.copyWithin(nk, pl.kblk, pl.kblk + pl.len * ksz);
    }
    pl.blk = nv; pl.kblk = nk; pl.cap = ncap; pl.started = true;
    pl.table = ntable; pl.tcap = ntab; pl.buildProbes = bp;
    return true;
  };
  // ---- text keys (src/list_store.cpp, "text keys"): the same hash, probing, letters block, compaction and charges ----
  const MAXTEXT = 255, MAXLETTERS = 2147483647;
  const textHash = (k) => {
    let h = BigInt(k.length);
    for (let i = 0; i < k.length; i += 8) {
      let w = 0n;
      for (let b = Math.min(8, k.length - i) - 1; b >= 0; --b) w = (w << 8n) | BigInt(k[i + b]);
      h = mix(h ^ w);
    }
    if (k.length === 0) h = mix(h);
    return h;
  };
  // the most sixteenths of a unit the budget can still pay
  const afford16 = () => { const b = budget(); return b === 0x7fffffffffffffffn ? Infinity : (b <= 0n ? 15 : Number(b) * 16 + 15); };
  const entryAt = (pl, i) => { const d = dv(), a = pl.kblk + i * 16; return { a: d.getUint32(a, true), e: d.getUint32(a + 4, true), h: d.getBigUint64(a + 8, true) }; };
  // { at (-2: the work passes `afford`), slot, cost }, cost in sixteenths: 4 per slot, one per byte hashed, one per byte compared
  const textLookup = (pl, key, h, afford) => {
    const n = key.length;
    let cost = n;
    if (cost > afford) return { at: -2, slot: 0, cost };
    if (!pl.table || pl.len === 0) return { at: -1, slot: pl.tcap ? Number(h & BigInt(pl.tcap - 1)) : 0, cost };
    const mask = pl.tcap - 1;
    let s = Number(h & BigInt(mask));
    for (;;) {
      cost += 4;
      if (cost > afford) return { at: -2, slot: 0, cost };
      const e = pl.table[s];
      if (e === 0) return { at: -1, slot: s, cost };
      const t = entryAt(pl, e - 1);
      if (t.h === h && t.e - t.a === n) {
        cost += n;
        if (cost > afford) return { at: -2, slot: 0, cost };
        const m = new Uint8Array(mem.buffer);
        let same = true;
        for (let i = 0; i < n && same; ++i) same = m[pl.bblk + t.a + i] === key[i];
        if (same) return { at: e - 1, slot: s, cost };
      }
      s = (s + 1) & mask;
    }
  };
  const charge16 = (cost) => charge(Math.floor(cost / 16));
  const keyBytes = (kp, kn) => Uint8Array.from(new Uint8Array(mem.buffer, kp, Number(kn)));   // a copy: the letters may move
  // moves the live letters, in entry order, to `to` (a block); the entries point there afterwards
  const moveLetters = (pl, to) => {
    const m = new Uint8Array(mem.buffer), d = dv();
    let pos = 0;
    for (let i = 0; i < pl.len; ++i) {
      if (isText(pl)) {
        const t = entryAt(pl, i), len = t.e - t.a;
        if (len) m.copyWithin(to + pos, pl.bblk + t.a, pl.bblk + t.a + len);
        d.setUint32(pl.kblk + i * 16, pos, true); d.setUint32(pl.kblk + i * 16 + 4, pos + len, true);
        pos += len;
      }
      if (isTextVal(pl)) {
        const va = d.getUint32(pl.blk + i * 8, true), len = d.getUint32(pl.blk + i * 8 + 4, true) - va;
        if (len) m.copyWithin(to + pos, pl.bblk + va, pl.bblk + va + len);
        d.setUint32(pl.blk + i * 8, pos, true); d.setUint32(pl.blk + i * 8 + 4, pos + len, true);
        pos += len;
      }
    }
    return pos;
  };
  const ensureLetters = (pl, n) => {
    if (pl.bblk && pl.blen + n <= pl.bcap) return true;
    const live = pl.blive;
    const compact = pl.bblk !== 0 && (live + n) * 2 <= pl.bcap;
    let ncap = pl.bcap;
    if (!compact) {
      ncap = Math.max(64, pl.bcap * 2);
      while (ncap < live + n) ncap *= 2;
      if (ncap > MAXLETTERS) ncap = MAXLETTERS;
      if (live + n > ncap) { raise('out of memory'); return false; }
    }
    if (!charge(Math.floor(live / 16) + Math.floor(pl.len / 2))) return false;
    if (!compact || !pl.bspare) {
      const nb = alloc(ncap);
      if (compact) pl.bspare = nb;
      else {
        const pos = moveLetters(pl, nb);
        pl.bblk = nb; pl.bcap = ncap; pl.blen = pos; pl.bspare = 0;   // the old blocks are never freed here either
        return true;
      }
    }
    const pos = moveLetters(pl, pl.bspare);
    const t = pl.bblk; pl.bblk = pl.bspare; pl.bspare = t;
    pl.blen = pos;
    return true;
  };
  const textFind = (place, plen, kp, kn, op) => {
    const pl = acquire(place, plen, 'tmap'); if (!pl) return -1n;
    if (kn < 0n || kn > BigInt(MAXTEXT)) { if (op === 'find') pl.found = -1; return op === 'remove' ? 0n : -1n; }
    const key = keyBytes(kp, kn), h = textHash(key);
    const r = textLookup(pl, key, h, afford16());
    if (r.at === -2) { raise('budget exceeded'); return -1n; }
    if (!charge16(r.cost)) return -1n;
    return { pl, key, h, r };
  };
  const nat = {
    __ember_map_find_text: (place, plen, kp, kn) => {
      const f = textFind(place, plen, kp, kn, 'find'); if (typeof f === 'bigint') return f;
      f.pl.found = f.r.at; return BigInt(f.r.at);
    },
    __ember_map_at_text: (place, plen, kp, kn) => {
      const pl = acquire(place, plen, 'tmap'); if (!pl) return -1n;
      let r = { at: -1, cost: 0 };
      if (kn >= 0n && kn <= BigInt(MAXTEXT)) {
        const key = keyBytes(kp, kn);
        r = textLookup(pl, key, textHash(key), afford16());
        if (r.at === -2) { raise('budget exceeded'); return -1n; }
        if (!charge16(r.cost)) return -1n;
      }
      if (r.at < 0) return oob(pl);
      pl.found = r.at; return BigInt(r.at);
    },
    __ember_map_put_text: (place, plen, kp, kn) => {
      const pl = acquire(place, plen, 'tmap'); if (!pl) return -1n;
      if (kn < 0n || kn > BigInt(MAXTEXT)) return oob(pl);
      const n = Number(kn), key = keyBytes(kp, kn), h = textHash(key);
      let r = textLookup(pl, key, h, afford16());
      if (r.at === -2) { raise('budget exceeded'); return -1n; }
      if (r.at >= 0) { if (!charge16(r.cost)) return -1n; pl.found = r.at; return BigInt(r.at); }
      if (!charge16(r.cost + n)) return -1n;
      const grows = pl.len + 1 > pl.cap;
      if (!ensureMap(pl, pl.len + 1, false)) return -1n;
      if (!ensureLetters(pl, n)) { publish(pl); return -1n; }
      let slot = r.slot, cost = r.cost;
      if (grows) { const r2 = textLookup(pl, key, h, Infinity); slot = r2.slot; cost = r2.cost; }
      pl.buildProbes += cost > n ? Math.floor((cost - n) / 4) : 1;
      const at = pl.len, esz = pl.p.esz, m = new Uint8Array(mem.buffer), d = dv();
      d.setUint32(pl.kblk + at * 16, pl.blen, true); d.setUint32(pl.kblk + at * 16 + 4, pl.blen + n, true); d.setBigUint64(pl.kblk + at * 16 + 8, h, true);
      for (let i = 0; i < n; ++i) m[pl.bblk + pl.blen + i] = key[i];
      pl.blen += n; pl.blive += n;
      m.fill(0, pl.blk + at * esz, pl.blk + (at + 1) * esz);
      pl.table[slot] = at + 1;
      pl.len += 1; pl.found = at; publish(pl); return BigInt(at);
    },
    __ember_map_remove_text: (place, plen, kp, kn) => {
      const f = textFind(place, plen, kp, kn, 'remove'); if (typeof f === 'bigint') return f;
      const { pl, r } = f;
      if (r.at < 0) return 0n;
      const esz = pl.p.esz, ksz = 16, at = r.at, after = pl.len - at - 1;
      if (!charge(Math.floor(after * (esz + ksz) / 16) + Math.floor(pl.tcap / 16) + Math.floor(pl.buildProbes / 4))) return -1n;
      const gone = entryAt(pl, at);
      const goneV = isTextVal(pl) ? dv().getUint32(pl.blk + at * 8 + 4, true) - dv().getUint32(pl.blk + at * 8, true) : 0;
      if (after) {
        const m = new Uint8Array(mem.buffer);
        m.copyWithin(pl.kblk + at * ksz, pl.kblk + (at + 1) * ksz, pl.kblk + (at + 1 + after) * ksz);
        m.copyWithin(pl.blk + at * esz, pl.blk + (at + 1) * esz, pl.blk + (at + 1 + after) * esz);
      }
      pl.blive -= gone.e - gone.a;
      if (goneV) pl.blive -= goneV;
      pl.len -= 1; pl.found = -1; rebuild(pl); publish(pl); return 0n;
    },
    __ember_map_set_text: (place, plen, tp, tn) => {
      const pl = acquire(place, plen, 'tval'); if (!pl) return -1n;
      if (pl.found < 0 || pl.found >= pl.len) return oob(pl);
      const idx = pl.found;
      if (tn < 0n || tn > BigInt(MAXLETTERS)) return raise('out of memory');
      const n = Number(tn);
      if (!charge16(n)) return -1n;
      let aside = null;
      if (n && pl.bspare && pl.blen + n > pl.bcap) {
        const t0 = Number(tp), s0 = pl.bspare;
        if (t0 + n > s0 && t0 < s0 + pl.bcap) aside = Uint8Array.from(new Uint8Array(mem.buffer, t0, n));
      }
      const d = dv(), oa = d.getUint32(pl.blk + idx * 8, true), oldlen = d.getUint32(pl.blk + idx * 8 + 4, true) - oa;
      const zero = () => { d.setUint32(pl.blk + idx * 8, 0, true); d.setUint32(pl.blk + idx * 8 + 4, 0, true); };
      if (n === 0) { zero(); pl.blive -= oldlen; return 0n; }
      zero(); pl.blive -= oldlen;
      if (!ensureLetters(pl, n)) {
        d.setUint32(pl.blk + idx * 8, oa, true); d.setUint32(pl.blk + idx * 8 + 4, oa + oldlen, true); pl.blive += oldlen;
        publish(pl); return -1n;
      }
      const m = new Uint8Array(mem.buffer);
      if (aside) m.set(aside, pl.bblk + pl.blen);
      else m.copyWithin(pl.bblk + pl.blen, Number(tp), Number(tp) + n);
      d.setUint32(pl.blk + idx * 8, pl.blen, true); d.setUint32(pl.blk + idx * 8 + 4, pl.blen + n, true);
      pl.blen += n; pl.blive += n;
      publish(pl); return 0n;
    },
    __ember_map_found: (place, plen) => {
      const pl = acquire(place, plen, 'anymap'); if (!pl) return -1n;
      if (pl.found < 0 || pl.found >= pl.len) return oob(pl);
      return BigInt(pl.found);
    },
    __ember_text_eq: (ap, an, bp, bn) => {
      if (an !== bn || an < 0n) return 0n;
      if (an === 0n) return 1n;
      if (budget() !== 0x7fffffffffffffffn && !charge(Number(an / 16n))) return -1n;
      const m = new Uint8Array(mem.buffer), n = Number(an);
      for (let i = 0; i < n; ++i) if (m[ap + i] !== m[bp + i]) return 0n;
      return 1n;
    },
    __ember_text_cmp: (ap, an, bp, bn) => {
      const la = an < 0n ? 0 : Number(an), lb = bn < 0n ? 0 : Number(bn), n = Math.min(la, lb);
      if (budget() !== 0x7fffffffffffffffn && !charge(Math.floor(n / 16))) return -1n;
      const m = new Uint8Array(mem.buffer);
      const at = process.env.CONF_TEXT_SIGNED ? (i) => m[i] << 24 >> 24 : (i) => m[i];   // the control: bytes above 127 taken for negative ones
      for (let i = 0; i < n; ++i) if (m[ap + i] !== m[bp + i]) return at(ap + i) < at(bp + i) ? -1n : 1n;
      return la < lb ? -1n : la > lb ? 1n : 0n;
    },
    __ember_list_push: (place, plen) => {
      const pl = acquire(place, plen); if (!pl) return -1n;
      if (!ensure(pl, pl.len + 1, false)) return -1n;
      const at = pl.len; pl.len += 1; publish(pl); return BigInt(at);
    },
    __ember_list_insert: (place, plen, i) => {
      const pl = acquire(place, plen); if (!pl) return -1n;
      if (i < 0n || i > BigInt(pl.len)) return oob(pl);
      const ix = Number(i), esz = pl.p.esz;
      if (!charge(Math.floor((pl.len - ix) * esz / 16))) return -1n;
      if (!ensure(pl, pl.len + 1, false)) return -1n;
      const m = new Uint8Array(mem.buffer), count = pl.len - ix;
      if (count) m.copyWithin(pl.blk + (ix + 1) * esz, pl.blk + ix * esz, pl.blk + (ix + count) * esz);
      m.fill(0, pl.blk + ix * esz, pl.blk + (ix + 1) * esz);
      pl.len += 1; publish(pl); return i;
    },
    __ember_list_pop: (place, plen) => {
      const pl = acquire(place, plen); if (!pl) return -1n;
      if (pl.len === 0) return oob(pl);
      pl.len -= 1; publish(pl); return BigInt(pl.len);
    },
    __ember_list_remove: (place, plen, i) => {
      const pl = acquire(place, plen); if (!pl) return -1n;
      if (i < 0n || i >= BigInt(pl.len)) return oob(pl);
      const ix = Number(i), esz = pl.p.esz, count = pl.len - ix - 1;
      if (!charge(Math.floor(count * esz / 16))) return -1n;
      if (count) new Uint8Array(mem.buffer).copyWithin(pl.blk + ix * esz, pl.blk + (ix + 1) * esz, pl.blk + (ix + 1 + count) * esz);
      pl.len -= 1; publish(pl); return 0n;
    },
    __ember_list_remove_swap: (place, plen, i) => {
      const pl = acquire(place, plen); if (!pl) return -1n;
      if (i < 0n || i >= BigInt(pl.len)) return oob(pl);
      const ix = Number(i), esz = pl.p.esz;
      if (ix !== pl.len - 1) new Uint8Array(mem.buffer).copyWithin(pl.blk + ix * esz, pl.blk + (pl.len - 1) * esz, pl.blk + pl.len * esz);
      pl.len -= 1; publish(pl); return 0n;
    },
    __ember_list_set_len: (place, plen, n) => {
      const pl = acquire(place, plen, 'any'); if (!pl) return -1n;
      if (n < 0n) return oob(pl);
      if (isMap(pl)) {   // clear is all a map has
        if (n !== 0n) return oob(pl);
        if (pl.len > 0 && pl.table) { if (!charge(Math.floor(pl.tcap * 4 / 16))) return -1n; pl.table.fill(0); }
        pl.len = 0; pl.buildProbes = 0; if (!isTextVal(pl)) pl.blen = 0; pl.blive = 0; pl.found = -1; publish(pl); return 0n;
      }
      if (n > BigInt(pl.len)) {
        // the order of the C++ store: the zeroing is charged first (a 64-bit unsigned product, as there), then the size is checked, so a
        // count that is too large for any list ends with the same trap on every back end (`resize(xs, n)` hands a script's n to this)
        const esz = pl.p.esz;
        if (!charge(BigInt.asUintN(64, (n - BigInt(pl.len)) * BigInt(esz)) / 16n)) return -1n;
        if (n > BigInt(MAXE)) return raise('out of memory');
        const nn = Number(n);
        if (!ensure(pl, nn, false)) return -1n;
        new Uint8Array(mem.buffer).fill(0, pl.blk + pl.len * esz, pl.blk + nn * esz);
        pl.len = nn;
      } else pl.len = Number(n);
      publish(pl); return 0n;
    },
    __ember_list_reserve: (place, plen, n) => {
      const pl = acquire(place, plen, 'any'); if (!pl) return -1n;
      if (n < 0n) return oob(pl);
      if (isMap(pl)) {
        if (n > BigInt(MAXM)) return raise('out of memory');
        if (!ensureMap(pl, Number(n), true)) return -1n;
        publish(pl); return 0n;
      }
      if (n > BigInt(MAXE)) return raise('out of memory');
      if (!ensure(pl, Number(n), true)) return -1n;
      publish(pl); return 0n;
    },
    __ember_map_find: (place, plen, key) => {
      const pl = acquire(place, plen, 'map'); if (!pl) return -1n;
      const r = lookup(pl, canon(pl, key));
      if (!chargeProbes(r.probes)) return -1n;
      pl.found = r.at;
      return BigInt(r.at);
    },
    __ember_map_at: (place, plen, key) => {
      const pl = acquire(place, plen, 'map'); if (!pl) return -1n;
      const r = lookup(pl, canon(pl, key));
      if (!chargeProbes(r.probes)) return -1n;
      pl.found = r.at;
      if (r.at < 0) return oob(pl);
      return BigInt(r.at);
    },
    __ember_map_put: (place, plen, key) => {
      const pl = acquire(place, plen, 'map'); if (!pl) return -1n;
      const k = canon(pl, key);
      let r = lookup(pl, k);
      if (!chargeProbes(r.probes)) return -1n;
      if (r.at >= 0) { pl.found = r.at; return BigInt(r.at); }
      const grows = pl.len + 1 > pl.cap;
      if (!ensureMap(pl, pl.len + 1, false)) return -1n;
      if (grows) r = lookup(pl, k);   // the table is new: the slot is looked up there
      pl.buildProbes += r.probes ? r.probes : 1;
      const esz = pl.p.esz, ksz = pl.p.ksz, at = pl.len, m = new Uint8Array(mem.buffer);
      for (let b = 0; b < ksz; ++b) m[pl.kblk + at * ksz + b] = Number((k >> BigInt(8 * b)) & 0xffn);
      m.fill(0, pl.blk + at * esz, pl.blk + (at + 1) * esz);
      pl.table[r.slot] = at + 1;
      pl.len += 1; pl.found = at; publish(pl); return BigInt(at);
    },
    __ember_map_remove: (place, plen, key) => {
      const pl = acquire(place, plen, 'map'); if (!pl) return -1n;
      const r = lookup(pl, canon(pl, key));
      if (!chargeProbes(r.probes)) return -1n;
      if (r.at < 0) return 0n;
      const esz = pl.p.esz, ksz = pl.p.ksz, at = r.at, after = pl.len - at - 1;
      if (!charge(Math.floor(after * (esz + ksz) / 16) + Math.floor(pl.tcap / 16) + Math.floor(pl.buildProbes / 4))) return -1n;
      const goneV = isTextVal(pl) ? dv().getUint32(pl.blk + at * 8 + 4, true) - dv().getUint32(pl.blk + at * 8, true) : 0;
      if (after) {
        const m = new Uint8Array(mem.buffer);
        m.copyWithin(pl.kblk + at * ksz, pl.kblk + (at + 1) * ksz, pl.kblk + (at + 1 + after) * ksz);
        m.copyWithin(pl.blk + at * esz, pl.blk + (at + 1) * esz, pl.blk + (at + 1 + after) * esz);
      }
      if (goneV) pl.blive -= goneV;
      pl.len -= 1; pl.found = -1; rebuild(pl); publish(pl); return 0n;
    },
  };
  // the hash of the globals: the block with the 16 bytes of every pair zeroed, then each list's length and element bytes
  const hash = (gbytes) => {
    if (places.length === 0) return fnv(gbytes);
    const d = dv(), copy = Uint8Array.from(gbytes), parts = [];
    for (const p of places) {
      let ptr = d.getBigUint64(meta.globals_base + p.off, true), len = d.getBigInt64(meta.globals_base + p.off + 8, true);
      let vptr = p.ksz ? d.getBigUint64(meta.globals_base + p.off + 16, true) : 0n;
      let bptr = 0n, blen = 0n;   // a map with words as keys has a third pair: its letters
      if (p.text) { bptr = d.getBigUint64(meta.globals_base + p.off + 32, true); blen = d.getBigInt64(meta.globals_base + p.off + 40, true); }
      if (ptr === 0n || len < 0n || len > 0x7fffffffn) { ptr = 0n; vptr = 0n; len = 0n; }
      if (bptr === 0n || blen < 0n || blen > 0x7fffffffn || len === 0n) { bptr = 0n; blen = 0n; }
      parts.push([Number(ptr), Number(len), p.esz, p.ksz, Number(vptr), p.text ? 1 : 0, Number(bptr), Number(blen)]);
      copy.fill(0, p.off, p.off + (p.ksz ? (p.text ? 48 : 32) : 16));
    }
    let h = fnvStep(0xcbf29ce484222325n, copy);
    const m = new Uint8Array(mem.buffer);
    for (const [ptr, len, esz, ksz, vptr, text, bptr, blen] of parts) {
      const lb = new Uint8Array(8); new DataView(lb.buffer).setBigInt64(0, BigInt(len), true);
      h = fnvStep(h, lb);
      if (len && ksz) h = fnvStep(h, m.subarray(ptr, ptr + len * ksz));
      if (len) h = fnvStep(h, m.subarray(ksz ? vptr : ptr, (ksz ? vptr : ptr) + len * esz));
      if (text) {
        const bb = new Uint8Array(8); new DataView(bb.buffer).setBigInt64(0, BigInt(blen), true);
        h = fnvStep(h, bb);
        if (blen) h = fnvStep(h, m.subarray(bptr, bptr + blen));
      }
    }
    return h.toString(16).padStart(16, '0');
  };
  return { nat, hash };
}

// ----- the imported-memory mode (plan_WASM_BACKEND.md 12.12) -----
// The host owns the memory, the budget, the call-depth limit and the trap record, and provides the natives the module imports as
// ember.<name>. The test natives are the JavaScript twins of the ones in backend_conf_runner.cpp: the same functions, so a script
// that calls them gives the same result on every backend.
function makeHost(meta, mem) {
  const dv = () => new DataView(mem.buffer);
  const st = { tab: new Array(16).fill(0n), pending: null };
  const u8 = () => new Uint8Array(mem.buffer);
  const k = (v) => Number(BigInt.asIntN(64, v) & 15n);
  const I = (v) => BigInt.asIntN(64, v);
  const f32 = Math.fround;
  // f64_bits and its three sisters (extensions/math): one pattern for every NaN, as natively. CONF_RAW_NAN=1 is the control: this host
  // then shows a NaN with its sign set, as an x86-64 processor makes it, and the fuzzer's `bits` row has to notice.
  const fb = new DataView(new ArrayBuffer(8)), rawNan = !!process.env.CONF_RAW_NAN;
  const nat = {
    f64_bits: (x) => { if (x !== x) return rawNan ? 0xfff8000000000000n : 0x7ff8000000000000n; fb.setFloat64(0, x); return fb.getBigUint64(0); },
    f32_bits: (x) => { if (x !== x) return rawNan ? 0xffc00000n : 0x7fc00000n; fb.setFloat32(0, x); return BigInt(fb.getUint32(0)); },
    f64_from_bits: (b) => { fb.setBigUint64(0, BigInt.asUintN(64, b)); return fb.getFloat64(0); },
    f32_from_bits: (b) => { fb.setUint32(0, Number(BigInt.asUintN(32, b))); return fb.getFloat32(0); },
    t_k0: () => 41n,
    t_clear: () => { st.tab.fill(0n); },
    t_get: (a) => st.tab[k(a)],
    t_set1: (v) => { st.tab[0] = v; },
    t_add2: (a, b) => I(a + b * 3n),
    t_set: (a, v) => { st.tab[k(a)] = v; },
    t_add3: (a, b, c) => I(a * 7n + b * 5n + c),
    t_set3: (a, b, c) => { st.tab[k(a)] = I(b * 1000n + c); },
    t_mix4: (a, b, c, d) => I(BigInt.asUintN(64, a) * 1000003n ^ BigInt.asUintN(64, b) * 8191n ^ BigInt.asUintN(64, c) * 131n ^ BigInt.asUintN(64, d)),
    t_note4: (a, b, c, d) => { st.tab[k(a)] = I(st.tab[k(a)] + b + c * 2n + d * 3n); },
    t_sum: (p, n) => { let s = 0n; const m = u8(); for (let i = 0n; i < n; ++i) s += BigInt(m[p + Number(i)]); return s; },
    t_note_slice: (p, n) => { st.tab[1] = I(st.tab[1] + (n !== 0n ? BigInt(u8()[p]) : -1n)); },
    t_at: (p, n, i) => (i >= 0n && i < n ? BigInt(u8()[p + Number(i)]) : -1n),
    t_fill: (p, n, v) => { const m = u8(); for (let i = 0n; i < n; ++i) m[p + Number(i)] = Number(BigInt.asUintN(8, v)); return n; },
    t_charge: (n) => { const d = dv(); let b = d.getBigInt64(meta.budget_addr, true) - n; const out = b; if (b < 0n) b = 0n; d.setBigInt64(meta.budget_addr, b, true); return out; },
    t_pend: () => { if (st.pending === null) { st.pending = { reason: 'out of memory', left: dv().getBigInt64(meta.budget_addr, true) }; dv().setBigInt64(meta.budget_addr, 0n, true); } },
    t_fz: () => 1.5,
    t_f1: (x) => f32(f32(x * 2) + 0.25),
    t_f2: (x, y) => f32(x - f32(y * 0.5)),
    t_f3: (x, y, z) => f32(f32(x * y) + z),
    t_d1: (x) => x * 3 - 1,
    t_if: (a, b) => I(a * 7n + BigInt(Math.trunc(f32(b * 100)))),
    t_fi: (a, b) => I(b * 5n - BigInt(Math.trunc(f32(a * 10)))),
    t_five: (a, b, c, d, e) => I(a + b * 3n + c * 9n + d * 27n + e * 81n),
    t_note5: (k0, a, b, c, d) => { st.tab[k(k0)] = I(st.tab[k(k0)] + a + b * 2n + c * 3n + d * 4n); },
    t_f4: (a, b, c, d) => f32(f32(f32(f32(a * 1) + f32(b * 2)) + f32(c * 3)) + f32(d * 4)),
    t_f4i: (a, b, c, d) => BigInt(Math.trunc(f32(f32(f32(f32(a + f32(b * 2)) + f32(c * 4)) + f32(d * 8)) * 16))),
    t_idd: (a, b, c) => Number(a) * 0.5 + b * 3 - c,
    t_mix4d: (a, b, c, d) => Number(a) * 2 + b * 0.25 + c - Number(d),
    t_ifi: (a, b, c) => f32(f32(f32(f32(Number(a)) * 0.5) + b) + f32(f32(Number(c)) * 0.125)),
    $fmod: (a, b) => a % b,
  };
  return { st, nat };
}

function runCaseImported(mod, meta, name, limit, places, budgetLimit) {
  // The call-depth limit is the host's, set at run time. A module without depth checks is correct only from meta.min_call_depth up:
  // below that it must not run (the console runs that call on the interpreter), so a lower limit is a case this back end does not take.
  if (limit && limit < meta.min_call_depth) return `wasm ${name} SKIPPED`;
  const runBudget = budgetLimit ? BigInt(budgetLimit) : BUDGET;
  const mem = new WebAssembly.Memory({ initial: meta.pages });
  const host = makeHost(meta, mem);
  const lists = makeListStore(meta, mem, places || [], host);
  Object.assign(host.nat, lists.nat);
  const imp = { env: { memory: mem }, ember: {} };
  for (const i of WebAssembly.Module.imports(mod)) {
    if (i.module !== 'ember') continue;
    if (!host.nat[i.name]) throw new Error('no host native ' + i.name);
    imp.ember[i.name] = host.nat[i.name];
  }
  const dv = new DataView(mem.buffer);
  dv.setBigInt64(meta.budget_addr, runBudget, true);
  dv.setInt32(meta.depth_limit_addr, limit || meta.max_call_depth, true);
  const inst = new WebAssembly.Instance(mod, imp);
  const ex = inst.exports[name];
  if (typeof ex !== 'function') return `wasm ${name} TRAP illegal instruction LOC 0:0 OPS - UNITS 0 GHASH ${'0'.repeat(16)}`;
  const gslice = () => new Uint8Array(mem.buffer, meta.globals_base, meta.globals_size);
  // the work done: what was left when a native raised a pending trap (the budget is saturated to 0 then), else what is left now
  const units = () => runBudget - (host.st.pending !== null && host.st.pending.left !== undefined ? host.st.pending.left : new DataView(mem.buffer).getBigInt64(meta.budget_addr, true));
  const ghash = () => lists.hash(gslice());
  try {
    const r = ex();
    const bits = r === undefined ? 0n : BigInt.asUintN(64, r);
    return `wasm ${name} RESULT 0x${bits.toString(16).padStart(16, '0')} UNITS ${units()} GHASH ${ghash()}`;
  } catch (e) {
    if (!(e instanceof WebAssembly.RuntimeError)) throw e;
    const d = new DataView(mem.buffer);
    const site = d.getUint32(meta.trap_record, true);
    let reason = 'illegal instruction', line = 0, col = 0, ops = '-';
    if (site >= 1 && site <= meta.sites.length) {
      const s = meta.sites[site - 1];
      reason = REASONS[s[0]] || 'unknown'; line = s[3]; col = s[4];
      if (s[5]) ops = `${d.getBigInt64(meta.trap_record + 8, true)},${d.getBigInt64(meta.trap_record + 16, true)}`;
      // a trap a native raised wins over whatever check noticed it (the budget check, or the bounds check after a refusal), and has no operands
      if (host.st.pending !== null) { reason = host.st.pending.reason; ops = '-'; }
    }
    return `wasm ${name} TRAP ${reason} LOC ${line}:${col} OPS ${ops} UNITS ${units()} GHASH ${ghash()}`;
  }
}

if (require.main === module) {
  const args = process.argv.slice(2);
  let budgetLimit = 0;
  const pos = [];
  for (let i = 0; i < args.length; i++) {
    if (args[i] === '--budget' && i + 1 < args.length) {
      budgetLimit = Number(args[++i]);
      if (!Number.isInteger(budgetLimit) || budgetLimit <= 0) { console.error('run_wasm.cjs: bad --budget value'); process.exit(2); }
    } else pos.push(args[i]);
  }
  const [path, ...cases] = pos;
  if (!path) { console.error('usage: node run_wasm.cjs [--budget N] module.wasm case...'); process.exit(2); }
  const { mod, meta } = load(path);
  for (const c of cases) console.log(runCase(mod, meta, c, undefined, budgetLimit));
}
module.exports = { load, runCase, runCaseImported, fnv, REASONS };
