'use strict';
const { M } = require('./sim.js'); const { hearth, boiler } = require('./parts.js');
const { WATER: W, LAVA: L, OIL: O, DIRT: D, CLAY: C, COPPER: CU, GRATE: G, BRICK: X, GA, GB, GC, STONE: S, OBS, TURB } = M;
module.exports = [
{ id: 'still', name: 'THE STILL', actName: 'THE COLD SIDE', digs: 0, clay: 0, gatesUsed: ['A', 'B', 'C'], twice: 2, depth: 5,
  build(m) {
    m.air(8, 17, 10, 8).fill(8, 25, 10, 1, S); hearth(m, 3, 10, 24, 19, 4, 1, 5, GB, 9);                // the pot, dry at the start
    m.air(8, 14, 38, 3).fill(20, 17, 12, 1, G);                                                       // low gallery over an open grate
    m.air(36, 17, 10, 6).fill(33, 13, 13, 1, CU).air(33, 10, 13, 3);                                   // basin under a copper roof, dry jacket on it
    m.air(18, 2, 13, 9).fill(18, 3, 13, 8, W).fill(18, 1, 13, 1, G);                                    // one tank: 104 water
    m.gate0(31, 5, 2, 2, GA, 0).air(33, 5, 15, 3).air(48, 5, 2, 12).air(46, 10, 2, 3).fill(33, 11, 0, 1, G);           // valve A: its sill is half way up; the long way to the jacket
    m.gate0(16, 9, 2, 2, GC, 0).air(14, 9, 2, 5);                                                      // valve C at the bottom: to the pot
    m.goal('W', 36, 17, 10, 6, 26); },
  act: {}, solution: ['A', 40, 'C', 60, 'B'], tries: { potFirst: ['C', 60, 'A', 'B'], noCold: ['C', 'B'], all: ['C', 'A', 'B'] } },
{ id: 'long_straw', name: 'THE LONG STRAW', digs: 0, clay: 0, gatesUsed: ['A', 'B', 'C'], twice: 1, depth: 3,
  build(m) {
    m.air(12, 9, 20, 3).air(12, 12, 6, 6).fill(12, 14, 6, 4, W).air(20, 12, 12, 7);                     // pot (left) and basin (right) under one roof
    hearth(m, 7, 8, 17, 14, 4, 1, 4, GB, 6);
    m.air(15, 5, 2, 4).gate0(15, 6, 2, 2, GA, 1).fill(15, 4, 2, 1, G);                                  // vent A, open at the start
    m.fill(20, 8, 12, 1, CU).air(20, 5, 12, 3).gate0(32, 5, 2, 2, GC, 0).air(34, 2, 12, 5).fill(34, 4, 12, 3, W).fill(34, 1, 12, 1, G).fill(22, 4, 4, 1, G); // cold tank C
    m.air(32, 12, 4, 2).air(34, 12, 2, 18).fill(34, 17, 2, 13, W).fill(36, 28, 1, 2, W).air(37, 12, 14, 18).fill(37, 17, 14, 13, W).fill(37, 11, 14, 1, G); // straw and well
    m.goal('W', 20, 12, 12, 7, 40); },
  act: {}, solution: ['B', 230, 'A', 'C'], tries: { closed: ['A', 'B', 230, 'C'], open: ['B', 230, 'C'], coldFirst: ['C', 'B', 230, 'A'] } },
{ id: 'hump', name: 'OVER THE HUMP', digs: 0, clay: 4, gatesUsed: ['A', 'B'], twice: 2, depth: 5,
  build(m) {
    m.air(12, 15, 16, 8).fill(12, 16, 16, 7, W).fill(26, 23, 2, 2, W).fill(28, 23, 2, 2, W);             // closed tank with a sump
    m.fill(30, 16, 2, 9, W).air(30, 10, 2, 6).air(30, 10, 6, 2).air(34, 12, 2, 12);                      // up, over the hump, and down
    m.air(32, 7, 2, 3).fill(32, 6, 2, 1, G);                                                           // an air hole on the hump
    m.air(5, 15, 5, 5).fill(5, 19, 5, 1, W).air(10, 15, 2, 1); m.fill(4, 16, 1, 5, CU).fill(4, 20, 6, 1, CU); // small boiler, 5 water
    m.air(1, 6, 3, 15).fill(1, 8, 3, 3, L).fill(1, 6, 3, 1, G).gate0(1, 11, 3, 2, GB, 0);
    m.air(18, 11, 2, 4).gate0(18, 12, 2, 2, GA, 0).fill(18, 10, 2, 1, G);                                // vent A on the tank, shut at the start
    m.air(34, 24, 14, 10).air(48, 24, 2, 2).fill(50, 24, 1, 2, G);
    m.goal('W', 34, 24, 14, 10, 90); },
  act: { hole: ['clay', 32, 8] }, solution: ['hole', 'B', 110, 'A'], tries: { heat: ['B'], noVent: ['hole', 'B'], ventFirst: ['hole', 'A', 'B'], noClay: ['B', 110, 'A'] } },
{ id: 'savery', name: 'PULL, THEN PUSH', digs: 0, clay: 0, gatesUsed: ['A', 'B', 'C'], twice: 2, depth: 4,
  build(m) {
    m.steam(18, 16, 12, 8, 64);                                                                        // the vessel, full of steam
    m.fill(18, 15, 12, 1, CU).air(17, 13, 13, 2).fill(17, 15, 1, 1, G);                                  // cold plate; the shower runs out at its left end
    m.gate0(30, 13, 2, 2, GC, 0).air(32, 9, 10, 6).fill(32, 10, 10, 5, W).fill(32, 8, 10, 1, G).fill(20, 12, 4, 1, G); // cold tank C: one short shower
    hearth(m, 12, 13, 23, 19, 4, 1, 4, GB, 6); m.fill(16, 19, 2, 5, CU);
    m.fill(28, 24, 2, 4, W).fill(8, 26, 20, 2, W).fill(8, 22, 2, 4, W).gate0(8, 20, 2, 2, GA, 0).air(8, 5, 2, 15).air(1, 5, 8, 2).air(1, 7, 6, 8).fill(1, 4, 6, 1, G); // riser with valve A
    m.fill(30, 22, 2, 2, W).gate0(32, 22, 2, 2, GA, 1).fill(32, 22, 2, 2, W).fill(34, 22, 16, 13, W).air(34, 18, 16, 4).fill(34, 17, 16, 1, G);       // foot valve (also A, open) and well
    m.goal('W', 1, 7, 6, 8, 30); },
  act: {}, solution: ['C', 'rest', 'A', 'B'], tries: { pushOnly: ['B'], noFoot: ['C', 'rest', 'B'], early: ['A', 'C', 'B'], heatFirst: ['B', 60, 'A', 'C'] } },
];
