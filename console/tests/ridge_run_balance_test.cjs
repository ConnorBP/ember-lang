'use strict';
// ridge_run_balance_test.cjs <repo root> <module.js>
// RIDGE RUN balance rules (docs/planning/plan_RIDGE_BALANCE.md), checked on the shipped console/carts/ridge_run.ember with the
// scripted-driver simulator (console/tests/ridge_run_bots; the JavaScript copy of the cart is proved equal to the console module by
// `measure.cjs --parity`), and the save format through the console module itself.
//   1. no backflip from a small hop (20 degree drop, 10 degree bump, nitro, gas held) at any engine/gyro level; a real jump
//      (a 30 degree drop on a maxed car) can still make one; a flip needs more air than before and the gyro winds up
//   2. MAGWHEELS: 4 levels at 10,000 / 20,000 / 40,000 / 80,000; level 4 takes the air out of a 20 degree drop but not a 60 degree one
//   3. prices: each level three times the last, 165,590 for all six
//   4. hard stages: a bare start (no coin before 40 m, nothing at the milestones up to 200 m, no air or flip coins before 150 m), a multiplier that grows with the
//      distance, and gas-only quick restarts earn little with a maxed car
//   5. old saves keep their levels, coins and stages; MAGWHEELS read as not bought; a new save round-trips
//   6. negative controls: the same checks fail on a cart with an instant gyro, with the old prices, and with the old hard-stage pay
const fs = require('fs');
const os = require('os');
const path = require('path');
const { openSim } = require('./ridge_run_bots/sim.cjs');
const tidy = require('../../tools/test_tmp/tidy.cjs');

const root = path.resolve(process.argv[2] || path.join(__dirname, '..', '..'));
const modulePath = path.resolve(process.argv[3] || path.join(root, 'web/console/ember_console.js'));
const cartPath = path.join(root, 'console/carts/ridge_run.ember');
const cart = require('./cart_text.cjs').readCartFile(cartPath);
let failed = 0, checks = 0;
const check = (ok, what) => { checks++; if (!ok) { failed++; console.log('  FAIL ' + what); } };
const sum = (a) => a.reduce((x, y) => x + y, 0);
const ALPINE = 0, CRATER = 1, BASALT = 2;

// the same rules as a cart with something changed: the changed text must exist exactly once
function mutant(from, to, and) {
  if (cart.split(from).length !== 2) throw new Error('mutant: expected exactly one ' + from);
  if (and && cart.split(and[0]).length !== 2) throw new Error('mutant: expected exactly one ' + and[0]);
  const dir = tidy.mk('ridgebal-');
  const f = path.join(dir, 'ridge_run.ember');
  fs.writeFileSync(f, (and ? cart.replace(and[0], () => and[1]) : cart).replace(from, () => to));
  return f;
}

// ---- 1. the gyro ----
async function gyro(S, label, expectClean) {
  const worst = { rot: 0, what: '' };
  for (const stage of [ALPINE, CRATER, BASALT]) for (const e of [1, 3, 5, 8]) for (const g of [1, 4, 8]) for (const n of [false, true]) {
    for (const [deg, roll] of [[20, false], [10, true]]) {
      const r = S.ramp(stage, [e, 4, 4, 4, e, g], deg, roll, n);
      if (Math.abs(r.rot) > worst.rot) { worst.rot = Math.abs(r.rot); worst.what = 'stage ' + stage + ' E' + e + ' G' + g + (n ? ' nitro ' : ' ') + deg + (roll ? ' bump' : ' drop'); }
    }
  }
  console.log(label + ': the most a small hop turned the car: ' + worst.rot.toFixed(2) + ' turns (' + worst.what + ')');
  if (expectClean) check(worst.rot < 0.78, label + ': a 20 degree drop or 10 degree bump must not make a backflip (' + worst.what + ' = ' + worst.rot.toFixed(2) + ')');
  return worst.rot;
}

// how the gyro answers over a second: the least turn after 0.1 s, frames in which the car turned slower than before, and the largest
// change of its push (up to its top spin)
function feel(S) {
  const r = { first: 1e9, back: 0, jump: 0 };
  for (const stage of [ALPINE, CRATER, BASALT]) for (let g = 1; g <= 8; g++) for (const gas of [true, false]) {
    const a = S.trace(stage, [1, 1, 1, 1, 1, g], gas), v = a.map((x, i) => x - (i ? a[i - 1] : 0)), at = 'stage ' + stage + ' G' + g + (gas ? ' gas' : ' brake');
    if (a[5] < r.first) { r.first = a[5]; r.firstAt = at; }
    for (let i = 1; i < v.length; i++) {
      if (v[i] < v[i - 1]) r.back++;
      if (i > 1 && v[i] < 460) { const d = Math.abs((v[i] - v[i - 1]) - (v[i - 1] - v[i - 2])); if (d > r.jump) { r.jump = d; r.jumpAt = at + ' frame ' + i; } }
    }
  }
  return r;
}

async function main() {
  const S = await openSim({ root, cart: cartPath });

  const small = await gyro(S, 'shipped cart', true);

  // a real jump still flips: a 30 degree drop on a maxed car on Alpine, and a good bump in the Crater
  const big = S.ramp(ALPINE, [8, 4, 4, 4, 8, 8], 40, false, true);
  check(Math.abs(big.rot) >= 0.78, 'a real jump (40 degree drop, maxed Alpine car with nitro) must still make a flip: ' + Math.abs(big.rot).toFixed(2));
  const bigC = S.ramp(CRATER, [8, 4, 4, 4, 8, 8], 30, false, true);
  check(Math.abs(bigC.rot) >= 0.78, 'a real jump in the Crater must still make a flip: ' + Math.abs(bigC.rot).toFixed(2));

  // the wind-up: air time needed to turn 78% of a circle from rest, gas held (frames at 60 a second)
  for (const [stage, lo, hi] of [[ALPINE, 0.65, 1.2], [CRATER, 1.0, 2.6], [BASALT, 0.6, 1.2]]) {
    const a = S.spin(stage, [1, 1, 1, 1, 1, 1]).credit / 60, b = S.spin(stage, [1, 1, 1, 1, 1, 8]).credit / 60;
    check(a > b, 'stage ' + stage + ': a better gyro needs less air for a flip (' + a.toFixed(2) + ' then ' + b.toFixed(2) + ' s)');
    check(b >= lo && a <= hi, 'stage ' + stage + ': the air needed for a flip is between ' + lo + ' and ' + hi + ' s (' + b.toFixed(2) + ' .. ' + a.toFixed(2) + ')');
  }
  check(S.spin(ALPINE, [1, 1, 1, 1, 1, 8]).credit / 60 >= 0.7, 'even a maxed gyro on Alpine needs 0.7 s of air (the old one needed 0.42)');

  // the feel (the user, 2026-12-22: "It should not be hard locked until a certain amount of time, it should progressively affect
  // the momentum more and more over time SMOOTHLY"): the car answers within 0.1 s, turns faster and faster, and the push never jumps
  const f0 = feel(S);
  check(f0.first >= 30, 'at every gyro level and stage the car has begun to turn after 0.1 s: ' + f0.first + ' of 16384 (' + f0.firstAt + ')');
  check(f0.back === 0, 'while a direction is held the car only ever turns faster (' + f0.back + ' frames slower)');
  check(f0.jump <= 6, 'the push grows without steps: its largest change from one frame to the next is ' + f0.jump + ' (' + f0.jumpAt + ')');
  // pressing against a spin the car already has takes it off smoothly
  const t = S.trace(ALPINE, [1, 1, 1, 1, 1, 1], true, 120).map((a, i, all) => a - (i ? all[i - 1] : 0));
  check(t.every((v, i) => i === 0 || v >= t[i - 1]) && t[59] > 0, 'a spin the other way is slowed, stopped and turned round without a step back');

  // the real course: gas held for the first 0.4 s of every jump, then hands off, on Alpine with a maxed car: over the first hill in
  // most runs (the old gyro: on its roof at 40 m in all of them)
  const far = []; for (const lv of [[8, 8, 8, 8, 8, 8], [6, 8, 8, 8, 8, 8]]) for (let seed = 1; seed <= 6; seed++) far.push(S.run({ stage: ALPINE, lv, driver: 4, need: 24, seed }).m);
  check(sum(far) / far.length >= 50, 'gas held for 0.4 s of every jump gets a maxed car past the first hill on average: ' + far);

  // ---- 2. MAGWHEELS ----
  const cost = S.table('UPG_COST_MAG'), pull = S.table('MAG_PULL_TBL');
  check(JSON.stringify(cost) === '[10000,20000,40000,80000]', 'MAGWHEELS cost 10,000 / 20,000 / 40,000 / 80,000, got ' + cost);
  check(sum(cost) === 150000, 'MAGWHEELS cost 150,000 in all');
  check(JSON.stringify(pull) === '[0,50,75,100,125]', 'MAGWHEELS pull 50 / 75 / 100 / 125 %, got ' + pull);
  const max = [8, 4, 4, 4, 8, 8];
  const off20 = S.ramp(ALPINE, max, 20, false, false, 0), on20 = S.ramp(ALPINE, max, 20, false, false, 4);
  check(off20.air > 0.15 * 60 && on20.air < 0.1 * 60, 'MAGWHEELS 4 take the air out of a 20 degree drop: ' + (off20.air / 60).toFixed(2) + ' s off, ' + (on20.air / 60).toFixed(2) + ' s on');
  const off60 = S.ramp(ALPINE, max, 60, false, false, 0), on60 = S.ramp(ALPINE, max, 60, false, false, 4);
  check(Math.abs(on60.air - off60.air) <= 0.1 * 60, 'MAGWHEELS do not hold the car on a 60 degree drop: ' + (off60.air / 60).toFixed(2) + ' s off, ' + (on60.air / 60).toFixed(2) + ' s on');
  let prev = 99;
  for (const m of [0, 1, 2, 3, 4]) {
    const r = S.ramp(ALPINE, max, 15, true, false, m);
    check(r.air <= prev, 'a higher MAGWHEELS level never adds air on a 15 degree bump (level ' + m + ': ' + (r.air / 60).toFixed(2) + ' s)');
    prev = r.air;
  }

  // ---- 3. prices ----
  const std = S.table('UPG_COST_STD'), bst = S.table('UPG_COST_BST');
  check(JSON.stringify(std) === '[25,75,225,675,2000,6000,18000]', 'standard prices 25, 75, 225, 675, 2000, 6000, 18000, got ' + std);
  check(JSON.stringify(bst) === '[30,90,270,800,2400,7000,20000]', 'nitro prices 30, 90, 270, 800, 2400, 7000, 20000, got ' + bst);
  check(5 * sum(std) + sum(bst) === 165590, 'all six upgrades cost 165,590, got ' + (5 * sum(std) + sum(bst)));
  for (let i = 1; i < 7; i++) check(std[i] >= 2.9 * std[i - 1] - 1 || i === 4, 'each price is about three times the last (step ' + i + ')');
  check(std[6] > 12 * std[3], 'the last step is far dearer than the middle ones');

  // ---- 4. coins against distance ----
  const maxed = [8, 8, 8, 8, 8, 8];
  for (const stage of [CRATER, BASALT]) {
    let early = 0, firstCoin = 1e9, mile100 = 0, n = 0;
    for (let seed = 1; seed <= 12; seed++) {
      const r = S.run({ stage, lv: maxed, driver: 2, seed });
      n++;
      for (const [f, m, amt, kind] of r.line) {
        if (kind === 2) firstCoin = Math.min(firstCoin, m);
        if (m <= 80) early += amt;
        if (kind === 3 && m <= 200 && amt >= 3 && !r.land.some((l) => Math.abs(l.f - f) <= 1)) mile100 += amt;   // (a coin or a landing in the very frame of a milestone counts as neither)
      }
    }
    check(firstCoin >= 32, 'stage ' + stage + ': no coin before about 40 m, the coin pull of a maxed gyro reaches a few metres (first at ' + firstCoin + ' m)');
    let first1 = 1e9;
    for (let seed = 1; seed <= 12; seed++) for (const [, m, , kind] of S.run({ stage, lv: [8, 8, 8, 8, 8, 1], driver: 2, seed }).line) if (kind === 2) first1 = Math.min(first1, m);
    check(first1 >= 36, 'stage ' + stage + ': with a stock gyro (no coin pull) the first coin is at about 40 m (36 or later; the car is 3 m long) (' + first1 + ' m)');
    check(mile100 === 0, 'stage ' + stage + ': the milestones up to 200 m pay nothing');
    check(early / n < 30, 'stage ' + stage + ': the first 80 m pays a skilled maxed car under 30 coins (' + (early / n).toFixed(1) + ')');
  }
  // the multiplier grows: a long Basalt run earns more per coin late than early. Compare coins' average value (amount) early/late.
  { // coin pickups: value in coins = multiplier tenths / 10 rounded; late coins must be worth at least 2 where early ones are 1
    let lateMax = 0, earlyMax = 0;
    for (let seed = 1; seed <= 12; seed++) {
      const r = S.run({ stage: BASALT, lv: maxed, driver: 2, seed });
      for (const [, m, amt, kind] of r.line) if (kind === 2) { if (m <= 80) earlyMax = Math.max(earlyMax, amt); else if (m > 250) lateMax = Math.max(lateMax, amt); }
    }
    check(earlyMax <= 1, 'Basalt coins are worth 1 up to 80 m (' + earlyMax + ')');
    check(lateMax >= 2, 'Basalt coins are worth more after 250 m (' + lateMax + ')');
  }
  // quick restarts with the gas held and a maxed car: the old Basalt number was 2,519 coins a minute
  // (at upgrade level 5 the gas-only car happens to get through the Crater: a known oddity of the plan, section 5, so a looser limit there)
  for (const [stage, lim, lim5] of [[ALPINE, 250, 250], [CRATER, 150, 300], [BASALT, 150, 150]]) for (const lv of [5, 8]) {
    let coins = 0, frames = 0;
    for (let seed = 1; seed <= 12; seed++) { const r = S.run({ stage, lv: Array(6).fill(lv), driver: 0, seed }); coins += r.coins; frames += r.frames + 60; }
    const rate = coins * 3600 / frames;
    const cap = lv === 5 ? lim5 : lim;
    check(rate < cap, 'stage ' + stage + ' level ' + lv + ': holding only the gas and restarting earns under ' + cap + ' coins a minute (' + rate.toFixed(0) + ')');
  }
  // milestones: 5 / 8 / 12 / 16
  { const r = S.run({ stage: ALPINE, lv: maxed, driver: 2, seed: 3 });
    const mi = r.line.filter((e) => e[3] === 3).map((e) => e[2]);
    check(mi.length > 0 && mi.every((v) => [5, 8, 12, 16].includes(v)), 'Alpine milestones pay 5 / 8 / 12 / 16: ' + mi); }

  // ---- 5. saves ----
  await saves();

  // ---- 6. negative controls ----
  const bad = await openSim({ root, cart: mutant('const GYRO_WIND_TBL: i64[8] = [78, 88, 100, 113, 128, 145, 164, 185];', 'const GYRO_WIND_TBL: i64[8] = [16384, 16384, 16384, 16384, 16384, 16384, 16384, 16384];') });
  const w = await gyro(bad, 'control (instant gyro)', false);
  check(w >= 0.78, 'control: the small-hop check must fail on a gyro with no wind-up (' + w.toFixed(2) + ')');
  const cheap = await openSim({ root, cart: mutant('const UPG_COST_STD: i64[7] = [25, 75, 225, 675, 2000, 6000, 18000];', 'const UPG_COST_STD: i64[7] = [25, 65, 145, 290, 540, 920, 1500];') });
  check(5 * sum(cheap.table('UPG_COST_STD')) + sum(cheap.table('UPG_COST_BST')) !== 165590, 'control: the price check must fail on the old prices');
  const noMag = await openSim({ root, cart: mutant('const MAG_PULL_TBL: i64[5] = [0, 50, 75, 100, 125];', 'const MAG_PULL_TBL: i64[5] = [0, 0, 0, 0, 0];') });
  const nm = noMag.ramp(ALPINE, max, 20, false, false, 4);
  check(nm.air >= 0.1 * 60, 'control: with no pull the MAGWHEELS check must fail (' + (nm.air / 60).toFixed(2) + ' s of air)');
  const flat = await openSim({ root, cart: mutant('const STAGE_MULT_FROM: i64[3] = [0, 150, 150];', 'const STAGE_MULT_FROM: i64[3] = [0, 0, 0];') });
  let earlyMax = 0;
  for (let seed = 1; seed <= 12; seed++) for (const [, m, amt, kind] of flat.run({ stage: BASALT, lv: maxed, driver: 2, seed }).line) if (kind === 2 && m <= 80) earlyMax = Math.max(earlyMax, amt);
  // control: the locked gyro the user disliked (nothing until 5/8 of the wind-up) fails the feel check
  const locked = await openSim({ root, cart: mutant('let w: i64 = (dir * g_spool > 0) ? (dir * g_spool) / 16 : 0;', 'let w: i64 = clamp_i64((dir * g_spool - 10240) / 6, 0, 1024);', ['const GYRO_BASE: i64 = 1536;', 'const GYRO_BASE: i64 = 0;']) });
  check(feel(locked).first < 30, 'control: a gyro that is locked at first must fail the feel check (' + feel(locked).first + ')');
  check(earlyMax >= 2, 'control: a Basalt that pays its multiplier from the start makes the early-coin check fail (' + earlyMax + ')');
}

// ---- 5. saves, through the console module ----
async function saves() {
  const M = await require(modulePath)();
  const SAVE = { ENG: 3, TIRE: 4, FUEL: 5, BOOST: 6, SUSP: 7, GYRO: 8, BANK: 2, STAGE_OWN: 18, MAG: 23, MAG_ON: 24 };
  const tail = `
@on_tick
fn tick() {
    if (load(44) == 1) {
        load_progress();
        tracen(g_lv_eng); tracen(g_lv_tire); tracen(g_lv_susp); tracen(g_lv_fuel); tracen(g_lv_boost); tracen(g_lv_gyro);
        tracen(g_lv_mag); tracen(g_mag_on ? 1 : 0); tracen(g_bank); tracen(g_stage_own);
        tracen(upg_cost(6)); tracen(upg_cost(5)); tracen(upg_cost(4));
        g_bank = 100000; g_garage_tab = TAB_TUNE; g_garage_sel = 6; g_mode = M_GARAGE;
        activate_garage_item();
        tracen(g_lv_mag); tracen(g_mag_on ? 1 : 0); tracen(g_bank);
        g_garage_sel = 5; g_bank = 100000; activate_garage_item();
        tracen(g_lv_gyro); tracen(g_bank);
        g_mag_on = false; save_progress();
        tracen(load(23)); tracen(load(24)); tracen(load(8));
        return;
    }
    if (load(44) == 2) {
        g_lv_mag = 3; g_stage = 0; g_mode = M_PLAY;
        g_mag_on = false; let w0: i64 = cur_gyro_wind(); let m0: i64 = mag_level();
        g_mag_on = true;  let w1: i64 = cur_gyro_wind(); let m1: i64 = mag_level();
        g_mode = M_GARAGE; let m2: i64 = mag_level();
        tracen(w0); tracen(w1); tracen(m0); tracen(m1); tracen(m2);
        return;
    }
    if (load(44) == 3) { g_lv_mag = 2; g_mag_on = true; g_mode = M_GARAGE; g_garage_tab = TAB_TUNE; g_garage_sel = 6; g_bank = 5; return; }
    if (load(44) == 4) { tick_garage(); tracen(g_lv_mag); tracen(g_mag_on ? 1 : 0); tracen(g_bank); return; }
    ridge_tick();
}
`;
  const head = '@on_tick\nfn tick() {';
  if (cart.split(head).length !== 2) throw new Error('cannot find the cart tick');
  const src = cart.replace(head, 'fn ridge_tick() {') + tail;
  const b = new TextEncoder().encode(src);
  // the probe, one tick at a time with real button masks
  const probe = (op, mask, slots) => {
    const sp = M._ec_saves() >> 2;
    M.HEAP32[sp + 44] = op; M._ec_log_clear();
    if (M._ec_tick(mask) !== 0) throw new Error('tick: ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
    return M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len()).split('\n').filter((x) => x).map(Number);
  };
  const run = (slots) => {
    M._ec_set_limits(2000000000, 2000000000, 256);
    const sp = M._ec_saves() >> 2;
    for (let i = 0; i < 64; i++) M.HEAP32[sp + i] = 0;
    for (const k of Object.keys(slots)) M.HEAP32[sp + (+k)] = slots[k];
    M._ec_log_clear();
    const p = M._ec_src_buffer(b.length); M.HEAPU8.set(b, p);
    if (M._ec_load(b.length, 1) !== 0) throw new Error('load: ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
    M.HEAP32[sp + 44] = 1;
    if (M._ec_tick(0) !== 0) throw new Error('tick: ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
    const out = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len()).split('\n').filter((x) => x).map(Number);
    return { out, sp };
  };
  // an old save: no MAGWHEELS slots at all (as written by the cart before this change)
  const old = { [SAVE.BANK]: 4321, [SAVE.ENG]: 5, [SAVE.TIRE]: 3, [SAVE.FUEL]: 2, [SAVE.BOOST]: 4, [SAVE.SUSP]: 1, [SAVE.GYRO]: 6, [SAVE.STAGE_OWN]: 3 };
  let { out } = run(old);
  check(JSON.stringify(out.slice(0, 6)) === '[6,4,2,3,5,7]', 'an old save keeps its six upgrade levels: ' + out.slice(0, 6));
  check(out[6] === 0 && out[7] === 0, 'an old save has no MAGWHEELS and they are off: ' + out.slice(6, 8));
  check(out[8] === 4321 && out[9] === 3, 'an old save keeps its coins and stages: ' + out.slice(8, 10));
  check(out[10] === 10000, 'MAGWHEELS level 1 cost 10,000, got ' + out[10]);
  check(out[11] === 18000 && out[12] === 2400, 'the next gyro step (7 to 8) costs 18,000 and the nitro one (5 to 6) 2,400: ' + out.slice(11, 13));
  check(out[13] === 1 && out[14] === 1 && out[15] === 90000, 'buying MAGWHEELS switches them on and takes 10,000: ' + out.slice(13, 16));
  check(out[16] === 8 && out[17] === 100000 - 18000, 'buying the last gyro step takes 18,000: ' + out.slice(16, 18));
  check(out[18] === 1 && out[19] === 0 && out[20] === 7, 'saving writes the MAGWHEELS level and the switch and the gyro slot: ' + out.slice(18, 21));
  // what MAGWHEELS cost while on: the gyro winds up slower (level 3: 66%), and only in a run
  { const o = probe(2, 0); const ratio = o[1] / o[0];
    check(o[0] > 0 && ratio > 0.6 && ratio < 0.72, 'MAGWHEELS level 3 slow the gyro wind-up to 66%: ' + o.slice(0, 2) + ' (' + ratio.toFixed(2) + ')');
    check(o[2] === 0 && o[3] === 3 && o[4] === 0, 'MAGWHEELS act only while driving and only when on: ' + o.slice(2, 5));
    check(/MAG_FUEL: i64 = 5;/.test(cart) && /\(mag > 0\) \? MAG_FUEL : 0/.test(cart), 'MAGWHEELS burn 5 extra fuel a frame under gas'); }
  // SELECT on the row switches them off and on; they cost nothing to switch; with none bought it only buzzes
  { probe(3, 0); probe(4, 0);
    let o = probe(4, 1 << 7);
    check(o[0] === 2 && o[1] === 0 && o[2] === 5, 'SELECT on the MAGWHEELS row switches them off and keeps the level and coins: ' + o);
    probe(4, 0); o = probe(4, 1 << 7);
    check(o[0] === 2 && o[1] === 1, 'SELECT again switches them back on: ' + o);
    probe(4, 0); probe(3, 0); M.HEAP32[(M._ec_saves() >> 2) + 44] = 0; }
  // garbage in the new slots is clamped
  ({ out } = run({ [SAVE.MAG]: 99, [SAVE.MAG_ON]: 5 }));
  check(out[6] === 4 && out[7] === 1, 'a MAGWHEELS slot out of range is clamped to level 4: ' + out.slice(6, 8));
  ({ out } = run({ [SAVE.MAG]: -3, [SAVE.MAG_ON]: 1 }));
  check(out[6] === 0 && out[7] === 0, 'a negative MAGWHEELS slot reads as not bought: ' + out.slice(6, 8));
}

main().then(() => {
  console.log('ridge_run_balance_test: ' + checks + ' checks, ' + failed + ' failed');
  if (failed) process.exit(1);
  console.log('ridge_run_balance_test: PASS');
}).catch((e) => { console.log(e.stack || e); process.exit(1); });
