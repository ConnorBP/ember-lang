// worker.mjs - games compiled ahead of time in workerd: each game.wasm is a static module beside the engine's, as wrangler puts it into a Worker; nothing is compiled
// here. run.mjs lays the files together (compiled/modules.mjs names the games, compiled/games.json holds their sources and input).
import { createEngine } from '../ember_window.mjs';
import wasm from '../ember_window.wasm';
import { modules, deep } from './modules.mjs';
import kinds from './deep.json';
import { deepest } from './stack_kinds.mjs';
import data from './games.json';
import { fromHex, stepsOfLog } from '../wasm/proof.mjs';
import { proofOfCompiled } from './both.mjs';
import { memoryAnswers } from './memory.mjs';
import faults from '../ew_faults.wasm';
import memgame from './memgame.wasm';
import memory from './memory.json';

const games = data.map((g) => ({ ...g, compiled: modules[g.of ?? g.name], params: g.params.map(BigInt), records: stepsOfLog(fromHex(g.log)) })), game = (name) => games.find((g) => g.name === name);
let engine = null;
const answers = {
  '/ready': async () => 'yes',
  '/proof': async () => proofOfCompiled({ createEngine }, wasm, { games }),
  // the run of a game played again, `times` over: interpreted, or compiled when ?compiled is there. The time is taken outside.
  '/replay': async (url) => {
    engine ??= await createEngine({ module: wasm });
    const g = game(url.searchParams.get('game')), times = Number(url.searchParams.get('times')); let r;
    for (let i = 0; i < times; i++) r = engine.replay({ source: g.source, seed: g.seed, params: g.params, limits: g.limits, log: fromHex(g.log), anyEngine: true, compiled: url.searchParams.has('compiled') ? g.compiled : undefined });
    return { steps: r.steps, units: r.units, stateHash: r.stateHash, ok: r.ok, reason: r.reasonName };
  },
  // a native without memory, in the engine with the switches for faults
  '/deep': async () => deepest({ createEngine }, wasm, kinds.map((k) => ({ ...k, compiled: deep[k.file] }))),
  '/memory': async () => memoryAnswers({ createEngine, faults, compiled: memgame, ...memory }),
  // a game.wasm of another source, and something that is no game: refused in words
  '/wrong': async () => {
    const e = await createEngine({ module: wasm }), say = (more) => { try { e.start({ source: game('arena').source, seed: 1, ...more }); return 'started'; } catch (x) { return `${x.code}: ${x.message}`; } };
    return [say({ compiled: modules.game200 }), say({ compiled: wasm }), say({ compiled: 'game.wasm' }), say({ compiled: modules.arena })];
  },
};
export default {
  async fetch(request) {
    const url = new URL(request.url), answer = answers[url.pathname];
    try { return answer ? Response.json(await answer(url)) : new Response('nothing here', { status: 404 }); } catch (e) { return new Response(String((e && e.stack) || e), { status: 500 }); }
  },
};
