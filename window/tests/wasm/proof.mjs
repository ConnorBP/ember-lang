// proof.mjs - T1: what every place where the engine runs has to answer alike. The same function runs in Node (run.mjs here), in workerd (tests/workers) and in
// Chromium (tests/browser), on the same .wasm; the native core reads the same files (tests/native). It imports nothing, so that a Worker and a page can load it.
//   data: { vectors: vectors.json as an object, source: contract_game.ember, types: types.txt, sample: sample_run.txt, sampleSource: arena.ember,
//           steps: steps.txt, stepGames: { name: the text of tests/games/NAME.ember, rooms: that of sample/rooms.ember }, paramsSource: contract_params.ember }
// gives { engine, facts: {name: text}, problems: [text] }: facts are compared between the places, problems is empty when all is well.
export const fromHex = (h) => Uint8Array.from({ length: h.length / 2 }, (_, i) => parseInt(h.slice(2 * i, 2 * i + 2), 16));
export const toHex = (b) => Array.from(b, (v) => v.toString(16).padStart(2, '0')).join('');

/** sample_run.txt: a run that was really played in the sample's page (tests/browser/play_sample.mjs); lines 'name TAB value'. */
export function readSample(text) {
  const f = Object.fromEntries(text.split('\n').filter((l) => l !== '' && !l.startsWith('#')).map((l) => { const at = l.indexOf('\t'); return [l.slice(0, at), l.slice(at + 1)]; }));
  return { seed: Number(f.seed), limits: { steps: Number(f.limit_steps), workStep: Number(f.limit_work_step) }, steps: Number(f.steps), finishReason: Number(f.finish_reason), stateHash: f.state_hash, results: f.results.split(' ').map(Number), log: fromHex(f.log) };
}

/** a log's params, as bigints */
export function paramsOfLog(log) { const d = new DataView(log.buffer, log.byteOffset, log.byteLength); return Array.from({ length: d.getUint32(96, true) }, (_, i) => d.getBigInt64(100 + 8 * i, true)); }
/** a log's records as run.step takes them */
export function stepsOfLog(log) {
  const out = []; let at = 100 + 8 * (log[96] | log[97] << 8), cur = { keys: [], mouseX: 0, mouseY: 0, buttons: 0, wheel: 0, flags: 0 };
  const num = () => { let v = 0, m = 1; for (;;) { const b = log[at++]; v += (b & 127) * m; if (b < 128) return v; m *= 128; } };
  const signed = () => { const v = num(); return v % 2 ? -(v + 1) / 2 : v / 2; };
  while (at < log.length) {
    const op = log[at++];
    if (op & 128) { const n = op === 255 ? 128 + num() : (op & 127) + 1; for (let i = 0; i < n; i++) out.push(cur); continue; }
    cur = { ...cur };
    if (op & 1) { cur.mouseX += signed(); cur.mouseY += signed(); }
    if (op & 2) { const n = log[at++], held = new Set(cur.keys); for (let i = 0; i < n; i++) { const k = log[at++]; if (!held.delete(k)) held.add(k); } cur.keys = [...held]; }
    if (op & 4) cur.buttons = log[at++];
    if (op & 8) cur.flags = log[at++];
    if (op & 16) cur.wheel = (log[at++] << 24) >> 24;
    out.push(cur);
  }
  return out.map(({ flags, ...r }) => ({ ...r, mouseIn: (flags & 1) !== 0, focused: (flags & 2) !== 0 }));
}
/** steps.txt: lines name, seed, steps, hash over all steps, state hash at the end, log */
export const readSteps = (text) => text.split('\n').filter((l) => l !== '' && !l.startsWith('#')).map((l) => { const [name, seed, steps, chain, stateHash, log] = l.split('\t'); return { name, seed: Number(seed), steps: Number(steps), chain, stateHash, log: fromHex(log) }; });

/** Plays a game and gives, beside its end, one hash (FNV-1a 64) over the lines 'step hash units status' of the start and every step: two runs with the same one were
 *  the same all the way. how: { draws: pictures between the steps, sound, beside: another run that is played, drawn and heard in turns with this one } */
export function playSteps(engine, { source, seed, params, records }, how = {}) {
  let chain = 0xcbf29ce484222325n; const note = (t) => { for (let i = 0; i < t.length; i++) chain = ((chain ^ BigInt(t.charCodeAt(i))) * 0x100000001b3n) & 0xffffffffffffffffn; };
  const other = how.beside ? engine.start({ source, seed: (seed ^ 5) >>> 0, params, sound: true }) : null, run = engine.start({ source, seed, params, sound: how.sound === true });
  note(`0 ${run.stateHash()} ${run.unitsRun()} ${run.status()}\n`);
  let pictures = 0, sounds = 0, status = 0;
  for (let i = 0; i < records.length && status === 0; i++) {
    if (other) { other.step(records[(i * 3) % records.length]); if (i % 3 === 0) other.draw(i & 255, 900, 700); }
    status = run.step(records[i]);
    if (how.sound) sounds += run.sounds().records.length;
    if (how.draws) for (let k = 0; k < i % 4; k++) { const p = run.draw(k * 60, 640 + i, 360 + k); if (p) pictures += p.words.length; }
    note(`${run.steps()} ${run.stateHash()} ${run.unitsRun()} ${status}\n`);
  }
  const out = { chain: chain.toString(16).padStart(16, '0'), status, steps: run.steps(), stateHash: run.stateHash(), units: run.unitsRun(), log: run.takeLog(), diagnostics: run.diagnostics(), pictures, sounds };
  run.destroy(); if (other) other.destroy();
  return out;
}
const TRAPS = 'global a: i64[4]; global xs: i64[..];\nfn f(n: i64) -> i64 { let b: i64[40]; b[n % 40] = n; if (n == 200) { push(xs, 1); a[n] = 1; } return f(n + 1) + b[3]; }\n@on_step fn t() { let x = f(0); }';
const RANDOM_GAME = '@on_step fn t() { result(0, rnd(6)); result(1, rnd(1000)); result(2, rnd(4294967296)); result(3, rnd(1)); result(4, rnd(9007199254740991)); finish(0); }';

export async function proof({ createEngine, REASON }, module, data) {
  const engine = await createEngine({ module }), facts = {}, problems = [];
  const same = (name, got, want) => { if (JSON.stringify(got) !== JSON.stringify(want)) problems.push(`${name}: got ${JSON.stringify(got)}, wanted ${JSON.stringify(want)}`); };
  const { vectors, source } = data;

  for (const [seed, want] of Object.entries(vectors.random)) {
    if (seed === 'about') continue;
    const run = engine.start({ source: RANDOM_GAME, seed: Number(seed) }); run.step();
    same('random numbers of seed ' + seed, run.results().slice(0, 5), want); facts['random ' + seed] = run.results().join(' '); run.destroy();
  }
  for (const v of vectors.good) {
    const log = fromHex(v.log), r = engine.replay({ source, seed: v.seed, log, anyEngine: true });
    same(v.name + ': replay', [r.ok, r.reason, r.steps, r.finishReason, r.results, r.stateHash], [true, 0, v.expect.steps, v.expect.finishReason, v.expect.results, v.expect.stateHash]);
    // the same input played live, drawn at every step, with the log written again: the log is the one that was read, but for the engine's hash
    const run = engine.start({ source, seed: v.seed });
    let picture = null; for (const s of stepsOfLog(log)) { run.step(s); picture = run.draw(0, 320, 180); }
    same(v.name + ': played live and drawn', run.stateHash(), v.expect.stateHash);
    same(v.name + ': the picture', picture && toHex(new Uint8Array(picture.words.buffer, picture.words.byteOffset, picture.words.byteLength)), v.picture);
    const again = run.takeLog(), plain = again.slice(); plain.fill(0xee, 32, 64);
    same(v.name + ': the log written again', toHex(plain), v.log);
    same(v.name + ': the log names this engine', toHex(again.subarray(32, 64)), engine.hash);
    same(v.name + ': and is taken without anyEngine', engine.replay({ source, seed: v.seed, log: again }).ok, true);
    same(v.name + ': a log of another build is refused without anyEngine', engine.replay({ source, seed: v.seed, log }).reason, REASON.ENGINE);
    facts[v.name] = `${r.stateHash} ${r.results.join(' ')} units ${r.units}`; run.destroy();
  }
  let refused = 0;
  for (const v of vectors.bad) { const r = engine.replay({ source, seed: vectors.badSeed, log: fromHex(v.log), anyEngine: true }); same(`bad log '${v.name}'`, [r.ok, r.reason], [false, v.reason]); refused++; }
  facts['bad logs'] = String(refused);
  // the same with params (contract_params.ember): played again, live, drawn; and every log that was recorded with another list
  const room = vectors.params.good.find((g) => g.name === 'room').params.map(BigInt);
  for (const v of vectors.params.good) {
    const log = fromHex(v.log), params = v.params.map(BigInt), game = { source: data.paramsSource, seed: v.seed, params }, want = [v.expect.steps, v.expect.finishReason, v.expect.results, v.expect.stateHash];
    const r = engine.replay({ ...game, log, anyEngine: true }), run = engine.start(game); let picture = null;
    same(`params '${v.name}': replay`, [r.reasonName, r.steps, r.finishReason, r.results, r.stateHash], ['OK', ...want]);
    for (const s of stepsOfLog(log)) { run.step(s); picture = run.draw(0, 320, 180); }
    same(`params '${v.name}': played live and drawn`, [run.steps(), run.finishReason(), run.results(), run.stateHash()], want);
    same(`params '${v.name}': the picture`, picture === null ? '' : toHex(new Uint8Array(picture.words.buffer, picture.words.byteOffset, picture.words.byteLength)), v.picture);
    const again = run.takeLog(); again.fill(0xee, 32, 64); same(`params '${v.name}': the log written again`, toHex(again), v.log);
    facts[`params ${v.name}`] = `${r.stateHash} units ${r.units}`; run.destroy();
  }
  for (const v of vectors.params.bad) { const r = engine.replay({ source: data.paramsSource, seed: vectors.badSeed, params: room, log: fromHex(v.log), anyEngine: true }); same(`bad log with params '${v.name}'`, [r.ok, r.reason, r.steps], [false, v.reason, 0]); refused++; }
  facts['bad logs'] = String(refused);
  let types = 0;
  for (const line of data.types.split('\n').filter((l) => l !== '')) {
    const [name, seed, steps, hash, text] = line.split('\t'), run = engine.start({ source: text.replace(/\\n/g, '\n'), seed: Number(seed) });
    for (let i = 0; i < Number(steps); i++) run.step();
    same('hash of the type ' + name, run.stateHash(), hash); run.destroy(); types++;
  }
  facts.types = String(types);

  // two games with whatever could come out differently (tests/games) and a room of a dungeon whose numbers are params, compared after every step: alone; drawn, with sound and beside another run; after a trap deep
  // inside a run; in a memory that has grown; and from the log. One engine for all of it.
  const played = await createEngine({ module });
  for (const g of readSteps(data.steps)) {
    const game = { source: data.stepGames[g.name], seed: g.seed, params: paramsOfLog(g.log), records: stepsOfLog(g.log) }, plain = playSteps(played, game);
    same(`${g.name}: every step`, [plain.chain, plain.steps, plain.stateHash], [g.chain, g.steps, g.stateHash]);
    const loud = playSteps(played, game, { draws: true, sound: true, beside: true });
    same(`${g.name}: every step, drawn, heard, beside another run`, [loud.chain, loud.pictures > 0, loud.sounds > 0], [g.chain, true, true]);
    const trap = played.start({ source: TRAPS, seed: 1 }); same('the trap before', trap.step(), 2); trap.destroy();
    same(`${g.name}: every step after a trap`, playSteps(played, game).chain, g.chain);
    const held = [], most = played.memoryBytes() + 8388608; while (played.memoryBytes() < most) held.push(played.start({ source: game.source, seed: 3, params: game.params }));
    for (let i = 0; i < held.length; i += 2) held[i].destroy();
    same(`${g.name}: every step in a memory that has grown`, playSteps(played, game).chain, g.chain);
    for (let i = 1; i < held.length; i += 2) held[i].destroy();
    const back = played.replay({ source: game.source, seed: g.seed, params: game.params, log: plain.log });
    same(`${g.name}: played again`, [back.ok, back.steps, back.units, back.stateHash], [true, g.steps, plain.units, g.stateHash]);
    facts['steps of ' + g.name] = `${plain.chain} ${plain.stateHash} units ${plain.units}`;
    const late = game.records.slice(); late[300] = { ...late[300], wheel: late[300].wheel === 7 ? 8 : 7 };
    if (playSteps(played, { ...game, records: late }).chain === g.chain) problems.push(`control: ${g.name} with one notch of the wheel changed in step 301 gives the same hash over all steps`);
  }

  // the sample's run, played by hand-like events in the sample's page
  const s = readSample(data.sample), r = engine.replay({ source: data.sampleSource, seed: s.seed, limits: s.limits, log: s.log, anyEngine: true });
  same('the run played in the sample', [r.ok, r.reasonName, r.steps, r.finishReason, r.results, r.stateHash], [true, 'OK', s.steps, s.finishReason, s.results, s.stateHash]);
  facts.sample = `${r.stateHash} ${r.results.join(' ')} steps ${r.steps} units ${r.units}`;
  // control: one bit of the seed, the log's too, gives another run
  const other = s.log.slice(); other[16] ^= 1;
  const c = engine.replay({ source: data.sampleSource, seed: (s.seed ^ 1) >>> 0, limits: s.limits, log: other, anyEngine: true });
  if (c.stateHash === r.stateHash || c.stateHash === '') problems.push('control: another seed gives the same state hash');
  return { engine: engine.hash, facts, problems };
}
