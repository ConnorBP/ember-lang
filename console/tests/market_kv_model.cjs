'use strict';
// A model of Cloudflare KV for the tests of the Market's server, and the few helpers they share. Pure 7-bit ASCII.
//   const W = new World();            one store in the middle, seen from several places
//   const kv = W.place('fra');        what a Pages Function gets as its binding there. A new binding of the same place (W.place('fra', true)) is
//                                     a new copy of the program: it remembers nothing of the one before.
// As the documentation has it: a value read in a place is kept there for 60 s, also "there is no such key"; what a place writes it sees at once, others
// when their kept copy is over; a list shows another place's keys up to 60 s later; the free plan stops at 1,000 writes, deletes and lists a day.
// The clock is the test's own (now()); each call takes `delay` turns of the event loop, so requests of one moment really overlap.
const fs = require('fs');
const os = require('os');
const path = require('path');
const { pathToFileURL } = require('url');

// The clock: it begins at eight in the morning (UTC) whenever the test is run, goes on by itself and jumps with pass().
const RealDate = Date;
const begun = RealDate.now();
let skew = RealDate.UTC(2027, 0, 4, 8, 0, 0) - begun;
class TestDate extends RealDate {
  constructor(...a) { if (a.length) super(...a); else super(TestDate.now()); }
  static now() { return RealDate.now() + skew; }
}
globalThis.Date = TestDate;
function pass(ms) { skew += ms; }
function morning() { const d = 86400000; pass(d - ((TestDate.now() - 8 * 3600000) % d)); }   // on to the next eight o'clock, when the day's numbers are new
// Chance is the same in every run: the servers ask Math.random when a copy of the program tells the others what it wrote. luck(0.99) makes it that number.
let dice = 1;
let fixed = null;
Math.random = () => { if (fixed !== null) return fixed; dice = (Math.imul(dice, 1664525) + 1013904223) >>> 0; return dice / 4294967296; };
function luck(x) { fixed = x === undefined ? null : x; }

class World {
  constructor(o) {
    this.keep = 60000;         // how old an answer may be
    this.delay = 2;            // turns of the event loop a call takes
    this.daily = Infinity;     // writes, deletes and lists of a day, each
    this.noList = false;
    Object.assign(this, o || {});
    this.data = new Map();     // key -> { v, at, by, had } (v null: deleted; had: it was there before this write)
    this.kept = new Map();     // place -> Map key -> { v, until }
    this.calls = 0;            // what a request may make 1,000 of: a get of up to 100 keys is one
    this.count = { reads: 0, writes: 0, deletes: 0, lists: 0 };
    this.log = [];             // [what, key]
    this.before = null;        // async (what, key, place): may wait or throw
  }
  reset() { this.calls = 0; this.count = { reads: 0, writes: 0, deletes: 0, lists: 0 }; this.log = []; }
  now() { return Date.now(); }
  seed(key, v) { this.data.set(key, { v: typeof v === 'string' ? v : JSON.stringify(v), at: this.now() - 3600000, by: '' }); }
  raw(key) { const r = this.data.get(key); return r ? r.v : null; }
  json(key) { const v = this.raw(key); return v === null ? null : JSON.parse(v); }
  keys(prefix) { return Array.from(this.data.keys()).filter((k) => k.startsWith(prefix || '') && this.data.get(k).v !== null).sort(); }
  async turn(what, key, place) {
    this.calls++;
    for (let i = 0; i < this.delay; i++) await new Promise((r) => setImmediate(r));
    if (this.before) await this.before(what, key, place);
  }
  place(name) {
    const W = this;
    if (!W.kept.has(name)) W.kept.set(name, new Map());
    const mine = W.kept.get(name);
    const one = (key) => {
      W.count.reads++;
      const c = mine.get(key);
      if (c && W.now() < c.until) return c.v;
      const r = W.data.get(key);
      const v = r ? r.v : null;
      mine.set(key, { v, until: W.now() + W.keep });
      return v;
    };
    const as = (v, type) => (v === null || v === undefined ? null : ((type && type.type) || type) === 'json' ? JSON.parse(v) : v);
    const write = async (key, v, what, opts) => {
      if (Buffer.byteLength(key) > 512) throw new Error('key too long');
      if (opts && opts.expirationTtl !== undefined && opts.expirationTtl < 60) throw new Error('expirationTtl under 60');
      await W.turn(what, key, name);
      if (W.count[what === 'put' ? 'writes' : 'deletes'] >= W.daily) throw new Error('KV ' + what + '() limit exceeded for the day.');
      W.count[what === 'put' ? 'writes' : 'deletes']++;
      W.log.push([what, key]);
      const was = W.data.get(key);
      W.data.set(key, { v, at: W.now(), by: name, had: !!was && was.v !== null });
      mine.set(key, { v, until: W.now() + W.keep });
    };
    const kv = {
      async get(key, type) {
        await W.turn('get', Array.isArray(key) ? key[0] : key, name);
        if (Array.isArray(key)) {
          if (key.length > 100) throw new Error('at most 100 keys');
          return new Map(key.map((k) => [k, as(one(k), type)]));
        }
        return as(one(key), type);
      },
      put: (key, v, opts) => write(key, typeof v === 'string' ? v : Buffer.from(v), 'put', opts).then(() => { if (opts && opts.metadata) W.data.get(key).meta = opts.metadata; }),
      delete: (key) => write(key, null, 'delete'),
      async list(o) {
        await W.turn('list', (o && o.prefix) || '', name);
        if (W.count.lists >= W.daily) throw new Error('KV list() limit exceeded for the day.');
        W.count.lists++;
        W.log.push(['list', (o && o.prefix) || '']);
        const p = (o && o.prefix) || '';
        const lim = (o && o.limit) || 1000;
        const from = o && o.cursor ? o.cursor : '';
        const seen = Array.from(W.data.entries())
          .filter(([k, r]) => k.startsWith(p) && k > from && (r.by === name || W.now() - r.at >= W.keep ? r.v !== null : r.had))
          .map(([k, r]) => (r.meta ? { name: k, metadata: r.meta } : { name: k }))
          .sort((a, b) => (a.name < b.name ? -1 : 1));
        const keys = seen.slice(0, lim);
        const more = seen.length > lim;
        return more ? { keys, list_complete: false, cursor: keys[keys.length - 1].name } : { keys, list_complete: true };
      },
    };
    if (W.noList) delete kv.list;
    return kv;
  }
}

// The two Functions, from `root`, or from a copy in a temporary folder with some text changed: the controls. Each patch is [file, from, to] and must fit.
const made = [];              // files and folders of the controls, removed one by one at the end
process.on('exit', () => { for (const p of made.reverse()) { try { if (fs.statSync(p).isDirectory()) fs.rmdirSync(p); else fs.unlinkSync(p); } catch (e) { /* gone */ } } });
const PARTS = ['functions/api/v1/[[route]].js', 'functions/api/v1/leaderboards/[[route]].js', 'tools/market/rules.cjs', 'tools/market/kv_store.cjs', 'tools/market/agent_grants.cjs', 'tools/market/boards.json', 'web/console/board_words.js'];
function copyWith(root, files, patches) {
  const base = fs.mkdtempSync(path.join(os.tmpdir(), 'market_fn.'));
  made.push(base);
  for (const [file] of patches) if (!files.includes(file)) throw new Error('control: ' + file + ' is not among the files that are copied');
  for (const rel of files) {
    let text = fs.readFileSync(path.join(root, rel), 'utf8');
    for (const [file, from, to] of patches) {
      if (file !== rel) continue;
      if (text.split(from).length !== 2) throw new Error('control: this text is in ' + rel + ' ' + (text.split(from).length - 1) + ' times: ' + from.slice(0, 60));
      text = text.replace(from, () => to);
    }
    const p = path.join(base, rel);
    const parts = rel.split('/').slice(0, -1);
    for (let i = 1; i <= parts.length; i++) { const d = path.join(base, ...parts.slice(0, i)); if (!fs.existsSync(d)) { fs.mkdirSync(d); made.push(d); } }
    fs.writeFileSync(p, text);
    made.push(p);
  }
  return base;
}
async function loadFunctions(root, patches) {
  const base = patches ? copyWith(root, PARTS, patches) : root;
  const load = (rel) => import(pathToFileURL(path.join(base, rel)).href);
  return { route: await load(PARTS[0]), lb: await load(PARTS[1]) };
}

const SITE = 'https://site.test';
function request(method, p, o) {
  const x = o || {};
  const headers = Object.assign({}, x.ip === null ? {} : { 'cf-connecting-ip': x.ip || '203.0.113.1' }, x.body !== undefined ? { 'content-type': 'application/json' } : {}, x.headers || {});
  return new Request((x.site || SITE) + p, { method, headers, body: x.body === undefined ? undefined : (typeof x.body === 'string' ? x.body : JSON.stringify(x.body)) });
}
async function answer(res) {
  const text = await res.text();
  let json = null;
  try { json = JSON.parse(text); } catch (e) { /* not json */ }
  return { status: res.status, json, text, headers: res.headers };
}
// the files that ship with the site: the list, and the text of each cart in it
function shipped(carts, texts) {
  return {
    fetch: async (q) => {
      const p = new URL(q.url).pathname;
      if (p === '/api/v1/index.json') return Response.json({ carts });
      const m = /^\/api\/v1\/carts\/([a-z0-9_-]+)\/cart\.ember$/.exec(p);
      if (m && texts && texts[m[1]] !== undefined) return new Response(texts[m[1]]);
      return new Response('', { status: 404 });
    },
  };
}

module.exports = { World, pass, morning, luck, copyWith, loadFunctions, request, answer, shipped, SITE };
