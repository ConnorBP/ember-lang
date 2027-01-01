// node make_vectors.mjs [--check]: writes vectors.json and vectors.txt beside it (or compares them) from reference.mjs and the twin of
// contract_game.ember. Both say the same; the text is for the C++ tests, one vector a line, fields divided by a tab:
//   random SEED rnd(6) rnd(1000) rnd(2^32) rnd(1) rnd(2^53-1) | good NAME SEED LOG STEPS FINISH_REASON HASH SLOT0..SLOT15 | bad NAME REASON LOG (seed 12345) |
//   picture NAME BYTES: the draw list of ew_draw(alpha 0) after the last step of the good log of that name, as it lies in memory
import fs from 'node:fs';
import crypto from 'node:crypto';
import { DEFAULT_LIMITS, REASON as R } from '../../web/ember_window_const.mjs';
import { makeLog, readLog, Random, hashHead, ZERO } from './reference.mjs';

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
const body = (...bytes) => { const b = Buffer.concat([base.subarray(0, 96), Buffer.from(bytes)]); b.writeUInt32LE(bytes.length, 12); return b; };
const steps = (n, b) => { b.writeUInt32LE(n, 8); return b; };
const bad = [
  ['empty', Buffer.alloc(0), R.SHORT], ['head cut off', base.subarray(0, 95), R.SHORT],
  ['magic', cut((b) => { b[0] = 0x65; }), R.MAGIC], ['version 0', cut((b) => { b[4] = 0; }), R.VERSION], ['version 2', cut((b) => { b[4] = 2; }), R.VERSION],
  ['compiled game bit', cut((b) => { b[5] = 1; }), R.HEAD], ['head size', cut((b) => { b[6] = 97; }), R.HEAD],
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

const random = Object.fromEntries([0, 1, 12345, 4294967295].map((s) => { const q = new Random(s); return [s, [q.rnd(6), q.rnd(1000), q.rnd(4294967296), q.rnd(1), q.rnd(9007199254740991)]]; }));
const text = JSON.stringify({ about: 'made by make_vectors.mjs; the engine hash in the logs is 32 x ee: read them with EW_ANY_ENGINE', source: 'contract_game.ember', sourceSha256: hex(sha), limits,
  random: { about: 'rnd(6), rnd(1000), rnd(2^32), rnd(1), rnd(2^53 - 1) after each seed', ...random }, good, badSeed: seed, bad: bad.map(([name, b, reason]) => ({ name, reason, log: hex(b) })) }, null, 1) + '\n';
const lines = [...Object.entries(random).map(([s, v]) => ['random', s, ...v]), ...good.map((g) => ['good', g.name, g.seed, g.log, g.expect.steps, g.expect.finishReason, g.expect.stateHash, ...g.expect.results]), ...good.map((g) => ['picture', g.name, g.picture]), ...bad.map(([name, b, reason]) => ['bad', name, reason, hex(b) || '-'])];
const files = { 'vectors.json': text, 'vectors.txt': lines.map((l) => l.join('\t')).join('\n') + '\n' };
if (process.argv.includes('--check')) {
  let ok = true;
  for (const f in files) { const same = fs.readFileSync(here(f), 'utf8') === files[f]; ok = ok && same; console.log((same ? 'ok   ' : 'FAIL ') + f + ' is what the reference gives'); }
  process.exit(ok ? 0 : 1);
}
for (const f in files) fs.writeFileSync(here(f), files[f]);
console.log('wrote', good.map((g) => g.name + ' ' + g.log.length / 2 + ' bytes, ' + g.expect.steps + ' steps, ' + g.expect.stateHash).join('; '), '|', bad.length, 'bad logs');
