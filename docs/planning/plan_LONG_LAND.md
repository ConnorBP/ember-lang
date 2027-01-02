# THE LONG LAND: an endless Cairnlight, and what one does in it

Plan of 2026-12-27. The wish: an endless world with a horizon about 480 blocks away, first; then modern ways to store and draw block worlds, villages, biomes, caves, blocks that act
(blasts, lava, belts), better light (dynamic, marched, cached, gathered), glass that bends what lies behind it, boats and rail carts.

**How sure a number is.** **[H]** measured on the handheld (Mali-G31, four Cortex-A35). "Waited" means a whole picture with `glFinish`: higher than in play, only differences count.
**[PC]** measured or counted on a computer. **[D]** from an older plan of ours, measured there. **[S]** a source outside (links in section 8). **[W]** worked out, not measured.

**What stands beside this plan** in `docs/planning/long_land/`: `land_rule.ember` (the land's rule, runs inside Cairnlight's text today), `long_blocks.ember` (the new block numbers and
their pictures), `eight_lands.png` and `from_home.png` (that rule drawn by Cairnlight's own `land` shader with the horizon at 480; the processor's twin of the chip's picture).

**Contents:** 1 What the player gets. 2 The engine. 3 The first goal, minute by minute. 4 The land and its places. 5 Blocks that act, boats and carts, light and glass. 6 Budgets. 7 The packages. 8 Sources.

---

## 0. In short

1. **One idea carries the game: you light a fire, and far away others answer.** The land is a net of old watch fires, one in every square of 320 blocks, each 207 to 444 blocks from the next [PC].
   All of that is inside the 480 blocks one can see. Light one, and smoke rises over its four neighbours. Choose one, go there; what lies between is the game.
2. **The engine for it exists and holds 60 pictures a second.** Cairnlight's own colours over endless land with the horizon at 480, walking 6 blocks a second, in the real program: 60.5 [H].
   Creatures, HUD, shapes and lamps were not in that run; they have to be measured in wave 1.
3. **Our storage is already the modern one for this case.** Flat cells near the player, a coarse far map, only the player's changes on the card. Trees, brick maps and palettes would save memory that is not short and
   cost reads that are dear here (section 2.6).
4. **Two things pay at once:** a coarse start of the rays made by the chip (0.8 to 1.6 ms) and lighting only what a blast touched (0.24 ms instead of 59) [H].
5. **25 packages in six waves**, about 175 hours of building. Wave 1 is the endless world with its first goal, from the title to the second fire. Every later wave gives something new to do.

What decides whether it is fun is one question, and wave 1 answers it: **does a player walk to the third smoke without being told?** If not, change the gifts, not the number of places.

---

## 1. What the player gets, in the order he gets it

| Wave | New to do | Belongs to the wish |
|---|---|---|
| **1. The Long Land** | A fourth entry in the title. Carry an ember up a tower, light it, see four smokes rise, choose one, find a way over rivers and through a night, light the second. Eight lands, rivers, roads, dark villages, caves. Saved wherever you go | endless, horizon, biomes, villages, caves |
| **2. Awake** | Row a boat, with the ember dry in it. Blow holes with kegs; leaves burn. A village wakes when its fire burns: windows, lamps, small people. Lamps that move with you, and villages as points of light on the night horizon | boats, TNT, villages, dynamic light |
| **3. Slag and glass** | Lead glowing slag through a cut, pour water on it for black stone. Fill a village's orders and see it build. Windows and ice one sees through, bent. The last three kinds of fire | lava, glass refraction |
| **4. The line** | Lay track, ride a cart over hills and through your own cutting. Caves with signs one can read from outside. As many crates and lamps as you like | rail carts, caves |
| **5. Machines and weather** | Belts, cords, plates, a lift, bells. Mist in the valleys, shafts of light in caves, clouds that throw shadows. Each land with its own sounds and creatures | conveyor belts, marched and gathered light |
| **6. The string of lights** | The long nights at the Great Cairns, the hall and the feast. Sled and kite. A page that shows your fires like stars. A mirror in calm water | other fun stuff |

**Kept as they are:** the two islands and the Builder world, with their saves and their ending. The Long Land is a fourth entry in the title.

**Rules that do not change:** one meter (warmth); light is a wall; nothing you own is ever deleted; gifts are new verbs, never bigger numbers; one goal line that is never empty.

**Left out, and why.** Jumping between fires (it would kill boats, track and roads in one stroke; you wake at the last fire you lit). A second meter.
Trains of blocks that move. Logic with memory. Carts that work while you are away: the world sleeps, honestly. Boards that burn: nobody loses a house to a spark.

---

## 2. The engine

### 2.1 What is there (read in the code)

- **The window:** 256 x 64 x 256 blocks, one byte a cell, in 256 pieces of 16 x 16 columns. A column always lies at `x & 255`, `z & 255`: nothing is moved when one walks.
  **The land is 64 high, not 128.** The number stands in 14 places of the engine (the packing of hits, files, sun map, far map).
- **`@land`** makes a piece from the place alone, nearest first, in stages; only the rule itself cannot be cut. **`@far`** answers one cell of 4 x 4 blocks of the far map (256 x 256 cells).
- **Files:** what the player changed, by regions of 512 x 512 blocks, two copies with a check sum. **Things** (four words each) sleep with their piece and wake through `@wake`: 64 a piece, 8,192 a region.
- **Light:** sky (0 to 7) and lamps (0 to 15) flooded cell by cell; a sun map swept along the light. The hour of the day is never stored in it.
- **The picture:** a pass that walks the rays (and goes on over the far map), then one fused pass with the cart's colours, then the display's own. Shapes: a second pass, drawn only while a shaped block is in view.

### 2.2 What it costs today

| | |
|---|---|
| Cairnlight's land, bounded, waited [H] | 13.5 to 14.0 ms |
| Cairnlight's colours, endless, horizon 480, waited [H] | 12.5 (14 views on hills) and 14.5 (12 views with seas, forest, shores) |
| the same with the coarse start [H] | 11.9 and 13.7 |
| the horizon alone, over a view of 112 blocks [H] | + 0.7 to 0.8 ms |
| a piece of the endless example: rule, cells, light, the old piece leaving [H] | 0.53 + 0.09 + 0.43 + 0.19 = 1.25 ms |
| sending to the chip: standing, 6 blocks a second, 42 blocks a second [H] | 0.3, 1.1, 3.2 ms a picture |
| of the 13.5 ms, neither rays nor colours (glow, window, driver) [H] | about 8 (taken apart and cut on 2026-12-27: `plan_DISPLAY.md` 18) |

So the walk is not the dear part, and **the dearest thing about moving is sending, not making**.

### 2.3 Chosen: drawing

| Choice | Reason | Number |
|---|---|---|
| **The coarse start of the rays, made by the chip** (trial commit `2a7a6370`) | A pass of 20 x 18 pixels asks the map of heights how far every square of 8 x 8 rays is free. The walk starts there. The picture stays the same. (The processor can make such a table for worlds of a fixed size today; it is off because it did not pay, and the times called "today" are without it. The chip's pass takes its place: one table, never two) | land 13.5 to 12.0, endless with horizon 12.6 to 11.9 ms [H] |
| **The horizon at 480 with today's far map** | At 480 blocks a cell of 4 blocks is one pixel; one ring is enough | + 0.7 to 0.8 ms [H] |
| **Rare things in a pass of their own, drawn only when they are in view** | Anything added to the first walk's text costs all land: the chip runs half as many threads once a program needs more than 32 registers [S1] | wrapping the walk: + 4.6 ms on all land; a pass of its own: 0 when absent, 0.2 when drawn for nothing [H] |
| **Shapes in endless worlds: the same second pass**, with a second text | Today the chip shows cubes there and the processor shapes | shapes in play + 0.13 ms [D] |
| **Glass and ice in that second pass, too** | section 5.7 | window + 0.3 to 1.5 ms, a wall that fills the picture about 21 ms [H] |
| **Boats and carts drawn by the processor** (trial commit `3b16e762`) | Boxes with a distance for every pixel, sorted against the land by planes that exist. No shader changes; the same code with and without a chip | three boats 0.8 ms of one core, the one you sit in 0.26, eight carts 1.75; nothing on the chip [H] |
| **Smoke, flames and window lights as rectangles with `away(d)`** | No line in `land` | 3,600 units a tick for eight fires [PC]; on the chip not yet looked at |

### 2.4 Chosen: storing and streaming

| Choice | Reason | Number |
|---|---|---|
| **Keep the flat window** | A ray reads about one cell and fetches at most 0.07 lines of 64 bytes from memory (a model). There is nothing left to save | 36 MiB of 326 free [H] |
| **Height stays 64** | 128 doubles the memory (72 MiB) and touches the walk's text, which is pinned by measurement. The lands fit: ground 17 to 49, tips to 61 | the handheld's largest texture is 8,192, so it could be done later [H] |
| **Only the player's changes on the card** | Land one looks at costs 0 bytes; stored whole, a walk of 2,000 blocks would be 0.4 to 0.9 MB [W] | 89 KB for 30 minutes of building [D] |
| **A number of the land for every region** (wave 3, before the rule changes for the first time) | The changes are only true for the rule they were made against. A region built in under rule 1 keeps rule 1; one never built in takes the newest. **A file without a number means rule 1**, so wave 1 can ship without it, as long as nobody changes the rule | 2 bytes a region; where old and new meet there may be a cliff |
| **Light only what a change touched** (trial commit `9f731e00`) | One removal and one spreading for all cells of a box or ball, instead of the whole window. It also repairs a fault: in an endless world drawn by a shader the near land vanished for good after a `vox_box` of more than 64 cells | radius 4: 0.24 ms, 0.93 with a lamp in it, before 59; sent 123 KB instead of 6,817 [H, PC] |
| **Send what changed, not the piece** (the far map in wave 2, the rest in `ll-fast`, 2027-01-01: 5.4b) | One placed block sent 96 KB: three copies of a piece. The far map went up whole although 64 cells changed | far map 88 KB a picture to under 1; a ride at 10 blocks a second 58 to 18 KB a tick straight ahead, 101 to 26 on the diagonal [PC]. The sun map stays: 32 KB a tick, riding or standing |
| **Things on the horizon and in villages by a rule of the place** | "Which march is this?" is a pure function, so nothing about villages is stored until somebody changes them | 0 bytes |

### 2.5 Chosen: light

What is kept must not hold the hour, the flicker or the lantern: *keep what reaches a place, not how bright it is.* What gathers over time gathers **in the world, in whole numbers, by ticks**, never in the picture:
the pass that reads the picture before costs 1.5 ms before it does anything [H], and a smear of three pixels is 2 % of this screen.

| | What | Cost |
|---|---|---|
| cached, today | sky and lamp light in the cells; the sun map | |
| cached, wave 2 | the shade of far hills and a "lamp here" bit in a third and fourth byte of the far map (the walk reads that texel anyway) | the shade: 0.82 ms once, 0.05 a tick in 16 slices [H] |
| dynamic, wave 2 | up to 8 moving lamps worked out in the pixel (the lantern, a boat's lamp, the flash of a keg) | + 0.5 ms for 4, + 0.7 for 8 [H] |
| marched and gathered, wave 5 | **light in the air:** the processor walks 8 places along 128 x 64 directions fixed to the world, asks its own sun map and mixes each new look 1 to n (n up to 8) into the old. The pixel reads one texel. Turning changes nothing, so nothing smears | 0.25 ms of one core [W], + 0.2 ms on the chip [H, one read of a small table] |
| mist, cloud shadows, wave 5 | a line of formula; one noise | + 0.1 to 0.2, + 0.1 ms [H] |
| gathered, wave 6, only if one sees it | a coarse field of 32 x 16 x 32 cells for light thrown back by sunny ground | 0.09 ms a tick [H]; the read is in the one above |

### 2.6 Dropped, each with its reason

| Idea | Why not here |
|---|---|
| Octrees, directed graphs (DAG), trees of 64, brick maps, palettes for the window | 4 to 32 times smaller [PC], and that buys nothing: up to 6 dependent reads a cell in a program without a free register, and the memory is not short. The best grids beat a state-of-the-art tree by up to 60 % in its own author's test [S2] |
| Six free distances per empty cell, the best new idea of the last years [S3] | a third fewer steps on hills [PC]; the coarse start already saves two thirds. The thing to try if a world ever has many storeys over the whole view |
| The light of four cells in one texel | -0.55 ms for four times the memory and sending [H] |
| Sprites' distances sent by rows | no difference [H] |
| One flat loop instead of the nested walk | a village 15.0 to 13.1 ms together with the coarse start [H], but a turn of it costs 3 to 5 times as much; not tried in endless worlds. A reserve, see 6.6 |
| The picture before as a start, every second pixel, meshes, boxes drawn first | at most 0.46 ms to win, or slower [D, H] |
| Light probes, screen-space gathering, a cache per block face | 1 microsecond a ray, or two dependent reads [H] |
| A compressor for the files | the gain elsewhere comes from storing whole chunks [S4]; ours are differences |
| Making land on a second core | a piece must arrive at a fixed tick or two machines show different pictures; the browser has no thread for it. Only if the rule must cost more than 2 ms |

---

## 3. The first goal, minute by minute (wave 1)

A walker makes 4.2 blocks a second, a runner 5.7 [D]. A day has 43,200 ticks (12 minutes). The first day of a world is five minutes longer: its first dusk falls at minute twelve (until 2026-12-28 at minute seven, in the middle of the second way).

| Time | What happens | What the player learns or decides |
|---|---|---|
| 0:00 | You wake at the foot of a cold tower, a pot with a last flame in your hands; a ring round its picture runs down. `CARRY THE FLAME UP` | walk, look. Urgent, not dangerous: before the first fire burns the ring stops at its last tenth |
| 0:20 | The stair inside is broken: two steps are missing. Set the pot down, dig loam, place it | dig, place, set down, take up |
| 1:20 | The bowl catches: the sound, the light, white smoke. Two seconds later **a flame leaps from it back into the pot**: `A FLAME LEAPS BACK INTO YOUR POT / ANY FIRE THAT BURNS FILLS IT AGAIN` | where flames come from; the first walk begins with one in the hands |
| 1:30 | **The fires answer.** One after the other four grey smokes rise, each with a note. The one in the east is double: a Great Cairn, it wants four fires round it. `THREE FIRES ANSWER. CHOOSE ONE` | **the hook of the game, before minute two** |
| 1:50 | Look at a smoke: its land's name, its distance | the first real choice. West: the Emberwood, a dry road. North: the Rime, over a river, cold. South: the Fens, over a river, wet |
| 2 to 4 | The road through the meadow; a hut with a crate, and a workstone at its door with a worn pick on it; the first village, dark | slate, wood, a hatchet, **and one emberstone** (set by hand in the first hut of each of the three ways) |
| 4 to 6 | The river (north, south) or the wood's edge (west). A bridge with a gap of five to nine blocks | mend it, swim (wet, cold, and no pot can cross), or walk on to the dry pass |
| 6 to 8 | Another land, other colours | |
| 8 to 10 | The second fire asks its question | the first fire that needs a thought |
| 10 | It burns. `TWO FIRES. THE LAND IS WIDER THAN THIS`. New smokes rise behind it | **the first goal is done, and the next ones stand on the horizon** |
| 11 to 13 | The sun goes down. `THE NIGHT IS NEAR. STAY BY THE FIRE / SIT DOWN TILL DAWN: HOLD L2` | what the cold does, and what a fire is for |

**The pot or the stone.** A flame comes from any burning fire: in the pot it lives 9,000 ticks (150 seconds), dies in water that reaches the chest (wading one block deep keeps it where dry ground is within two blocks: a puddle, a pool's rim, a brook up to four wide; out in a river the spray takes it) and takes both hands (no digging, no placing, no blows; it can be set down and burns on).
Or an emberstone: five minutes of cave and danger, no limit. A straight way between neighbours takes 49 to 106 seconds. So the pot is best where the way is ready, the stone where it is not, and there is a reason to mend a bridge *before* one needs it.

**Where the next flame is (since 2026-12-28).** The first person who played asked, in the first ten minutes: "where do I find my second flame?" The pot was empty after the first bowl, the line named the next tower, and nothing said a word about flames until he stood at a cold bowl without one. Since then (`long_flame.ember`):

- The first bowl that catches gives a flame back. Beside a burning fire (12 blocks) a pot does not burn down, in the hands or set down: it could be filled there at any moment, so looking at the smokes costs nothing, and its 150 seconds are for the way. Who goes straight (60 to 86 seconds, up to 106) makes it with that flame.
- Whoever has no flame (the pot empty, no emberstone in the satchel) reads that before anything else, anywhere, by day and by night: `YOUR POT IS EMPTY. FETCH A FLAME / A FIRE BURNS 132 BLOCKS NORTH`, or `IN A HUT, 40 BLOCKS EAST` when a hut's crate is nearer and still full (at night only at half the way: a fire is warmth, too). A mark in the colour of flames stands over the place, a small flame on the strip, an empty pot in the corner. Near a fire: `A FIRE IS ABOVE / UP THE STAIR`, on top `FILL YOUR POT AT THE FIRE: L2`. A pot one left standing is named the same way. Huts that were emptied are remembered in the save.
- With an emberstone the goal is `SET THE EMBERSTONE IN THE NEXT BOWL`; its first find says what it is for; USE on a cold bowl sets it, whatever the hand holds.
- The next tower the line names is the one a player walks toward, not the nearest.
- A lit hearth is a fire in all of this: it fills the pot, keeps its flame, and is named when it is the nearest.
- **One word for one thing:** a FLAME burns in the POT, an EMBERSTONE lies in the satchel, a tower's BOWL is cold until a FIRE burns in it. What the cold takes from a player is WARMTH (it was called embers, too).

`cairnlight_flame_test` plays the newcomers, reads the screen every second and asks for a true way to a flame; then its bot does what the screen says and nothing else.

**The first night (since 2026-12-28, `long_night.ember`).** It came at minute seven, far from any fire took all the warmth in 200 seconds, and a Rimer took it in five blows; whoever stayed by a fire waited four minutes. Now:

- **The hour** is the calendar's: `day_t()`, `day_index()`, `day_start(d)` in `hud.ember`. The one clock `g_time` and every deadline on it are as before; the calendar of a new world begins 18,000 ticks later (`g_t0`, one bit in the section `POTS`), and until its first dusk the sun goes by more slowly. A world begun before has no such bit and keeps its hours.
- **Which night that is:** the first one a player lives through in this world (`nt_had`, kept in the section `POTS`), not the calendar's first: who dies on the first day wakes on the second and still has it before them. A save from before this was kept has had it when its day is the second or later and a fire burns.
- **One world, one of everything.** The hours, the gentle night, the benches and the pick, sitting, a called cart, a half laid line and the villagers belong to the world one is in. A world is read onto an empty slate (`ll_load_all` begins with `ll_new`), so that nothing of the world before goes into the next. Whoever adds state to the Long Land resets it in its `_new`.
- **The cold of the first night** far from a fire takes 150 points a minute, four minutes for all of it (later nights 180; within 160 blocks of a fire 60, as ever). One Rimer at a time, three at most, half a blow.
- **The goal names one thing**, from half a minute before the first dusk: stay by the fire, go to it (within 260 blocks), light a cold bowl within 70 that would take the flame now, else dig in; in a hole that is shut `YOU ARE SAFE IN HERE`. Beside a fire later nights are no news.
- **Sitting down:** from dusk to sunrise within 8 blocks of a burning fire, 4 of a lit hearth or in a shut hole, USE held for half a second. 24 ticks of the clock go by in one, the night in twelve seconds; the eye goes down and looks up, the stars turn (`gpu.ember`). Warmth, hearths and kilns go by the clock, so nothing is skipped. Any button, a blow, or something cold within 8 blocks ends it. A tap of USE there does on letting go what a press does elsewhere.
- **A watch fire's light** falls 12 blocks round its tower: a Rimer steams away in it as by a lamp, in every night.

**The first tools (`long_bench.ember`).** At the door of each of the three huts stand a workstone with a worn slate pick on it (60 blocks), four slates and two logs. Set once, when one comes within 62 blocks, never before one's eyes, never where somebody has built; not in the frozen rule. USE takes the pick, the next USE opens the making, and what lies there is enough for a hatchet: with it comes resin, and with resin the bucket and the boat.

**One text at a time.** A message goes before the banner, the banner before a hint, a hint before the list of keys, that before the village's news; what waits keeps its seconds. Danger does not wait: the hints about a blow, one's breath and the cold put aside whatever stands there, and it comes back after them.

**The goal line is never empty.** Its sources, in this order: the next flame, for whoever has none; the night, when it is near; something begun (an order, a fire half solved); the nearest smoke that answers; the Great Cairn.
A strip along the top edge shows the directions: a tick for each fire within 480 blocks, bright when it burns, and one for home.

**The four ways from home**, as the file's rule makes them [PC]. All four towers can be seen from the bowl of home's own, so the promise of 1:30 holds:

| | Land | Straight way | At a walk | On the way | Set by hand in `ll-land` |
|---|---|---|---|---|---|
| west | Emberwood | 360 blocks | 86 s | no water: the dry way is the longest | |
| north | the Rime | 298 | 71 s | a river of 10 blocks, ground up to 43 | the bridge has a gap of 6 |
| south | Low Fens | 254 | 60 s | a river of 9, then two pools of 16 and 18 | the bridge has a gap of 8; no road over the pools |
| east | the Teeth, a Great Cairn | 359 | 86 s | a river of 6 | the bridge is whole; the bowl refuses the flame until its four fires burn |

**What is seen from far** [PC]: from the bowl of a tower, where one stands when it catches, smoke 60 blocks high shows all four neighbours in 177 of 192 marches, three or more in 185, and in none fewer than one. From any place in a land at least one in 93 %. For the rest there are the road and the strip.

---

## 4. The land and its places

Everything below is in `long_land/land_rule.ember` unless it says otherwise. The rule is made from the seed and the place alone.

### 4.1 The rule as it stands [PC]

Tried in the real engine inside Cairnlight's text, 400 random pieces:

| | written in one body | in small functions (the file) | wanted from `ll-land` |
|---|---|---|---|
| units a piece, mean / most | 837,000 / 1,640,000 | **458,000 / 639,000** | 400,000 / 650,000 with everything of wave 1 in it |
| a piece inside one land, no road | | 263,000 | |
| a far cell, asked piece by piece, mean | 12,800 | 4,190 | 3,500 |
| ready 64 / 112 blocks after the start | | 190 to 245 / 570 to 660 ticks | under 240 / 700 |
| on the handheld [W, 2.5 ns a unit as the example] | 2.1 / 4.1 ms | 1.1 / 1.6 ms, in one tick | the same |

The endless example's rule costs 215,000 by the same count. **An earlier number for this land, 403,000 units, was its arithmetic alone, without writing blocks.**
Two lessons: a loop's body is charged whole, also the branches that are not taken, so rare things go into small functions; and what is near a piece is found out once for the piece.
Far cells and real land agree within 3 blocks in 425 of 430 cells. It gives the same speed 130 million blocks out.

### 4.2 Marches

- **A march is a square of 320 x 320 blocks with one watch fire**, moved from its middle by up to 64 blocks each way (`march_x`, `march_z`). The land belongs to the nearest fire; its border is bent by a slow noise.
  320 is the largest size at which the next goal is always inside 480.
- **One march in five is a Great Cairn:** `is_great(mx, mz)` is (mx + 2 mz) mod 5 = 1. Every other march has exactly one among its four neighbours, and no two share a neighbour. No table is needed.
- **The kind follows a wave from north (cold) to south (hot)**, one wave in 16 marches: whoever has understood it can *look for* ice or fire. Home and its four neighbours are set by hand (`march_home`).
- **Four borders in five are rivers**, about 14 blocks wide. With that share 96 % of all river is one connected water; with 65 % only 46 [PC]. So a boat reaches nearly every land, and a dry pass is a find.
- **Roads** run from every fire to the next one east and south. Where they meet a river there is a bridge; a third of the bridges have a gap.
  A road is graded: it never rises or falls more than one block at a step, so one walks it with both hands full. Through a spire of the Teeth it is a cut, over a hollow a dam, up a Kettle's terraces a ramp (`ll_grade`).
- **Water lies in the land.** No cell of water, and no ice of a lake, has a free cell beside or under it: pools have land level with them behind their shore, a Kettle's terraces have rims of salt crust, the water in the caves
  is one level (y = 8), and a cave keeps a wall to a river. `cairnlight_land_test` counts it in all eight lands and at the borders.
- **A village** in seven marches of ten, about 80 blocks from the fire, on a flat of 44 x 44 blocks: ten lots round a square, one in five empty.

### 4.3 The eight lands

A land is a condition, not a costume. If two would ask for the same behaviour, one goes. Colours: Cairnlight's sixteen, nothing added.

| Land | Looks (share of what the horizon shows) | Heights (5, 50, 95 %) | Its condition | Its good (wave 3) |
|---|---|---|---|---|
| Meadows | MOSS 66, LICHEN 33; low waves | 21 25 30 | home, crops | GRAIN: spoils in sleet when it lies open |
| Emberwood | EMBER 74, TIMBER 25; one red roof | 23 28 38 | leaves burn | LOGS: float, drift ashore at the next bridge |
| Low Fens | LICHEN 34, TIDE 30, CINDER 29; flat stripes | 17 18 24 | wet; one goes by boat or not at all | REED BALES: any spark eats them |
| The Teeth | SLATE 71, FROST 11, MOSS 11; spires | 21 25 49 | wind, falls, ores, the far view | IRON: a cart climbs with it at half speed |
| The Rime | FROST 98; white domes | 28 38 48 | the coldest; thin ice | ICE: melts in six minutes, not at night |
| Pale Sands | SAND 99; ridges, steep on one side | 20 26 31 | sand falls; nights twice as cold, no wood | GLASS SAND: runs out on a bumpy way |
| The Kettles | TIDE 40, SAND 32, FROST 20; steps with pools | 21 30 39 | warm pools: the cold does not bite | SALT: dissolves in water |
| Cinderlands | NIGHT 81, DUSK 11, FLAME 8; one black cone | 19 28 49 | ground that glows; hardly any water | BLACK POWDER: a hard knock, and it goes |

**A test keeps them apart:** the mean colour of what `@far` says for 480 places a land. No pair under a distance of 11 (CIE 1976), none under 20 whose outlines are alike. Today the closest are Fens and Teeth (12: one is flat and wet, the other
stands 30 blocks high) and Rime and Kettles (15) [PC].

### 4.4 The fires

The tower: 5 x 5 blocks of cairnstone, 12 high, hollow, a stair round its middle post (one block a step, climbed without a jump), the bowl on top. Outside it has a foot that spreads, a dark band, a head one block wider than the shaft and teeth round the bowl, and one mark of its land that also the far map shows,
so that a tower is told from a rock and from the other lands' towers at 100 to 300 blocks:

| Land | Mark |
|---|---|
| Meadows | a red banner on a pole |
| Emberwood | a red crown wider than the head, one bough far over it |
| Low Fens | one corner of the head has fallen, the opposite one leans out like a finger |
| The Teeth | yellow streamers on two masts; the tower stands on a crag of 40 to 44, over most of the spires |
| The Rime | a dark head, tall dark teeth with snow between them, icicles |
| Pale Sands | the buried rim and a black needle beside it |
| The Kettles | two white horns of salt |
| Cinderlands | the slag round the bowl in four black claws |
| Great Cairn | a second wall and four turrets far over the head, capped in the colour of the land |

What stands in the way of the flame depends on the land:

| Land | The trouble | Answers (each costs something else) | Wave |
|---|---|---|---|
| Meadows | the stair has fallen | two blocks; pillar up outside; a ladder | 1 |
| Emberwood | leaves within 3 blocks of the bowl: a spark would set the wood on fire | cut them (30 to 60); from wave 2 also: let it burn, wet them | 1 |
| Low Fens | the tower stands in a pool; wet hands strike no spark | causeway; swim and dry off at a fire you make there; drain it; from wave 2 the boat | 1 |
| The Teeth | wind takes the flame | close all four sides; the calm hour (from tick 40,000 of the day) | 1 |
| The Rime | cold hands (under half warmth) | a hearth there; food in advance | 1 |
| Pale Sands | the stair is full of sand, which chokes the flame, and by day the wind brings it back | shut the gaps in the rim, then dig; dig by night, in the cold; a keg in the stair and be quick | 1 (falls by itself), 3 (built, 5.2b) |
| The Kettles | a jet puts it out every 40 seconds; a flame needs 30 to take hold | light it right after the jet, with dry hands; a stone no keg breaks on the vent or over the bowl; lead the water away | 3 (built, 5.2b) |
| Cinderlands | the bowl stands in slag, which chokes a flame | water on it makes clinker; a bucket of slag into the bowl: no flame needed; a keg blows it out of its bed | 3 (built, 5.2b) |
| Great Cairn | takes a flame only when its four fires burn | which way round one closes the ring | 1 (lights), 6 (its long night) |

**The balance rule**, because two of the three hard cairns of the wide island fail it today (cost of the best answer against the second: Teeth 0.03, Rime 0.01 [D]): bots play every answer on 50 seeds; no answer costs less than half of the second best on average,
and in at least three places of ten another answer than the usual one is the cheapest. `ll-slag` built that test for the three of wave 3 (5.2b); for the other five it holds that no untouched tower of the Emberwood and the Teeth takes a flame, and the bots of the older tests open them.

**Remembered:** a list in the game's own save, 8 bytes a fire (march, burning, stage of its village), up to 4,096. It cannot lie in the regions: a fire 400 blocks away must be known before its region is loaded. Only fires that burn have an entry (answering follows from the neighbours). 4,096 burning fires are about 680 hours at ten minutes a fire; the 4,097th bowl refuses with a line that says so, and a test lights 4,097.

**The Great Cairn before wave 6.** Closing the first ring takes about an hour, and the long night that belongs to it comes five waves later. Until then it must still pay: its double smoke turns white and is seen from all four fires, its crate holds what no other fire gives (default: sky-iron and four emberstones), a banner, and the goal line names the next ring by its direction. Never an empty line after the biggest thing one has done.

### 4.5 Block numbers

A number that is once in a region file never changes its meaning. So **all are given out now**, in `long_land/long_blocks.ember`. "Hard" is ticks by hand, "leaves" what falls into the satchel.

| Id | Name in the game | Hard | Tool | Leaves | Wave |
|---|---|---|---|---|---|
| 98 | RED LEAF | 12 | hands | RED LEAF (kindling, as EMBERLEAF) | 1 |
| 99 | ASH, falls | 18 | spade | ASH | 1 |
| 100 | CLINKER | 160 | pick | CLINKER; no keg breaks it | 1 |
| 101 | SLAG, light 12 | cannot | bucket (3) | | 1 |
| 102 | SALT CRUST | 40 | pick | SALT CRUST | 1 |
| 103 | ROADSTONE: one walks a sixth faster on it. 4 from 2 SLATE and 2 SAND | 60 | pick | ROADSTONE | 1 |
| 104, 105 | SHINGLES, THATCH | 40, 12 | hatchet, hands | itself | 1 |
| 106 | PLASTER | 50 | pick | PLASTER | 1 |
| 107, 108 | WINDOW, dark and lit (light 9) | 20 | hands | WINDOW | 1, 2 |
| 109 | POT, set down (light 10) | taken with USE | | | 1 |
| 110, 111 | KEG; a burning leaf or reed (light 11) | 30 | hands | KEG; nothing | 2 |
| 112, 113 | ORDER BOARD, BELL | 40, 60 | hatchet, pick | itself | 3, 2 |
| 114, 115 | SHINE MOSS (light 4), LIGHT DOOR | 8, cannot | hands | itself | 4 |
| 116 to 124 | TRACK: 2 straight, 4 bends, 2 points, 1 stop | 30 | pick | TRACK | 4 |
| 48 to 52 | BELT 4 ways (the way it runs: +z, +x, -z, -x), SPOUT (built 2027-01-01, 5.5) | 30 | hatchet | itself (any belt: 48) | 5 |
| 53 to 60 | CORD (53 still, 54 pulled), PLATE (55, 56 something stands on it), PULL (57, 58 pulled), LIFT 59, DUSK EYE 60 (`ll-cords`, 5.5) | 30 | hatchet | itself (CORD 53, PLATE 55, PULL 57) | 5 |

Taken since: 125 RUNNING WATER and 126 RUNNING SLAG (only the console writes them), 127 the CART as a thing of the satchel (never a block of the world). Free: 53 to 66 (53 to 60 are for the cords of wave 5, 61 to 66 nobody's), none else under 128. **The 19 things of the satchel are 128 to 146 since wave 4** (`ll-stores`, `id + 80`; 127 CART stays a block's number). `is_thing(id)` is the one test. `vox_block` and `vox_icon` take 128 to 255 for a picture alone (no cell can hold such a number), and `row_of(id)` gives a thing its old row in the game's tables of names, uses, sources and pictures.
**The game's own block keeps the old numbers** (`sv_id` in `save.ember`): what a save wrote as 48 to 66 is read as 128 to 146 and written as 48 to 66 again, and a block of 48 to 66 in the satchel is written as 128 to 146. One exchange both ways: no save is ever translated twice or half, the islands' saves stay byte for byte, and an older program reads the satchel right. Region files hold the new numbers only.

**Three more traps, all of wave 1.** (a) The game tells a block from a thing of the satchel by `id < I_FIRST` (48): the new blocks from 98 on would be taken for things, could not be placed and would be drawn flat in the hand. One function `is_thing(id)` (48 to 66 until wave 4) replaces every such test. (b) **A satchel number never goes into a region file as 48 to 66:** a region cannot be translated at loading as the game's block can. Before wave 4 no word of a thing holds a satchel number (goods of loads have numbers of their own, 0 to 7); from wave 4 on only the new numbers 128 to 146. (c) The list of 16 crates is full after the sixteenth crate one has opened, and the rule puts a crate at every hut and tower. **So a crate the rule placed is a cache, not one of your sixteen:** opened for the first time it gives what a hash of its place says (as heaps at your feet when the satchel is full), a thing of kind 40 remembers that it is done, and the block is an empty crate like any other from then on. Your own crates, lamps, crops and bundles are things of the land since wave 4 (section 6.5b).

### 4.9 Numbers that are given out once

Like block numbers, the kind of a thing lies in region files for ever. Nobody picks a number that is not in this table; whoever needs one adds a row first.

| What | Numbers |
|---|---|
| kinds of things (1 to 255) | 10 boat, 11 cart, 12 sled, 13 wagon; 20 load; 30 crate (16 slots of 16 bits in its four words: the number of the thing in bits 0 to 7, how many in bits 8 to 14; bit 15 of the first slot is the mark M of 6.5b; changed with `thing_set`), 31 lit thing (`a` 1 hearth, 2 rushlight, 3 lamp, 4 kiln, bit 15 M; `b` the hour it goes out, 0 for a lamp and a cold kiln; `c` a kiln's work: what, how many << 8, ready at << 16; `d` 0), 32 crop (`a` 1 ashroot, 2 cellarcap, 3 rimekale; `b` the hour it is ripe), 33 bundle (up to four things; `d` the part 0 to 3, or 4 to 7 in every second turn: a bundle that was changed is set anew beside the old one before that goes; 12 stacks in the other three words, bit 15 of `a` M), 34 pot set down, 35 sign; 40 a place's mark "done" (a cache that was opened; in the stop of an old line: its cart was put there), 41 light door (not used: a door's nine blocks are its state), 42 the part of a keeper's room was taken (in its desk); 50 goods on belts: a tray, its block the corner of a piece of 16 x 16 and its y the number of the tray; eight goods, two in a word, 30 bits each (what 8, how many 6, bit 14 a loose block of sand, x 4, z 4, y 7); 51 a source of a cord (a pull, a plate or a dusk eye: it marks its block, whose number is its state), 52 lift (not used: a lift is found by the cord beside it), 53 a spout (marks its block), 54 what a belt gave a kiln and it has not used yet (the words of a crate); 60 star crater, 61 lost Wick |
| models of `vox_model` (8) | 0 boat, 1 cart and wagon (the tub; built), 2 load, 3 sled, 4 lift platform, 5 kite, 6 the dark spot under a boat on land, 7 a Wick (made anew for each one in each picture, so the poses need no more numbers; whoever draws many kinds of small boxes does the same with 7; the track's falling piece, the cart's lamp and the rider's hands do, and the stone and the sun of a light door, the page and the part on a desk) |
| bodies (48) | 0 you; 1 to 4 boats; 5 sled; 6, 7 free; 8 to 15 falling blocks; 16 to 23 heaps; 24 to 39 creatures; 40 to 47 Wicks. Carts and loads have no body |
| kinds of creatures (`c_k`, in no save) | 1 to 9 the islands' (the head of `creatures.ember`); 10 FLICK, 11 PIPER, 12 SLEEK, 13 DIGGER, 14 SIMMER, 15 GLEED (`long_wild.ember`). They take the same 16 places and bodies and count among the eight peaceful ones; drawn as boxes with model 7, so sprite 58 (DIGGER) is free again |
| hints (bits of `g_hint_seen`) | 0 to 48 (`hints.ember`; 44 to 48 `ll-slag`), 49 to 51 the cords, 56 to 61 the six creatures (`long_wild.ember`; a save is read with 62 bits for them, `0x3FFFFFFF` in `save.ember`); 52 to 55 for whoever comes next |
| names of the lands' tunes | meads, wood, marsh, crags, white, dunes, steam, cinder, each with the section night |
| sprites (64) | 0 to 48 are the game's today; 52 sparks; 53, 54 the smokes (the fallback without a chip); 55 the pot in the hands; 59, 60 birds (58 is free again: the DIGGER is a body of boxes); 49 to 51 the fog of a mouth, thin to thick; 56, 57 a drop and its splash; 61 the spray of a Kettle's jet (`ll-slag`); 62, 63 free (the Wicks are bodies of boxes) |
| pictures of blocks (160) | 62 are free in all: 122 to 159, then 69 to 92. Wave 1 takes 12. By wave at most: 2: 6, 3: 12, 4: 12, 5: 14, 6: 6. A package says how many it took. **Belts took 7:** 80 to 86. Read off the running game (2027-01-01), free are now 87 to 89, 99, 100, 102, 103, 106 to 120, 137 and 159: 24 (109 to 113 were kept for `ll-slag`, which took none). **Cords took 10:** 87, 88, 89, 99, 100, 102, 103, 106, 107, 108. **Wave 2 took 10**, not 6: keg 134, 135, blaze 136, bell 138, hood 139, robe 140, grey cloth 141, boat 90 to 92; so 40 are left for the 44 that waves 3 to 6 may take (track and cart took 12 of them: 142 to 153; the caves 5: 154, 155 and 158 the three colours a door's sun warms through, 156 shine moss, 157 the door's stone): reuse (a box of a body shows only the corner of a picture) or raise the table |
| tags of the save's sections (four letters) | FRAC (the 1/256 parts of the places in the header, ll-game), FIRE (its bits: 0 to 2 the village's stage, 3 burning, 4 the gift is taken, 5 to 11 where the crate stands, 12 it was lit with a bucket of slag and its crate waits for a cold rim: whoever writes one leaves the others), POTS, BOAT, KEGS (lit kegs, blazes, columns of sand that still pour), FOLK, SLAG, ORDR, TRAK, BELT (what the belts have in work: twelve words an entry, 5.5), CORD, GLID, GREA, STRG, WILD, STOR (the entries of the lists the header has no room for, and where bundles lie) |
| shape numbers of `vox_block` | 32, 33, 36 to 43 (section 5.8); 21 to 31, 34, 35, 44 to 63 free |
| the hundreds of a world's number in the list of worlds and in its block (`WF_VER`, word EXT0 + 14; the land is the rest) | 0 the stores are lists of the block, 1 they are things of the land (`ll-stores`), 2 there are belts in it (`ll-belts`; a world gets it with its first belt or spout, one without keeps its 1). 3 there are cords, pulls, plates, lifts or dusk eyes in it (`ll-cords`; with the first of them). A game that knows the list but not the hundred shows the world and never plays it |
| hints (bits of `g_hint_seen`; a save is read with 62 of them, `0x3FFFFFFF` in `save.ember`) | 0 to 43 (`hints.ember`), 49 to 51 a cord, a lift, a dusk eye (`long_cords.ember` `cd_hint`); 44 to 48 and 56 to 61 are taken by packages built at the same time |
| messages (`M_*`, `say`) | 0 to 47; 48 a cord that is too long |
| numbers of the land (`@land(n)`, `@far(n)`, `LL_NEWEST`; a region file holds the one it was built under) | 1 the land of waves 1 to 3, frozen: `cairnlight_land_pins.json` never changes by a byte; 2 the caves, light doors and small places, frozen when published: `cairnlight_land_pins2.json`; 3 wave 6 |
| units a piece, mean / most (limit 480,000 / 720,000 for land 2) | land 1: 345,000 / 601,000; land 2: 405,400 / 680,477 |

### 4.6 Caves

Two flat noises, none in three dimensions: a way runs where one crosses its middle value, a second says how deep it lies, a third opens halls. 56,000 units a piece [PC]. Wave 1: opened only where the ground is steep, about 8 mouths a march (the bare rule has 10 to 65), emberstone and ores in the walls.
Wave 4 gives each a sign that can be read **from outside**:

| Sign at the mouth | Inside | The decision |
|---|---|---|
| a warm shine on the walls | emberstone, or slag in the Cinderlands | light enough to work, or hot enough to burn |
| cold mist | an ice hall, a frozen thing in the wall | dig it out (it wakes a Rimer) or leave it |
| dripping | a lake; its far shore shows only with a lamp | swim in the cold, or bring a boat in blocks |
| a cut stone step | a keeper's stair, one march in three: a stone door that stands open while light of 12 or more lies on it | carry a lamp, dig a shaft for the noon sun, lead slag past |
| gnawed walls | Gnawls, and husks for the whetstone | bait them away, or brick yourself in |

SHINE MOSS grows only on the way to a hall: whoever notices needs no marks.

**As built (2026-12-29, land 2).** `long_caves2.ember` makes them, `long_keeper.ember` is the game's side.

- A lot of 64 x 64 blocks holds at most one site, wholly inside it, so no border of a region (512) ever cuts one. Sites keep clear of fires, villages, roads, the huts of home, rule 1's places and open water below. The nearest signed mouth lies 35 to 212 blocks from home's fire on 60 lands, 89 in the middle; 252 of 320 marches have one at least, 82 of 320 a keeper's stair.
- A mouth is an outcrop 13 wide with a hole that goes down at once; each sign has a shape and a colour of its own. The hall is round, 13 across, up to 6 high.
- **The door opens at light 8, not 12:** slag gives 11 beside the stone, a burning block 10, the ember pot 9. It stands open for whoever is about in the room and shuts behind one who sits down there for the night. It rises through running water; no keg breaks it.
- **By night** a hall with a light in it and a keeper's room are safe places in the words of the goal, and one may sit down there. The way down is none.
- The far map knows no outcrops and no towers (far cells of land 2 are those of land 1), so they appear at about 96 blocks.
- **An old world** is of land 1 and stays so, also where nobody has been yet, until its player chooses GROW. Then every region of 512 blocks in which nothing was ever changed takes land 2. Whoever stood where a rock stands now stands beside it.

### 4.7 Small places

Lots of 64 x 64 blocks, one in two holds a place, never on a road, river or village, never the kind of its eight neighbours. A straight walk meets one every 29 seconds on average [PC]. Each has something to take, to use or to know.

- **Wave 1 (4):** hut with a cache; ring of standing stones, bronze in its middle; star crater with sky-iron; watch post with a far view.
- **Wave 4 (12), built with land 2:** stub of old track with a cart that still rolls (the land cannot hold a cart: the game puts it there once, when one first comes near); broken bridge without a road; sunken boat; charcoal stack; shadow tower (at the hour on its stone the tip of its shadow lies on the cache); well into a cave; sluice with a dry lake; frozen ship; salt pan; keeper's grave with a page; Mossback's nest; an arch, and nothing but an arch.
- **Wave 6 (8, land number 3):** old belt works; bell frame without its bell; bee tree; lightning tree; kite mast; orchard; a kiln still warm; a camp of two Wicks who got lost.

### 4.8 The Wicks, loads and orders (waves 2 and 3)

- **Wicks:** a block and a third high, boxes with feet that walk, two arms and a hood in the colour of the land; where a face would be there is a small flame. Cold, they sit grey. When their fire burns and you come within 44 blocks they wake one after the other over half a minute, windows light up, they carry a block, warm themselves at your hearth, wave to a boat. No talk trees, about 40 short lines. They can lose their light (Gutterwings), never die.
  3 to 6 awake on bodies 40 to 47, about 900 units each when it thinks [W].
- **Load:** a bundle of goods, one block in size, not in the satchel. In the arms you walk 2.5 blocks a second and can neither dig nor swim. That one rule makes bridges, boats and track worth something.
- **Orders:** three on the board, you take one: what, from which land, how far. Two from lands you know, one from a land whose smoke you have only seen. Filled, you choose: **the village builds, or you take** (a machine part, an emberstone, a drawing). Nothing runs out.
- **Stages:** 0 dark. 1 awake (its fire). 2 workshop (2 loads): the land's machine at a third of its price. 3 the link (3 loads): one of harbour, station, mast. 4 the hall (4 loads, wave 6). A stage is 200 to 300 blocks, one every 8 ticks, carried by the folk; about 1.5 KB stored for all four.
  (Built on 2026-12-31, package `ll-landmarks`: each stage has an outline of its own and its place: the workshop beside the board, the station in the west gap of the houses, the mast over the roofs, the harbour at the nearest water within 72 blocks that carries a boat, three deep; none there, none offered. 200 to 480 steps with the scaffold, a minute at most. The loads go from where they were set down to a yard at the building place in a Wick's arms. The three orders ask for three ways: a next land, one behind it or iron, one only seen where grain and salt, which spray spoils, come oftener.)

---

## 5. Blocks that act, boats and carts, light and glass

**Rules for all:** what a block does can be seen from its picture and tried with one button. They work on each other: what is loose falls and is carried, what burns catches fire, what is soft is blown away, light is light. They run only within 48 blocks, in fixed lists; what moved stands still when its land sleeps.

### 5.1 Keg and fire (wave 2)

- 1 KEG = 3 BOARDS + 2 RESIN + 1 EMBERSTONE; from wave 3 also 1 BLACK POWDER load = 8. Two lie in the hut on the way from home and in about one cache of three of every second march; the Emberwood's village gives two. The Emberwood's bowl may be lit with the leaves round it: the third press of USE does it, and the leaves burn. Lit by flame, blaze, slag or another keg; hisses 180 ticks; at most 8 lit at once.
- **The hole:** radius 3 blocks (`r` = 12 quarters). With the shapes and the new blocks about 90 kinds can break, so not a call for each: the 343 cells round the keg are looked at once (which kinds are there), then one `vox_ball(place, 12, 0, over)` for each soft kind that is, usually 3 to 8 calls of under 260 units, about 12,000 units a blast [W]. Cairnstone, bricks, slate brick, clinker, keel, glazed lamps stay by themselves, and each call returns how many blocks it changed: half of that is the loot (kinds in a list of eight heaps).
  Neighbour kegs go off 6 to 18 ticks later. Within 5 blocks you lose up to 3 embers and are thrown back.
- **Blaze:** a burning leaf or reed (id 111) looks at its six neighbours every 30 ticks and burns out after 120; at most 32 at a time. It stops at water and bare ground. Only leaves, reeds, thatch, bales and powder burn.

### 5.1b Water and slag that flow (wave 3, first; the owner's wish of 2026-12-27)

(Built on 2026-12-28, package `ll-flow`: the rule, its numbers and what changed against the lines below are in `plan_FLOW.md`.)

The owner: "queue up water physics ... so that it can spread around both the water and the lava dynamically." An earlier version of this plan had left it out. One mechanism in the console for every liquid, used by water and by slag (5.2 is built on it):

- **What one sees.** Dig a bank, and the river runs into the hole, down the slope, over the edge as a fall, and round what one builds. It spreads up to seven blocks from where it comes on flat ground (slag three, and four times as slowly), thinner with every block; down it always goes first. Take the source away, and it runs dry again. Two sources beside each other make a third (so a well of 2 x 2 never ends); the rivers and lakes of the land are sources.
- **What one can do with it.** Channels, moats, wells, mills later (wave 5); flood a cave, drain a pool by a hole at its foot; blow the bank with a keg; lead slag to a village's forge; water on slag gives clinker, slag into water steams and sets. A bucket carries one source, of water or of slag; it is a wooden pail (4 BOARDS and 1 RESIN at the workstone, as early as the boat). Running water pushes players, creatures, dropped things and the boat, puts out the pot, blazes and small fires, and washes away reeds, crops and torches. Boards and stone hold it.
- **Rules it must keep.** The land's own water (rule 1) is not touched and not stored: only what flowed because of a player is a change, and what ran dry again leaves none. Nothing floods the world: the work a tick has a limit, a front rests at the edge of the made land and goes on when it is there again, a sleeping piece stands still, and a flood ends because of the seven blocks. A dug hole in the sea floor or a keg at a lake must not cost a picture.
- **To be decided by its design, with trials:** where the level of a cell lies (free block numbers are few; a side plane, or levels as shapes of one liquid), how a sloping surface is drawn (the walk's first program must not grow: water already has its own; levels as low boxes in the second pass, or by the height in the water's colours), how light passes, how it is stored in the regions, and what the old islands do (their water stays as it is until this is proven, then flows too).
- **Proof:** a plain model of the same rules in the test, equal after thousands of random digs, dams and buckets, in both kinds of world and over the borders of pieces and regions, after a restart too; no loss and no doubling of sources; a keg at a river bank at 60 pictures a second on the handheld with sound.

### 5.2 Slag and clinker (wave 3)

(Built on 5.1b by `ll-flow`; what it is good for: 5.2b.) The first plan: a list of at most 32 fronts, two of them looked at a tick (about 1,000 units [PC]). It runs down first, then up to three blocks sideways, a step every 24 ticks. A cell that found no way is an ordinary glowing block. Water beside it, or a bucket on it: CLINKER. It lights what burns, and standing in it costs an ember a second and throws you back.
Each step is a lamp set: 0.24 to 0.93 ms for a crater full of them [H], so two a tick are safe. Its surface moves by the clock (the picture flag of 5.8).

### 5.2b What slag and clinker are good for, and the three fires (as built, `ll-slag`, 2027-01-01)

File: `long_slag.ember`; lines in `long_fires` (`fi_rule`, `lf_use`), `long_flow` (the bucket), `long_kegs`, `use` (kiln), `creatures` (a step ahead). Nothing of it is saved: what counts are blocks, the
bucket was in the section `FLOW` before, and the jet begins anew when one comes near. So no world changes its number, and older programs play on in such a world. Fires that burn stay lit, whatever their tower looks like.

**The three questions.** Each is a sight, not a list of steps, and each answer leaves something else behind.

- **Cinderlands.** Slag in the 3 x 3 cells round the bowl and round the top of its post chokes a flame (`SLAG CHOKES A FLAME: 8 LEFT`). The stair ends under that slag, so one climbs outside. Then:
  *water* into the bowl runs over all of it and sets it; the water is scooped up again, a flame lights the bowl, and the tower is a dry black platform for good. Poured on the outer rim it sets only that, and the slag inside is walled in.
  *A bucket of slag* goes into the bowl: that is the fire, no flame, no water. But the rim has been touched, and from then on the tower runs with slag down its walls, and the gift at its foot waits until somebody has cooled the rim after all (`NO CRATE STANDS IN SLAG / COOL THE RIM, AND THE GIFT COMES`). (Kept with the fire, so one that an older game had lit, slag round its bowl or not, gets its gift as it always did.) Without that the quick way was the best in every place.
  *A keg* in the bowl blows the slag out of its bed, if one is six blocks away by then, on a pillar. One keg from inside, under the slag, blows half of it away, and the rest comes down the stair after you.
- **The Kettles.** Every 40 seconds a jet of hot water leaps out of the pool and rains on the tower; three seconds before, the pool boils and rumbles. The bowl takes a flame only in the ten seconds after a jet, and from dry hands: who stood in it is wet
  for longer than that, and his pot is out. So one waits under the turn of the stair and runs up. Or the jet is stopped: a stone *that no keg breaks* (slate brick, brick, clinker) on the vent or over the bowl; any other it throws off,
  and an emberstone left in the bowl, too (they lie beside it). Or the pool is let out by a ditch two deep. A tower whose jet was not stopped is the quickest to light and the worst to fill a pot at. The first jet comes 15 seconds after one has come near, so nobody finds the bowl open by chance.
- **The Pale Sands.** More than 12 blocks of sand in the upper six steps of the stair choke the flame; 42 lie there. By day the wind brings sand back through the twelve gaps between the teeth of the rim, one after the other, into the column of the stair beside the gap or the next one that is open. The more gaps are open, the harder it blows: a gap every 60 ticks less four for each open one.
  With all twelve open that is five blocks a second, and the stair stays full whatever one digs; with six it is less than one. So: shut gaps (anything that does not fall), or dig by night, when the wind rests and the cold bites, or shut some, put a keg three deep and be back with the flame before the sand is. An emberstone may wait in the bowl; it catches at the 12th.

**Good for.** A bucket of slag is a flame for *any* bowl; what that land asks stays. A kiln or a hearth with slag beside it is lit with empty hands and burns a day and a half. Nothing that walks steps into slag: a ditch of it is a moat that is also the lamp
(light 12), and no Gutterwing snuffs it. A kiln, a moat and a bowl are three uses for the one bucket, and it holds one. Poured on a bank it runs three blocks out over the water and sets: a way across, three blocks at a time, with nothing else in the satchel (twelve blocks in about a minute; a boat is quicker, a bridge needs blocks).
CLINKER holds what throws: kegs and jets. Eight lie in the crate of a Cinderlands tower, whose neighbours are Kettles. A village that orders BLACK POWDER wants eight ash and then a bucket of slag scooped in the Cinderlands: before, it wanted a burning leaf, in the one land without leaves, and did not say so.

**Nothing is taken without a warning.** Poured where thatch, a curtain, a crop, a rushlight, a keg or the pot stands within three blocks, the bucket asks: `SLAG WOULD BURN 2 THINGS HERE / PRESS AGAIN TO POUR IT OUT`. Slag crawls (a block in 48 ticks), glows and crackles.
No fire takes the place of something that lies in a bowl (`SOMETHING LIES IN THE BOWL / TAKE IT OUT FIRST`): until now a crate in a bowl was gone with what it held.

**From the draft of 2026-12-29** (`feat/ll-slag`) come three ideas: a count of the slag round the bowl, a vent with a clock, and sand that runs back. Not taken, and why: a bucket of slag that cools to clinker after a minute (it would take the moat and the kiln away from everybody who does not live beside
the Cinderlands, and it takes what one owns without a sign); slag beside the bowl lights it by itself (any block put down near the rim sets the slag going, so the tower lit itself: no question); two vents that open beside a plugged one (nobody could see it); sand written into the stair every 90 ticks, unseen, wherever no board stands beside a cell (boards *in* the stair, and the sand came from nowhere);
a look at 243 cells round each Rimer for slag (its light of 12 keeps them off already); nine words in the save.

**The balance,** played by bots with buttons and sticks (`cairnlight_slag_test.cjs`), from some ten blocks off to the burning bowl, and then reckoned over 200 arrivals (is there a river on the way, are there kegs in the satchel, is a hard stone at hand, what hour is it):

| Fire | Answer | Played | with goods and circumstances, the mean of 200 | cheapest in |
|---|---|---|---|---|
| Cinderlands | water | 15 s | 52 s | 58 % |
| | a bucket of slag (25 s for the gift that waits) | 10 s | 45 s | 19 % |
| | a keg in the bowl | 15 s | 58 s | 24 % |
| Kettles | after the jet, with the pot | 16 s | 16 s | 56 % |
| | a slate brick on the vent | 10 s | 29 s | 44 % |
| | the pool let out | 40 s | 40 s | 0 % (what it has for itself: a spade is enough, and the tower is quiet for good) |
| Pale Sands | all gaps shut, then dig | 33 s | 42 s | 33 % |
| | six gaps shut, then dig in a hurry | 39 s | 44 s | 0 % (six blocks fewer to put) |
| | six gaps shut, a keg, and be quick | 16 s | 54 s | 50 % |
| | dig by night | 26 s | 186 s, most of it waiting for the night | 17 % |

The same bot in the Pale Sands by day, gaps left open: twelve, never (41 of 42 blocks lie there after 56 s and 112 dug); nine, not in 85 s; eight, 49 s; seven, 43 s; six, 40 to 43 s; none, 33 s. (Before the wind was changed on the same day: twelve 48 to 80 s, six 40 to 48 s, and a slower bot lost with four.)

No answer costs less than half of the second best (0.87, 0.54, 0.95), and in each land another one than the usual is the cheapest in four places of ten or more.

**Costs.** Units a tick, middle: away from the three towers 249,076 before, 249,289 after (a bare floor, drawn by the processor); beside a tower of the Kettles 127,741 and 130,059 (1 in 100: 149,613 and 156,459), of the Pale Sands with the wind in the stair 127,916 and 129,835,
of the Cinderlands 126,056 and 126,269. The dearest tick of all play by bots: 755,000 of 2,000,000, in a flood; of random play 1,281,000 (one tick of the 60 rounds of seed 2). **Text:** 948,571 bytes before, 961,034 after. Pictures of blocks: none; sprite 61; five hints (49 of the 56 that the save's word holds).
Not measured on the handheld: `romi_work/slag/bench` is ready (a walk round each tower, and the jet and the wind without a pause).

**Tests:** `cairnlight_slag_test.cjs` (in the web gate, in five parts): untouched towers of the three lands, of the Emberwood and of the Teeth refuse every flame at every hour; the jet second by second; seven things that look like answers and are none; the uses; every answer played; random play at the three towers with saves, deaths and a machine that is switched off (20 seeds, two of them of 60 rounds). Each rule has a control.

### 5.3 Boat (wave 2)

- 6 BOARDS + 1 RESIN (home's village gives both); or found. A thing that sleeps with its land. The model: twelve boxes in sixteenths, a lamp low on the stem, under the eye of whoever sits in it (light by 5.8). `vox_model` and `vox_body` are the trial's words.

```ember
fn bm(m: i64, x0: i64, y0: i64, z0: i64, x1: i64, y1: i64, z1: i64, t: i64) {    // a box in sixteenths of a block; t its picture; the lamp's picture glows
    vox_model(m, (x0 + 128) | ((y0 + 128) << 8) | ((z0 + 128) << 16), (x1 + 128) | ((y1 + 128) << 8) | ((z1 + 128) << 16), t | (t << 8) | (t == T_LAMP ? 65536 : 0));
}
// hull: floor, two sides, stern, bow, stem; two benches; two oars; mast and lamp (T dark boards, D light boards)
bm(0, -8, 0, -16,  8, 2, 16, T);   bm(0, -10, 1, -16, -8, 8, 16, T);  bm(0, 8, 1, -16, 10, 8, 16, T);   bm(0, -8, 1, -18, 8, 9, -16, T);
bm(0, -7, 1, 16,   7, 9, 20, T);   bm(0, -3, 3, 20,   3, 11, 24, T);  bm(0, -8, 5, -7, 8, 6, -2, D);    bm(0, -8, 5, 5,  8, 6, 9, D);
bm(0, -24, 7, -2, -10, 8, 0, D);   bm(0, 10, 7, -2,  24, 8, 0, D);    bm(0, -1, 11, 21, 1, 19, 23, D);  bm(0, -2, 17, 24, 2, 21, 28, T_LAMP);
// a cart: floor, four walls, four wheels (I iron, W black)
bm(1, -7, 3, -10, 7, 5, 10, I);    bm(1, -9, 4, -10, -7, 12, 10, I);  bm(1, 7, 4, -10, 9, 12, 10, I);   bm(1, -9, 4, -12, 9, 12, -10, I);  bm(1, -9, 4, 10, 9, 12, 12, I);
bm(1, -10, 0, -8, -8, 4, -4, W);   bm(1, 8, 0, -8,  10, 4, -4, W);    bm(1, -10, 0, 4, -8, 4, 8, W);    bm(1, 8, 0, 4, 10, 4, 8, W);
```

- **Feel:** full speed 7 blocks a second (478 of 1/4,096 block a tick) after 2 seconds, glides on for 3; turns 45 degrees a second at full speed, more slowly when standing; rocks by a sine of 1/16 block. The look follows it by a sixth of the difference a tick, the right stick looks freely. Three blocks of water are enough. It beaches: push it off.
- **It is a choice:** the pot stays dry, two loads, no Rimer swims; but the river is a detour, reeds slow it, ice stops it, the gale pushes on lakes.
- At most four bodies are drawn within 24 blocks, farther ones not at all; a dark spot lies under each.

### 5.4 Track and carts (wave 4)

As built (2026-12-28, `ll-track`; the first plan is below). Files: `long_track.ember` (pieces, pictures), `long_lay.ember` (laying), `long_station.ember`, `long_cart.ember` (the cart's own life), `long_ride.ember` (the rider).

- **Price:** 16 pieces from 1 BRONZE and 2 BOARDS, not 8: ore for 8 would have been a week's digging for one march. CART 3 BRONZE and 4 BOARDS. A march takes 200 to 400 pieces and 2 to 5 minutes.
- **Laying** shows nine pieces ahead and says why it stops. It steps one block in three, cuts up to three over the rail, fills one, goes in under a roof, under trees and through a tunnel. A gap gets a board under each piece and a trestle under every sixth. Over water that has run onto the ground the line goes up a step and lies dry. In a brook no board is laid: the water runs on under the rails. B gives everything back, still water too.
- **The cart** is thing kind 11: a = the way along, exit, entry, and the bits ridden, strayed, held, backwards, stopped by water; b = speed; c = wagons (up to 3, drawn, no things of their own) and load. At most 10 blocks a second (`CT_VMAX`, 7 until `ll-fast`). Saved in section `TRAK`: ridden, the old line is built, the help lines already shown.
- **Water** over its floor (three eighths) stops it softly; it goes on by itself when that is gone; the pole gives 1.6 blocks a second in it. **Slag** is a wall to it. A **keg** takes the track, never the cart: it goes to the nearest track within three blocks, or stands on the floor of the hole.
- **Taking it along:** the button that digs, held on it for 0.4 s: the last wagon, the next, the cart.
- **The old line** near home's fire is built once, when that fire burns, while the player is in the tower's stairwell or looks the other way: before the door first, behind the tower where that ground does not fit. In the first minute there is the pot, the stair and nothing else.
- **The bell** beside a stop walks the line, 64 pieces a tick, and brings the nearest empty cart whose land is awake.
- **The picture:** built things (flag 0), rails one texel wide on ties; where a piece is under three pixels wide the land's shader gives it the picture of iron, so far track is one light line, unbroken as long as it is a pixel high. (Bands of light and wood in between looked better at nine blocks and cost the chip 0.8 ms a picture, also with no track in view: dropped.)

The first plan:

- **A block with rails on its top**, laid *into* the ground: a cube, so it costs the picture nothing. It chooses its picture by its neighbours.
- **Laying is a mode:** track in the hand, hold USE and walk; it is laid before you and digs or fills one block by itself. More than one block of height in three: `TOO STEEP: CUT, BANK OR BRIDGE`. So a line is a row of decisions: round the hill, over it, or through it with kegs. 8 pieces from 1 BRONZE and 2 BOARDS; a line across a march is 40 bronze, a third of that at the workshop of the Teeth.
- **A cart is not a body on rails but a number:** which piece of track, and how far along it. It cannot leave them. Downhill it gains, uphill it loses, loads count, iron doubly; on the flat it rolls a hundred blocks (from 7 blocks a second; two hundred from 10). At most 10 blocks a second. 400 units a tick, 540 at most [PC].
- **Points** are thrown by looking left or right as you come up; **the stop** holds a cart until you leave it. The cart stops at the edge of what is ready. One nobody sits in stops when its land sleeps.

**Why 10 blocks a second is the limit for everything:** the horizon has to be made as fast as one rides. 10.7 far cells a tick are needed straight ahead and **15.1 on the diagonal**; 50,000 units pay for 11.9 at 4,190 units a cell, for 14.3 at 3,500. So the diagonal does not fit today's budget: 60,000 units give 17 cells only if a cell costs the 3,500 wanted from `ll-land`; at today's 4,190 they give 14.3, still too few. So `ll-fast` sets the budget while moving fast to what 16 cells cost by the rule's measured price (at most 70,000), and that step is not optional. The near land is made at about one piece in three ticks (64 blocks are ready after 190 to 245 ticks); 10 blocks a second need one in six straight and one in 4.2 on the diagonal: twice and 1.4 times what is needed, not more [W]. A dearer rule (rule 2, 480,000 units) must not add a tick to a piece.

### 5.4b Fast land (as built, `ll-fast`, 2027-01-01)

**What the player gets.** Rail carts go 10 blocks a second, and the land and the horizon stand ahead of them, on the diagonal too, in land 2 with its dear pieces. A later start of an unchanged game no longer reads, checks and lowers its text.

**Why the diagonal was no question of money.** The paragraph above counts a square of far cells: 10.7 new ones a tick straight ahead, 15.1 on the diagonal. But a view of 480 blocks is round. What a ray can meet lies within 121.4 cells of the eye's cell, and a round of 123 sweeps **10.3 new cells a tick at 10 blocks a second in every direction** [PC]. The corners get their coarse cells as ever (the walk never meets a cell that is not there), and exact ones when the camera goes slower than 3 blocks a second.

| [PC], 3,000 ticks at 10 blocks a second | before | now |
|---|---|---|
| a far cell, units, straight / diagonal | 3,221 / 3,322 | 2,811 / 2,864 |
| far map, units a tick, straight / diagonal | 42,900 / 52,200 (all there was) | 31,300 / 37,400 |
| exact cells round the eye, diagonal (120 are seen) | 113 and falling | 121 |
| real blocks ready round the eye, straight / diagonal (96 are shown) | 105 / 106 | the same |
| sent a tick without the sun map, straight / diagonal | 58 / 102 KB | 18.6 / 26.8 KB |
| the far map's time a tick on the diagonal, of it the sweep of the sun's byte (a busy computer) | 0.096, 0.065 ms | 0.052, 0.028 ms |

- **The price of a cell** fell by an eighth, nearly all of it in the rule: what is seldom (a tower, a village, water, the crowns beside a tree) lies in functions of its own, because a body is charged whole. A million cells of twenty seeds are the same as before. The order had to be watched: the rule finds out once what is near a piece, and the round filled by distance alone jumped from one flank to the other, 200 cells and another march away (3,580 units a cell on the diagonal). In shells of four cells, each along its arc, and a missing cell always with all of its 4 x 4, it is 3,210, and 2,860 with the new rule.
- **Either would have done, both leave room.** With the cheaper rule alone the square just holds 10 blocks a second on the diagonal, with nothing left of the budget; the round holds it with a quarter of the budget free, for a dearer rule.
- **The budget** stays at 50,000 units. Only where a rule is dear and the camera fast is it what the swept cells cost by the measured price and a quarter more, 70,000 at most (`kFarRideBudget`).
- **Sending.** A piece that is still being made is not sent (it went up empty, then again in parts; no walk goes there before it is ready). Of a whole piece goes the rectangle of columns that changed; light that moved goes to the light's plane only, for the cells' plane is only asked which block a cell holds. The map of heights goes by sixteen columns, not by rows of 256. A host says that it can do this (`ec_vox_rects`); an older page with a newer module gets whole pieces as before.
- **What limits the speed now:** the near land. At 14 blocks a second on the diagonal 96 blocks are still ready, at 16 only 86; the horizon holds at 16.
- **Tests:** `vox_ride_test` rides 500 blocks in four directions over three seeds, by units, no clock: land and horizon ahead, the sun's byte against one worked out cell by cell, and three copies made from the planner's ops alone against the world. Controls: at 12 blocks a second the square does not hold the diagonal and the round does; a host that leaves out a column or a row is seen. A sweep of 100 rides over 25 seeds: never fewer than 101 blocks and 121 cells.

**The start.** Most of a start was the front end: reading, checking and lowering 949 KB of text. None of it depends on anything but the text and the program. So the first start writes the lowered program with its tables as an **image** (`console/core/cart_image.cpp`, 2.4 MB for this game, beside the saved shader programs, written by a thread while the game already runs), and a later start reads it. Machine code is not in it: it is made at every start as ever.
- **Cost:** on a computer from the text 235 ms, from the image 70, of which 53 are the machine code. The handheld's program under the emulator of its processor (its times are near the real ones): 1,915 and 550 ms. Writing the image takes 0.4 s there, on a thread that lets the game go first.
- **The same program:** for all 29 games the cart from its image has the same messages, the same lowered program, the same machine code for both processors at two levels and the same run as the one from its text (`cart_image_test`).
- **Nothing on a card is trusted.** A checksum would not do, for whoever can write the file can write its checksum, and the code runs without the checks of the front end. The file carries a keyed checksum. The key is made of 32 random bytes drawn on the device, of the device's own number, which does not lie on the games' card, and of the build of the program. A file that is damaged, made up, from another version or carried over from another device (its key file with it) does not fit, is removed, and the cart is compiled from its text. Where a device has no number there are no images. After a crash, at whatever level of the code, all of them are forgotten. The names carry a mark of the build, and the first image a new build stores takes those of the others away. While less than 64 MB are free none is stored: the saves come first. `EMBER_CART_IMAGES=off` turns them off.
- **Left out:** reading the text on several threads. It would save about 0.25 s of a *first* start only, and it lies in the language's parser, where every other host would carry it.

### 5.5 Belts, cords, lift, bells (wave 5)

**Belts as built (2027-01-01, `ll-belts`).** `long_belts.ember`, its head first. Cords, plates, the lift and the bells follow below.

- **What the player gets.** BELT (48 to 51, one number a way): eight from 1 BRONZE and 2 BOARDS, at the workstone. SPOUT (52): 2 BRONZE and 3 BOARDS. With a belt in the hand, the button that places puts one **into** the ground one points at, and it runs the way one looks; while the button stays down the line goes on toward what one points at (three blocks ahead where nothing is in reach), up or down by a block, and a turn of the look makes a corner: the last belt leads to the next. On a floor that is no ground it lies on top. One that lies there turns when one presses on it. The ground it replaces is not given back (as with track). One line of help the first time a belt or a spout is in the hand, a name, a line of use; `TAKE IT` over a belt with something on it. Where one meets the first belt is the recipe; the old belt works come with wave 6.
- **It carries at 2.5 blocks a second** whatever stands or lies on it: you, creatures, what you drop, bundles, sand and ash. A body makes a second step of its own (`be_ride`), so its own speed, the careful button and walls work as ever. What one lets go of over a belt is a good from the moment it lies there; what one digs beside a belt still flies to one. A bundle gives the belt one stack after the other. Loose sand that comes to lie on a belt rides as a block of its full size, goes into a crate as SAND, and pours off an open end.
- **Goods** lie in the cell over a belt, one stack a cell, and are in the next cell after 24 ticks. They go round corners, up and down by one block, into each other's way and wait. At an open end they stay on the last belt: nothing falls into nothing. **Walking over a belt takes nothing off it** (one crosses one's own lines all day); USE on the belt does, and what lies on the ground because its belt is gone is picked up by touch.
- **A spout** pours 15 of a thing every 72 ticks (12.5 a second: a full crate in 64 seconds) from the crate or the finished kiln beside it (four sides and above) onto the belts beside it, in turn. A belt that runs into a spout fills the crates and kilns beside that, else goes on behind it. **A crate at the end** takes what has room; then the line stands. An open crate stands the belts at it until it is shut. A cache nobody has opened gives and takes nothing.
- **Kilns:** a belt gives a kiln what it bakes and what it burns; while it burns it feeds itself and begins the next work by itself, and a spout beside it takes the work out (then it is not handed to you). So copper, tin and boards go in at one side and bronze comes out at the other. A kiln that has gone out waits for somebody who lights it; the hours one sleeps are not fed. It takes a stack of a kind and then lets the line stand or go on to the next kiln; but as long as what belongs to an ore is missing it takes up to 15 stacks of it, because on one belt the tin stands behind the copper. So a crate with the ores of one recipe in any order feeds a kiln without a hand. (Two other ways were looked at: a spout that gives its kinds in turn is not enough, for three COPPER go with one TIN and the line stands again as soon as the kiln is full of tin; a kiln that always takes 15 stacks would leave nothing for a second one behind it.)
- **The slats move by the picture flag of 5.8,** a texel in 3 ticks, exactly as fast as what rides. The speed is the console's (`vox_block`, flags + n x 65,536), for the chip and the processor's twin at every distance; without one it is 12 as before. `vox_draw` without a chip shows them at rest, so the picture has a mark that points the way.
- **How the goods are kept safe.** The belts never touch the land. Whatever is at work near you (within 56 blocks) is an entry in the game's own block, beside the satchel, with the same steps as the hands of 6.5b: a crate the belts use, a tray of up to eight goods for a piece of 16 x 16 blocks (kind 50), what a kiln was given (kind 54). So a stack that goes from a crate onto a belt, over the border of two region files and into another crate moves within one file, and a battery that dies shows all of a move or none of it. An entry goes into the land when the block that holds it is safe, and out of the block when the land's file holds it; a write that fails or a damaged region keeps it in the block. A crate is at work or in the player's hand, never both: opening takes it over, and the belts take it back once it is shut. **Nothing asks for a save while belts run** (three lines for 5,600 ticks: the 3 saves of the clock); who walks away from them asks once, at 76 blocks, and the land takes what is on them while it is still there. What it could not take waits in the block until one comes back. Two faults of the first version, found in review, doubled goods in ordinary play, and both were a thing read before something else changed it: the step of an entry was read before the kiln used some of it, and written over afterwards; and the list of the bundles near by, which may be four ticks old, still named one that was already in hand. So: a step is read after everything that can change the entry, and whoever asks the land for a bundle gets the one in hand if there is one. A third one lost goods: when one comes back from far away (after a death, say), the blocks of a piece of land are there some ticks before its things, and a good that went on just then found no tray in that piece and began one over the sleeping one. So a tray, and what a kiln was given, are begun only where the land has all its things (`st_cover`).
- **Limits.** 128 entries at once (32 lines use 80); with eight left the spouts wait. 64 things on a piece of land: a spout there is refused with the sentence of the crates; goods ride through it and stay in the block. Land that cannot be stored never begins more than 84 entries.
- **Older programs.** The hundred of a world's number (4.9) covers belts only since it has a new value: to the game of the day before, 1xx is a world it may play, and it leaves out the section BELT when it saves. So a world becomes a 2xx before its first belt or spout is set; that game, and every one with the list of worlds, then shows it in red and never writes its block (tested with that very game, and with a world that was not marked, which it plays). A world without belts keeps its number. The game from before the list of worlds still plays HOME from slot 3: it takes belts for blocks it does not know and leaves the section out of its saves, so the crates at belts and the goods on them fall back to what the land took last; what one put in or took out since then is lost or there twice. Nothing in the block can stop that game without making it lay a new world over the old one.
- **The night.** A Rimer walks 3.4 blocks a second, so a belt against it leaves it 0.9: it comes over, slowly, and one that lifts its arms on a belt is carried off before it strikes. Bots in the open, a full night's tenth each: who only stands there behind four rows of belts is struck half as often (62 and 129 blows at HARSH, day 5); behind one or two rows as often as without; who strikes back is struck 6 times and not 8. A GNAWL or a Slagling (1.5 to 1.6) does not get over at all, a Gutterwing and a Drift fly. So a moat buys time to strike and does not replace a wall.
- **Costs (units a tick).** 32 lines of six and seven belts (208) with crates at both ends and 76 goods on them, against the same lines standing still: 9,440 more in the middle, 9,030 in the mean, 17,900 in one tick of a hundred; the dearest tick 296,000 of 2,000,000. The aim was 6,000. About 3,000 are the twelve pictures (never more are drawn, and only those before you), 1,000 the search for them, the rest the steps of the goods and the spouts. Nothing asks a good before its time has come, and a cell finds its good by its number. Who has no belts pays nothing that can be measured. Decided: this is accepted.
- **On the handheld (2027-01-01, the same 32 lines; the middle of a tick in ms, two runs where two numbers stand):** walking 4.59 with the lines standing empty, 5.13 with 76 goods on them; at night 4.57 and 4.25 empty, 4.46 and 4.34 with goods; with a save every 4 seconds 4.23 and 4.27, then 4.75 and 4.31; asleep and awake every 9 seconds 4.74 and 4.97, then 5.11 and 4.92. One tick in a hundred takes 7.0 to 7.9 ms empty and 7.6 to 8.4 with goods; three slow ticks a run, as before. A floor without belts: 4.27 in the game before this package, 4.46 now. A later start: 2.26 and 2.37 s.
- **Text:** 923,616 bytes before, 948,571 after. The belts take about 31,500; the sizes of the creatures, hardness, tools, the names of lands and ways in tables and the rows of the hints that say the same in every world gave back 6,700.
- **Tests:** `cairnlight_belts_test.cjs` (in the web gate, in four processes beside the stores test, whose driver, host and books it uses). Laying with the real buttons, riding, lines, sand, belts dug away, buried and blown up, 64 things on a piece, every entry in use, damaged land, land that sleeps, the game of the day before. What finds no room stays where it is: beside a spout in the line, in a satchel, under thirteen blocks, before a kiln, at the edge of what runs, and in land that is just waking. A line of belts is laid under 24 bundles with the button held, at each of the 24 ticks at which bundles are looked at. Kilns fed by belts are lit, dug away, blown up, and lit again after a night at every step of what they were given; the ore, what became of it, and the fuel are counted. A line over the border of two region files, and one from crate to kiln to crate, each in six plans of writes that work, fail once or for a while: the battery dies at every moment at which something has reached the store (167 and 191 in all), each time everything is there. Random play at NORMAL and HARSH in three places, one of them across such a border, with kilns: 20 runs of 30 rounds and two of 60, 13,679 actions, 802 lines built (102 over the border, 252 with a kiln), 550 kills, 390 rounds in which writes fail, 259 deaths, 275 blasts, 4,240 crates opened and 1,062 of them left open while the belts ran; and round three kilns 8 runs of 20 rounds, 6,212 actions, 130 kills, 445 fires lit: every item counted after each round, none lost, none doubled. 33 controls: a game that is wrong in one line must fail.
- **Left out:** sorting; loads of the villages and carts on a belt; a bundle that rides as a whole; slats that stop when the line stands; goods beyond the nearest twelve are not drawn.

**Cords as built (2027-01-01, `ll-cords`).** `long_cords.ember`, its head first.

- **What the player gets.** CORD (53, 54): eight from 4 REEDS and 1 RESIN. PULL (57, 58): 1 BOARDS and 1 CORD. PLATE (55, 56): 2 SLATE and 1 CORD. LIFT (59): 4 BRONZE, 2 BOARDS, 4 CORD. DUSK EYE (60): 1 GLASS, 1 EMBERSTONE, 1 BRONZE. BELL: 2 BRONZE and 1 BOARDS, so that one has a bell of one's own. All at the workstone. One line of help the first time a cord (or a pull, a plate), a lift, a dusk eye is in the hand.
- **A cord goes into** the ground, the boards, the bricks one points at, floor or wall: what was built comes back into the satchel, the ground does not, as with track and belts. As long as the button stays down it is drawn on along what one looks at, and nothing is piled up; with the careful button it is set in front, like any block. It has the same picture on all sides, so it joins whatever lies beside it; pulled it glows.
- **A net** is what hangs together, side to side, of cords, pulls, plates and dusk eyes: 48 cells at most, one more is refused (`A CORD HAS 48 PARTS AT MOST`). It is pulled while one of its sources is. **All pulls on one cord move together,** so a room or a shaft has one at each end and no gate is needed for it. A plate is pulled by you, a creature, a heap, a bundle, a load, a good a belt laid there, and two thirds of a second longer. Blocks are no weight: no crate, no sand, no lift. A dusk eye pulls from nightfall until morning. No gates, no memory; of two nets beside one door the one that is pulled counts.
- **What hears it,** beside any cell of the net: lamps (lit while it is pulled, without kindling), doors and shutters (open), points (thrown), stops (let the cart go, back where the line ends there), belts and spouts (**decided: pulled they stand**, so a cord that nobody pulls changes nothing about a line), lifts (up). Only the moment of a pull: kegs (lit; one set down beside a pulled cord is not), bells (rung, heard 64 blocks, the note is that of the block under it; beside a harbour or a stop it calls the boat or the cart as by hand), a sluice plug (drawn). Glazed lamps, rushlights and windows do not hear: they have no second number, or their own rule.
- **A door never shuts on anybody.** Who stands in its leaf keeps it open; it is tried again every eight ticks.
- **The lift** climbs along the cord beside it, a block every 8 ticks: up while it is pulled, down when it is let go, as far as cells of a net go on beside it. So its two marks are the ends of the cord, and nothing has to be set. It carries you, creatures, Wicks, heaps, bundles, loads and goods of the belts. A belt that ends at it lays a stack on it, and a belt that leads away from its other end takes that on: goods up a cliff, a stack a ride. First it asks: has everybody on it room one block higher, is nobody and nothing under it? If not it stands, and asks again. What lies on it needs its room as well: a lift with goods on it stops one block sooner under a ceiling. **Decided: it waits before a spring or a lake** (taken into its cell the water would be gone for good), while running water gives way and comes again by itself; and it does not come down into an empty boat. One that stands hands its goods to a belt beside it. Who stands on its edge when it sets out is taken to its middle, or put off it when his middle is beside it. The eye goes evenly. Several side by side, each with a cord beside it, go together and make a wider floor.
- **Nothing runs for ever.** Decided: a lift weighs nothing for a plate, and a plate counts whoever has his middle on it. What was left was a heap that lies half on a plate and half on the lift which that plate pulls: up with the lift, off the plate, down, on the plate. The lift takes it to its middle, and there it rests (the control without that goes up and down for ever). Goods on a belt that runs over a plate pull and let go again and again, as long as the belt runs: one look at one net in 40 ticks at most.
- **Where the truth is.** The number of a source's block is its state, and the land keeps it. The numbers of the cords are only the picture, and so are lamps, doors and points. So the save holds nothing about a net: each source is marked by a thing of the land (kind 51), and when one comes within 52 blocks its net is looked through once and everybody is told. A net half told when the battery died, one of which the other half is in an older file, one that slept through the nightfall: all the same case. A net of which a part is not made yet is left as it is and asked again. A pulled cord that lost its source is found by the slow look round you that also finds lost blazes.
- **How what rides is kept safe.** The lift moves with two `vox_set` in one column, so one file of the land has it once, always. A bundle goes as two entries of one block (6.5b); back in a cell it left a moment ago it takes up the entry that says so, for two entries for one cell would delete what the other one put. After a start whoever was on a lift stands on it again: the land may be a moment newer than the block.
- **Costs.** One net at a time: looked through in one tick, then told 12 cells a tick, at most three lamps (light is dear), what the player did first. Units a tick, the middle: an empty floor 238,000 in the game before this package and 238,800 now; with twelve nets of 40 cells at rest, each with a pull, a plate, six lamps, a door and a lift, 241,500 (most of it the plates, which ask every four ticks who stands on them); all twelve pulled or let go every two seconds 300,200, one tick in a hundred 375,800. A look through a net of 48 cells costs 21,000, telling twelve of them 15,000; the dearest tick seen is 417,000 of 2,000,000. Who has no cords pays 800, for longer functions that every tick asks.
- **Older programs.** With the first of these things a world becomes a 3xx: the game of the belts has no look, no name and no hardness for 53 to 60. It shows the world in red and does not play it. A world without them keeps its number.
- **Text:** 948,571 bytes before, 966,111 after. The cords take about 22,000; the types of plain local names, left out in the files of track, cart, boat, shapes and stores, gave back 4,500 (the compiled code is the same: every function as long as before, the same units and the same world after 500 ticks).
- **Tests:** `cairnlight_cords_test.cjs` (in the web gate, in four processes; driver, host and books are those of the stores and the belts). Names and recipes; nets of 48 parts, cut and mended; a lamp between two nets; plates, and the door between two of them; everything that hears a cord; nightfall, also while one is away; where a cord goes; the lift with each thing it carries, before a ceiling, over somebody's head, with somebody on its edge, two side by side, up a cliff between two lines of belts; a net whose far end is not made yet; the game of the day before. The battery dies at every moment of a ride (25). A net with lamps, a door, a line of belts and a lift with fifteen stacks on it lies over the border of two region files, in six plans of writes that work, fail once or for a while: 126 moments, and each time every lamp, door and cord is as its pulls say, there is one lift, and every item is there once. Random play at NORMAL and HARSH in two places, one of them across such a border: two worlds of 60 rounds each, 1,942 actions, 175 nets built, 370 pulls, 289 rides, 128 bundles put on a lift, 51 blasts, 96 kills, 34 deaths, 44 rounds in which writes fail; and lifts with bundles and little else, 80 rounds, 873 actions, 61 kills: after each round every net, every lift and every item was looked at, none wrong, none lost, none doubled. After the join two more worlds of 30 rounds each on the repaired text (1,021 actions, 48 kills, a cord dug 29 times while its net was being told): the same. 32 controls: a game that is wrong in one line must fail.
- **What random play found** (and no section had): a lamp between two nets went out when the other net was told, where only a plate nobody stood on touched it; a lamp beside a pulled cord stayed out where its piece of land holds 64 things; a pulled cord whose pull lies in an older file was never asked in three cells of four. The short tests found two before: who stood on a lift when the battery died fell down the shaft after the start, and a lift at the top of the world pushed one into itself.
- **What a second pair of eyes found** (all repaired, each with a test that fails on the old text): a cord that was dug while its net was being told came back, and its heap lay there, too (a net now writes only where a cord still is); goods went through a ceiling; one lift that waited kept the goods on every other lift; a lift took a spring out of its shaft; a pull in the tick in which a blast asks for more than 64 cords was heard by nobody; a seventeenth lift was forgotten; a lift on its way down whose net had lost its pull stayed where it was when one went away. Random play now digs while a net is told and counts cords, lamps and sources, and plays one fixed scene before its rounds, so that no control hangs on a seed.
- **Left out:** slats that stand still on a belt that stands (a belt has no number for it; the cord beside it glows); a lift that onlookers see go evenly (its block goes by whole blocks, only the eye of whoever rides goes evenly).
- **Limits.** 64 sources within 52 blocks, the nearest count; 128 belts, spouts and pieces of track that stand at once; 16 lifts on their way at once: another one asks again until there is a place, and one that only waits (under a ceiling, say) gives its place away.

The first plan for the bells: heard 64 blocks; its note by the block under it; it calls the nearest empty boat to a harbour and cart to a station. Built as above.

### 5.6 Sled and kite (wave 6)

**Sled:** snow and sand let it glide to 10 blocks a second, everything else stops it; one load; the question is how high one climbs for it and where it ends. **Kite:** step off a height: 7 blocks a second, one block down for every six forward, up in a gale on the windward side. From 49 down to 20 that is 170 blocks: over a river and into the next land. The question before the jump: is it far enough?

### 5.7 Glass and ice one sees through (wave 3)

As built (2026-12-28, `ll-glass`; the first plan was the trial's form f, commit `7edc59ca`):

- **Light:** shape numbers 33 (glass) and 34 (ice) are clear: sky light, lamps and the sun go through. It costs the chip nothing.
- **Glass.** The first walk stops at a pane as at a cube; a second pass, drawn only while a clear block or a shape is in view, goes on (`see_clear_glsl`; the processor's twin is `seek`). The first pane within 10 blocks bends the look (Snell, 1.5, thrown back where it cannot get out); farther panes and all after the first are looked through straight. The look ends 48 blocks behind the first pane, in haze.
  What is frame and what is hole is `vox_skin`'s rule for built things (`e_vox_built`), asked by the walk and by the colours, so a pane has its frame at every distance. The place of the hit is handed over, because behind a bend it does not follow from the look.
- **Ice** ends the look at its face. `land` gives it a face of its own: milky, the sky in it, white outer edges, blue cracks near by; the light a block deep in it shines through, so a lamp makes a cave of ice glow at night.
- **The word** for a cart is `vox_behind(x, y, reach)` with `panes` and `pane` in its `Hit`. Tint: 0.85 of the light a pane, a cooler step where that hue can be as light, the sky at low angles, light streaks four blocks long, a lighter top row.
- **What was tried and dropped,** each measured by view in the real program with every picture drawn: the whole look through ice, cell by cell (ice 27 to 32 ms a picture where 11 are the land's own); a second wall of ice as a solid block (rough); a look three cells deep into ice (torn dark patches); the first pass's nested walk after the pane, a tight loop for free columns, fewer reads, fewer live numbers, shapes and plants left out of the text (no gain, or worse); 16 or 32 blocks behind a pane instead of 48 (0.5 ms).
- **The price** [H]: section 6.1.

### 5.8 Living light (wave 2) and weather (wave 5)

- **No new flag bits.** The flags of `vox_block` are full, but their shape number (times 256) has 43 values (21 to 63) that mean a plain cube today. Some of them get a meaning: **32** only the texels of glowing colours are at full strength (veins, lit windows, slag under a crust); **33** clear (5.7);
  **36 + q** the picture on top slides by the clock toward side q (one texel in 12 ticks, or in n: flags + n x 65,536, since the belts, which take 3); **40 + q** slides and glows: molten stuff, which `vox_skin` treats as loose (slag flows at every distance, while 36 + q, the slats of a belt, stays a built thing with lines). Bodies, paths and the walk go on seeing cubes; the look table gets one row for it.
- **Up to 8 lamps in the pixel:** place, reach, strength. The cart chooses them by strength over distance, with a bonus for those in use, so none flickers; one that drops out fades for 8 ticks. A branch on their number, so a picture without lamps pays nothing.
- **The far map's third and fourth byte:** how much of the sun reaches a far cell (0 to 255), and a lamp standing there. A village at night 300 blocks away is a handful of sparks, and a reason to walk there.
- **Weather:** mist thickens the haze first and turns its hue only from the third of seven steps (else brown earth goes olive); the shadows of drifting clouds; light in the air (2.5), its strength by "how little sky does the eye's cell see" and by the first and last hour.

### 5.9 Water that lives (as built, `ll-water`, 2027-01-01)

**What the player gets.** A river drifts along its bed, a block a second, with bits of foam on it, round every bend; a lake, a pond and the sea keep their waves, and where a river opens into a lake nobody sees where the one begins. Rings spread where somebody comes into the water or wades in it, where a heap or a block of sand falls in, where the blades of the oars dip, and all over the water while sleet falls. The boat one rows draws two arms of short waves from its bow and stirred water behind its stern; they bend when it turns. A boat in which nobody rows goes with the river, 0.4 blocks a second. The game's half is `long_drift.ember`, the shader's `gpu_water.ember`; their heads first.

- **Which way a river runs.** A river lies on the border of two marches, and all water has one level: the land gives no downhill. The rule is now: **the march whose fire stands farther east is on the river's left.** So rivers run from the cold north to the hot south on the whole, and because that puts all marches in one order there is no meeting of rivers at which all of them end or all of them begin. The way is that of the border, bent as the rule of the land bends it (`ll_two_cell`): followed from the middle of a river, 99.6 of 100 steps over 300 blocks lie on water. It hangs on the seed and the place alone, so it is the same for everybody. Nothing of the land was changed: no pin moved.
- **How a pixel knows it.** The run is worked out at places 8 blocks apart, 16 x 16 of them round the player, a byte each (`gl_wat`); the shader goes between four of them. Every place has its cell for ever, so nothing moves in the picture when the player does, and the run fades from 32 to 48 blocks before the eye, where no ripple is seen any more.
- **How water drifts along a bend without being torn.** A pattern that is pushed along a changing direction is stretched without end. So each pixel looks upstream, farther and farther, for five seconds, and then begins anew somewhere else across the river. Round that moment the ripples lie down there: a calm band that runs over the water, as rivers have them. Where the run is 0 it is the still water's picture, to the pixel: that is why there is no seam at a lake. (The first version let two such looks fade into each other. It cost the handheld 1.7 ms a picture along a river and looked no better.)
- **Rings** are six numbers of the shader (`gl_r0` to `gl_r5`: where, how wide by now, how high) inside one box round all of them (`gl_box`), which is asked first. The game looks at six of the console's 48 bodies a tick (you, creatures, Wicks, heaps, falling sand) and asks only: is it in the water, was it before, has it moved. Sleet's rings are not entries: two nets of cells, askew to each other and to the land, a drop somewhere in each, somewhere else each time. They come with the word SLEET and not for somebody under a roof. Rings, sleet and wake all stand behind one question (`gl_live`, and nearer than 17 blocks): a lake on which nothing happens pays for that question only.
- **The wake** is four numbers: how strong, the heading (two) and how the boat's way bends.
- **Brooks** (`B_RUN`) keep their streaks. The foam bits of a river have the same colour, so a ditch that leaves a river goes on from it.
- **Without a graphics chip** the picture of the processor shows water as it always did. The boat drifts all the same: the game never asks the picture. PLAIN light has no drift in the picture, rings and wake only.
- **The sun's shadow is asked in one place** for the land and for the water (`seen` in `land`), and for the water only where the sun's path can lie on it (the look mirrored in flat water, within 45 degrees of the sun). The picture is the same to the pixel in 160 pictures (shore, plank bridge, a tower in the water, boat; mornings and evenings), and the same water with no shadow asked differs in all four places.
- **Costs.** The longest text of `land` went from 38,513 to 43,019 bytes, from 4,585 to 5,428 steps of 20,000; **the dearest pixel by count from 5,687 to 6,597 steps of 8,000**. Units a tick, counted with the first version: in the base with belts 124,810 to 128,600 in the middle, 174,079 to 177,168 at most; rowing down a river 102,435 to 106,318 and 129,633 to 146,985. On the handheld (2027-01-01, milliseconds of the chip a picture, old and new water in turn on the same way, in one visit):

| | the water before | the living water |
|---|---|---|
| a lake from its bank | 16.79 | 15.40 |
| a lake from a tower | 22.11 | 21.09 |
| along a river | 17.37 | 16.01 |
| rowing | 14.63 | 14.60 |

  So it costs nothing; what it needs was saved at the ground under the water (asked from below and only near by) and at the sun's shadow. The tower stays over the 16.6 ms of a 60th of a second, as it was. Sleet close over the water was not measured with this version.
- **Measure how long the chip builds a program with ONE program a start, twice, never from a saved one.** A cart that held four to six versions of `land` side by side built them one after another, and one or two of them took 20 to 29 s: the very same text 6.2 s in one visit and 20.7 s in the next. Built alone, every version takes 5.6 to 6.5 s. The time said nothing about the text.
- **Tests:** `cairnlight_water_life_test.cjs` (eight sections, each with a control), a river with random runs in `cairnlight_water_seam_test.cjs`, three river views in `shader_gl_test` (chip against processor, and the same water with nothing living on it as the control).
- **Left out:** heaps do not drift (they sink, as before); a boat nobody sits in stays where it is; drops in the air belong to the weather package; the near bank is still not mirrored.

### 5.10 What one hears, and who lives there (wave 5, `ll-voices`, as built 2027-01-01)

`long_voices.ember` (sound) and `long_wild.ember` (creatures), each file's head first. Files for an ear: `node tools/cairnlight_voices.cjs --render BIN --out DIR`.

**The tunes.** One for each land, all of the same seven notes (Rime and Cinderlands one note apart), each begun on another of them, so that every border fits without a modulation:

| Land | Tune | Tonic and mode | Beats a minute | How it goes |
|---|---|---|---|---|
| Meadows | meads | D mixolydian | 112 | an open road: pulse lead, a filtered bass that walks |
| Emberwood | wood | A dorian | 128 | quick feet: saw lead, bass in eighths |
| Low Fens | marsh | E minor | 90 | wide, sliding notes, an arpeggio that drips |
| The Teeth | crags | C lydian | 128 | a march in fourths and fifths |
| The Rime | white | A minor | 90 | high and glassy, much room |
| Pale Sands | dunes | B phrygian | 112 | round one note, a drum played with the hands |
| The Kettles | steam | G major | 128 | short notes that hop |
| Cinderlands | cinder | E phrygian | 150 | low saw, bass in eighths, the fullest drums |

- **Over a border:** after three seconds in another land the lanes sink step by step to two fifths (1.4 s), the next tune begins where a bar ends, and the lanes rise (1.7 s). A step over the border and back changes nothing. Nothing ever starts over.
- **By night and under the ground** the same tune sleeps from the very step it is at: no drums, no arpeggio, long bass notes, a pad, slower, and its melody one round in three. By day the melody rests one round in four. The drums go down with the sun.
- The title and the islands keep their tunes, note for note.

**The places.** Wind by land and height (and in a gale), muffled under a roof, none in a cave; water that laps when some is near; and seldom one of three sounds of the land: a bird, a beak on a trunk, something that croaks, a stone that falls, ice that
cracks and sings, a dune that hums, a pool that boils, ground that crackles. Caves drip and hum, a village that is awake hammers and talks. The brook and the mouths of the caves, which ticked before, go the same way now.
- **The rule:** every sound of a place goes through `vo_say`, and what sounds at one time is never louder together than 9 of the 15 a single note may have. Steps, tools, blows and the other packages' sounds do not go through it.
- **Soft tones** are new in the console for this: `voice(8 + wave, vol)` swells and fades over its whole length, up to ten seconds, in a pool of four of its own. Every note before began within 3 ms, and wind made of such notes ticks.
- No sound asks the game's dice, so nothing one hears changes what happens.

**The creatures.** Meadows have the TUFT, the Low Fens the STILT. New, a whole group at a time, harmless, in no save:

| | Land | What it does | What it is good for |
|---|---|---|---|
| FLICK | Emberwood | a tail like a flame; runs up the next trunk when one comes, looks down | drops the resin it carries, once |
| PIPER | the Teeth | stands on a rock and calls in the tune's notes, the next one answers a tone higher | three short calls: a cold one within 24 blocks, and all are in their holes |
| SLEEK | the Rime | four in a row; the first finds the way down and slides, the others follow | shows the way down |
| DIGGER | Pale Sands | dives, a wave runs through the sand, it comes up elsewhere | throws up KINDLING where no wood grows, at most once in 30 s |
| SIMMER | the Kettles | lies on a pool, fills with steam, rises four blocks with a low whistle, sinks back | where it lies the water is warm |
| GLEED | Cinderlands | a stone by day; at dusk four get up and walk in a file | its glow lights the ground |

**Costs.**

| | before | after |
|---|---|---|
| Units of a tick, the middle of 40 s, by day [PC]: Meadows, Emberwood, Fens, Teeth | 151,500, 134,100, 127,500, 144,100 | 143,700, 132,400, 118,900, 144,000 |
| Rime, Pale Sands, Kettles, Cinderlands | 126,700, 127,600, 148,100, 125,700 | 129,100, 124,700, 146,100, 125,300 |
| the same by night | 127,100 to 157,500 | 8,900 less to 4,100 more; in the Rime 12,700 more, where a RIMER came in one of the two runs and not in the other (without it 3,900 less) |
| the sounds and the tune alone | | 900 |
| a block of sound, nanoseconds a sample [PC, the handheld's filter quality] | Ridge Run's four tunes 334 to 415, in the mean 366 | the six lands with a filtered bass 337 to 367, Rime 83, Kettles 56, in the mean 282; of it the sounds of the land about 10 |
| the game's text, bytes | 948,571 | 960,152 |

- A tick is cheaper although there is more to see: the loops over the creatures held the drawing, the aiming and the thinking of all kinds in their bodies, and a loop is paid for whole in each of its sixteen rounds. They call functions now, and how far a creature is from you is worked out once a tick.
- The text is paid for by the islands' files: one space a level and no type where it says itself (the same program).
- **Loudness** (the files of the tool, volume 7): by day -22 to -25 LUFS, by night -28 to -29.5; the sounds of a land alone 10 to 17 dB under its music. No note is ever pushed out by another.
- **On the handheld:** not measured yet; the bench folder is ready (sound thread of each land beside Ridge Run's tune, tick old and new).

**Tests:** `cairnlight_voices_test.cjs` (in the web gate, two processes): everything asked for at once, each land's own sounds and no neighbour's, the border at a bar line and a step over it and back, night and cave, the pause menu, the same game with and without sounds, each creature's work, the save, the units; a control for nearly every one. `pocket_audio_test` and `audio_test.cjs` hold the soft tones, native and web.

**Left out:** the jets of the Kettles and the towers' own voices; a tune of its own for a village; creatures that are afraid of each other; names of the creatures on the screen beyond the one hint each.

---

## 6. Budgets

### 6.1 The chip (whole picture, waited, ms)

| | Mean of the views | Worst view |
|---|---|---|
| Cairnlight's colours, endless, horizon 480, coarse start [H] | 11.9 to 13.7 | 15.2 |
| shapes in view: waited / in play [D] | + 1.6 / + 0.13 | |
| wave 2, living light | + 0.5 at most, 0 without lamps | |
| wave 3, glass [H, in play] | none in view + 0.6 to 0.7 (its code in `land`; the goal was 0.1), house with six windows + 1 to 2, ice + 0 to 1.5, greenhouse over half of the picture + 6 | + 4.5 to 8, a wall right before the nose (18.4 to 20 in all) |
| wave 5, weather | + 0.4 at most | |
| **limit** without glass and shapes in view | **14.6** | **16.7** |

**Speed is a condition.** Every package that touches the picture or the tick runs these tours in the real program (`tools/make_cairnlight_bench_carts.cjs`), old and new in turn: (1) each of the eight lands at noon, walking; (2) a village at night with lamps, creatures and Wicks; (3) a shore of the Fens, water and horizon; (4) under water; (5) the boat at 7 blocks a second at dusk;
(6) the cart at 10; (7) twelve kegs in a row. **Passed: 59.5 pictures a second on average, no second under 57 after the first ten.**

### 6.2 The processor

| | Units a tick (2,000,000 allowed) | ms a tick on the handheld |
|---|---|---|
| Cairnlight today, without the view: middling / bad [PC] | 84,000 / 121,000 | 1.7 to 2.9 [D] |
| the same with the view, 16 creatures at night [PC] | 249,000 / 357,000 | |
| all new systems together, middling / bad [W] | + 40,000 / + 90,000 | + 0.2 / + 0.5 |
| land and horizon at a walk (the console's own budget: 150,000 and 50,000; used at 4.2 blocks a second 22,000 and 11,000, at 10 on the diagonal 80,000 and 37,000, 5.4b) | not the game's | 0.4 to 0.5; one tick of 1.6 more where a piece is dear [W] |
| boats, carts in view [H] | | 0.3 to 0.8 |
| light in the air, wave 5 [W] | | 0.25 |
| sending at a walk [H] | | 1.1 |

No tick over 8 ms in a tour, none over 16.7 with a chain of twelve kegs.

### 6.3 Memory

| | |
|---|---|
| core: cells, light, map of heights, sun, far map | 15.4 MB |
| chip: three copies of the cells and all maps | 28.5 MB |
| new: far map 147 KB more in the core and 147 KB on the chip (256 x 288 cells, two bytes more each), start table 1.4 KB, light in the air 131 KB, glass target 0.4 MB | 0.8 MB |
| the regions in memory, at most | 24 MB |
| **together, at most** | **about 69 MB of 326 free** [H] |

### 6.4 Shader text (65,536 bytes a program)

| `land` in an endless world | Bytes |
|---|---|
| measured in the trial [H] | 54,652 |
| shapes | + 302 |
| waves that do not jump, far water, the new blocks (1) | + 800 |
| lamps, glowing and sliding texels, far lamps (2) | + 1,900 |
| glass (3) | + 1,700 |
| mist, cloud shadows, light in the air (5) | + 2,200 |
| mirror (6) | + 1,000 |
| **sum** | **62,554** |

**A second limit: 20,000 steps** of the program written out in full (`kShaderSizeLimit`; both sides of every `if`, a helper once for each call). No report says where `land` stands against it. `ll-picture` reports the number first; every package that owns the picture gives steps and bytes before and after; under 2,000 steps left is told to the main session before the next wave starts.

**Measured with waves one and two and the textures at a distance joined (2026-12-28): 55,355 bytes and 2,659 steps.** The text has no `#line` lines any more (about 5,500 bytes, the table still counts them). With glass and running water joined, too (the same day): **58,236 bytes and 3,950 steps**; the driver no longer gets the notes that explain the text (4,900 bytes), so mist and mirror (+ 3,200) come to about 61,500. If a package would pass 63,000, the writer first learns to leave out functions nobody calls: 14,000 to 20,000 bytes a program [D]. `sea` has 27,000 bytes of room.

**Since 2027-01-01 (`feat/ll-shader-room`) the writer does that, and leaves out spaces, brackets and digits that change nothing:** the longest text of `land` has 38,500 of 65,536 bytes (65,036 before) and is the same program to the driver (`plan_GPU_SHADERS.md` 10.15). Text is no longer what stops a package; the steps (4,585 of 20,000) and the milliseconds of a picture are. With the living water (5.9): 43,019 bytes, 5,428 steps, and 6,597 of the 8,000 steps one pixel may take.

### 6.5 The save

| | |
|---|---|
| the game's own block, slot 3 of the four of 128 KB (0 to 2 are the islands and the Builder) | 8 KB header, 32 KB fires (4,096), 8 KB for the systems' sections: 48 KB |
| the cart's text (limit 1,048,576 bytes, comments included) | 405 KB today. The first two new files are 28 KB; 26 more of up to 600 lines follow: **+ 400 to 600 KB, about 800 to 1,000 KB at the end [W]**. An earlier "+ 150" had no ground. Every package gives the bundle's size before and after; a wave may add 120 KB; at 900 KB the main session decides before the next wave (the bundler leaves comments out, or the limit is raised: a change of the console and the Market). Reached by wave 4 and decided on 2027-01-01: the mark goes to 980,000 bytes; after the belts the bundler leaves the indentation out (about 65,000 bytes) and the editor indents again when it shows the files; the console's limit stays. **Built on 2027-01-01 (`feat/bundle-slim`): 923,616 bytes are 858,821** (`web/console/README.md`, "Slim bundles"). What counts, for the mark and for the console, is the slim text; the page sends the game with its indentation until that is over the limit and slim from then on, by itself |
| compiling the cart at its start | grows with the text, so about 2.5 times today's at the end [W]; not measured. Each wave measures title-to-picture on the handheld; the limit is 0.4 s over wave 0 for wave 1 and 1.5 s at the end |
| a later start of an unchanged cart | from its image since `ll-fast` (5.4b): on a computer 70 ms in place of 235, under the emulator of the handheld's processor 550 in place of 1,915. The text still counts for the first start of each version |
| a place in the header | `put32` holds a place in 1/256 block only to 8.4 million blocks. In version 4 every place of the Long Land is two words (the block and the part of it); tested at 100 million blocks |
| regions: ordinary play / building without a pause | about 10 / 180 KB an hour [W / D] |
| all region files together | 64 MiB for both copies: about 180 hours of building without a pause, thousands of ordinary play. When it is reached `vox_saved()` says so (16) and nothing stored is lost: the corner then reads `WORLD FILES FULL`, not a bare NOT SAVED |

A section of the save is: tag, length in words, words. An unknown tag is skipped, so a newer save does not break an older game.

### 6.5b The stores: crates, lights, crops, bundles (as built, `ll-stores`, 2027-01-01)

**What the player gets.** As many crates, lights, seedlings and bundles as he likes; a crate keeps what is in it with the land it stands on. Seeds can be sown in the Long Land now (before, only on the wide island), and wild ashroot, cellarcap and rimekale give one when they are picked. The one limit left is the console's: 64 things on 16 x 16 blocks of ground, all kinds together. There the next one is refused: `NO MORE FITS HERE: GO A FEW STEPS ON`; no block is set and nothing is taken.
**The islands and the Builder keep their lists** (15 crates, 32 lights, 24 crops, 4 bundles): `thing_put` works in an endless world only. They share the code of the lists.

**The hands.** The old lists are still there, as what one has *in hand*: a crate that is opened, a bundle that is dropped or taken up, a kiln that is given work. Only the lists are changed, and the game's block holds them, as ever. An entry goes its way in six steps: changed; in a block that is on its way; that block is safe, so the land is changed as soon as it is here; in the land; the land's file is written, too; left out of the next block, and free when that is safe. So what moves between satchel and crate is in one file with the satchel, and the land never holds more than a safe block says.
- **Two rules, each asked for one place.** An entry goes into the land only when the block that holds it is safe, and leaves the block only when the region file that holds its thing is known to be written (`vox_unsaved(x, z)`, a console function made for this: for how many ticks the land at a place has changes that are not stored). So one write that fails, a full card or one damaged region far away keeps what is there in the block, and nothing else. In a land that cannot be stored at all about fifteen crates can be changed, then it says `THIS PLACE CANNOT BE SAVED NOW`; the other hands stay free for the rest of the land.
- **What is open is never let go:** the crate on the screen stays in hand and in the block as long as it is open, and it is open only as long as the satchel is, however one leaves that (a fall, a keg that takes the crate, the title).
- **Why not simply `thing_set`:** the land's files go to the store before the block. A battery that dies between the two would double what was put into a crate and lose what was taken out. The test shows it: the same game without the way through the block had doubled a stack in the sixth round of play and kill.
- **Found on the way:** regions were *not* only written with the block. The console's own save every 30 seconds ran beside the game's, so the land on the card could be up to 30 seconds newer than the satchel (4 of 10 writes in the test). Now it waits while a cart saves by itself at least once a minute. For blocks that are set and dug the half-save is down to the moments of one save; for crates, bundles and kilns there is none. A region whose write failed goes along with the next save of the game again, and the block waits for its answer: about every 30 seconds, and the land and the block belong together from the first time it works.
- **When no hand is free** (23 crates or 8 bundles changed within seconds) a crate will not open: `ONE MOMENT: THE LAND IS BEING SAVED`. Nothing goes early. With few hands left the saves come at once and not every 30 seconds, so somebody who fills a crate every second and a half never meets it.
- **Who falls** lies there until the block with the bundle is safe and the land has taken it, as a rule before the button can be pressed (`ONE MOMENT`, seven seconds at the most; a store that refuses is not waited for). Before, a bundle could go into the land before its block when one woke far away.
- **A bundle that moves** (a block came over it, its ground is gone) moves as two entries of one block: an empty one for the cell it leaves, a full one for the cell it comes to. So it may cross the border of two region files.
- **Old saves are the same case:** an entry of an old list is one whose block is safe. It waits in the list until its land is here, however long, and is then a thing of the land. There is no other code that carries old worlds over. Eight more crates and four more bundles can be in hand beside a full old list (section STOR).
- **The mark M** on a thing says "an entry is out for me, and it is right". An entry that meets a thing without M belongs to a program that knew no things of the land: both are right, and they are put together. Except when the entry was taken from that very thing and only the mark did not reach the file: the entry remembers that (a bit in the section STOR).

**Time.** What burns, works or grows holds the hour it ends, by the game's clock. When it wakes, that hour has passed or not. This is not field 8 of `thing_get`, as the brief had it: a night one sleeps through moves the game's clock by thousands of ticks in three seconds, a pause does not move it at all, and field 8 counts neither right. With the lists it was the game's clock, too, so nothing changes for the player. Better than before (read in the old code): a rushlight or a hearth whose land had left the window was forgotten by the list and its block burned for ever; a kiln's work was put out as a heap in that moment, wherever the kiln was.

**Older programs.** A world is marked (the hundred in its number, 4.9) in the list of worlds before the first of its stores is a thing of the land. The game with the list of worlds then shows it in red, `THIS LAND NEEDS A NEWER GAME`, does not play it and never writes its block. (The pieces round the title it may store again, with the same things in them: their clock has gone on.) The game from before the list knows no such number and plays HOME on from slot 3: it reads the satchel right, takes one's crates for caches (they give a few goods once), and leaves the things it does not know asleep. Where the block still held an entry when the old game took over, what that game takes out of it is there twice afterwards (the land holds it, too); this is accepted as it is. When the new game comes back, what was put into a crate meanwhile lies in it with what was there before, and what was in a crate it broke lies there as a bundle.

**Costs (units a tick, without the picture; a base with 100 crates, 60 lamps, 60 seedlings in the window against the same base with the lists full):** day 123,538 before, 123,405 now (the middle), 148,037 and 153,241 (1 in 100); night 129,151 and 128,918. An empty floor: 123,314 and 123,016. Nothing a tick asks grows with the crates: hearths have a short list of their own, lights and crops are looked at when the next one is due (four a tick at most), and `thing_near` passes other kinds without a look (console). The dearest tick of all random play: 590,000 of 2,000,000. On the handheld (2027-01-01, old and new in turn, the middle of a tick, `romi_work/stores/bench`, before the repairs of the same day): a walk through the base 3.85 to 4.32 ms, with a save every 4 seconds 4.2 to 4.35, with the base asleep and awake every 9 seconds 4.6 to 4.75; a later start shows the first picture after 2.28 s (2.2 before); the last pictures are the same.
**The text:** 897,950 bytes before, 923,616 after. The stores took about 32,000; the lists' doubled code, the tables of uses, sources, hardness and tools in a shorter form and one function for the sections of a save gave back 7,000. `cairnlight_folk_test` holds it under 980,000 (decided on 2027-01-01, 6.5). Since `feat/bundle-slim` the bundler leaves the indentation out (858,821 bytes for the same game) and the editor shows the files with it.

**Tests:** `cairnlight_stores_test.cjs` (in the web gate), with the game of the day before as a file beside it. It plays at NORMAL and HARSH, where the world goes on behind an open crate (at QUIET, as at first, it could not see what happens there). Crates stay open for up to 150 seconds; one falls with a crate open; writes of the land fail once and for minutes, the block is refused, both; the battery dies at every moment at which something has reached the store (124 moments in eight plans); a region is damaged; a bundle crosses the border of two regions. Random play in three places far apart: forty runs of 16 rounds on the final text, 12,396 actions, 480 kills (many aimed at the moment in which a region is stored and the block is not), 356 deaths and 238 more with a crate open, 837 crates left open for up to 70 seconds, 92 blasts, 258 times to the title and back, 80 closings, 403 rounds in which writes fail; every item was counted after each round: none lost, none doubled. Every section has controls: a game that is wrong in one line must fail (23 of them, among them the three faults the review found could be put in unseen: a kiln's work and heaps saved under the wrong numbers, the last stacks of a bundle forgotten).

### 6.6 What could go wrong

| Risk | What we do |
|---|---|
| The tours fall under 60 with creatures, HUD, lamps and horizon together: nobody has measured them together | `ll-picture` measures first. Reserves, in this order: the flat loop with the shapes inside (2.6, up to 1.7 ms in villages); the display's own passes (done on 2026-12-27, `plan_DISPLAY.md` 18: the walk through the Emberwood 17.1 to 12.7 ms a picture; left there: the swap only before the next window pass, 1.2 ms more for a longer delay); near view 80 instead of 96 |
| The land between two fires is empty walking | the owner plays as soon as wave 1 stands. Boat, kegs and villages are built meanwhile (they are wished for anyway); what he says changes gifts first, then what lies on the way, never the number of fires |
| A block is saved and the satchel is not (power lost between two writes) | wave 3: the regions are written in the same tick as the game's block, and since wave 4 only then (6.5b). What was set or dug in the moments of that one save may be lost or doubled; what is in crates, bundles and kilns never is |
| Old worlds after a change of the rule | the land number (wave 3) before any second rule (wave 4) |
| No graphics chip (the processor's view is 20 blocks, there is no horizon) | The game's idea is seen from far, so it must stand without it: smokes and flames are drawn over everything (`vox_spr`, rectangles), the strip and the roads lead. The bots in node play this way anyway; a person plays the first ten minutes so before wave 1 is joined |
| The browser runs the cart without the native compiler | units are the same, time is not: `ll-land` gives the time of a piece in the web module (limit: 4 ms on the desk computer's browser, else the rule's dear parts are spread over two stages) |
| The rule changes after somebody has played | **Rule 1 is frozen on the day wave 1 goes out to players:** the hashes of 200 pieces are pinned in `cairnlight_land_test` from then on. What a later wave wants in the land comes by `vox_set` of the game (a board, a bell, lit windows) or by a new rule number after `ll-keep`. So wave 1's rule already holds what waves 2 and 3 stand on: slag round the Cinderlands' bowl, the place of the Kettles' vent. If the owner's first play asks for another land before `ll-keep` exists, the changed rule takes a new world number and the title says `THE LAND HAS CHANGED: A NEW WORLD` to whoever has an old one; if that happens twice, `ll-keep` moves to wave 2 |
| No network | nothing in the Long Land asks it: seed, rule, save and regions are on the card or in the browser's store. The bots run without a host for the network |
| A new world over an old one | the Long Land is stored under one number; `A NEW WORLD` there asks, then erases it (`vox_world_erase`) before the new seed: else yesterday's houses hang in today's hills |
| The cart's text reaches its megabyte, or starts too slowly | see 6.5: counted by every package, held under 980,000 bytes by `cairnlight_folk_test` |
| One walks 100,000 blocks | nothing grows: only built regions are stored, the list of fires holds 4,096, places are whole numbers of 28 bits. The rule was tried at 130 million blocks [PC]; the game's own save was not (see 6.5: a place needs two words). The haze's spots and the waves need the true place (`vox_home`), see `ll-picture` |

---

### 6.7 How wave 2 is met (joined 2026-12-27)

No list of tasks: each new thing lies on the way of somebody who follows smoke, and says itself in one line when it is met.

| What | Where one meets it | The line |
|---|---|---|
| the village | after a fire caught, when one leaves its tower: `ITS VILLAGE STILL SLEEPS IN THE COLD / IT WAKES WHEN YOU COME: SOUTH-EAST`, and a small house comes and goes on the strip | `THE VILLAGE WAKES WITH ITS FIRE. / SPEAK TO THEM. THEY KNOW THE LAND` |
| the boat | home's village gives boards and resin; one lies at the first river south of home | `A BOAT. A FLAME STAYS DRY IN IT.` |
| the keg | the huts of every second march, the Emberwood's village | `A KEG BLOWS A HOLE IN THE LAND. / LIGHT IT WITH THE POT, THEN RUN` |
| the buried tower | the Pale Sands: the dune reaches the bowl's rim, so the bowl itself is free (its own question: 5.2b); two kegs beside it empty the stairwell | `THE PALE SANDS BURY THEIR TOWER. / WALK UP THE DUNE TO ITS BOWL` |
| the leaves | the Emberwood's bowl | `LIGHT IT ANYWAY? PRESS ONCE MORE / THE LEAVES BURN. THE WOOD STAYS BARE` |
| the lights | from any tower by night | none: a village that is awake is a handful of sparks on the horizon |
| slag at a bowl (wave 3) | as one enters the Cinderlands, where the last river is not far behind | `THE CINDERLANDS. A BOWL IN SLAG. / BRING A BUCKET: OF WATER, OR OF SLAG` |
| the jet | forty blocks from a cold tower of the Kettles | `HOT WATER LEAPS OVER THIS BOWL. / SHELTER IN THE STAIR, THEN BE QUICK` |
| the wind in the sand | when the first block is blown back into the stair | `THE WIND POURS SAND BACK IN. / SHUT THE GAPS IN THE RIM. NIGHTS REST` |
| a bucket of slag | when it is filled for the first time | `SLAG: NO NIGHT CREATURE CROSSES IT / IT LIGHTS A BOWL, AND FEEDS A KILN` |
| clinker | when slag sets within twelve blocks, or a block of it is picked up | `CLINKER: SLAG THAT MET WATER. / NO KEG, NO JET MOVES IT. A WAY ACROSS` |

USE has one answer, in this order: a creature, an open door you look through, the boat (never when a bowl, a crate, the pot, the bell, a keg or a Wick is under the crosshair), a Wick, a keg, the fires and the pot, the block.

---

## 7. The packages

**Before wave 1:** the shapes have landed. The trial commits (`2a7a6370`, `9f731e00`, `bc6ebe59`, `3b16e762`, `7edc59ca` on the branch `study/vox-trials`, which has to be in the repository before a builder is sent to it) were written before the shapes: whoever takes one over joins it with them and proves it again.

**How four packages stay out of each other's way.**
- Every system of the Long Land has a file of its own in `console/carts/cairnlight/` (under 600 lines). It hangs in the game through **one file, `long_hooks.ember`**: a package adds its import and one line to a function and changes no other line. `long_blocks.ember` is used the same way (the block constants and pictures are `ll-land`'s; the table of hardness, tool, drop and name for the ids from 98 on is `ll-game`'s and lies in a file of its own, `long_table.ember`). When a wave is joined, both sides of these files are kept.
- **Stubs.** A package that calls a function another package of the same wave builds writes its stub into a file of its own, `stubs_<package>.ember`, never into the other's file. These files are not merged at the join: they are dropped, and the joiner checks that every name in them has its real function. A test that needs the other package's real code is marked "at the join" and is run there, by the joiner.
- **Weather.** The Long Land has no seasons: the land is the weather. `ll_gale() -> bool`, `ll_sleet() -> bool` and `ll_calm() -> bool` (the Teeth's calm hour) are pure functions of the land, the day and the hour, given by `ll-fires` in `long_fires.ember` and used by everybody else.
- **The old worlds.** Their blocks, saves and endings stay as they are in every wave. Two packages change how they *look* on purpose and say so with the renewed pins: `ll-glow` (emberstone and veins glow by texel) and `ll-glass` (light goes through glass and ice). If a bot of the islands plays differently after `ll-glass`, clear blocks stay with the Long Land.

```ember
fn ll_load()                                             // once, after load_looks(): pictures, blocks, models
fn ll_new()                                              // a fresh world
fn ll_tick()                                             // each tick of play, after the creatures, before the camera
fn ll_draw()                                             // after the land is drawn: vox_spr, vox_body, rectangles with away()
fn ll_hud()                                              // last
fn ll_busy() -> bool                                     // both hands are full: no digging, no placing, no blow
fn ll_use(id: i64, x: i64, y: i64, z: i64) -> bool       // USE on a block (id 0: on nothing); true: answered
fn ll_put(id: i64, x: i64, y: i64, z: i64)               // a block was put down
fn ll_dug(id: i64, x: i64, y: i64, z: i64)               // a block was broken or blown away
fn ll_wake(id: i64, kind: i64, slept: i64)               // from @wake
fn ll_save(a: u8[], at: i64) -> i64                      // writes the sections, returns the next word
fn ll_load_save(a: u8[], at: i64, end: i64)
```

- **One package a wave owns the picture** (`shader_glsl.cpp`, `gpu.ember`, `gpu_sea.ember`, the hosts), **one the words** (`console_device.cpp`, the counts in `console_bootloader_test` and `docs_ui_test`, `editor.js`, `ide_lex.js`, `functions/api/v1/[[route]].js`, `tools/market/ai_reviewer.cjs`, the guide's tables).
- Generated files (the bundle, `web/console/carts/`, `shader_pins`, `jit_level0_golden`, the docs fuzz row, `gl_counts`) are renewed by each package and once more when the wave is joined; a conflict in them is no conflict.
- **A wave is joined when** the bot of `ll-game` plays it from the title, the three old worlds have the same hashes and saves as before, and the tours of 6.1 pass on the handheld.

| Wave | Package | What | Owns | Hours |
|---|---|---|---|---|
| 1 | `ll-picture` | Cairnlight's colours without an edge, horizon 480, coarse start, shapes on the chip | the picture | 8 |
| 1 | `ll-land` | the rule: eight lands, towers, bridges, villages, caves, four small places; the tours | `long_land`, `long_blocks` | 7 |
| 1 | `ll-game` | the world in the title, places without edges, loading, saving, creatures, the hooks | all old cart files but the picture's | 10 |
| 1 | `ll-fires` | the pot, five kinds of fire, answers, smoke, strip, goal line, the first ten minutes | `long_fires` | 7 |
| 2 | `ll-boat` | boat, `vox_model`, `vox_body` | the words, `long_boat` | 7 |
| 2 | `ll-kegs` | light repaired where it was touched, keg, blaze | `console_vox_light`, `long_kegs` | 7 |
| 2 | `ll-folk` | Wicks, a village that wakes | `long_folk` | 7 |
| 2 | `ll-glow` | lamps in the pixel, glowing and sliding pictures, far shade, lamps on the horizon, the far map sent by thin rectangles | the picture | 9 |
| 3 | `ll-flow` | water and slag that spread, fall and run dry: one mechanism in the console, the bucket, what it pushes and puts out (5.1b); first in this wave | `console_vox_flow`, the words, `long_flow` | 10 |
| 3 | `ll-slag` (built 2027-01-01) | the last three fires, what slag and clinker are good for, the balance test | `long_slag`, `long_fires` | 7 |
| 3 | `ll-orders` | loads, boards, stages 1 to 3, workshop, harbour | `long_orders`, `long_folk` | 8 |
| 3 | `ll-glass` | clear blocks: light, bend, tint | the picture, the words | 8 |
| 3 | `ll-keep` | a land number a region, one moment for the save | `console_vox_region`, `console_land` | 6 |
| 4 | `ll-track` | track, carts, points, stops, station | `long_track` | 8 |
| 4 | `ll-places` | caves with signs, light doors, twelve small places (rule 2) | `long_land`, `long_caves` | 7 |
| 4 | `ll-stores` (built 2027-01-01) | crates, lamps, crops, bundles as things; the satchel's numbers move; `vox_icon` by number; regions written only with the block | `long_stores`, `use`, `things`, `survive`, `year`, `save` | 7 |
| 4 | `ll-fast` (built 2027-01-01) | the round horizon, parts of pieces sent, carts at 10 blocks a second, the image of a cart for its later starts (5.4b) | the planner, the hosts' upload, the loader | 6 |
| 5 | `ll-belts` (built 2027-01-01) | belts, spouts, the speed of a sliding picture | `long_belts`, `long_stores` | 7 |
| 5 | `ll-water` (built 2027-01-01) | rivers that drift, rings, the wake (5.9) | `long_drift`, `gpu_water` | 6 |
| 5 | `ll-cords` (built 2027-01-01) | cords, plates, pulls, bells, lift, dusk eye | `long_cords` | 7 |
| 5 | `ll-air` | mist, cloud shadows, light in the air | the picture | 8 |
| 5 | `ll-voices` (built 2027-01-01, 5.10) | sounds, tunes and creatures of each land | `audio`, `creatures`, `long_voices`, `long_wild` | 7 |
| 6 | `ll-great` | the long nights, stage 4, the feast, the gifts | `long_fires`, `long_folk`, `cairns` | 7 |
| 6 | `ll-glide` | sled, kite | `long_glide` | 6 |
| 6 | `ll-string` | the page of fires, falling stars, birds, jets, eight small places (rule 3) | `long_map`, `long_land`, `menu` | 7 |
| 6 | `ll-mirror` | a mirror in calm water and ice; the coarse field, if one sees it | the picture | 7 |

What each builder has to know is in the brief of the package; the data is in sections 3 to 5.

**The points a builder of wave 1 would otherwise find the hard way**
1. A place in an endless world is always **below zero**; every `c >= 0` in the cart then says "none", and the game does not say why. `const NONE: i64 = 1 << 40`, `is_none(c)`; `px_of(c) = (c << 36) >> 36`, `py_of(c) = (c >> 28) & 127`, `pz_of(c) = (c << 1) >> 36` for a wide place, the old bytes for one that is not negative. The face comes from `vox_face()` in both kinds of world.
2. Half of all coordinates are negative: -1 cannot mean "no goal" (`goal_tx`, `goal_tz`, `marker_at`).
3. Everything `vox_set` writes outside `@land` is the player's and is kept for ever: no sowing, no lake that freezes by writing, no regrowing over the whole land. What grows by itself belongs into the rule.
4. `vox_base`, `vox_tidy`, `vox_pack`, `vox_unpack` refuse there. The regions save themselves; the game's block holds the rest.
5. A shader counts from the window's corner, which jumps 16 blocks: spots and waves must use the true place, or the whole land twinkles every 16 steps.
6. `vox_ready()` is 0 while `@wake` still runs: wait for 64 before the player may move.
7. World 3 falls into every branch written as `g_world != 1` (the small island's sizes, its one cairn, its ending). There are 49 tests of `g_world` in 18 files: each is looked at, none is left to chance.
8. `id < I_FIRST` means "a block" today; the blocks from 98 on are not things (section 4.5).
9. A place in 1/256 block does not fit `put32` beyond 8.4 million blocks (section 6.5).
10. A cart may go from `vox_new` to `vox_endless` and back while it runs (tried [PC]; the guide says "`@entry` only", which is wrong). What the player built comes back only when a host keeps the regions: a test in node must attach a store, as `region_store_test.cjs` does.

---

## 8. Sources

1. Arm, GPU data sheet (threads and registers of the Mali-G31): https://documentation-service.arm.com/static/6659a973876c8d213b7870b5 ; best practices: https://documentation-service.arm.com/static/67a62b17091bfc3e0a947695
2. Sparse trees of 64, by the author of the test: https://dubiousconst282.github.io/2024/10/03/voxel-ray-tracing/ ; hybrid formats: https://arxiv.org/abs/2410.14128 ; directed graphs: https://www.cse.chalmers.se/~uffe/HighResolutionSparseVoxelDAGs.pdf ; editing them: https://repository.tudelft.nl/file/File_6ed9fabb-16db-4d8e-8c1f-2bf95c8adbed
3. Nested free distances, 2026: https://www.cg.tuwien.ac.at/research/publications/2026/ulschmid-2026-naadf/ulschmid-2026-naadf-paper.pdf ; coarse starts, 2010: https://research.nvidia.com/sites/default/files/publications/laine2010tr1_paper.pdf ; rays over height maps against meshes, 2026: https://arxiv.org/abs/2608.17390
4. Whole regions with zstd: https://raw.githubusercontent.com/xymb-endcrystalme/LinearRegionFileFormatTools/linearv2/README.md ; a dense array near the player, compressed levels only far away, 2025: https://arxiv.org/html/2505.02017v1 ; blending land of an old and a new rule: https://minecraft.net/article/minecraft-1-18-pre-release-1
5. Belts as gaps: https://cf-www.factorio.com/blog/post/fff-176
6. Far land in rings: https://hhoppe.com/geomclipmap.pdf ; structures that start in one chunk and reach into others: https://docs.neoforged.net/docs/worldgen/chunkgeneration ; endless worlds in layers that ask only the coarser ones: https://runevision.github.io/LayerProcGen/
7. Light: gathering in the picture and its faults: http://behindthepixels.io/assets/files/TemporalAA.pdf ; a box of lit air, 1.1 ms on a console: https://www.advances.realtimerendering.com/s2014/wronski/bwronski_volumetric_fog_siggraph2014.pdf ; repairing flooded light: https://raw.githubusercontent.com/PaperMC/Starlight/fabric/TECHNICAL_DETAILS.md ; the hour as a separate channel: https://0fps.net/2018/02/21/voxel-lighting/ ; total reflection: https://en.wikipedia.org/wiki/Total_internal_reflection
8. Villages by roads, water, slope: https://perso.liris.cnrs.fr/egalin/Articles/2012-villages.pdf ; what judges of generated settlements praise: https://ar5iv.labs.arxiv.org/html/2108.02955 ; difference that is felt: https://galaxykate0.tumblr.com/post/139774965871/so-you-want-to-build-a-generator ; caves from flat noise: https://voxel-tools.readthedocs.io/en/latest/procedural_generation/

---

## 9. Questions only the owner can answer

Each has a default that is used until he does.

| | Question | Default |
|---|---|---|
| 1 | Which world does a new player see first in the title? | THE LONG LAND; whoever has a save stays where he was |
| 2 | May a keg break a house of boards? | yes: bricks, slate brick and clinker hold, boards and plaster do not |
| 3 | A wall of glass right before the nose costs a third of the pictures for as long as one stands there. | allowed (measured: 45 to 52 pictures a second); windows and ice stay at 60, a greenhouse that fills half of the picture has 51 to 55 |
| 4 | Really no jump from fire to fire? | none; you wake at the last fire you lit, boats and carts come when a bell calls |
| 5 | The names: Wick, Emberwood, Kettles, Pale Sands, Cinderlands, march, "the long night" of a Great Cairn. | as here, after the usual check against other games, books and trade marks; "the long night" is the one most likely to be taken for somebody else's |
| 6 | Arm's offline compiler shows the registers of a shader at the desk (a free download with its own licence). | not used; the handheld decides |
| 7 | On the first trip, what lights the second fire: the emberstone from the first hut, or only a pot carried fast? | the hut on each of the three ways holds one emberstone; the pot is for those who go straight |
| 8 | What does the first Great Cairn give before its long night exists (waves 1 to 5)? | a white double smoke, sky-iron and four emberstones, a banner, the next ring named. That is goods, against our own rule that gifts are new verbs: the verbs (kite, boiler) come in wave 6, also for rings closed before |
