'use strict';
const { M } = require('./sim.js'); const { hearth, boiler, pan } = require('./parts.js');
const { WATER: W, LAVA: L, OIL: O, DIRT: D, CLAY: C, COPPER: CU, GRATE: G, BRICK: X, GA, GB, GC, STONE: S, OBS, TURB } = M;
module.exports = [
{ id: 'goes_up', hint1: 'WHAT HAPPENS WHEN THE FIRE IS OUT?', hint2: 'COLD STEAM TAKES NO ROOM', name: 'WHAT GOES UP', actName: 'THE COLD SIDE', digs: 0, clay: 0, gatesUsed: ['A', 'B'], twice: 2, depth: 4,
  build(m) {
    m.air(14, 20, 14, 8).fill(14, 21, 14, 7, W).fill(28, 26, 6, 2, W).air(34, 14, 2, 14).fill(34, 21, 2, 7, W); // boiler and riser
    pan(m, 14, 13, 28, 10); m.fill(10, 29, 17, 1, O);                                                   // one row of oil under the copper floor
    m.air(8, 24, 2, 7).fill(8, 30, 2, 1, S).air(8, 29, 2, 1).fill(6, 24, 2, 1, G); m.air(8, 17, 2, 7).fill(8, 17, 2, 1, L).fill(8, 16, 2, 1, G).gate0(8, 18, 2, 2, GB, 0); // spark
    m.fill(20, 19, 1, 1, CU).fill(19, 16, 3, 3, W);                                                    // one cell of cold plate that never rests
    m.air(31, 8, 8, 6).air(34, 14, 2, 1).gate0(34, 16, 2, 2, GA, 1).fill(31, 7, 8, 1, G);            // the high tank, filled from below through valve A
    m.goal('W', 31, 8, 8, 6, 18).hold(90); },
  act: {}, solution: ['B', 'g0', 'A'], tries: { watch: ['B'], shutFirst: ['A', 'B'] } },
{ id: 'still', hint1: 'WHERE DOES STEAM TURN TO WATER?', hint2: 'THE TANK SINKS. WHO RUNS DRY FIRST?', name: 'THE STILL', digs: 0, clay: 2, gatesUsed: ['A', 'B', 'C'], twice: 1, depth: 5,
  build(m) {
    m.air(8, 17, 10, 8).fill(8, 25, 10, 1, S); hearth(m, 3, 10, 24, 19, 4, 1, 5, GB, 9);                // the pot, dry at the start
    m.air(8, 14, 38, 3).fill(20, 17, 12, 1, G);                                                       // low gallery over an open grate
    m.air(36, 17, 10, 6).fill(33, 13, 13, 1, CU).air(33, 10, 13, 3);                                   // basin under a copper roof, dry jacket on it
    m.air(18, 2, 13, 9).fill(18, 3, 13, 8, W).fill(18, 1, 13, 1, G);                                    // one tank: 104 water
    m.gate0(31, 5, 2, 2, GA, 0).air(33, 5, 15, 3).air(48, 5, 2, 12).air(46, 10, 2, 3).fill(39, 8, 2, 1, G);           // valve A: its sill is half way up; the long way to the jacket
    m.gate0(16, 9, 2, 2, GC, 0).air(14, 9, 2, 5);                                                      // valve C at the bottom: to the pot
    m.goal('W', 36, 17, 10, 6, 26); },
  act: { road: ['clay', 39, 7], gallery: ['clay', 25, 16] }, solution: ['road', 'A', 40, 'C', 60, 'B'], tries: { potFirst: ['road', 'C', 60, 'A', 'B'], noCold: ['C', 'B'], all: ['road', 'C', 'A', 'B'], hole: ['A', 40, 'C', 60, 'B'], bridge: ['gallery', 'A', 40, 'C', 60, 'B'] } },
{ id: 'long_straw', hint1: 'WHAT ELSE IS IN THE ROOM BUT STEAM?', hint2: 'STEAM CAN VANISH. AIR CANNOT.', mirror: true, name: 'THE LONG STRAW', digs: 0, clay: 0, gatesUsed: ['A', 'B', 'C'], twice: 1, depth: 3,
  build(m) {
    m.air(12, 9, 20, 3).air(12, 12, 6, 6).fill(12, 14, 6, 4, W).air(20, 12, 12, 7);                     // pot (left) and basin (right) under one roof
    hearth(m, 7, 8, 17, 14, 4, 1, 4, GB, 6);
    m.air(15, 5, 2, 4).gate0(15, 6, 2, 2, GA, 1).fill(15, 4, 2, 1, G);                                  // vent A, open at the start
    m.fill(20, 8, 12, 1, CU).air(20, 5, 12, 3).gate0(32, 5, 2, 2, GC, 0).air(34, 2, 12, 5).fill(34, 4, 12, 3, W).fill(34, 1, 12, 1, G).fill(22, 4, 4, 1, G); // cold tank C
    m.air(32, 12, 4, 2).air(34, 12, 2, 18).fill(34, 17, 2, 13, W).fill(36, 28, 1, 2, W).air(37, 12, 14, 18).fill(37, 17, 14, 13, W).fill(37, 11, 14, 1, G); // straw and well
    m.goal('W', 20, 12, 12, 7, 40); },
  act: {}, solution: ['B', 230, 'A', 'C'], tries: { closed: ['A', 'B', 230, 'C'], open: ['B', 230, 'C'], coldFirst: ['C', 'B', 230, 'A'] } },
{ id: 'savery', hint1: 'HOW FAR UP CAN YOU SUCK WATER?', hint2: 'COLD STEAM PULLS, HOT STEAM PUSHES', name: 'PULL, THEN PUSH', open: 'it starts at rest and needs C, but C, A, B (or C, B, A) pressed with real cursor travel (about 1 s apart) still wins: the suction takes only about 20 steps; the quick line reaches 16 cells, the rested one 17', digs: 0, clay: 0, gatesUsed: ['A', 'B', 'C'], twice: 2, depth: 4,
  build(m) {
    m.steam(18, 16, 12, 8, 64);                                                                        // the vessel, full of steam
    m.fill(18, 15, 12, 1, CU).air(16, 13, 14, 2).gate0(16, 15, 1, 1, GA, 0).fill(16, 16, 1, 1, G);      // cold plate; its drain is valve A too
    m.gate0(30, 13, 2, 2, GC, 0).air(32, 9, 10, 6).fill(32, 10, 10, 5, W).fill(32, 8, 10, 1, G).fill(20, 12, 4, 1, G); // cold tank C: one short shower
    hearth(m, 11, 13, 23, 19, 4, 1, 4, GB, 26); m.fill(16, 19, 2, 5, CU);
    m.fill(28, 24, 2, 4, W).fill(8, 26, 20, 2, W).fill(8, 23, 1, 3, W).gate0(8, 20, 1, 2, GA, 0).air(8, 22, 1, 1).air(8, 9, 1, 11).air(1, 9, 7, 2).air(1, 11, 6, 6).fill(1, 8, 6, 1, G); // riser with valve A
    m.air(30, 22, 2, 2).gate0(32, 22, 2, 2, GA, 1).steam(34, 22, 2, 2).fill(34, 24, 2, 10, W).fill(36, 32, 1, 2, W).fill(37, 24, 14, 10, W).air(37, 20, 14, 4).fill(37, 19, 14, 1, G);       // foot valve (also A, open), pipe and well
    m.fill(27, 24, 1, 1, S).fill(30, 24, 4, 1, S);                                                                           // no water touches copper that touches gas at rest: nothing condenses until the player cools the vessel
    m.goal('W', 1, 11, 6, 6, 14); },
  act: {}, solution: ['C', 'rest', 'A', 'B'], tries: { pushOnly: ['B'], noFoot: ['C', 'rest', 'B'], early: ['A', 'C', 'B'], heatFirst: ['B', 60, 'A', 'C'], skipC: ['A', 150, 'B'], skipCslow: [165, 'A', 150, 'B'], skipCwait: [330, 'A', 150, 'B'], mashCAB: ['C', 'A', 'B'], mashCBA: ['C', 'B', 'A'], mashBCA: ['B', 'C', 'A'] } },
];
