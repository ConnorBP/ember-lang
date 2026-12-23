'use strict';
// chamber.cjs: plays a list of actions on a Steamworks chamber without drawing, as fast as the cart can run,
// and says win or loss, the time (steps), the clay used and what a tick costs.
//
//   node console/tests/steamworks_bots/chamber.cjs [REPO] [--module web/console/ember_console.js]
//        (--level N | --id first_cut | --all) [--seq "A,60,dig1,rest"] [--solution] [--tries] [--quiet]
//
// The list is the one of the reference's play.js: valve names (A B C), action names of the chamber (L.act: dig or clay at a
// cell), numbers (wait that many steps), 'rest' (wait until nothing has moved for 45 steps), 'g0' (wait for goal 0).
// After the last entry it waits for the win, at most 600 more steps (the same as play.js).
// As a module: const { playChamber } = require('./chamber.cjs'); await playChamber(h, level, seq) with h = await open(opts).
const fs = require('fs');
const path = require('path');
const argv = process.argv.slice(2);
const has = (n) => argv.includes(n);
const opt = (n, d) => { const i = argv.indexOf(n); return i >= 0 ? argv[i + 1] : d; };
const repo = path.resolve(argv.find((a, i) => !a.startsWith('--') && !['--module', '--level', '--id', '--seq'].includes(argv[i - 1])) || path.join(__dirname, '..', '..', '..'));
const REF = path.join(repo, 'console/tests/steamworks_ref');
const { M, GW } = require(path.join(REF, 'sim.js'));
const { recordBuild } = require(path.join(repo, 'tools/steamworks_levels_gen.cjs'));
const levels = require(path.join(REF, 'levels.js'));
const NAMES = { A: M.GA, B: M.GB, C: M.GC };

const DRIVER = (scenes) => `
${scenes}
fn pl_report() {
    tracen(g_won ? 1 : 0);
    tracen(g_step);
    tracen(g_clay_used);
    tracen(g_dig_used);
    tracen(g_goal_n);
    for (let mut k: i64 = 0; k < g_goal_n; k += 1) { tracen(gl_cur[k]); tracen(gl_tgt[k]); }
}
fn pl_drive() {
    let op: i64 = load(60);
    let arg: i64 = load(61);
    if (op == 1) { pl_scene(arg); }
    if (op == 2) { toggle_gate_group(arg); }
    if (op == 3) { tool_dig(arg % 100, arg / 100); }
    if (op == 4) { tool_clay(arg % 100, arg / 100); }
    if (op == 5) { sim_tick(); }
    if (op == 6) { pl_report(); }
    if (op == 7) { tracen(sim_mat_hash()); }
}
@on_tick
fn tick() { pl_drive(); }
`;

async function open(o = {}) {
  const modPath = path.resolve(repo, o.module || 'web/console/ember_console.js');
  const items = levels.map((l, i) => Object.assign({ kind: 'level', n: i + 1 }, l));
  let src = fs.readFileSync(path.join(repo, 'console/carts/steamworks.ember'), 'utf8');
  const head = '@on_tick\nfn tick() {';
  if (src.indexOf(head) < 0) throw new Error('cannot find @on_tick fn tick()');
  src = src.replace(head, 'fn pl_inner() {');
  let code = 'fn pl_scene(k: i64) {\n';
  items.forEach((it, k) => { code += `    ${k ? 'else ' : ''}if (k == ${k}) {\n${recordBuild(repo, it).map((l) => '        ' + l).join('\n')}\n    }\n`; });
  code += '}\n';
  src += '\n' + DRIVER(code);
  const Mod = await require(modPath)();
  const canC = typeof Mod._ec_wasm_step === 'function' && typeof Mod._ec_set_backend === 'function';
  const b = new TextEncoder().encode(src);
  Mod._ec_set_limits(2000000000, 2000000000, 256);
  if (canC) Mod._ec_set_backend(0);
  Mod._ec_set_seed(1);
  Mod.HEAPU8.set(b, Mod._ec_src_buffer(b.length));
  const rc = Mod._ec_load(b.length, 1);
  if (rc !== 0) throw new Error('load failed: ' + Mod.UTF8ToString(Mod._ec_diag_ptr(), Mod._ec_diag_len()).split('\n').slice(0, 3).join(' | '));
  if (canC) for (let i = 0; i < 4000; i++) { Mod._ec_tick(0); const st = Mod._ec_wasm_step(50); if (st === 2 || st === 3) break; await new Promise((r) => setImmediate(r)); }
  const slots = Mod._ec_saves() >> 2;
  const tick = (op, arg) => { Mod.HEAP32[slots + 60] = op; Mod.HEAP32[slots + 61] = arg; Mod._ec_log_clear(); const r = Mod._ec_tick(0); if (r !== 0) throw new Error('tick rc ' + r + ' ' + Mod.UTF8ToString(Mod._ec_diag_ptr(), Mod._ec_diag_len())); return Mod._ec_stat(1); };
  const report = () => { tick(6, 0); const t = Mod.UTF8ToString(Mod._ec_log_ptr(), Mod._ec_log_len()).split('\n').filter((x) => /^-?\d+$/.test(x)).map(Number); const n = t[4]; const goals = []; for (let k = 0; k < n; k++) goals.push([t[5 + 2 * k], t[6 + 2 * k]]); return { won: t[0] === 1, steps: t[1], clay: t[2], digs: t[3], goals }; };
  return { Mod, tick, report, backend: canC ? Mod._ec_stat(16) : 0 };
}

// play a sequence: returns { won, steps, clay, digs, ticks, units: {max, p99, mean}, stepsUntilWin }
const Mod_log = (h) => h.Mod.UTF8ToString(h.Mod._ec_log_ptr(), h.Mod._ec_log_len()).split('\n').filter((x) => /^-?\d+$/.test(x))[0];
function playChamber(h, n, seq) {
  const L = levels[n - 1];
  h.tick(1, n - 1);
  const units = [];
  let ticks = 0;
  const step = () => { units.push(h.tick(5, 0)); units.push(h.tick(5, 0)); ticks += 2; };
  const goalDone = (k, lim) => { const r = h.report(); return r.goals[k] && r.goals[k][0] >= (lim === undefined ? r.goals[k][1] : lim); };
  const wait = (w) => {
    if (typeof w === 'string' && w[0] === 'g') { const k = +w[1], lim = w.length > 3 ? +w.slice(3) : undefined; let c = 0; while (c < 700 && !h.report().won && !goalDone(k, lim)) { step(); c++; } return; }
    const max = w === 'rest' ? 500 : w; let quiet = 0, c = 0, last = null;
    while (c < max && !h.report().won) {
      step(); c++;
      if (w === 'rest') { h.tick(7, 0); const key = Mod_log(h); if (key === last) { if (++quiet >= 45) break; } else { quiet = 0; last = key; } }
    }
  };
  wait(20);
  for (const q of seq) {
    if (h.report().won) break;
    if (typeof q === 'number' || q === 'rest' || /^g\d(>\d+)?$/.test(q)) { wait(q); continue; }
    if (NAMES[q]) h.tick(2, NAMES[q]);
    else { const a = L.act && L.act[q]; if (!a) throw new Error(L.id + ': no action ' + q); h.tick(a[0] === 'dig' ? 3 : 4, a[1] + 100 * a[2]); }
    wait(6);
  }
  let c = 0; while (!h.report().won && c < 600) { step(); c++; }
  const r = h.report();
  units.sort((a, b) => a - b);
  const pick = (p) => units[Math.min(units.length - 1, Math.floor(units.length * p))];
  return Object.assign(r, { ticks, units: { max: units[units.length - 1], p99: pick(0.99), p50: pick(0.5), mean: Math.round(units.reduce((a, b) => a + b, 0) / units.length) } });
}
module.exports = { open, playChamber, levels };

if (require.main === module) (async () => {
  const h = await open({ module: opt('--module') });
  const sel = has('--all') ? levels.map((l, i) => i + 1) : [opt('--level') ? +opt('--level') : levels.findIndex((l) => l.id === opt('--id')) + 1].filter((x) => x > 0);
  if (!sel.length) { console.error('say --level N, --id NAME or --all'); process.exit(2); }
  let bad = 0;
  console.log('back end ' + (h.backend === 3 ? 'compiled' : 'interpreter'));
  for (const n of sel) {
    const L = levels[n - 1];
    const runs = [];
    if (opt('--seq')) runs.push(['seq', opt('--seq').split(',').map((q) => (/^\d+$/.test(q) ? +q : q))]);
    else { runs.push(['solution', L.solution]); if (has('--tries')) for (const t in L.tries || {}) runs.push(['try ' + t, L.tries[t]]); }
    for (const [name, seq] of runs) {
      const r = playChamber(h, n, seq);
      const expectWin = name === 'solution' || name === 'seq';
      if (name === 'solution' && !r.won) bad++;
      console.log((r.won ? 'WIN  ' : 'LOSS ') + ('L' + n + ' ' + L.id).padEnd(22) + name.padEnd(14) + ' time ' + String(r.steps).padStart(4) + ' steps  clay ' + r.clay + '  digs ' + r.digs + '  goals ' + r.goals.map((g) => g[0] + '/' + g[1]).join(' ') + '  tick units p50 ' + r.units.p50 + ' p99 ' + r.units.p99 + ' max ' + r.units.max);
    }
  }
  process.exit(bad ? 1 : 0);
})().catch((e) => { console.error(e.stack || e); process.exit(1); });
