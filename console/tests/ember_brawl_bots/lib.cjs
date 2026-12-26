// lib.cjs - the EMBER BRAWL test harness (modelled on wildfire_karts_bots/lib.cjs). It reuses the session class of the SPIRE FLIGHT harness and adds
//   instrument(src)  the real bundle with its one '@on_tick\nfn tick() {' renamed to eb_inner() and a driver appended. The driver reads an op from
//                    save slots 54..57 (the cart never touches them) and runs eb_inner() when the op is 0.
//                    op 1 fight(a = f0 + 8 f1 + 64 level, b = seed, c = head0 or -1)    op 2 a new round (f_start)
//                    op 3 one tick of f_step with the masks of slots 55 and 56, then the dump
//                    op 4 one tick with heads: side 1 by h_head(1, level), side 0 by h_head(0, head0) or by the mask in slot 55
//                    op 12 the clock becomes a; the health of side 0 becomes b and of side 1 c (each only when above 0)
//   dump             tick, r, clock, stop, fresh, best, took[5], per side the fields of FIELDS, the head's fields and its memory, then both masks
'use strict';
const path = require('path');
const sf = require(path.join(__dirname, '..', 'spire_flight_bots', 'lib.cjs'));
const HEAD = '@on_tick\nfn tick() {';
// [name in the model, global in the cart]
const SIDE = [['x', 'g_x'], ['y', 'g_y'], ['vx', 'g_vx'], ['vy', 'g_vy'], ['face', 'g_face'], ['hp', 'g_hp'], ['st', 'g_st'], ['t', 'g_t'], ['mv', 'g_mv'], ['hit', 'g_hit'],
  ['stun', 'g_stun'], ['low', 'g_low'], ['safe', 'g_safe'], ['chain', 'g_chain'], ['want', 'g_want'], ['wantT', 'g_wantt'], ['pad', 'g_pad'], ['back', 'g_back'],
  ['pressA', 'g_pa'], ['pressB', 'g_pb'], ['air', 'g_air'], ['late', 'g_late'], ['met', 'g_met'], ['grown', 'g_grown'], ['lights', 'g_lights'], ['door', 'g_door'],
  ['nid', 'g_nid'], ['goal', 'g_goal'], ['sOn', 'g_son'], ['sx', 'g_sx'], ['sy', 'g_sy'], ['svx', 'g_svx'], ['smv', 'g_smv'], ['st2', 'g_st2'], ['sid', 'g_sid'],
  ['aT', 'g_at'], ['aM', 'g_am'], ['aSeen', 'g_aseen'], ['aShot', 'g_ashot'], ['aWait', 'g_await'], ['aTap', 'g_atap'], ['aPun', 'g_apun'], ['aGd', 'g_agd'], ['aStr', 'g_astr']];
const GLOBAL = [['tick', 'g_tick'], ['r', 'g_r'], ['clock', 'g_clock'], ['stop', 'g_stop'], ['fresh', 'g_fresh'], ['best', 'g_best']];

const GAME = ['g_mode', 'g_fs', 'g_ft', 'g_round', 'g_rw[0]', 'g_rw[1]', 'g_step', 'g_me', 'g_foe', 'g_heat', 'g_score', 'g_sign', 'g_sign_n', '(g_won ? 1 : 0)', 'g_pause', 'g_ask',
  'g_res', 'g_age', 'g_door[1]', 'g_pt_f', 'pr_k', 'pr_done', 'pr_end', 'g_pause', 'g_asel', 'pose_of(0)', 'pose_of(1)', 'g_inten'];
const GAME_KEYS = ['mode', 'fs', 'ft', 'round', 'rw0', 'rw1', 'step', 'me', 'foe', 'heat', 'score', 'sign', 'signN', 'won', 'pause', 'ask', 'res', 'age', 'door', 'ptf', 'prk', 'prdone', 'prend', 'pause2', 'asel', 'pose0', 'pose1', 'inten'];
const dumpFn = () => {
  const o = ['fn eb_dump() {'];
  GLOBAL.forEach(([, g]) => o.push('    tracen(' + g + ');'));
  o.push('    for (let mut i: i64 = 0; i < 5; i += 1) { tracen(g_took[i]); }');
  o.push('    for (let mut p: i64 = 0; p < 2; p += 1) {');
  SIDE.forEach(([, g]) => o.push('        tracen(' + g + '[p]);'));
  o.push('        for (let mut i: i64 = 0; i < 10; i += 1) { tracen(g_mem[p * 10 + i]); }');
  o.push('    }');
  o.push('    tracen(eb_m0); tracen(eb_m1);');
  o.push('}');
  o.push('fn eb_game() {');
  GAME.forEach((g) => o.push('    tracen(' + g + ');'));
  o.push('    tracen(g_f[0]); tracen(g_f[1]); tracen(g_lv); tracen(g_evn);');
  o.push('    for (let mut i: i64 = 0; i < 4; i += 1) { tracen(g_ev_k[i]); tracen(g_ev_a[i]); tracen(g_ev_w[i]); tracen(g_ev_v[i]); }');
  o.push('}');
  return o.join('\n');
};

const OPS = `
global eb_lite: i64 = 0;
global eb_m0: i64 = 0;
global eb_m1: i64 = 0;
${dumpFn()}
@on_tick
fn tick() {
    let op: i64 = load(54);
    if (op == 1) {
        let a: i64 = load(55);
        f_fight(a & 7, (a >> 3) & 7, a >> 6, load(56));
        g_head0 = load(57);
        eb_m0 = 0; eb_m1 = 0; eb_dump();
    } else if (op == 2) {
        f_start(); eb_dump();
    } else if (op == 3) {
        eb_m0 = load(55); eb_m1 = load(56);
        f_step(eb_m0, eb_m1); h_note(); g_evn = 0; eb_dump();
    } else if (op == 4) {
        eb_m0 = g_head0 >= 0 ? h_head(0, g_head0) : load(55);
        eb_m1 = h_head(1, g_lv);
        f_step(eb_m0, eb_m1); h_note(); g_evn = 0; eb_dump();
    } else if (op == 12) {
        g_clock = load(55); if (load(56) > 0) { g_hp[0] = load(56); } if (load(57) > 0) { g_hp[1] = load(57); }
    } else if (op == 5) {
        g_nodraw = load(55);
    } else if (op == 9) {
        g_sv[3] = load(55); practice_begin(); eb_dump(); eb_game();
    } else if (op == 11) {
        // a card with made-up numbers: mode a, fighter b, rival c
        g_me = load(56); g_foe = load(57); g_score = 4321; g_wstep = 1; g_step = 1;
        for (let mut i: i64 = 0; i < 5; i += 1) { pt_n[i] = 3 + i * 7; pt_v[i] = (i == 3 ? 0 : 150 + i * 90); why_n[i] = 9 + (i == 2 ? 41 : i * 3); }
        open_mode(load(55));
    } else if (op == 10) {
        for (let mut i: i64 = 0; i < 25; i += 1) { tracen(g_sv[i]); }
    } else if (op == 7) {
        eb_lite = load(55);
    } else if (op == 8) {
        g_noguard = load(55);
    } else if (op == 6) {
        // a ladder: fighter a, step b, heat c, straight to the card NEXT
        g_me = load(55); g_step = load(56); g_heat = load(57); g_score = 0; open_mode(M_NEXT);
    } else {
        eb_inner(); eb_m0 = 0; eb_m1 = 0;
        if (eb_lite != 0) { tracen(g_mode); tracen(g_step); tracen(g_fs); tracen(g_rw[0]); tracen(g_rw[1]); tracen(g_round); tracen(g_ask); tracen(g_sel); tracen(g_me);
            if (eb_lite == 2) { tracen(g_f[0]); tracen(g_f[1]); tracen(g_tick); tracen(g_x[0]); tracen(g_x[1]); tracen(g_st[0]); tracen(g_vy[0]); } } else { eb_dump(); eb_game(); }
    }
}
`;
function instrument(src) {
  if (src.indexOf(HEAD) < 0 || src.indexOf(HEAD) !== src.lastIndexOf(HEAD)) throw new Error('cannot find a single "@on_tick fn tick() {" in the bundle');
  return src.replace(HEAD, 'fn eb_inner() {') + OPS;
}
function parse(n) {
  if (n.length > 0 && n.length < 24) { const o = { mode: n[0], step: n[1], fs: n[2], rw0: n[3], rw1: n[4], round: n[5], ask: n[6], sel: n[7], me: n[8], lite: true };
    if (n.length > 9) o.g = { f: [n[9], n[10]], tick: n[11], x: [n[12], n[13]], st: [n[14], 0], vy: [n[15], 0], head0: -1 };
    return o; }
  const o = { sides: [{}, {}], took: [] };
  let i = 0;
  GLOBAL.forEach(([k]) => { o[k] = n[i++]; });
  for (let k = 0; k < 5; k++) o.took.push(n[i++]);
  for (let p = 0; p < 2; p++) {
    SIDE.forEach(([k]) => { o.sides[p][k] = n[i++]; });
    o.sides[p].mem = n.slice(i, i + 10); i += 10;
  }
  o.m0 = n[i++]; o.m1 = n[i++];
  if (n.length > i) {
    GAME_KEYS.forEach((k) => { o[k] = n[i++]; });
    o.f = [n[i++], n[i++]]; o.lv = n[i++]; const ne = n[i++]; o.ev = [];
    for (let e = 0; e < 4; e++) { const v = n.slice(i, i + 4); i += 4; if (e < ne) o.ev.push({ k: v[0], a: v[1], w: v[2], v: v[3] }); }
  }
  return o;
}
class Sess extends sf.Sess {
  st(mask, axes) { return parse(this.tick(mask, axes)); }
  noDraw(on) { this.op(5, on ? 1 : 0); }
  lite(level) { this.op(7, level | 0); }
  practice(f) { this.setSlot(54, 9); this.setSlot(55, f); const n = this.tick(0); this.setSlot(54, 0); this.setSlot(55, 0); return parse(n); }
  sv() { this.setSlot(54, 10); const n = this.tick(0); this.setSlot(54, 0); return n; }
  noGuard(on) { this.op(8, on ? 1 : 0); }
  op(op, a, b, c) { this.setSlot(54, op); this.setSlot(55, a || 0); this.setSlot(56, b || 0); this.setSlot(57, c === undefined ? 0 : c); const n = this.tick(0); [54, 55, 56, 57].forEach((i) => this.setSlot(i, 0)); return parse(n); }
  fight(f0, f1, lv, seed, head0) { return this.op(1, f0 + 8 * f1 + 64 * lv, seed, head0 === undefined ? -1 : head0); }
  round() { return this.op(2); }
  // the clock and the health of both (0 leaves a health as it is)
  bell(clock, hp0, hp1) { return this.op(12, clock, hp0 || 0, hp1 || 0); }
  stepRaw(m0, m1) { return this.op(3, m0, m1); }
  // one tick with heads; m0 is used when side 0 is a person (head0 -1)
  stepHeads(m0) { this.setSlot(54, 4); this.setSlot(55, m0 || 0); const n = this.tick(0); this.setSlot(54, 0); this.setSlot(55, 0); return parse(n); }
}
module.exports = Object.assign({}, sf, { instrument, Sess, parse, SIDE, GLOBAL, GAME_KEYS });
