// T6 through the module: 200,000 logs with random damage, half of them with params. Each is refused with the reason the second reader (tests/contract/reference.mjs) gives, or it is one
// that may be read, and then the engine plays it and writes it again byte for byte. EW_LOGS sets another number.
import { WINDOW, api, module, text } from './data.mjs';
import { fromHex, paramsOfLog, stepsOfLog } from './proof.mjs';
import { HEAD, Random, readLog, makeLog } from '../contract/reference.mjs';
import { pathToFileURL } from 'node:url';
import path from 'node:path';

const { REASON } = api;
const GAMES = [text('tests/contract/contract_game.ember'), text('tests/contract/contract_params.ember')], GAME = GAMES[0];
const NEEDS_GAME = new Set([REASON.OK, REASON.RANGE, REASON.AFTER_FINISH, REASON.NOT_FINISHED]);

// `count`: how many params the logs have
function damage(rng, logs, count) {
  const FROM = HEAD + 8 * count, r = (n) => rng.rnd(n), log = Array.from(logs[r(10) < 9 ? 0 : 1]), at = () => { const w = r(count ? 6 : 4); return w > 3 ? 96 + r(FROM - 96) : w ? FROM + r(Math.max(1, log.length - FROM)) : r(log.length); };
  // the head told the truth again, so that the body is read
  const honest = (steps) => { const n = log.length - HEAD - 8 * (log[96] | log[97] << 8); if (log.length >= HEAD && n >= 0) for (let i = 0; i < 4; i++) { log[12 + i] = (n >>> (8 * i)) & 255; if (steps !== undefined) log[8 + i] = (steps >>> (8 * i)) & 255; } };
  const steps = () => log[8] | log[9] << 8;
  const kind = r(count ? 12 : 10);
  if (kind === 0) return Uint8Array.from({ length: r(300) }, () => r(256));
  if (kind === 1) { log.length = r(log.length); return Uint8Array.from(log); }
  if (kind === 2) { log.length = FROM; const n = r(40); for (let i = 0; i < n; i++) log.push(r(3) ? r(32) : r(256)); honest(r(60)); return Uint8Array.from(log); }
  if (kind > 9) {      // another number of params, in the count alone or with the numbers themselves
    const n = r(count + 4), b = new DataView(new ArrayBuffer(4)); b.setUint32(0, r(3) ? n : r(4294967296), true); for (let i = 0; i < 4; i++) log[96 + i] = b.getUint8(i);
    if (r(2)) { const now = HEAD + 8 * n; if (now < FROM) log.splice(now, FROM - now); else log.splice(FROM, 0, ...new Array(now - FROM).fill(0)); }
    if (r(2)) honest(); return Uint8Array.from(log);
  }
  for (let k = 1 + r(3); k > 0; k--) {
    const p = at(), how = r(7);
    if (how === 0) log[p] ^= 1 << r(8);
    else if (how === 1) log[p] = r(256);
    else if (how === 2) log.splice(p, 1);
    else if (how === 3) log.splice(p, 0, r(2) ? r(32) : 128 | r(128));
    else if (how === 4) { const n = r(4); log.splice(p, n, ...log.slice(FROM, FROM + n)); }
    else if (how === 5) { log.push(0x80 | r(3)); honest(steps() + (log[log.length - 1] & 127) + 1); }     // steps after the end
    // two repeats, one after the other, where one would do: the steps are right, only the way of writing is not
    else { log.push(0x80 | r(3), 0x80 | r(3)); honest(steps() + (log[log.length - 1] & 127) + (log[log.length - 2] & 127) + 2); }
  }
  if (r(5)) honest(r(3) ? undefined : steps() + r(3));
  return Uint8Array.from(log);
}

/** Compares what the engine and a reader say about `count` damaged logs, every second one of a run with params; gives the differences and the counts by reason. */
function compare(engine, reader, count, most = 5) {
  const vectors = JSON.parse(text('tests/contract/vectors.json')), logs = vectors.good.map((g) => fromHex(g.log)), seed = vectors.badSeed, room = vectors.params.good.find((g) => g.name === 'room'), withParams = fromHex(room.log);
  // the long log has another seed: take the short one's, the game is the same
  new DataView(logs[1].buffer).setUint32(16, seed, true);
  const common = { seed, limits: vectors.limits, engine: null }, rng = new Random(20261231), wrong = [], seen = {};
  const sides = [{ source: GAMES[0], logs, params: [], what: { ...common, source: Array.from(fromHex(vectors.sourceSha256)) } },
    { source: GAMES[1], logs: [withParams, withParams], params: paramsOfLog(withParams), what: { ...common, source: Array.from(fromHex(vectors.params.sourceSha256)), params: paramsOfLog(withParams) } }];
  for (let i = 0; i < count && wrong.length < most; i++) {
    const { source, params, what, logs: whole } = sides[i % 2], log = damage(rng, whole, params.length), read = reader(log, what), got = engine.replay({ source, seed, params, log, anyEngine: true });
    seen[got.reasonName] = (seen[got.reasonName] || 0) + 1;
    const say = (t) => wrong.push(`log ${i} (${Buffer.from(log).toString('hex').slice(0, 400)}): ${t}`);
    if (read.reason !== 0) { if (got.reason !== read.reason || got.steps !== 0 || got.ok) say(`${got.reasonName} after ${got.steps} steps, the reader says ${read.reason}`); continue; }
    if (!NEEDS_GAME.has(got.reason)) { say(`${got.reasonName}, but it can be read`); continue; }
    const again = makeLog(read.records, { ...what, engine: log.slice(32, 64) });
    if (Buffer.compare(again, log) !== 0) { say('it can be read but would be written in another way'); continue; }
    if (got.reason === REASON.RANGE || got.reason === REASON.AFTER_FINISH) continue;
    // and the engine writes it so: play it live
    const run = engine.start({ source, seed, params }); for (const r of stepsOfLog(log)) run.step(r);
    const mine = run.takeLog(); mine.set(log.subarray(32, 64), 32);
    if (Buffer.compare(mine, log) !== 0) say('the engine writes it in another way');
    else if (run.stateHash() !== got.stateHash) say('played live it ends in another state');
    run.destroy();
  }
  return { wrong, seen };
}

export async function logTests(s) {
  const engine = await api.createEngine({ module }), count = Number(process.env.EW_LOGS || 200000), t0 = performance.now(), m0 = engine.memoryBytes();
  const { wrong, seen } = compare(engine, readLog, count);
  s.eq(wrong, [], `T6 ${count} damaged logs: refused for the right reason, or played and written again byte for byte (${((performance.now() - t0) / 1000).toFixed(0)} s)`);
  console.log('     ' + Object.entries(seen).sort((a, b) => b[1] - a[1]).map(([k, v]) => k + ' ' + v).join(', '));
  s.ok(['OK', 'SHORT', 'MAGIC', 'VERSION', 'HEAD', 'LENGTH', 'STEP_LIMIT', 'LIMITS', 'SOURCE', 'SEED', 'PARAMS', 'CUT', 'CODING', 'RANGE', 'STEP_COUNT', 'AFTER_FINISH', 'NOT_FINISHED'].every((k) => seen[k] > 0), 'and every reason a log can have by itself came up');
  s.ok(engine.memoryBytes() - m0 < 8 * 1048576, 'and the engine did not grow with them', `${m0} -> ${engine.memoryBytes()}`);
  // A log of this very build that is ok, and then every bit of it turned over once: nothing the head claims (version, steps, length, seed, limits, build, source) can be untrue
  // in a log that is ok. In the body it can only be another run, and that one is written so.
  const params = [7n, -2n, 0n, 9007199254740993n], game = { source: GAME, seed: 9, params };
  const mine = engine.start(game); for (let i = 0; i < 90; i++) mine.step({ mouseX: i % 3 ? 5 * i : 0, keys: i === 89 ? [api.KEYS.Escape] : i % 5 ? [4] : [], wheel: i % 40 === 0 ? 1 : 0, focused: i > 3 });
  const truth = mine.takeLog(), untrue = [], reasons = new Set(); mine.destroy();
  const flipped = (at, bit, o = {}) => { const l = truth.slice(); l[at] ^= 1 << bit; return engine.replay({ ...game, log: l, ...o }); }, FROM = HEAD + 8 * params.length;
  for (let at = 0; at < FROM; at++) for (let bit = 0; bit < 8; bit++) { const r = flipped(at, bit); reasons.add(r.reasonName); if (r.ok || r.steps !== 0) untrue.push(`byte ${at}, bit ${bit}: ${r.reasonName}`); }
  s.eq([engine.replay({ ...game, log: truth }).ok, untrue, reasons.size >= 9], [true, [], true], 'every bit of the head and the params of a good log turned over: refused before a step is played (' + [...reasons].join(', ') + ')');
  s.control(Array.from({ length: 256 }, (_, i) => flipped(32 + (i >> 3), i & 7, { anyEngine: true })).filter((r) => r.ok), 'with anyEngine a log may name another build');
  let others = 0; const lies = [];
  for (let at = FROM; at < truth.length; at++) for (let bit = 0; bit < 8; bit++) {
    if (!flipped(at, bit).ok) continue;
    const l = truth.slice(); l[at] ^= 1 << bit; const again = engine.start(game); for (const r of stepsOfLog(l)) again.step(r); others++;
    if (Buffer.compare(again.takeLog(), l) !== 0 || again.status() !== api.STATUS.FINISHED) lies.push(`byte ${at}, bit ${bit}`); again.destroy();
  }
  s.ok(lies.length === 0 && others > 10, `and of its body: ${others} are other finished runs, each written just so, the rest are refused`, lies.join('; '));
  // how large a log gets: three minutes in which the mouse moves at every step, as fast as a hand can, with keys, clicks and the wheel
  const hand = new Random(7), run = engine.start({ source: '@entry fn e() { view(1920, 1080, VIEW_FIT); }\n@on_step fn t() { }', seed: 1 }); let x = 0, y = 0;
  for (let i = 0; i < 10800; i++) {
    x = Math.max(-7680, Math.min(7680, x + hand.rnd(1201) - 600)); y = Math.max(-4320, Math.min(4320, y + hand.rnd(1201) - 600));
    run.step({ mouseX: x, mouseY: y, keys: [26, 4, 22, 7].filter((_, k) => ((i >> 3) + 5 * k) % 9 < 4), buttons: i % 11 < 5 ? 1 : 0, wheel: i % 40 === 0 ? 1 : 0, mouseIn: true, focused: true });
  }
  const size = run.takeLog().length; s.ok(run.steps() === 10800 && size > 10800 && size < 262144, `three minutes with the mouse always moving make a log of ${size} bytes, under 256 KiB`); run.destroy();
  // control: a reader that lets two repeats through is found out
  const from = `import { KEYS, REASON as R } from '${pathToFileURL(path.join(WINDOW, 'web/ember_window_const.mjs')).href}';`;
  const faulty = text('tests/contract/reference.mjs').replace(/^import .*$/m, from).replace('if (last) return no(R.CODING);', '');
  if (!faulty.includes(from) || faulty.length >= text('tests/contract/reference.mjs').length + from.length) throw new Error('the control does not fit reference.mjs any more');
  const { readLog: loose } = await import('data:text/javascript;base64,' + Buffer.from(faulty).toString('base64'));
  s.control(compare(engine, loose, 5000, 1).wrong, 'T6 a reader without the rule against two repeats');
}
