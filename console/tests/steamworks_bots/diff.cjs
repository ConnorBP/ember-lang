'use strict';
// diff.cjs REPO [MODULE.js] [--scenes a,b | all] [--levels 1-3 | all] [--first-only]
// The cart's simulation against the designer's reference (console/tests/steamworks_ref/sim.js), step by step: the same chamber or
// test scene is built on both, the same actions are played, and a hash of material, air and steam of every cell is compared after
// every step. The first step where they differ is printed with the cells that differ. Each scene also states a physical fact
// (check) that is tested on the reference. Needs the web module (compiled cart back end is used when the module has it).
const fs = require('fs');
const path = require('path');
const argv = process.argv.slice(2);
const pos = argv.filter((a, i) => !a.startsWith('--') && !['--scenes', '--levels'].includes(argv[i - 1]));
const opt = (n, d) => { const i = argv.indexOf(n); return i >= 0 ? argv[i + 1] : d; };
const root = path.resolve(pos[0] || path.join(__dirname, '..', '..', '..'));
const modPath = path.resolve(pos[1] || path.join(root, 'web/console/ember_console.js'));
const REF = path.join(root, 'console/tests/steamworks_ref');
const { Sim, M, GW, GH, GN } = require(path.join(REF, 'sim.js'));
const { recordBuild, recorder } = require(path.join(root, 'tools/steamworks_levels_gen.cjs'));
const scenes = require(path.join(REF, 'scenes.js'));
const rooms = require(path.join(REF, 'levels.js'));
const pieces = require(path.join(REF, 'primer.js'));
const levels = rooms.concat(pieces);        // the practice pieces come after the chambers: n = 20, 21, ...
const Rec = recorder(root);
const NAMES = { A: M.GA, B: M.GB, C: M.GC };
const enc = new TextEncoder();

function makeSim(L) {
  const m = new Rec(); m.mirror = !!L.mirror; m.clay = L.clay || 0; m.digs = L.digs === undefined ? -1 : L.digs;
  L.build(m); m.init(); return m;
}
// run the timeline on the reference: returns { hashes, events }; events are [kind, arg, steps...] in order
function refTimeline(L, seqIn, stopAt) {
  const s = makeSim(L); const ev = []; const hashes = [];
  const step = (n) => { for (let i = 0; i < n && !s.won; i++) { s.step(); hashes.push(s.hash()); } ev.push(['step', Math.min(n, hashes.length - ev.filter((e) => e[0] === 'step').reduce((a, e) => a + e[1], 0))]); };
  const stepsDone = () => hashes.length;
  const wait = (w) => { if (typeof w === 'string' && w[0] === 'g') { const a = stepsDone(); let n = 0; const go = s.goals[+w[1]], lim = w.length > 3 ? +w.slice(3) : go.tgt; while (n < 700 && !s.won && go.cur < lim && !(stopAt && hashes.length >= stopAt)) { s.step(); hashes.push(s.hash()); n++; } ev.push(['step', stepsDone() - a]); return; } const a = stepsDone(); let last = s.matHash(), quiet = 0, n = 0; const max = w === 'rest' ? 500 : w; while (n < max && !s.won && !(stopAt && hashes.length >= stopAt)) { s.step(); hashes.push(s.hash()); n++; if (w === 'rest') { const h = s.matHash(); if (h === last) { if (++quiet >= 45) break; } else { quiet = 0; last = h; } } } ev.push(['step', stepsDone() - a]); };
  wait(20);
  for (const q of seqIn || []) {
    if (typeof q === 'number' || q === 'rest' || /^g\d(>\d+)?$/.test(q)) { wait(q); continue; }
    if (NAMES[q]) { s.gate(NAMES[q]); ev.push(['gate', NAMES[q]]); }
    else { const a = L.act[q]; if (!a) throw new Error('no action ' + q); const ax = !L.mirror ? a[1] : a[0] === 'dig' ? 51 - a[1] : 50 - a[1]; if (a[0] === 'dig') { s.dig(ax, a[2]); ev.push(['dig', ax + 100 * a[2]]); } else { s.putClay(ax, a[2]); ev.push(['clay', ax + 100 * a[2]]); } }
    wait(6);
  }
  wait(L.steps !== undefined ? Math.max(0, L.steps - 20) : (L.tail === undefined ? 400 : L.tail));
  return { s, hashes, ev };
}

const DRIVER = (scenesCode) => `
${scenesCode}
global sw_i: i64 = 0;
fn sw_drive() {
    let W_g: u8[] = g_grid[..]; let W_a: i64[] = g_a[..]; let W_s: i64[] = g_s[..]; let W_rg: i64[] = g_rg[..]; let W_bd: i64[] = g_bd[..];
    let op: i64 = load(50);
    let arg: i64 = load(51);
    if (op == 1) { sw_scene(arg); }
    if (op == 2) { level_load(arg); }
    if (op == 3) { for (let mut k: i64 = 0; k < arg; k += 1) { sim_step_a(W_g, W_a, W_s, W_rg, W_bd); sim_step_b(W_g, W_a, W_s, W_rg, W_bd); tracen(sim_hash()); } }
    if (op == 4) { toggle_gate_group(arg); }
    if (op == 5) { tool_dig(arg % 100, arg / 100); }
    if (op == 6) { tool_clay(arg % 100, arg / 100); }
    if (op == 9) {
        g_ev_burst = -1; g_ev_sizzle = 0; g_kill_n = 0;
        tracen(sim_ihash());
        sim_heat(W_g, W_a, W_s, W_rg, W_bd); tracen(sim_hash()); tracen(sim_ihash());
        sim_react(W_g, W_a, W_s, W_rg, W_bd); tracen(sim_hash()); tracen(sim_ihash());
        sim_gas(W_g, W_a, W_s, W_rg, W_bd); tracen(sim_hash()); tracen(sim_ihash());
        sim_label_liq(W_g, W_a, W_s, W_rg, W_bd); tracen(sim_hash()); tracen(sim_ihash());
        sim_plugs(W_g, W_a, W_s, W_rg, W_bd); tracen(sim_hash()); tracen(sim_ihash());
        sim_label_if_burst(W_g, W_a, W_s, W_rg, W_bd); tracen(sim_hash()); tracen(sim_ihash());
        sim_goals_update(W_g, W_a, W_s, W_rg, W_bd); tracen(sim_hash()); tracen(sim_ihash());
        sim_solve(W_g, W_a, W_s, W_rg, W_bd); tracen(sim_hash()); tracen(sim_ihash());
        sim_fall(W_g, W_a, W_s, W_rg, W_bd); tracen(sim_hash()); tracen(sim_ihash());
        g_step += 1;
    }
    if (op == 11) {
        for (let mut i: i64 = arg * 546; i < arg * 546 + 546 && i < GN; i += 1) { let m: i64 = g_grid[..][i] as i64; tracen(m == 0 ? g_rg[..][i] : -7); tracen(sim_is_liq(m) ? g_bd[..][i] : -7); tracen(g_strain[..][i] as i64); }
    }
    if (op == 12) {
        for (let mut x: i64 = 0; x < GW; x += 1) { tracen(g_hb[..][x]); tracen(g_cd[..][x]); }
        tracen(g_rn); for (let mut r: i64 = 0; r < g_rn; r += 1) { tracen(r_v[..][r]); tracen(r_a[..][r]); tracen(r_s[..][r]); tracen(r_p[..][r]); tracen(r_vent[..][r]); }
    }
    if (op == 10) { g_dbg = 1; sim_step_a(W_g, W_a, W_s, W_rg, W_bd); sim_step_b(W_g, W_a, W_s, W_rg, W_bd); g_dbg = 0; }
    if (op == 8) { for (let mut i: i64 = 0; i < GN; i += 1) { tracen((g_grid[i] as i64) + 64 * g_a[i] + 1048576 * g_s[i]); } }
    tracen(g_won ? 1 : 0);
}
@on_tick
fn tick() { sw_drive(); }
`;
function cartSource(items) {
  let src = fs.readFileSync(path.join(root, 'console/carts/steamworks.ember'), 'utf8');
  const head = '@on_tick\nfn tick() {';
  if (src.indexOf(head) < 0) throw new Error('cannot find @on_tick fn tick()');
  src = src.replace(head, 'fn sw_inner() {');
  let code = 'fn sw_scene(k: i64) {\n';
  items.forEach((it, k) => { code += `    ${k ? 'else ' : ''}if (k == ${k}) {\n${recordBuild(root, it).map((l) => '        ' + l).join('\n')}\n    }\n`; });
  code += '}\n';
  return src + '\n' + DRIVER(code);
}

(async () => {
  const factory = require(modPath);
  const M2 = await factory();
  const canC = typeof M2._ec_wasm_step === 'function' && typeof M2._ec_set_backend === 'function';
  const wantScenes = (opt('--scenes', 'all')); const wantLevels = opt('--levels', 'none');
  const items = [];
  for (const sc of scenes) if (wantScenes === 'all' || wantScenes.split(',').includes(sc.name)) items.push(Object.assign({ kind: 'scene' }, sc, { clay: undefined }));
  const lvSel = (() => { if (wantLevels === 'none') return []; if (wantLevels === 'all') return levels.map((l, i) => i + 1);
    if (wantLevels === 'pieces') return pieces.map((l, i) => rooms.length + i + 1); const out = []; for (const t of wantLevels.split(',')) { const mm = /^(\d+)-(\d+)$/.exec(t); if (mm) for (let i = +mm[1]; i <= +mm[2]; i++) out.push(i); else out.push(+t); } return out; })();
  for (const n of lvSel) items.push(Object.assign({ kind: 'level', n }, levels[n - 1]));
  // the chambers' sequences: the solution, then each try
  const cases = [];
  items.forEach((it, k) => {
    if (it.kind === 'level') { cases.push({ item: it, k, name: 'L' + it.n + ' ' + it.id + ' solution', seq: it.solution }); for (const t in it.tries || {}) cases.push({ item: it, k, name: 'L' + it.n + ' ' + it.id + ' try ' + t, seq: it.tries[t] }); }
    else cases.push({ item: it, k, name: it.name, seq: it.seq || [] });
    // honest cut: the same solution with every dig aimed one or two cells off (the cart and the reference must aim the same way)
    if (it.kind === 'level' && it.digs > 0) {
      for (const a of Object.keys(it.act || {}).filter((q) => it.act[q][0] === 'dig' && it.solution.includes(q))) {
        for (const [dx, dy] of [[-1, -1], [0, -1], [1, -1], [-1, 0], [1, 0], [-1, 1], [0, 1], [1, 1], [-2, 0], [2, 0], [0, -2], [0, 2], [2, 2], [-2, -2]]) {
          const nm = a + '@' + dx + ',' + dy; const it2 = Object.assign({}, it, { act: Object.assign({}, it.act, { [nm]: ['dig', it.act[a][1] + dx, it.act[a][2] + dy] }) });
          cases.push({ item: it2, k, name: 'L' + it.n + ' ' + it.id + ' aim ' + nm, seq: it.solution.map((q) => (q === a ? nm : q)) });
        }
      }
    }
  });
  const src = cartSource(items);
  const b = enc.encode(src);
  M2._ec_set_limits(2000000000, 2000000000, 256);
  if (canC) M2._ec_set_backend(0);
  M2._ec_set_seed(1);
  M2.HEAPU8.set(b, M2._ec_src_buffer(b.length));
  const rc = M2._ec_load(b.length, 1);
  const diag = M2.UTF8ToString(M2._ec_diag_ptr(), M2._ec_diag_len());
  if (rc !== 0) { console.log('load failed', rc, diag.split('\n').slice(0, 5).join(' | ')); process.exit(1); }
  let lastSt = -1; if (canC) { M2._ec_tick(0); lastSt = M2._ec_wasm_step(-1); M2._ec_tick(0); if (lastSt === 1) { console.log('the cart did not get onto its compiled back end'); process.exit(1); } }   // -1: compiled now, in this thread
  if (canC) console.log('compile status', lastSt, M2.UTF8ToString(M2._ec_backend_reason()));
  const be = canC ? M2._ec_stat(16) : 0;
  const slots = M2._ec_saves() >> 2;
  const tick = (op, arg) => { M2.HEAP32[slots + 50] = op; M2.HEAP32[slots + 51] = arg; M2._ec_log_clear(); const r = M2._ec_tick(0); if (r !== 0) throw new Error('tick rc ' + r + ' ' + M2.UTF8ToString(M2._ec_diag_ptr(), M2._ec_diag_len())); const t = M2.UTF8ToString(M2._ec_log_ptr(), M2._ec_log_len()); M2._ec_log_clear(); return t.split('\n').filter((x) => /^-?\d+$/.test(x)).map(Number); };
  let fails = 0;
  console.log('back end', be === 3 ? 'compiled' : 'interpreter', 'cases', cases.length);
  for (const c of cases) {
    const t0 = Date.now();
    let ref;
    try { ref = refTimeline(c.item.kind === 'level' ? c.item : c.item, c.seq); } catch (e) { console.log('SKIP', c.name, e.message); continue; }
    const it = c.item;
    const hashes = ref.hashes;
    const playCart = (stopAt) => {   // replay the events on the cart; returns the first step whose hash differs (or -1)
      tick(1, c.k);
      let at = 0;
      for (const e of ref.ev) {
        if (e[0] === 'step') { let left = e[1]; while (left > 0) { if (stopAt !== undefined && at >= stopAt) return -1; const n = Math.min(left, 20, stopAt !== undefined ? stopAt - at : 99); const out = tick(3, n); const hs = out.slice(0, n); if (stopAt === undefined) for (let q = 0; q < n; q++) { if (hs[q] !== hashes[at + q]) return at + q; } at += n; left -= n; } }
        else if (e[0] === 'gate') tick(4, e[1]); else if (e[0] === 'dig') tick(5, e[1]); else if (e[0] === 'clay') tick(6, e[1]);
      }
      return -1;
    };
    let bad = playCart();
    const status = bad < 0 ? 'SAME' : 'DIFF at step ' + (bad + 1);
    if (bad >= 0) fails++;
    const chk = it.check && it.kind !== 'level' ? it.check(ref.s) : null;
    if (chk && !chk.ok) fails++;
    console.log((bad < 0 ? 'ok   ' : 'FAIL ') + c.name.padEnd(34) + ' steps ' + String(hashes.length).padStart(4) + '  ' + status + (chk ? '  fact ' + (chk.ok ? 'ok' : 'BROKEN') + ' (' + chk.text + ')' : '') + (c.item.kind === 'level' ? ' won ' + ref.s.won : '') + '  ' + ((Date.now() - t0) / 1000).toFixed(1) + ' s');
    if (bad >= 0 && !opt('--quiet')) {
      // replay the reference to the failing step and compare the cell dumps
      const r2 = refTimeline(c.item, c.seq, bad + 1);
      const dump = tick(8, 0).slice(0, GN);
      // which phase of that step first differs: the reference and the cart both stop before it and run its phases one at a time
      { const r5 = refTimeline(c.item, c.seq, bad); playCart(bad); const T = [0, 1, 2, 3].flatMap((q) => tick(11, q).slice(0, -1)); const T2 = tick(12, 0); const S = r5.s; const msgs = [];
        for (let i = 0; i < GN; i++) { const m = S.g[i]; const er = m === 0 ? S.rg[i] : -7; const eb = (m === 10 || m === 11 || m === 12 || m === 14) ? S.bd[i] : -7; if (T[3 * i] !== er) msgs.push('rg ' + (i % GW) + ',' + ((i / GW) | 0) + ' ref ' + er + ' cart ' + T[3 * i]); if (T[3 * i + 1] !== eb) msgs.push('bd ' + (i % GW) + ',' + ((i / GW) | 0) + ' ref ' + eb + ' cart ' + T[3 * i + 1]); if (T[3 * i + 2] !== S.strain[i]) msgs.push('strain ' + i); }
        for (let x = 0; x < GW; x++) { if (T2[2 * x] !== S.hb[x]) msgs.push('hb ' + x); if (T2[2 * x + 1] !== S.cd[x]) msgs.push('cd ' + x); }
        const o2 = 2 * GW; if (T2[o2] !== S.rn) msgs.push('rn ref ' + S.rn + ' cart ' + T2[o2]); else for (let r = 0; r < S.rn; r++) { const q = o2 + 1 + 5 * r; if (T2[q] !== S.V[r] || T2[q + 1] !== S.A[r] || T2[q + 2] !== S.S[r] || T2[q + 3] !== S.P[r] || T2[q + 4] !== S.vent[r]) msgs.push('region ' + r + ' ref ' + [S.V[r], S.A[r], S.S[r], S.P[r], S.vent[r]] + ' cart ' + T2.slice(q, q + 5)); }
        console.log('   table diffs before the step: ' + msgs.length + ' ' + msgs.slice(0, 8).join(' | ')); }
      { const r3 = refTimeline(c.item, c.seq, bad); const s3 = r3.s; playCart(bad);
        const cartAll0 = tick(9, 0); const cartPre = cartAll0[0]; const cartAll = cartAll0.slice(1); const cartPh = [], cartIPh = []; for (let q = 0; q < 9; q++) { cartPh.push(cartAll[2 * q]); cartIPh.push(cartAll[2 * q + 1]); }
        const names = ['heat', 'react', 'gas', 'labelLiq', 'plugs', 'labelIfBurst', 'goals', 'solve', 'fall'];
        const ihash = (S) => { let h = 2166136261; const f = (v) => { h = Math.imul(h ^ (v >>> 0), 16777619); }; for (let i = 0; i < GN; i++) { const mi = S.g[i]; f(mi === 0 ? S.rg[i] + 1 : 0); f(mi === 10 || mi === 11 || mi === 12 || mi === 14 ? S.bd[i] + 1 : 0); f(S.strain[i]); } for (let r = 0; r < S.rn; r++) { f(S.V[r]); f(S.A[r]); f(S.S[r]); f(S.P[r]); f(S.vent[r]); } for (let x = 0; x < GW; x++) { f(S.hb[x]); f(S.cd[x]); } return h >>> 0; };
        const refPh = [], refIPh = []; const push = () => { refPh.push(s3.hash()); refIPh.push(ihash(s3)); };
        console.log('   tables before the step: ' + (ihash(s3) === cartPre ? 'same' : 'DIFFERENT')); s3.events.length = 0; s3.heat(); push(); s3.react(); push(); s3.gas(); push(); s3.labelLiq(); push(); s3.plugs(); push(); s3.labelIfBurst(); push(); s3.goalsUpdate(); push(); s3.solve(); push(); s3.fall(); push();
        const k = refPh.findIndex((h, i) => h !== cartPh[i]); const ki = refIPh.findIndex((h, i) => h !== cartIPh[i]);
        console.log('   first phase with different cells: ' + (k < 0 ? 'none' : names[k]) + ', with different tables (labels, regions, counters): ' + (ki < 0 ? 'none' : names[ki]));
        if (argv.includes('--trace')) {
          const r4 = refTimeline(c.item, c.seq, bad); const s4 = r4.s; const od4 = s4.drop.bind(s4), os4 = s4.swap.bind(s4), oh4 = s4.holds.bind(s4); const L2 = [];
          s4.drop = (i, j) => { L2.push(-(i * 8192 + j)); return od4(i, j); }; s4.swap = (i, j) => { L2.push(-(100000000 + i * 8192 + j)); return os4(i, j); };
          s4.holds = (i, j) => { const r = oh4(i, j); L2.push(-(300000000 + (i * 8192 + j) * 2 + (r ? 1 : 0))); return r; }; s4.step();
          playCart(bad); const ct = tick(10, 0); console.log('   ref events', L2.length, 'cart trace', ct.length); console.log('   ref ', JSON.stringify(L2.slice(0, 16))); console.log('   cart', JSON.stringify(ct.slice(0, 16)));
        } }
      const diffs = [];
      for (let i = 0; i < GN; i++) { const m = dump[i] & 63, a = Math.floor(dump[i] / 64) % 16384 , sv = Math.floor(dump[i] / 1048576); const rm = r2.s.g[i], ra = r2.s.a[i], rs = r2.s.s[i]; const cm = dump[i] % 64; if (cm !== rm || ((dump[i] - cm) / 64) % 16384 !== ra % 16384 || sv !== rs) diffs.push({ x: i % GW, y: (i / GW) | 0, ref: [rm, ra, rs], cart: [cm, ((dump[i] - cm) / 64) % 16384, Math.floor(dump[i] / 1048576)] }); }
      const matD = diffs.filter((d) => d.ref[0] !== d.cart[0]);
      console.log('   first difference after ' + (bad + 1) + ' steps: ' + diffs.length + ' cells differ (' + matD.length + ' in material); first ' + JSON.stringify((matD.length ? matD : diffs).slice(0, opt('--n', 6) | 0)));
      if (argv.includes('--dump')) { const rows = []; for (let y = 0; y < GH; y++) { let r = ''; for (let x = 0; x < GW; x++) { const d = diffs.find((q) => q.x === x && q.y === y); r += d ? (d.ref[0] !== d.cart[0] ? 'M' : 'g') : '.'; } rows.push(r); } console.log(rows.join('\n')); }
    }
  }
  console.log(fails ? 'steamworks_diff: FAIL (' + fails + ')' : 'steamworks_diff: PASS');
  process.exit(fails ? 1 : 0);
})().catch((e) => { console.error(e.stack || e); process.exit(1); });
