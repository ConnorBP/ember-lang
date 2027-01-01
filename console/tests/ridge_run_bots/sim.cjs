'use strict';
// The Ridge Run balance simulator (docs/planning/plan_RIDGE_BALANCE.md). It loads the cart into the console module under
// node, adds a scripted driver to it (driver.ember.txt), and plays whole runs through the cart's own tick() with the
// drawing skipped. Buttons go through sm_btn / sm_btnp, so the physics, pickups and coin rules are the shipped code.
//   const S = await openSim({ root, module, cart });   // cart: path of a bundled ridge_run.ember
//   S.run({ stage, lv: [eng, tire, susp, fuel, nitro, gyro], mag, driver, seed })  -> { m, frames, coins, flips, ... }
// Drivers: 0 holds the gas and nothing else, 1 fair, 2 skilled, 3 skilled that never tries a flip, 4 holds the gas for the first
// `need` frames of every jump (pass need: frames) and then lets go.
const fs = require('fs');
const path = require('path');

const EV = { LAND: 1, COIN: 2, MILE: 3, FLIP: 4, AIR: 5, END: 9, SPIN: 10 };

function instrument(src, driver) {
  const once = (s, from, to) => {
    if (s.split(from).length !== 2) throw new Error('simulator: expected exactly one "' + from.split('\n')[0] + '"');
    return s.replace(from, () => to);
  };
  let s = src.replace(/\bbtnp\(/g, 'sm_btnp(').replace(/\bbtn\(/g, 'sm_btn(');
  s = once(s, '@on_tick\nfn tick() {', 'fn sm_game_tick() {');
  s = once(s, '    // ---- RENDER FRAME ----\n', '    if (sm_quiet) { return; }\n    // ---- RENDER FRAME ----\n');
  s = once(s, '    if (now_air) {\n        g_air_frames += 1;', '    sm_landing(now_air);\n    if (now_air) {\n        g_air_frames += 1;');
  s = once(s, 'fn terrain_y_stg(stg: i64, wx: i64) -> i64 {\n', 'fn terrain_y_stg(stg: i64, wx: i64) -> i64 {\n    if (sm_ramp != 0) { return sm_ramp_y(wx); }\n');
  // the cart before the wind-up gyro had its air control inline; the driver asks for it as a function
  const old = s.indexOf('fn air_turn(') < 0 ? `
global g_spool: i64 = 0;
fn air_turn(gas: bool, brake: bool) {
    let t: i64 = cur_air_torque() + cur_stage_air_add();
    if (gas) { g_angv -= t; }
    if (brake) { g_angv += t; }
    g_angv = clamp_i64((g_angv * 990) / 1000, -MAX_ANGV, MAX_ANGV);
}
` : '';
  return s + '\n' + old + driver;
}

// o.module: the console module to play in; without it the cart runs as translated JavaScript (ember2js.cjs), 1000x faster
async function openSim(o) {
  const M = o.module ? await require(path.resolve(o.module))() : null;
  const src = instrument(require('../cart_text.cjs').readCartFile(o.cart), fs.readFileSync(path.join(__dirname, 'driver.ember.txt'), 'utf8'));
  const hasMag = /const SAV_LV_MAG: i64 = (\d+);/.exec(src), hasMagOn = /const SAV_MAG_ON: i64 = (\d+);/.exec(src);
  const slot = (n) => Number(new RegExp('const ' + n + ': i64 = (\\d+);').exec(src)[1]);
  const lvSlots = ['SAV_LV_ENG', 'SAV_LV_TIRE', 'SAV_LV_SUSP', 'SAV_LV_FUEL', 'SAV_LV_BOOST', 'SAV_LV_GYRO'].map(slot);
  const table = (n) => { const m = new RegExp('const ' + n + ': i64\\[\\d+\\]\\s*= \\[([^\\]]*)\\];').exec(src); return m ? m[1].split(',').map(Number) : null; };
  const J = M ? null : require('./ember2js.cjs').build(src);
  const saves = () => M._ec_saves() >> 2;
  const bytes = new TextEncoder().encode(src);
  const load = () => {
    if (J) { J.boot(); return; }
    M._ec_set_limits(2000000000, 2000000000, 256);
    M._ec_log_clear();
    const bp = M._ec_src_buffer(bytes.length);
    if (!bp) throw new Error('the instrumented cart is too large (' + bytes.length + ' bytes)');
    M.HEAPU8.set(bytes, bp);
    const rc = M._ec_load(bytes.length, 1);
    const diag = M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len());
    if (rc !== 0) throw new Error('load failed: ' + diag);
    M._ec_log_clear();
  };
  const tick = () => {
    if (J) return J.tick();
    const rc = M._ec_tick(0);
    if (rc !== 0) throw new Error('tick rc ' + rc + ' ' + M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len()));
    const t = M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len());
    M._ec_log_clear();
    if (t.indexOf('log full') >= 0) throw new Error('log full');
    return t.split('\n').filter((x) => x).map(Number);
  };
  const set = (slotNo, v) => { if (J) J.saves[slotNo] = v; else M.HEAP32[saves() + slotNo] = v; };
  const setup = (c) => {
    for (let i = 0; i < 64; i++) set(i, 0);
    (c.lv || [1, 1, 1, 1, 1, 1]).forEach((l, i) => set(lvSlots[i], l - 1));
    if (hasMag) set(+hasMag[1], c.mag || 0);
    if (hasMagOn) set(+hasMagOn[1], c.mag ? 1 : 0);
    set(slot('SAV_STAGE_OWN'), 7); set(slot('SAV_STAGE_SEL'), c.stage || 0);
    set(40, c.driver || 0); set(41, c.seed || 1); set(42, c.need || 0); set(43, c.maxM || 0);
  };
  const needs = {};
  const api = {
    src, table,
    // frames in the air to turn a quarter, 78% (the flip counts) and a full circle, from rest, holding the gas
    spin(stage, lv) {
      const key = stage + ':' + lv[0] + ':' + lv[5];
      if (needs[key]) return needs[key];
      setup({ stage, lv }); set(44, 1);
      const ev = tick(); set(44, 0);
      if (ev[0] !== EV.SPIN) throw new Error('no spin answer: ' + ev);
      return (needs[key] = { credit: ev[1], full: ev[2] });
    },
    // the angle turned after each of 60 frames in the air with one direction held (gas: nose up), from a spin of `spin`
    trace(stage, lv, gas, spin) {
      setup({ stage, lv }); set(42, gas ? 1 : 0); set(43, spin || 0); set(44, 4);
      const ev = tick(); set(44, 0);
      if (ev[0] !== 12 || ev.length !== 61) throw new Error('no trace answer: ' + ev.slice(0, 4));
      return ev.slice(1);
    },
    // hold the gas along a flat road that turns down at `deg` degrees (roll: climbs at `deg` for 5 m first), in `gear` nitro or
    // not: the longest time in the air and how far the car turns in it if the gas stays down
    ramp(stage, lv, deg, roll, nitro, mag) {
      setup({ stage, lv, mag }); set(42, (nitro ? 1 : 0)); set(43, Math.round(Math.tan(deg * Math.PI / 180) * 1024) * (roll ? -1 : 1)); set(44, 3);
      const ev = tick(); set(44, 0);
      if (ev[0] !== 11) throw new Error('no ramp answer: ' + ev);
      return { air: ev[1], rot: ev[2] / 16384, v: ev[3] };
    },
    run(c) {
      const need = api.spin(c.stage || 0, c.lv || [1, 1, 1, 1, 1, 1]).full;
      setup(Object.assign({ need }, c)); set(44, 2);
      const r = { m: 0, frames: 0, coins: 0, why: 0, flips: 0, score: 0, by: { coin: 0, mile: 0, flip: 0, air: 0 }, land: [], line: [] };
      for (let guard = 0; guard < 4000; guard++) {
        const e = tick(); set(44, 0);
        for (let i = 0; i < e.length;) {
          const k = e[i];
          if (k === EV.LAND) { r.land.push({ f: e[i + 1], rot: e[i + 2] / 16384, v0: e[i + 3], slope: e[i + 4], angv: e[i + 5], m: e[i + 6] }); i += 7; }
          else if (k >= EV.COIN && k <= EV.AIR) { r.by[{ 2: 'coin', 3: 'mile', 4: 'flip', 5: 'air' }[k]] += e[i + 1]; r.line.push([e[i + 2], e[i + 3], e[i + 1], k]); i += 4; }
          else if (k === EV.END) { r.m = e[i + 1]; r.frames = e[i + 2]; r.coins = e[i + 3]; r.why = e[i + 4]; r.flips = e[i + 5]; r.score = e[i + 6]; return r; }
          else throw new Error('bad event ' + k);
        }
      }
      throw new Error('the run never ended');
    },
  };
  load();
  return api;
}

module.exports = { openSim, instrument, EV };
