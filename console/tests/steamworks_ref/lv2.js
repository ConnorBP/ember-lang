'use strict';
const { M } = require('./sim.js'); const { hearth, boiler } = require('./parts.js');
const { WATER: W, LAVA: L, OIL: O, DIRT: D, CLAY: C, COPPER: CU, GRATE: G, BRICK: X, GA, GB, STONE: S, OBS } = M;
module.exports = [
{ id: 'way_out', hint1: 'WHICH PIPE DOES WATER REACH FIRST?', hint2: 'PRESSURE TAKES THE LOWEST WAY OUT', name: 'EASY WAY OUT', actName: 'FIRST STEAM', digs: 0, clay: 4, gatesUsed: ['B'],
  build(m) {
    boiler(m, 12, 14, 20, 29, 23, 32, 11); hearth(m, 7, 14, 29, 24, 4, 1, 5, GB, 13);
    m.air(34, 19, 7, 2).air(39, 21, 2, 4).fill(39, 25, 2, 1, G);                                // low side pipe down to a grate
    m.air(34, 11, 12, 2).air(38, 13, 8, 5).fill(38, 10, 8, 1, G);                               // the basin
    m.goal('W', 38, 13, 8, 5, 24); },
  act: { side: ['clay', 35, 19], top: ['clay', 35, 11] }, solution: ['side', 'B'], tries: { heat: ['B'], wrongPipe: ['top', 'B'] } },
{ id: 'thin_clay', hint1: 'WHICH PLUG MUST HOLD MORE?', hint2: 'ONE LUMP HOLDS 10. WHAT DOES IT BEAR?', name: 'THIN CLAY', digs: 0, clay: 12, gatesUsed: ['B'],
  build(m) {
    boiler(m, 12, 14, 21, 29, 23, 32, 10); hearth(m, 7, 14, 29, 24, 4, 1);
    m.air(18, 11, 2, 10).fill(18, 10, 2, 1, G);                                                  // roof vent
    m.air(34, 17, 8, 2).air(40, 19, 2, 4).fill(40, 23, 2, 1, G);                                // side pipe
    m.air(34, 10, 12, 2).air(38, 12, 8, 4).fill(38, 9, 8, 1, G);
    m.goal('W', 38, 12, 8, 4, 20); },
  act: { vent1: ['clay', 18, 17], vent2: ['clay', 18, 15], side1: ['clay', 34, 17], side2: ['clay', 36, 17] }, depth: 5, variants: [['vent1', 'vent2', 'side2', 'B']],
  solution: ['vent1', 'vent2', 'side1', 'B'], tries: { moreOnPipe: ['vent1', 'side1', 'side2', 'B'], oneEach: ['vent1', 'side1', 'B'] } },
{ id: 'top_up', hint1: 'IS THERE ENOUGH WATER TO BOIL?', hint2: 'THE FEED PIPE IS ALSO A WAY OUT', mirror: true, name: 'TOP UP FIRST', digs: 0, clay: 0, gatesUsed: ['A', 'B'], twice: 3, depth: 5,
  build(m) {
    boiler(m, 16, 12, 24, 28, 26, 34, 10); hearth(m, 11, 15, 28, 25, 4, 1);
    m.fill(18, 13, 12, 1, G).fill(18, 14, 12, 7, W).air(20, 21, 2, 3).gate0(20, 21, 2, 2, GA, 0); // feed tank, full to its open rim
    m.air(36, 10, 12, 2).air(40, 12, 8, 4).fill(40, 9, 8, 1, G);
    m.goal('W', 40, 12, 8, 4, 16); },
  act: {}, solution: ['A', 60, 'A', 'B'], tries: { fire: ['B'], fireThenFeed: ['B', 60, 'A'], leaveOpen: ['A', 'rest', 'B'], both: ['A', 'B'] } },
];
