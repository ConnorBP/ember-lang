// data.mjs - what the tests in Node share: the files of a build (EW_DIST) and the data of proof.mjs.
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

export const WINDOW = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..', '..');
export const ROOT = path.dirname(WINDOW);
export const DIST = path.resolve(process.env.EW_DIST || path.join(ROOT, 'build_window_web', 'dist'));
export const text = (...p) => fs.readFileSync(path.join(WINDOW, ...p), 'utf8');

if (!fs.existsSync(path.join(DIST, 'ember_window.wasm'))) { console.error(`no ember_window.wasm in ${DIST}: run window/tools/build_web.sh, or set EW_DIST`); process.exit(1); }
export const wasmBytes = fs.readFileSync(path.join(DIST, 'ember_window.wasm'));
export const module = await WebAssembly.compile(wasmBytes);
/** The built ember_window.mjs, not the one in window/web. */
export const api = await import(pathToFileURL(path.join(DIST, 'ember_window.mjs')).href);

export const proofData = () => ({
  vectors: JSON.parse(text('tests/contract/vectors.json')), source: text('tests/contract/contract_game.ember'), paramsSource: text('tests/contract/contract_params.ember'), types: text('tests/native/types.txt'),
  sample: text('tests/sample_run.txt'), sampleSource: text('sample/arena.ember'),
  steps: text('tests/steps.txt'), stepGames: { numbers: text('tests/games/numbers.ember'), texts: text('tests/games/texts.ember'), rooms: text('sample/rooms.ember') },
});
