'use strict';
// Test scenes for the pressure simulation: each is { name, build(m), act: { name: [dig|clay, x, y] }, seq: [...] , steps }.
// The reference and the cart both build them (the cart from code recorded by tools/steamworks_levels_gen.cjs), and the
// tests compare them step by step and check a physical statement (check(sim)) on the reference.
// A sequence is as in play.js: valve names ('A','B','C'), action names, numbers of steps, 'rest'.
const { M, GW } = require('./sim.js');
const { WATER: W, LAVA: L, OIL: O, DIRT: D, CLAY: C, COPPER: CU, GRATE: G, STONE: S, GA, GB } = M;
const cnt = (s, m, x, y, w, h) => s.count(m, x, y, w, h);
const total = (s, m) => { let n = 0; for (const c of s.g) if (c === m) n++; return n; };
const P = (s, x, y) => { const r = s.rg[y * GW + x]; return r < 0 ? 0 : s.P[r] / 16; };
module.exports = [
  { name: 'u_open', steps: 240,
    build(m) { m.fill(2, 0, 6, 1, G).fill(12, 0, 6, 1, G).air(2, 1, 6, 19).air(12, 1, 6, 19).air(2, 20, 16, 2).fill(2, 4, 6, 16, W).fill(2, 20, 16, 2, W); },
    // communicating vessels, both open: the levels equal each other and the pool is at rest
    check(s) { const l = cnt(s, W, 2, 0, 6, 22), r = cnt(s, W, 12, 0, 6, 22); return { ok: Math.abs(l - r) <= 6 && total(s, W) === 6 * 16 + 32, text: 'left ' + l + ' right ' + r }; } },
  { name: 'boiler', steps: 480,
    build(m) { m.air(2, 20, 10, 10).fill(2, 24, 10, 6, W).fill(2, 30, 10, 1, CU).fill(2, 31, 10, 2, L).fill(12, 28, 4, 2, W).air(14, 5, 2, 23).fill(14, 24, 2, 6, W).air(16, 5, 10, 6).fill(20, 1, 2, 4, 0).fill(20, 0, 2, 1, G); },
    // steam in a closed space lifts the water in the pipe against gravity
    check(s) { const w = cnt(s, W, 2, 20, 10, 10); return { ok: P(s, 3, 21) > 3 && w < 60, text: 'steam holds P ' + P(s, 3, 21).toFixed(1) + ' boiler water ' + w + ' of 60' }; } },
  { name: 'stuck', steps: 200, act: { floor: ['dig', 5, 13], air: ['dig', 5, 2] }, seq: ['floor', 100, 'air', 100],
    build(m) { m.air(2, 2, 10, 10).fill(2, 4, 10, 8, W).fill(5, 12, 2, 2, D).air(2, 14, 10, 20).fill(13, 14, 1, 20, G).fill(12, 14, 1, 2, 0).fill(4, 0, 2, 2, D).setcell(4, 0, M.GRATE).setcell(5, 0, M.GRATE); },
    check(s) { return { ok: cnt(s, W, 2, 14, 10, 20) > 40, text: 'basin ' + cnt(s, W, 2, 14, 10, 20) }; } },
  { name: 'plug2', steps: 120,
    build(m) { m.clay = 8; m.air(2, 20, 10, 10).fill(2, 25, 10, 5, W).fill(2, 30, 10, 1, CU).fill(2, 31, 10, 2, L).air(6, 1, 2, 19).fill(6, 0, 2, 1, G); m.clay = 8; },
    act: { one: ['clay', 6, 15] }, seq: ['one', 120],
    check(s) { return { ok: true, text: 'P ' + P(s, 3, 21).toFixed(1) + ' clay left ' + cnt(s, M.CLAY, 6, 1, 2, 30) }; } },
  { name: 'plug4', steps: 120,
    build(m) { m.clay = 8; m.air(2, 20, 10, 10).fill(2, 25, 10, 5, W).fill(2, 30, 10, 1, CU).fill(2, 31, 10, 2, L).air(6, 1, 2, 19).fill(6, 0, 2, 1, G); },
    act: { one: ['clay', 6, 15], two: ['clay', 6, 13] }, seq: ['one', 'two', 120],
    check(s) { return { ok: cnt(s, M.CLAY, 6, 1, 2, 30) === 0 && P(s, 3, 21) === 0, text: 'two lumps (thickness 4) burst under the full boiler, then the vent holds P ' + P(s, 3, 21).toFixed(1) }; } },
  { name: 'vacuum', steps: 160,
    build(m) { m.steam(2, 3, 10, 6).fill(2, 9, 10, 1, CU).fill(2, 10, 8, 3, W).steam(12, 7, 2, 11).fill(12, 18, 2, 6, W).fill(4, 24, 14, 6, W).fill(4, 18, 6, 6, 0).fill(10, 22, 2, 2, 0).fill(16, 18, 2, 6, 0).fill(5, 17, 2, 1, G).fill(16, 17, 2, 1, G); m.fill(4, 22, 6, 2, W).fill(10, 24, 2, 1, S).fill(10, 22, 2, 2, S).fill(16, 22, 2, 2, W); },
    check(s) { return { ok: true, text: 'P ' + P(s, 3, 4).toFixed(1) + ' up ' + cnt(s, W, 2, 3, 12, 6) }; } },
  { name: 'siphon', steps: 160,
    build(m) { m.air(2, 5, 8, 10).fill(2, 8, 8, 7, W).fill(2, 4, 8, 1, G); m.fill(10, 12, 2, 2, W).fill(11, 5, 2, 9, W).fill(11, 4, 5, 2, W).fill(14, 4, 2, 16, W); m.air(14, 20, 10, 12).fill(24, 22, 1, 3, G); },
    check(s) { return { ok: cnt(s, W, 2, 5, 8, 10) < 56, text: 'tank ' + cnt(s, W, 2, 5, 8, 10) + ' low ' + cnt(s, W, 14, 20, 10, 12) }; } },
  { name: 'feed6', steps: 100, act: {}, seq: ['A', 80],
    build(m) { m.air(2, 22, 10, 8).fill(2, 26, 10, 4, W); m.fill(5, 20, 2, 2, GA); m.gate0(5, 20, 2, 2, GA, 0); m.air(2, 1, 8, 19).fill(2, 14, 8, 6, W).fill(2, 0, 8, 1, G); m.setgas(0, 22, 52, 20, 0, 128); },
    check(s) { return { ok: true, text: 'tank ' + cnt(s, W, 2, 1, 8, 19) + ' boiler ' + cnt(s, W, 2, 22, 10, 8) }; } },
  { name: 'feed14', steps: 100, seq: ['A', 80],
    build(m) { m.air(2, 22, 10, 8).fill(2, 26, 10, 4, W); m.fill(5, 20, 2, 2, GA); m.gate0(5, 20, 2, 2, GA, 0); m.air(2, 1, 8, 19).fill(2, 6, 8, 14, W).fill(2, 0, 8, 1, G); m.setgas(0, 22, 52, 20, 0, 128); },
    check(s) { return { ok: true, text: 'tank ' + cnt(s, W, 2, 1, 8, 19) + ' boiler ' + cnt(s, W, 2, 22, 10, 8) }; } },
  { name: 'oil', steps: 240,
    build(m) { m.air(2, 20, 10, 10).fill(2, 26, 10, 4, W).fill(2, 30, 10, 1, CU).fill(2, 31, 10, 2, L).fill(12, 28, 4, 2, W).fill(14, 18, 2, 12, W).fill(14, 14, 10, 6, O).fill(14, 12, 10, 2, 0).air(24, 12, 2, 2).air(26, 12, 8, 14).fill(20, 11, 2, 1, G); },
    check(s) { return { ok: cnt(s, O, 26, 12, 8, 14) > 0, text: 'oil in the cup ' + cnt(s, O, 26, 12, 8, 14) }; } },
  // two boilers against each other: a heated one pushes its water through a low pipe into a closed one (whose air is squeezed)
  { name: 'two_boilers', steps: 400,
    build(m) { m.air(2, 20, 10, 10).fill(2, 24, 10, 6, W).fill(2, 30, 10, 1, CU).fill(2, 31, 10, 2, L); m.fill(12, 28, 6, 2, W);
      m.air(18, 20, 10, 10).fill(18, 26, 10, 4, W).fill(18, 30, 10, 1, S); },
    check(s) { return { ok: true, text: 'left ' + cnt(s, W, 2, 20, 10, 10) + ' right ' + cnt(s, W, 18, 20, 10, 10) + ' PL ' + P(s, 3, 21).toFixed(1) + ' PR ' + P(s, 19, 21).toFixed(1) }; } },
  // a boiler with a one-cell leak in its roof: it can never hold pressure
  { name: 'leak', steps: 300,
    build(m) { m.air(2, 20, 10, 10).fill(2, 24, 10, 6, W).fill(2, 30, 10, 1, CU).fill(2, 31, 10, 2, L).fill(6, 19, 1, 1, G); },
    check(s) { return { ok: P(s, 3, 21) === 0, text: 'P ' + P(s, 3, 21).toFixed(1) }; } },
  // a closed boiler comes to rest
  { name: 'rest', steps: 500,
    build(m) { m.air(2, 20, 10, 10).fill(2, 24, 10, 6, W).fill(2, 30, 10, 1, CU).fill(2, 31, 10, 2, L); },
    check(s) { const h = s.matHash(); for (let i = 0; i < 30; i++) s.step(); return { ok: h === s.matHash(), text: 'P ' + P(s, 3, 21).toFixed(1) }; } },
];
