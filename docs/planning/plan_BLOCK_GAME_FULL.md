# plan_BLOCK_GAME_FULL: CAIRNLIGHT from a first slice to a playable game

**Status:** plan, 2026-12-22. Branch `spec/block-game-full`, from the tested first slice (4b8be134). Documents only.
It continues `plan_BLOCK_GAME.md` and replaces that plan's Stages 3 to 8 (3 and 4 are now A, 5 is B and C, 6 is D to F, 7 is G, 8 is H). The renderer, the
setting and the tone there stay. Stage A starts from `feat/block-game` once its review fixes are in.

**The user, 2026-12-22,** after trying the renderer trial on their handheld: "We need physics. Also you are not using both the left
and right joystick when it is available! Please spec out all of the things that normal [block games have] that you are missing such as
chunking, saving, breaking, optimizations, mobs, building, physics, etc and add them to the roadmap. We aim for a playable game."
They like the look and chose the CAIRNLIGHT palette.

**Originality (binding).** The game named in that sentence is a yardstick for how *complete* ours should be, and for nothing else. Our own world, creatures,
blocks, recipes, names, art and music. Two names in the earlier plan sat too close to creatures of another game and change
here: the Drowned Flats are now the **Low Fens**, and the Snuffer is now the **Gutterwing**. Every new name gets a check before release (Stage H).

**How sure a number is.** **[M]** measured. **[C]** counted: ARM instructions under QEMU, turned into ANS13 time with the
spike's fitted line (1.07 ns an instruction plus 0.16 ms a tick; it matched seven known carts to 0.5%, and was 15% too high for the
newer light renderer). **[E]** estimate worked out from those. **[G]** guess.

**Contents:** 0 Summary. 1 The gap. 2 The systems. 3 Controls. 4 The engine. 5 Stages. 6 Stage A in detail. 7 Stage B in detail.
8 Risks. 9 Questions for the user. 10 Evidence.

---

## 0. Summary

**What makes it a game you return to:** your world is still there, it feels solid, the night is worth fearing, and what you make changes what you can do.
In that order.

| Stage | One line | You can now |
|---|---|---|
| **A. It stays, and it feels solid** | Saving, physics, real light, both sticks, settings | Come back tomorrow to your own island |
| **B. The first night** | Warmth, fire, cold creatures, tools, crafting, crates, dying | Prepare for the dark and survive it |
| **C. The workshop** | Kiln, metals, doors, stairs, ladders, glass, flowing water | Build a real house and shape the land |
| **D. The wide island** | 16 times the area, loaded in chunks as you walk; regions, depths, a map | Set out and find something |
| **E. Living things** | Seven more creatures, taming, crops, weather, the turning of the year | Keep a farm and read the sky |
| **F. The four cairns** | Four large problems, each with several answers | Work towards something for days |
| **G. The long night** | The Great Cairn, the ending, an endless mode with a scoreboard | Finish it |
| **H. Ship** | Worlds as files, phone controls, names checked, Market | Share it |
| **I. Later, if wanted** | Endless outer isles; two players | |

**Where I depart from the expected order** (saving, night, crafting, bigger world):

1. **Physics, light and controls go in with saving.** Physics is the user's first word. Light is what makes a cave or a night dark, so
   the night cannot be built before it. Both change the engine that saving also changes, and the picture tests should be re-made once, not three times.
2. **The first tools and recipes go in with the night.** Danger without anything to make is punishment, and crafting without danger is a chore.
   Metals, doors and stairs follow as their own stage.
3. **The save format is ready for the big world from day one** (chunks, a generator number), although the big world comes fourth. Otherwise
   Stage D would throw away everyone's first world.

---

## 1. The gap

What a player of the genre expects, what the slice has, and how much it matters: **Must** (not a playable game without it), **Should**, **Nice**.

### World and saving

| System | The slice today | Missing | Weight | Stage |
|---|---|---|---|---|
| World size | One island, 128 x 48 x 128, 30 s to cross | 512 x 64 x 512, about 2 minutes to cross | Should | D |
| Chunks | None: the whole world is in memory | A moving window, chunks made as you walk, changed chunks kept | Should | D (format in A) |
| Speed and view distance | 16 blocks, silhouettes beyond; 9.5 ms in the slowest 1% on the ANS13 (counted) | The faster light renderer, 20 blocks as a setting, heavy jobs taking turns (4.7, 4.8) | **Must** | A |
| Different worlds | One fixed seed | A seed per world, world types | Should | C, D |
| Regions and landmarks | Nine hand-placed spots | Four regions and a peak, 24 kinds of landmark, old roads between them | Must for D | D |
| Caves and ores by depth | One cave, one ore | Three depth bands, winding caves, four ores | Must | C, D |
| Saving | **Nothing is saved** | Blocks, you, crates, crops, creatures, goals; by itself; three worlds | **Must** | A |
| Safe against damage and power loss | None | Two copies, checksums, honest status | **Must** | A |
| Moving a world between web and device | None | One file format for both | Nice | H (format in A) |

### Hands: breaking, building, making

| System | The slice today | Missing | Weight | Stage |
|---|---|---|---|---|
| Breaking | Time by material, 8 crack stages, drops fly to you | Tools, hard ores, progress kept for a moment when your aim slips | **Must** | B |
| Tool wear | No tools | Tools dull instead of breaking (2.3) | Should | B |
| Placing | Reach 5, never inside yourself, careful step at edges | Outline of where the block goes, taking a slip back | Should | A |
| Shapes beyond the cube | None | Half blocks, steps, doors, ladders, posts, plants | **Must** | B (posts, plants), C |
| Satchel | 8 slots of 50 | 24 slots, a tool belt, moving and splitting stacks | **Must** | B |
| Containers | None | Crates | **Must** | B |
| Crafting | None | A list with what you have and what is missing; about 45 recipes in all | **Must** | B, C |
| Smelting | None | A kiln that runs while you are away | Should | C |

### Body and physics

| System | The slice today | Missing | Weight | Stage |
|---|---|---|---|---|
| Gravity, jumping, step-up | Yes, with instant start and stop | Weight: speeding up, slowing down, air control, late jumps, a landing you feel | **Must** | A |
| Running | One speed | A run | Should | A |
| Swimming | Slow, rises with A | Buoyancy, currents, breath, cold | Should | A, B |
| Falling | No harm | Harm by height, soft landings | **Must** | B |
| Ladders | None | Climbing | Should | C |
| Falling blocks | None | Sand and ash fall | Should | A |
| Items on the ground | 8, always fly to you | Gravity, piles, thrown items, your lost satchel | **Must** | A, B |
| Flowing water | A cell dug beside water fills | Levels, flow, damming and draining | Should | C |
| Hot flow (slag) | None | Slow, glowing, burns, sets when it meets water | Nice | D |
| Knockback | None | For you and for creatures | **Must** | B |

### Survival and living things

| System | The slice today | Missing | Weight | Stage |
|---|---|---|---|---|
| Health, food | None | One meter, WARMTH, that food banks (2.5) | **Must** | B |
| Sleeping | None | A bedroll by a fire | **Must** | B |
| Dying, getting things back | Cannot die | Wake by your fire, find your bundle | **Must** | B |
| Light as protection | Glow only | Real light, and creatures that fear it | **Must** | A, B |
| Hostile creatures | None | One in B, five more later | **Must** | B, E |
| Peaceful creatures, drops, taming | None | One in B, two more later; one carries your goods | Should | B, E |
| Finding a way to you | None | One shared walk field (4.5) | **Must** | B |
| Combat | None | Swing, wind-up, stagger, knockback | **Must** | B |
| Farming | None | Three crops, each wanting a different place | Should | E |
| Weather, seasons | None | Three weathers; Thaw, Ash and Frost | Nice | E |
| Day and night | Three tints, 8 minutes | Smooth light, 12 minutes, night that matters | **Must** | A, B |

### The rest

| System | The slice today | Missing | Weight | Stage |
|---|---|---|---|---|
| Sound | 9 effects, 3 tunes | Footsteps by ground, creatures heard before seen, dusk and night music | Should | A, B, E |
| Rewards for exploring | Three veins, one cache | Drawings that teach recipes, star craters, keepers' pages, caches | Should | D |
| Long goal with an end | One cairn, six steps | Four cairns, the Great Cairn, an ending, a scored mode | Should | F, G |
| Teaching | Goal line, marker, prompts, Ledger | The same for the night, making and building; hints that can be called back | **Must** | A, B |
| Settings | None | Look speed, inversion, dead zone, field of view, hints, difficulty | **Must** | A |
| Building without danger | None | A Builder world | Should | C |
| Playing together | None | Not live (2.11). Worlds as files | Nice | H |

---

## 2. The systems

### 2.1 The world

**Size: 512 x 64 x 512, finite, with a shore all round.** About 2 minutes to walk across, 1.5 to run. That is 16 times today's area and enough
that you need a map and a reason to travel. It has an edge because the game has an end: four cairns and a peak need a place that can be planned and tested.

**What an endless world would need.** The engine of Stage D does not care how large the world is: memory is fixed (4.3) and only what you
*change* is stored. What it costs is the game: no planned regions, places a test can check only by sampling, a goal that has to come to you, and a
map with no edge. So it is Stage I, as outer isles beyond the current, on the same engine.

**Height.** 64 layers, up from 48. The sea rises from layer 14 to 30, so there are 30 layers to dig through instead of 14.

| Depth | What it is | What is there |
|---|---|---|
| Peaks, 44 to 62 | wind, thin snow | long views, star craters |
| Land, 30 to 44 | the four regions | trees, reeds, clay, landmarks |
| Roots, 20 to 30 | loam and slate, small caves | copperstone, a little emberstone |
| Seams, 8 to 20 | large caves, still black lakes | tinstone, emberstone, clearsalt, Gnawls |
| Undercrag, 1 to 8 | warm rock, slow slag | the richest veins. No cold here, but heat |

**Regions,** a quarter each: the **Meadows** (south, where you start), the **Low Fens** (east: reeds, clay, flooded ground), the **Teeth** (north: bare
pillars, gusts, star craters), the **Rime Shelf** (west: ice over sand), and the peak in the middle.

**Landmarks.** A grid of lots, each 48 blocks wide, about 110 lots. Most get one of 24 stamped places (a mill without sails, a row of posts with one bell, a bricked-up well),
chosen by region and turned by the seed. No kind repeats within three lots. **Old roads** with a waystone at most every 14 blocks join the start, the
four cairns and the peak, so the rule "the next thing is always in view" holds wherever the game sends you.

**The start area is today's island,** set into the Meadows as it is.

### 2.2 Saving

**What is kept:** the seed and generator number, every changed block, you (place, warmth, satchel, belt), crates, crops, tame creatures and your lost
bundle, the clock and weather, goals, the map you have uncovered. Wild creatures are not kept.

**How much.** Changes are stored a chunk at a time, layer by layer, as gaps and runs. Tried on the slice's island [M]:

| What was changed | Blocks | Bytes | Bytes a block |
|---|---|---|---|
| Six houses | 1,394 | 1,589 | 1.14 |
| A 600-block winding tunnel | 852 | 1,447 | 1.70 |
| A mixed player: houses, a field, 1,500 blocks of tunnel, holes | 3,697 | 6,147 | **1.66** |
| Single blocks scattered everywhere | 1,920 | 7,398 | 3.85 |

A world has **131,072 bytes**: 8 KB for you and your things, the rest for blocks. That is about **74,000 changed blocks** at 1.66, or 32,000 in the
scattered case. I expect 30 to 50 hours of play [G]. The Ledger shows how full it is from 70%; when full, untouched blocks refuse with a reason, and
putting ground back frees room.

**When.** By itself: every 30 seconds if something changed, and at every pause, sleep, fire lit and goal reached. Leaving
through the menu saves too (4.4). There is no save button. The corner shows `SAVED` only when the bytes really are stored, and `NOT SAVED` stays up if they are not.

**Damage and power loss.** A handheld gets switched off in mid-write. The host keeps **two copies and always overwrites the older one**, each with a counter,
a length and a checksum. A torn write costs at most the last 30 seconds. If both are bad, the world is shown as DAMAGED and is never overwritten.

**Several worlds:** three, on a WORLDS screen with a name made from the seed, the day, and the cairns lit. Deleting is a two-second hold.

**Web and native** store the same bytes. The web uses **IndexedDB**, not localStorage as the earlier plan said: three worlds as text would take about 0.5 MB
of the roughly 5 MB the whole site shares, and IndexedDB stores bytes without blocking the page. If the browser refuses, the game says so. The page already has a button that asks the browser to keep its data; the first save of a world points to it.

**The generator is part of the format.** An old world always loads through the generator that made it. Generator 1 (today's island) therefore stays in the cart
after Stage D as the world type SMALL ISLE. That is about 15 KB of source.

### 2.3 Breaking and tools

- **Everything can be broken by hand**, except cairnstone and keel, so you can never be stuck. Tools make it quick: slate halves the time, bronze takes a third, sky-iron a fifth. Ores take 7
  seconds by hand and 2 with bronze.
- **The belt.** Pick, spade, hatchet and blade hang on a belt, not in the block slots, and **the right one comes to hand for what you point at**. This removes most of the slot juggling that is painful on a pad.
- **Tools dull, they do not vanish.** Each has an edge: 120 blocks for slate, 360 bronze, 900 sky-iron. A dull tool works at half speed until you
  sharpen it with one slate at a workstone, or anywhere with a whetstone. The question is when to go home, not how many spares to carry.
- **Cracks** stay for 2 seconds when your aim slips off.
- **Drops** fall as real items (2.4), one block for one block. Turf gives loam; ores give 2 to 4 pieces, more with a better pick.

### 2.4 Physics

**The body.** 0.6 wide, 1.7 high, moved by the console core (4.2). Speeds in blocks a second.

| Thing | Value |
|---|---|
| Walk / run / careful | 4.2 / 5.7 / 1.8. The stick is analog, so less push is slower |
| Start and stop | full speed in 6 ticks, standing in 5. On ice 25 and 40 |
| In the air | a third of the steering |
| Jump | 1.27 blocks, as now. It still works 6 ticks after leaving an edge, and a press up to 6 ticks before landing counts |
| Steps | one block climbed by itself, the eye gliding up. A setting turns it off |
| Landing | the eye dips by how far you fell, a thud by what you land on, dust |
| Falls | harm by **height, not speed**, because speed is capped after 8 blocks: none up to 4 blocks, then one ember for each block more. Water two deep and leaf heaps catch you |
| Water | you float with your eyes just above; A swims up, B dives; currents push. Ten seconds of breath, then warmth goes |
| Ladders | walk into one to climb, B to hold still |
| Knockback | a shove away and a little up |

**Loose blocks.** Sand and ash fall when nothing is under them: the block leaves the grid, drops as a body and becomes a block again. A column falls one
block every two ticks. Sixteen can be in the air; the rest wait. Later the Rime cairn is built on this.

**Items on the ground** fall, slide to a stop, and pile up when alike. They come to you inside 1.5 blocks. Twenty-four can lie about; when that is full, a
block will not break unless there is room in your satchel. **Nothing you own is ever deleted.**

**Water** (Stage C). Still water plus four falling levels. It runs down first, then up to four blocks sideways, one step every 8 ticks. A cell with
three still neighbours turns still, so a lake heals and a ditch does not make endless water. So you can dam, drain, and flood a trench against Gnawls.
**Slag** (Stage D) does the same three times slower with three levels, glows, burns, and turns to **clinker** where it meets water.

### 2.5 Survival

**One meter: WARMTH, ten embers.** Cold, blows, falls and drowning all take from it. A second bar for hunger would only ask "have you eaten?" on a timer.
Here food has a job you plan around: **it banks warmth.** A meal adds up to five extra embers, burnt first, and while any are left the cold takes half as much. Food is how you carry
a fire with you.

| Where you are | Embers a minute (ten in all) |
|---|---|
| By day | no loss |
| Night, in the open | -2.0 |
| Night, walled in underground | -1.0 |
| In water, day / night | -4 / -8, then wet for 30 s: -1 |
| Roof and lamplight | +3 |
| Within 4 blocks of a lit hearth | +12 |

A night lasts 3 minutes. Standing in the open costs 6 of your 10 embers with no creature near. So the cold alone does not kill you on the first night, but it leaves little for mistakes.

**Sleeping.** A bedroll within 4 blocks of a lit hearth, under a roof. The night passes in a few seconds, unless something can walk to you, and then you wake to it.

**Dying.** Your ember goes out. You wake at dawn at the last hearth you lit, or at the first cairn. Everything you carried lies in a **bundle** where you fell,
marked in the Ledger with its distance, and it stays there for good. Tools stay on your belt, so the way back is never hopeless.

**Difficulty,** chosen per world and changeable: QUIET (no hostile creatures, half the cold), NORMAL, HARSH.

### 2.6 Light

Real light from the measured prototype (`TEXTURES_AND_LIGHT.md`): sky light and lamp light spread through the air, caves are black, and night takes the sky's share away while lamps
stay. **Nothing glows but fire, lamps, emberstone and slag.** The greens carry no glow at all.

| Light | Reach | Catch |
|---|---|---|
| Rushlight (B) | 10 blocks | burns out after one night; kindling lights it again |
| Hearth (B) | 13 | eats fuel; the only one that warms |
| Lamp (C) | 14 | never goes out, but Gutterwings put it out unless it has glass |
| Emberstone in the rock | 5 | |
| Cairnfire | 15, and visible from anywhere | |

The cold creatures will not step into lamp light of 8 or more. So light is a wall you can see through, and one that can fail.

### 2.7 Creatures

Few, and each asks for a different answer. All are our own drawings, seen as flat pictures that turn to face you.

| Creature | What it does | What you do | Stage |
|---|---|---|---|
| **Tuft**, a round ash-coloured grazer | Flees when you hurry. Gives down if you come slowly | patience | B |
| **Rimer**, a tall slow figure of frost | Walks to you at night. Its touch takes 2 embers and throws you back | light, walls, height, or a fight | B |
| **Gutterwing**, a pale moth | Ignores you, flies to lamps and puts them out | glass, or spare lights | E |
| **Gnawl**, a cave grub | Eats through loam, sand and boards, never slate | better walls, or bait | E |
| **Toll**, a cracked bell in old ruins | Never attacks. It rings when it sees you, and everything within 24 blocks comes | stay out of its sight, or stuff it with down | E |
| **Drift**, a swarm of blown snow | Comes only in a gale and smothers small fires | be indoors | E |
| **Slagling**, a crust on legs | Lives in slag. Cools and stops when wet | water | E |
| **Stilt**, a wader on the shore | Digs where there is clay | follow it | E |
| **Mossback**, a slow beast with a garden on its back | Follows whoever feeds it, and carries 16 slots | feed it three days running | E |

**Limits:** 8 hostile and 8 peaceful at once. Hostile ones appear 20 to 40 blocks away, out of sight, in lamp light under 4, never within 12 blocks of a lit hearth. Further than 48 blocks they are gone.
Peaceful ones belong to their place and come back after two days.

**Fighting.** You swing every 20 ticks with a reach of 3 blocks. Every creature **shows a wind-up of at least 20 ticks** and makes a sound with it, so a blow is something you could
have avoided. A hit staggers and shoves it back.

### 2.8 Making things

A plain list, not a grid. Every row shows what you have against what it needs and what it is *for*. Rows you cannot make show what is missing, and SELECT pins one to the goal line. Four places
to make things: your hands, the workstone, the hearth (food), the kiln.

| Stage | Things |
|---|---|
| B (14) | see section 7.3 |
| C (19) | kiln, bricks, glass, bronze (tinstone and copperstone), four bronze tools, whetstone, lamp, glazed lamp, door, shutter, ladder, stairs, half blocks, slate brick, signpost, bucket |
| D (5) | sky-iron pick, warm coat, compass to your last hearth, map case, prop for loose ceilings |
| E (6) | seed bags, two meals, mossback pannier, bell stuffing, snow shutters |
| F (2) | lens, bellows |

**Old drawings** found at landmarks teach about a third of the recipes from C on. That gives a ruin a reason to be entered.

### 2.9 Growing, weather and the year

- **Three crops, three places:** *ashroot* wants warm ground, within 6 blocks of a fire; *cellarcap* wants the dark, where Gnawls live; *rimekale* only grows out in
  the cold. So a farm is a building problem. Growth goes by the clock, so it goes on while you are away and costs nothing to run.
- **Weather:** *sleet* puts out open rushlights and wets you; *ashfall* dims the day; a *gale* pushes you on ridges and brings Drifts. The sky tells you a minute before.
- **The year** is 12 days: **Thaw** (crops twice as fast), **Ash** (dim days, more ash to dig), **Frost** (long nights, and **the lakes freeze**, which opens new ways). Lighting a cairn shortens the Frost by a day.

### 2.10 The long goal, teaching, sound

**Goal.** As in the earlier plan: four cairns in any order after the first, each with at least two answers that cost different things, then the Great Cairn and one long night of defence that you can see coming.
The sun steadies, the colours change for good, the island stays yours. Then **Long Night**, an endless scored mode. **Deeds** are optional building aims that unlock decorative blocks.

**Teaching.** Nothing is explained before it is needed. The goal line, the marker and the button prompts stay. New things are taught at the moment they matter ("NIGHT IS COMING. A HEARTH KEEPS THE COLD OFF"), once,
and the Ledger keeps every hint so that you can read it again.

**Sound.** The console has no left and right, so a loud creature nearby also shows as a faint mark at the screen edge. That serves players without sound too. Footsteps by ground, a hollow note over a cave, a dusk
cue on the bar, a low night tune, a tune for each region.

### 2.11 Playing together

**Not live, and I would not promise it.** Carts have no network access; scoreboards go through the host. One device has one pad and 160 x 144 pixels. Half of that each is too little to play a first-person game in.

What would work one day: the console computes exactly the same thing on every machine, so two consoles could share a world by exchanging only button presses. That needs a second player's input in the API,
a connection service, two loaded areas when players part, and a delay of about 6 ticks on every action. It is a project of its own (Stage I).

What we do instead: **a world is one file** (Stage H). Build something, send it, and someone else walks through it, on the web or the handheld.

---

## 3. Controls

**What the user tried was the renderer trial, not this slice.** The slice does use both sticks, but it has a fault of the same kind: it shows the D-pad help until a stick moves, because a cart cannot ask which pad is connected. Fix (Stage A): a new native,
`pad_caps()`, tells the cart what the player has. On a pad with two sticks, the stick layout and its help are there from the first frame.

**Second fix.** The left stick also presses the D-pad's buttons, for older games. So a cart cannot tell the D-pad from the stick, and four good buttons are lost. The console will also report **the physical D-pad by itself** (buttons 14 to 17) and the stick clicks where a pad has them (18, 19).

### 3.1 In the world

| Action | ANS13 and web gamepads | Keyboard and mouse | D-pad only |
|---|---|---|---|
| Walk | **left stick**, slower with less push | W A S D | up, down |
| Run | left stick fully out for half a second | W twice | up twice |
| Look | **right stick** | mouse, or arrows | left, right turn; SELECT + up, down tilt |
| Mine, strike (hold) | **R2** | left button, F | A |
| Place; or use what you point at (door, crate, hearth) | **L2** | right button, R | B |
| Always place, even on a crate | B + L2 | X key + right button | SELECT + B |
| Jump, swim up, climb | **A** | Space, Z | SELECT + A; A in water |
| Careful: no falling off edges, quiet, dive | **B** (hold) | X key, K | on while B is held |
| Use; with nothing in reach, eat | **X** | C | A on a usable thing; eat from the satchel |
| Satchel and making | **Y** | V | in the pause menu |
| Choose a block | **L1, R1** | Q, E, mouse wheel | SELECT + left, right |
| Put down a light | D-pad up | choose it, then place | choose it, then place |
| **Take back the last block** (5 seconds) | D-pad down | hold X key, press Q | pause menu |
| Eat | D-pad right | C | satchel |
| Drop one; hold for the stack | D-pad left | in the satchel | satchel |
| Ledger and map | SELECT | Shift | tap SELECT |
| Pause, settings | START | Enter | START |

- Nothing sits only on the D-pad or a stick click: each such action is also in the satchel or the pause menu.
- L1 with R1 stays the screen-look chord and SELECT with START leaves the game, so neither is used.
- Phones have no sticks yet and use the last column. Stage H adds a virtual stick and dragging on the screen to look.

### 3.2 In menus

| Action | Pad | Keyboard | D-pad only |
|---|---|---|---|
| Move | left stick or D-pad | W A S D, arrows | D-pad |
| Next page: SATCHEL, MAKE, LEDGER, MAP | L1, R1 | Q, E | SELECT + left, right |
| Scroll a list | right stick | arrows | D-pad |
| Take, put, make one | A | Space | A |
| Half a stack; make five | X | C | SELECT + A |
| Send to the crate and back; sort | Y | V | SELECT + up |
| Back | B or START | X key, Enter | B |

**The game does not stop while the satchel is open** (you can be interrupted), but it does in PAUSE. QUIET worlds stop for both.

### 3.3 Settings

Look speed 1 to 10; up-down inverted; swap the sticks; extra dead zone 0 to 30 on top of the console's; look curve soft or straight; field of view 55, 70 or 85 degrees; view distance (if run A allows 20);
step-up by itself; run by itself; the right tool by itself; view bob; hints. Kept in the 64 ordinary slots, so they hold for every world. All have a live preview behind the panel.

---

## 4. The engine

### 4.1 Core or cart

**Rule: loops over many cells or pixels go in the core. Rules, numbers and behaviour stay in the cart,** where a player can open and change them.

A cart unit costs about 22 ns on the web's interpreter and 2.7 to 11 ns on the ANS13's JIT. Measured with the slice's own code [M], and the same job as native code [C]:

| Job | In the cart | Web | In the core, ANS13 | Goes in |
|---|---|---|---|---|
| Move one body, with collision | 2,150 units | 47 us | 0.8 us | **core** |
| Find ways over 48 x 48 columns | **over 1,000,000: traps** (about 985 units a column) | over 22 ms | 0.31 ms | **core** |
| One cell of flowing water | 551 units | 12 us | small [G] | **core** |
| One item lying about | 836 units | 18 us | as a body | **core** |
| Make one 16 x 16 chunk of land | 298,000 units | 6.6 ms | not needed | cart, spread over 16 ticks |
| Pack one changed chunk | - | - | 0.23 ms | **core**, one a tick |
| Creature thinking | about 900 units [E] | 20 us | not needed | cart |

**A trap for every builder:** reading `a[i]` in a global array is charged for the *whole array* (GA-PERF-07). One byte of a 131,072-byte save buffer costs 16,384 units; sixty reads use up the tick.
Take a slice once (`let s: u8[] = g_buf[..];`) and index that. Fixing the metering before Stage B would help every cart.

### 4.2 New natives

Numbers are given when they merge, because the palette natives may land first. All follow the house rule: at most four `i64`, or one `u8[]` and one `i64`. Bad arguments never trap.

| Native | What it does | Stage |
|---|---|---|
| `vox_*` cell byte | ids 1 to **127** (from 63), air holds its light. Textures 160 (from 96) | A |
| `vox_sky` | `night` 0 to 15 (from 0 to 3) | A |
| `vox_look` flags | bits 4 and 5: field of view 70, 55 or 85 | A |
| `vox_light(x, y, z) -> i64` | light at a cell: lamp in bits 0 to 3, sky in bits 4 to 6 | A |
| `body_set(i, x, y, z)` | puts body `i` (0 to 47) somewhere, at rest | A |
| `body_size(i, w, h, flags)` | its size. Flags: 1 steps up, 2 careful, 4 floats, 8 no weight, 16 not blocked by shapes marked as curtains | A |
| `body_vel(i, vx, vy, vz)` | its speed, in 1/4,096 block a tick | A |
| `body_step(i) -> i64` | one tick: weight, movement, water. Returns bits: 1 on ground, 2 and 4 hit a side, 8 hit its head, 16 wet, 32 eyes wet, 64 stepped up; from bit 8 the height fallen, in quarter blocks, on the tick it lands | A |
| `body_get(i, what) -> i64` | 0 to 2 place (1/256), 3 to 5 speed, 6 the block underfoot | A |
| `body_pick(reach) -> i64` | the first body under the crosshair, if no block is nearer | B |
| `vox_base()` | from now on changes are recorded | A |
| `vox_tidy() -> i64` | packs one changed chunk; returns how many are left | A |
| `vox_pack(dst, at) -> i64` | writes the packed changes from byte `at`; returns the end, or minus the bytes needed | A |
| `vox_unpack(src, at) -> i64` | checks everything, then applies it; -1 and no change if bad | A |
| `blob_save(data, arg) -> i64` | hands bytes to the host; `arg` = slot (0 to 15; the first build had 0 to 3) + 16 * length | A |
| `blob_load(dst, slot) -> i64` | returns the stored length, 0 for none | A |
| `blob_info(slot, what) -> i64` | 0: state (0 none, 1 writing, 2 stored, 3 failed, 4 damaged); 1: length; 2: which save | A |
| `pad_caps() -> i64` | bits: left stick, right stick, X and Y, shoulders, triggers, own D-pad, stick clicks, keyboard, mouse, touch | A |
| `leaving() -> i64` | 1 while the host is waiting to close the cart (4.4) | A |
| `vox_block` flags, bits 8 to 13 | a shape from a fixed list (4.6) | B |
| `vox_path(cell, r)`, `vox_toward(x, y, z) -> i64` | builds the walk field round a cell; the next cell on the way | B |
| `vox_flow(n) -> i64` | moves at most `n` cells of flowing liquid | C |
| `vox_shift(dx, dz)` | moves the window by 16-block steps (4.3) | D |
| `vox_restore(cx, cz) -> i64` | puts the stored changes back into a freshly made chunk | D |

With real light, brightness goes through the light plane. So the settable shade table that addendum 1 of the earlier plan asked for is not needed.

### 4.3 Chunks and streaming (Stage D)

- **The renderer does not change.** It keeps one flat block of cells, now 128 x 64 x 128. That is exactly today's cell limit. The world is larger; this is the **window** on it, and the cart keeps the window's place.
- **Moving the window.** When you are 12 blocks off its centre it moves by 16: one memory move of 1 MB (0.01 ms for 786 KB on the PC [M]; 0.5 to 1 ms on the ANS13 [G]), and 8 empty chunks come in at the far side. They are 52 blocks away, well past the view; only the last 4 blocks of the hill silhouettes are missing until they are filled.
- **Filling them.** The cart makes one chunk over 16 ticks (about 37,000 units a tick with caves and landmarks, twice today's cost [E]). Then the core puts back its stored changes and lights it (0.6 ms [E], from the measured 29 ms for a whole 48-high world). All 8 take 128 ticks. Running 16 blocks takes 168.
- **Chunks that leave** are packed into the store if they changed. The save is that store plus your own data, so saving gets no slower as the world grows.
- **Far things.** Past the view you see hill silhouettes to 56 blocks, as now. Landmarks, cairn fires and smoke are drawn as far pictures over them. Beyond 8 blocks a texture becomes its main colour. That is the whole level-of-detail scheme, and it is enough at 160 x 72.

**Memory:**

| | Bytes |
|---|---|
| Cells, with the light inside the air cells | 1,048,576 |
| Column heights | 16,384 |
| Which cells changed, one bit each | 131,072 |
| Store of packed chunks | 131,072 |
| Walk field, bodies, textures | about 40,000 |
| Save buffer, in the cart's globals (limit 1,048,576) | 131,072 |
| **Together** | **about 1.5 MB**, the same for any world size |

### 4.4 Saving in the hosts

- **File** (`.epw1` to `.epw3`, beside the `.epsav`, which does not change): a 32-byte head (magic, format, slot, counter, length, two CRC32s), then the bytes. Two copies, `a` and `b`; the write goes to the one with the lower counter, then `fsync`. Reading takes the newest one that checks out.
- **Native** writes on its own thread. SD cards can take from 50 to 500 ms to sync [G], and the game must not stop for it.
- **Web:** IndexedDB, with the same two copies under one key a slot. State 2 is reported only when the transaction completes.
- **Leaving:** on the menu chord, a window close or a hidden tab, the host sets `leaving()` and runs up to 30 more ticks, stopping early once a save has gone through. Other carts do not notice. As built since 2027-01-01: a cart is asked when it has used `blob_save` in this run, when `blob_load` has given it bytes, or when nothing is stored for it; while it is closed a slot whose stored save the run has not loaded or replaced takes no save, and all saves of one closing go into one of the two copies (`console/core/console_blob.hpp`, `console/native/blob_store.hpp`, `blobLeave` in `web/console/app.js`).
- **Starting** (2027-01-01): the host loads the cart with `ec_hold_start(1)`, hands the stored slots over (`ec_blob_provide`), attaches the regions and calls `ec_begin()`, which runs `@entry`. So `blob_load` works there.
- **What is inside** belongs to the cart: format, generator number, seed, then tagged sections (you, satchel, crates, goals, map, crops, creatures, blocks). Unknown tags are skipped, so a newer save does not break an older build.

### 4.5 Light, water, creatures, many objects

- **Light** is repaired around each change: 0.35 ms for a lamp under open sky, 0.001 ms for an ordinary block [M on the ANS13].
- **Creatures share one walk field.** Breadth-first from the player over 48 x 48 columns: up one block, down three. Each creature steps to the neighbour that is closer. 0.31 ms [C], every 16 ticks, whatever the number of creatures. Lit columns count as walls for the cold ones.
- **Pictures in the world** cost by pixels, about 57 instructions each [C]: 0.45 ms for a creature at arm's length, 0.20 at 2 blocks, 0.06 at 4. Eight hostile ones crowding you is the bad case, about 1.5 ms. At most 24 are drawn, nearest first in importance.
- **One heavy job a tick.** The walk field, packing, lighting a new chunk and a save take turns in a small queue. They never fall on the same tick.

### 4.6 Shapes

A fixed list in the core, one or two boxes each: half block low and high, steps in 4 directions, panel on 4 sides (doors, shutters), ladder on 4 sides, post, plant, liquid at 4 heights. Drawing, picking and bodies all read the same boxes.

I built a trial in a copy of the renderer. With no shaped block in the world **every pixel stays the same** [M], so shapes can come after Stage A without touching its tests.

| Mean cost on the ANS13 [C] | Extra |
|---|---|
| Code present, no shaped blocks | 0.3 ms |
| 439 shaped cells (a village) | 0.4 ms |
| 2,806 shaped cells (plants on 30% of the ground) | 0.9 ms |

**Block numbers:** 127 in all. Planned: 50 full cubes, 5 half blocks, 12 steps, 8 door positions and 4 shutters, 4 ladder, 5 lights, 12 crop stages, 9 liquids, 10 fittings. That makes 119, so it fits with 8 to spare. A second wood or stone for steps must be weighed.

### 4.7 View distance

Counted on the slice's own island with its present renderer [C], and what I expect of the measured faster light renderer [E]:

| Distance | Now: mean | Now: slowest 1% | With the light renderer: slowest 1% |
|---|---|---|---|
| **16** | 6.2 ms | 9.5 ms | **7.4 ms [M]** |
| 20 | 6.8 ms | 11.4 ms | 9.0 ms |
| 24 | 7.3 ms | 13.0 ms | 10.3 ms |

So the light renderer comes first: it makes the worst frames cheaper, not dearer. **16 stays the default. 20 is a setting if the device confirms it. 24 does not leave room for a game.**

### 4.8 Frame budget, the whole game

16.7 ms a frame. ANS13, view distance 16.

| Part | Typical | Slowest 1% | From |
|---|---|---|---|
| World, with light | 6.4 | 7.4 | M |
| Shapes | 0.4 | 0.9 | C |
| Cart: 75,000 typical, 110,000 peak units | 0.5 | 1.2 | E |
| Bodies, 40 | 0.03 | 0.03 | C |
| Creatures and items drawn | 0.3 | 1.5 | C |
| One heavy job (field, packing, chunk light, lamp) | 0.1 | 0.6 | C, M |
| **Tick** | **7.7** | **11.6** | target: at most 8.5 and 12.0 |
| Showing the picture | ? | ? | **never measured** |

| | Web, wasm | Limit |
|---|---|---|
| World and shapes | about 0.7 ms, worst 1.1 [E, from the light trial] | |
| Cart, 110,000 units at 22 ns | 2.4 ms | |
| **Tick, slowest 1%** | **about 4 ms** | the page gives up catching up at 8 |

- The Ember-to-WebAssembly backend would cut the cart's share. **No stage depends on it.**
- The old-browser fallback (wasm2js) takes about 8 ms for the view alone. The game says "THIS BROWSER IS TOO SLOW FOR THIS GAME" there instead of running in slow motion.
- Units: at most 300,000 a tick at p99, 500,000 at worst, of 1,000,000.

---

## 5. Stages

Each ends with something the user plays. "Size" is source lines, tests not counted [G]. Every stage also needs: the cart's bots and controls, both web modules rebuilt and stamped, equal frame, world and unit hashes on x64, ARM64 and wasm, an ANS13 run by the main session, and TODO and ROADMAP updated.

### A. It stays, and it feels solid -> section 6

### B. The first night -> section 7

### C. The workshop

- **In it:** kiln, bricks, glass, tinstone and copperstone, bronze tools, lamps; doors, shutters, stairs, half blocks, ladders; flowing water, buckets; seeds, so a new world is a new island; the **Builder** world (every block, no cold, flying).
- **Done when:** a bot builds a two-storey house with stairs, a door and a lit kiln; a second bot drains a pond with a dam and a bucket; no liquid test world is still moving after 2,000 ticks; the user has built a house they like.
- **Tests and controls:** bodies never overlap a shape's boxes in 100,000 random ticks (control: treat steps as full cubes). Water settles to the same world whatever the order of the queue (control: spread before falling). The kiln gives the same result whether you stay or leave (control: count ticks instead of clock time). No recipe loop makes something from nothing (control: a recipe that returns more than it takes).
- **Size:** core 200, cart 750 (+32 KB). **Budget:** flow at most 32 cells a tick; the shapes row of 4.8.

### D. The wide island

- **In it:** the window and streaming, 512 x 64 x 512, four regions and the peak, three depth bands, slag, 24 landmark kinds, old roads, drawings, sky-iron, the map. The old island stays as SMALL ISLE.
- **Done when:** a bot runs corner to corner and back with no tick over budget, never sees an unfinished chunk and finds its own marks where it left them; on every old road the next waystone is at most 14 blocks away; for 50 seeds all four cairns can be reached on foot; the user has found something they did not expect.
- **Tests and controls:** a chunk is the same whichever side you come from (control: use the window's place in the noise). Change, leave, return, compare (control: skip `vox_restore`). Light across chunk borders equals a full relight (control: light each chunk alone). Worlds from Stage A still load (control: give generator 2 the number 1).
- **Size:** core 250, cart 900 (+42 KB). **Budget:** 40,000 units a tick while walking; the window's move at most 2 ms on the ANS13.

### E. Living things

- **In it:** seven creatures, taming, three crops, three weathers, the year, a tune for each region.
- **Done when:** each creature has a bot that beats it in the intended way *and one that fails by ignoring it*; a farm feeds one player at a cost in time a bot can measure; frozen lakes open at least two short cuts.
- **Tests and controls:** never more than 16 creatures (control: drop the cap). No spawn in light or in view (control: ignore light). Crops grow the same whether you are near or away (control: grow only in the window). A Gnawl never passes slate (control: let it).
- **Size:** core 60, cart 800 (+36 KB). **Budget:** creature rules 16,000 units a tick.

### F. The four cairns

- **In it:** the Fen, Teeth and Rime cairns beside the first, each with its own rule of water, wind or loose ground; lens and bellows; Deeds.
- **Done when:** two bots a cairn finish it in different ways, and neither way costs less than two thirds of the other in time *and* material; the user says which one they liked least and why.
- **Tests and controls:** each cairn stays solvable after 10,000 random edits round it (control: allow its key stone to be broken). A cairn cannot be lit out of order (control: skip the check).
- **Size:** cart 700 (+32 KB).

### G. The long night

- **In it:** the Great Cairn, the night of defence, the ending, Long Night with its global scoreboard.
- **Done when:** bots finish the whole game from an empty satchel; an unprepared bot loses the last night; the board follows the rules of our other games.
- **Size:** cart 350 (+16 KB).

### H. Ship

- **In it:** worlds as files on both platforms, a virtual stick and drag-to-look on phones, icon, bootloader, guide page, a check of every name against stores, trademarks and other games, the Market link and the runtime version it needs.
- **Done when:** a world saved on the ANS13 opens in the browser and back, byte for byte; the usual cart checklist is done; the user says yes.

### I. Later, only if the user asks

Endless outer isles. Two players over a connection. Each needs its own plan.

### 5.1 How big the cart gets

The slice is 70 KB of source. The stages add about 225 KB, so about **295 KB**. Homefire has 0.15 code operations a byte, which would make **about 44,000 operations against our own limit of 45,000** [E]. So: keep places, recipes and creatures as text tables; measure at every stage; ask for a higher limit
at Stage D if needed (the user's rule: a larger game gets a larger limit). The console's own cap, 1 MB, is far away. The 64 ordinary sprite slots are tight as well: two pictures for each of nine creatures, the HUD and effects come to about 45.

---

## 6. Stage A in detail: it stays, and it feels solid

### 6.1 The engine step

Four pieces in separate files, so they can be built side by side. One rebuild of the web modules and one set of new picture tests at the end.

**A1. Light** (`console_vox.cpp`, about 250 lines). Follow the eight steps in section 6 of `TEXTURES_AND_LIGHT.md`, soft corners and the by-size texture range included. With them:
- A cell with bit 7 set is air: lamp light in bits 3 to 6, sky light in bits 0 to 2. Without it, bits 0 to 6 are a block id, 1 to 127. World hashes count air as 0, so they do not move.
- Row-wise output, which is where the measured drop from 9.4 to 7.4 ms in the worst frames comes from.
- Field of view: the ray tables are built again when it changes (once, 11,520 square roots).
- `vox_spr` takes the light of its cell.

**A2. Bodies** (new `console_body.cpp`, about 250 lines). Up to 48. Place kept to 1/4,096 block, one axis at a time in the order x, z, y, exactly the slice's rules. `body_step` costs 24 units. The player moves over to it: one collision rule for everything.

**A3. Saving** (new `console_blob.cpp`, about 250 lines, plus native 200, web 150). The natives of 4.2 and the hosts of 4.4. Each chunk is packed as: chunk place, then for each run: gap, block, length, in layer order (y, x, z), numbers in 7-bit groups. `vox_unpack` checks every length and id before it changes a cell. Charges, to be calibrated against 22 ns a unit on wasm: `vox_tidy` 5,000 a chunk, `vox_pack` and `blob_*` bytes >> 3, `vox_unpack` 2 a changed block plus its light.

**A4. Pads** (`pad_map.hpp`, `app.js`, about 60 lines). `pad_caps`, buttons 14 to 19, the mouse wheel as L1 and R1, and the page offering mouse look once when this game starts (a header line, `// @cart.input: sticks`). `ec_tick_ex` keeps its shape and its button mask widens. The old eight buttons, the fold and all saved input scripts stay as they are. **Ask the main session to read the ANS13's stick-click button numbers** with `EMBER_POCKET_PAD_LOG=1`; none are known yet.

### 6.2 The game step

1. **Movement** as in 2.4, on bodies: running, speeding up and slowing down, late and early jumps, landing, view bob. Falls do no harm yet.
2. **Loose sand**, **items with weight**, piles, dropping things.
3. **Placing:** an outline where the block will go; taking the last one back within 5 seconds; no accidental placing in a crate or door later on (the rule goes in now).
4. **Light:** black caves, emberstone lighting its cave, a smooth dusk of 15 steps. The `g_under` darkening goes. An emberstone you place is your first lamp.
5. **WORLDS, SETTINGS and the pause menu,** and the corner state `SAVING`, `SAVED`, `NOT SAVED`. The line `THIS BUILD DOES NOT SAVE` goes.
6. **The layout is known on the first frame** through `pad_caps`. The help shows only the buttons this player has.
7. **A reason to come back:** after the first cairn the goal line offers three building aims in turn (a roof over your head; a bridge to the islet; a tower as high as the lookout), checked by simple tests of the world.
8. **The CAIRNLIGHT palette** if `feat/cart-palettes` has merged. Otherwise the console's colours; it is one file.

### 6.3 Done when

1. Build something, quit by every route (menu, chord, window, power cut simulated by killing the process), start again: it is there, at most 30 seconds old.
2. Damage any byte of the newest copy: the older one loads. Damage both: the game says so and overwrites nothing.
3. On a two-stick pad, the first frame shows the stick layout and both sticks work, with no setting touched. The D-pad-only bot still finishes the goal.
4. ANS13: tick at most 8.0 ms typical and 11.0 ms in the slowest 1%. **A save causes no tick over 16.7 ms.** The time to show the picture is measured at last.
5. Bots finish the slice's goal by all three routes with the new movement.
6. The user plays, returns another day, and says whether it feels solid.

### 6.4 Tests and controls

A control is a small deliberate mistake that must make the test fail. Apply each once, see it fail, take it out, and list it in the commit.

| Test | Control |
|---|---|
| 25,600 random edits, light equal to a full relight at 40 checks | leave lamps out of the repair |
| The reference renderer, with light, equals `vox_draw` over 500 poses in three worlds and three fields of view | ignore the corner cells |
| Only fire, emberstone and cairnfire are drawn at full light in a dark cave | give turf the glow flag |
| 100,000 random ticks of 48 bodies: never inside a block or outside the world | move x and z together |
| Jump 1.27 blocks; walk, run, stop distances exact; late and early jumps at ticks 6 and 7 | allow 7 |
| Height fallen is reported right for 1 to 40 blocks | work it out from speed (wrong past 8 blocks) |
| Sand: 1,000 random digs, the number of blocks never changes and nothing hangs | let a falling block land in a filled cell |
| Items: mined = carried + placed + lying about, over 30,000 random ticks | delete the oldest when 24 lie about |
| Pack, unpack: 200 random edit sets, from none to every cell, give the same world | drop the last run |
| 100,000 damaged packs (each byte changed, each length cut): refused, nothing changed, no crash (also ASan and UBSan) | apply while checking |
| Kill the process at 200 random moments of a save: the next start loads one of the last two saves | overwrite the newest copy |
| A full, blocked or missing browser store: state 3 and `NOT SAVED` on screen | always report 2 |
| Old `.epsav` files, browser saves and input scripts read as before | change the slot count; fold buttons 14 to 17 |
| `pad_caps` for each kind of pad; the first frame's help matches it | always report a D-pad |
| Every setting does what it says and survives a restart | leave inversion out of the save |
| The world made by generator 1 has the hash it has at 4b8be134 | change one constant |

### 6.5 Size and budget

| | |
|---|---|
| Lines | core 800, native 200, web 220, cart 500 |
| Cart source | 92 KB (+22) |
| Cart units | typical 25,000, peak 60,000, without the view |
| Loading | generator as now (about 42 ticks), light 29 ms, spread by chunk; unpacking at most 8 chunks a tick |
| Web modules | wasm at most +45 KB |

**Not in A:** harm, creatures, crafting, tools, shapes, a bigger world.

---

## 7. Stage B in detail: the first night

### 7.1 The hour we want

You wake in the morning with six and a half minutes of light. You dig, cut wood, make a workstone and a pick. The light goes amber and the music changes: `NIGHT IS COMING. A HEARTH KEEPS THE COLD OFF`. You have a minute. You wall yourself in, or ring yourself with
rushlights, or dig a hole. Something tall stands at the edge of your light and waits. At dawn it crumbles, and you know what you will build today.

### 7.2 The clock

A day is **12 minutes** (43,200 ticks), up from 8: light 7:30, dusk 1:00, night 3:00, dawn 0:30. Today's 2 minutes of night are too short to be afraid in, and 5 of day too short to build in.

### 7.3 Things

**New blocks:** workstone, hearth (cold, lit), rushlight (lit, burnt out), crate, boards, reeds, reed curtain, bedroll, and two wild plants, ashroot and cellarcap. Shapes used: post, plant, low half block. All other shapes come in C.

**Plants are sown by the clock, not by the generator:** reeds at the water, ashroot on loam, cellarcap in the dark. So worlds from Stage A get them too, and generator 1 stays as it is.

| Made | Where | From | For |
|---|---|---|---|
| Boards, 3 | hand | 1 cinderwood | walls that are quick to put up |
| Kindling, 2 | hand | 3 emberleaf | lighting things |
| Rushlights, 3 | hand | 2 reeds, 1 resin | light for one night |
| Workstone | hand | 6 slate, 2 cinderwood | everything below |
| Slate pick | workstone | 4 slate, 1 cinderwood | stone in half the time |
| Slate spade | workstone | 2 slate, 1 cinderwood | loam and sand |
| Slate hatchet | workstone | 3 slate, 1 cinderwood | wood; frees resin |
| Slate blade | workstone | 3 slate, 1 cinderwood, 1 resin | three hits for a Rimer instead of five |
| Hearth | workstone | 8 slate, 1 emberstone | warmth, food, where you wake |
| Crate, 16 slots | workstone | 7 boards, 1 resin | keep things safe from your own death |
| Reed curtain | workstone | 4 reeds | you walk through it, the cold ones cannot |
| Bedroll | workstone | 3 down, 4 reeds | skip the night |
| Roast ashroot | hearth | 1 ashroot | banks 1 ember |
| Broth | hearth | 3 ashroot, 1 cellarcap from the cave | banks 5 and dries you |

Emberstone is fuel as well: one burns a day and a half in a hearth, a board 40 seconds. The first cairn needs one too. **So the first emberstones are a choice:** a fire tonight, or the cairn, whose light keeps the cold ones 24 blocks away for good.

### 7.4 Warmth in numbers

600 points, 60 to an ember, worked out once a second from: sky light, lamp light, a lit hearth within 4 blocks, water, a roof. The rates are those of 2.5. The meter shows ten embers above the hotbar, banked ones in amber behind them. Below 3 embers the edge of the picture frosts and your breath is heard.

### 7.5 The Rimer

| | |
|---|---|
| Appears | from dusk, 20 to 40 blocks away, sky above it, lamp light under 4, not within 12 blocks of a lit hearth or 24 of a lit cairn. One try every 90 ticks |
| How many | at once: 1 plus the number of nights, at most 6. Night one: 2 at once, 5 in all |
| Speed | 3.4 blocks a second. You walk at 4.2: you can always get away, if you have somewhere to go |
| Way | the shared field. Climbs one block, not two. Will not enter lamp light of 8 or more: it stops at the edge and waits |
| Blow | within 1 block: 24 ticks of raised arms and a rising creak, then 2 embers and a shove. 60 ticks before the next |
| Hits | 5 by hand, 3 with a blade. Each staggers it for 20 ticks |
| Light | held in light for 2 seconds it steams away. At dawn all of them crumble |
| Leaves | a rime shard, used in Stage C for glass |

**Tuft:** by day, 4 to 6 on the Meadows. Bolts if you come within 6 blocks at more than a careful step. Reach it and X takes 1 down; it grows back in a day.

### 7.6 Dying, satchel, teaching

- **Dying** as in 2.5. The bundle is a body that no water or sand can bury: it moves up to the nearest free cell.
- **Satchel:** 24 slots as a grid of 8 x 3, the belt above, the hotbar is the bottom row. A crate opens above it.
- **The goal chain,** with a hint for each new thing: reach the cairn; 8 loam; 4 cinderwood; workstone; pick; *at first dusk, whatever you were doing:* build a fire or a hole; live until dawn; emberstone; light the cairn. Then the building aims of Stage A, and `HOW MANY NIGHTS?` in the Ledger.

### 7.7 Done when

1. **Three bots survive the first night in three ways:** a walled house with a hearth, an open ring of rushlights, a sealed hole. A fourth that ignores the dusk line dies. A fifth that dies gets its bundle back the next day.
2. A reader who has not seen this plan plays from the title and always knows what to do next, first dusk included.
3. No blow lands without its wind-up having been in view or heard.
4. ANS13: typical 8.0 ms, slowest 1% 11.5 ms, with 6 Rimers, 6 Tufts and 24 items. Web: at most 4 ms at p99.
5. The user plays three nights and says whether they were afraid, and whether they wanted another.

### 7.8 Tests and controls

| Test | Control |
|---|---|
| Warmth over a whole night in each row of 2.5 matches the table | swap day and night in water |
| Never a spawn in light, in view, near a hearth, or over the limit: 200 nights | ignore the hearth |
| The walk field equals a plain search over 500 random places | allow climbing two |
| A Rimer never enters light of 8, over 50,000 ticks with lights placed and burnt out at random | read the light once at spawn |
| Shut in slate, nothing reaches you in 20 nights; with one gap something does | (the gap is the control) |
| Rushlights burn out at the right tick, near or far, and after loading a save | count only near ticks |
| Things: made + found = carried + used + stored, over 5,000 random actions with crates | copy a stack on a half move |
| Every recipe can be made from what the island has, starting with nothing | need a bedroll for reeds |
| Dying 500 times in random places: everything is in the bundle, and a bot can reach it | leave the last slot out |
| A save in mid-night, mid-blow and mid-death loads to the same hash 600 ticks later | leave the creatures' clock out |
| Picking hits the body in front, never one behind a wall | skip the block test |
| Shapes: the reference renderer with every shape from 200 poses; no shaped block, no pixel changed | swap two sides of the panel |

### 7.9 Size and budget

Core 280 lines (shapes 120, walk field 80, body picking 40, flags 40). Cart 900 lines (+40 KB, to 132 KB). Units: typical 45,000, peak 90,000 without the view; the walk field is charged 8 units a column, about 17,000, every 16 ticks.
Three new tunes (dusk, night, dawn), about 12 sounds, 6 creature pictures, 14 textures.

---

## 8. Risks

| Risk | Number | What we do |
|---|---|---|
| **Showing the picture on the ANS13 has never been measured** | the tick may take 11.6 ms, which leaves 5.1; the light plane sends a second 160 x 144 picture each frame | First job in Stage A: the PERF lines in a window. If it does not fit: darker colours instead of the light plane (same drawing time), then textures closer, then two threads |
| The slice's present renderer is slower than the trial's | 9.5 ms in the worst 1%, against 7.4 for the light prototype | Port that prototype's row-wise output in A1 and run it on the device before any game work |
| A save lost to a power cut or a full browser | 30 s at most | Two copies, 200 random kills in the tests, honest status |
| Changing the generator breaks old worlds | every world | Generator number from the first save; a hash test for each old one |
| The web's cost per unit | 110,000 units are 2.4 of 8 ms, but 985 units a column made path finding trap | Loops over cells in the core; one heavy job a tick |
| Array metering | 16,384 units for one byte of the save buffer | Slices only; fix GA-PERF-07 before Stage B if possible |
| The cart's size | about 44,000 of 45,000 operations at the end | Text tables, a measurement at each stage |
| A big island that is empty | 16 times the area | Roads with something every 14 blocks, 24 landmark kinds, drawings to find. D is done only when a reader has been surprised |
| The night is a nuisance, not a thrill | | Three real answers, a warning, QUIET worlds, and the user's three nights before C begins |
| Drifting towards the game everyone knows | | The rule at the top; names, pictures, recipes and sounds checked at each stage's end by someone who did not make them |

---

## 9. Questions for the user

Work goes ahead on the defaults.

| # | Question | Default |
|---|---|---|
| 1 | A large island with edges and an ending, or a world without end? | **Large island** (512 x 512, 16 times today's), endless isles later if you want them |
| 2 | One WARMTH meter that food fills up in advance, or separate health and hunger bars? | **One meter** |
| 3 | When you die: wake by your last fire, with your things lying where you fell and never lost? And a QUIET choice without hostile creatures? | **Yes to both** |
| 4 | Playing together: is sending each other worlds enough for now? | **Yes.** Live play would be a project of its own |

---

## 10. Evidence

**Probes** (2026-12-22, throwaway, in a temporary folder, not in the repo). PC under heavy load (load average about 30), so instruction and unit counts were used wherever possible.

1. **Native costs:** the slice's generator turned into C++, linked with `console_vox.cpp` of 4b8be134. 90 poses on a walk round the island; for the slowest 1%, 360 poses in four directions. Built with g++ `-O2 -mcpu=cortex-a35`; counted by `qemu-aarch64` with `libinsn.so`, the run without the job subtracted.

| Counted | Instructions |
|---|---|
| `vox_draw`, mean, distance 16 / 20 / 24 | 5.68 / 6.21 / 6.71 million |
| the same, slowest 1% | 8.81 / 10.55 / 12.08 million |
| with shapes: none placed / 439 cells / 2,806 cells | 5.96 / 6.05 / 6.55 million |
| one body, one tick | 774 |
| walk field, 24 / 32 / 48 wide | 73,739 / 131,094 / 290,726 |
| packing one chunk by comparing cells | 214,661 |

2. **Shapes:** a box test for hit cells in a copy of the kernel, called out of line. Eight test shapes were drawn and looked at. With none in the world the hash over the sampled pixels of 180 frames equals the unchanged kernel's.
3. **Cart costs:** the slice's cart with test jobs in place of play, under `console_run`. Units a tick from the difference of two run lengths: 8 bodies 17,326; 16 bodies 35,080; 32 items 26,768; a 48 x 48 walk field trapped at 1,000,000, and 100 against 300 columns gave 985 units a column. The bodies use the slice's own movement code. Part of the body and item figures is the array metering of 4.1.
4. **Generator:** 1,166 units a column, 298,000 a chunk; the 512 columns of one building tick take 0.16 ms on the PC's JIT.
5. **Saving:** the table in 2.2, from a trial packer in the format of 6.1.

**From other documents:** light, 160 x 72 times and lamp updates (`TEXTURES_AND_LIGHT.md`, ANS13); the instruction-to-time line (`block_spike/tl_data/arm_estimates.txt`); 22 ns and 2.7 to 11 ns a unit (`plan_BLOCK_GAME.md` 1.9, 6).

**Not measured:** anything of this plan on the ANS13, showing the picture there, SD card write times, the memory move, IndexedDB on phones, and all sizes in lines.
