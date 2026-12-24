'use strict';
// PRIMER PIECES: short practice rooms that run on the real simulation. Each has one thing to do, one line of text, the buttons to show,
// and comes right before the first room that needs its rule (before = the room's number, 1-based). They are not chambers: no stars, no
// marks, no par. A piece cannot be lost (the cart restarts it when it stands still without a win) and can be skipped.
// Fields: id, name (menu, at most 14 letters), line (at most 23 letters, plain ASCII), btns (buttons to draw: D = d-pad, A, B), before,
//   cursor [x, y] (where the frame starts), build(m), act, solution (as in the chambers), digs, clay.
const { M } = require('./sim.js'); const { hearth, boiler } = require('./parts.js');
const { WATER: W, LAVA: L, OIL: O, DIRT: D, CLAY: C, COPPER: CU, GRATE: G, BRICK: X, GA, GB, STONE: S, OBS } = M;
module.exports = [
{ id: 'pz_cut', name: 'CUT', line: 'CUT THE PLUG WITH A', btns: ['D', 'A'], before: 1, cursor: [12, 24], digs: 3, clay: 0,
  build(m) {
    m.hold(20);
    m.fill(18, 5, 16, 1, G).air(18, 6, 16, 9).fill(18, 10, 16, 5, W);        // a tank open to the sky, 80 water
    m.fill(24, 15, 2, 3, D).air(24, 18, 2, 6);                                // the plug, the duct under it
    m.air(14, 24, 22, 12);                                                    // the basin
    m.goal('W', 14, 24, 22, 12, 30); },
  act: { plug: ['dig', 24, 16] }, solution: ['plug'], tries: {} },
{ id: 'pz_air', name: 'AIR', line: 'NO AIR IN, NO WATER OUT', btns: ['D', 'A'], before: 2, cursor: [12, 28], digs: 3, clay: 0,
  build(m) {
    m.hold(20);
    m.air(14, 6, 20, 2).fill(14, 8, 20, 5, W).air(8, 6, 6, 2);                // a sealed tank with one thin layer of air, a dead-end bay on its side
    m.air(22, 13, 2, 2);                                                      // the open tap under it
    m.air(12, 15, 24, 10).fill(36, 19, 1, 2, G);                              // the basin, open to the outside through a grate
    m.fill(22, 3, 2, 3, D).air(22, 2, 2, 1).fill(22, 1, 2, 1, G);             // the vent plug in the roof, a short duct to a grate
    m.goal('W', 12, 15, 24, 10, 70); },
  act: { vent: ['dig', 22, 4] }, solution: ['rest', 'vent'], tries: {} },
{ id: 'pz_valve', name: 'VALVE', line: 'PRESS A ON THE VALVE', btns: ['A'], before: 3, cursor: [12, 24], digs: 0, clay: 0, gatesUsed: ['A'],
  build(m) {
    m.hold(20);
    m.fill(18, 5, 16, 1, G).air(18, 6, 16, 9).fill(18, 10, 16, 5, W);        // a tank open to the sky
    m.gate0(24, 15, 2, 2, GA, 0).air(24, 17, 2, 7);                           // valve A under it, the duct
    m.air(14, 24, 22, 12);                                                    // the basin
    m.goal('W', 14, 24, 22, 12, 30); },
  act: {}, solution: ['A'], tries: {} },
{ id: 'pz_clay', name: 'CLAY', line: 'PLUG THE HOLE (B) FIRST', btns: ['B'], before: 3, cursor: [30, 18], digs: 0, clay: 8, gatesUsed: ['A'],
  build(m) {
    m.hold(20);
    m.fill(8, 7, 14, 1, G).air(8, 8, 14, 10).fill(8, 10, 14, 8, W);          // a tank open to the sky
    m.gate0(14, 18, 2, 2, GA, 0).air(14, 20, 2, 2);                           // valve A, the duct
    m.air(14, 22, 26, 2);                                                     // the pipe along the floor
    m.air(24, 24, 2, 4).fill(24, 28, 2, 1, G);                                // a hole in its floor: a side duct to a grate
    m.air(38, 10, 2, 12).fill(38, 9, 2, 1, G);                                // the tube at the end: the water must stand in it
    m.goal('W', 38, 10, 2, 14, 14); },
  act: { hole: ['clay', 24, 24] }, solution: ['hole', 'A'], tries: { valveFirst: ['A'] } },
{ id: 'pz_push', name: 'PUSH', line: 'THE NUMBER IS THE LIFT', btns: ['A'], before: 4, cursor: [20, 20], mirror: true, digs: 0, clay: 0, gatesUsed: ['A'],
  build(m) {
    m.hold(20);
    m.fill(2, 3, 14, 1, G).air(2, 4, 14, 9).fill(2, 8, 14, 5, W);            // a tank open to the sky
    m.gate0(8, 13, 2, 2, GA, 0).air(8, 15, 2, 6);                             // valve A, a duct into a closed cellar
    m.air(4, 21, 14, 5);                                                      // the cellar: a closed space of air
    m.air(18, 23, 11, 2).air(27, 11, 2, 12).air(29, 11, 3, 2);                // an air pipe from the cellar up to the vessel
    m.air(31, 11, 9, 9).fill(31, 13, 9, 7, W);                                // the vessel
    m.fill(40, 18, 2, 2, W).air(42, 8, 2, 12).fill(42, 12, 2, 8, W);          // its outlet and a riser
    m.air(44, 8, 6, 6).fill(44, 7, 6, 1, G).fill(44, 10, 1, 4, S);            // the high basin: its lip is 6 cells above the vessel's water
    m.goal('W', 45, 10, 5, 4, 12); },
  act: {}, solution: ['A'], tries: {} },
{ id: 'pz_steam', name: 'STEAM', line: 'FIRE MAKES STEAM', btns: ['A'], before: 5, cursor: [22, 18], mirror: true, digs: 0, clay: 0, gatesUsed: ['B'],
  build(m) {
    m.hold(20);
    boiler(m, 12, 14, 20, 29, 23, 32, 11); hearth(m, 7, 14, 29, 24, 4, 1, 5, GB, 13);
    m.air(34, 11, 12, 2).air(38, 13, 8, 5).fill(38, 10, 8, 1, G);
    m.goal('W', 38, 13, 8, 5, 16); },
  act: {}, solution: ['B'], tries: {} },
{ id: 'pz_burst', name: 'BURST', line: 'THICKER CLAY HOLDS MORE', btns: ['B'], before: 6, cursor: [24, 12], digs: 0, clay: 8, gatesUsed: ['B'],
  build(m) {
    m.hold(10);
    boiler(m, 14, 12, 22, 29, 24, 32, 10); hearth(m, 9, 16, 29, 25, 4, 1);
    m.air(19, 16, 2, 6).fill(19, 15, 2, 1, G);                                // a vent shaft in the roof, over a grate
    m.goal('P', 16, 23, 1, 1, 10, 12); },
  act: { lump1: ['clay', 19, 20], lump2: ['clay', 19, 18] }, solution: ['lump1', 'lump2', 'B'], tries: { thin: ['lump1', 'B'] } },
{ id: 'pz_wheel', name: 'WHEEL', line: 'STEAM TURNS THE WHEEL', btns: ['A'], before: 8, cursor: [30, 20], mirror: true, digs: 0, clay: 0, gatesUsed: ['B'],
  build(m) {
    m.hold(20);
    boiler(m, 14, 12, 22, 29, 24, 32, 10); hearth(m, 9, 16, 29, 25, 4, 1);
    m.air(20, 17, 2, 5).air(16, 12, 10, 5).goal('T', 17, 10, 8, 2, 20, 8); },
  act: {}, solution: ['B'], tries: {} },
{ id: 'pz_cold', name: 'COLD', line: 'COLD COPPER EATS STEAM', btns: ['A'], before: 12, cursor: [30, 20], digs: 0, clay: 0, gatesUsed: ['A'],
  build(m) {
    m.hold(20);
    m.steam(18, 14, 12, 8, 64);                                               // a closed vessel full of steam at rest
    m.fill(17, 16, 1, 4, CU);                                                 // a copper plate in its wall: plain, nothing touches it
    m.air(13, 16, 4, 4).air(13, 8, 4, 6).fill(13, 10, 4, 4, W).fill(13, 7, 4, 1, G).gate0(13, 14, 2, 2, GA, 0); // a cold tank behind it, open to the sky, shut by valve A
    m.air(18, 26, 12, 2).fill(18, 28, 12, 8, W).fill(17, 26, 1, 2, G).fill(30, 26, 1, 2, G); // a pond open to the outside
    m.air(23, 22, 2, 6).fill(22, 26, 1, 2, S).fill(25, 26, 1, 2, S);          // a straw from the vessel down into the water
    m.goal('W', 18, 14, 12, 8, 8); },
  act: {}, solution: ['A'], tries: {} },
];
