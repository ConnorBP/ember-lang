// worker.mjs - the Worker of tests/workers. /begin and /check are the server of window/README.md (sample/check_run.mjs): it gives out the seed, plays the log again and
// answers with its own result. The other addresses belong to the tests; /replay takes the seed from whoever asks, as a real server never may.
// workers.mjs puts the built files, check_run.mjs and data.json beside a copy of this file.
import { createEngine, REASON, MOST_LIMITS } from './ember_window.mjs';
import wasm from './ember_window.wasm';
import { proof } from './proof.mjs';
import { runChecker } from './check_run.mjs';
import data from './data.json';

const LIMITS = { steps: 3800, logBytes: 65536, workStep: 1000000, workRun: 400000000 };     // the page of the game starts its runs with the same steps and workStep
const source = data.sampleSource;
let engine = null, checker = null;                                       // one for all requests of this isolate: every run is its own

async function check(request, url) {
  if (request.method !== 'POST' || !(Number(request.headers.get('content-length')) <= LIMITS.logBytes)) return new Response('a log is smaller', { status: 413 });
  return Response.json(checker.check(url.searchParams.get('id'), new Uint8Array(await request.arrayBuffer())));
}

async function replay(request, url) {
  const log = new Uint8Array(await request.arrayBuffer()), seed = Number(url.searchParams.get('seed'));
  engine ??= await createEngine({ module: wasm });
  const r = engine.replay({ source, seed, limits: LIMITS, log, anyEngine: url.searchParams.has('any') });
  if (r.reason === REASON.ENGINE_STOPPED || r.reason === REASON.MEMORY) return new Response('try again', { status: 503 });
  return Response.json({ ok: r.ok, score: r.ok ? r.results[0] : null, reason: r.reasonName, steps: r.steps, stateHash: r.stateHash, engine: engine.hash });
}

const answers = {
  '/ready': async () => 'yes',
  '/proof': async () => proof({ createEngine, REASON }, wasm, data),
  '/fault': async () => { const v = structuredClone(data); v.vectors.good[0].log = v.vectors.good[0].log.replace(/^(.{32})../, '$1ff'); return proof({ createEngine, REASON }, wasm, v); },
  '/depth': async () => {
    const e = await createEngine({ module: wasm }), limits = { depth: MOST_LIMITS.depth, workStep: 100000000 };
    const run = e.start({ source: 'fn f(n: i64, m: i64) -> i64 { if (n >= m) { return n; } return f(n + 1, m) + 1; }\n@on_step fn t() { result(0, f(0, step() <= 400 ? 200 : 100000000)); }', seed: 1, limits });
    let s = 0; while (s === 0) s = run.step();
    return { status: s, steps: run.steps(), text: run.diagnostics().filter((d) => d.kind === 'trap').map((d) => d.text) };
  },
  // plays `steps` steps of a game without input; the time is taken outside (a Worker's clock may stand still while it works)
  '/play': async (request, url) => {
    const e = await createEngine({ module: wasm }), run = e.start({ source: await request.text(), seed: 1, record: false }), n = Number(url.searchParams.get('steps'));
    for (let i = 0; i < n; i++) run.step();
    return { steps: run.steps(), units: run.unitsRun(), stateHash: run.stateHash() };
  },
};
export default {
  async fetch(request) {
    const url = new URL(request.url);
    try {
      if (url.pathname === '/begin' || url.pathname === '/check') {
        engine ??= await createEngine({ module: wasm }); checker ??= runChecker({ engine, source, limits: LIMITS });      // (the tickets lie in this isolate: enough for a test)
        return url.pathname === '/begin' ? Response.json(checker.begin()) : await check(request, url);
      }
      if (url.pathname === '/replay') return await replay(request, url);
      const answer = answers[url.pathname];
      return answer ? Response.json(await answer(request, url)) : new Response('nothing here', { status: 404 });
    } catch (e) { return new Response(String((e && e.stack) || e), { status: 500 }); }
  },
};
