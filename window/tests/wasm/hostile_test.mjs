// T11: 33 sources made to hurt the compiler (tests/contract/hostile_sources.mjs), 64 KiB each: refused with a line or started, one step played, and the engine is
// the same after them. Two at 1 MiB whose cost once grew with the square of their length (window/core/sema_guard.hpp).
// The limit is there to tell a second from many minutes, not to measure: on the machine of the plan each took under 1 s, unguarded the two would take minutes.
import { api, module } from './data.mjs';
import { hostileSources } from '../contract/hostile_sources.mjs';

const MOST_SECONDS = 60;
export async function hostileTests(s) {
  const engine = await api.createEngine({ module }), bad = [], all = hostileSources(65536); let worst = ['', 0], started = 0;
  const tryOne = (name, source) => {
    const t0 = performance.now(); let what;
    try { const run = engine.start({ source, seed: 1 }); what = 'started'; started++; run.step(); run.destroy(); } catch (e) { what = e.code === 'compile' ? (e.diagnostics.length ? 'refused' : 'refused without a word') : String(e.code || e); }
    const sec = (performance.now() - t0) / 1000; if (sec > worst[1]) worst = [name, sec];
    if (!['started', 'refused', 'trap', 'memory'].includes(what)) bad.push(`${name}: ${what}`);
    if (sec > MOST_SECONDS) bad.push(`${name}: ${sec.toFixed(1)} s`);
    return sec;
  };
  for (const [name, source] of all) tryOne(name, source);
  s.eq([all.length, bad], [33, []], `T11 ${all.length} hostile sources of 64 KiB: refused or started (${started}), the slowest ${worst[0]} with ${worst[1].toFixed(2)} s`);
  const big = hostileSources(1048576).filter(([n]) => n === 'unknown_calls' || n === 'long_name').map(([n, src]) => `${n} ${tryOne(n + ' at 1 MiB', src).toFixed(2)} s`);
  s.eq([big.length, bad], [2, []], 'T11 at 1 MiB: ' + big.join(', '));
  const play = (e) => { const r = e.start({ source: 'global n: i64;\n@on_step fn t() { n += rnd(100); }', seed: 5 }); for (let i = 0; i < 50; i++) r.step(); const h = r.stateHash(); r.destroy(); return h; };
  s.eq(play(engine), play(await api.createEngine({ module })), 'and after all of them a game runs as in a fresh instance');
}
