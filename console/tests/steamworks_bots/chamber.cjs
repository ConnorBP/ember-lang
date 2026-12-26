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
const argv = require.main === module ? process.argv.slice(2) : [];
const has = (n) => argv.includes(n);
const opt = (n, d) => { const i = argv.indexOf(n); return i >= 0 ? argv[i + 1] : d; };
const repo = path.resolve(argv.find((a, i) => !a.startsWith('--') && !['--module', '--level', '--id', '--seq'].includes(argv[i - 1])) || path.join(__dirname, '..', '..', '..'));
const REF = path.join(repo, 'console/tests/steamworks_ref');
const { M, GW } = require(path.join(REF, 'sim.js'));
const { recordBuild } = require(path.join(repo, 'tools/steamworks_levels_gen.cjs'));
const levels = require(path.join(REF, 'levels.js'));
const pieces = require(path.join(REF, 'primer.js'));     // the practice pieces: n = levels.length + 1 + their index
const all = levels.concat(pieces);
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
    tracen(g_lost_w + g_lost_l + g_lost_o);
}
fn pl_drive() {
    let op: i64 = load(50);
    let arg: i64 = load(51);
    if (op == 1) { pl_scene(arg); }
    if (op == 2) { undo_push(); g_acted = true; toggle_gate_group(arg); }
    if (op == 3) { undo_push(); g_acted = true; tool_dig(arg % 100, arg / 100); }
    if (op == 4) { undo_push(); g_acted = true; tool_clay(arg % 100, arg / 100); }
    if (op == 5) { sim_tick(); }
    if (op == 6) { pl_report(); }
    if (op == 11 || op == 12 || op == 13) {
        let W_g: u8[] = g_grid[..]; let W_a: i64[] = g_a[..]; let W_s: i64[] = g_s[..]; let W_rg: i64[] = g_rg[..]; let W_bd: i64[] = g_bd[..];
        if (op == 11) { sim_step_a(W_g, W_a, W_s, W_rg, W_bd); }
        if (op == 12 && g_quiet < 2) { sim_solve(W_g, W_a, W_s, W_rg, W_bd); }
        if (op == 13) { if (g_quiet < 2) { sim_fall(W_g, W_a, W_s, W_rg, W_bd); if (g_dirty != 0) { g_quiet = 0; } else { g_quiet += 1; } } g_step += 1; }
    }
    if (op == 14) { let W_g: u8[] = g_grid[..]; let W_a: i64[] = g_a[..]; let W_s: i64[] = g_s[..]; let W_rg: i64[] = g_rg[..]; let W_bd: i64[] = g_bd[..]; g_dbg = 1; sim_fall(W_g, W_a, W_s, W_rg, W_bd); g_dbg = 0; let mut lc: i64 = 0; for (let mut i: i64 = 0; i < GN; i += 1) { if (sim_is_liq(W_g[i] as i64)) { lc += 1; } } tracen(lc); }
    if (op >= 20 && op <= 25) {
        let W_g: u8[] = g_grid[..]; let W_a: i64[] = g_a[..]; let W_s: i64[] = g_s[..]; let W_rg: i64[] = g_rg[..]; let W_bd: i64[] = g_bd[..];
        if (op == 20) { if (g_dirty != 0) { g_quiet = 0; } g_ev_burst = -1; g_ev_sizzle = 0; g_kill_n = 0; if (g_quiet < 2) { g_dirty = 0; sim_heat(W_g, W_a, W_s, W_rg, W_bd); } }
        if (g_quiet < 2) {
            if (op == 21) { sim_react(W_g, W_a, W_s, W_rg, W_bd); }
            if (op == 22) { sim_gas(W_g, W_a, W_s, W_rg, W_bd); }
            if (op == 23) { sim_label_liq(W_g, W_a, W_s, W_rg, W_bd); }
            if (op == 24) { sim_plugs(W_g, W_a, W_s, W_rg, W_bd); sim_label_if_burst(W_g, W_a, W_s, W_rg, W_bd); }
        }
        if (op == 25) { sim_goals_update(W_g, W_a, W_s, W_rg, W_bd); }
    }
    if (op == 30) { g_unlocked = NUM_LEVELS; if (arg >= NUM_LEVELS) { start_piece(arg - NUM_LEVELS, 0, 1); } else { start_room(arg); } }
    if (op == 31) { pl_inner(); }
    if (op == 49) { render_world(true, true); }
    if (op == 48) { rebuild_terrain_spans(); tracen(sr_n); }
    if (op >= 40 && op <= 47) {
        let g: u8[] = g_grid[..];
        if (op == 40) { draw_chamber_backdrop(); }
        if (op == 41) { draw_terrain(g); }
        if (op == 42) { let xmin: i64[] = g_xmin[..]; let xmax: i64[] = g_xmax[..]; for (let mut y: i64 = 1; y < GH - 1; y += 1) { draw_liquid_row(g, xmin[y], xmax[y], y); } }
        if (op == 43) { draw_trembling(g); }
        if (op == 44) { draw_fixtures(); }
        if (op == 45) { draw_particles(); }
        if (op == 46) { draw_cursor(); }
        if (op == 47) { draw_hud(); draw_toast_banner(); }
    }
    if (op == 60) { undo_push(); }
    if (op == 61) { tracen(undo_pop() ? 1 : 0); tracen(sim_hash()); }
    if (op == 62) { sim_tick(); if (g_ph == 0) { tracen(sim_hash()); } }
    if (op == 63) { tracen(sim_hash()); }
    if (op == 70) { build_sandbox(); g_mode = MODE_SANDBOX; }
    if (op == 71) { g_sb_brush = arg % 100; g_cx = arg / 100; g_cy = 20; tool_sandbox_paint(g_cx, g_cy); }
    if (op == 7) { tracen(sim_mat_hash()); }
    if (op == 80) { draw_gauges(); }
    if (op == 81) { draw_signs(); draw_info_bar(); }
    if (op == 82) { gauges_scan(); }
    if (op == 9) { let mut mx: i64 = -1000; for (let mut r: i64 = 0; r < g_rn; r += 1) { if (r_vent[r] == 0 && r_v[r] >= 3 && r_p[r] > mx) { mx = r_p[r]; } } tracen(mx); }
}
@on_tick
fn tick() { pl_drive(); }
`;

async function open(o = {}) {
  const modPath = path.resolve(repo, o.module || 'web/console/ember_console.js');
  const items = all.map((l, i) => Object.assign({ kind: 'level', n: i + 1 }, l));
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
  // compiled now, in this thread (-1): waiting for the compiler's own thread gave up on a busy machine, and the whole run then went through the interpreter (56 minutes instead of 6)
  if (canC) { Mod._ec_tick(0); const st = Mod._ec_wasm_step(-1); Mod._ec_tick(0); if (st === 1 || (st === 2 && Mod._ec_stat(16) !== 3)) throw new Error('the cart did not get onto its compiled back end (status ' + st + ')'); }
  const slots = Mod._ec_saves() >> 2;
  const tick = (op, arg) => { Mod.HEAP32[slots + 50] = op; Mod.HEAP32[slots + 51] = arg; Mod._ec_log_clear(); const r = Mod._ec_tick(0); if (r !== 0) throw new Error('tick rc ' + r + ' ' + Mod.UTF8ToString(Mod._ec_diag_ptr(), Mod._ec_diag_len())); return Mod._ec_stat(1); };
  const report = () => { tick(6, 0); const t = Mod.UTF8ToString(Mod._ec_log_ptr(), Mod._ec_log_len()).split('\n').filter((x) => /^-?\d+$/.test(x)).map(Number); const n = t[4]; const goals = []; for (let k = 0; k < n; k++) goals.push([t[5 + 2 * k], t[6 + 2 * k]]); return { won: t[0] === 1, steps: t[1], clay: t[2], digs: t[3], goals, lost: t[5 + 2 * n] }; };
  return { Mod, tick, report, backend: canC ? Mod._ec_stat(16) : 0 };
}

// play a sequence: returns { won, steps, clay, digs, ticks, units: {max, p99, mean}, stepsUntilWin }
let renderDone = false;
const Mod_log = (h) => h.Mod.UTF8ToString(h.Mod._ec_log_ptr(), h.Mod._ec_log_len()).split('\n').filter((x) => /^-?\d+$/.test(x))[0];
function playChamber(h, n, seq, withDraw, gap, hook) {
  const L = all[n - 1];
  if (gap === undefined) gap = +opt('--gap', 6);
  if (withDraw) h.tick(30, n - 1); else h.tick(1, n - 1);
  const units = [];
  let ticks = 0;
  let last = 'start'; const rec = []; const acts = [];
  if (has('--render') && !renderDone) { renderDone = true; }
  const phases = has('--phases'); const probe = opt('--probe') ? +opt('--probe') : -1;
  const step = () => { if (ticks / 2 === probe) { h.tick(11, 0); h.tick(12, 0); const u = h.tick(14, 0); const t = h.Mod.UTF8ToString(h.Mod._ec_log_ptr(), h.Mod._ec_log_len()).split('\n').filter((x) => /^-?\d+$/.test(x)).map(Number); const cnt = (lo, hi) => t.filter((v) => v <= -lo && v > -hi).length; console.log('   probe at step ' + probe + ': fall ' + u + ' units, liquid cells ' + t[t.length - 1] + ', drop/swap/hold events: down-attempts ' + cnt(300000000, 400000000) + ' side-attempts ' + cnt(400000000, 500000000) + ' drops ' + t.filter((v) => v < 0 && v > -100000000).length + ' swaps ' + cnt(100000000, 200000000)); h.tick(13, 0); ticks += 2; return; } if (phases && has('--a')) { const p = [20, 21, 22, 23, 24, 25].map((o) => h.tick(o, 0)); const so = h.tick(12, 0), fa = h.tick(13, 0); const a = p.reduce((x, y) => x + y, 0); units.push(a); units.push(so + fa); rec.push([a, so + fa, ticks / 2, last + ' heat ' + p[0] + ' react ' + p[1] + ' gas ' + p[2] + ' liq ' + p[3] + ' plugs ' + p[4] + ' goals ' + p[5] + ' | solve ' + so + ' fall ' + fa]); ticks += 2; return; } if (phases) { const a = h.tick(11, 0), so = h.tick(12, 0), fa = h.tick(13, 0); units.push(a); units.push(so + fa); rec.push([a, so + fa, ticks / 2, last + ' solve ' + so + ' fall ' + fa]); ticks += 2; return; } const sop = withDraw ? 31 : 5; const a = h.tick(sop, 0), b = h.tick(sop, 0); units.push(a); units.push(b); rec.push([a, b, ticks / 2, last]); ticks += 2; if (hook) hook(ticks / 2, h); };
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
  const matHash = () => { h.tick(7, 0); return Mod_log(h); };
  const hash0 = matHash();      // the material grid after the 20 settling steps, before the first action
  for (const q of seq) {
    if (h.report().won) break;
    if (typeof q === 'number' || q === 'rest' || /^g\d(>\d+)?$/.test(q)) { wait(q); continue; }
    last = String(q);
    if (NAMES[q]) { acts.push([ticks, 2, NAMES[q]]); h.tick(2, NAMES[q]); }
    else if (/^[cd]:\d+,\d+$/.test(q)) { const [x, y] = q.slice(2).split(',').map(Number); const dig = q[0] === 'd'; const ax = !L.mirror ? x : dig ? 51 - x : 50 - x; acts.push([ticks, dig ? 3 : 4, ax + 100 * y]); h.tick(dig ? 3 : 4, ax + 100 * y); }   // raw cell, in the chamber's own (unmirrored) coordinates
    else { const a = L.act && L.act[q]; if (!a) throw new Error(L.id + ': no action ' + q); const ax = !L.mirror ? a[1] : a[0] === 'dig' ? 51 - a[1] : 50 - a[1]; acts.push([ticks, a[0] === 'dig' ? 3 : 4, ax + 100 * a[2]]); h.tick(a[0] === 'dig' ? 3 : 4, ax + 100 * a[2]); }
    wait(gap);
  }
  if (has('--render')) { h.tick(30, n - 1); for (let k = 0; k < 40; k++) { h.tick(31, 0); } const names = ['backdrop', 'terrain', 'fluid rows', 'trembling', 'fixtures', 'particles', 'cursor', 'hud+toast', 'gauges(draw)', 'signs+info bar', 'gauge scan']; console.log('   draw cost at step 20 of L' + n + ': ' + names.map((nm, i) => nm + ' ' + h.tick(i < 8 ? 40 + i : 72 + i, 0)).join(', ') + ', render_world total ' + h.tick(49, 0) + ', rebuild terrain ' + h.tick(48, 0) + ' (the driver itself costs about 28000)'); }
  let c = 0; while (!h.report().won && c < 600) { step(); c++; }
  const r = h.report();
  units.sort((a, b) => a - b);
  const pick = (p) => units[Math.min(units.length - 1, Math.floor(units.length * p))];
  return Object.assign(r, { hash0, hash1: matHash(), acts, worst: rec.map((x) => [Math.max(x[0], x[1]), x[0], x[1], x[2], x[3]]).sort((a, b) => b[0] - a[0]).slice(0, 4), ticks, units: { max: units[units.length - 1], p99: pick(0.99), p50: pick(0.5), mean: Math.round(units.reduce((a, b) => a + b, 0) / units.length) } });
}
// undo test: the state after "one action back" is the state before the action, and playing the action again gives the very same steps
function undoTest(h, n) {
  const L = all[n - 1];
  const out = [];
  h.tick(1, n - 1);
  const steps = (k) => { const hs = []; for (let i = 0; i < k * 2; i++) { h.Mod._ec_log_clear(); h.tick(62, 0); const t = h.Mod.UTF8ToString(h.Mod._ec_log_ptr(), h.Mod._ec_log_len()).split('\n').filter((x) => /^-?\d+$/.test(x)); if (t.length) hs.push(t[0]); } return hs; };
  const hashNow = () => { h.Mod._ec_log_clear(); h.tick(63, 0); return h.Mod.UTF8ToString(h.Mod._ec_log_ptr(), h.Mod._ec_log_len()).split('\n').filter((x) => /^-?\d+$/.test(x))[0]; };
  const act = (q) => { if (NAMES[q]) h.tick(2, NAMES[q]); else { const a = L.act[q]; const ax = !L.mirror ? a[1] : a[0] === 'dig' ? 51 - a[1] : 50 - a[1]; h.tick(a[0] === 'dig' ? 3 : 4, ax + 100 * a[2]); } };
  const seq = L.solution.filter((q) => typeof q === 'string' && (NAMES[q] || (L.act && L.act[q])));
  steps(30);
  const rows = [];
  for (const q of seq) {
    const before = hashNow();
    h.tick(60, 0); act(q);
    const run1 = steps(40);
    h.Mod._ec_log_clear(); h.tick(61, 0); const t = h.Mod.UTF8ToString(h.Mod._ec_log_ptr(), h.Mod._ec_log_len()).split('\n').filter((x) => /^-?\d+$/.test(x));
    const same = t[0] === '1' && t[1] === before;
    h.tick(60, 0); act(q);
    const run2 = steps(40);
    const replay = JSON.stringify(run1) === JSON.stringify(run2);
    rows.push({ action: q, backToBefore: same, replayIdentical: replay });
    // carry on from the end of the replay
  }
  // deep: every action of the solution pushed with steps between them (up to 8), then all popped back: each pop gives the state before that action
  h.tick(1, n - 1); steps(30);
  const hs = []; let pushed = 0;
  for (const q of seq.slice(0, 8)) { hs.push(hashNow()); h.tick(60, 0); act(q); steps(25); pushed++; }
  for (let k = pushed - 1; k >= 0; k--) {
    h.Mod._ec_log_clear(); h.tick(61, 0); const t = h.Mod.UTF8ToString(h.Mod._ec_log_ptr(), h.Mod._ec_log_len()).split('\n').filter((x) => /^-?\d+$/.test(x));
    rows.push({ action: 'deep pop ' + (pushed - k), backToBefore: t[0] === '1' && t[1] === hs[k], replayIdentical: true });
  }
  return rows;
}
module.exports = { open, playChamber, levels, pieces, all, undoTest };

if (require.main === module) (async () => {
  const h = await open({ module: opt('--module') });
  const sel = has('--all') ? levels.map((l, i) => i + 1) : [opt('--level') ? +opt('--level') : levels.findIndex((l) => l.id === opt('--id')) + 1].filter((x) => x > 0);
  if (!sel.length) { console.error('say --level N, --id NAME or --all'); process.exit(2); }
  if (has('--undo')) { let nb = 0; for (const n of sel) { for (const r of undoTest(h, n)) { if (!r.backToBefore || !r.replayIdentical) nb++; console.log((r.backToBefore && r.replayIdentical ? 'ok   ' : 'FAIL ') + 'undo L' + n + ' ' + levels[n - 1].id + ' after action ' + r.action + ': state back ' + (r.backToBefore ? 'same' : 'DIFFERENT') + ', replay ' + (r.replayIdentical ? 'identical' : 'DIFFERENT')); } } console.log(nb ? 'undo: FAIL' : 'undo: PASS'); process.exit(nb ? 1 : 0); }
  let bad = 0;
  console.log('back end ' + (h.backend === 3 ? 'compiled' : 'interpreter'));
  for (const n of sel) {
    const L = levels[n - 1];
    const runs = [];
    if (opt('--seq')) runs.push(['seq', opt('--seq').split(',').map((q) => (/^\d+$/.test(q) ? +q : q))]);
    else { runs.push(['solution', L.solution]); if (has('--tries')) for (const t in L.tries || {}) runs.push(['try ' + t, L.tries[t]]); }
    for (const [name, seq] of runs) {
      const r = playChamber(h, n, seq, has('--draw'));
      const expectWin = name === 'solution' || name === 'seq';
      if (name === 'solution' && !r.won) bad++;
      if (has('--worst')) console.log('   worst steps (max tick, tick a, tick b, step, last action): ' + r.worst.map((w) => w.join('/')).join('  '));
      console.log((r.won ? 'WIN  ' : 'LOSS ') + ('L' + n + ' ' + L.id).padEnd(22) + name.padEnd(14) + ' time ' + String(r.steps).padStart(4) + ' steps  clay ' + r.clay + '  digs ' + r.digs + '  goals ' + r.goals.map((g) => g[0] + '/' + g[1]).join(' ') + '  tick units p50 ' + r.units.p50 + ' p99 ' + r.units.p99 + ' max ' + r.units.max);
    }
  }
  process.exit(bad ? 1 : 0);
})().catch((e) => { console.error(e.stack || e); process.exit(1); });
