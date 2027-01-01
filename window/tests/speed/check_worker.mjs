// check_worker.mjs - the Worker that check.mjs asks: one game, checked. With `warmed` in check.json it plays and checks one step while the isolate starts, before any request.
import { createEngine } from './ember_window.mjs';
import wasm from './ember_window.wasm';
import game from './game.wasm';
import ask from './check.json';

const log = Uint8Array.from(ask.log.match(/../g), (b) => parseInt(b, 16)), given = { source: ask.source, params: ask.params, limits: ask.limits, compiled: game };
const engine = await createEngine({ module: wasm });
if (ask.warmed) { const run = engine.start({ ...given, seed: 0 }); run.step(); engine.replay({ ...given, seed: 0, log: run.takeLog() }); run.destroy(); }
export default {
  async fetch(request) {
    const url = new URL(request.url);
    if (url.pathname === '/ready') return Response.json('yes');
    try { let r; for (let i = Number(url.searchParams.get('times') || 1); i > 0; i--) r = engine.replay({ ...given, seed: ask.seed, log, anyEngine: true }); return r.ok ? Response.json({ score: r.results[0] }) : new Response(r.reasonName, { status: 500 }); } catch (e) { return new Response(String((e && e.stack) || e), { status: 500 }); }
  },
};
