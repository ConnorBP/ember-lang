#!/usr/bin/env node
// updraft_test.cjs <REPO> <module.js>
// UPDRAFT (console/carts/updraft.ember): the generator's fairness over 64 seeds, the physics against an independent model, planner bots that
// play with real button masks, pause, game over and the save slots, a hot swap, and an un-instrumented budget replay.
//
// The cart is instrumented the way mosskeep_test does it: '@on_tick\nfn tick() {' is renamed and a driver is appended (a state dump after every
// tick, plus generator and scenario ops that run INSTEAD of the tick, selected through save slots 50..53 which the cart never uses).
// The bot runs use button masks only. Nothing here writes a file.
//
// What is proven (plan_UPDRAFT 3.6): I every ledge but the floor, vents and bellows pads has a standable successor within DY_CAP that is
// reachable from every landing position with every attainable sideways speed (all 97), C the corridor of that edge holds no hazard,
// D no gap above DY_CAP, B every bellows pad, vent and gust has a recovery ledge, plus the margin rule. Planted violations must be reported.
// ASCII only. Prints "updraft_test: PASS".
'use strict';
const fs = require('fs');
const path = require('path');

const REPO = path.resolve(process.argv[2] || '.');
const MODULE = path.resolve(process.argv[3] || path.join(REPO, 'web', 'console', 'ember_console.js'));
const Model = require('./updraft_bots/model.cjs');
const BotMod = require('./updraft_bots/bot.cjs');
const enc = new TextEncoder();
let failures = 0;
const check = (c, msg) => { if (!c) { failures++; console.log('FAIL ' + msg); } return !!c; };
const t0 = Date.now();
const section = (name) => console.log('-- ' + name + ' (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');

const cartSrc = fs.readFileSync(path.join(REPO, 'console', 'carts', 'updraft.ember'), 'utf8');
const HEAD = '@on_tick\nfn tick() {';
const OPS = `
fn ud_dump_em() { tracen(g_em_n); for (let mut i: i64 = 0; i < g_em_n * 10; i += 1) { tracen(g_em[i]); } }
@on_tick
fn tick() {
    let op: i64 = load(50);
    if (op == 1) {
        tracen(g_h_apex); tracen(g_dy_cap); tracen(g_apex_bellows); tracen(g_apex_vent);
        for (let mut i: i64 = 0; i < 64; i += 1) { tracen(g_reachw[i]); }
    } else if (op == 2) {
        gen_begin(load(51)); ud_dump_em();
    } else if (op == 3) {
        let n: i64 = load(51);
        for (let mut k: i64 = 0; k < n; k += 1) { gen_next(); ud_dump_em(); }
    } else if (op == 4) {
        gen_next(); copy_emits(); gen_next(); copy_emits(); tracen(g_pool_full);
    } else if (op == 5) {
        clear_world(); pool_haz(H_BAT, 60, 60, 500, 1, 0);
        g_demo = false; g_x = 58 * FP; g_alt = 506 * FP + 100; g_vy = -300; g_vx = 0; g_lift_t = 0; g_boost = load(51);
        player_update(0);
        tracen(g_vy); tracen(hz_on[0]); tracen(g_land_slot);
    } else if (op == 6) {
        clear_world(); pool_haz(H_BAT, 60, 60, 500, 1, 0);
        g_demo = false; g_mode = M_PLAY; g_boost = 0; g_invul_t = 0; g_shield = (load(51) == 1); if (load(51) == 2) { g_invul_t = 30; }
        g_x = 59 * FP; g_alt = 500 * FP; g_vy = 0;
        hazards_update();
        tracen(g_mode); tracen(hz_on[0]); tracen(g_shield ? 1 : 0); tracen(g_invul_t);
    } else if (op == 7) {
        // the flare: sub-case in slot 51 (0 bat, 1 falling drop, 2 stain, 3 cooldown)
        let sub: i64 = load(51);
        clear_world();
        g_demo = false; g_mode = M_PLAY; g_boost = 0; g_invul_t = 0; g_shield = false; g_bonus = 0; g_knockouts = 0; g_flare_t = 0; g_flare_cd = 0;
        g_x = 58 * FP;
        if (sub == 0) {
            pool_haz(H_BAT, 60, 60, 500, 1, 0); g_alt = 480 * FP;
            flare_update(true);
        } else if (sub == 1) {
            pool_haz(H_DRIP, 60, 60, 500, 1, 0); hz_t[0] = 100; g_alt = 450 * FP;
            flare_update(true);
        } else if (sub == 2) {
            pool_haz(H_DRIP, 60, 60, 500, 1, 0); hz_t[0] = 10; g_alt = 470 * FP;
            flare_update(true);
        } else if (sub == 3) {
            pool_haz(H_BAT, 140, 140, 500, 1, 0); g_alt = 480 * FP;
            flare_update(true);
            tracen(g_flare_t); tracen(g_flare_cd);
            for (let mut i: i64 = 2; i <= 41; i += 1) {
                flare_update(true);
                if (i == 11 || i == 40 || i == 41) { tracen(g_flare_t); tracen(g_flare_cd); }
            }
        }
        if (sub < 3) { tracen(hz_on[0]); tracen(hz_t[0]); tracen(g_bonus); tracen(g_knockouts); tracen(g_flare_t); tracen(g_flare_cd); }
    } else {
        ud_inner();
        ud_dump();
    }
}
`;
function instrument(src) {
  if (src.indexOf(HEAD) < 0 || src.indexOf(HEAD) !== src.lastIndexOf(HEAD)) throw new Error('cannot find a single "@on_tick fn tick() {" in the bundle');
  return src.replace(HEAD, 'fn ud_inner() {') + BotMod.DUMP_EMBER + OPS;
}
const INSTR = instrument(cartSrc);
const fnv = (a) => { let h = 2166136261 >>> 0; for (let i = 0; i < a.length; i++) { h ^= a[i]; h = Math.imul(h, 16777619) >>> 0; } return h >>> 0; };

class Sess {
  constructor(M) { this.M = M; this.other = []; this.maxUnits = 0; }
  load(src, cold) {
    const b = enc.encode(src), p = this.M._ec_src_buffer(b.length);
    this.M.HEAPU8.set(b, p);
    const rc = this.M._ec_load(b.length, cold);
    return { rc, diag: this.M.UTF8ToString(this.M._ec_diag_ptr(), this.M._ec_diag_len()) };
  }
  clearSaves() { const p = this.M._ec_saves() >> 2; for (let i = 0; i < this.M._ec_save_count(); i++) this.M.HEAP32[p + i] = 0; this.M._ec_saves_dirty(); }
  slot(i) { return this.M.HEAP32[(this.M._ec_saves() >> 2) + i]; }
  setSlot(i, v) { this.M.HEAP32[(this.M._ec_saves() >> 2) + i] = v; }
  start(src, seed, zero, lim) {
    if (zero !== false) this.clearSaves();
    this.M._ec_set_limits(lim || 50000000, lim ? 10000000 : 50000000, 256);
    this.M._ec_set_seed(seed);
    this.M._ec_log_clear();
    const r = this.load(src, 1);
    if (r.rc !== 0) throw new Error('load rc ' + r.rc + ' ' + r.diag);
    const errs = r.diag.split('\n').filter((x) => x && !x.startsWith('warn'));
    if (errs.length) throw new Error('diag records: ' + errs.join(' | '));
    this.M._ec_log_clear();
  }
  // one tick; returns the numbers it traced (any non-numeric log line is kept in this.other)
  tick(mask) {
    const rc = this.M._ec_tick(mask);
    if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + this.M.UTF8ToString(this.M._ec_diag_ptr(), this.M._ec_diag_len()));
    const u = this.M._ec_stat(1); if (u > this.maxUnits) this.maxUnits = u;
    const text = this.M.UTF8ToString(this.M._ec_log_ptr(), this.M._ec_log_len());
    this.M._ec_log_clear();
    const nums = [];
    for (const l of text.split('\n')) { if (!l) continue; if (/^-?\d+$/.test(l)) nums.push(+l); else this.other.push(l); }
    return nums;
  }
  fb() { const p = this.M._ec_framebuffer(); return this.M.HEAPU8.subarray(p, p + 160 * 144); }
  state(mask) { return BotMod.parseDump(this.tick(mask).join('\n')); }
}

// ---- the generator through ops: rows grouped per row so the stream link can be checked row by row ----
function readEm(nums, recs, rows) {
  let o = 0;
  while (o < nums.length) {
    const n = nums[o++], row = [];
    for (let i = 0; i < n; i++) {
      const f = nums.slice(o, o + 10); o += 10;
      if (f[0] === 1) { const r = { x0: f[1], alt: f[2], w: f[3], kind: f[4], amp: f[5], spd: f[6], off0: f[7], pad: f[8], route: f[9] }; recs.ledges.push(r); row.push({ t: 1, r }); }
      else if (f[0] === 2) { const r = { kind: f[1], x0: f[2], x1: f[3], alt: f[4], h: f[5], sdir: f[6], phase: f[7] }; recs.hazards.push(r); row.push({ t: 2, r }); }
      else { const r = { kind: f[1], x: f[2], alt: f[3] }; recs.picks.push(r); row.push({ t: 3, r }); }
    }
    rows.push(row);
  }
}
function genStream(S, seed, nRows) {
  const recs = { ledges: [], hazards: [], picks: [] }, rows = [];
  S.setSlot(50, 2); S.setSlot(51, seed); readEm(S.tick(0), recs, rows);
  S.setSlot(50, 3);
  for (let done = 0; done < nRows;) { const n = Math.min(8, nRows - done); S.setSlot(51, n); readEm(S.tick(0), recs, rows); done += n; }
  S.setSlot(50, 0);
  return { recs, rows };
}

(async () => {
  const factory = require(MODULE);
  const C = Model.loadConsts(REPO);
  const M = Model.makeModel(C);
  M.buildCov(8, M.HA);
  const G = new Sess(await factory());      // generator and scenario ops
  const P = new Sess(await factory());      // bot runs
  G.start(INSTR, 1);
  G.tick(0); // let @entry's first tick pass

  // ===== A. tables: the cart's boot-time tables equal the model =====
  section('A. reach tables');
  G.setSlot(50, 1); const tb = G.tick(0); G.setSlot(50, 0);
  check(tb.length === 68, 'tables dump length ' + tb.length);
  check(tb[0] === M.HA && tb[1] === M.DYCAP && tb[2] === M.APEX_B && tb[3] === M.APEX_V, 'cart tables ' + tb.slice(0, 4) + ' vs model ' + [M.HA, M.DYCAP, M.APEX_B, M.APEX_V]);
  let rwBad = 0; for (let i = 0; i < 64; i++) if (tb[4 + i] !== (i <= M.HA ? M.REACHW[i] : 0)) rwBad++;
  check(rwBad === 0, 'REACHW entries that differ from the model: ' + rwBad);
  check(M.HA === 51 && M.DYCAP === 42 && M.APEX_B === 157 && M.APEX_V === 132 && M.REACHW[42] === 58, 'the shipped tuning is the one the plan proves (H_APEX 51, DY_CAP 42, apexes 157/132, REACHW[42] 58)');

  // ===== B. generator fairness =====
  section('B. generator fairness, 64 seeds');
  const botSeeds = [11, 22, 33, 44];
  const seeds = [1, 4242, C.DEMO_SEED].concat(botSeeds);
  for (let k = 0; seeds.length < 64; k++) { const s = 1 + (k * 15485863) % 1000000; if (!seeds.includes(s)) seeds.push(s); }
  const ROWS = 400;
  const streams = {};
  const TIER_M = /const TIER_M: i64\[5\] = \[([^\]]*)\]/.exec(fs.readFileSync(path.join(REPO, 'console', 'carts', 'updraft', 'constants.ember'), 'utf8'))[1].split(',').map(Number);   // [0, 60, 150, 300, 500]
  const tierOf = (alt) => { const m = (alt - C.FLOOR_ALT) / C.PX_PER_M; let t = 0; for (let i = 1; i < 5; i++) if (m >= TIER_M[i]) t = i; return t; };
  const agg = { span: [0, 0, 0, 0, 0], bats: [0, 0, 0, 0, 0], drips: [0, 0, 0, 0, 0], extra: 0, bell: 0, vent: 0, gust: 0, shell: 0 };
  let slackMin = 1e9, marginMin = 1e9, boostCount = { bellows: 0, vent: 0, gust: 0 }, poolMax = [0, 0, 0];
  for (const seed of seeds) {
    const st = genStream(G, seed, ROWS);
    streams[seed] = st;
    const res = Model.checkStream(M, st.recs);
    if (!check(res.failures.length === 0 && !res.overflow, 'seed ' + seed + ': ' + res.failures.length + ' fairness failures, first: ' + (res.failures[0] ? res.failures[0].rule + ' ' + res.failures[0].msg.slice(0, 260) : ''))) continue;
    const mg = Model.checkMargins(M, st.recs);
    check(mg.failures.length === 0, 'seed ' + seed + ': margin rule: ' + mg.failures.slice(0, 2).join(' | '));
    slackMin = Math.min(slackMin, res.minSlack); marginMin = Math.min(marginMin, mg.minSlack);
    for (const k of ['bellows', 'vent', 'gust']) boostCount[k] += res.boosts[k];
    const top = st.recs.ledges.reduce((a, l) => Math.max(a, l.alt), 0);
    for (let t = 0; t < 5; t++) { const TM = TIER_M; const lo = C.FLOOR_ALT + TM[t] * 8, hi = Math.min(top, t < 4 ? C.FLOOR_ALT + TM[t + 1] * 8 : top); if (hi > lo) agg.span[t] += (hi - lo) / 8; }
    for (const h of st.recs.hazards) { const t = tierOf(h.alt); if (h.kind === 1) agg.bats[t]++; else agg.drips[t]++; }
    agg.extra += st.recs.ledges.filter((l) => !l.route && l.kind).length; agg.bell += st.recs.ledges.filter((l) => l.kind === 4).length; agg.vent += st.recs.ledges.filter((l) => l.kind === 5).length;
    agg.gust += st.recs.picks.filter((p) => p.kind === 2).length; agg.shell += st.recs.picks.filter((p) => p.kind === 3).length;
    // pools: replay the live window (the camera sweeps up in 4 px steps) and count
    const emitted = []; // [routeAltOfRow, records...] per row
    let rowTop = 0; const win = [];
    for (let r = 0; r < st.rows.length; r++) { for (const e of st.rows[r]) if (e.t === 1 && e.r.route) rowTop = Math.max(rowTop, e.r.alt); win.push(rowTop); }
    let rLo = 0;
    for (let cam = 0; cam < top - 208; cam += 8) {
      let rEnd = 0; while (rEnd < win.length - 1 && win[rEnd] < cam + 144 + 64) rEnd++;
      while (rLo < win.length - 1 && win[rLo] < cam - 16 - 64) rLo++;
      let l = 0, h = 0, p = 0;
      for (let r = rLo; r <= rEnd; r++) for (const e of st.rows[r]) { const a = e.r.alt; if (a < cam - 16) continue; if (e.t === 1) l++; else if (e.t === 2) h++; else p++; }
      if (l > poolMax[0]) poolMax[0] = l; if (h > poolMax[1]) poolMax[1] = h; if (p > poolMax[2]) poolMax[2] = p;
    }
  }
  check(poolMax[0] <= 32 && poolMax[1] <= 8 && poolMax[2] <= 16, 'pool sizes (32/8/16) hold: live window max ' + poolMax);
  const per100 = (n, t) => (agg.span[t] > 0 ? n[t] / agg.span[t] * 100 : 0);
  for (const t of [2, 3, 4]) check(per100(agg.bats, t) >= 0.5, 'bats per 100 m in tier ' + t + ' is ' + per100(agg.bats, t).toFixed(2) + ' (>= 0.5)');
  for (const t of [3, 4]) check(per100(agg.drips, t) >= 0.5, 'drips per 100 m in tier ' + t + ' is ' + per100(agg.drips, t).toFixed(2) + ' (>= 0.5)');
  check(boostCount.bellows > 20 && boostCount.vent > 20 && boostCount.gust > 20, 'boost recovery was checked on bellows ' + boostCount.bellows + ', vents ' + boostCount.vent + ', gusts ' + boostCount.gust);
  console.log('   achieved per 100 m  bats: ' + [0, 1, 2, 3, 4].map((t) => per100(agg.bats, t).toFixed(1)) + '  drips: ' + [0, 1, 2, 3, 4].map((t) => per100(agg.drips, t).toFixed(1)) +
    '  | extras ' + agg.extra + ' bellows ' + agg.bell + ' vents ' + agg.vent + ' gusts ' + agg.gust + ' shells ' + agg.shell + ' | min slack ' + slackMin + ' px (first valid successor, not the margin), min margin slack ' + marginMin + ' px');
  // determinism: the same seed is the same stream
  { const again = genStream(G, 1, ROWS); check(JSON.stringify(again.recs) === JSON.stringify(streams[1].recs), 'regenerating seed 1 gives the identical stream'); }
  // the stream is a pure function of the seed: ticking the title demo in between changes nothing
  { G.setSlot(50, 0); for (let i = 0; i < 40; i++) G.tick(0); const again = genStream(G, 4242, 120); check(JSON.stringify(again.recs.ledges) === JSON.stringify(streams[4242].recs.ledges.slice(0, again.recs.ledges.length)), 'the stream ignores rnd() and the running title demo'); }

  // ---- negative controls: the checker must report planted violations ----
  section('B2. negative controls');
  const base = streams[1].recs, clone = () => JSON.parse(JSON.stringify(base));
  const rules = (r) => new Set(r.failures.map((f) => f.rule));
  const route = (s) => s.ledges.filter((l) => l.route && l.kind).sort((a, b) => a.alt - b.alt);
  {
    // a route ledge moved half a turn away from its predecessor: some site must be reported (a site with an extra ledge nearby may still be
    // reachable through it, so every candidate is tried)
    const rt0 = route(base); let sites = 0, hit = false;
    for (let i = 5; i < rt0.length - 3 && !hit; i++) {
      if (!(rt0[i].alt - rt0[i - 1].alt >= 36 && rt0[i].kind === 1 && rt0[i].amp === 0 && rt0[i - 1].amp === 0)) continue;
      const s = clone(), rt = route(s), L = rt[i], Pv = rt[i - 1]; sites++;
      L.x0 = Math.max(0, Math.min(160 - L.w, ((Pv.x0 + Pv.w / 2 + 80) % 160) - L.w / 2));
      if (rules(Model.checkStream(M, s)).has('I-b')) hit = true;
    }
    check(hit, 'a route ledge moved to a half turn from its predecessor is reported as I-b (tried ' + sites + ' sites)');
  }
  {
    const s = clone(), st = s.ledges.filter((l) => l.kind !== 3).sort((a, b) => a.alt - b.alt); let k = st.findIndex((l, i) => l.alt > 800 && st[i + 1] && st[i + 1].alt - l.alt >= 20);
    const a = st[k], b = st[k + 1], shift = 43 - (b.alt - a.alt), bAlt = b.alt;   // bAlt: b itself moves inside the loop
    for (const l of s.ledges) if (l.alt >= bAlt) l.alt += shift; for (const h of s.hazards) if (h.alt >= bAlt) h.alt += shift; for (const p of s.picks) if (p.alt >= bAlt) p.alt += shift;
    const r = rules(Model.checkStream(M, s)); check(r.has('D') && r.has('I-a'), 'a 43 px gap is reported as D and I-a');
  }
  {
    const s = clone(), L = route(s).filter((l) => l.kind === 1 && l.alt > 800)[3];
    if (check(!!L, 'a plant site for "bat in a corridor" exists')) { s.hazards.push({ kind: 1, x0: L.x0 + 4, x1: L.x0 + 4, alt: L.alt + 20, h: 6, sdir: 1, phase: 0 }); check(rules(Model.checkStream(M, s)).has('I-c'), 'a bat inside a corridor is reported as I-c'); }
  }
  {
    const s = clone(), L = route(s).filter((l) => l.kind === 1 && l.alt > 800)[3]; L.kind = 3;
    check(rules(Model.checkStream(M, s)).has('form'), 'a crumbling route ledge is reported');
  }
  {
    const s = clone(), L = s.ledges.find((l) => l.kind === 4 && l.alt > 800);
    if (check(!!L, 'a plant site for "no recovery ledge" exists')) { const A = L.alt + M.APEX_B; s.ledges = s.ledges.filter((l) => !(l.kind !== 3 && l.alt >= A - 80 && l.alt <= A - 1)); check(rules(Model.checkStream(M, s)).has('B'), 'a bellows pad with no recovery ledge is reported as B'); }
  }
  {
    // an edge that is still reachable but leaves less than MARGIN_H: only the margin rule may object
    const s = clone(), rt = route(s); let done = false;
    for (let i = 6; i < rt.length - 4 && !done; i++) {
      const L = rt[i], Pv = rt[i - 1], dy = L.alt - Pv.alt;
      if (dy < 30 || L.amp || Pv.amp || L.kind !== 1) continue;
      const want = M.REACHW[dy] - 2 + L.w / 2 - Pv.w / 2;                // travel = REACHW - 2
      const cn = Pv.x0 + Pv.w / 2 + want, x0 = cn - L.w / 2;
      if (x0 < 0 || x0 + L.w > 160) continue;
      L.x0 = x0; done = true;
    }
    if (check(done, 'a plant site for "margin violation" exists')) { check(Model.checkMargins(M, s).failures.length > 0, 'an edge leaving less than MARGIN_H of reach is reported by the margin rule'); }
  }
  {
    const M2 = Model.makeModel(C); M2.buildCov(8, M2.HA);
    for (const dy of Object.keys(M2.COV)) for (const w of Object.keys(M2.COV[dy])) for (const a of M2.COV[dy][w]) a.fill(0);
    check(Model.checkStream(M2, clone()).failures.length > 0, 'an empty coverage table fails the checker');
  }

  // ---- the remix promise: a retuned cart re-measures its reach at boot and the level stays fair (the supported range is written in main.ember) ----
  section('B3. retunes');
  for (const [name, from, to, over] of [['gravity G 25 (apex 40, DY cap 31)', 'const G: i64 = 20;', 'const G: i64 = 25;', { G: 25 }], ['bounce VB 640 (apex 38, DY cap 29)', 'const VB: i64 = 736;', 'const VB: i64 = 640;', { VB: 640 }]]) {
    check(cartSrc.indexOf(from) >= 0, 'the retune site "' + from + '" exists');
    const Mr = Model.makeModel(Object.assign({}, C, over)); Mr.buildCov(8, Mr.HA);
    const R = new Sess(await factory());
    R.start(instrument(cartSrc.replace(from, to)), 1); R.tick(0);
    R.setSlot(50, 1); const tr = R.tick(0); R.setSlot(50, 0);
    check(tr[0] === Mr.HA && tr[1] === Mr.DYCAP && tr[2] === Mr.APEX_B && tr[3] === Mr.APEX_V, name + ': cart tables ' + tr.slice(0, 4) + ' vs model ' + [Mr.HA, Mr.DYCAP, Mr.APEX_B, Mr.APEX_V]);
    let bad = 0, rows = 0, first = '';
    for (const seed of [1, 4242, 11, 777777, 123457, 999331]) {
      const st = genStream(R, seed, 400); rows += st.rows.length;
      const rr = Model.checkStream(Mr, st.recs), mg = Model.checkMargins(Mr, st.recs);
      bad += rr.failures.length + mg.failures.length + (rr.overflow || 0);
      if (!first && (rr.failures[0] || mg.failures[0])) first = rr.failures[0] ? rr.failures[0].rule + ' ' + rr.failures[0].msg.slice(0, 160) : mg.failures[0];
      const route = st.recs.ledges.filter((l) => l.route).sort((a, b) => a.alt - b.alt);
      for (let i = 1; i < route.length; i++) if (route[i].alt - route[i - 1].alt > Mr.DYCAP) { bad++; first = first || 'route gap ' + (route[i].alt - route[i - 1].alt) + ' > cap ' + Mr.DYCAP; }
    }
    check(bad === 0, name + ': ' + bad + ' fairness failures over ' + rows + ' rows (' + first + ')');
  }

  // ===== C. scenarios through ops: the boost rule, shield loss, douse, two-row generation budget =====
  section('C. scenarios');
  G.start(INSTR, 3); G.tick(0);
  G.setSlot(50, 5); G.setSlot(51, 0); let v = G.tick(0);
  check(v[0] === C.VB && v[1] === 0 && v[2] === -2, 'a bat stomp with no boost bounces (vy ' + v[0] + ', bat off ' + (v[1] === 0) + ', slot ' + v[2] + ')');
  G.setSlot(50, 5); G.setSlot(51, 1); v = G.tick(0);
  check(v[0] === -300 - C.G && v[1] === 0 && v[2] === -1, 'a boosted bat contact knocks the bat out and leaves the boost profile alone (vy ' + v[0] + ')');
  G.setSlot(50, 6); G.setSlot(51, 1); v = G.tick(0);
  check(v[0] === 1 && v[1] === 0 && v[2] === 0 && v[3] === C.SHELL_INV, 'a shield absorbs a bat and grants ' + C.SHELL_INV + ' invulnerable ticks (' + v + ')');
  G.setSlot(50, 6); G.setSlot(51, 2); v = G.tick(0);
  check(v[0] === 1 && v[1] === 0, 'an invulnerable Flick knocks a bat out and keeps playing (' + v + ')');
  G.setSlot(50, 6); G.setSlot(51, 0); v = G.tick(0);
  check(v[0] === 2, 'a bat touch with no shield douses Flick (mode ' + v[0] + ')');
  // the flare (A): a bat in the jet is knocked out (+50), a falling drop evaporates (+30, the drip survives), a stain is sealed (+30), and the cooldown holds
  const flareOp = (sub) => { G.setSlot(50, 7); G.setSlot(51, sub); const r = G.tick(0); G.setSlot(50, 0); return r; };
  v = flareOp(0);
  check(v[0] === 0 && v[2] === 50 && v[3] === 1 && v[4] === C.FLARE_LEN - 1 && v[5] === C.FLARE_CD, 'a flare knocks out a bat in the jet for +50 and starts the cooldown (' + v + ')');
  v = flareOp(1);
  check(v[0] === 1 && v[1] === 140 && v[2] === 30 && v[3] === 1, 'a flare evaporates a falling drop for +30 and the drip lives on (' + v + ')');
  v = flareOp(2);
  check(v[0] === 0 && v[2] === 30 && v[3] === 1, 'a flare seals a stain (a drip not mid-fall) for +30 (' + v + ')');
  v = flareOp(3);
  check(v[0] === C.FLARE_LEN - 1 && v[1] === C.FLARE_CD && v[2] === 0 && v[3] === C.FLARE_CD - 10 && v[4] === 0 && v[5] === 1 && v[6] === C.FLARE_LEN - 1 && v[7] === C.FLARE_CD,
    'the flare burns ' + C.FLARE_LEN + ' ticks, a held A cannot refire during the ' + C.FLARE_CD + '-tick cooldown and refires the moment it ends (' + v + ')');
  let maxTwo = 0;
  for (let i = 0; i < 40; i++) { G.start(INSTR, 100 + i * 7919); G.tick(0); G.setSlot(50, 3); G.setSlot(51, 4 + i % 9); G.tick(0); G.maxUnits = 0; G.setSlot(50, 4); G.tick(0); maxTwo = Math.max(maxTwo, G.maxUnits); }
  G.setSlot(50, 0);
  check(maxTwo <= 400000, 'a tick that generates two rows (with hazard and extra-ledge retries) stays under 400,000 units: max ' + maxTwo);
  console.log('   worst two-row generation tick: ' + maxTwo + ' units (instrumented cart)');

  // ===== D. bots: real inputs, model parity, stream link, coverage, rendering =====
  section('D. bots');
  const cover = { pad: 0, vent: 0, gust: 0, drift: 0, crumble: 0, knock: 0, flareKnock: 0 };
  const runs = {};
  const streamFor = (seed, rowsNeeded) => { const have = streams[seed]; if (have && have.rows.length > rowsNeeded) return have; G.start(INSTR, 1); G.tick(0); const st = genStream(G, seed, rowsNeeded + 40); streams[seed] = st; return st; };
  const dirOf = (m) => ((m & 2) ? 1 : 0) - ((m & 1) ? 1 : 0);
  const key = (a, x0, w, k) => a + ',' + x0 + ',' + w + ',' + k;
  function runBot(seed, targetM, opt) {
    opt = opt || {};
    P.start(INSTR, seed);
    P.tick(0);
    const bot = new BotMod.Bot(C);
    if (opt.hunt) bot.hunt = true;
    const masks = [0, 0], hashes = {};
    let prev = null, prevMask = 0, s = null, started = false, ticks = 1, parityChecked = 0, parityBad = 0, linkChecked = 0;
    const tiersSeen = {}, hiShot = { done: false };
    let streamRef = null, seedUsed = 0;
    const tickOnce = (m) => { s = P.state(m); masks.push(m); ticks++; return s; };
    for (let guard = 0; guard < 60000; guard++) {
      const m = (!started) ? (ticks >= 30 ? 16 : 0) : prevMask;
      if (ticks >= 30) started = true;
      const before = s;
      tickOnce(m);
      if (!check(s.full === 0, 'seed ' + seed + ': a pool dropped an entity at tick ' + ticks)) break;
      if (s.mode === 1 && !s.paused && before && before.mode === 1 && !before.paused) {
        // parity: the model's player tick equals the cart's
        const pr = BotMod.stepPlayer(C, before, dirOf(m));
        const skip = s.land === -2 || s.knock !== before.knock || s.shield !== before.shield || (s.boost === 3 && before.boost !== 3) || s.boost > 3;
        if (!skip) {
          parityChecked++;
          if (pr.x !== s.x || pr.alt !== s.alt || pr.vx !== s.vx || pr.vy !== s.vy || pr.land !== s.land) { parityBad++; if (parityBad <= 3) check(false, 'seed ' + seed + ' tick ' + ticks + ': model ' + JSON.stringify(pr) + ' vs cart ' + JSON.stringify({ x: s.x, alt: s.alt, vx: s.vx, vy: s.vy, land: s.land })); }
        }
        if (s.boost === 1 && before.boost !== 1) cover.pad++; if (s.boost === 2 && before.boost !== 2) cover.vent++; if (s.boost === 3 && before.boost !== 3) cover.gust++;
        if (s.land >= 0) { const k = s.ledges[s.land].kind; if (k === 2) cover.drift++; if (k === 3) cover.crumble++; }
        if (s.knock > before.knock) cover.knock++;
        // a knockout the flare itself made: A was pressed this tick, the jet is lit and no boost or shell could have done it
        if (s.knock > before.knock && (m & 16) && s.flareT > 0 && s.boost === 0 && s.invul === 0 && before.shield === s.shield) { cover.flareKnock++; if (opt.hunt) bot.hunt = false; }
      }
      if (s.mode === 1 && !seedUsed) { seedUsed = s.seed; streamRef = streamFor(seedUsed, Math.ceil(targetM / 4) + 80); }
      // stream link: what is live is exactly what the generator emitted for this run seed
      if (s.mode === 1 && streamRef && ticks % 5 === 0) {
        linkChecked++;
        const want = new Set(), wantNoCrumble = new Set();
        for (let r = 0; r <= s.rows && r < streamRef.rows.length; r++) for (const e of streamRef.rows[r]) if (e.t === 1 && e.r.alt >= s.cam - 16) { want.add(key(e.r.alt, e.r.x0, e.r.w, e.r.kind)); if (e.r.kind !== 3) wantNoCrumble.add(key(e.r.alt, e.r.x0, e.r.w, e.r.kind)); }
        const live = new Set();
        for (const l of s.ledges) { if (!l.on) continue; const nom = l.lx - (Math.trunc((l.off + l.amp * 256) / 256) - l.amp); live.add(key(l.alt, nom, l.w, l.kind)); }
        let bad = 0; for (const k of live) if (!want.has(k)) bad++; for (const k of wantNoCrumble) if (!live.has(k)) bad++;
        if (bad) { if (!check(false, 'seed ' + seed + ' tick ' + ticks + ': ' + bad + ' live ledges differ from the generator stream (rows ' + s.rows + ', cam ' + s.cam + ')')) break; }
        const hz = new Set(); for (let r = 0; r <= s.rows && r < streamRef.rows.length; r++) for (const e of streamRef.rows[r]) { if (e.t === 2) hz.add(e.r.kind + ',' + e.r.x0 + ',' + e.r.alt); if (e.t === 3) hz.add('p' + e.r.kind + ',' + e.r.x + ',' + e.r.alt); }
        for (const h of s.hazards) if (h.on && !hz.has(h.kind + ',' + h.x0 + ',' + h.alt)) { check(false, 'seed ' + seed + ': a live hazard is not in the stream'); break; }
        for (const p of s.picks) if (p.on && !hz.has('p' + p.kind + ',' + p.x + ',' + p.alt)) { check(false, 'seed ' + seed + ': a live pickup is not in the stream'); break; }
        // bats and drips stay inside their swept boxes
        for (const h of s.hazards) if (h.on && h.kind === 1) { const bx = Math.floor(h.x / 256); if (bx < h.x0 || bx > h.x1) check(false, 'seed ' + seed + ': a bat left its patrol'); }
      }
      // rendering: ledge top lines and hazard rims read in every section; Flick and the ledges still draw above 4096 px
      if (s.mode === 1 && !s.paused && opt.render && before && before.mode === 1) {
        const fb = P.fb(), tier = s.tier;
        if (!tiersSeen[tier] || !tiersSeen[tier].ledge) {
          for (const l of s.ledges) {
            if (!l.on || l.kind !== 1 || l.alt <= 0) continue;
            const y = 144 - (l.alt + 1 - s.cam); if (y < 12 || y > 136 || (y > 16 && y < 36) || l.lx < 0 || l.lx + l.w > 160) continue;   // the section banner covers rows 21..32
            let n = 0; for (let x = l.lx; x < l.lx + l.w; x++) if (fb[y * 160 + x] === 6) n++;
            tiersSeen[tier] = tiersSeen[tier] || {}; tiersSeen[tier].ledge = true;
            check(n >= l.w - 6, 'tier ' + tier + ': a live ledge shows its MIST top line (' + n + ' of ' + l.w + ' px) at y ' + y + ' lx ' + l.lx + ' alt ' + l.alt + ' cam ' + s.cam + ' tick ' + ticks + ' row ' + Array.from(fb.subarray(y * 160 + l.lx, y * 160 + l.lx + 8)).join(',')); break;
          }
        }
        if (!tiersSeen[tier] || !tiersSeen[tier].bat) {
          for (const h of s.hazards) {
            if (!h.on || h.kind !== 1) continue;
            const y = 144 - (h.alt + 6 - s.cam), x = Math.floor(h.x / 256); if (y < 12 || y > 136 || (y > 14 && y < 36) || x < 0 || x + 8 > 160) continue;
            let n = 0; for (let yy = y; yy < y + 6; yy++) for (let xx = x; xx < x + 8; xx++) if (fb[yy * 160 + xx] === 5) n++;
            tiersSeen[tier] = tiersSeen[tier] || {}; tiersSeen[tier].bat = true;
            check(n >= 3, 'tier ' + tier + ': a live soot bat shows its FOG rim (' + n + ' px)'); break;
          }
        }
        if (!hiShot.done && s.alt / 256 > 4200 && s.invul === 0) {
          hiShot.done = true;
          const px = Math.floor(s.x / 256), y = 144 - (Math.floor(s.alt / 256) + 8 - s.cam); let n = 0;
          for (let yy = y; yy < y + 8; yy++) for (let xx = px; xx < px + 8; xx++) if (xx >= 0 && xx < 160 && yy >= 0 && yy < 144) { const c = fb[yy * 160 + xx]; if (c >= 8 && c <= 14) n++; }
          check(n >= 6, 'above 4096 px Flick still draws (' + n + ' fire-ramp pixels)');
        }
      }
      if (opt.sample && opt.sample.includes(ticks)) hashes[ticks] = fnv(P.fb());
      if (s.mode === 0 && ticks < 60) continue;
      if (s.mode !== 1) { if (!opt.allowEnd) check(false, 'seed ' + seed + ': the run left PLAY at height ' + s.height + ' (mode ' + s.mode + ')'); break; }
      if (opt.pauseAt && !opt.paused && s.height >= opt.pauseAt) {
        opt.paused = true;
        const pre = s, preHash = null;
        tickOnce(64); prevMask = 0;
        check(s.paused === 1, 'START pauses');
        const frozen = s, h0 = fnv(P.fb());
        for (let i = 0; i < 120; i++) tickOnce([1, 2, 16, 32, 4, 8, 0][i % 7]);
        check(s.paused === 1 && s.x === frozen.x && s.alt === frozen.alt && s.vx === frozen.vx && s.vy === frozen.vy && s.cam === frozen.cam && s.t === frozen.t && s.rows === frozen.rows && s.sparks === frozen.sparks,
          'paused for 120 ticks of every button: position, camera, clock and generator stand still');
        check(JSON.stringify(s.ledges.map((l) => l.off)) === JSON.stringify(frozen.ledges.map((l) => l.off)) && JSON.stringify(s.hazards.map((h) => h.x)) === JSON.stringify(frozen.hazards.map((h) => h.x)), 'paused: drifting ledges and bats stand still');
        check(fnv(P.fb()) === h0, 'paused: the framebuffer is frozen');
        tickOnce(64); check(s.paused === 0, 'START resumes');
        tickOnce(0); tickOnce(0); check(s.alt !== frozen.alt, 'after resuming, Flick moves again');
        prev = null; continue;
      }
      if (opt.hotSwapAt && !opt.swapped && s.height >= opt.hotSwapAt) {
        opt.swapped = true;
        const pre = s, mk = BotMod.stepPlayer;
        const r = P.load(INSTR, 0);
        check(r.rc === 1, 'a hot swap of the same source is PRESERVED (rc ' + r.rc + ' ' + r.diag.slice(0, 120) + ')');
        P.M._ec_log_clear();
        const pred = BotMod.stepPlayer(C, pre, dirOf(prevMask));
        tickOnce(prevMask);
        check(s.t === pre.t + 1 && s.x === pred.x && s.alt === pred.alt && s.vy === pred.vy, 'after a hot swap the next tick continues the same flight');
        const fb = P.fb(), px = Math.floor(s.x / 256), y = 144 - (Math.floor(s.alt / 256) + 8 - s.cam); let n = 0;
        for (let yy = y; yy < y + 8; yy++) for (let xx = px; xx < px + 8; xx++) if (xx >= 0 && xx < 160 && yy >= 0 && yy < 144 && fb[yy * 160 + xx] >= 8 && fb[yy * 160 + xx] <= 14) n++;
        check(n >= 6, 'after a hot swap the sprites still draw (' + n + ' fire pixels)');
        continue;
      }
      if (s.height >= targetM) break;
      prevMask = bot.act(s);
      if (opt.dropAt && s.height >= opt.dropAt) bot.drop = true;
    }
    check(parityBad === 0, 'seed ' + seed + ': ' + parityBad + ' of ' + parityChecked + ' ticks differ between the cart and the model');
    return { s, ticks, masks, hashes, stats: bot.stats, parityChecked, linkChecked, seedUsed };
  }
  const SAMPLE = [300, 1000, 2500, 4500, 8000];
  const res = {};
  for (const [seed, target, opt] of [[11, 300, { pauseAt: 50, sample: SAMPLE, hunt: true }], [22, 300, { hotSwapAt: 80, sample: SAMPLE }], [33, 300, { sample: SAMPLE }], [44, 950, { render: true, sample: SAMPLE }]]) {
    const r = runBot(seed, target, opt); res[seed] = r;
    check(r.s.height >= target, 'seed ' + seed + ' reaches ' + target + ' m with button masks (height ' + r.s.height + ', ' + r.ticks + ' ticks)');
    console.log('   seed ' + seed + ': ' + r.ticks + ' ticks, height ' + r.s.height + ', score ' + r.s.score + ', sparks ' + r.s.sparks + ', knockouts ' + r.s.knock + ', parity ' + r.parityChecked + ' ticks, link ' + r.linkChecked + ' checks, plans ' + r.stats.plans + ' flares ' + r.stats.flares);
  }
  check(cover.flareKnock > 0, 'a bot run pressed A and its flare knocked a hazard out (' + cover.flareKnock + ' flare knockouts)');
  console.log('   flare knockouts made by real A presses in the bot runs: ' + cover.flareKnock);
  check(cover.pad > 0 && cover.vent > 0 && cover.gust > 0 && cover.drift > 0 && cover.crumble > 0, 'the bot runs exercised a bellows pad ' + cover.pad + ', a vent ' + cover.vent + ', a gust ' + cover.gust + ', drifting landings ' + cover.drift + ', crumble landings ' + cover.crumble + ' (knockouts ' + cover.knock + ')');

  // ===== E. game over, the best-height save, restart =====
  section('E. game over and saves');
  function dropRun(seed, upTo, zero) {
    P.start(INSTR, seed, zero); P.tick(0);
    const bot = new BotMod.Bot(C); let s = null, mask = 0, ticks = 1, landings = 0;
    for (let guard = 0; guard < 40000; guard++) {
      const m = ticks < 30 ? 0 : (ticks === 30 ? 16 : mask);
      s = P.state(m); ticks++;
      if (s.mode >= 2) break;
      if (s.mode === 1 && ticks > 30) { mask = bot.act(s); if (s.height >= upTo) { bot.drop = true; if (s.land >= 0) landings++; } if (landings > 60) break; }
    }
    return { s, bot, ticks };
  }
  let d = dropRun(55, 60, true);
  check(d.s.mode >= 2, 'the bot lets Flick fall into the dark after 60 m (mode ' + d.s.mode + ')');
  const h1 = d.s.height, sc1 = d.s.score;
  for (let i = 0; i < 90; i++) d.s = P.state(0);
  check(d.s.mode === 3, 'dying ends in GAME OVER (mode ' + d.s.mode + ')');
  check(P.slot(0) === h1 && h1 >= 60 && P.slot(1) === sc1 && P.slot(3) === 1 && d.s.newBest === 1, 'the record is saved on death: slot0 ' + P.slot(0) + ' = height ' + h1 + ', slot1 ' + P.slot(1) + ' = score ' + sc1 + ', runs ' + P.slot(3) + ', new best ' + d.s.newBest);
  d.s = P.state(16);
  check(d.s.mode === 1 && d.s.height === 0 && d.s.score === 0 && P.slot(3) === 2, 'A restarts a run (height ' + d.s.height + ', score ' + d.s.score + ', runs ' + P.slot(3) + ')');
  // second run: a lower height keeps the best
  { const bot = new BotMod.Bot(C); let s = d.s, mask = 0, landings = 0;
    for (let guard = 0; guard < 30000; guard++) { s = P.state(mask); if (s.mode >= 2) break; mask = bot.act(s); if (s.height >= 20) { bot.drop = true; if (s.land >= 0) landings++; } if (landings > 60) break; }
    check(s.mode >= 2 && s.height >= 20 && s.height < h1, 'the second run dies lower (' + s.height + ' m)');
    for (let i = 0; i < 90; i++) s = P.state(0);
    check(P.slot(0) === h1 && s.newBest === 0 && P.slot(1) === Math.max(sc1, s.score) && P.slot(3) === 2, 'a lower run keeps the best height ' + P.slot(0) + ', best score slot1 ' + P.slot(1) + ', new best ' + s.newBest);
    d.keep = [P.slot(0), P.slot(1), P.slot(2), P.slot(3)]; }
  // a cold reload keeps the saves
  P.start(INSTR, 56, false); const rs = P.state(0);
  check(rs.bestH === d.keep[0], 'after a cold reload the title shows the saved best height (' + rs.bestH + ')');
  check(d.keep[2] > 0, 'lifetime sparks are saved (' + d.keep[2] + ')');

  // ===== F. un-instrumented budget replay =====
  section('F. budget replay');
  for (const seed of [44, 11]) {
    const r = res[seed];
    P.start(cartSrc, seed, true, 1000000);
    let max = 0, sum = 0, n = 0; const hash = {};
    for (let t = 1; t < r.masks.length; t++) {
      P.tick(r.masks[t]);
      const u = P.M._ec_stat(1); if (u > max) max = u; sum += u; n++;
      if (r.hashes[t] !== undefined) hash[t] = fnv(P.fb());
    }
    check(P.M._ec_stat(2) <= 400000, 'seed ' + seed + ': peak units per tick ' + P.M._ec_stat(2) + ' <= 400,000 (avg ' + Math.round(sum / n) + ', max ' + max + ')');
    console.log('   seed ' + seed + ' replay: ' + n + ' ticks, avg ' + Math.round(sum / n) + ' units, max ' + max + ', peak ' + P.M._ec_stat(2));
    let eq = 0, tot = 0; for (const k of Object.keys(r.hashes)) { tot++; if (hash[k] === r.hashes[k]) eq++; }
    check(tot > 0 && eq === tot, 'seed ' + seed + ': the instrumented run and the plain cart draw the same frames (' + eq + ' of ' + tot + ' sampled)');
  }
  check(P.other.length === 0 && G.other.length === 0, 'no log line other than the traced numbers: ' + JSON.stringify(P.other.concat(G.other).slice(0, 3)));

  if (failures) { console.log('updraft_test: FAIL (' + failures + ')'); process.exit(1); }
  console.log('updraft_test: PASS (' + ((Date.now() - t0) / 1000).toFixed(1) + ' s)');
})().catch((e) => { console.log('updraft_test: FAIL ' + (e && e.stack || e)); process.exit(1); });
