# plan_PINBALL_PHYSICS: a real table under Ember Pinball

Status: built, 2026-12-22, branch `feat/pinball-physics` (the seed fix and the physics are two commits; the board is not
decided, the feel not yet judged). The cart holds the prototype below unchanged (its 600-game runs reproduce exactly on the committed cart:
`/home/connor/music_work/pinball/after_final.txt`; the tests of section 8 are in `console/tests/pinball_test.cjs`). The prototype is a patch on the cart's part files, `/home/connor/music_work/pinball/prototype.patch` (it applies to
2c27980a with `git apply`), and every number here comes from it or from today's cart. The measuring harness is committed:
`console/tests/pinball_bots/`.

**The request** (the user, 2026-12-22, dictated; "end on" = amend, "balance" = bounce, "seated" = seeded): "we need to end on
the pinball game. By the way, we need to reduce the determinism a little bit. Sometimes it gets stuck in a loop where the
bouncers at the bottom keep bouncing it up into the left, and then it comes down and it bounces it up into the left, and it
just keeps going. The force of that balance, for one, should be little bit varied, seated by maybe the normal of the hit. On
the exact trajectory should maybe vary from run to run just a bit, just like if the table had shifted a little, just barely.
Additionally, we need some real forces like a little bit of drag because realistically a pinball machine isn't 100% smooth. It
just gets pretty close, and of course the table is angled. Let's try our best to do a rudimentary model of that physics".

## 1. What happens today (measured)

600 games for each of four simulated players (button masks only, 500 s cap a game): **idle** launches and never flips, **mash**
presses the flippers on a fixed beat, **casual** sees the ball 180 ms late with up to 4 ticks of error, **practiced** 115 ms
late with up to 2. A "lap" is a stretch of path that follows the previous one within 6 px (it may slip in time); a "routine" is
the same sequence of scoring hits again, whatever the exact path.

| today | idle | mash | casual | practiced |
|---|---|---|---|---|
| balls that fly the same lap at least twice | 5.8 % | 12.9 % | **28.6 %** | **37.4 %** |
| ... at least 3 times / 4 times | 1.2 / 0.6 % | 4.3 / 2.2 % | 9.7 / 4.3 % | 13.2 / 5.3 % |
| the same routine 3 times / 4 times / 6 times | 6.7 / 4.2 / 1.5 % | 15 / 10 / 6 % | 31 / 20 / 13 % | 35 / 23 / 15 % |
| share of all ball time spent in laps | 10 % | 18 % | 17 % | 14 % |
| games that were cut at 500 s | 19 % | 22 % | 40 % | 46 % |

There are three separate faults. Pictures: `/home/connor/music_work/pinball/loops_before.png`.

1. **The user's loop.** Right slingshot, left slingshot, right slingshot, up and left into the rune targets, down again to the
   right slingshot: about 90 ticks (1.5 s) a lap. The longest found went round 18 times in 28 s without a flipper touching the
   ball (casual, seed 511, ball 7). Seed 49 (10 laps) was compared with the web module: bit-exact over all 16,218 ticks.
2. **An endless one.** In the left lane the ball lands on the end of the first rune target, which kicks it straight up at 140
   every 35 ticks, for ever, for 100 points times the multiplier (10,300 to 51,400 points a minute). Flipping does nothing; one or two nudges ended it
   in 10 of 10 tries.
3. **Dead balls.** The feed rails end at the flipper pivots, so the ball rolls into a 3 px notch at (43, 228) or (102, 228)
   and lies there: 4.7 % of 2,704 resting starts end that way. Ten flips free 13 of 30 such balls, a nudge the rest; on a
   tilted table nothing does, and the game never ends.

And the launch: with a full pull, 100 games put the ball in only 8 different places after 1 s, and half of them are in **exactly**
the same place after 2 s. On the handheld every start of the program also gives the same random numbers (section 7).

### Why it loops

Two causes, and it needs both. A slingshot tops the ball up to *exactly* 285 along the wall's normal (a rune target to 140), so
whatever the ball brought in is erased and every lap starts alike. And between kicks nothing is lost: today's "drag" is
`v / 256` in whole units, which is zero below 256, so in practice there is almost none. On the new table, with the old kicks *and* no
drag or friction put back, 27 to 30 % of balls loop again; with the old kicks but the losses kept, 0.8 %; with the new kicks
and no drag, 0.8 %.

**Varying the kick alone is not enough.** Today's cart with 4 % of random force and 2 degrees of random angle on every kick:
20.7 % of balls still repeat a lap (34.3 % without, same seeds) and 23 % still repeat the routine three times. The variation the
user asked for is in the model, but the losses and the new kick law do most of the work.

## 2. The table model

Units stay: 256 FP = 1 px, 4 substeps a tick, velocities in whole FP a substep, speed clamp 560 (2.2 px, so no tunnelling).

| constant | value | meaning |
|---|---|---|
| `GRAV_SUB` | 2 (unchanged) | 450 px/s2. A ball is 8 px = 27 mm, so 1.52 m/s2, which is a ball *rolling* (5/7 g sin a) down **12.5 degrees**. A real table stands at 6.5; the game simply runs 1.4 times faster than life, and that speed is the fun of it |
| `DRAG_LIN` | 170 / 65536 a tick | drag in proportion to speed: 0.26 % a tick, 14 % a second |
| `DRAG_ROLL` | 23000 / 65536 a tick | rolling resistance: 0.35 FP a tick against the motion at any speed, 4.4 % of gravity (a steel ball on waxed wood) |
| `REST_FADE`, `REST_MIN` | 46, 10 | bounce = the wall's `rest` minus 46/256 of the impact speed: slingshot rubber (190) gives back 0.74 of a slow hit, 0.53 at 300, 0.35 at 560. Under 10 it does not bounce at all: the ball settles and rolls |
| `MU_STEEL`, `MU_RUBBER` | 18, 64 | friction 0.07 on rails, 0.25 on rubber |
| `SPIN_FADE` | 24 | the playfield takes 1/24 of the spin a tick |

**The slow forces** (`roll_ball`, once a tick) are smaller than one velocity unit, so each ball carries fractions (`fx`, `fy`,
1/65536): `k = DRAG_LIN + DRAG_ROLL / max(speed, 24)`, `f = f - v * k` (plus `g_lean * 256` on x), then `v += f >> 16` and the
rest is kept. A ball in the shooter lane is left alone, so the plunger feels as it does today.

**One contact law** (`bounce`) serves rails, rubbers, targets, bumpers and flippers:

```
fn bounce(b, nx, ny, rest, mu, sx, sy) -> i64 {      // (sx, sy) = speed of the surface; returns the speed into it
    rx = vx - sx; ry = vy - sy; vn = (rx * nx + ry * ny) >> 8;  if (vn >= 0) return 0;
    hit = -vn;  e = (hit >= REST_MIN) ? max(rest + g_rub - ((hit * REST_FADE) >> 8), 40) : 0;
    jn = hit + ((hit * e) >> 8);
    slip = ((ry * nx - rx * ny) >> 8) - spin;  cap = (jn * mu) >> 8;  jt = clamp(-(slip * 2) / 7, -cap, cap);
    spin -= (jt * 5) / 2;
    vx += (nx * jn - ny * jt + 128) >> 8;  vy += (ny * jn + nx * jt + 128) >> 8;  return hit; }
```

2/7 of the slip is what stops the skin of a solid ball, so friction can never add energy, and a ball rolling along a rail
already turns with it and is not braked. **Spin earns its cost**: friction and spin together are
104 units of a 183,000-unit tick, and without the spin friction would brake every ball that rolls along a rail.

**Flippers.** The bat used to jump to full speed, so a ball at rest always left at the first instant and in the same direction;
once the ball rolls smoothly, that sent half of the left flipper's shots to the two lower drop targets and 39 % of the right one's
to one rune target. Now the coil speeds the bat up: 5, 7, 9 ... 16
angle units a substep (`FLIP_START`, `FLIP_GAIN`, `FLIP_TOP`), 13 substeps for the sweep (it was 14.4), so a resting ball is
carried and leaves in mid-stroke. `boost` goes 165 to 125, `rest` 172 rising and 96 still, and the `vsx / 5` carry is gone.
The top shot speed is as today (555 against 554), the median angle 19 degrees (today 22), quartiles 6 and 28 (today 2 and 36).
This is the one part that costs something, see section 6.

**Geometry**, so nothing can lie still:
- Feed rails (20, 214)-(46, 230) and (125, 214)-(99, 230), 4 px higher: flush with the top of the blade, no notch.
- (6, 117)-(10, 124) and (139, 113)-(137, 120): posts over the two target banks.
- (16, 157)-(6, 166), (137, 120)-(129, 165) and (129, 165)-(139, 172): under the runes, a back wall 3 px behind the drop
  targets, and under those. Without the back wall the bank could come up in front of a ball and wedge it, or push it through
  into the shooter lane (both seen in early prototypes).
- A ball found in the lane is made a lane ball again. `MAX_WALLS` 40 to 48 (44 used).

**Cost.** The walls a ball can reach are listed once a tick (`near_walls`: its box grown by 4 substeps at top speed and 4 px),
and the substeps look only at those. With all of the above a tick costs **183,000 units on average instead of 268,000, and
286,000 at worst instead of 455,000** (25,000 ticks of casual and practiced play on the module; the limit is 1,000,000).

## 3. Kickers

- **Slingshots** fire only when struck at 34 or more into the rubber (`SLING_MIN`), and not on the 1/16 next to either post
  (`SLING_POST` 112); a softer touch is just rubber. The coil *adds* to what the rubber gives back: 225 in the middle, falling
  by a parabola to 158 at the last place it fires (`SLING_KICK`, `SLING_ENDS` 100). Off the middle the rubber stands at a
  slant, so the ball is thrown towards the nearer post, up to 5.9 degrees (`SLING_FAN` 30). Random part: +-8 of force (3.5 %)
  and +-6/256 of angle (1.3 degrees).
- **Pop bumpers**: the rubber's bounce (170, with friction, so the angle of arrival counts) plus 215 +-10 straight out, turned
  by up to 1.8 degrees. Today they erase the ball's motion and send it out at 310.
- **Targets do not kick any more**: they are rubber (drops 180, runes 190), and the switch needs a hit of 22 (`TARGET_MIN`). A
  rune cannot score again within 6 ticks. This ends the endless lane.

So the incoming speed, the place and the angle of the hit all change what comes out, as the user suggested, and the random part
stays small. It is not slower for it: leaving a slingshot the median speed is 356 (today 305), a bumper 353 (307), the mean
ball speed 219 (203), and the share of time below 60 falls from 15 % to 8 %.

## 4. The table tonight

`table_setup()`, at every new game and for the title demo, draws from `rnd`:
- `g_lean` 4 to 16, left or right: sideways gravity of 0.2 to 0.8 % of the slope, **0.02 to 0.1 degree**. Never 0, so no ball
  can balance on a point.
- `g_rub` -2 to +2 (of 256) on every bounce, `g_trim[5]` -3 to +3 (1.2 %) on each slingshot and bumper coil.

The same full launch in 100 games: the median ball is 1.5 px from the middle one after 1 s, 37 px after 2 s, 64 px after 3 s
(today 0, 0 and 6.5), in 77 different places at 1 s instead of 8. `launch_spread.png` shows it.

**Fair to scores.** 1,000 casual games with each lean fixed at its limit: mean 162,600 and 170,300 against 166,400 +-4,300 as
drawn, so no difference. All five coils and the rubber at one end together, which happens once in 42,000 games, moves the mean
by 9 %. The game's own luck spreads scores 6 to 1 between the 10th and 90th percentile.

## 5. The guard

**The model alone does it.** Every lap must be paid for by a kick that differs each time, and flight, rails and rubber only take.
Repeats become a rare coincidence instead of an attractor: of 15,792 balls of all four players, 109 fly a lap twice, 3 three
times, none four times. With idle flippers, 19,134 balls: median 3.2 s, 99 % under 9 s, longest 21 s, and each further 5 s takes about 97 %
of those left. The passive table drains every ball: 10,600 resting starts on a 2 px grid, none stuck, longest 9.3 s.

**One safety net, taken from real machines: ball search.** 7 s without a switch and the game fires its coils, that is both
slingshots flash and click and the ball gets a small random push (`ball_search`). It waits while a flipper is held under a
cradled ball, a ball sits on the plunger, or one is in the crucible. It works on a tilted table too, where a dead ball used to
end the game. It did not fire once in 497 minutes of simulated play (longest silence 4.0 s), so nobody should ever see it.

**Tried and dropped: coils that weaken when they fire often** (up to 47 %, a real effect). Balls that repeat a lap,
with and without: 1.4 and 0.9 %. It earns nothing.

## 6. Scores and the board

| median score (10th to 90th) | today, games that ended | new |
|---|---|---|
| idle | 24,700 (14,300 to 59,700) | 15,300 (7,500 to 31,400) |
| mash | 73,700 (24,900 to 160,600) | 23,500 (12,300 to 65,100) |
| casual | 308,100 (106,100 to 861,700) | 147,300 (53,700 to 346,600) |
| practiced | 413,500 (125,600 to 1,040,400) | 266,700 (94,300 to 612,100) |

Typical scores fall by 35 to 70 %, and median ball time goes from 16 to 12 s (casual) and 21 to 16 s (practiced). The left
column leaves out the 19 to 46 % of games that were cut. The skill order stays: a practiced player scores 1.8 times a casual
one (today 1.3).

**Where the drop comes from.** With everything new except the bats (old instant sweep, boost and carry): casual 210,600,
practiced 482,500, balls of 13.8 and 20.1 s. So for the players who flip, the new bats cost 30 to 45 % of the score and the
rest of the model 32 % (casual) or nothing (practiced). The simulated players only try to hit the ball, they never aim, so they
get none of what the new bats offer: the direction of a shot depends on the timing. If the user finds the game too hard, the
bats are the first thing to turn back: `FLIP_START` = `FLIP_TOP` = 11, `boost` 165 and the `vsx / 5` carry. Loops stay away
(0.8 and 1.6 % of balls repeat a lap). The cart has no par constants; the
extra-ball mark (25,000) stays.

**The board needs a decision from the user.** A posted score from the old table may come from the endless lane (up to 3 million
an hour, hands off), and honest play on the new one will not reach it. Recommended: a fresh board. In the cart that is
`lb_board("forge2")` in `boot` and `lb_fetch("")` in the overlay; `leaderboard_test.cjs` 3e (board `main` for every cart) and
the page's score viewer (it asks for `main`) must then learn the name; the old scores stay on the server. The alternative is to
clear `main` on the server and leave the code alone. Until the user chooses, ship with `main` as it is.

## 7. Native: a fresh seed for every cart load (a separate commit)

`pocket_host.cpp` calls `ec_set_seed(opt.seed)` once, with the constant default unless `--seed` is given, and each cold load
restarts from it. So every cart plays the same numbers at every start.

- New header `console/native/cart_seed.hpp`: `bool wants_fresh_seed(headless, seed_given, ticks_given, has_input)` = windowed
  and none of the other three; `uint32_t fresh_seed()` = `std::random_device` (already covered by `glibc_compat.c`, in a `try`)
  mixed through SplitMix64 with `steady_clock`, `system_clock` and a counter, then `& 0x7fffffff | 1`, as the page does.
- `Options` gets `bool seed_explicit`. `pocket_main` keeps `ec_set_seed(opt.seed)` and stores the policy; `load_cart_into_core`
  calls `ec_set_seed(fresh_seed())` before `ec_load` when the policy is on, which covers launches, menu returns, reloads and
  fallbacks. Unless `--quiet`, it prints `SEED <n>` on its own line, so a report can be replayed with `--seed <n>`.
- Unchanged and repeatable: `--headless`, `--seed`, `--ticks`, `--input`, `console_run`, the web tests and all golden hashes.
- Tests: a `cart_seed_test` ctest (the policy table; 1,000 seeds, positive, odd, all different), and in `test_headless.sh`, in
  the existing SIGTERM block: two windowed runs without `--seed` print two different `SEED` lines, one with `--seed 42` prints
  none (control: a build with the policy forced off prints none and fails). `--help` and the guide say what `--seed` does.

## 8. Tests: `console/tests/pinball_test.cjs`

The harness holds the checks and the controls; the test only states limits. It is about 100 s, on the translated cart
(`ember_js.cjs`, an Ember to JavaScript translator for this subset, 30 to 150 times faster than the module), and it proves
that translation first. Each control puts one old fault back into the new cart and must fail its check.

| check (`checks.cjs`) | limit | new | control | today's cart |
|---|---|---|---|---|
| `parity`: every field of every tick, module against translation, 3 x 1,500 ticks, both modules | exact | exact | one constant changed on one side | exact |
| laps, casual + practiced, 40 games each (`measure.one`, 12,000 ticks) | twice < 4 %, 3 times < 0.5 % | 0.4, 0.0 % | `oldLaw`: 27, 13 % | 33, 11 % |
| routine 4 times | < 2 % | 0.2 % | `oldLaw`: 26 % | 23 % |
| idle, 150 games | every ball < 40 s, every game ends | 17.6 s | | 248 s, 27 never end |
| `energyAndWalls`, 400 balls on a dead table: rise of total energy in px of height | < 0.6 | 0.25 | `tooLively` 294, `frictionReversed` 90 | 2.4 |
| ... deepest overlap with a wall, balls in the lane | < 0.4 px, 0 | 0.07, 0 | | 0.12, 0 |
| `drainTimes`, 5 px grid, 1,668 starts | none stuck in 25 s | 0 | `oldRails` 14, `noPosts` 1 | 76 |
| `bankReset`, `cradle`: ticks to drain | < 300, < 200 | 91, 52 | `noBackWall` 1,500, `oldRails` 682 | 77, 900 |
| `shotMap`, 2 seeds, 13 speeds: each of 15 elements hit after a flip; first hits per side | all 15; >= 7 kinds a side | 15; 10, 12 | | 15; 12, 10 |
| `launchSpread`, 60 games: median px at 1 s and 3 s, places at 1 s | < 6, > 25, > 30 | 1.4, 74, 49 | `sameTable`: 8 places | 0, 6.8, 8 |
| units a tick on the module, mean and worst | < 215,000, < 330,000 | 183,000, 286,000 | | 268,000, 455,000 |
| ball search: a ball held still by the test for 7 s is pushed; none in 40 games | | | `SEARCH_TICKS` 10^9 | none exists |

It goes into a wave of `tools/check_console_web.sh` next to `updraft_test`, with its `PASS` line checked.

## 9. Order of work (items 1 to 3 done 2026-12-22; the gate line is `wave2_pinball`)

1. Native seed (section 7), its own commit.
2. The cart: apply the prototype patch (measured, but not yet reviewed by anyone), bundle, `pinball_test.cjs` and
   the gate line. Play it on the web page and on the handheld before going on: the user judges the feel.
3. Rebuild both web modules, check the stamps, re-pin `docs_insert_fuzz_test.cjs` for `ember_pinball.ember`, and the frame hash
   `4a2f580c` in `test_qemu_oldglibc.sh` (tick 55 of the title demo) from a headless x64 build with the same arguments.
4. The board, once the user has chosen (section 6).

If the feel is off, tune in this order: the bats (section 6), `SLING_KICK` and `BUMPER_KICK` (225 to 280 and 215 to 260 were tried: loops stay under
2.4 %), then `DRAG_LIN`. All were tried; none of them brings the loops back on its own.
