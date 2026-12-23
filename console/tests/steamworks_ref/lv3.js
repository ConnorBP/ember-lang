'use strict';
const { M } = require('./sim.js'); const { hearth, boiler, pan } = require('./parts.js');
const { WATER: W, LAVA: L, OIL: O, DIRT: D, CLAY: C, COPPER: CU, GRATE: G, BRICK: X, GA, GB, GC, STONE: S, OBS, TURB } = M;
module.exports = [
{ id: 'whistle', hint1: 'WHAT DOES THE GAUGE STOP AT?', hint2: 'THE WHEEL IS A HOLE FROM 8 UP', mirror: true, name: 'WHISTLE STOP', actName: 'FIRE AND STONE', digs: -1, clay: 8, gatesUsed: ['B'],
  build(m) {
    boiler(m, 14, 12, 22, 29, 24, 32, 10); hearth(m, 9, 16, 29, 25, 4, 1);
    m.air(20, 17, 2, 5).air(16, 12, 10, 5).goal('T', 17, 10, 8, 2, 30, 8);                       // the turbine room on a neck
    m.air(34, 10, 12, 2).air(38, 12, 8, 4).fill(38, 9, 8, 1, G);
    m.goal('W', 38, 12, 8, 4, 18); },
  act: { neck1: ['clay', 20, 20], neck2: ['clay', 20, 18], digNeck: ['dig', 20, 20], digNeck2: ['dig', 20, 18] }, depth: 5,
  solution: ['neck1', 'neck2', 'B', 'g1', 'digNeck'], tries: { heat: ['B'], oneLump: ['neck1', 'B'] } },
{ id: 'skim', hint1: 'THE OIL IS OUT. WHAT MAKES STEAM PRESSURE NOW?', hint2: 'DIG FIRST. SHUT A ONCE THE CUP HAS ITS OIL', name: 'SKIM THE OIL', goal: 'GOAL OIL 28, THEN PRESSURE 14', digs: 1, clay: 0, gatesUsed: ['A', 'B'], twice: 2,
  build(m) {
    m.air(14, 18, 14, 12).fill(14, 19, 14, 5, O).fill(14, 24, 14, 6, W); hearth(m, 9, 13, 29, 25, 4, 1);
    m.fill(28, 19, 2, 2, D).fill(28, 23, 2, 2, D).fill(28, 28, 2, 2, D);                           // three plugs: surface, border, bottom
    m.air(30, 10, 2, 20).air(32, 10, 12, 2).air(36, 12, 8, 4).fill(36, 9, 8, 1, G).fill(44, 10, 1, 2, G);
    m.gate0(33, 10, 2, 2, GA, 1);                                                                  // spout valve: open, the cup vents the tank
    m.fill(20, 14, 1, 4, X).fill(20, 13, 1, 1, G);                                                 // a brick lid in the roof of the tank: it bears 20, so a tank that is heated shut for long blows it
    m.goal('O', 36, 12, 8, 4, 28).goal('P', 20, 19, 1, 1, 30, 14); },
  act: { top: ['dig', 29, 20], mid: ['dig', 29, 24], low: ['dig', 29, 29] }, solution: ['mid', 'B', 'g0', 'A'],
  tries: { top: ['top', 'B', 'g0', 'A'], low: ['low', 'B', 'g0', 'A'], oneValve: ['mid', 'B'], early: ['mid', 'A', 'B'], mash: ['mid', 'B', 'A'] } },
{ id: 'one_bang', hint1: 'IS THAT ENOUGH OIL FOR THREE BRICKS?', hint2: 'A BANG NEEDS A CLOSED ROOM', open: 'the sill doses the oil, so any wait wins (review of 2026-12-23); a valve at the foot of the tank with a slow flow is to be built', mirror: true, name: 'ONE BANG', digs: 0, clay: 0, gatesUsed: ['A', 'B'], twice: 2, depth: 4,
  build(m) {
    m.fill(10, 3, 12, 1, G).air(10, 4, 12, 9).fill(10, 6, 12, 7, O);                                // oil tank; its sill is half way up
    m.gate0(22, 8, 2, 2, GA, 0).air(24, 8, 2, 10);                                                  // valve A at the sill, pipe into the blast room
    m.air(22, 18, 10, 6).fill(22, 23, 10, 1, O);                                                    // blast room with one row of oil
    m.fill(19, 9, 1, 1, O);
    m.air(28, 13, 3, 5).fill(28, 14, 3, 1, L).gate0(28, 15, 3, 2, GB, 0);                             // spark: three drops of lava behind valve B, closed above
    m.fill(32, 20, 3, 2, X);                                                                        // three bricks: hold 15
    m.air(35, 14, 10, 8).fill(35, 16, 10, 6, W).fill(35, 13, 10, 1, G);                              // the water behind them
    m.goal('W', 22, 18, 10, 6, 20).goal('O', 10, 10, 12, 3, 30); },
  act: {}, solution: ['A', 60, 'A', 'B'], tries: { spark: ['B'], leaveOpen: ['A', 60, 'B'] } },
{ id: 'water_lock', noSign: true, hint1: 'WHAT CAN THE BEND HOLD?', hint2: 'A COLUMN OF WATER IS A PLUG', mirror: true, name: 'WATER LOCK', digs: 1, clay: 0, gatesUsed: ['B'], twice: 1, depth: 3,
  build(m) {
    m.air(13, 20, 12, 9).fill(13, 23, 12, 6, W).fill(15, 20, 1, 7, S);                                  // boiler; its left end is a dip tube
    m.air(13, 12, 2, 8).air(2, 12, 11, 2).air(2, 14, 9, 5).fill(2, 11, 6, 1, G);                        // the tube goes up through the roof to the basin
    pan(m, 17, 8, 29, 28); m.air(11, 30, 6, 1).air(11, 22, 1, 8).fill(11, 21, 1, 1, G); m.fill(26, 20, 4, 1, G).air(26, 21, 4, 4).fill(26, 22, 4, 3, L).gate0(27, 25, 2, 2, GB, 0).air(27, 27, 2, 4); // lava runs under the floor
    m.air(23, 17, 1, 3).air(23, 17, 10, 1).air(33, 17, 1, 16).air(33, 33, 7, 1).air(39, 16, 1, 18).air(40, 16, 2, 1).air(42, 10, 1, 7).fill(42, 9, 1, 1, G); // the leak: a deep bend; its end is a standpipe, so the water that is shoved up it stays
    // the bend starts dry: steam blows straight through it until the spare water has filled it
    m.fill(34, 3, 10, 1, G).air(34, 4, 10, 4).fill(34, 5, 10, 3, W);                                    // 30 spare water, two ways to use it
    m.fill(39, 8, 1, 2, D).air(39, 10, 1, 6);                                                          // plug over the bend
    m.fill(32, 6, 2, 2, D).air(9, 6, 23, 2).air(9, 8, 2, 4);                                            // plug to the basin
    m.goal('W', 2, 14, 9, 5, 31); },
  act: { bend: ['dig', 39, 9], basin: ['dig', 32, 7] }, solution: ['bend', 'rest', 'B'], tries: { heat: ['B'], straight: ['basin', 'rest', 'B'], late: ['B', 240, 'bend'], tooSlow: ['B', 90, 'bend'] } },
{ id: 'stone_seal', hint1: 'WHAT ELSE CAN CLOSE A HOLE?', hint2: 'ONE SMALL TANK OF LAVA, TWO JOBS: WHICH FIRST?', name: 'STONE SEAL', digs: 0, clay: 4, gatesUsed: ['A', 'B'], twice: 2, depth: 4,
  build(m) {
    boiler(m, 13, 14, 20, 28, 22, 42, 12); m.fill(12, 23, 1, 6, CU).fill(12, 29, 8, 1, CU);
    m.fill(22, 2, 14, 1, G).air(22, 3, 14, 5).fill(30, 7, 6, 1, L);                                   // one small lava tank, two valves: there is lava for one job at a time
    m.gate0(22, 8, 2, 2, GB, 0).air(8, 10, 16, 2).air(8, 12, 4, 17);                                  // B: to the hearth
    m.gate0(34, 8, 2, 2, GA, 0).air(34, 10, 2, 14).air(28, 20, 2, 7).air(27, 20, 1, 2).air(28, 25, 8, 2); // A: into the outer leg of the water trap
    m.fill(28, 24, 2, 3, W).fill(30, 25, 4, 2, W).fill(34, 24, 2, 3, W).air(36, 17, 2, 2).fill(38, 17, 1, 2, G);
    m.air(44, 20, 4, 2).fill(48, 20, 1, 2, G);                                                          // side pipe of the riser
    m.air(40, 12, 2, 2).air(40, 9, 1, 3).fill(40, 8, 1, 1, G);                                          // an open end above the lip: harmless
    m.air(44, 12, 6, 2).air(45, 14, 5, 5).fill(45, 11, 5, 1, G);
    m.goal('W', 45, 14, 5, 5, 23); },
  act: { clayTrap: ['clay', 34, 22], claySide: ['clay', 45, 20], clayTop: ['clay', 40, 12] }, solution: ['claySide', 'B', 'A'],
  tries: { heat: ['B'], clayTrap: ['clayTrap', 'B'], stoneOnly: ['A', 'B'], sealFirst: ['claySide', 'A', 'B'], sealFirstSlow: ['claySide', 'A', 60, 'B'], bothAtOnce: ['claySide', 'A', 'B', 'rest'], tooLate: ['claySide', 'B', 90, 'A'], noClay: ['B', 'A'] } },
{ id: 'heavy_first', hint1: 'HOW MUCH DOES EACH JOB NEED?', hint2: 'LAVA IS TWICE AS HEAVY', name: 'WHEEL FIRST', digs: 0, clay: 0, gatesUsed: ['A', 'B', 'C'], twice: 1, depth: 3,
  build(m) {
    m.steam(20, 11, 12, 7, 320);                                                                    // the bottle
    m.gate0(25, 9, 2, 2, GC, 0).air(22, 6, 8, 3).goal('T', 23, 4, 6, 2, 40, 20);                      // the wheel above it wants the highest pressure
    m.gate0(18, 16, 2, 2, GA, 0).gate0(32, 16, 2, 2, GB, 0);
    m.air(6, 16, 12, 10).fill(6, 18, 12, 8, W).fill(5, 25, 1, 1, W).air(4, 11, 1, 15).fill(4, 18, 1, 8, W);  // left: the water vessel and its riser
    m.air(5, 11, 11, 1).air(6, 12, 10, 3).fill(5, 10, 11, 1, G);
    m.air(34, 16, 10, 9).fill(34, 18, 10, 7, L).fill(44, 24, 1, 1, L).air(45, 14, 1, 11).fill(45, 18, 1, 7, L); // right: the lava vessel and its riser
    m.air(46, 14, 5, 1).air(47, 15, 4, 5).fill(46, 13, 5, 1, G);
    m.goal('W', 6, 12, 10, 3, 12).goal('L', 47, 15, 4, 5, 10); },
  act: {}, solution: ['C', 'g0', 'B', 'g2', 'A'], tries: { waterFirst: ['A', 'g1', 'B', 60, 'C'], lavaFirst: ['B', 'g2', 'C', 60, 'A'], wheelThenWater: ['C', 'g0', 'A', 60, 'B'], all: ['A', 'B', 'C'] } },
];
