'use strict';
// endings.cjs - how a run is lost in each game, and which words say so. Read by first_minute_test.cjs (general.cjs: ending).
//   end    the line that is there when the run is over
//   why    the line that says why (or what to do better)
//   seen   instead of a cause in words: what a person sees at that moment (judged by eye on the pictures, not by the machine)
//   back   the presses that lead back into the game, two at most ('a' if left out)
//   keys, loop, max, inject, saves   how the test gets there: by default the newcomer of general.cjs plays until it happens
// ASCII only.
module.exports = {
  blaze_maze: { end: /DOUSED!/, why: /DOUSED!/, seen: 'the water ghost that touched the flame' },
  cinder_run: { end: /RUN AGAIN/, why: /JUMP THE|TURN IN TIME|STUMBLES LET|SLIDE UNDER|GO ROUND/ },
  drift_rock: { end: /GAME OVER/, why: /GAME OVER/, seen: 'the rock on the ship and the ring of the blast' },
  ember_brawl: { end: /ONCE MORE/, why: /BLOW|GUARD|SIGN|FLAME|CRAWLS|JUMP/, keys: 'wait 60, a 2, wait 60, d 2, wait 20, a 2, wait 90, a 2, wait 120, a 2, wait 9000', max: 9000 },
  ember_pinball: { end: /PLAY AGAIN/, why: /GAME OVER/, seen: 'the ball that rolls out between the flippers', keys: 'wait 60, a 2, wait 60, a 70, wait 200', loop: 62, max: 20000 },
  ember_pong: { end: /DEFEAT/, why: /SCORE 0 - 7|FIRST TO 7/ },
  glasskey_hall: { end: /THE HALL FELL SILENT/, why: /TOO MANY MISSES|CRACK|KEYS/ },
  iron_crater: { end: /DESTROYED/, why: /DESTROYED/, seen: 'the shell that hits the blue tank, and its number' },
  kiln_stack: { end: /KILN FULL/, why: /KILN FULL/, back: ['start'] },
  lantern_cross: { end: /START RETRY/, why: /^(RUN OVER ON THE ROAD|FELL IN THE RIVER|THE TURTLES DIVED|CARRIED OFF THE EDGE|OUT OF TIME)$/ },
  lantern_wall: { end: /THE LANTERN WENT DARK/, why: /THE GLOAM GOT THROUGH/, keys: 'wait 60, a 2, wait 60, a 2, wait 400, start 2, wait 60, a 2, wait 60, a 2, wait 60, a 2, wait 60, start 2, wait 30, a 2, wait 12000', max: 12000 },
  last_ember: { end: /SNUFFED OUT/, why: /^BY AN? / },
  mosskeep: { end: /FALLEN/, why: /KEEP OFF LAVA|STUN THE GUARDS|DASH AWAY/, inject: 'if (g_hp > 1) { g_hp = 1; }' },
  prism_break: { end: /GAME OVER/, why: /GAME OVER/, seen: 'the ball that falls past the bat' },
  ridge_run: { end: /OUT OF FUEL|DRIVER DOWN|RIDE AGAIN/, why: /OUT OF FUEL|DRIVER|CRASH|ROOF/ },
  spire_flight: { end: /OUT OF LIVES/, why: /OUT OF LIVES/, seen: 'the hearts beside the score and what flew into Romi' },
  sunward: { end: /DEFEAT/, why: /THE LAMPS WENT OUT|NO FIGHTER IS LEFT/, keys: 'wait 90, a 2, wait 60, a 2, wait 120, start 2, wait 10, d 2, wait 10, a 2, wait 400', loop: 274, back: ['a', 'a'] },
  tidewatch: { end: /EMERGENCY SURFACE/, why: /OUT OF AIR|HULL GONE/, back: ['a', 'start'] },
  updraft: { end: /SNUFFED OUT/, why: /SNUFFED OUT/, seen: 'the spark that falls below the picture' },
  warmlings: { end: /THE FIRE DIMS/, why: /NOT YET/, back: ['start', 'a'], inject: 'if (g_moves > 1) { g_moves = 1; }' },
  wyrm_grid: { end: /GAME OVER/, why: /HIT |BIT |RIVAL/ },
  ember_spark: { end: /FIRE OUT/, why: /EMBERS FEED IT/, back: ['start'] },
  star_hopper: { end: /ADRIFT!/, why: /ADRIFT!/, seen: 'the hopper that falls into the gap', back: ['start'] },
};
