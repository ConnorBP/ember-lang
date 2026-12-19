'use strict';
// Scripted solutions, keyed by 1-based chamber number. Each gets a Player p (closed-loop on the real cart cursor).
const { BTN } = require('./lib.cjs');
module.exports = {
  1: (p) => {
    // tunnel through the sandstone wall, then open the lower dirt pocket
    p.dig([[16, 14], [22, 14], [22, 17]]);
    p.dig([[26, 19], [30, 19], [30, 21]]);
  },
  2: (p) => {
    p.dig([[10, 17], [12, 17]]);
  },
  3: (p) => {
    p.dig([[24, 18], [32, 18]]);
    p.until((s) => false, 240);
    p.dig([[16, 13], [16, 15]]);
  },
  4: (p) => {
    p.valve(32, 10);           // Gate B: water to the lava cauldron (steam)
    p.wait(60);
    p.valve(20, 15);           // Gate A: water down the aqueduct to the basin
  },
  5: (p) => {
    p.clay([[21, 19], [23, 19]], 2);   // bridge the aqueduct gap
    p.valve(14, 9);                    // Gate A: lava down the aqueduct to the crucible
    p.dig([[12, 26], [12, 27]]);       // release the clean water to the basin
  },
  6: (p) => {
    p.clay([[20, 11], [20, 13]], 2);   // seal the flue leak
    p.dig([[23, 8], [32, 8], [32, 9], [23, 9]]); // carve the dirt cap
    p.dig([[18, 16], [20, 17]]);       // release the reservoir into the chimney
  },
  7: (p) => {
    p.valve(19, 21);                   // Gate A: water into the waste throat
    p.wait(30);
    p.valve(24, 15);                   // Gate B: lava welds the throat shut, then spills over the weir
  },
  8: (p) => {
    p.valve(13, 13);                   // Gate A: oil over the boiler water
    p.wait(90);
    p.valve(11, 17);                   // Gate B: lava ignites the oil
    p.wait(120);
    p.dig([[34, 25], [34, 27]]);       // drain the boiler to the basin
  },
  9: (p) => {
    p.clay([[17, 7], [18, 7], [17, 9], [18, 9]], 2);
    p.valve(17, 13);                   // Gate A: water onto the reactor lava
    p.dig([[6, 15], [8, 15]]);         // water wing floor to the basin
    p.dig([[43, 15], [45, 15]]);       // lava wing floor to the crucible
  },
  10: (p) => {
    p.valve(32, 10);                   // Gate B: lava onto the oil boiler
    p.dig([[12, 13], [12, 14]]);       // left wing: release the lava
    p.clay([[8, 19], [9, 19]], 2);     // bridge the broken ramp
    p.valve(26, 20);                   // Gate A: water over the molten pit to the basin
  },
  // ---- chambers 11-17 (Foundry Floor) ----
  11: (p) => {
    p.valve(17, 12);                   // Gate A: feed the narrow cistern
    p.until((s) => s.goals[0].cur >= +(process.env.SW_L11 || 30), 600);
    p.valve(17, 12);                   // shut A before the cistern swallows the tank
    p.valve(37, 10);                   // Gate B: the rest fills the tall basin
  },  12: (p) => {
    p.dig([[15, 20], [15, 21]]);       // first fuse plug
    p.dig([[25, 20], [25, 21]]);       // second fuse plug
    p.dig([[5, 18], [6, 18]]);         // the ignition pocket's floor: lava drops onto the oil
  },  13: (p) => {
    // tunnel under the vault: the dig brush is 3 tall, so the cursor stays at y >= 24 beneath the 2-row floor (y 22..23)
    p.dig([[10, 26], [41, 26]]);
  },  14: (p) => {
    p.dig([[24, 18]]);                 // pull the plug: the lava column and then the spout's drip run right
    p.until((s) => s.goals[1].cur >= +(process.env.SW_L14 || 32), 900);
    p.valve(26, 20);                   // crucible 2 is full enough: open Gate B and the rest drops into crucible 1
  },  15: (p) => {
    p.clay([[20, 34]], 2);             // plug the first gap of the long road (4 clay)
    p.clay([[32, 34]], 2);             // plug the second (4 clay)
    p.dig([[8, 33]]);                  // open the lower road
  },  16: (p) => {
    p.clay([[14, 22]], 2);             // cut the stray branch (4 clay) before any oil burns
    p.valve(13, 30);                   // Gate A: the tank's water runs down to the basin
    p.valve(5, 18);                    // Gate B: the lava drops on the fuse
  },  17: (p) => {
    p.dig([[5, 10]]);                  // cistern 1 -> left basin
    p.dig([[15, 10]]);                 // cistern 2 -> wide basin
    p.dig([[35, 10]]);                 // cistern 4 -> wide basin (cistern 3 is the lava one)
  },
};

// Negative controls: plausible wrong plays that must NOT win (steamworks_test --full runs each for 1500 frames).
// They pin the puzzle: a level that a lazy play also clears has lost its idea.
module.exports.bad = {
  11: [(p) => { p.valve(17, 12); p.valve(37, 10); p.wait(1500); }],                          // both gates open: the cistern hogs the tank
  13: [(p) => { p.dig([[10, 23], [41, 23]]); p.wait(1500); }],                              // tunnel at the vault floor: lava floods it
  14: [(p) => { p.dig([[24, 18]]); p.valve(26, 20); p.wait(1500); }],                       // Gate B open from the start: crucible 2 never fills
  15: [(p) => { p.dig([[8, 33]]); p.wait(1500); },                                          // no plugs: the gaps swallow the water
       (p) => { p.clay([[20, 34]], 2); p.dig([[8, 33]]); p.wait(1500); },                   // one plug of two
       (p) => { p.dig([[8, 9]]); p.wait(1500); }],                                          // the short road needs 12 clay
  16: [(p) => { p.valve(13, 30); p.wait(150); p.valve(5, 18); p.wait(1500); },              // drain first, no seal
       (p) => { p.valve(13, 30); p.valve(5, 18); p.wait(1500); },
       (p) => { p.valve(5, 18); p.valve(13, 30); p.wait(1500); }],
  17: [(p) => { p.dig([[5, 10]]); p.dig([[15, 10]]); p.dig([[25, 10]]); p.dig([[35, 10]]); p.wait(1500); }], // the lava sill too
};

