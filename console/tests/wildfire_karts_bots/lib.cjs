// lib.cjs - the WILDFIRE KARTS test harness. It reuses the session class of the SPIRE FLIGHT harness (module, ticks, saves, log) and adds
//   instrument(src)  the real bundle with its one '@on_tick\nfn tick() {' renamed to wk_inner() and a driver appended. The driver reads an op from
//                    save slots 54..57 (the cart never touches them), runs wk_inner() when the op is 0, and dumps the state as numbers (tracen).
//   dump parse       the numbers of one tick as an object: the player's kart, the others, the race
'use strict';
const path = require('path');
const sf = require(path.join(__dirname, '..', 'spire_flight_bots', 'lib.cjs'));
const HEAD = '@on_tick\nfn tick() {';

const OPS = `
fn wk_dump() {
    tracen(g_mode); tracen(g_rs); tracen(g_race_t); tracen(g_pk); tracen(g_nfin); tracen(g_pen_ball); tracen(g_warn_min); tracen(g_nb); tracen(g_nr);
    tracen(g_cup ? 1 : 0); tracen(g_cup_race); tracen(g_sel); tracen(g_cup_place); tracen(g_hit_ev); tracen(g_lap_ev); tracen(g_carry); tracen(g_new_fl); tracen(g_heat); tracen(g_me); tracen(g_s_place);
    for (let mut i: i64 = 0; i < 8; i += 1) {
        tracen(g_k[i].x); tracen(g_k[i].z); tracen(g_k[i].spd); tracen(g_k[i].dr); tracen(g_k[i].tier); tracen(g_k[i].ch); tracen(g_k[i].boost);
        tracen(g_k[i].lap); tracen(g_k[i].fin); tracen(g_k[i].place); tracen(g_k[i].hits); tracen(g_k[i].grass); tracen(g_k[i].stut); tracen(g_k[i].push);
        tracen(g_k[i].item); tracen(g_k[i].spin); tracen(g_k[i].safe); tracen(g_k[i].st); tracen(g_k[i].sw); tracen(g_k[i].bell);
    }
    tracen(g_pre); tracen(g_say_t); tracen(g_psel);
}
@on_tick
fn tick() {
    let op: i64 = load(54);
    if (op == 1) {
        // track a, driver b, flags c: bit 0 solo (alone, nothing on the road), bit 1 WILD, bit 2 start from the lamps; straight into the race
        g_me = load(56); g_heat = (load(57) >> 1) & 1; g_cup = false; g_after = 1; grid_first();
        g_trk = load(55);
        seed(1); g_fast = (load(57) >> 3) & 1;
        if ((load(57) & 1) != 0) { load_race_art(g_trk); race_setup(g_trk, g_me, 1); g_mode = M_RACE; g_rs = RS_RUN; g_race_t = 0; g_pre = 180; g_start_b = 1; }
        else if ((load(57) & 4) != 0) { race_begin(); }
        else { race_begin(); g_rs = RS_RUN; g_race_t = 0; g_pre = 180; g_start_b = 1; }
        wk_dump();
    } else if (op == 2) {
        seed(load(55)); wk_dump();
    } else if (op == 3) {
        // a whole cup in memory: the grid of race a from the saved cup
        g_me = load(55); g_after = 0; cup_new(); g_trk = 0; open_mode(M_NEXT); wk_dump();
    } else if (op == 4) {
        // the player's kart at lane a, z b (units), speed c, for the step test
        g_k[g_pk].x = load(55); g_k[g_pk].z = load(56) * 256; g_k[g_pk].spd = load(57); wk_dump();
    } else if (op == 5) {
        for (let mut i: i64 = 0; i < 45; i += 1) { tracen(g_sv[i]); }
    } else if (op == 6) {
        // a kart i given a thing: item a (1..4), big b
        g_k[g_pk].item = load(55); g_k[g_pk].ibig = load(56); wk_dump();
    } else if (op == 7) {
        // the cup finishing at once: every race a place from the order in slot 55
        g_cup_race = load(55); wk_dump();
    } else if (op == 14) {
        // the end of a cup with made-up numbers: the cup place a, the winner b; mode c (7 podium, 9 ending, 8 why)
        g_me = load(57) >> 4; g_cup_place = load(55);
        for (let mut i: i64 = 0; i < 8; i += 1) { g_cord[i] = i; g_pts[i] = 40 - i * 5; g_ctime[i] = 20000 + i * 300; }
        g_cord[0] = load(56); g_cord[load(56)] = 0; g_wild_new = true;
        for (let mut i: i64 = 0; i < 4; i += 1) { g_sv[24 + i] = sv_pack(2 + i, 3 + i * 9, i, 4 + i); }
        g_pts[g_me] = 40 - (g_cup_place - 1) * 5;
        open_mode(load(57) & 15); wk_dump();
    } else if (op == 13) {
        // every rival without a thing is given a fireball (a: 1 the gold one) that it may throw at once
        for (let mut i: i64 = 0; i < 8; i += 1) { if (i != g_pk && g_k[i].item == 0 && g_k[i].roll == 0) { g_k[i].item = BALL; g_k[i].ibig = load(55); g_k[i].use = 0; } }
        g_mercy = 0; wk_dump();
    } else if (op == 12) {
        g_fast = load(55);
    } else if (op == 9) {
        // the fire's round: its state for 180 ticks from phase a
        for (let mut q: i64 = 0; q < 180; q += 1) { tracen(fire_state(q, load(55))); }
    } else if (op == 8) {
        // a draw of the screen with a given mode a opened
        open_mode(load(55)); wk_inner();
    } else {
        wk_inner();
        wk_dump();
    }
}
`;
function instrument(src) {
  if (src.indexOf(HEAD) < 0 || src.indexOf(HEAD) !== src.lastIndexOf(HEAD)) throw new Error('cannot find a single "@on_tick fn tick() {" in the bundle');
  return src.replace(HEAD, 'fn wk_inner() {') + OPS;
}
const KF = ['x', 'z', 'spd', 'dr', 'tier', 'ch', 'boost', 'lap', 'fin', 'place', 'hits', 'grass', 'stut', 'push', 'item', 'spin', 'safe', 'st', 'sw', 'bell'];
function parse(n) {
  const o = { mode: n[0], rs: n[1], t: n[2], pk: n[3], nfin: n[4], penBall: n[5], warnMin: n[6], nb: n[7], nr: n[8], cup: n[9], cupRace: n[10], sel: n[11], cupPlace: n[12], hitEv: n[13], lapEv: n[14], carry: n[15], newFl: n[16], heat: n[17], me0: n[18], sPlace: n[19], pre: n[180], sayT: n[181], psel: n[182], k: [] };
  for (let i = 0; i < 8; i++) { const k = {}; KF.forEach((f, j) => { k[f] = n[20 + i * KF.length + j]; }); o.k.push(k); }
  o.me = o.k[o.pk];
  return o;
}
class Sess extends sf.Sess {
  st(mask, axes) { return parse(this.tick(mask, axes)); }
  op(op, a, b, c) { this.setSlot(54, op); this.setSlot(55, a || 0); this.setSlot(56, b || 0); this.setSlot(57, c || 0); const n = this.tick(0); [54, 55, 56, 57].forEach((i) => this.setSlot(i, 0)); return n; }
  race(track, driver, flags) { return parse(this.op(1, track, driver, flags || 0)); }
}
module.exports = Object.assign({}, sf, { instrument, Sess, parse });
