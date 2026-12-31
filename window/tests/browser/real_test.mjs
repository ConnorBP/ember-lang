// T1 and T2 with the real core. The engine is the built one when EW_DIST has ember_window.mjs; otherwise the plain loader of the .wasm (bare_engine.mjs) over
// EW_DIST/ember_window.wasm or build_window_web/ember_window.wasm, and the result line says so. The sample game is the program: it is the largest one there is.
import { readFile } from 'node:fs/promises';
import { existsSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import path from 'node:path';
import { createEngine as bareEngine } from './bare_engine.mjs';

const here = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(here, '../../..');

export async function wasmPath() {
  const d = process.env.EW_DIST;
  for (const p of [d && path.join(d, 'ember_window.wasm'), path.join(root, 'build_window_web/ember_window.wasm')]) if (p && existsSync(p)) return p;
  return null;
}
export const realKind = () => (process.env.EW_DIST && existsSync(path.join(process.env.EW_DIST, 'ember_window.mjs')) ? 'dist' : 'bare');

export async function realTests(s, t) {
  const wp = await wasmPath();
  if (!wp) { t.ok(false, 'T1/T2: no ember_window.wasm (set EW_DIST, or build window/ with emcmake into build_window_web)'); return; }
  const kind = realKind();
  const wasm = await readFile(wp), src = await readFile(path.join(root, 'window/sample/arena.ember'), 'utf8');
  const engineHash = await s.ev(`T.setEngine(${JSON.stringify(kind)}, '/wasm/ember_window.wasm')`);
  const N = 700, SEED = 0x1234abcd;
  // Node: the same engine, the same records
  const node = await bareEngine({ module: await WebAssembly.compile(wasm) });
  const recs = await s.ev(`T.records(${N})`);
  const asInput = (r) => ({ keys: r.keys, mouseX: r.x, mouseY: r.y, buttons: r.buttons, wheel: r.wheel, mouseIn: !!(r.flags & 1), focused: !!(r.flags & 2) });
  const nrun = node.start({ source: src, seed: SEED, record: true });
  for (let i = 0; i < N; i++) nrun.step(asInput(recs[i]));
  const nodeRes = { hash: nrun.stateHash(), results: nrun.results(), steps: nrun.steps(), log: Array.from(nrun.takeLog()) }; nrun.destroy();
  const br = await s.ev(`T.plainRun(${JSON.stringify(src)}, ${SEED}, ${N})`);
  t.ok(engineHash === node.hash, 'T1 the engine in the browser and in Node has the same build hash');
  t.eq([br.hash, br.steps, br.results.join()], [nodeRes.hash, N, nodeRes.results.join()], 'T1 the same input gives the same state hash and results in Chromium and in Node (' + N + ' steps of the sample game)');
  t.ok(br.log.length === nodeRes.log.length && br.log.every((b, i) => b === nodeRes.log[i]), 'T1 and the same log, byte for byte (' + br.log.length + ' bytes)');
  const rep = node.replay({ source: src, seed: SEED, log: Uint8Array.from(br.log) });
  t.eq([rep.reason, rep.stateHash, rep.steps], [17, br.hash, N], 'T1 the log recorded in Chromium replays in Node to the same hash (reason 17: the game was not finished, so it does not count as a result)');
  // a whole game to its end: the replay counts
  const full = await s.ev(`T.records(3700)`), fr = node.start({ source: src, seed: SEED, record: true });
  let k = 0; while (!fr.finished() && k < 3700) { fr.step(asInput(full[k])); k++; }
  const flog = fr.takeLog(), fres = fr.results(), fh = fr.stateHash(), fin = fr.finishReason(); fr.destroy();
  const frep = node.replay({ source: src, seed: SEED, log: flog });
  t.eq([frep.ok, frep.stateHash, frep.results[0], frep.finishReason], [true, fh, fres[0], fin], 'T1 a whole game (' + k + ' steps, finish ' + fin + ', score ' + fres[0] + ') replays from its log and counts');
  const other = node.start({ source: src, seed: SEED ^ 1, record: true }); for (let i = 0; i < N; i++) other.step(asInput(recs[i]));
  t.control(other.stateHash() !== br.hash ? [1] : [], 'T1 one bit of the seed changed gives another hash'); other.destroy();
  const tampered = Uint8Array.from(br.log); tampered[tampered.length - 5] ^= 0x10;
  t.control(node.replay({ source: src, seed: SEED, log: tampered }).ok ? [] : [1], 'T1 a log with one byte changed is not replayed as it is');

  // T2: through the host at different window sizes, pixel ratios and frame rates: the same hash; the control: a draw that also plays a step
  const cases = [[320, 240, 1, 60], [1920, 1080, 1, 144], [3440, 1440, 2, 30], [1280, 720, 1.5, 75], [640, 360, 1, 240]];
  const seen = [];
  for (const [w, h, ratio, hz] of cases) {
    await s.size(w, h, ratio); await s.ev(`T.ratio = ${ratio}`);
    const r = await s.ev(`T.drive(${JSON.stringify(src)}, ${SEED}, ${N}, ${hz}, false)`);
    seen.push({ w, h, ratio, hz, ...r });
    t.eq([r.hash, r.results.join(), r.drawErrors], [br.hash, br.results.join(), 0], `T2 ${w}x${h} at ratio ${ratio}, ${hz} Hz: the same hash after ${N} steps (${r.frames} frames)`);
  }
  t.ok(new Set(seen.map((x) => x.frames)).size > 2, 'T2 the cases did differ in what they ask of the host (different frame counts)');
  const bad = [];
  for (const [w, h, ratio, hz] of [[1920, 1080, 1, 144], [320, 240, 1, 30]]) {
    await s.size(w, h, ratio); await s.ev(`T.ratio = ${ratio}`);
    bad.push((await s.ev(`T.drive(${JSON.stringify(src)}, ${SEED}, ${N}, ${hz}, true)`)).hash);
  }
  t.control(new Set(bad).size === 2 || bad[0] !== br.hash ? [1] : [], 'T2 a draw that also plays a step gives another hash, and one that depends on the frame rate');
  node; void wasm;
  return { kind, wasm: wp };
}
