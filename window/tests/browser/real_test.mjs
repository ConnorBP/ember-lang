// T1 and T2 with the real core, and the sample in its own page. The engine and the host are the built ones when EW_DIST is set; otherwise the plain loader of the
// .wasm (bare_engine.mjs) over build_window_web/ember_window.wasm and the files of window/host, and the result line says so. The sample game is the program: it
// is the largest one there is.
import { readFile } from 'node:fs/promises';
import { existsSync, mkdtempSync, writeFileSync } from 'node:fs';
import { fileURLToPath, pathToFileURL } from 'node:url';
import os from 'node:os';
import path from 'node:path';
import { createEngine as bareEngine } from './bare_engine.mjs';
import { playSample } from './play_sample.mjs';
import tidy from '../../../tools/test_tmp/tidy.cjs';

const here = path.dirname(fileURLToPath(import.meta.url));
const root = path.resolve(here, '../../..');

export async function wasmPath() {
  const d = process.env.EW_DIST;
  for (const p of [d && path.join(d, 'ember_window.wasm'), path.join(root, 'build_window_web/ember_window.wasm')]) if (p && existsSync(p)) return p;
  return null;
}
export const realKind = () => (process.env.EW_DIST ? 'dist' : 'bare');
/** a folder with proof.mjs' data as one file, for the page */
export function proofFolder(data) { const dir = tidy.mk('ew-proof-'); writeFileSync(path.join(dir, 'data.json'), JSON.stringify(data)); return dir; }

export async function realTests(s, t) {
  const wp = await wasmPath();
  if (!wp) { t.ok(false, 'T1/T2: no ember_window.wasm (set EW_DIST, or build window/ with window/tools/build_web.sh)'); return; }
  const kind = realKind(), module = await WebAssembly.compile(await readFile(wp)), src = await readFile(path.join(root, 'window/sample/arena.ember'), 'utf8');
  const engineHash = await s.ev(`T.setEngine(${JSON.stringify(kind)}, '/wasm/ember_window.wasm')`);
  const N = 700, SEED = 0x1234abcd;
  const api = kind === 'dist' ? await import(pathToFileURL(path.join(process.env.EW_DIST, 'ember_window.mjs')).href) : { createEngine: bareEngine };
  const node = await api.createEngine({ module });
  const recs = await s.ev(`T.records(${N})`);
  const asInput = (r) => ({ keys: r.keys, mouseX: r.x, mouseY: r.y, buttons: r.buttons, wheel: r.wheel, mouseIn: !!(r.flags & 1), focused: !!(r.flags & 2) });
  // Node: the same engine, the same records; and the plain loader, which shares no line with the real one
  const inNode = (engine) => { const r = engine.start({ source: src, seed: SEED, record: true }); for (let i = 0; i < N; i++) r.step(asInput(recs[i])); const o = { hash: r.stateHash(), results: r.results(), steps: r.steps(), log: Array.from(r.takeLog()) }; r.destroy(); return o; };
  const nodeRes = inNode(node), br = await s.ev(`T.plainRun(${JSON.stringify(src)}, ${SEED}, ${N})`);
  t.ok(engineHash === node.hash, 'T1 the engine in the browser and in Node has the same build hash');
  t.eq([br.hash, br.steps, br.results.join()], [nodeRes.hash, N, nodeRes.results.join()], 'T1 the same input gives the same state hash and results in Chromium and in Node (' + N + ' steps of the sample game)');
  t.ok(br.log.length === nodeRes.log.length && br.log.every((b, i) => b === nodeRes.log[i]), 'T1 and the same log, byte for byte (' + br.log.length + ' bytes)');
  if (kind === 'dist') t.eq(inNode(await bareEngine({ module })), nodeRes, 'T1 a loader written apart from ember_window.mjs says the same: hash, results, log');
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
  t.control(node.replay({ source: src, seed: SEED, log: tampered }).stateHash !== br.hash ? [1] : [], 'T1 a log with one byte changed does not give the same run');
  if (kind === 'dist') {      // the vectors, the bad logs, every type and the run played in the sample: the facts of tests/wasm and tests/workers
    const [{ proof }, { proofData }] = [await import('../wasm/proof.mjs'), await import('../wasm/data.mjs')], there = await s.ev(`T.proof('/proof/data.json')`), mine = await proof(api, module, proofData());
    t.eq(there.problems, [], 'T1 in Chromium: the vectors with their pictures, the 46 bad logs, the type games and the run played in the sample');
    t.eq([there.engine, there.facts], [mine.engine, mine.facts], 'T1 the same .wasm gives the same hashes, results and units in Chromium and in Node ' + process.version);
  }

  // T2: through the host. What every case has to give is the run without a host and without drawing (T.plainRun). Every size with every pixel ratio, every size
  // and every ratio with every frame rate; then longer runs with rates beside the usual ones.
  const sizes = [[320, 240], [1920, 1080], [3440, 1440]], ratios = [1, 1.5, 2], rates = [30, 60, 144], cases = [], seen = [], undrawn = {};
  sizes.forEach(([w, h], i) => ratios.forEach((ratio, j) => cases.push([w, h, ratio, rates[(i + 2 * j) % 3], 240])));
  cases.push([1280, 720, 1.5, 75, N], [640, 360, 1, 240, N], [320, 240, 1, 60, N]);
  const T2 = (list) => list.map(([, , ratio, hz]) => ratio + '/' + hz);
  t.eq([new Set(T2(cases.slice(0, 9))).size, cases.slice(0, 9).every(([w, , , hz], i, a) => a.filter((c) => c[0] === w && c[3] === hz).length === 1)], [9, true], 'T2 the nine cases: every size meets every ratio and every rate');
  for (const [w, h, ratio, hz, steps] of cases) {
    const want = undrawn[steps] ??= await s.ev(`T.plainRun(${JSON.stringify(src)}, ${SEED}, ${steps})`);
    await s.size(w, h, ratio); await s.ev(`T.ratio = ${ratio}`);
    const r = await s.ev(`T.drive(${JSON.stringify(src)}, ${SEED}, ${steps}, ${hz}, false)`);
    seen.push(r.frames / steps);
    t.eq([r.hash, r.results.join(), r.drawErrors, r.canvas], [want.hash, want.results.join(), 0, [Math.round(w * ratio), Math.round(h * ratio)]], `T2 ${w}x${h} at ratio ${ratio}, ${hz} Hz: the hash of the undrawn run after ${steps} steps (${r.frames} frames)`);
  }
  t.ok(new Set(seen.map((x) => x.toFixed(1))).size > 4, 'T2 the cases did differ in what they ask of the host (frames a step: ' + seen.map((x) => x.toFixed(2)).join(' ') + ')');
  const bad = [];
  for (const [w, h, ratio, hz] of [[1920, 1080, 1, 144], [320, 240, 1, 30]]) {
    await s.size(w, h, ratio); await s.ev(`T.ratio = ${ratio}`);
    bad.push((await s.ev(`T.drive(${JSON.stringify(src)}, ${SEED}, ${N}, ${hz}, true)`)).hash);
  }
  t.control(new Set([...bad, br.hash]).size === 3 ? [1] : [], 'T2 a draw that also plays a step gives another hash, and another one for each frame rate');
}

/** The sample's own page with real keys, mouse and wheel (play_sample.mjs), a few seconds: what it recorded replays in Node to the state the page shows. */
export async function sampleTests(s, t) {
  const src = await readFile(path.join(root, 'window/sample/arena.ember'), 'utf8'), api = await import(pathToFileURL(path.join(process.env.EW_DIST, 'ember_window.mjs')).href);
  const engine = await api.createEngine({ module: await WebAssembly.compile(await readFile(path.join(process.env.EW_DIST, 'ember_window.wasm'))) });
  await s.size(800, 600, 1);
  const r = await playSample(s, { seed: 5, steps: 300 });
  t.ok(r.status === 0 && r.steps >= 300, 'the sample plays in its own page, on the built engine and host (' + r.steps + ' steps)');
  const back = engine.replay({ source: src, seed: 5, limits: { steps: 3800, workStep: 1000000 }, log: Uint8Array.from(r.log) });
  t.eq([back.reasonName, back.steps, back.stateHash, back.results], ['NOT_FINISHED', r.steps, r.stateHash, r.results], 'T1 the log of real keys, mouse and wheel replays in Node to the same state and results');
  const { stepsOfLog } = await import('../wasm/proof.mjs'), steps = stepsOfLog(Uint8Array.from(r.log));
  t.ok(steps.some((x) => x.keys.length > 0) && steps.some((x) => x.buttons === 1) && steps.some((x) => x.wheel !== 0) && new Set(steps.map((x) => x.mouseX)).size > 5 && steps.some((x) => x.focused && x.mouseIn), 'and the log does hold keys, clicks, the wheel, the mouse and the focus');
}
