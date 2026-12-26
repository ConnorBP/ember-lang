// lib.cjs - the EMBER BRAWL test harness (modelled on wildfire_karts_bots/lib.cjs). It reuses the session class of the SPIRE FLIGHT harness and adds
//   instrument(src)  the real bundle with its one '@on_tick\nfn tick() {' renamed to eb_inner() and a driver appended. The driver reads an op from
//                    save slots 54..57 (the cart never touches them) and runs eb_inner() when the op is 0.
//                    op 1 fight(a = f0 + 8 f1 + 64 level, b = seed, c = head0 or -1)    op 2 a new round (f_start)
//                    op 3 one tick of f_step with the masks of slots 55 and 56, then the dump
//                    op 4 one tick with heads: side 1 by h_head(1, level), side 0 by h_head(0, head0) or by the mask in slot 55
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
  return o.join('\n');
};

const OPS = `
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
    } else {
        eb_inner();
    }
}
`;
function instrument(src) {
  if (src.indexOf(HEAD) < 0 || src.indexOf(HEAD) !== src.lastIndexOf(HEAD)) throw new Error('cannot find a single "@on_tick fn tick() {" in the bundle');
  return src.replace(HEAD, 'fn eb_inner() {') + OPS;
}
function parse(n) {
  const o = { sides: [{}, {}], took: [] };
  let i = 0;
  GLOBAL.forEach(([k]) => { o[k] = n[i++]; });
  for (let k = 0; k < 5; k++) o.took.push(n[i++]);
  for (let p = 0; p < 2; p++) {
    SIDE.forEach(([k]) => { o.sides[p][k] = n[i++]; });
    o.sides[p].mem = n.slice(i, i + 10); i += 10;
  }
  o.m0 = n[i++]; o.m1 = n[i++];
  return o;
}
class Sess extends sf.Sess {
  st(mask, axes) { return this.tick(mask, axes); }
  op(op, a, b, c) { this.setSlot(54, op); this.setSlot(55, a || 0); this.setSlot(56, b || 0); this.setSlot(57, c === undefined ? 0 : c); const n = this.tick(0); [54, 55, 56, 57].forEach((i) => this.setSlot(i, 0)); return parse(n); }
  fight(f0, f1, lv, seed, head0) { return this.op(1, f0 + 8 * f1 + 64 * lv, seed, head0 === undefined ? -1 : head0); }
  round() { return this.op(2); }
  stepRaw(m0, m1) { return this.op(3, m0, m1); }
  // one tick with heads; m0 is used when side 0 is a person (head0 -1)
  stepHeads(m0) { this.setSlot(54, 4); this.setSlot(55, m0 || 0); const n = this.tick(0); this.setSlot(54, 0); this.setSlot(55, 0); return parse(n); }
}
module.exports = Object.assign({}, sf, { instrument, Sess, parse, SIDE, GLOBAL });
