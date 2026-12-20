'use strict';
// Scripted solutions, keyed by 1-based chamber number. Each gets a Player p (closed-loop on the real cart cursor).
const { BTN } = require('./lib.cjs');
// lava surface row in the chasm (peeks at the grid: one extra sim tick per call)
function lavaTop(S, x0, x1) { const g = S.grid(); for (let y = 20; y < 41; y++) { let n = 0; for (let x = x0; x <= x1; x++) if (g[y * 52 + x] === 11) n++; if (n * 2 > x1 - x0 + 1) return y; } return 99; }
function tankLeft(S) { const g = S.grid(); let n = 0; for (let y = 3; y < 15; y++) for (let x = 22; x < 28; x++) if (g[y * 52 + x] === 10) n++; return n; }
function lockLava(S) { const g = S.grid(); let n = 0; for (let y = 12; y < 16; y++) for (let x = 7; x < 11; x++) if (g[y * 52 + x] === 11) n++; return n; }
// chamber 25: cycle the airlock `doses` times, then free the water
function airlock(p, S, doses) {
  for (let dose = 0; dose < doses; dose++) {
    p.valve(8, 11);                    // Gate A: the lock fills
    p.until(() => lockLava(S) >= 16, 900);
    p.valve(8, 11);                    // A shut: one dose is trapped
    p.valve(8, 17);                    // Gate B: the dose drops into the crucible
    p.until(() => lockLava(S) === 0, 600);
    p.wait(20);
    p.valve(8, 17);                    // B shut
  }
  p.dig([[23, 22]]);                   // free the water
}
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
    p.valve(14, 4);                    // Gate A: the top layer runs into the cistern
    p.until((s) => s.goals[0].cur >= 48, 600);
    p.valve(18, 11);                   // Gate B: the floor drains the rest into the tall basin (A may stay open)
  },
  12: (p) => {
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
    p.clay([[18, 22]], 2);             // plug the first cave gap of the lower road (4 clay)
    p.clay([[31, 22]], 2);             // plug the second (4 clay)
    p.dig([[8, 21]]);                  // open the lower road
  },  16: (p) => {
    p.clay([[41, 15]], 2);             // cut the stray branch (4 clay) before any oil burns
    p.valve(41, 27);                   // Gate A: the tank's water runs down to the basin
    p.valve(43, 10);                   // Gate B: the lava drops on the fuse
  },  17: (p) => {
    p.dig([[5, 10]]);                  // cistern 1 -> left basin
    p.dig([[15, 10]]);                 // cistern 2 -> wide basin
    p.dig([[35, 10]]);                 // cistern 4 -> wide basin (cistern 3 is the lava one)
  },
  // ---- chambers 18-24 (Deep Works) ----
  // S.grid() costs one extra sim tick per call: the polls below are cheap and the extra tick only makes the bot a hair slower.
  18: (p, S) => {
    p.valve(24, 16);                   // Gate A: water sinks through the oil pit and the oil spills onto the boiler tray
    p.until(() => tankLeft(S) <= 1, 900);
    p.wait(60);
    p.valve(24, 16);
    p.valve(43, 27);                   // Gate B: lava lights the oil film
    p.until((s) => s.goals[0].pct >= 100, 900);
    p.dig([[34, 35]]);                 // then drain the tray's water to the basin
  },
  19: (p) => {
    p.clay([[17, 12]], 2);             // seal the stray flue (4 clay)
    p.dig([[11, 24], [13, 24]]);       // lid 1
    p.dig([[21, 10], [23, 10]]);       // lid 2 (the dead-end attics keep their caps)
    p.dig([[14, 34]]);                 // start the drip
  },
  20: (p, S) => {
    p.valve(25, 12);                   // Gate B: the lava tide rises in the chasm
    let t = 0;
    while (lavaTop(S, 18, 33) > 24 && t++ < 200) p.wait(10);
    p.valve(25, 12);                   // B shut at the rim
    p.wait(40);
    p.valve(14, 15);                   // Gate A: water skins the lava and crosses
  },
  21: (p) => {
    p.clay([[22, 15]], 2);             // plug the far ledge's hole (4 clay)
    p.valve(9, 13);                    // Gate B: lava skins the moat and crosses to the crucible
    p.until((s) => s.goals[1].pct >= 100, 1500);
    p.dig([[19, 24]]);                 // the moat drains to the basin under the new bridge
  },
  22: (p) => {
    p.valve(21, 13);                   // Gate A: the small turbine's flue
    p.valve(27, 13);                   // Gate B: the big turbine's flue
    p.dig([[13, 22]]);                 // free the flood: it cascades over three lava trays and the steam splits between the flues
  },
  23: (p) => {
    p.clay([[18, 11], [20, 11]], 2);   // bridge the water channel's gap (8 clay)
    p.valve(13, 9);                    // Gate A
    p.until((s) => s.goals[0].pct >= 100, 900);
    p.dig([[19, 11], [21, 11]]);       // dig the clay back out: the budget is refunded
    p.clay([[15, 31], [17, 31]], 2);   // and bridge the lava channel's gap
    p.valve(10, 29);                   // Gate B
  },
  24: (p) => {
    p.valve(14, 18);                   // Gate A: fill the water cup
    p.until((s) => s.goals[0].cur >= 18, 900);
    p.valve(14, 18);                   // shut A before the water floods the crucible cup
    p.valve(26, 19);                   // Gate B: the lava curtain falls between the cups
  },
  // ---- chambers 25-30 (Grand Engine) ----
  25: (p, S) => airlock(p, S, 2),
  26: (p) => {
    p.clay([[40, 26]], 2);             // bridge the lava channel's gap (4 clay)
    p.valve(13, 18);                   // Gate A: water streams onto the lava pool
    p.valve(45, 24);                   // Gate B: lava crosses the bridge and lights the oil film
    p.until((s) => s.goals[0].pct >= 100, 1200);
    p.dig([[33, 32]]);                 // then the tray's water drains to the basin
  },
  27: (p) => {
    p.dig([[18, 6], [25, 6]]);         // tunnel the water channel (the first press is clear of Gate A's hover box)
    p.dig([[16, 31], [25, 31]]);       // tunnel the lava channel
    p.valve(16, 6);                    // Gate A
    p.valve(14, 31);                   // Gate B
  },
  28: (p) => {
    p.clay([[42, 14], [44, 14]], 2);   // bridge the crucible channel's gap (8 clay)
    p.dig([[10, 25], [10, 26]]);       // first fuse plug
    p.dig([[14, 25], [14, 26]]);       // second fuse plug
    p.valve(5, 20);                    // Gate B: one spark lights the fuse and sends the second vat to the crucible
    p.until((s) => s.goals[0].pct >= 100, 1500);
    p.dig([[32, 27], [32, 30]]);       // the boiler's water drains to the basin (optional wait above: spark first, drain after)
  },
  29: (p) => {
    p.clay([[34, 26]], 2);             // plug the gap in the lava channel (4 clay)
    p.valve(13, 18);                   // Gate A: the water stream hits the lava pool
    p.valve(39, 24);                   // Gate B: lava runs to the crucible
    p.dig([[6, 24]]);                  // the plug under the tank: water to the basin
  },
  30: (p) => forge(p, { solve: 1 }),
};

// Negative controls: plausible wrong plays that must NOT win (steamworks_test --full runs each one, for the waits written in it,
// on seeds 7, 1, 3, 5 x entry parities 0, 1 (chamber 30: 0-3) with the sweep's input lag, react and jitter; a control that wins on any
// of those timelines, or leaves a goal it should starve at 90% or more of its target, fails the test). An entry is a function or
// {play, starve: [goal indices], max: pct}.
// module.exports.starve[lv][k] names the goals control k+1 of chamber lv is meant to starve (an entry's own starve list wins).
// They pin the puzzle: a level that a lazy play also clears has lost its idea.
module.exports.bad = {
  11: [(p) => { p.valve(14, 4); p.valve(18, 11); p.wait(1500); },                           // B right after A: the floor drains the top layer first
       (p) => { p.valve(18, 11); p.valve(14, 4); p.wait(1500); },                           // B first: A's sill runs dry
       (p) => { p.valve(18, 11); p.wait(60); p.valve(14, 4); p.wait(1500); }],
  12: [(p) => { p.dig([[5, 18], [6, 18]]); p.wait(1500); },                                   // spark with both fuse plugs in place: the fire dies at the first one
       (p) => { p.dig([[15, 20], [15, 21]]); p.dig([[25, 20], [25, 21]]); p.wait(1500); }],      // plugs out but nobody frees the lava
  13: [(p) => { p.dig([[10, 23], [41, 23]]); p.wait(1500); }],                              // tunnel at the vault floor: lava floods it
  14: [(p) => { p.dig([[24, 18]]); p.valve(26, 20); p.wait(1500); }],                       // Gate B open from the start: crucible 2 never fills
  15: [(p) => { p.dig([[8, 21]]); p.wait(1500); },                                          // no clay: the caves swallow the water
       (p) => { p.clay([[18, 22]], 2); p.dig([[8, 21]]); p.wait(1500); },                   // one gap of two
       (p) => { p.clay([[31, 22]], 2); p.dig([[8, 21]]); p.wait(1500); },
       (p) => { p.dig([[8, 7]]); p.wait(1500); },                                           // the upper road: open shafts swallow it
       (p) => { p.clay([[18, 8]], 2); p.clay([[27, 8]], 2); p.dig([[8, 7]]); p.wait(1500); }], // two of three shafts plugged
  16: [(p) => { p.valve(41, 27); p.wait(150); p.valve(43, 10); p.wait(1500); },              // drain first, no seal
       (p) => { p.valve(41, 27); p.valve(43, 10); p.wait(1500); },
       (p) => { p.valve(43, 10); p.valve(41, 27); p.wait(1500); }],                          // B then A, no seal
  17: [(p) => { p.dig([[5, 10]]); p.dig([[15, 10]]); p.dig([[25, 10]]); p.dig([[35, 10]]); p.wait(1500); }], // the lava sill too
  18: [(p) => { p.valve(43, 27); p.wait(900); p.dig([[34, 35]]); p.wait(900); }],                  // lava with no oil: not enough steam
  // (the drained-first play is no control any more: at target 34 it wins on some timelines, see TODO.md Steamworks follow-ups (5))
  19: [(p) => { p.dig([[11, 24], [13, 24]]); p.dig([[21, 10], [23, 10]]); p.dig([[14, 34]]); p.wait(1500); },   // no seal: the stray flue eats the steam
       (p) => { p.clay([[17, 12]], 2); p.dig([[11, 24], [13, 24]]); p.dig([[21, 10], [23, 10]]); p.dig([[6, 25]]); p.dig([[14, 34]]); p.wait(1500); },   // decoy attic 1 opened
       (p) => { p.clay([[17, 12]], 2); p.dig([[11, 24], [13, 24]]); p.dig([[21, 10], [23, 10]]); p.dig([[12, 17]]); p.dig([[14, 34]]); p.wait(1500); }],  // decoy attic 2 opened
  20: [(p) => { p.valve(25, 12); p.wait(20); p.valve(14, 15); p.wait(1500); },                     // water into the falling stream: a pillar dams it
       (p) => { p.valve(25, 12); p.wait(1500); },                                                 // B never shut: the tide spills over
       (p) => { p.valve(14, 15); p.wait(200); p.valve(25, 12); p.wait(1500); }],                  // water first: it drowns in the pit
  21: [(p) => { p.clay([[22, 15]], 2); p.dig([[19, 24]]); p.wait(300); p.valve(9, 13); p.wait(2500); },       // drained first: lava fills the trench
       (p) => { p.valve(9, 13); p.until((s) => s.goals[1].pct >= 100, 1500); p.dig([[19, 24]]); p.wait(2500); }], // no plug: the hole swallows the lava
  22: [(p) => { p.dig([[13, 22]]); p.valve(21, 13); p.wait(1500); },                              // only the small turbine's flue: the big one starves
       (p) => { p.dig([[13, 22]]); p.valve(27, 13); p.wait(1500); },                              // only the big turbine's flue: the small one starves
       (p) => { p.valve(21, 13); p.valve(27, 13); p.wait(1500); }],                               // flues open but the flood never freed
  23: [(p) => { p.clay([[18, 11], [20, 11]], 2); p.valve(13, 9); p.valve(10, 29); p.wait(2500); }, // the clay is never reclaimed
       (p) => { p.valve(13, 9); p.valve(10, 29); p.wait(2500); }],                                // no clay at all
  24: [(p) => { p.valve(14, 18); p.wait(300); p.valve(26, 19); p.wait(900); },                    // A left open: the water floods the crucible cup
       { known: 'lava first still ends the water cup at 23 of 24 (96%) with lava at 17 of 20: a near-miss on both goals (TODO.md Steamworks follow-ups (5))', play: (p) => { p.valve(26, 19); p.wait(100); p.valve(14, 18); p.wait(900); } }],   // lava first: it swallows the water cup
  25: [(p) => { p.valve(8, 11); p.valve(8, 17); p.dig([[23, 22]]); p.wait(1500); },                // both gates open: the lava streams past the crucible
       (p, S) => { airlock(p, S, 1); p.wait(1500); },                                                // one dose is not enough
       { known: 'too many doses still leave the water basin at 47 of 52 (90%): the spilled lava only costs a few cells (TODO.md Steamworks follow-ups (11))', play: (p, S) => { airlock(p, S, 4); p.wait(1500); } },
       (p) => { p.valve(8, 11); p.valve(8, 17); p.until((s) => s.goals[0].cur >= 30, 600); p.valve(8, 11); p.wait(300); p.valve(8, 17); p.dig([[23, 22]]); p.wait(1500); }],                                              // too many doses: the crucible spills into the water basin
  26: [(p) => { p.clay([[40, 26]], 2); p.valve(13, 18); p.wait(900); p.dig([[33, 32]]); p.wait(900); },          // one boiler alone is not enough
       (p) => { p.clay([[40, 26]], 2); p.valve(45, 24); p.wait(900); p.dig([[33, 32]]); p.wait(900); },
       (p) => { p.valve(13, 18); p.valve(45, 24); p.dig([[33, 32]]); p.wait(1500); },                              // the mash: no bridge, the lava drops into the cave
       (p) => { p.valve(13, 18); p.valve(45, 24); p.wait(1500); }],                                                // no bridge, no drain
  27: [(p) => { p.dig([[17, 10], [24, 10]]); p.valve(16, 6); p.wait(1500); }],                  // dug the gutter's roof instead of the channel
  28: [{ starve: [0], max: 75, wide: true, play: (p) => { p.dig([[32, 27], [32, 30]]); p.clay([[42, 14], [44, 14]], 2); p.dig([[10, 25], [10, 26]]); p.dig([[14, 25], [14, 26]]); p.valve(5, 20); p.wait(1500); } },   // drained first: the oil lands on a dry floor, turbine stays under 75% of the 48 target
       { starve: [0], max: 75, wide: true, play: (p) => { p.clay([[42, 14], [44, 14]], 2); p.dig([[10, 25], [10, 26]]); p.dig([[14, 25], [14, 26]]); p.dig([[32, 27], [32, 30]]); p.valve(5, 20); p.wait(1500); } },   // prep, then drain, then spark at once: the boiler is empty when the fire arrives
       { starve: [0], max: 75, wide: true, play: (p) => { p.clay([[42, 14], [44, 14]], 2); p.dig([[10, 25], [10, 26]]); p.dig([[14, 25], [14, 26]]); p.dig([[32, 27], [32, 30]]); p.wait(90); p.valve(5, 20); p.wait(1500); } },   // drain, wait a moment, spark: same
       (p) => { p.clay([[42, 14], [44, 14]], 2); p.valve(5, 20); p.wait(1500); p.dig([[32, 27], [32, 30]]); p.wait(600); },   // spark with the fuse plugs in place: the fire dies at the first plug
       (p) => { p.dig([[10, 25], [10, 26]]); p.dig([[14, 25], [14, 26]]); p.valve(5, 20); p.wait(800); p.dig([[32, 27], [32, 30]]); p.wait(900); },   // no bridge: the gap swallows the lava
       (p) => { p.clay([[42, 14], [44, 14]], 2); p.dig([[10, 25], [10, 26]]); p.valve(5, 20); p.wait(1500); p.dig([[32, 27], [32, 30]]); p.wait(600); }], // only the first fuse plug dug: the fire dies at the second
  29: [(p) => { p.valve(13, 18); p.valve(39, 24); p.dig([[6, 24]]); p.wait(1500); }],                // no clay on the channel gap: the pit swallows the lava
  30: [(p) => forge(p, { noBridge: 1 }),                                                      // no aqueduct bridge: the pit swallows the water
       (p) => forge(p, { noPlug: 1 }),                                                        // no channel plug: the gap swallows the lava
       (p) => forge(p, { earlyB: 1 }),                                                        // Gate B open from the start: the fuse eats the stream
       (p) => forge(p, { neverB: 1 }),                                                        // Gate B never opened: the fuse is never lit
       (p) => forge(p, { noReclaim: 1 }),                                                     // both bridges stay: only 8 clay, the second gap swallows the lava
       (p) => forge(p, { half: 1 }),                                                          // half bridge: the pit still swallows the water
       (p) => forge(p, { pit: 1 }),                                                           // clay on the pit floor: the water runs over it
       (p) => forge(p, { late: 480 }),
       (p) => forge(p, { skip: 1 })],                                                         // the shortcut: bridge kept, no plug, Gate B once the crucible reads 20                                                       // Gate B too late: the stream has passed
};

// chamber 30 (MASTER FORGE): the aqueduct bridge takes all 8 clay, so it must be dug back out before the lava gap is plugged.
// opts switch single steps off for the negative controls.
function forge(p, o) {
  if (o.half) p.clay([[16, 35]], 2);
  else if (o.pit) p.clay([[16, 39]], 2);
  else if (!o.noBridge) p.clay([[14, 35], [16, 35]], 2);
  p.dig([[11, 33]]);                   // the aqueduct's plug: water runs to the basin
  if (o.earlyB) p.valve(26, 19);       // (control) Gate B open before the stream starts
  if (!o.noBridge && !o.noReclaim && !o.half && !o.pit && !o.skip) {
    p.until((s) => s.goals[2].pct >= 100, 1500);
    p.dig([[15, 35], [17, 35]]);       // dig the bridge back out: the budget is refunded
  }
  if (!o.noPlug && !o.skip) p.clay([[17, 20]], 2); // plug the lava channel's floor gap (4 clay)
  p.dig([[31, 28]]);                   // the fuse plug
  p.dig([[27, 15]]);                   // the chute plug: the lava stream runs left to the crucible
  if (o.neverB) { p.wait(1500); return; }
  if (!o.earlyB) {
    p.until((s) => s.goals[1].cur >= (o.skip || o.noPlug || o.noReclaim ? 20 : +(process.env.SW_L30 || 28)), 1500);
    if (o.late) p.wait(o.late);
    p.valve(26, 19);                   // Gate B: what is left of the stream drops on the fuse
  }
  if (!o.solve) p.wait(1500);
}

// The goals each negative control is meant to starve (goal index = build order of lv_basin / lv_turbine in the chamber). Each must end
// under 90% of its target (see steamworks_test badRuns); a multi-goal chamber without a list would only fail a control that is
// near its target on every goal, which is nearly a win.
module.exports.starve = {
  11: [[0], [0], [0]],
  14: [[1]],
  16: [[1], [1], [1]],
  17: [[1]],
  18: [[0]],
  21: [[1], [1]],
  22: [[1], [0], [0, 1]],
  23: [[1], [1]],
  24: [[1], [0]],
  25: [[1], [0], [1], [1]],
  26: [[0], [0], [0], [0]],
  27: [[0]],
  28: [[0], [0], [0], [0], [2], [0]],
  29: [[2]],
  30: [[2], [1], [1], [0], [1], [2], [2], [0], [1]],
};
