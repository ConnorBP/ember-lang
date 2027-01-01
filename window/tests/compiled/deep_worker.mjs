// deep_worker.mjs - the recursions of stack_kinds.mjs in a page (inPage) and, started as a Web Worker, there.
import { createEngine } from '/dist/ember_window.mjs';
import { deepest } from './stack_kinds.mjs';
export async function inPage() {
  const load = (url) => WebAssembly.compileStreaming(fetch(url)), list = await (await fetch('/games/deep.json')).json(); for (const g of list) g.compiled = await load(`/games/${g.file}.wasm`);
  return deepest({ createEngine }, await load('/dist/ember_window.wasm'), list);
}
if (typeof document === 'undefined') onmessage = async () => postMessage(await inPage());
