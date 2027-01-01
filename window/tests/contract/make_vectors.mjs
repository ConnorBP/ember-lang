// node make_vectors.mjs [--check]: writes vectors.json and vectors.txt beside it (or compares them) from reference.mjs and the twin of
// contract_game.ember. Both say the same; the text is for the C++ tests, one vector a line, fields divided by a tab:
//   random SEED rnd(6) rnd(1000) rnd(2^32) rnd(1) rnd(2^53-1) | good NAME SEED LOG STEPS FINISH_REASON HASH SLOT0..SLOT15 | bad NAME REASON LOG (seed 12345) |
//   picture NAME BYTES: the draw list of ew_draw(alpha 0) after the last step of the good log of that name, as it lies in memory
// and the same for contract_params.ember, whose runs have params (PARAMS: the numbers with a space between them, '-' for none):
//   pgood NAME PARAMS SEED LOG STEPS FINISH_REASON HASH SLOT0..SLOT15 PICTURE | pbad NAME REASON LOG (the seed 12345, the params of the good log 'room')
import fs from 'node:fs';
import crypto from 'node:crypto';
import { DEFAULT_LIMITS, REASON as R } from '../../web/ember_window_const.mjs';
import { makeLog, readLog, Random, hashHead, ZERO, HEAD } from './reference.mjs';

const here = (f) => new URL(f, import.meta.url);
const source = fs.readFileSync(here('contract_game.ember'));
const sha = new Uint8Array(crypto.createHash('sha256').update(source).digest());
const engine = new Uint8Array(32).fill(0xee), limits = { ...DEFAULT_LIMITS }, hex = (b) => Buffer.from(b).toString('hex');

// contract_game.ember by hand
function twin(records, seed) {
  const rules = new Random(seed), g = { presses: 0, sum: 0, turned: 0, odd: 1.5, dots: [[0, 0, 0], [-7, 1, 0], [0, 0, 0.5]], trail: [], near: new Map(), words: new Map() };
  let prev = ZERO, step = 0, fin = null; const results = [];
  for (const r of records) {
    step++;
    const A = 4, held = r.keys.includes(A), was = prev.keys.includes(A);
    if (held && !was) g.presses++;
    if (!held && was) g.dots[0][0]++;
    g.sum += r.x - r.y; g.turned += r.wheel;
    if ((r.buttons & 1) && !(prev.buttons & 1)) { g.trail.push(rules.rnd(1000)); g.near.set(step % 3, step); }
    if (step === 2) { g.odd = NaN; g.words.set('hi', 5); }
    results[0] = g.presses * 1000 + g.turned; results[1] = g.sum; results[2] = g.trail.length;
    prev = r;
    if (r.keys.includes(41)) { fin = 7; break; }
  }
  const h = hashHead({ step, finished: fin !== null, finishReason: fin || 0, random: rules.s, results, view: [320, 180, 0], input: prev }).int(8, 4);
  h.int(g.presses, 8).int(g.sum, 8).int(g.turned, 8).f64(g.odd);
  for (const [x, hot, f] of g.dots) h.int(x, 4).int(hot, 1).f32(f);
  h.int(g.trail.length, 8); for (const v of g.trail) h.int(v, 8);
  h.int(g.near.size, 8); for (const [k, v] of g.near) h.int(k, 4).int(v, 8);
  h.int(g.words.size, 8); for (const [k, v] of g.words) { const b = new TextEncoder().encode(k); h.int(b.length, 8).bytes(b).int(v, 8); }
  return { steps: step, finished: fin !== null, finishReason: fin, results: Array.from({ length: 16 }, (_, i) => results[i] || 0), stateHash: h.text() };
}

// what paint() of the game draws, as bytes: cls and one rectangle. An empty list means that @on_draw trapped.
const word = (v) => { const b = Buffer.alloc(4); b.writeUInt32LE(v); return b; }, f32 = (v) => { const b = Buffer.alloc(4); b.writeFloatLE(v); return b; }, colour = (v) => { const b = Buffer.alloc(4); b.writeUInt32BE(v); return b; };
const picture = hex(Buffer.concat([word(1 | 2 << 8), colour(0x101820ff), word(2 | 6 << 8), f32(-5), f32(-5), f32(10), f32(10), colour(0xffc040ff)]));

const rec = (o = {}) => ({ ...ZERO, flags: 3, ...o }), many = (n, r) => Array.from({ length: n }, () => r);
const runs = {
  short: { seed: 12345, records: [ZERO, ZERO, rec({ keys: [4], x: 80, y: -40 }), rec({ keys: [4], x: 81, y: -40, buttons: 1 }), rec({ x: 81, y: -40, buttons: 1, wheel: 2 }),
    rec({ x: 81, y: -40, wheel: -1 }), ...many(3, rec({ x: -1280, y: 720 })), rec({ keys: [4, 80], x: -1280, y: 720, buttons: 3 }), rec({ keys: [41], x: 1280, y: -720 })] },
  long: { seed: 4294967295, records: [...many(200, rec()), ...Array.from({ length: 300 }, (_, i) => rec({ keys: i % 7 < 3 ? [4, 113] : [26], x: ((i * 37) % 2561) - 1280, y: ((i * 11) % 1441) - 720, buttons: i % 5 === 0 ? 1 : 0, wheel: i % 50 === 0 ? 1 : 0 })),
    ...many(128, ZERO), rec({ keys: [41] })] },
};
const good = Object.entries(runs).map(([name, v]) => { const log = makeLog(v.records, { seed: v.seed, limits, engine, source: sha }); return { name, seed: v.seed, log: hex(log), expect: twin(v.records, v.seed), picture }; });

// one fault each, on the short log
const base = Buffer.from(good[0].log, 'hex'), seed = runs.short.seed;
const cut = (f) => { let b = Buffer.from(base); b = f(b) || b; return b; };
const body = (...bytes) => { const b = Buffer.concat([base.subarray(0, HEAD), Buffer.from(bytes)]); b.writeUInt32LE(bytes.length, 12); return b; };
const steps = (n, b) => { b.writeUInt32LE(n, 8); return b; };
const bad = [
  ['empty', Buffer.alloc(0), R.SHORT], ['head cut off', base.subarray(0, HEAD - 1), R.SHORT],
  ['magic', cut((b) => { b[0] = 0x65; }), R.MAGIC], ['version 0', cut((b) => { b[4] = 0; }), R.VERSION], ['version 1', cut((b) => { b[4] = 1; }), R.VERSION], ['version 3', cut((b) => { b[4] = 3; }), R.VERSION],
  ['compiled game bit', cut((b) => { b[5] = 1; }), R.HEAD], ['head size', cut((b) => { b[6] = HEAD + 1; }), R.HEAD], ['the head size of version 1', cut((b) => { b[6] = 96; }), R.HEAD],
  ['last byte missing', base.subarray(0, base.length - 1), R.LENGTH], ['one byte behind', Buffer.concat([base, Buffer.from([0x80])]), R.LENGTH],
  ['body bytes 4294967295', cut((b) => { b.writeUInt32LE(0xffffffff, 12); }), R.LENGTH],
  ['4294967295 steps', cut((b) => { b.writeUInt32LE(0xffffffff, 8); }), R.STEP_LIMIT],
  ['other work a step', cut((b) => { b[20] ^= 1; }), R.LIMITS], ['other depth', cut((b) => { b[28] ^= 1; }), R.LIMITS],
  ['other seed', cut((b) => { b[16] ^= 1; }), R.SEED], ['other source', cut((b) => { b[64] ^= 1; }), R.SOURCE],
  ['one step less', cut((b) => { b.writeUInt32LE(runs.short.records.length - 1, 8); }), R.STEP_COUNT],
  ['one step more', cut((b) => { b.writeUInt32LE(runs.short.records.length + 1, 8); }), R.STEP_COUNT],
  ['no change named', steps(1, body(0)), R.CODING], ['unknown bit', steps(1, body(0x20)), R.CODING],
  ['two repeats', steps(2, body(0x80, 0x80)), R.CODING], ['mouse did not move', steps(1, body(1, 0, 0)), R.CODING],
  ['needless byte in a number', steps(1, body(1, 0x82, 0, 2)), R.CODING], ['mouse number of 4 bytes', steps(1, body(1, 0x82, 0x80, 0x80, 1, 2)), R.CODING],
  ['repeat number of 6 bytes', steps(1, body(255, 0x80, 0x80, 0x80, 0x80, 0x80, 1)), R.CODING],
  ['keys not rising', steps(1, body(2, 2, 5, 4)), R.CODING], ['no keys', steps(1, body(2, 0)), R.CODING],
  ['same buttons', steps(1, body(4, 0)), R.CODING], ['same flags', steps(1, body(8, 0)), R.CODING], ['same wheel', steps(1, body(16, 0)), R.CODING],
  ['cut in the mouse', steps(1, body(1, 2)), R.CUT], ['cut in the keys', steps(1, body(2, 3, 4)), R.CUT], ['cut in a repeat', steps(200, body(255)), R.CUT], ['cut before the wheel', steps(1, body(16)), R.CUT],
  ['key 0', steps(1, body(2, 1, 0)), R.RANGE], ['key 43 (Tab)', steps(1, body(2, 1, 43)), R.RANGE], ['key 255', steps(1, body(2, 1, 255)), R.RANGE],
  ['button 32', steps(1, body(4, 32)), R.RANGE], ['flag 4', steps(1, body(8, 4)), R.RANGE], ['wheel -128', steps(1, body(16, 128)), R.RANGE],
  ['mouse beyond 32767', steps(1, body(1, 0x80, 0x80, 4, 0)), R.RANGE],
  ['repeat longer than the run', steps(5, body(0x85)), R.STEP_COUNT], ['repeat of 2^32 + 128 steps', steps(5, body(255, 0x80, 0x80, 0x80, 0x80, 0x10)), R.STEP_COUNT],
  // these need the game: the head is right, the body can be read
  ['mouse outside the view', steps(1, body(1, 0x82, 0x14, 0)), R.RANGE], ['no steps', steps(0, body()), R.NOT_FINISHED], ['never finished', steps(9, body(0x88)), R.NOT_FINISHED],
  ['a step after finish', steps(2, body(2, 1, 41, 0x80)), R.AFTER_FINISH],
];
for (const v of good) { const r = readLog(Buffer.from(v.log, 'hex'), { seed: v.seed, limits, engine, source: sha }); if (r.reason || hex(makeLog(r.records, { seed: v.seed, limits, engine, source: sha })) !== v.log) throw new Error(v.name); }
const needsGame = new Set(['mouse outside the view', 'no steps', 'never finished', 'a step after finish']);
for (const [name, b, want] of bad) { const got = readLog(b, { seed, limits, engine, source: sha }).reason; if (got !== (needsGame.has(name) ? 0 : want)) throw new Error('reference: ' + name + ' gives ' + got + ', wanted ' + want); }

// ---- params: another game, its twin, and logs with other lists
const withParams = fs.readFileSync(here('contract_params.ember')), shaOfIt = new Uint8Array(crypto.createHash('sha256').update(withParams).digest());
const i64 = (v) => BigInt.asIntN(64, v);
function paramsTwin(records, seed, params) {
  const list = params.map(BigInt), even = []; let sum = 0n, last = 0n, step = 0, prev = ZERO, fin = null;
  for (const v of list) { sum = i64(sum * 31n + v); if (v % 2n === 0n) even.push(v); }
  let results = [];
  for (const r of records) {
    step++; prev = r;
    if (list.length) last = i64(last * 3n + list[Math.abs(step + r.y) % list.length]);
    results = [Number(sum % 1000003n), Number(last % 1000003n), list.length];
    if (r.keys.includes(41)) { fin = list.length; break; }
  }
  const h = hashHead({ step, finished: fin !== null, finishReason: fin || 0, random: new Random(seed).s, results, view: [320, 180, 0], input: prev }).int(3, 4).int(sum, 8).int(last, 8).int(even.length, 8);
  for (const v of even) h.int(v, 8);
  return { steps: step, finished: fin !== null, finishReason: fin, results: Array.from({ length: 16 }, (_, i) => results[i] || 0), stateHash: h.params(list).text() };
}
// (without params there is no param(0), and @on_draw traps: an empty picture)
const paramsPicture = (list) => (list.length ? hex(Buffer.concat([word(1 | 2 << 8), colour(0x101820ff), word(2 | 6 << 8), f32(Number(BigInt(list[0]) % 100n)), f32(list.length), f32(10), f32(10), colour(0xffffffff)])) : '');
const played = Array.from({ length: 40 }, (_, i) => rec({ keys: i === 39 ? [41] : [], x: i * 9, y: i >> 1 }));
const room = ['3', '0', '12', '7', '7', '2', '1', '4', '-1', '640', '-320', '90', '2', '5', '1', '1', '0', '30', '6', '12345', '9007199254740991'];
const lists = { none: [], room, 'another order': [...room.slice(1), room[0]], edges: ['0', '-1', '9223372036854775807', '-9223372036854775808', '9007199254740993', '-9007199254740993'] };
const logOf = (params, more = {}) => Buffer.from(makeLog(played, { seed, params, limits, engine, source: shaOfIt, ...more }));
const pgood = Object.entries(lists).map(([name, params]) => ({ name, params, seed, log: hex(logOf(params)), expect: paramsTwin(played, seed, params), picture: paramsPicture(params) }));
const bent = (f, log = logOf(room)) => { f(log); return log; }, swapped = (a, b) => { const l = [...room]; [l[a], l[b]] = [l[b], l[a]]; return l; };
const pbad = [
  ['another number', logOf(room.with(4, '8')), R.PARAMS], ['the last number by one', logOf(room.with(20, '9007199254740990')), R.PARAMS], ['two numbers changed places', logOf(swapped(0, 2)), R.PARAMS],
  ['one number fewer', logOf(room.slice(0, 20)), R.PARAMS], ['one number more', logOf([...room, '0']), R.PARAMS], ['no params', logOf([]), R.PARAMS],
  ['the highest bit of a number', bent((b) => { b[HEAD + 8 * 20 + 7] ^= 128; }), R.PARAMS],
  ['a count one less', bent((b) => { b.writeUInt32LE(20, 96); }), R.LENGTH], ['a count one more', bent((b) => { b.writeUInt32LE(22, 96); }), R.LENGTH], ['a count of 4294967295', bent((b) => { b.writeUInt32LE(0xffffffff, 96); }), R.LENGTH],
  ['a count that is nothing in 32 bits', bent((b) => { b.writeUInt32LE(0x20000000, 96); }, logOf([])), R.LENGTH], ['cut inside a number', logOf(room).subarray(0, HEAD + 8 * 9 + 3), R.LENGTH],
  ['a number counted to the body', bent((b) => { b.writeUInt32LE(20, 96); b.writeUInt32LE(b.readUInt32LE(12) + 8, 12); }), R.PARAMS],
  ['another seed too', logOf(room.with(0, '4'), { seed: seed + 1 }), R.SEED], ['another source too', logOf(room.with(0, '4'), { source: sha }), R.SOURCE], ['other params and a broken body', bent((b) => { b[b.length - 1] = 0; }, logOf(room.with(0, '4'))), R.PARAMS],
  ['a broken body', bent((b) => { b[b.length - 1] = 0; }), R.RANGE],
];
for (const v of pgood) { const ask = { seed, params: v.params, limits, engine, source: shaOfIt }, r = readLog(Buffer.from(v.log, 'hex'), ask); if (r.reason || hex(makeLog(r.records, ask)) !== v.log) throw new Error(v.name); }
for (const [name, b, want] of pbad) { const got = readLog(b, { seed, params: room, limits, engine, source: shaOfIt }).reason; if (got !== want) throw new Error('reference: ' + name + ' gives ' + got + ', wanted ' + want); }

const random = Object.fromEntries([0, 1, 12345, 4294967295].map((s) => { const q = new Random(s); return [s, [q.rnd(6), q.rnd(1000), q.rnd(4294967296), q.rnd(1), q.rnd(9007199254740991)]]; }));
const text = JSON.stringify({ about: 'made by make_vectors.mjs; the engine hash in the logs is 32 x ee: read them with EW_ANY_ENGINE', source: 'contract_game.ember', sourceSha256: hex(sha), limits,
  random: { about: 'rnd(6), rnd(1000), rnd(2^32), rnd(1), rnd(2^53 - 1) after each seed', ...random }, good, badSeed: seed, bad: bad.map(([name, b, reason]) => ({ name, reason, log: hex(b) })),
  params: { about: 'runs of contract_params.ember with params; the bad logs are read with the seed above and the params of the good log room', source: 'contract_params.ember', sourceSha256: hex(shaOfIt), good: pgood, bad: pbad.map(([name, b, reason]) => ({ name, reason, log: hex(b) })) } }, null, 1) + '\n';
const lines = [...Object.entries(random).map(([s, v]) => ['random', s, ...v]), ...good.map((g) => ['good', g.name, g.seed, g.log, g.expect.steps, g.expect.finishReason, g.expect.stateHash, ...g.expect.results]), ...good.map((g) => ['picture', g.name, g.picture]), ...bad.map(([name, b, reason]) => ['bad', name, reason, hex(b) || '-']),
  ...pgood.map((g) => ['pgood', g.name, g.params.join(' ') || '-', g.seed, g.log, g.expect.steps, g.expect.finishReason, g.expect.stateHash, ...g.expect.results, g.picture || '-']), ...pbad.map(([name, b, reason]) => ['pbad', name, reason, hex(b)])];
const files = { 'vectors.json': text, 'vectors.txt': lines.map((l) => l.join('\t')).join('\n') + '\n' };
if (process.argv.includes('--check')) {
  let ok = true;
  for (const f in files) { const same = fs.readFileSync(here(f), 'utf8') === files[f]; ok = ok && same; console.log((same ? 'ok   ' : 'FAIL ') + f + ' is what the reference gives'); }
  process.exit(ok ? 0 : 1);
}
for (const f in files) fs.writeFileSync(here(f), files[f]);
console.log('wrote', good.map((g) => g.name + ' ' + g.log.length / 2 + ' bytes, ' + g.expect.steps + ' steps, ' + g.expect.stateHash).join('; '), '|', bad.length, 'bad logs | with params:', pgood.map((g) => g.name + ' ' + g.expect.stateHash).join('; '), '|', pbad.length, 'bad logs');
