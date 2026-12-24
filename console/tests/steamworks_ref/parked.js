'use strict';
// PARKED chambers: NOT in the game and NOT loaded by levels.js. Kept as level sources beside the reference; analysis in TODO.md (Steamworks Overhaul).
const { M } = require('./sim.js'); const { hearth, boiler, pan } = require('./parts.js');
const { WATER: W, LAVA: L, OIL: O, DIRT: D, CLAY: C, COPPER: CU, GRATE: G, BRICK: X, GA, GB, GC, STONE: S, OBS, TURB } = M;
module.exports = [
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
];
