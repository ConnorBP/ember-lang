// ember_window.mjs itself: arguments, error codes, what step() takes, what is a copy, when a run or an engine may be used.
import fs from 'node:fs';
import path from 'node:path';
import { DIST, api, module, text } from './data.mjs';

const { createEngine, EmberWindowError, STATUS, REASON, KEYS, BUTTON_MASK, DEFAULT_LIMITS, LEAST_LIMITS, MOST_LIMITS } = api;
export const thrown = (f) => { try { f(); } catch (e) { return e instanceof EmberWindowError ? e.code : 'another error: ' + e; } return 'nothing'; };
export const thrownLater = async (f) => { try { await f(); } catch (e) { return e instanceof EmberWindowError ? e.code : 'another error: ' + e; } return 'nothing'; };

// writes what it sees into the slots
const ECHO = `@entry fn e() { view(320, 180, VIEW_FIT); }
@on_step fn t() {
  result(0, mouse_x()); result(1, mouse_y()); result(2, wheel());
  result(3, (mouse(0) ? 1 : 0) + (mouse(1) ? 2 : 0) + (mouse(2) ? 4 : 0) + (mouse(3) ? 8 : 0) + (mouse(4) ? 16 : 0));
  result(4, (mouse_in() ? 1 : 0) + (focused() ? 2 : 0));
  let mut n: i64 = 0; for (let mut k: i64 = 0; k < 128; k += 1) { if (key(k)) { n = n * 1000 + k; } } result(5, n);
  trace("step"); tracen(step()); trace("");
}`;

// Reading an input runs code of the caller's: getters and iterators. What they do to the run and to the engine must not end in the engine's memory being written
// where it no longer belongs to that run. Gives what went wrong.
async function meddle({ createEngine: create, EmberWindowError: E }) {
  const engine = await create({ module }), wrong = [], start = () => engine.start({ source: ECHO, seed: 7 }), code = (f) => { try { return f(); } catch (e) { return e instanceof E ? e.code : String(e); } };
  const want = (() => { const r = start(); r.step(); const h = r.stateHash(); r.destroy(); return h; })();
  const gone = start(); let next = [];
  const got = code(() => gone.step({ mouseX: 77, keys: { * [Symbol.iterator]() { yield 4; gone.destroy(); next = Array.from({ length: 12 }, start); } } }));
  if (got !== 'use') wrong.push(`an iterator that destroys the run: ${got}`);
  for (const r of next) { r.step(); if (r.stateHash() !== want) wrong.push('a run started meanwhile is not as if it were alone'); r.destroy(); }
  const grown = start(), before = engine.memoryBytes(); let held = [];
  const st = code(() => grown.step({ get mouseX() { while (engine.memoryBytes() <= before + 4194304) held.push(start()); return 5; }, mouseY: 6 }));
  if (st !== 0 || grown.results()[0] !== 5 || grown.results()[1] !== 6) wrong.push(`a getter under which the memory grows: ${st} ${grown.results().slice(0, 2)}`);
  for (const r of held) r.destroy();
  const twice = start(), inner = code(() => twice.step({ get mouseX() { twice.step({ mouseX: 100 }); return 5; } }));
  if (inner !== 0 || twice.steps() !== 2 || twice.results()[0] !== 5) wrong.push(`a getter that plays a step itself: ${inner} ${twice.steps()}`);
  return wrong;
}

export async function loaderTests(s) {
  // createEngine
  for (const [what, o] of [['nothing', undefined], ['null', null], ['an empty object', {}], ['bytes', { module: new Uint8Array(8) }], ['a promise', { module: Promise.resolve(module) }]]) s.eq(await thrownLater(() => createEngine(o)), 'module', 'createEngine: ' + what + ' instead of a module');
  s.eq(await thrownLater(() => createEngine({ module: new WebAssembly.Module(Uint8Array.of(0, 97, 115, 109, 1, 0, 0, 0)) })), 'module', 'createEngine: an empty module');
  // (module (import "env" "clock" (func)))
  const clock = new WebAssembly.Module(Uint8Array.of(0, 97, 115, 109, 1, 0, 0, 0, 1, 4, 1, 96, 0, 0, 2, 13, 1, 3, 101, 110, 118, 5, 99, 108, 111, 99, 107, 0, 0));
  let said = ''; try { await createEngine({ module: clock }); } catch (e) { said = e.code + ' ' + e.message; }
  s.ok(said.startsWith('module ') && said.includes('env.clock'), 'createEngine: a module that asks for a seventh function is refused by its name', said);
  const saysWhat = async (o) => { try { await createEngine(o); return ''; } catch (e) { return e.message; } };
  s.eq([(await saysWhat({ module: new Uint8Array(8) })).includes('WebAssembly.compile(bytes)'), (await saysWhat({ module: Promise.resolve(module) })).includes('await it'), (await saysWhat({ module: { module, instance: {} } })).includes('.module'), (await saysWhat({ module: './x.wasm' })).includes('compileStreaming')], [true, true, true, true], 'createEngine says what was given instead of a module and what to do with it');
  const engine = await createEngine({ module });
  s.ok(/^[0-9a-f]{64}$/.test(engine.hash) && engine.abiVersion === 1 && Object.isFrozen(engine), 'an engine has its hash and version');

  // start: arguments
  const source = ECHO, seed = 7, bad = {
    'no options': undefined, 'null': null, 'no source': { seed }, 'a number as source': { source: 5, seed }, 'words as source': { source: new Uint16Array(4), seed }, 'no seed': { source },
    'a seed below 0': { source, seed: -1 }, 'a seed of 2^32': { source, seed: 4294967296 }, 'a fraction as seed': { source, seed: 1.5 }, 'a seed as text': { source, seed: '7' }, 'NaN as seed': { source, seed: NaN }, 'a BigInt as seed': { source, seed: 7n },
    'an unknown limit': { source, seed, limits: { step: 5 } }, 'limits as a number': { source, seed, limits: 5 }, 'a limit as text': { source, seed, limits: { steps: '5' } }, 'a fraction as limit': { source, seed, limits: { depth: 8.5 } },
    'limit instead of limits': { source, seed, limit: { steps: 5 } }, 'Sound instead of sound': { source, seed, Sound: true }, 'limits as a list': { source, seed, limits: [] }, 'limits as a Map': { source, seed, limits: new Map([['steps', 5]]) }, 'an unknown limit of undefined': { source, seed, limits: { step: undefined } },
  };
  const given = new Uint8Array(100); structuredClone(given.buffer, { transfer: [given.buffer] });
  bad['a source whose buffer was given away'] = { source: given, seed };
  for (const name of Object.keys(MOST_LIMITS)) { bad[name + ' below the least'] = { source, seed, limits: { [name]: LEAST_LIMITS[name] - 1 } }; bad[name + ' above the most'] = { source, seed, limits: { [name]: MOST_LIMITS[name] + 1 } }; }
  for (const [what, o] of Object.entries(bad)) { s.eq([thrown(() => engine.start(o)), thrown(() => engine.replay(o && { ...o, log: new Uint8Array(0) }))], ['use', 'use'], 'start and replay refuse ' + what); }
  for (const [what, log] of [['no log', undefined], ['a log as text', 'abc'], ['a log of words', new Uint16Array(48)], ['an array as log', [1, 2, 3]], ['a log whose buffer was given away', given], ['such a buffer', given.buffer]]) s.eq(thrown(() => engine.replay({ source, seed, log })), 'use', 'replay refuses ' + what);
  for (const [what, limits] of [['the least limits', { ...LEAST_LIMITS, workEntry: 10000, workStep: 100000, workRun: 1000000 }], ['the most limits', MOST_LIMITS], ['a limit left undefined', { steps: undefined }], ['null', null]]) { const r = engine.start({ source, seed, limits }); s.ok(r.status() === STATUS.RUNNING, 'start takes ' + what); r.destroy(); }
  s.eq(engine.replay({ source, seed, log: new ArrayBuffer(3) }).reasonName, 'SHORT', 'replay takes an ArrayBuffer');
  const inside = new Uint8Array(200).fill(9); s.eq(engine.replay({ source, seed, log: inside.subarray(50, 60) }).reasonName, 'SHORT', 'replay takes a part of a larger buffer');

  // start: refused by the core
  const caught = (o) => { try { engine.start(o).destroy(); } catch (e) { return e; } return { code: 'nothing', diagnostics: [] }; };
  let e = caught({ source: '@on_step fn t() {\n  let x: i64 = yy;\n}', seed });
  s.eq([e.code, e.diagnostics[0].kind, e.diagnostics[0].line, e.name], ['compile', 'sema', 2, 'EmberWindowError'], 'a source that does not compile: code compile, with the place'); s.ok(e.message.startsWith('2:') && e.message.includes('yy'), 'and the message says where and what', e.message);
  e = caught({ source: 'global a: i64[4];\n@entry fn e() { let mut i: i64 = 9; a[i] = 1; }\n@on_step fn t() { }', seed });
  s.eq([e.code, e.diagnostics.some((d) => d.kind === 'trap' && d.line === 2)], ['trap', true], 'a trap in @entry: code trap, with the place');
  e = caught({ source: ' '.repeat(1048577), seed }); s.eq([e.code, e.diagnostics[0].kind], ['compile', 'load'], 'a source of more than 1 MiB: refused by the core');
  s.eq(thrown(() => engine.start({ source: new Uint8Array(120 * 1048576), seed })), 'memory', 'a source larger than the memory: code memory');
  s.eq(engine.replay({ source: new Uint8Array(120 * 1048576), seed, log: new Uint8Array(96) }).reasonName, 'MEMORY', 'and replay answers MEMORY');
  const before = engine.memoryBytes(), huge = engine.replay({ source, seed, log: new Uint8Array(80 * 1048576) });
  s.ok(huge.reason === REASON.TOO_BIG && engine.memoryBytes() === before, 'a log of 80 MiB is TOO_BIG and is never copied into the engine', `${huge.reasonName}, ${before} -> ${engine.memoryBytes()} bytes`);
  const bytes = engine.start({ source: new TextEncoder().encode(source), seed }), string = engine.start({ source, seed });
  s.eq(bytes.stateHash(), string.stateHash(), 'the game as bytes and as text is the same game'); bytes.destroy(); string.destroy();

  // options are read before anything is taken from the engine's memory: one that throws leaves nothing behind
  const long = source + ' '.repeat(900000), m1 = engine.memoryBytes(); let threw = 0;
  for (let i = 0; i < 60; i++) try { engine.replay({ source: long, seed, log: new Uint8Array(96), get anyEngine() { throw new RangeError('mine'); } }); } catch (x) { if (x instanceof RangeError) threw++; }
  s.ok(threw === 60 && engine.memoryBytes() === m1, 'an option whose getter throws: the caller gets his own error, and the engine keeps no memory', `${threw}, ${m1} -> ${engine.memoryBytes()}`);
  // a source that lies in the engine's own memory: a second engine's picture is no reason for harm
  const drawer = engine.start({ source: '@on_step fn t() { }\n@on_draw fn d() { cls(0); }', seed }), mine = drawer.draw(0, 1, 1).words;
  s.eq(thrown(() => engine.start({ source: new Uint8Array(mine.buffer, mine.byteOffset, mine.byteLength), seed })), 'compile', 'a view of the engine\'s memory as a source'); drawer.destroy();

  // step: what belongs into a record
  const run = engine.start({ source, seed });
  const see = (input) => { const st = run.step(input); return st === 0 ? run.results().slice(0, 6) : st; };
  s.eq(see(), [0, 0, 0, 0, 0, 0], 'step() without an argument: nothing held');
  s.eq(see({ keys: [KEYS.KeyA, KEYS.AltRight], mouseX: -1280, mouseY: 720, buttons: BUTTON_MASK.BACK | BUTTON_MASK.LEFT, wheel: -127, mouseIn: true, focused: true }), [-1280, 720, -127, 9, 3, 4118], 'every field reaches the game');
  s.eq(see({ keyBits: Uint32Array.of(1 << 4, 0, 0, 1 << 22) })[5], 4118, 'the keys as 128 bits');
  s.eq([see({ keys: new Set([4]) })[5], see({ keys: Uint32Array.of(4, 5) })[5], see({ keys: (function* () { yield 5; yield 5; })() })[5]], [4, 4005, 5], 'keys: a set, an array of 32-bit words, a generator, a key named twice');
  s.eq(see({ keys: [4], keyBits: new Uint32Array(4) })[5], 0, 'keyBits is read instead of keys');
  s.eq(see({}), [0, 0, 0, 0, 0, 0], 'nothing of the step before stays in the record');
  const steps = run.steps(), h = run.stateHash(), log = run.takeLog().length, refused = {
    'null': null, 'a number': 5, 'an unknown key': { keys: [43] }, 'key 0': { keys: [0] }, 'key 128': { keys: [128] }, 'key -1': { keys: [-1] }, 'a fraction as key': { keys: [4.5] }, 'a name as key': { keys: ['KeyA'] }, 'keys as text': { keys: 'KeyA' }, 'keys as a number': { keys: 4 }, 'keys null': { keys: null },
    'keys that throw': { keys: { [Symbol.iterator]() { throw new Error('no'); } } }, '3 words of keyBits': { keyBits: new Uint32Array(3) }, 'an unknown bit': { keyBits: Uint32Array.of(1, 0, 0, 0) }, 'keyBits null': { keyBits: null },
    'a mouse outside the view': { mouseX: 1281 }, 'a mouse below it': { mouseY: 721 }, 'a mouse of 40000': { mouseX: 40000 }, 'half an eighth': { mouseX: 0.5 }, 'NaN': { mouseY: NaN }, 'a mouse as text': { mouseX: '5' },
    'button 32': { buttons: 32 }, 'button 256': { buttons: 256 }, 'button -1': { buttons: -1 }, 'wheel 128': { wheel: 128 }, 'wheel -128': { wheel: -128 }, 'wheel 256': { wheel: 256 }, 'a number as focus': { focused: 1 }, 'text as mouseIn': { mouseIn: 'yes' },
  };
  for (const [what, input] of Object.entries(refused)) s.eq(run.step(input), STATUS.BAD_INPUT, 'step refuses ' + what);
  s.eq([run.steps(), run.stateHash(), run.takeLog().length], [steps, h, log], 'and nothing was played or written');
  s.eq(await meddle(api), [], 'an input whose getters and iterators destroy the run, start others, grow the memory or play a step themselves');
  const built = fs.readFileSync(path.join(DIST, 'ember_window.mjs'), 'utf8'), loose = built.replace(/^ *this\.#live\(\); *\/\/ it may have destroyed this very run$/m, '');
  if (loose === built) throw new Error('the control does not fit ember_window.mjs any more');
  s.control(await meddle(await import('data:text/javascript;base64,' + Buffer.from(loose).toString('base64'))), 'step does not look again whether the run is still there');

  // what a run tells
  s.eq([run.takeTrace().slice(0, 4), run.takeTrace()], [['step', '1', '', 'step'], []], 'takeTrace: the lines since the last call, empty ones too');
  s.ok(run.units() > 100 && run.unitsRun() > run.units(), 'units and unitsRun count');
  s.eq([run.finished(), run.finishReason(), run.status()], [false, null, 0], 'a run that goes on');
  const a = run.takeLog(), b = run.takeLog(); a[0] = 0; s.ok(b[0] === 69 && run.takeLog()[0] === 69, 'takeLog gives a copy each time');
  s.eq(run.view(), { width: 320, height: 180, mode: 0 }, 'view');
  run.destroy(); run.destroy();
  s.eq(['step', 'status', 'finished', 'finishReason', 'steps', 'results', 'stateHash', 'takeLog', 'diagnostics', 'takeTrace', 'units', 'unitsRun', 'view', 'sprites', 'draw', 'sounds'].filter((f) => thrown(() => run[f]()) !== 'use'), [], 'after destroy() every call throws use; a second destroy() does nothing');

  const end = engine.start({ source: '@on_step fn t() { result(0, -5); result(15, 9007199254740991); if (step() == 2) { finish(77); } }', seed });
  end.step(); s.eq(end.step(), STATUS.FINISHED, 'finish ends the run at the end of the step');
  s.eq([end.step(), end.step({ keys: [999] }), end.steps(), end.finishReason(), end.results()[0], end.results()[15]], [-1, -1, 2, 77, -5, 9007199254740991], 'after it the run is over, also for an input that is none');
  end.destroy();
  const quiet = engine.start({ source, seed, record: false }); quiet.step(); s.eq([thrown(() => quiet.takeLog()), quiet.steps()], ['use', 1], 'takeLog of a run started with record: false'); quiet.destroy();

  // sprites, picture, sound
  const art = engine.start({ source: '@entry fn e() { sprite("7.\\n.7", 3); image("floor.png", 9); }\n@on_step fn t() { beep(440, 50); }\n@on_draw fn d() { cls(0x112233ff); if (alpha() == 9) { let mut i: i64 = 9; let a: i64[2]; rect(a[i], 0, 1, 1); } }', seed, sound: true });
  const sp = art.sprites();
  s.eq(sp.map((q) => [q.id, q.width, q.height, q.pixels && q.pixels.length, q.name]), [[3, 2, 2, 16, null], [9, 0, 0, null, 'floor.png']], 'sprites: pixels of the game, a picture by its name');
  s.eq([sp[0].pixels[3], sp[0].pixels[7], sp[0].pixels[15]], [255, 0, 255], 'the pixels: drawn, clear, drawn');
  art.step(); const snd = art.sounds();
  s.eq([snd.records.length, snd.records[1], snd.records[3], snd.musicFrom, snd.filters.length, snd.mix.length], [5, 440, 50, 1, 24, 16], 'sounds: the record of a beep');
  const keep = snd.records, first = keep[1]; for (let i = 0; i < 5; i++) art.step(); s.eq(keep[1], first, 'the sounds are copies');
  const hash = art.stateHash(), pic = art.draw(0, 640, 360);
  s.eq([Array.from(pic.words), pic.cut], [[1 | 2 << 8, 0xff332211], 0], 'draw: the words of the picture');
  s.eq([art.draw(9, 640, 360), art.diagnostics().filter((d) => d.kind === 'draw').length, art.stateHash(), art.status()], [null, 1, hash, 0], 'a trap in @on_draw: null, a line, and the run goes on as if nothing had been');
  s.ok(art.draw(-5, NaN, 1e12) !== null && art.draw(0.7, 640.5, 360.2) !== null, 'draw clamps what a page hands in');
  const silent = engine.start({ source: '@on_step fn t() { beep(440, 50); }', seed }); silent.step(); s.eq(silent.sounds().records.length, 0, 'without sound: true there are no records'); silent.destroy(); art.destroy();

  // work, limits
  const w = engine.start({ source: '@on_step fn t() { let mut i: i64 = 0; while (i < 1000) { i += 1; } }', seed, limits: { workRun: 20000 } }); let st = 0, n = 0; while (st === 0 && n < 1000) { st = w.step(); n++; }
  s.eq([st, w.finished()], [STATUS.WORK_LIMIT, false], 'the work of the run runs out: status 6'); w.destroy();
  const l = engine.start({ source: '@on_step fn t() { }', seed, limits: { logBytes: 110 } }); st = 0; n = 0; while (st === 0 && n < 1000) { st = l.step({ mouseX: n % 2 }); n++; }
  s.ok(st === STATUS.LOG_LIMIT && l.takeLog().length <= 110, 'a full log: status 5, and the log keeps its limit', `${st}, ${l.takeLog().length} bytes`); l.destroy();
  const two = engine.start({ source: '@on_step fn t() { }', seed, limits: { steps: 2 } }); s.eq([two.step(), two.step(), two.step()], [0, STATUS.STEP_LIMIT, -1], 'the steps run out: status 4'); two.destroy();
  s.eq(DEFAULT_LIMITS.depth, 256, 'the limits are exported');
  class Mine { constructor() { this.workStep = 5000; } get steps() { return 1; } }
  const own = engine.start({ source: '@on_step fn t() { }', seed, limits: new Mine() }); s.eq(own.step(), STATUS.STEP_LIMIT, 'limits may be an object of a class with getters'); own.destroy();

  // replay
  const g = engine.start({ source: text('tests/contract/contract_game.ember'), seed: 3 }); g.step({ focused: true }); g.step({ keys: [KEYS.Escape] }); const ok = engine.replay({ source: text('tests/contract/contract_game.ember'), seed: 3, log: g.takeLog() });
  s.eq([ok.ok, ok.reason, ok.reasonName, ok.steps, ok.units, ok.results, ok.finishReason, ok.stateHash, ok.diagnostics.filter((d) => d.kind !== 'warn')], [true, 0, 'OK', 2, g.unitsRun(), g.results(), 7, g.stateHash(), []], 'replay says what the run said');
  s.eq(engine.replay({ source: text('tests/contract/contract_game.ember'), seed: 3, limits: { workStep: 999999 }, log: g.takeLog() }).reasonName, 'LIMITS', 'a replay with another work limit is refused by name'); g.destroy();
}
