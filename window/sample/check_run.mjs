// check_run.mjs - what a server does with a run that a page sends: a whole example, to be copied. It works in Node and in Workers and imports nothing; `engine` is what
// createEngine of ember_window.mjs gives. The page gets { id, seed, params } from begin() before it starts the run, plays with that seed and those params, and sends the id
// and run.takeLog().
// tests/wasm/server_test.mjs attacks it, and takes each of its guards away once to see that it is missed.
const STEPS_PER_SECOND = 60;

/**
 * source, limits: the server's own, never the page's. limits: workStep, workEntry and depth as the page uses them; steps, logBytes and workRun a little more than the
 * longest honest run needs. compiled: the game.wasm of this source, if you have made one (it only makes the check faster). mostMs: how long after begin() a run may come in: the longest game and a pause, not a day, because until then a program can look for the best
 * input to the seed. tickets: here in memory, so a server that is started again knows none of the runs that are being played; with several servers, or to keep them, a table that
 * can take an entry out in one step (a Durable Object, DELETE ... RETURNING). A ticket is plain data, its params too.
 * @param {{ engine: any, source: string | Uint8Array, limits: object, compiled?: WebAssembly.Module | null, mostMs?: number, now?: () => number, tickets?: Map<string, any> }} options
 */
export function runChecker({ engine, source, limits, compiled = null, mostMs = 15 * 60000, now = Date.now, tickets = new Map() }) {
  const refused = (why) => ({ verdict: 'refused', why });
  return {
    /** A new run: the seed comes from here and is good for one answer. params: what the game reads with param(i), this run's own (which enemies, which doors); none for a
     *  game without. They wait here beside the seed: what the page sends back is never asked for them. Limit how often one player may ask.
     *  @param {Iterable<number | bigint>} params */
    begin(params = []) {
      for (const [id, t] of tickets) { if (now() - t.at <= mostMs) break; tickets.delete(id); }              // (a Map keeps the order: the oldest come first)
      const id = crypto.randomUUID(), seed = crypto.getRandomValues(new Uint32Array(1))[0];
      tickets.set(id, { seed, params: [...params], at: now(), stopped: 0 });
      return { id, seed, params: [...params] };
    },
    /** log: a Uint8Array. Do not read more than limits.logBytes from the request in the first place. Gives verdict 'counts' with the score, 'refused', or 'later'. */
    check(id, log) {
      const t = tickets.get(id);
      if (!t) return refused('no such run, or it was answered already');
      tickets.delete(id);                                                       // taken out first: the same run sent twice at once counts once
      const waited = now() - t.at;
      if (waited > mostMs) return refused('too late');
      if (!(log instanceof Uint8Array)) return refused('no log');
      let r;                                                                    // the server's seed and params: a log of others is refused as SEED or PARAMS
      try { r = engine.replay({ source, seed: t.seed, params: t.params, limits, log, compiled }); } catch (e) { tickets.set(id, t); throw e; }     // your own mistake (a game.wasm that is not this source's): the run may come again
      if (r.reasonName === 'MEMORY' || r.reasonName === 'ENGINE_STOPPED') {     // no verdict on the player: once more, but not for ever
        if (++t.stopped > 1) return refused('could not be checked');            // (keep such a log and look at it)
        tickets.set(id, t);
        return { verdict: 'later' };
      }
      if (!r.ok) return refused(r.reasonName);
      if (r.steps / STEPS_PER_SECOND > (waited / 1000) * 1.02 + 1) return refused('faster than the clock');      // a page plays 60 steps a second, on some screens 1.2 % more
      return { verdict: 'counts', score: r.results[0], results: r.results, finishReason: r.finishReason, steps: r.steps };
    },
  };
}
