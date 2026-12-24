'use strict';
const { M } = require('./sim.js');
const { WATER: W, LAVA: L, OIL: O, DIRT: D, CLAY: C, COPPER: CU, GRATE: G, BRICK: X, GA, GB, STONE: S, OBS } = M;
module.exports = [
{ id: 'first_cut', hint1: 'FOLLOW BOTH PIPES WITH YOUR EYES', hint2: 'A GRATE LEADS OUTSIDE', breather: true, name: 'FIRST CUT', actName: 'COLD IRON', breather: true, digs: 2, clay: 0,
  build(m) {
    m.fill(4, 1, 44, 1, G).air(4, 2, 14, 12).fill(4, 6, 14, 8, W);           // the tank, open to the sky
    m.fill(5, 14, 2, 2, D).air(5, 16, 2, 15).fill(5, 31, 2, 1, G);            // left plug (two high, so that every cut that touches it takes all of it): straight down a grate
    m.fill(15, 14, 2, 2, D).air(15, 16, 2, 9).air(15, 25, 16, 2).air(29, 27, 2, 6).air(26, 28, 14, 10).fill(38, 27, 2, 1, G);
    m.goal('W', 26, 28, 14, 10, 80); },
  act: { left: ['dig', 6, 15], right: ['dig', 16, 15] }, solution: ['right'], tries: { left: ['left', 'rest', 'right'] } },
{ id: 'stuck_tank', hint1: 'WHY DOES THE WATER STOP?', hint2: 'AIR MUST GET IN FROM OUTSIDE', breather: true, name: 'STUCK TANK', digs: 2, clay: 0,
  build(m) {
    m.air(12, 17, 26, 6).fill(12, 18, 26, 5, W);                              // sealed tank, one row of air
    m.fill(17, 15, 2, 2, D).air(11, 9, 12, 6);                                 // roof plug 1 (two high, so that every cut that touches it takes all of it): a closed pocket
    m.fill(32, 15, 2, 2, D).air(32, 12, 10, 3).air(40, 3, 2, 9).fill(40, 2, 2, 1, G); // roof plug 2: a duct to the grate
    m.fill(24, 23, 2, 2, D).air(16, 25, 18, 11).air(34, 25, 4, 2).fill(38, 25, 1, 2, G); // floor plug, basin, its own air
    m.goal('W', 16, 25, 18, 11, 84); },
  act: { floor: ['dig', 24, 23], roofL: ['dig', 18, 15], roofR: ['dig', 33, 15] }, solution: ['floor', 'rest', 'roofR'], tries: { nearest: ['floor', 'rest', 'roofL'] } },
{ id: 'level_best', hint1: 'HOW HIGH WILL THE WATER STAND?', hint2: 'ABOVE THE WATER LINE NOTHING LEAKS', name: 'LEVEL BEST', digs: 0, clay: 8, gatesUsed: ['A'],
  // one tank, one long main, four open pipe ends over grates; only the ends below the final water line leak
  build(m) {
    m.fill(2, 2, 15, 1, G).air(2, 3, 15, 28).fill(2, 7, 15, 24, W);            // tall tank, water line y=7
    m.fill(19, 29, 28, 2, W).gate0(17, 29, 2, 2, GA, 0);                       // valve A, the low main (full)
    m.air(20, 5, 2, 19).fill(20, 24, 2, 5, W).air(22, 5, 3, 2).air(24, 7, 1, 2).fill(24, 9, 1, 1, G);      // pipe 1 ends above the line
    m.fill(27, 24, 2, 5, W).air(27, 20, 2, 4).air(29, 20, 3, 2).air(31, 22, 1, 2).fill(31, 24, 1, 1, G);  // pipe 2 ends low
    m.fill(34, 24, 2, 5, W).air(34, 14, 2, 10).air(36, 14, 3, 2).air(38, 16, 1, 2).fill(38, 18, 1, 1, G); // pipe 3 ends below the line, but only just
    m.fill(45, 24, 2, 5, W).air(45, 17, 2, 7).air(43, 6, 6, 11).fill(43, 5, 6, 1, G);                       // pipe 4: the basin
    m.goal('W', 43, 6, 6, 11, 21); },
  act: { one: ['clay', 22, 5], two: ['clay', 29, 20], three: ['clay', 36, 15] }, solution: ['two', 'three', 'A'],
  tries: { justOpen: ['A'], firstTwo: ['one', 'two', 'A'], outer: ['one', 'three', 'A'] } },
{ id: 'heron', hint1: 'WHERE DOES THE AIR GO?', hint2: 'A CLOSED SPACE PUSHES BACK', name: 'COLD PRESSURE', digs: 0, clay: 0, gatesUsed: ['A', 'B'],
  // water falling into a closed cellar squeezes the air there; the air pushes the small vessel's water up over the lip
  build(m) {
    m.fill(2, 3, 24, 1, G).air(2, 4, 24, 12).fill(2, 9, 24, 7, W);              // open tank, 168 water, line y=9
    m.air(4, 18, 2, 11).gate0(4, 16, 2, 2, GA, 0);                             // valve A, the down pipe
    m.air(2, 29, 16, 9);                                                       // the cellar: 144 cells of air
    m.air(18, 29, 11, 2).air(27, 11, 2, 18).air(29, 11, 2, 2);                 // air pipe up to the vessel
    m.air(31, 11, 9, 10).fill(31, 13, 9, 8, W);                                // the vessel: 72 water
    m.gate0(23, 27, 2, 2, GB, 1).air(23, 24, 2, 3).fill(23, 23, 2, 1, G);       // valve B: an open vent on the air pipe
    m.fill(40, 19, 2, 2, W).air(42, 4, 2, 17).fill(42, 13, 2, 8, W);            // riser
    m.air(44, 4, 6, 8).fill(44, 3, 6, 1, G).fill(44, 6, 1, 6, S);              // the high basin
    m.goal('W', 45, 6, 5, 6, 12); },
  act: {}, solution: ['B', 'A'], tries: { goOn: ['A'], late: ['A', 'rest', 'B'] } },
];
