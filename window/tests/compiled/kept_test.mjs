// The sources that the engine keeps between the runs (core/window_kept.cpp), through the built module: a run that takes one over is the run of a fresh instance, whatever was played
// before, interpreted or compiled; and the memory they take is lent, so whoever needs it gets it. Natively and for the bounds: tests/native/test_kept.cpp.
import { api, module } from '../wasm/data.mjs';
import { toHex } from '../wasm/proof.mjs';
import { games } from './games.mjs';
import { faulty, mod } from './compiled_test.mjs';

const seen = (r) => JSON.stringify([r.status(), r.steps(), r.units(), r.unitsRun(), r.stateHash(), r.results(), r.diagnostics(), r.takeTrace()]);
/** One game played to the end of its input with pictures between, as one text. */
function whole(engine, g, more = {}) {
  const r = engine.start({ source: g.source, seed: g.seed, params: g.params, limits: g.limits, compiled: g.compiled, sound: true, ...more }); let out = seen(r);
  for (const [i, x] of g.records.entries()) { if (r.status() !== 0) break; r.step(x); out += seen(r); if (i % 9 === 0) { const p = r.draw(i & 255, 640, 360); out += p === null ? 'none' : toHex(new Uint8Array(p.words.buffer, p.words.byteOffset, p.words.byteLength)); } }
  out += toHex(r.takeLog()); r.destroy(); return out;
}
/** Every game in an engine of its own, then in `engine` after runs that did all they could, of this game and of others; gives the ones that are not the same. */
async function asFresh(engine, list, fresh) {
  const wrong = [];
  for (let round = 0; round < 2; round++) for (const [i, g] of list.entries()) {
    const wild = { ...g, seed: g.seed + 1 + round, records: [...g.records].reverse() };
    whole(engine, wild); whole(engine, { ...wild, compiled: round ? null : g.compiled }, { limits: { ...g.limits, workStep: 3000 + 500 * i } });      // (to its end, and into a trap in the middle of a step)
    const beside = engine.start({ source: g.source, seed: 5, params: g.params, compiled: round ? g.compiled : null }); for (const x of wild.records.slice(0, 9)) beside.step(x);
    for (const compiled of [g.compiled, null]) if (whole(engine, { ...g, compiled }) !== fresh[i]) wrong.push(`${g.name}, ${compiled ? 'compiled' : 'interpreted'}, round ${round}`);
    beside.destroy();
  }
  return wrong;
}

// how many runs an engine holds before it has no memory left, one after another: `each` starts one and gives its status (0: it has what it wants)
const LISTS = 'global xs: i64[..];\n@on_step fn t() { resize(xs, 100000); xs[99999] = 1; result(0, len(xs)); }', SMALL = 'global a: i64[30000];\n@on_step fn t() { a[1] += 1; }';
function until(engine, source, step) {
  const held = []; let why = '';
  for (; held.length < 2000 && why === '';) try { const r = engine.start({ source, seed: 1 }); held.push(r); if (step && r.step() !== 0) { why = r.diagnostics().map((d) => `${d.kind} ${d.text}`).join(); held.pop().destroy(); } } catch (e) { why = e.code; }
  const n = held.length; for (const r of held) r.destroy(); return [n, why];
}
/** A source that takes much more memory than its text once it is read. 2400 functions are about as long as a source may be that is kept beside another. */
const large = (k, functions) => `global g: i64;\n${Array.from({ length: functions }, (_, i) => `fn of${i}(n: i64) -> i64 { let a = n * ${i + k}; if (a > ${i}) { g += a; return a - ${i}; } return g ^ n; }`).join('\n')}\n@on_step fn t() { result(0, of${k}(step())); }`;
function read(engine, k = 0, functions = 2400) { const r = engine.start({ source: large(k, functions), seed: 1 }); r.step(); r.destroy(); }

// Nearly no memory: everything is taken but one piece of `leave` bytes and some crumbs; gives a function that gives it back. x: the exports of the instance
function fill(x, leave, crumbs = 0) {
  const gap = x.ew_alloc(leave), held = [], small = [];
  for (let n = 1 << 24; n >= 16; n = n > 64 ? n >> 1 : n - 16) for (let p; (p = x.ew_alloc(n)) !== 0;) { if (n <= 1024 && small.length < crumbs) small.push(p); else held.push(p); if (held.length > 1e6) throw new Error('memory without an end'); }
  if (gap !== 0) x.ew_free(gap); for (const p of small) x.ew_free(p); return () => { for (const p of held) x.ew_free(p); };
}
const BUSY = `struct Dot { x: i64; f: f32; }
global n: i64 = 5;
global table: i64[40];
global trail: Dot[..];
global words: map[string]i64;
@entry fn e() { view(200, 100, VIEW_FIT); }
@on_step fn t() { n = (n * 31 + rnd(1000)) % 1000003; table[step() % 40] = n; push(trail, Dot { x: n, f: 0.5f }); words["a"] = n; words[step() % 2 == 0 ? "even" : "odd"] = step(); let mut t = "a text of this step"; t[0] = 65; result(0, n + (t[0] as i64)); }
@on_draw fn p() { n = 0; table[3] = -1; trail[0].x = 7; words["a"] = 1; cls(0xff); for (d in trail) { rect(d.x % 90, 0, 3, 3); text("a dot"); } if (alpha() > 127) { num(table[40 + trail[0].x]); } }`;
/** Pictures (some of them trap) and steps with nearly no memory: what is wrong with them. The state must be that of a run that had all it wanted, or the step says that there was none. */
function starved(engine, x, runs) {
  const wrong = new Set(), want = [], count = { pictures: 0, failed: 0, steps: 0, ended: 0 }; { const r = engine.start({ source: BUSY, seed: 3 }); for (let i = 0; i < 40; i++) { r.step(); want.push(r.stateHash()); } r.destroy(); }
  for (let i = 0; i < runs; i++) {
    const r = engine.start({ source: BUSY, seed: 3 }); let at = 0; for (; at < 20 + i % 9; at++) r.step();
    for (let k = 0; k < 11; k++) {
      const back = fill(x, [16, 64, 200, 500, 1000, 1500, 3000, 6000, 20000, 70000, 300000][(i + k) % 11] + i % 40 * 8, k % 3 * 20); let now, st;
      try { if (r.draw(k % 2 ? 255 : 0, 300, 200) === null) count.failed++; count.pictures++; now = r.stateHash(); st = r.step(); } finally { back(); }
      if (now !== want[at - 1] && now !== '') wrong.add('a picture has changed the run');
      if (st === 2) { count.ended++; if (!r.diagnostics().some((d) => d.kind === 'internal')) wrong.add('a step without memory does not say so'); break; }
      if (r.stateHash() !== want[at++]) { wrong.add('a step gives another state'); break; } count.steps++;
    }
    r.destroy();
  }
  return [[...wrong], count];
}
/** Starts of a source for which there is not enough, in `tries` ways: how many gave the error, and the first that ended the instance, with the run beside it. */
function unread(engine, x, source, tries) {
  const beside = engine.start({ source: SMALL, seed: 1 }); let none = 0;
  for (let i = 0; i < tries; i++) { const back = fill(x, 2000 + i * 7919 % 700000); try { engine.start({ source, seed: 1, params: new Array(21).fill(1) }).destroy(); } catch (e) { if (e.code !== 'memory') return [none, e.message]; none++; } back(); }
  beside.step(); beside.destroy(); return [none, ''];
}
/** createEngine, and the exports of its instance */
async function withExports() { const Real = WebAssembly.Instance; let x; WebAssembly.Instance = function Instance(m, given) { const i = new Real(m, given); x = i.exports; return i; }; try { const engine = await api.createEngine({ module }); return { engine, x }; } finally { WebAssembly.Instance = Real; } }

export async function keptTests(s) {
  const list = (await games()).filter((g) => ['numbers', 'texts', 'room1', 'room3', 'game200'].includes(g.name)).map((g) => ({ ...g, records: g.records.slice(0, 150) })), fresh = [], f = await faulty(), made = new Map(), own = [];
  for (const g of list) { fresh.push(whole(await api.createEngine({ module }), g)); if (!made.has(g.source)) made.set(g.source, mod(await f.made(g.source))); own.push({ ...g, compiled: made.get(g.source) }); }
  s.eq(await asFresh(await api.createEngine({ module }), list, fresh), [], `${list.length} games after runs that changed all they could, to their end and into a trap, with one beside them: every step as in a fresh instance, both ways`);
  // (the engine with the switches has another hash, and it stands in the log: its own runs in an instance with nothing kept are what it is compared with)
  const theirs = own.map((g) => { f.fault(null); return whole(f.engine, g); });
  s.eq(await asFresh(f.engine, own, theirs), [], 'the same with the switches for faults, all off');
  for (const [name, what] of [['kept_dirty', 'a run leaves its globals behind for the next one'], ['kept_any', 'any source is taken for the one that was read last']]) { f.fault(name); let bad; try { bad = await asFresh(f.engine, own, theirs); } catch (e) { bad = [String(e.message)]; } s.control(bad, what); f.fault(null); }

  // no memory left: what is kept is given back, and what is there then is what a fresh engine has, but for a few holes that the reading has left (without anything kept they were the same)
  for (const [what, source, step, why] of [['lists', LISTS, true, 'internal @on_step: out of memory'], ['runs', SMALL, false, 'memory']]) {
    const alone = until(await api.createEngine({ module }), source, step), full = await api.createEngine({ module }), before = full.memoryBytes(); read(full); const taken = full.memoryBytes() - before, after = until(full, source, step), again = until(full, source, step);
    s.ok(alone[1] === why && after[1] === why && again[1] === why && after[0] >= alone[0] * 0.9 && again[0] >= alone[0] * 0.9, `${what} until the memory is used up: ${alone[0]} in a fresh engine, ${after[0]} and ${again[0]} in one that keeps a large source (${(taken / 1048576).toFixed(0)} MiB)`, JSON.stringify([alone, after, again]));
    const kept = await faulty(); kept.fault('kept_for_good'); read(kept.engine); const less = until(kept.engine, source, step); s.control(less[0] < after[0] * 0.93 ? [less] : [], `${what}: an engine that does not let the sources go (${less[0]})`);
  }
  // not a byte left: taking a source apart asks for memory itself, the more the longer its longest expression, and it gets it
  const numbers = `const T: i64[60000] = [${Array.from({ length: 60000 }, (_, i) => i % 10).join()}];\nglobal g: i64;\n@on_step fn t() { g += T[step()]; result(0, g); }`, little = 'global a: i64[200];\n@on_step fn t() { a[1] += 1; result(0, a[1]); }';
  const filled = (engine) => { const r = engine.start({ source: numbers, seed: 1 }); r.step(); r.destroy(); const held = []; let why = ''; while (why === '') try { held.push(engine.start({ source: little, seed: 1, record: false })); } catch (x) { why = x.code; } try { held[0].step(); why += ', ' + held[0].results()[0]; } catch (x) { why += ', ' + x.code; } return [why, held.length]; };
  const [how, count] = filled(await api.createEngine({ module })); s.ok(how === 'memory, 1' && count > 2000, `${count} small runs until the memory is used up, with a source of 60,000 numbers kept: an error, and the runs play on`, how);
  const bare = await faulty(); bare.fault('kept_no_spare'); const [broken] = filled(bare.engine); s.control(broken === 'memory, 1' ? [] : [broken], 'a source is kept without the room that its end needs');
  // nearly nothing left: no picture changes a run, no step gives another state, no start takes the other runs along
  { const { engine, x } = await withExports(), [wrong, count] = starved(engine, x, 150); s.ok(wrong.length === 0 && count.failed > 100 && count.ended > 20 && count.steps > 100, `nearly no memory: ${count.pictures} pictures, ${count.failed} of them trap or have none, ${count.steps} steps, ${count.ended} end for want of it: no state is another one`, JSON.stringify([wrong, count])); }
  { const f2 = await faulty(); f2.fault('draw_half_back'); s.control(starved(f2.engine, f2.x, 150)[0], 'what a picture has changed stays when there is no memory for the words of its trap'); }
  { const { engine, x } = await withExports(), rooms = list.find((g) => g.name === 'room1').source, [none, crash] = unread(engine, x, rooms, 3000); s.ok(crash === '' && none > 1000, `3000 starts with too little memory: ${none} say so, and nothing else happens`, crash);
    const f2 = await faulty(); f2.fault('no_air'); const [, bad] = unread(f2.engine, f2.x, rooms, 6000); s.control(bad === '' ? [] : [bad], 'nothing is held back for the way out of a start that finds no memory'); }
  const e = await api.createEngine({ module }), some = (n) => { for (let i = 0; i < n; i++) read(e, i % 6, 700); return e.memoryBytes(); }, steady = some(60);
  const then = some(600); s.ok(then - steady <= 1048576, `600 readings of six sources in turns (some 600 MiB) take hardly more memory than the first 60 (${(steady / 1048576).toFixed(1)} and ${(then / 1048576).toFixed(1)} MiB)`);
}
