'use strict';
// PRIMER PIECES: short practice rooms that run on the real simulation. Each has one thing to do, one line of text, the buttons to show,
// and comes right before the first room that needs its rule (before = the room's number, 1-based). They are not chambers: no stars, no
// marks, no par. A piece cannot be lost (the cart restarts it when it stands still without a win) and can be skipped.
// Fields: id, name (menu, at most 14 letters), line (at most 23 letters, plain ASCII), btns (buttons to draw: D = d-pad, A, B), before,
//   cursor [x, y] (where the frame starts), build(m), act, solution (as in the chambers), digs, clay.
const { M } = require('./sim.js'); const { hearth, boiler, pan } = require('./parts.js');
const { WATER: W, LAVA: L, OIL: O, DIRT: D, CLAY: C, COPPER: CU, GRATE: G, BRICK: X, GA, GB, STONE: S, OBS } = M;
module.exports = [
{ id: 'pz_cut', name: 'CUT', line: 'CUT THE PLUG WITH A', btns: ['D', 'A'], before: 1, cursor: [12, 24], digs: 3, clay: 0,
  build(m) {
    m.hold(20);
    m.fill(18, 5, 16, 1, G).air(18, 6, 16, 9).fill(18, 10, 16, 5, W);        // a tank open to the sky, 80 water
    m.fill(24, 15, 2, 3, D).air(24, 18, 2, 6);                                // the plug, the duct under it
    m.air(14, 24, 22, 8);                                                    // the basin
    m.goal('W', 14, 24, 22, 8, 30); },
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
    m.air(14, 24, 22, 8);                                                    // the basin
    m.goal('W', 14, 24, 22, 8, 30); },
  act: {}, solution: ['A'], tries: {} },
{ id: 'pz_clay', name: 'CLAY', line: 'PLUG THE HOLE WITH B', btns: ['B'], before: 3, cursor: [30, 18], digs: 0, clay: 8, gatesUsed: ['A'],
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
    boiler(m, 14, 12, 22, 29, 24, 32, 17); hearth(m, 9, 16, 29, 25, 4, 1);
    m.fill(32, 16, 2, 1, G);                                                                              // the riser ends in a grate
    m.air(20, 17, 2, 5).air(16, 12, 10, 5).goal('T', 17, 10, 8, 2, 20, 8).goal('W', 32, 19, 2, 3, 6); },
  act: {}, solution: ['B'], tries: {} },
{ id: 'pz_cold', name: 'COLD', line: 'COLD COPPER EATS STEAM', btns: ['A'], before: 12, cursor: [30, 20], digs: 0, clay: 0, gatesUsed: ['A'],
  build(m) {
    m.hold(20);
    m.steam(18, 14, 12, 8, 64);                                               // a closed vessel full of steam at rest
    m.fill(17, 16, 1, 4, CU);                                                 // a copper plate in its wall: plain, nothing touches it
    m.air(13, 16, 4, 4).air(13, 8, 4, 6).fill(13, 10, 4, 4, W).fill(13, 7, 4, 1, G).gate0(13, 14, 2, 2, GA, 0); // a cold tank behind it, open to the sky, shut by valve A
    m.goal('W', 18, 14, 12, 8, 6); },
  act: {}, solution: ['A'], tries: {} },
{ id: 'pz_dry', name: 'DRY KETTLE', line: 'FILL IT BEFORE YOU HEAT', btns: ['A'], before: 7, cursor: [30, 24], digs: 0, clay: 0, gatesUsed: ['A', 'B'],
  build(m) {
    m.hold(20);
    boiler(m, 16, 10, 24, 28, 26, 34, 10); hearth(m, 11, 15, 28, 25, 4, 1);  // a small kettle: its two rows of water are not enough
    m.fill(18, 14, 8, 1, G).fill(18, 15, 8, 6, W).air(20, 21, 2, 3).gate0(20, 21, 2, 2, GA, 0); // a feed tank above it, open to the sky, shut by valve A
    m.air(36, 10, 10, 2).air(38, 12, 8, 4).fill(38, 9, 8, 1, G);
    m.goal('W', 38, 12, 8, 4, 12); },
  act: {}, solution: ['A', 60, 'A', 'B'], tries: { dry: ['B'] } },
{ id: 'pz_stone', name: 'STONE', line: 'STOP THE LEAK', btns: ['A'], before: 10, cursor: [30, 30], digs: 0, clay: 0, gatesUsed: ['A'],
  build(m) {
    m.hold(20);
    m.fill(12, 2, 24, 1, G).air(12, 3, 24, 9).fill(12, 4, 24, 8, W).gate0(19, 12, 2, 2, GA, 0).air(19, 14, 2, 6);  // a water tank, valve A under it (it also opens the lava)
    m.air(21, 20, 8, 2).air(29, 20, 20, 8).air(19, 20, 2, 8).fill(19, 28, 2, 1, G);                              // a pipe to the pond, and a leak straight on down to a grate
    m.fill(2, 18, 15, 1, G).air(2, 19, 15, 9).fill(2, 19, 15, 9, L).gate0(17, 21, 2, 2, GA, 0);                  // a lava tank beside the leak: its valve opens with valve A, so the stone does not depend on a timing
    m.goal('W', 29, 20, 20, 8, 50); },
  act: {}, solution: ['A'], tries: {} },
{ id: 'pz_heavy', name: 'LAVA', line: 'ONE BOTTLE, TWO LIFTS', btns: ['A'], before: 11, cursor: [26, 28], digs: 0, clay: 0, gatesUsed: ['A', 'B'],
  build(m) {
    m.hold(20);
    m.steam(20, 8, 12, 6, 320);                                                                         // the bottle: closed, full of steam
    m.gate0(20, 14, 2, 2, GA, 0).gate0(30, 14, 2, 2, GB, 0);                                           // a valve under each end of it
    m.fill(8, 12, 2, 14, S).air(10, 16, 14, 10).fill(10, 20, 14, 6, W).air(8, 24, 2, 2).air(6, 10, 2, 16).fill(6, 20, 2, 6, W).fill(8, 24, 2, 2, W); // the water vessel and its riser
    m.air(6, 6, 10, 4).fill(6, 5, 10, 1, G);                                                             // the water basin over the riser
    m.fill(42, 12, 2, 14, S).air(28, 16, 14, 10).fill(28, 20, 14, 6, L).air(42, 24, 2, 2).air(44, 10, 2, 16).fill(44, 20, 2, 6, L).fill(42, 24, 2, 2, L); // the lava vessel and its riser
    m.air(36, 6, 10, 4).fill(36, 5, 10, 1, G);
    m.goal('W', 6, 10, 2, 3, 6).goal('L', 44, 16, 2, 3, 6); },
  act: {}, solution: ['A', 'B'], tries: { } },
{ id: 'pz_oilfire', name: 'OIL FIRE', line: 'LIGHT THE OIL', btns: ['A'], before: 12, cursor: [26, 32], mirror: true, digs: 0, clay: 0, gatesUsed: ['B'],
  build(m) {
    m.hold(20);
    m.air(14, 20, 14, 8).fill(14, 22, 14, 6, W).fill(28, 26, 6, 2, W).air(34, 10, 2, 18).fill(34, 22, 2, 6, W);  // a kettle and its riser
    pan(m, 14, 13, 28, 10); m.fill(10, 29, 17, 1, O);                                                       // one row of oil under its copper floor
    m.fill(8, 2, 6, 1, G).air(8, 3, 6, 5).fill(8, 6, 6, 2, L).gate0(10, 8, 2, 2, GB, 0).air(10, 10, 2, 19);   // a little lava, valve B, a shaft down to the oil
    m.air(36, 10, 10, 2).air(38, 12, 8, 4).fill(38, 9, 8, 1, G);
    m.goal('W', 38, 12, 8, 4, 12); },
  act: {}, solution: ['B'], tries: { } },
{ id: 'pz_still', name: 'STILL', line: 'STEAM TO THE BASIN', btns: ['A'], before: 13, cursor: [26, 32], mirror: true, digs: 0, clay: 0, gatesUsed: ['B'],
  build(m) {
    m.hold(20);
    m.air(12, 20, 14, 10).fill(12, 24, 14, 6, W); hearth(m, 7, 14, 29, 24, 4, 1, 5, GB, 13);                 // a kettle on a fire
    m.air(26, 20, 24, 2).air(30, 22, 8, 8).fill(30, 30, 8, 1, G);                                          // a gallery over a pit with a grate: no water could cross it
    m.air(40, 20, 10, 10).fill(40, 19, 10, 1, CU).fill(40, 11, 10, 1, G).air(40, 12, 10, 2).fill(40, 14, 10, 5, W); // the basin under a copper roof with a cold tank on it
    m.goal('W', 40, 20, 10, 10, 12); },
  act: {}, solution: ['B'], tries: { } },
{ id: 'pz_suck', name: 'SUCTION', line: 'COOL THE VESSEL', btns: ['A'], before: 14, cursor: [30, 20], digs: 0, clay: 0, gatesUsed: ['A'],
  build(m) {
    m.hold(20);
    m.steam(18, 14, 12, 8, 64);                                               // a closed vessel full of steam at rest
    m.fill(17, 16, 1, 4, CU);                                                 // a copper plate in its wall: plain, nothing touches it
    m.air(13, 16, 4, 4).air(13, 8, 4, 6).fill(13, 10, 4, 4, W).fill(13, 7, 4, 1, G).gate0(13, 14, 2, 2, GA, 0); // a cold tank behind it, open to the sky, shut by valve A
    m.air(18, 26, 12, 2).fill(18, 28, 12, 4, W).fill(17, 26, 1, 2, G).fill(30, 26, 1, 2, G); // a pond open to the outside
    m.air(23, 22, 2, 6).fill(22, 26, 1, 2, S).fill(25, 26, 1, 2, S);          // a straw from the vessel down into the water
    m.goal('W', 18, 14, 12, 8, 8); },
  act: {}, solution: ['A'], tries: {} },
{ id: 'pz_fuse', name: 'FUSE', line: 'SAVE THE OIL', btns: ['D', 'A', 'B'], before: 18, cursor: [26, 22], mirror: true, digs: 0, clay: 4, gatesUsed: ['B'],
  build(m) {
    m.hold(20);
    m.fill(2, 16, 3, 1, G).air(2, 17, 3, 11).fill(2, 18, 1, 1, L).gate0(2, 19, 3, 2, GB, 0).fill(2, 27, 4, 1, O);   // a spark above a pit of oil
    m.fill(5, 26, 31, 1, O);                                                                                  // a fuse of oil along the floor
    m.air(8, 17, 12, 8).fill(8, 25, 12, 1, CU).fill(8, 22, 12, 3, W);                                         // a kettle on the fuse
    m.fill(36, 18, 10, 1, G).air(36, 19, 10, 8).fill(36, 22, 10, 5, O);                                       // a store of oil at its end
    m.goal('P', 14, 18, 1, 1, 20, 8).goal('O', 36, 19, 10, 8, 45); },
  act: { stop: ['clay', 28, 25] }, solution: ['stop', 'B'], tries: { burn: ['B'] } },
{ id: 'pz_oil', name: 'OIL', line: 'CUT AT THE OIL', btns: ['D', 'A'], before: 9, cursor: [26, 18], digs: 2, clay: 0,
  build(m) {
    m.hold(20);
    m.fill(6, 3, 16, 1, G).air(6, 4, 16, 20).fill(6, 14, 16, 10, W).fill(6, 9, 16, 5, O);               // a tank: oil floats on the water
    m.fill(22, 10, 2, 2, D).air(24, 10, 6, 2).air(30, 8, 12, 8);                                         // a plug at the oil, a duct to a cup
    m.fill(22, 20, 2, 2, D).air(24, 20, 8, 2).fill(32, 20, 1, 2, G);                                     // a plug low down, a duct to a grate
    m.goal('O', 30, 8, 12, 8, 24); },
  act: { high: ['dig', 22, 10], low: ['dig', 22, 20] }, solution: ['high'], tries: { low: ['low', 'rest'] } },
{ id: 'pz_hold', name: 'HOLD', line: 'KEEP THE GAUGE UP', btns: ['A'], before: 9, cursor: [30, 18], digs: 0, clay: 0, gatesUsed: ['A', 'B'],
  build(m) {
    m.hold(20);
    m.air(12, 20, 14, 10).fill(12, 24, 14, 6, W); hearth(m, 7, 14, 29, 24, 4, 1, 5, GB, 13);                 // a closed kettle on a fire
    m.air(18, 12, 2, 8).gate0(18, 12, 2, 2, GA, 1).fill(18, 11, 2, 1, G);                                  // a vent in its roof: valve A, open
    m.goal('P', 14, 21, 1, 1, 30, 12); },
  act: {}, solution: ['B', 'A'], tries: { open: ['B'] } },
{ id: 'pz_again', name: 'CUT CLAY', line: 'CUT THE CLAY PLUG', btns: ['D', 'A'], before: 8, cursor: [14, 24], mirror: true, digs: -1, clay: 0,
  build(m) {
    m.hold(20);
    m.fill(18, 5, 16, 1, G).air(18, 6, 16, 9).fill(18, 10, 16, 5, W);        // a tank open to the sky, 80 water
    m.fill(24, 15, 2, 4, C).air(24, 19, 2, 5);                                // a plug of clay, the duct under it
    m.air(14, 24, 22, 8);                                                    // the basin
    m.goal('W', 14, 24, 22, 8, 30); },
  act: { d1: ['dig', 24, 16], d2: ['dig', 24, 18] }, solution: ['d1', 'd2'], tries: {} },
];
// the order of the list (by the room a piece comes before, then as written here), the save bit of every piece (the first nine keep their bits from
// the first build, so that saves of that build keep what they have seen), and the rule each piece ends on (at most 32 letters)
const META = {
  pz_cut: { bit: 0, rule: 'CUTTING DIRT LETS WATER RUN' },
  pz_air: { bit: 1, rule: 'NO AIR GETS IN: FLOW STOPS' },
  pz_valve: { bit: 2, rule: 'A VALVE OPENS AND SHUTS' },
  pz_clay: { bit: 3, rule: 'CLAY PLUGS A LEAK: SEAL FIRST' },
  pz_push: { bit: 4, rule: 'PRESSURE N LIFTS WATER N CELLS' },
  pz_steam: { bit: 5, rule: 'FIRE MAKES STEAM, STEAM PUSHES' },
  pz_burst: { bit: 6, rule: 'THICK CLAY HOLDS MORE PRESSURE' },
  pz_dry: { bit: 9, rule: 'NO WATER LEFT, NO STEAM' },
  pz_wheel: { bit: 7, rule: 'THE WHEEL TAKES STEAM ABOVE 8' },
  pz_again: { bit: 10, rule: 'A CUTS CLAY AS WELL AS DIRT' },
  pz_oil: { bit: 11, rule: 'OIL FLOATS: THE MOUTH TAKES IT' },
  pz_hold: { bit: 12, rule: 'HOLD IT UNTIL THE RING FILLS' },
  pz_stone: { bit: 13, rule: 'LAVA ON WATER TURNS TO STONE' },
  pz_heavy: { bit: 14, rule: 'LAVA RISES ONLY HALF AS HIGH' },
  pz_cold: { bit: 8, rule: 'COLD COPPER EATS STEAM' },
  pz_oilfire: { bit: 15, rule: 'LAVA LIGHTS OIL, FIRE BOILS' },
  pz_still: { bit: 16, rule: 'STEAM CROSSES WHERE WATER CANNOT' },
  pz_suck: { bit: 17, rule: 'COOLING STEAM SUCKS WATER UP' },
  pz_fuse: { bit: 18, rule: 'FIRE RUNS ON OIL, CLAY STOPS IT' },
};
const LIST = module.exports;
module.exports = LIST.map((P) => Object.assign({}, P, META[P.id])).sort((a, b) => a.before - b.before || LIST.findIndex((x) => x.id === a.id) - LIST.findIndex((x) => x.id === b.id));
