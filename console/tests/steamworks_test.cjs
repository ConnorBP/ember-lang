'use strict';
// steamworks_test.cjs <repo root> <module.js> [--full] [--levels 1-17 | 3,5,9] [--proto FILE] [--cart FILE] [--solutions FILE] [--dump]
// STEAMWORKS played through the console ABI from node, driving the real bundled cart with real button masks.
// The instrumented copy renames '@on_tick fn tick()', calls it, then prints a state dump with tracen (see
// steamworks_bots/lib.cjs); the cart source is read from console/carts, so the module need not be rebuilt.
//
// Default (gate) mode, about two minutes. For every chamber:
//   idle seal      900 idle ticks from entry: no win, no goal progress, no new obsidian/steam/fire, nothing outside its home
//   counts         spouts / gates / goals in the running chamber equal the lv_spout / lv_gate / lv_basin+lv_turbine calls in
//                  that chamber's build_lvN() body (a silently dropped extra object is a bug)
//   menu path      title -> LEVEL SELECT -> chamber through real masks, entry tick under 600k units
//   A latch        A held on entry digs nothing
//   scripted win   seed 7 solution from the menu entry; stars saved in slot 2+N-1, the next chamber unlocked, other slots untouched
//   win N -> N+1   A on the win screen enters the next chamber (the last one: MASTER screen, then A starts the sandbox)
// plus the level-select pager (wraps, pages, row swap, locked chambers) and a legacy save (unlocked 10, stars[9] set) that
// must open chamber 11.
//
// --full adds the robustness sweep (8 seeds x 2 entry parities, waits jittered +-20 frames, 0-15 idle frames before every
// dig / clay / valve press and a 6-24 frame reaction after every until() that had to wait, plus a late start after 900 idle
// ticks: every run must win at the real 1,000,000-unit tick budget) and the stress case (every dirt cell dug and every gate
// opened at once, 1500 ticks), checks the unit ceilings (play 720k, stress 850k), and prints the star thresholds each chamber
// should carry in g_par3/g_par2/g_cpar3/g_cpar2: T3 = ceil60(1.5 W + 600), T2 = ceil60(3 W + 1200), C3 = max clay, C2 = C3 + 4
// (W = worst winning run in frames); for chambers 11-30 the row must equal the g_par tables in constants.ember (the test fails on a
// mismatch). Negative controls (solutions.bad) run with the sweep's lag and react, print their final goals and fail when they win or
// leave a starved goal at 90% or more of its target (see badRuns). Chamber 6's late-start run used to lose (spout ran dry while
// idle); the stall fixes made it win, so no late-start loss is tolerated any more (KNOWN_LATE_LOSS is empty).
const fs = require('fs');
const path = require('path');
const L = require('./steamworks_bots/lib.cjs');

const argv = process.argv.slice(2);
const flag = (n) => argv.indexOf(n) >= 0;
const opt = (n) => { const i = argv.indexOf(n); return i >= 0 ? argv[i + 1] : null; };
const pos = argv.filter((a, i) => !a.startsWith('--') && !['--levels', '--proto', '--cart', '--solutions'].includes(argv[i - 1]));
const root = path.resolve(pos[0] || path.join(__dirname, '..', '..'));
const modulePath = path.resolve(pos[1] || path.join(root, 'web/console/ember_console.js'));
const FULL = flag('--full');
const DUMP = flag('--dump');
const CTL = flag('--ctl');   // controls only: skip the menu run and the sweep (for iterating on solutions.bad)
const cartPath = opt('--cart') ? path.resolve(opt('--cart')) : path.join(root, 'console/carts/steamworks.ember');
const protoSrc = opt('--proto') ? fs.readFileSync(path.resolve(opt('--proto')), 'utf8') : null;
const SOL = Object.assign({}, require('./steamworks_bots/solutions.cjs'), opt('--solutions') ? require(path.resolve(opt('--solutions'))) : {});

const PLAY_CEIL = 720000, STRESS_CEIL = 850000, ENTRY_CEIL = 600000;
const SAVE_MAGIC = 1398036273;
const KNOWN_LATE_LOSS = {};   // chamber 6's late-start loss is gone (the stall fixes); a late-start loss now fails the sweep
const FLUID = (m) => m >= 10;
const BTN = L.BTN;

const parts = path.join(root, 'console/carts/steamworks');
const partText = fs.readdirSync(parts).filter((f) => f.endsWith('.ember')).map((f) => fs.readFileSync(path.join(parts, f), 'utf8')).join('\n');
const PAR = {};
for (const n of ['g_par3', 'g_par2', 'g_cpar3', 'g_cpar2']) PAR[n] = new RegExp('global ' + n + ': i64\\[\\d+\\] = \\[([^\\]]*)\\]').exec(partText)[1].split(',').map((x) => +x);
const NUM_LEVELS = +/const NUM_LEVELS: i64 = (\d+);/.exec(partText)[1];

function levelList() {
  const a = opt('--levels');
  if (!a) return Array.from({ length: NUM_LEVELS }, (_, i) => i + 1);
  const out = [];
  for (const t of a.split(',')) {
    const m = /^(\d+)-(\d+)$/.exec(t);
    if (m) for (let i = +m[1]; i <= +m[2]; i++) out.push(i); else out.push(t[0] === 'p' ? t : +t);
  }
  return out;
}

// number of lv_spout / lv_gate / goal calls inside build_lvN()
function expectedCounts(n) {
  const i = partText.indexOf('fn build_lv' + n + '() {');
  if (i < 0) return null;
  const j = partText.indexOf('\n}\n', i);
  const body = partText.slice(i, j);
  const cnt = (re) => (body.match(re) || []).length;
  return { spouts: cnt(/\blv_spout\(/g), gates: cnt(/\blv_gate\(/g), goals: cnt(/\blv_basin\(/g) + cnt(/\blv_turbine\(/g) };
}

const failures = [];
const check = (ok, what) => { if (!ok) { failures.push(what); console.log('  FAIL ' + what); } return ok; };

function homeMask(g) {
  const home = new Uint8Array(g.length), seen = new Uint8Array(g.length);
  for (let i = 0; i < g.length; i++) {
    if (!FLUID(g[i]) || seen[i]) continue;
    let x0 = 99, x1 = -1, y1 = -1; const st = [i]; seen[i] = 1;
    while (st.length) {
      const j = st.pop(); const x = j % L.GW, y = (j / L.GW) | 0;
      x0 = Math.min(x0, x); x1 = Math.max(x1, x); y1 = Math.max(y1, y);
      for (const d of [-1, 1, -L.GW, L.GW, -L.GW - 1, -L.GW + 1, L.GW - 1, L.GW + 1]) { const k = j + d; if (k >= 0 && k < g.length && !seen[k] && FLUID(g[k])) { seen[k] = 1; st.push(k); } }
    }
    for (let y = 0; y <= Math.min(L.GH - 1, y1 + 1); y++) for (let x = Math.max(0, x0 - 3); x <= Math.min(L.GW - 1, x1 + 3); x++) home[y * L.GW + x] = 1;
  }
  return home;
}
function enterAny(S, lv) { if (String(lv)[0] === 'p') return S.enterProto(parseInt(String(lv).slice(1), 10)); return S.enter(lv - 1); }

function idleCheck(S, src, lv, res) {
  S.boot(src, 7); S.tick(0); enterAny(S, lv);
  const g0 = S.grid(), c0 = L.counts(g0), home = homeMask(g0);
  res.counts = { spouts: S.s.spoutN, gates: S.s.gateN, goals: S.s.goalN, clay: S.s.clay, spans: S.s.spans };
  for (let i = 0; i < 900; i++) { const s = S.tick(0); if (s.mode !== 2 || s.winDelay > 0) { res.ok = false; res.notes.push('idle: mode ' + s.mode + ' winDelay ' + s.winDelay + ' at tick ' + i); break; } }
  const g1 = S.grid(), c1 = L.counts(g1);
  for (const gl of S.s.goals) if (gl.pct > 0 || gl.cur > 0) { res.ok = false; res.notes.push('idle: goal progress ' + JSON.stringify(gl)); }
  for (const m of [4, 13, 14]) if ((c1[m] || 0) !== (c0[m] || 0)) { res.ok = false; res.notes.push('idle: material ' + m + ' ' + (c0[m] || 0) + ' -> ' + (c1[m] || 0)); }
  const esc = [];
  for (let i = 0; i < g1.length; i++) if (FLUID(g1[i]) && !home[i]) esc.push((i % L.GW) + ',' + ((i / L.GW) | 0));
  if (esc.length) { res.ok = false; res.notes.push('idle: ' + esc.length + ' fluid cells left home, e.g. ' + esc.slice(0, 6).join(' ')); }
  // as-built vs idle grid: the home box is generous (3 columns), so also count every cell that changed at all.
  // Chambers 11+ must be perfectly still (a finite spout may add or move one cell).
  let changed = 0; for (let i = 0; i < g0.length; i++) if (g0[i] !== g1[i]) changed++;
  res.idleDiff = changed;
  if (typeof lv === 'number' && lv >= 11 && changed > 4) { res.ok = false; res.notes.push('idle: ' + changed + ' cells differ from the as-built grid (a slump or a free spout filling its vat)'); }
  res.idleUnits = S.maxUnits;
  let fl = 0; for (let i = 0; i < g0.length; i++) if (FLUID(g0[i])) fl++;
  res.fluid = fl;
}

function runSolution(S, src, lv, seed, parity, jitter, lateIdle) {
  S.boot(src, seed); S.tick(0);
  for (let i = 0; i < parity; i++) S.tick(0);
  enterAny(S, lv);
  for (let i = 0; i < lateIdle; i++) S.tick(0);
  const p = new L.Player(S, { jitter, jitterSeed: seed * 7 + parity, lag: jitter ? 15 : 0, react: jitter ? [6, 24] : null });
  SOL[lv](p, S);
  if (!p.won) p.untilWin(6000);
  const r = { won: p.won, t: p.wonAt, clay: S.s.clayUsed, units: S.maxUnits, goals: S.s.goals, seed, parity, lateIdle };
  if (!p.won && DUMP) { console.log('lost seed ' + seed + ' parity ' + parity + ' late ' + lateIdle); console.log(L.ascii(S.grid(), S.s.cx, S.s.cy)); }
  if (p.won) { let k = 0; while (S.s.mode === 2 && k++ < 120) S.tick(0); r.mode = S.s.mode; }
  return r;
}

// negative controls: each wrong play in solutions.bad[lv] must fail to win on every seed and entry parity
// (a control that wins on one timeline is a second, flaky solution, not a wrong play). They run like the sweep: input lag 0-15,
// a 6-24 frame reaction after every until() that had to wait, waits jittered +-20 and the same jitterSeed (seed*7+parity).
// An entry is a function, or {play, starve: [goal indices]}. Near-miss rule: besides not winning, the goals a control is meant to
// starve must end below 90% of their target (starve defaults to every goal of a one-goal chamber, and for a multi-goal chamber to
// "not every goal at 90%"; {max: 75} sets a different bar for one control, {known: 'why'} waives a queued near-miss but never a win). Each control prints its worst final goals, e.g. 'ctl 3 [28/48 0/12] t=1500'.
const NEAR = 90;
const CTL_PAR = { 30: [0, 1, 2, 3] };  // chamber 30's timing-sensitive controls (late, earlyB) run on 4 entry parities
function badRuns(S, src, lv, res) {
  const list = (SOL.bad && SOL.bad[lv]) || [];
  const pars = CTL_PAR[lv] || [0, 1];
  list.forEach((entry, k) => {
    const fn = typeof entry === 'function' ? entry : entry.play;
    const starve = (typeof entry === 'function' ? null : entry.starve) || (SOL.starve && SOL.starve[lv] && SOL.starve[lv][k]) || null;   // per-chamber table in solutions.cjs, or the entry's own list
    const bar = (typeof entry === 'function' ? 0 : entry.max) || NEAR;   // {max: pct} tightens the bar for one control
    const worst = [];   // per goal: highest pct seen across runs
    const known = typeof entry === 'function' ? null : entry.known;   // {known: 'why'}: a queued near-miss (TODO.md) is reported, not failed; a win still fails
    let tEnd = 0, fail = null, tgts = [], won = false;
    const wide = typeof entry !== 'function' && entry.wide;   // {wide: true}: 8 seeds x 4 entry parities for a control whose margin is thin
    for (const seed of (wide ? [7, 1, 3, 5, 2, 4, 6, 8] : [7, 1, 3, 5])) for (const par of (wide ? [0, 1, 2, 3] : pars)) {
      S.boot(src, seed); S.tick(0);
      for (let i = 0; i < par; i++) S.tick(0);
      enterAny(S, lv);
      const p = new L.Player(S, { jitter: 20, jitterSeed: seed * 7 + par, lag: 15, react: [6, 24] });
      fn(p, S);
      const gs = S.s.goals;
      tEnd = Math.max(tEnd, S.s.t);
      gs.forEach((g, i) => { worst[i] = Math.max(worst[i] || 0, g.cur); tgts[i] = g.tgt; });
      if (p.won) won = true;
      if (p.won && !fail) { fail = 'won on seed ' + seed + ' parity ' + par + ' (t ' + p.wonAt + '): the wrong play clears the chamber'; continue; }
      if (fail) continue;
      const near = (i) => gs[i].tgt > 0 && gs[i].cur * 100 >= bar * gs[i].tgt;
      const idx = starve || (gs.length > 1 ? null : [0]);
      const bad = idx ? idx.filter(near) : (gs.every((g, i) => near(i)) ? [0] : []);
      if (bad.length) fail = 'goal ' + bad.join(',') + ' reached ' + bad.map((i) => gs[i].cur + '/' + gs[i].tgt).join(' ') + ' (>= ' + bar + '%) on seed ' + seed + ' parity ' + par;
    }
    console.log('  ctl ' + (k + 1) + ' [' + worst.map((w, i) => w + '/' + tgts[i]).join(' ') + '] t=' + tEnd + (fail ? ' NEAR/WON' : ''));
    if (fail && known && !won) { res.notes.push('known near-miss, control ' + (k + 1) + ': ' + known); }
    else if (fail) { res.ok = false; res.notes.push('negative control ' + (k + 1) + ' ' + fail); }
  });
  res.bad = list.length;
}

function sweep(S, src, lv, res) {
  const runs = [];
  for (const seed of [1, 2, 3, 4, 5, 6, 7, 8]) for (const par of [0, 1]) runs.push(runSolution(S, src, lv, seed, par, 20, 0));
  const late = runSolution(S, src, lv, 9, 0, 0, 900);
  const all = runs.concat([late]);
  const lost = all.filter((r) => !r.won);
  const known = KNOWN_LATE_LOSS[lv];
  const unexpected = lost.filter((r) => !(known && r.lateIdle > 0));
  if (unexpected.length) { res.ok = false; res.notes.push(unexpected.length + '/' + all.length + ' runs lost, e.g. seed ' + unexpected[0].seed + ' late ' + unexpected[0].lateIdle + ' goals ' + JSON.stringify(unexpected[0].goals)); }
  if (lost.length && !unexpected.length) res.notes.push('known: late-start run lost (' + known + ')');
  const won = runs.filter((r) => r.won);
  res.wins = all.length - lost.length; res.total = all.length;
  if (won.length) {
    res.best = Math.min(...won.map((r) => r.t)); res.worst = Math.max(...won.map((r) => r.t));
    res.clay = Math.max(...all.filter((r) => r.won).map((r) => r.clay));
  }
  res.units = Math.max(...all.map((r) => r.units));
  S.boot(src, 3); S.tick(0); enterAny(S, lv); S.stressAll();
  S.maxUnits = 0;
  for (let i = 0; i < 1500; i++) S.tick(0);
  res.stress = S.maxUnits;
  if (res.units > PLAY_CEIL) { res.ok = false; res.notes.push('play units over ' + PLAY_CEIL); }
  if (res.stress > STRESS_CEIL) { res.ok = false; res.notes.push('stress units over ' + STRESS_CEIL); }
  const c60 = (v) => Math.ceil(v / 60) * 60;
  res.pars = { T3: c60(1.5 * res.worst + 600), T2: c60(3 * res.worst + 1200), C3: res.clay, C2: res.clay + 4 };
  if (typeof lv === 'number' && lv >= 11) {
    const want = [PAR.g_par3[lv - 1], PAR.g_par2[lv - 1], PAR.g_cpar3[lv - 1], PAR.g_cpar2[lv - 1]], got = [res.pars.T3, res.pars.T2, res.pars.C3, res.pars.C2];
    if (want.join() !== got.join()) { res.ok = false; res.notes.push('par table row ' + want.join('/') + ' differs from the sweep thresholds ' + got.join('/') + ' (T3/T2/C3/C2)'); }
  }
}

// ---- real-menu helpers ----
function bootSaved(S, src, unlocked, stars) {
  S.clearSaves();
  S.setSlot(0, SAVE_MAGIC); S.setSlot(1, unlocked);
  for (const [i, v] of Object.entries(stars || {})) S.setSlot(2 + +i, v);
  S.boot(src, 1, true);
  S.tick(0); S.tick(0);
}
const press = (S, m) => { S.tick(m); return S.tick(0); };
function toSelect(S) { press(S, BTN.D); press(S, BTN.A); return S.s; }
function pagerTo(S, target) {
  let guard = 0;
  while (S.s.sel !== target && guard++ < 80) press(S, BTN.R);
  return S.s.sel === target;
}
// title -> LEVEL SELECT -> chamber (0-based) -> A; returns the units of the entry tick
function menuEnter(S, src, lv0, unlocked, stars) {
  bootSaved(S, src, unlocked, stars);
  toSelect(S);
  if (S.s.mode !== 1) throw new Error('did not reach LEVEL SELECT, mode ' + S.s.mode);
  pagerTo(S, lv0);
  S.tick(BTN.A);
  const u = S.M._ec_stat(1);
  S.maxUnits = 0;
  return u;
}

function menuChecks(S, src) {
  console.log('-- level select pager');
  bootSaved(S, src, NUM_LEVELS);
  check(S.s.mode === 0 && S.s.unlocked === NUM_LEVELS, 'fresh boot is the title with ' + NUM_LEVELS + ' unlocked');
  toSelect(S);
  check(S.s.mode === 1 && S.s.sel === NUM_LEVELS - 1, 'LEVEL SELECT opens on the newest chamber (sel ' + S.s.sel + ')');
  press(S, BTN.R); check(S.s.sel === 0, 'RIGHT past the last chamber wraps to the first');
  press(S, BTN.L); check(S.s.sel === NUM_LEVELS - 1, 'LEFT before the first chamber wraps to the last');
  pagerTo(S, 0);
  for (let i = 0; i < 9; i++) press(S, BTN.R);
  check(S.s.sel === 9, 'RIGHT x9 reaches chamber 10');
  press(S, BTN.R); check(S.s.sel === 10, 'RIGHT crosses to page 2 (chamber 11)');
  press(S, BTN.U); check(S.s.sel === Math.min(15, NUM_LEVELS - 1), 'UP swaps rows on page 2 (sel ' + S.s.sel + ')');
  press(S, BTN.D); check(S.s.sel === 10, 'DOWN swaps back');
  press(S, BTN.L); press(S, BTN.L); check(S.s.sel === 8, 'LEFT crosses back to page 1');
  press(S, BTN.SELECT); check(S.s.sel === 18, 'SELECT flips to the next page, same slot (sel ' + S.s.sel + ')');
  if (NUM_LEVELS >= 30) { press(S, BTN.SELECT); check(S.s.sel === 28, 'SELECT flips to page 3'); press(S, BTN.SELECT); check(S.s.sel === 8, 'SELECT wraps from the last page to the first'); }
  pagerTo(S, 8);
  if (NUM_LEVELS > 20) { pagerTo(S, 19); press(S, BTN.R); check(S.s.sel === 20, 'RIGHT crosses to page 3 (chamber 21)'); }
  if (NUM_LEVELS >= 30) {
    check(pagerTo(S, 29) && S.s.sel === 29, 'chamber 30 is reachable on page 3');
    press(S, BTN.R); check(S.s.sel === 0, 'RIGHT from chamber 30 wraps to chamber 1');
    press(S, BTN.L); check(S.s.sel === 29, 'LEFT from chamber 1 wraps to chamber 30');
    press(S, BTN.U); check(S.s.sel === 24, 'UP from chamber 30 swaps rows inside page 3 (sel ' + S.s.sel + ')');
    press(S, BTN.D); check(S.s.sel === 29, 'DOWN swaps back to chamber 30');
  }
  if (NUM_LEVELS > 10) {
    const last = NUM_LEVELS - 1, alt = Math.floor(last / 10) * 10 + ((last % 10) + 5) % 10;
    pagerTo(S, last); press(S, BTN.U);
    check(S.s.sel === (alt < NUM_LEVELS ? alt : last), 'UP from the last chamber stays inside the list (sel ' + S.s.sel + ')');
  }
  // a locked chamber does not start
  bootSaved(S, src, 1); toSelect(S); press(S, BTN.R); S.tick(BTN.A); S.tick(0);
  check(S.s.mode === 1 && S.s.sel === 1, 'a locked chamber does not start');
  // B returns to the title
  press(S, BTN.B); check(S.s.mode === 0, 'B on LEVEL SELECT returns to the title');
  console.log('-- legacy save');
  const st = {}; for (let i = 0; i < 9; i++) st[i] = 3; st[9] = 2;
  bootSaved(S, src, 10, st);
  check(S.s.unlocked === 11, 'a save with chambers 1-10 cleared (unlocked 10, stars[10] > 0) opens chamber 11 (unlocked ' + S.s.unlocked + ')');
  let same = S.slot(1) === 10 && S.slot(0) === SAVE_MAGIC;
  for (let i = 0; i < 10; i++) same = same && S.slot(2 + i) === st[i];
  for (let i = 12; i < 58; i++) same = same && S.slot(i) === 0;
  check(same, 'loading a legacy save rewrites nothing');
  bootSaved(S, src, 3, { 0: 3, 1: 1 });
  check(S.s.unlocked === 3, 'a partly cleared save keeps its unlocked count');
  // a fully cleared save: every chamber at three stars (title shows STARS 90/90; total_stars is traced from the cart)
  const full = {}; for (let i = 0; i < NUM_LEVELS; i++) full[i] = 3;
  bootSaved(S, src, NUM_LEVELS, full);
  check(S.s.stars === NUM_LEVELS * 3, 'a save with every chamber at 3 stars totals ' + NUM_LEVELS * 3 + ' (got ' + S.s.stars + ')');
  check(S.s.unlocked === NUM_LEVELS, 'a fully cleared save keeps all ' + NUM_LEVELS + ' chambers unlocked');
}

// the real-menu play-through of one chamber: entry cost, A latch, scripted win, saves, then the win screen
function menuPlay(S, src, lv, res) {
  const stars = {}; for (let i = 0; i < lv - 1; i++) stars[i] = 1;
  const u = menuEnter(S, src, lv - 1, lv, stars);
  res.entry = u;
  if (u > ENTRY_CEIL) { res.ok = false; res.notes.push('entry tick ' + u + ' over ' + ENTRY_CEIL); }
  if (S.s.mode !== 2 || S.s.lv !== lv - 1) { res.ok = false; res.notes.push('menu entry landed in mode ' + S.s.mode + ' lv ' + S.s.lv); return; }
  // A still held from the menu press must not dig or place anything (the release latch)
  const d0 = L.counts(S.tick(BTN.A, true).grid);
  for (let i = 0; i < 8; i++) S.tick(BTN.A);
  const d1 = L.counts(S.tick(BTN.A, true).grid);
  if ((d0[2] || 0) !== (d1[2] || 0) || S.s.clayUsed !== 0) { res.ok = false; res.notes.push('A held on entry dug or placed something'); }
  S.tick(0);
  const p = new L.Player(S, { jitter: 0, jitterSeed: 7 });
  SOL[lv](p, S);
  if (!p.won) p.untilWin(6000);
  if (!p.won) { res.ok = false; res.notes.push('menu run did not win'); return; }
  let k = 0; while (S.s.mode === 2 && k++ < 120) S.tick(0);
  const last = lv === NUM_LEVELS;
  if (S.s.mode !== (last ? 5 : 3)) { res.ok = false; res.notes.push('win screen mode ' + S.s.mode + ' (want ' + (last ? 5 : 3) + ')'); return; }
  // chambers 11-30 carry par tables derived from the sweep's worst run, so the seed-7 scripted solution must earn all 3 stars
  const wantStars = lv >= 11 ? [3, 3] : [1, 3];
  if (S.slot(2 + lv - 1) < wantStars[0] || S.slot(2 + lv - 1) > wantStars[1]) { res.ok = false; res.notes.push('stars slot ' + (2 + lv - 1) + ' = ' + S.slot(2 + lv - 1) + ', want ' + wantStars.join('..')); }
  res.stars = S.slot(2 + lv - 1);
  const wantUnlock = last ? NUM_LEVELS : lv + 1;
  if (S.slot(1) !== wantUnlock) { res.ok = false; res.notes.push('unlocked slot ' + S.slot(1) + ' (want ' + wantUnlock + ')'); }
  let others = S.slot(0) === SAVE_MAGIC;
  for (let i = 0; i < lv - 1; i++) others = others && S.slot(2 + i) === 1;
  for (let i = lv; i < 58; i++) others = others && S.slot(2 + i) === 0;
  if (!others) { res.ok = false; res.notes.push('another save slot was touched'); }
  // win screen: wait out the lockout, A moves on
  for (let i = 0; i < 25; i++) S.tick(0);
  press(S, BTN.A);
  if (last) { if (S.s.mode !== 4) { res.ok = false; res.notes.push('A on the MASTER screen did not start the sandbox (mode ' + S.s.mode + ')'); } }
  else if (S.s.mode !== 2 || S.s.lv !== lv || S.s.clayUsed !== 0) { res.ok = false; res.notes.push('A on the win screen did not enter chamber ' + (lv + 1) + ' (mode ' + S.s.mode + ' lv ' + S.s.lv + ')'); }
}

(async () => {
  const cart = fs.readFileSync(cartPath, 'utf8');
  const src = L.instrument(cart, protoSrc);
  const S = await L.open(modulePath);
  const levels = levelList();
  let bad = 0;
  const rows = [];
  for (const lv of levels) {
    const res = { lv, ok: true, notes: [] };
    try {
      idleCheck(S, src, lv, res);
      if (!SOL[lv]) { res.ok = false; res.notes.push('no solution'); }
      else {
        if (typeof lv === 'number') {
          const exp = expectedCounts(lv);
          if (exp && (exp.spouts !== res.counts.spouts || exp.gates !== res.counts.gates || exp.goals !== res.counts.goals)) {
            res.ok = false; res.notes.push('object counts ' + JSON.stringify(res.counts) + ' differ from the build function ' + JSON.stringify(exp));
          }
          if (res.fluid > 380) { res.ok = false; res.notes.push('initial fluid ' + res.fluid + ' over 380'); }
          if (!CTL) menuPlay(S, src, lv, res);
        }
        if (CTL) badRuns(S, src, lv, res);
        else if (FULL) { sweep(S, src, lv, res); badRuns(S, src, lv, res); }
      }
    } catch (e) { res.ok = false; res.notes.push('exception ' + e.message); }
    if (!res.ok) { bad++; failures.push('L' + lv + ': ' + res.notes.join(' | ')); }
    const f = FULL && res.pars ? ' wins ' + res.wins + '/' + res.total + ' frames ' + res.best + '..' + res.worst + ' clay ' + res.clay + ' play ' + res.units + ' stress ' + res.stress + ' bad ' + res.bad : '';
    console.log((res.ok ? 'OK  ' : 'BAD ') + 'L' + lv + ' ' + JSON.stringify(res.counts) + ' fluid ' + res.fluid + ' stars ' + res.stars + ' entry ' + res.entry + ' idle ' + res.idleUnits + f + (res.notes.length ? ' :: ' + res.notes.join(' | ') : ''));
    if (FULL && res.pars) rows.push('L' + lv + ' T3 ' + res.pars.T3 + ' T2 ' + res.pars.T2 + ' C3 ' + res.pars.C3 + ' C2 ' + res.pars.C2);
  }
  if (rows.length) { console.log('-- star thresholds (g_par3 g_par2 g_cpar3 g_cpar2)'); for (const r of rows) console.log(r); }
  if (!opt('--levels') || levels.length === NUM_LEVELS) menuChecks(S, src);
  if (failures.length) { console.log('steamworks_test: FAIL (' + failures.length + ')'); process.exit(1); }
  console.log('steamworks_test: PASS');
})().catch((e) => { console.error(e); process.exit(2); });
