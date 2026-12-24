'use strict';
const { M } = require('./sim.js'); const { hearth, boiler, pan } = require('./parts.js');
const { WATER: W, LAVA: L, OIL: O, DIRT: D, CLAY: C, COPPER: CU, GRATE: G, BRICK: X, GA, GB, GC, STONE: S, OBS, TURB } = M;
module.exports = [
{ id: 'one_fire', hint1: 'THE LAVA CAN ONLY BE IN ONE PLACE', hint2: 'A DRY KETTLE MAKES NO STEAM', name: 'ONE FIRE', actName: 'THE GREAT ENGINE', digs: 0, clay: 0, gatesUsed: ['A', 'B', 'C'], twice: 2, depth: 4,
  // one helping of lava heats the upper boiler first and the lower one afterwards; the water takes the long way round
  build(m) {
    m.fill(4, 1, 4, 1, G).air(4, 2, 4, 18).fill(4, 3, 4, 4, L).gate0(4, 7, 4, 2, GB, 0).gate0(4, 20, 4, 2, GC, 0).air(4, 22, 4, 13); // the fire's way down
    m.fill(8, 11, 1, 10, CU).fill(8, 20, 13, 1, CU).fill(8, 30, 1, 6, CU).fill(8, 35, 7, 1, CU);
    m.air(9, 10, 14, 10).fill(9, 11, 14, 9, W).fill(21, 20, 2, 2, W).fill(23, 20, 3, 2, W).air(26, 7, 1, 15).fill(26, 11, 1, 11, W); // upper boiler, riser 1
    m.air(26, 7, 5, 1).air(29, 7, 2, 18).fill(29, 6, 2, 1, G).air(17, 23, 14, 2).air(17, 25, 2, 2).gate0(22, 23, 2, 2, GA, 1);     // over the top (open air), down, through door A
    m.air(9, 27, 12, 8).fill(19, 35, 2, 2, W).fill(21, 35, 13, 2, W).air(34, 14, 1, 23).fill(34, 35, 1, 2, W);                 // lower boiler (dry), main and riser 2
    m.air(35, 14, 12, 1).air(37, 15, 10, 5).fill(37, 13, 10, 1, G);
    m.goal('W', 37, 15, 10, 5, 22); },
  act: {}, solution: ['B', 170, 'A', 'C'], tries: { early: ['B', 60, 'C'], noDoor: ['B', 170, 'C'], doorFirst: ['A', 'B', 170, 'C'] } },
{ id: 'cold_forge', hint1: 'WHAT MUST THE AIR LIFT?', hint2: 'LAVA IS TWICE AS HEAVY AS WATER', mirror: true, name: 'COLD FORGE', digs: 0, clay: 12, gatesUsed: ['A'], twice: 1, depth: 5,
  build(m) {
    m.fill(2, 2, 14, 1, G).fill(2, 3, 14, 8, W).gate0(3, 11, 2, 2, GA, 0).air(3, 13, 2, 15);  // tank, valve A, down pipe
    m.air(2, 28, 13, 9);                                                                              // cellar
    m.air(11, 21, 2, 7).fill(11, 20, 2, 1, G);                                                          // cellar vent
    m.air(15, 28, 4, 2).air(17, 30, 8, 6).fill(17, 32, 8, 4, L).fill(25, 35, 1, 1, L).air(26, 27, 1, 9).fill(26, 32, 1, 4, L); // lava vessel and its riser
    pan(m, 27, 10, 26, 26); m.air(37, 27, 4, 1).air(40, 22, 1, 6).fill(40, 21, 1, 1, G);                 // pan under the boiler, chimney
    m.air(27, 18, 12, 8).fill(27, 19, 12, 7, W).fill(36, 18, 1, 6, S);                                   // boiler with a dip tube at its right end
    m.air(30, 12, 2, 6).fill(30, 11, 2, 1, G);                                                          // boiler vent
    m.air(37, 14, 2, 4).air(39, 14, 11, 2).air(42, 16, 8, 5).fill(42, 13, 8, 1, G);
    m.goal('W', 42, 16, 8, 5, 26); },
  act: { cellar1: ['clay', 11, 25], cellar2: ['clay', 11, 23], boiler1: ['clay', 30, 15], boiler2: ['clay', 30, 13] }, variants: [['cellar1', 'cellar2', 'boiler2', 'A']],
  solution: ['cellar1', 'cellar2', 'boiler1', 'A'], tries: { open: ['A'], moreOnBoiler: ['boiler1', 'boiler2', 'cellar1', 'A'], oneEach: ['cellar2', 'boiler1', 'A'] } },
{ id: 'long_fuse', hint1: 'WHERE DOES THE FUSE END?', hint2: 'CLAY STOPS FIRE TOO', name: 'LONG FUSE', breather: true, digs: 0, clay: 4, gatesUsed: ['B'], twice: 1, depth: 3,
  // everything is laid ready: one spark, one fuse under two kettles, and at its end the oil you must keep
  build(m) {
    m.fill(2, 16, 3, 1, G).air(2, 17, 3, 11).fill(2, 18, 1, 1, L).gate0(2, 19, 3, 2, GB, 0).fill(2, 27, 4, 1, O);   // the spark falls into a small pit
    m.fill(5, 26, 35, 1, O);                                                                           // the fuse
    m.air(8, 18, 10, 7).fill(8, 20, 10, 5, W).fill(8, 25, 10, 1, CU).goal('T', 10, 16, 6, 2, 24, 6);      // kettle 1 drives the wheel
    m.air(22, 18, 10, 7).fill(22, 19, 10, 6, W).fill(22, 25, 8, 1, CU).fill(29, 18, 1, 6, S);              // kettle 2 with a dip tube
    m.air(30, 12, 2, 6).air(32, 12, 11, 2).air(35, 14, 8, 5).fill(35, 11, 8, 1, G);
    m.fill(40, 26, 10, 6, O).air(40, 25, 10, 1).fill(48, 24, 2, 1, G);
    m.goal('W', 35, 14, 8, 5, 10).goal('O', 40, 26, 10, 6, 45); },
  act: { cut: ['clay', 35, 25], early: ['clay', 19, 25] }, solution: ['cut', 'B'], tries: { spark: ['B'], cutEarly: ['early', 'B'] } },
{ id: 'great_engine', hint1: 'WHEN IS THE OLD CLAY TOO THIN?', hint2: 'THE WHEEL TAKES ALL ABOVE 8', name: 'THE GREAT ENGINE', digs: -1, clay: 4, gatesUsed: ['A', 'B', 'C'], twice: 1, depth: 6,
  build(m) {
    m.steam(18, 16, 12, 8, 64);                                                                        // the cylinder, full of steam
    m.fill(18, 15, 12, 1, CU).air(16, 13, 14, 2).gate0(16, 15, 1, 1, GA, 0).fill(16, 16, 1, 1, G).fill(20, 12, 4, 1, G); // cold plate; its drain is valve A too
    m.air(28, 8, 2, 5).gate0(30, 9, 2, 2, GC, 0).air(32, 6, 14, 5).fill(32, 8, 14, 3, W).fill(32, 5, 14, 1, G);  // cold tank C
    hearth(m, 11, 13, 23, 19, 4, 1, 4, GB, 8); m.fill(16, 19, 2, 5, CU);
    m.fill(28, 24, 2, 4, W).fill(8, 26, 20, 2, W).fill(8, 23, 1, 3, W).gate0(8, 20, 1, 2, GA, 0).air(8, 22, 1, 1).air(8, 9, 1, 11).air(1, 9, 7, 2).air(1, 11, 6, 6).fill(1, 8, 6, 1, G); // riser
    m.air(30, 22, 2, 2).gate0(32, 22, 2, 2, GA, 1).steam(34, 22, 2, 2).fill(34, 24, 2, 10, W).fill(36, 32, 1, 2, W).fill(37, 24, 14, 10, W).air(37, 20, 14, 4).fill(37, 19, 14, 1, G);
    m.fill(30, 16, 2, 2, C).air(32, 16, 2, 2).air(34, 13, 10, 5).goal('T', 44, 13, 2, 5, 16, 8);                               // neck, wheel room, wheel
    m.goal('W', 1, 11, 6, 6, 11); },
  act: { neck: ['clay', 32, 16], dig1: ['dig', 31, 17], dig2: ['dig', 33, 17] },
  solution: ['neck', 'C', 'rest', 'A', 'B', 'g1', 'dig1'],
  tries: { noClay: ['C', 'rest', 'A', 'B', 'g1', 'dig1'], fireFirst: ['neck', 'B', 100, 'A'], noLever: ['neck', 'C', 'rest', 'B'], earlyDig: ['neck', 'C', 'rest', 'A', 'B', 40, 'dig1', 'dig2'], leverFirst: ['neck', 'A', 'C', 'rest', 'B'] } },
];
