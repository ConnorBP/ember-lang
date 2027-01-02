# WILDFIRE KARTS: the design

A kart race for Ember Pocket: one cup of four tracks, eight drivers from the Ember world, a drift that has to be earned, four things to
throw. Complete and small. A cup takes about eight minutes.

| What | Where |
|---|---|
| Pictures of every screen, all tracks, all drivers, all things | `docs/planning/wildfire_karts/screens.png`, `laps.png`, `drivers.png`, `things.png` |
| The race in whole numbers, without pictures: physics, rivals, items, cup | `docs/planning/wildfire_karts/race_model.cjs` (Node, writes nothing) |
| Art, colours, view, HUD and every screen as Ember code | `console/carts/wildfire_karts/*.ember` |
| Start logo | `assets/logos/wildfire_karts/*.png`, `title_logo.ember` (made by `tools/make_title_logos.cjs`) |

`main.ember` in the cart's folder is a **look book**: it drives a camera round the tracks and shows every screen with invented numbers.
Open it first (LEFT and RIGHT change the track, UP and DOWN the page, A is faster, B shows the drift). **The builder replaces `main.ember`
and adds the race; every other file is meant to stay.**

What the builder writes: `race.ember` (karts, drift, items, rivals), `game.ember` (modes, cup, saves), `audio.ember`, `scoreboard.ember`
(a copy of `console/shared/scoreboard_v3.ember`: the game calls `palette`), `main.ember`. Files stay under 600 lines.

---

## 1. What the player does

The kart drives by itself. You steer, brake, drift and throw.

| Button | Does |
|---|---|
| LEFT, RIGHT (the left stick drives the same bits by itself) | steer |
| DOWN | brake: slows, and turns the nose in |
| B held, with LEFT or RIGHT | drift that way until B is let go |
| A | use what you carry |
| START | pause |
| R1, X | the same as B, A where a pad has them. Not L1: with R1 it changes the screen's look |

At every moment there is one question on the screen and it has an answer the player can see:

1. **On a straight:** which lane? Lanterns, a pad, a barrel, a briar, and the side from which the next corner is easy.
2. **A corner board appears** (top middle, and beside the road): how do I take it? The board says it, section 3.
3. **In a drift:** let go now, or hold for the next colour of sparks?
4. **Carrying something:** now, or when somebody is in my lane?
5. **A red box at the foot of the screen:** a fireball comes from there. Change lane, let a briar fall, or put up the bell.

---

## 2. Units and the tick

Everything is `i64`; Ember and the model divide the same way (towards zero). The model is the reference: function `step` is one kart, one
tick; port it line by line and compare.

- Along the road: 1/256 unit. A segment is 200 units, a lap 105 to 131 segments. Top speed 14 units a tick (3,584 in 1/256).
- Across the road: lanes, -1000 to 1000 is the road, + is right. The kerb goes on to 1120 but counts as road's edge: past 1000 is grass. 1700 is a wall
  that takes 3 percent of the speed a tick.
- The camera is 280 units behind the player and at 7/8 of their lane; it leans 10 pixels into a drift (one pixel a tick).

One tick, in this order: input; for each kart `step`; laps and finish; pads, ice, barrels, fire; lanterns; using items; fireballs and
briars; bumps; places; then drawing.

`step`, in words (constants in the table `N` of the model):

| Rule | Number |
|---|---|
| Pull | `(ACC * (4/3 target - speed)) / target` a tick, ACC 44 (by driver 36 to 52): full speed after about 2 seconds |
| Brake, over the limit, over the limit on grass | -64, -14, -36 a tick |
| Steering | the wheel runs from -16 to 16, 4 a tick; full lock moves 30 lanes a tick at top speed (28 to 31 by driver), **10 more while braking** |
| **A bend pushes outwards** | `bend * 1.6 * speed * speed` (speed as a share of the top): it grows with the square, so a little slower holds a lot more |
| The inside is shorter | the way along grows by `lane * bend / 1000 / 800` of the speed: 3 percent on the inner edge of a hairpin |
| Grass | at most 45 percent speed, ends a push |
| Push (drift, pad, pepper, good start) | at most 124 percent speed, +90 a tick while under it |

### The drift

1. B and a direction, above 45 percent speed, not on ice, not in the grass: the kart hops (6 ticks, 4 pixels, picture only) and turns side on.
   A drift ends a push that still runs.
2. **For 9 ticks the tail swings outwards**, 10 lanes a tick: a kart needs a width of room on the outside. Let go in these ticks and nothing is lost.
3. Then the kart turns in by itself, 27 a tick; the d-pad adds or takes 20. Top speed 95 percent.
4. Sparks gather 3 a tick, **only in a bend of 18 or more that goes the same way** (boards with two or three arrows). On straights, in gentle
   bends and on ice nothing gathers, so there is no reason to wiggle.
5. Let go of B: with 120 sparks (orange) a push of 32 ticks, 210 (gold) 58 ticks, 300 (violet) 92 ticks. **With fewer than 120 the kart
   stumbles**: 86 percent speed, a grey puff.
6. Grass or a hit ends the drift with nothing.

---

## 3. The corners: why drifting and braking are a real choice

Four kinds of corner, each with its own board, always in the same colour. The board stands 500 units before the corner on its outside; the
same board shows at the top of the screen from 1,500 units on (1.8 seconds), with a bar that runs out until the corner begins and turns
amber for the last 500.

| Board | Bend | Flat out | Brake | Drift | What the player learns |
|---|---|---|---|---|---|
| one arrow, white: BEND | 13 to 15 | **0** | 0 to 14 | +11 to 14 | nothing to win: overtake and throw here |
| two arrows, amber: CORNER | 23 to 26 | 1 to 3 from the inside or middle, grass from outside | 0 to 15 | **-15** | drift, or go in on the inside and stay flat |
| three arrows, red: HAIRPIN | 31 to 34 | +60 to 101 | +13 to 45 | **-13 to -16** | drift with room, brake without |
| two opposite arrows, violet: ZIGZAG | 42 to 44, twice 3 segments | **+1 through the middle** | +9 to 20 | +6 to 7, no sparks | line up early and go straight through |

(ticks lost or won against a straight road of the same length; `node race_model.cjs`)

The hairpin is where the choice lives. It depends on **where you are when the board turns amber** (`node race_model.cjs lanes`):

| Hairpin on HEARTH LANE, entered from | outer edge | -500 | middle | +500 | inner edge |
|---|---|---|---|---|---|
| braking | **55** | 39 | 24 | 12 | 14 |
| drifting | 104, of it 125 ticks in the grass | **-15** | **-16** | **-16** | **-16** |

So the drift is the better way, and braking is the right way when

- you come in on the outer edge (the tail would swing into the grass);
- a kart, a briar, a barrel or a burning vent stands where the tail would go: in a drift you can only choose between turning much and turning little;
- there is ice (no sparks, 40 percent steering);
- you were just hit and are slower than 45 percent.

And in the drift the player decides once more, **when to let go**: violet is the longest push, but it needs nearly the whole corner. Where a zigzag
follows at once (the first corner of LOTUS PIER, the fourth of WILDFIRE RIM) it eats the push: letting go at gold is just as fast and leaves time to
get to the middle.

No other rule or picture may weaken this: do not make the grass faster, do not let sparks grow on straights.

---

## 4. Four things from the lanterns

Rows of three lanterns (lanes -560, 0, 560) hang over the road, four or five rows a lap. Driving through one (60 units, 200 lanes) puts it
out for 200 ticks; for 45 ticks pictures run through the frame top right, then you have it. While you carry something lanterns stay lit for others.

| Thing | Plain | Gold frame and plus |
|---|---|---|
| HOT PEPPER | push for 60 ticks | 120 ticks, and grass does not slow you |
| FIREBALL | rolls ahead in your lane, 20 units a tick, for 240 ticks | 360 ticks, and moves up to 6 lanes a tick towards the kart ahead |
| BRIAR | lies 110 units behind you until somebody takes it; eight on the track at most, the oldest goes | three side by side, 330 apart |
| BELL GLASS | stops one hit within 300 ticks | 480 ticks, and karts you touch are hit |

Odds by place (`ITEM_ODDS` in `tracks.ember`): the first gets briars and bells and never gold, the eighth mostly peppers and fireballs, three in four gold.

**A hit** turns the kart round for 46 ticks (poses 0, side, 0 mirrored, side mirrored, 6 ticks each), cuts speed to 45 percent and holds it at 30.
For 100 ticks after that nothing hits again (the kart blinks: draw 2 of 4 ticks). A bell takes the hit instead: glass splinters, 40 ticks safe.
A fireball and a briar put each other out.

### Every hit has a warning and an answer

| Danger | Warning | Answer |
|---|---|---|
| Fireball from behind | from 1,200 units (3 seconds): a red box at the foot of the screen exactly under the lane it comes in, blinking faster as it nears (`hud_behind`), and a beep at every blink | change lane by a kart's width; the gold one follows, so swerve late, when it is under 250 units away; a briar or a bell also stop it |
| Briar | violet, no other thing on the road is; seen from 1,200 units | steer round it |
| Barrel | rolls edge to edge in 150 ticks and back; seen from 2,000 units; rumbles louder the nearer | go behind it, not in front |
| Fire | 90 ticks smoke, **45 ticks glow**, 45 ticks burn | pass while it smokes, or on the other lane |

Fair play, all in the model: nobody aims at the player for the first 8 seconds, never two balls at once, not for 6 seconds after a hit; a rival throws only from
600 units or more behind the player (100 ticks of warning) and drops no briar less than 600 units in front of them.

---

## 5. The four tracks

All data is in `console/carts/wildfire_karts/tracks.ember`: runs, boards, lanterns, things, maps, times to beat. That file is the output of
`node race_model.cjs data`; change the model and write it again, never by hand. Each track teaches one thing and has one danger of its own.

| # | Track | Lap | Corners in order | Its own | Time to beat |
|---|---|---|---|---|---|
| 1 | HEARTH LANE, a clear morning, cottages and apple trees | 105 segments, 25 s | bend L, corner R, bend L, hairpin R, corner L | three pads that push (the others have two each); no danger. Teaches the drift: one hairpin after a long straight | 1:16.0 |
| 2 | LOTUS PIER, planks over a marsh at dusk | 126, 30 s | corner R, zigzag, hairpin L, bend R, corner L, zigzag, hairpin R | four barrels on the straights | 1:34.0 |
| 3 | FROSTBELL PASS, a winter night | 126, 30 s | hairpin R, corner L, corner R, zigzag, bend L, hairpin L, hairpin R | ice: on the inside of a corner, right across before the zigzag (line up **before** it), on the inside of the last hairpin | 1:31.0 |
| 4 | WILDFIRE RIM, the crater's edge | 131, 31 s | hairpin L, zigzag, hairpin R, corner L, zigzag, hairpin L, corner R, hairpin L | seven fire vents: two pairs take turns, the last pair burns together: go through the middle | 1:40.0 |

Three laps each. A good race is 72 to 95 seconds. The road, its bands, kerbs, planks and the start gantry come from `view.ember`; scenery is placed
there too, the same on every lap.

---

## 6. The eight drivers

| # | Driver | Seen from behind | Kart | Speed, pull, turn | As a rival |
|---|---|---|---|---|---|
| 0 | ROMI, the fairy | orange hair, two wings | light blue (colour 15 is theirs alone) | 100, 44, 30 | drifts what is worth it; the one to beat |
| 1 | WICK, the candle | flame on a block of wax | yellow | 99, 48, 30 | drifts hairpins, brakes corners |
| 2 | TUCK, the turtle | wide shell | green | 98, 50, 31 | hardly ever gets a corner wrong |
| 3 | COIL, the wyrm | two horns | violet | 100, 42, 31 | drifts everything, bends too: watch it stumble |
| 4 | CLINKER, the coal | a ring of flames on black | red | 101, 44, 29 | throws first |
| 5 | NIX, the ghost | white, a curl on top | white | 99, 52, 30 | outer lanes, many mistakes, back at once |
| 6 | KETTLE | lid, spout, handle | orange | 102, 40, 29 | never drifts, brakes late |
| 7 | CAIRN, the stones | a heap with a sprout | dark | 103, 36, 28 | fastest, slow to start |

The player takes any of them; the other seven are the rivals. Differences are small on purpose: a choice of taste, not of winning.

**Rivals obey the same rules as the player**: the same `step`, with inputs from the model's `drive` and `race`. They see the next board, have a
lane of their own, get 12 to 34 corners in a hundred wrong (too late and wide, let go too soon, brake far too much), answer to briars, barrels, fire and
balls as often as their skill says, and use items by the rules in `race`. A kart that finished rolls on in the middle lane.

The band: a rival's top speed changes with its distance to the player, one thousandth for 50 units, at most +3 percent when behind, -5 percent when ahead.
`form` (0 to -5 percent) spreads the field so the last places are not all the player's.

| Heat | Rival speed | Mistakes | Open |
|---|---|---|---|
| WARM | 98 percent | +8 in a hundred | from the start |
| WILD | 102 percent | -4 in a hundred | after a place among the first three of a WARM cup |

What that gives, 40 cups of each kind of player in the model, place in the cup:

| Player | WARM | WILD |
|---|---|---|
| never brakes, never drifts | 7.5 | 8.0 |
| brakes, never drifts | 2.3 | 6.7 |
| drifts the hairpins, misses one in four | 1.3 | 3.4 |
| reads the boards | 1.0 | 1.2 |

This is the difficulty curve: the first cup is lost by the player who only steers, reached by the one who brakes, won by the one who drifts; the second
cup asks for all of it. People are slower than the model: if three of four first cups by hand end behind sixth, set WARM to 97.

---

## 7. A race from start to end

1. **Card NEXT RACE** (`card_next` over the live, driverless road of that track, slowly moving): number of the race, the track's name, map, time to beat,
   your best, the flames you have, and **NEW**: the one thing to know. A.
2. **Start** (`draw_lamps`, `start_tip`): eight karts on the grid (`GRID_AT`), the winner of the last race last; in the first race
   the player is eighth, so every place is a gain. Lamps red at tick 45, 90, 135, green at 180. **Press B from 14 ticks before to 10 after green: a push of 45 ticks.** Pressed earlier (after the first lamp):
   the engine coughs, no pull for 35 ticks. Rivals start 4 to 17 ticks after green. The tip shows until green, each only until it was read in two races.
3. **The race.** HUD: place and lap top left, next corner top middle, what you carry top right with a red A when it can be used, time under it, the lap as a
   line with all eight karts at the foot.
4. **What is said** (`hud_say`, 90 ticks, one at a time, newest wins): lap 2: LAP 2 and your lap time; lap 3: FINAL LAP and the distance to the kart ahead
   or behind; the first time ever you get a thing: its name and what A does with it (110 ticks); a place won or lost only pops the number (`pop`).
5. **The line.** Third crossing after the start's: ST, ND, RD or TH large, a fanfare for the first three, the kart drives on by itself. After 150 ticks
   A goes on, after 360 it goes on by itself. Karts still under way get `now + distance left / (92 percent of their top speed)`.
   When all seven rivals are in and the player is not, a 20 second count runs, then the player is eighth.
6. **Result** (`card_table(false)`): rows come in from the eighth to the first, 6 ticks each, points at the right, and under it the coach.
7. **Flames** light one after the other over the result if new ones were won. Then the **cup table** (`card_table(true)`) with arrows for places won and lost,
   and at its foot **what comes next**: the next track and its danger.

**The coach** says one true thing, the first that fits (at most 38 letters a line):

| When | Line 1 | Line 2 |
|---|---|---|
| more than 5 s in the grass | `n S IN THE GRASS.` (SNOW, ASH, WATER by track) | RED BOARD: HOLD B, OR BRAKE EARLY. |
| 3 hits or more | HIT n TIMES. | A RED BOX BELOW? CHANGE LANE. |
| 3 stumbles or more | n DRIFTS LET GO TOO SOON. | WAIT FOR THE SPARKS. |
| fewer pushes than a third of the amber and red boards passed | n PUSHES WON, m WERE THERE. | DRIFT AT AMBER AND RED BOARDS. |
| not first | WELL DRIVEN. n S WERE MISSING. | HOLD B UNTIL THE SPARKS ARE VIOLET. |
| first | YOU WON BY n S. | (the time to beat, if it was missed) |

---

## 8. The cup, the end, and what stays

Points 10, 8, 6, 5, 4, 3, 2, 1. Equal points: the better total time is ahead. After race 4: podium, then **why**.

- **Podium** (`card_podium`): the first three on their blocks, confetti; the player hops if among them, else stands in the front row on the left.
- **Why** (`card_why`): place, points, how many were missing to whom, a row per race with place, seconds in the grass, hits and pushes (what cost
  most is red), and NEXT TIME: the coach's line of the worst race.
- **Ending**, first three only, over the evening road of the title: three lines, then the title.
  1st: THE LAST LANTERN OF THE RIM IS LIT. / ALL NIGHT THE EIGHT DRIVE HOME BY IT. / THE CUP BURNS ON YOUR SHELF.
  2nd and 3rd: THE CUP WENT TO (name). / BUT THE WHOLE ROAD KNOWS YOUR KART NOW. / NEXT SUMMER, THEN.
  The first time also: THE WILD CUP IS OPEN.
- **Three flames for every track** (twelve): WIN (first), TIME (faster than the time to beat), CLEAN (less than one second in the grass). They count
  in cups and single races, in both heats. With all twelve the exhaust flame of the player's kart is violet for good.

Save (64 slots; 58 to 63 belong to the scoreboard, 54 to 57 to the test harness):

| Slot | What |
|---|---|
| 0, 1 | magic 0x574B31, version |
| 2, 3 | driver, heat last chosen |
| 4 | bits: WILD open, tips read (2 each), things explained (4), the cup under way was begun since LAST CALL is told from a finish (13), LAST CALL ended a race of it (14), the tracks that were driven (15 to 18) |
| 5 | cup under way: 0 none, else next race 1 to 4; + 8 for WILD; + 16 * driver |
| 6 to 13 | cup points by driver |
| 14 to 21 | cup times by driver, ticks |
| 22 | order of the last race, 3 bits each |
| 23 | ticks already driven in a race that was broken off; while a race of a cup runs, its clock up to 20 seconds ahead (below) |
| 24 to 27 | per race of this cup: place, grass seconds, hits, pushes packed 4, 10, 6, 6 bits |
| 28 to 31, 32 to 35 | best race, best lap |
| 36 to 39 | flames |
| 40, 41 and 42, 43 | best cup time and best cup place, WARM and WILD |
| 44 | checksum (a wrong one starts a new save) |

Saved before each race and after it, so GO ON on the title returns to the card NEXT RACE. **The clock cannot be cheated:** START AGAIN and LEAVE THE CUP add the ticks
already driven to slot 23, which counts into the cup time. For a console that is switched off the slot is written ahead of the clock: 1,200 ticks more than were driven, at green, every
1,200 ticks and at every lap line. So it costs up to 20 seconds and never gives any back (until 2027-01-01 only the lap lines wrote it, and whoever switched off in the first lap lost nothing).
A new cup over one under way asks first; NO is preselected.

---

## 9. Every screen

| Screen | Function | Colours and pictures | Buttons |
|---|---|---|---|
| Title | `card_title` | `pal_menu`, `title_logo_load`, road of track 0 with the karts | UP, DOWN, A; LEFT, RIGHT the heat once WILD is open; SELECT the scoreboard |
| Who drives | `card_driver` | `pal_cards`, `art_faces` | LEFT, RIGHT, A, B back |
| Next race | `card_next` | `pal_track`, race art | A |
| Start and race | `draw_lamps`, `start_tip`, HUD | `pal_track`, race art | section 1 |
| Pause | `card_pause` over the still race (no `light()`: its first call costs a second plane from then on) | as the race | UP, DOWN, A, START on |
| Result, cup table | `card_table`, `card_coach`, `card_flames` | `pal_cards` (kart pictures 31 to 38 are always there) | A (first press shows all rows) |
| Podium, ending | `card_podium` | `pal_cards`, `art_faces` | A after 90 ticks |
| Why | `card_why` | `pal_cards` | A |
| Records | `card_records` | `pal_cards` | B; LEFT, RIGHT nothing |
| How to drive | `card_how` | `pal_cards`, `art_road`, `art_signs` | A, B |
| One race | choose a track with LEFT, RIGHT on `card_next` (its first line reads ONE RACE); a track opens once it was driven in a cup | | A, B |

Sprite slots: 0 to 38 karts, loaded once at the start and on a hot swap. **39 to 63 is a bank every screen loads when it opens**: the logo (40 to 52),
the faces (40 to 47), or the race (40 to 47 things, 48 the chevron of the boards, 49 to 55 and 39 the large masters of the track's two kinds of scenery,
56 to 63 its smaller ones and its danger). Load only on opening, never each tick.

**The view has one perspective** (`view.ember`, `things.ember`). A thing at distance z (counted in 1/256 unit ahead of the camera) stands 21280 / z rows below
the horizon and is as large as that row says: `size(v, row)` is v pixels beside the player (row 76). Places are 1/256 pixel and are rounded once, at the end; the
bend is added up exactly from the camera on. The pictures are stretched into the thing's box with `spr_fit`; there are two to four masters of a thing, drawn
as the same thing, and it changes from one to the next where both have nearly the same size. Sizes beside the player, in pixels: kart 28 x 29, cottage 72 x 60, apple
tree 64 x 80, lantern post 29 x 60, reeds 56 x 40, pine 58 x 80, bell 40 x 62, burning tree 64 x 80, basalt 58 x 63, corner board 48 x 39, lantern 24 x 33, barrel
30 x 21, fire 28 x 56, briar and ball 18 x 18, gantry 178 x 114. A thing is drawn until it has left the picture; one that would hide the player's kart from in front
(beside the road, or a fire one drives through) is drawn as a chessboard. A new thing needs only its size here and its masters.

Colours: `palette` once per opening. The title's palette must stay the first `palette(` in `colours.ember`: the logo tool reads it from there.
Ten slots never change, so a driver looks the same everywhere. The word for the ground beside the road is grass, water, snow, ash by track.

Poses of a kart: wheel at 8 or more of 16: steering; drift: drift pose, mirrored to the right; hit: as in section 4. Rivals the same, from their own
wheel. `wheel` counts up with speed so the tyres roll. The hop only lifts the picture, the shadow stays.

---

## 10. The first two minutes

- **0:00** The logo burns over a night road, the eight karts drive on it. THE CUP is preselected.
- **0:05** A. WHO DRIVES? Romi is preselected; a face, three bars and one line per driver.
- **0:12** A. RACE 1 OF 4, HEARTH LANE, the map, 1:16.0 to beat, NEW: ARROWS ON THE ROAD PUSH YOU. RED BOARDS: HOLD B AND DRIFT.
- **0:18** A. The grid, lamps. THE KART DRIVES BY ITSELF. PRESS B AS THE LAMPS GO GREEN.
- **0:21** Green. Eighth of eight. A long straight, and on it the first row of lanterns: the frame flickers, HOT PEPPER, A: A LONG PUSH. The first use
  overtakes somebody.
- **0:27** A white board: a gentle bend that needs nothing but steering. The first corner cannot go wrong.
- **0:30** An amber board, and a pad just before it on the outside: the push is tempting and leads to the wrong side. The first small lesson.
- **0:34** Lanterns, a white bend, lanterns again, then **the red board**. Braking works, B works better. First sparks, first push.
- **0:47** The line, LAP 2. 25 seconds a lap: the second time through, every corner is known.
- **1:12** FINAL LAP, the music goes up a step. **1:38** The line. Place, fanfare, the kart rolls on.
- **1:42** Result, points, the coach's one line. **1:50** Cup table: NEXT: LOTUS PIER. BARRELS ROLL ACROSS THE PIER.

What brings the player back: twelve flames, each with a clear way to it; the WILD cup; the best cup time and its board; eight karts that feel
a little different; and a coach who says what the next cup needs.

---

## 11. Sound

Six tunes in the console's tune text, own melodies, all checked by `cart_tunes_test`:

| Tune | Mood | Start values |
|---|---|---|
| title | the logo's swagger | E minor pentatonic, tps 7, saw lead, drums every bar |
| hearth | bright, whistling | G major, tps 6, pulse lead, bass r and f |
| pier | swaying, dusk | D dorian, tps 7, triangle lead, arp in eighths |
| frost | bells, clear and quick | A minor, tps 6, triangle lead high, little bass |
| rim | driving, heavy | C phrygian, tps 5, saw lead, drums dense |
| podium | short, warm, repeats softly under result, table and records | F major, tps 8, square lead |

Final lap: `music_tempo` one tick faster and `music_transpose` up 2. Gold pepper: `music_filter` open. Pause: `music_pause`.

| Effect | `voice(wave, volume)`, `tone(from, to, ms)` |
|---|---|
| lamps red, green | (1, 9) 440, 440, 140; 880, 880, 380 |
| drift begins; sparks orange, gold, violet | (4, 6) 900, 500, 90; (1, 8) 520, 700, 70; 700, 940, 70; 940, 1400, 110 |
| push; stumble | (3, 9) 220, 900, 260 and (4, 7) 2400, 600, 260; (4, 8) 300, 120, 160 |
| lantern, thing ready | (1, 8) 660, 990, 60; then 990, 1320, 90 |
| fireball thrown, briar, bell | (3, 9) 700, 180, 200; (2, 9) 300, 200, 120; (2, 10) 1320, 1320, 260 |
| fireball behind you, once each blink | (0, 9) 620, 620, 45 |
| hit; bell breaks | (4, 12) 1200, 90, 380 and (3, 9) 300, 60, 380; (1, 9) 1800, 500, 200 |
| grass, every 8 ticks | (4, 4) 260, 200, 60 |
| barrel, fire near | (4, 5) 140, 110, 90; (4, 7) 700, 200, 200 when it lights |

No engine drone: with 8 voices it would cut the music.

---

## 12. Scoreboard, speed, tests

- **Scoreboard:** open since 2027-01-01, section 16: times, the lowest first.
- **Speed:** the look book's race view (sky, road, eight karts, scenery, HUD) takes 0.46 ms a tick on the handheld (p99 0.64 ms, level 2, all four tracks) and up to
  160,000 units. The limit is 8 ms, so there is room for the race; measure again when it is in. No shader and no light plane during a race.
- **`console/tests/wildfire_karts_test.cjs`:**
  1. A bot drives a whole cup by buttons (title, driver, four races, podium, why, title) on fixed seeds and the save holds the cup.
  2. The same driver alone on each track, once drifting amber and red boards, once braking instead. In the model 341 against 366 seconds over the four tracks.
     **Drifting must win by at least 15 seconds.** Control: with `BOOST_T` 0 the difference is 6 seconds, so the check must fail.
  3. The cart's `step` equals the model's: 2,000 ticks with a fixed list of inputs on every track, lane and speed the same at every 100th.
  4. Every hit had its warning: no rival's fireball reaches the player without at least 90 ticks of `hud_behind`, no fire without its glow.
  5. Leave and go on: the cup, the points and slot 23 survive.
- **`console/tests/wildfire_karts_view_test.cjs`:** the camera drives toward one thing of every kind, slowly, fast and with a push, on a straight and in a bend, and
  measures its box in the picture at every tick: size within one pixel or 4 percent of the perspective, no jump and no shrinking, the foot on its row, the
  middle at its lane, drawn until it is out of the picture. Four controls put an old rule back each and must fail.
- `title_logo_test`: the game is listed under SHARES because slots 39 to 63 are a bank.
- Registering a game touches many lists: `grep -rn spire_flight` outside its folder shows them; the number of games is in `console/tests/bundled_games.txt`.

---

## 13. Order of work

1. `race.ember`: `step`, player input, camera, laps on HEARTH LANE, no rivals. Test 3.
2. Rivals with `drive`, places, bumps, all four tracks. Watch a race of eight bots: it must look like a race before anything else is added.
3. Pads, ice, barrels, fire; lanterns and the four things with warnings. 4. Modes, cup, cards, saves. 5. Sound. 6. Test, registering, handheld.

The art files need no change for any of it. If something looks wrong, look at `docs/planning/wildfire_karts/*.png` first.

## 14. Left for later

A second cup (four more tracks from the same data), mirrored tracks, the ghost of the best race, two players, slipstream, hills, a sky that changes on the last lap.

---

## 15. Built: where the cart differs from this design

The cart is `console/carts/wildfire_karts/` (bundle `console/carts/wildfire_karts.ember`), its test `console/tests/wildfire_karts_test.cjs`. Files: `race.ember` (step, driver),
`rules.ember` (race tick, things, hazards, fair play), `render.ember`, `cup.ember`, `game.ember`, `screens.ember`, `save.ember`, `audio.ember`, `main.ember`. The step is the model's, tick for tick
(the test compares every field on every track); drifting beats braking by 24.8 s over the four tracks (model: 24.8), and by 6.4 s with the push at 0.

Chosen where the design could not be built as written, or left open:

- **A fireball cannot hit the player before it has been in the red box for 90 ticks** (`WARN_MIN`). Rivals still only throw from 600 units behind or more, but a player who has slowed to a crawl would
  otherwise be hit with 30 ticks of warning. In that rare case the ball rolls through the kart. (The model has no such rule.)
- **The title:** with a cup under way the first line reads GO ON; LEFT or RIGHT on it turns it into THE CUP (a new cup), which asks first (NO preselected). One race asks for the driver first, like the cup.
- **The ticks of a broken-off race** are added to the player's cup time only, never to the race time (best race, the TIME flame and the table stay honest). A single race never touches the cup under way or its saved ticks.
- **The 20 second count** when everybody but the player has finished is shown as LAST CALL n.
- **Not built:** the hop of the kart when a drift begins (picture only). The scoreboard came later: section 16.
- **Changed in the layout files:** `view.ember` holds 96 things instead of 64 (eight karts, lanterns, balls and briars on top of the scenery); `cards.ember` and `menus.ember`
  take the coach's line as numbers (`coach_text`) and not as text, so the lines can hold the seconds and counts they report.
- The ending line for second and third place reads BUT THE ROAD KNOWS YOUR KART NOW. (the longer line did not fit the panel).

---

## 16. The scoreboard: times (2027-01-01)

Six pages of one list, LEFT and RIGHT turn them: the WARM cup (`main`), the WILD cup (`wild`) and ONE RACE on each track (`track1` to `track4`). The value is the time on the clock in ticks, **the lowest first**, shown with
hundredths. SELECT opens the list on the title (the cup of the chosen heat, or the tracks when ONE RACE is chosen) and on the card of one race; on the result of one race and from the podium on it opens the name. The name opens by itself only for
a new best of this player. Code: `board.ember`; the overlay is made from the shared one by `console/shared/scoreboard_own.cjs`.

**Why the races of a cup do not count for the tracks:** in ONE RACE everybody starts from the eighth place. In a cup the place on the grid depends on the race before, and the front is 630 units or three quarters of a
second ahead of the back: whoever came last before would have had it for nothing.

**What keeps a time honest**, each with a test and a control in `console/tests/scoreboards/wildfire_karts.cjs`:

| What one might try | What happens |
|---|---|
| back over the line | no kart ever goes back: a speed never falls below 0, and random driving on two tracks shows it at every tick |
| through a wall, or round the corner | 1,700 is the end on both sides; the grass takes more than half of the speed |
| stop the clock | it stands only in the pause, where the karts stand, too |
| START AGAIN, LEAVE THE CUP | the ticks driven go into the time of the cup |
| pull the plug in a race of a cup | slot 23 is saved up to 20 seconds ahead of the clock, so this costs something and never gives a tick back. **This was a hole:** before, the clock was saved at the lap lines only |
| let LAST CALL end the race | such a race has a clock but nobody crossed the line: it has no time for the board, nor has its cup (bit 14 of slot 4), nor a cup from before the board (bit 13 is off) |
| send a time by hand | the server refuses what is below the least time: the way at the highest speed any kart can have, in the sharpest bend at the wall, from the first tick to the last |

**What people drive** (120 runs of four kinds of players in the cart itself, by buttons, all eight drivers; `node console/tests/scoreboards/pars/calibrate.cjs . web/console/ember_console.js wildfire_karts`; the rows are in
`console/tests/scoreboards/pars.json`). Seconds, the middle; in brackets the fastest:

| | Least time of the table | Reads the boards | Drifts hairpins | Only brakes | First day | The TIME flame |
|---|---|---|---|---|---|---|
| HEARTH LANE | 55.1 | 74.1 (72.6) | 77.8 | 78.2 | 80.6 | 76.0 |
| LOTUS PIER | 64.8 | 91.4 (90.9) | 101.0 | 99.6 | 103.9 | 94.0 |
| FROSTBELL PASS | 64.6 | 89.2 (88.8) | 96.1 | 100.3 | 104.7 | 91.0 |
| WILDFIRE RIM | 67.1 | 101.2 (98.0) | 104.7 | 110.5 | 116.1 | 100.0 |
| WARM cup | 251.5 | 356.3 (353.7) | 377.0 | 391.3 | 405.2 | |
| WILD cup | 251.5 | 357.0 (355.9) | 376.1 | 391.6 | 402.8 | |

So the list rises with what the game teaches: 15 seconds of the cup for the first braking, 15 more for the hairpins, 20 for reading every board. WARM and WILD take the same time; WILD is harder to win, not slower to drive.

**LAST CALL is no record either.** Until 2027-01-01 the clock at which it stopped a race was kept as the best race of the track, and its cup as a best cup. Now RECORDS and the card of ONE RACE show `-:--.-` until somebody has
crossed the line; the laps that were driven count, and the track is open. **What an older game saved that way goes quietly when it is loaded** (`sv_mend`). It can be told without a doubt: a race is its three laps and nothing else, and
none of them was ever shorter than the best lap, so a best race under three best laps was not driven to its end. That holds for every version that was ever out, so a real time is never taken. Slow players in the game
of before (32 races, `-` to full brake) left 21 such times and 11 real ones: all 21 went, all 11 stayed. One that cannot be told stays: whoever drove a much better lap later and still never finished; the next race driven to its end
puts it right. A best cup goes with it when it is shorter than its four races can have been. The flame TIME was never won that way (the earliest LAST CALL was after 105 seconds).
The flame CLEAN was: who stood still until LAST CALL had no grass under the wheels. It is for a race that crossed the line now, and an old one goes where not one lap of the track was ever driven.

