# Water and slag that run

Plan of 2026-12-28 for the builders of `ll-flow` and `ll-slag` (`plan_LONG_LAND.md` 5.1b, 5.2). `ll-flow` is built and reviewed (the same day): the rule in the console (`console_vox_flow.cpp`), its test against a
plain model, the drawing on the chip and without one, the storing, the words in the guide, and the game side in Cairnlight, on in the Long Land (`long_flow.ember`). Where the building has changed something, the text says so
with "as built". The second half, what the slag is good for, was built by `ll-slag` on 2027-01-01: `plan_LONG_LAND.md` 5.2b. Of section 9, day 6 (the land as a teacher) is open.

**How sure a number is.** **[H]** measured on the handheld (Mali-G31, four Cortex-A35), in the real program with sound. **[PC]** counted or timed on a computer. **[W]** worked out, not tried.

**Contents:** 1 In short. 2 The five decisions. 3 The rule. 4 Data and code. 5 The words. 6 The game. 7 Budgets. 8 Tests and controls. 9 The order of building. 10 Tried and dropped. 11 Traps. 12 Questions.

---

## 1. In short

1. **Only sources and solid blocks are real; everything that runs is worked out from them.** The state in which a flood settles is a pure function of the two. So the order of work, the edge of the made land, a full
   list, a restart in the middle: none of them can change the outcome, only when it is reached. A flood ends by itself, what is cut off runs dry and leaves nothing, and no source is ever lost or doubled.
   (Two things are events and stay: slag that has set, and a small pond of the land that somebody has let out.)
2. **Closed hollows fill.** A keg's crater at a bank becomes a bay, level with the river, in two to four seconds; a cellar fills; a moat of 300 cells takes 15 seconds. Shut the leak and it sinks away evenly, also in seconds.
   This one addition is what makes it look like water; without it a crater beside a river stays a hole with a wet floor for ever.
3. **It costs the picture nothing while nothing runs, and holds 60 pictures a second when much does** [H]: two kegs at a river bank every six seconds: 60.6 pictures a second, no second under 59, with and without the
   running. A hill with 360 running cells in view: 60.5; the chip is busy 62 % of the time without water on that hill and 71 to 83 % with it.
   Two ordinary tours with nothing running, old program against new, in turn: 60.5 and 60.6 pictures a second, chip 67.7 and 68.6 %.
4. **The first walk's text did not change by a letter.** The heights live in 256 new rows of the map of heights, which the hosts send already; the second walk (the one for stairs and doors) reads them.
5. Five words for a cart: `vox_flow`, `vox_level`, `vox_dip`, `flow_next`, `flow_was`. Any block game can have running liquids with one call.

---

## 2. The five decisions

### 2.1 Where a level lives

| Way | Number | |
|---|---|---|
| Block numbers for levels | Free after wave two: 125, 126, 127; from wave four on also 61 to 66. Water needs 8, slag 4 | does not fit; and each change of a level sends its piece (below) |
| The light plane's byte of the cell | 0 bytes more, but its 127 values are block numbers to the light (`e_vox_light3` asks each for its kind); the text of every cart's colours would change | dropped |
| A third plane of cells | 4 MB in the core, 12 MB on the chip; sending + 50 % in every piece that has one | dropped |
| **One number for what runs, the state in `xl`, the height in the map of heights** | **one number a liquid (125, 126); 0 bytes for the state; 256 KB in the core and 768 KB on the chip for the rows** | **chosen** |

- A running cell is closed to the light, as still water is, so its byte in `State::xl` is free. It holds the whole state: bits 0 to 6 the value (0 to 64), bit 7 "its hollow is full".
- The chip gets **rows 320 to 575 of the map of heights**: row 320 + x, texel z, two surfaces a column of 16 bits each: bit 15 valid, bits 0 to 5 the y, 6 to 8 the height in eighths less one, 9 to 12 the way it runs
  (0 none, 1 to 8 in eighths of a turn from +z toward +x), 13 and 14 how steep it leans (sixteenths of a block a block). A cell the rows do not name is whole: it falls, or its hollow is full. A third surface in one column
  is drawn whole; that needs three brooks over one another.
- **Why not in the cells:** a change of height sends one row of 1 KB, not a piece of 32 KB. A keg's flood sends 556 KB in 134 ticks; with the level in the cells it would be 2,092; three kegs 1,550 against 8,462 [PC].
  The change itself (the crater) sends 206 KB today, one dug block 102.
- **The land's own water stays what it is:** number 5, a source, never written.

### 2.2 How a slope is drawn

Four ways, the same views (`EMBER_FLOW_DRAW` was a local switch and is not in the repository):

| Way | To the eye | Chip busy, hill with 360 running cells [H] |
|---|---|---|
| no water on the hill | | 61.6 %, 62.0 % (10.3 ms of 16.7) |
| whole cubes, only the colours say that it is thin | on level ground a wall of water one block high; on a hill hardly to be told from the others | 70.5 % (11.7 ms) |
| only half and whole blocks | the edge of a puddle is a step to the knee | not measured apart: the same pass, the same text |
| heights in level steps | right; small steps show near the source | the same |
| **heights that lean the way it runs** | **right, no steps** | **71.1, 79.1, 82.8 % (11.9 to 13.8 ms)** |

- So where much runs the second walk costs 0.1 to 2 ms (it wanders by that much from one start of the program to the next), the colours of water instead of turf 1.4 ms, and nothing is paid when none is in view.
- `e_vox_water` (second pass only, bounded and endless, C++ twin `water_cell`): the ray is cut with a plane that leans; a step between two heights of the same water is reported as its surface, so no dark seams show.
  A hit on running liquid is an ordinary face: the light comes from the cell in front, so nothing in any cart's text had to learn it.
- **The eye over shallow water in its own cell** is the shapes' old case (camera value 23): the second pass walks alone. Under the surface the first pass passes all liquid, as ever.
- **Looks** (`gpu.ember`): long streaks that go the way it runs, faster and downward on a fall; narrow foam; where it is lower than six eighths the ground shows through. Slag: a dark crust that breaks into bright
  cracks, all moving, at full strength by night. `land` in an endless world grew from 53,443 to 55,857 bytes and from 2,753 to 3,100 of 20,000 steps. Call the noise once: four calls were 3,764 steps.
- Without a chip `vox_draw` cuts the ray with the same height (no lean).
- **Behind glass** (`ll-glass`): its pass asks cell by cell; where it meets number 125 or 126 it calls `e_vox_water`. That is one line, but both packages own the second pass: whoever comes second joins them.

### 2.3 The rule

Section 3. In numbers: water a block in 12 ticks (5 a second), seven blocks on open ground; slag a block in 48 ticks, three blocks. Along one bank half as thin again as on open ground, in a channel one wide 1/64 a block:
a ditch carries water some 50 blocks, one bank 15. That is new against 5.1b and is what makes ditches, moats and mills possible.

**"Two sources beside each other make a third" became: a bucket never empties water that has two sources beside it** (`vox_dip`). Still water looks whole through the hollows anyway; made sources would be doubled sources,
could not be told from the land's, and a flooded cellar could never be got dry.

**Ponds of the land run out** when something runs away from them: a still body of at most 1,200 cells loses its top layer as a whole, after a time of 8 cells a second, then the next, as long as it gives. A river, a lake, the sea:
more cells, so they give for ever. The Fens' pool (about 690 cells) is dry after some 85 seconds, in three steps; for the first 25 one sees only the water that runs off. (This is the one thing that changes sources; it is a change like any other and is stored.)

### 2.4 What is stored

Only what differs from the land: a wet cell (4 to 5 bytes: gap, block and state, run), a block that slag made, a plant that was washed away, a pond's emptied cell. A second bit a cell ("only the flow changed it") lets a cell
that runs dry become the land's again. After a flood and its end a region holds the player's own hole and nothing else; the test compares cell by cell.

A region with running cells is **format 3** (block and state in one number: block | state << 7 | bit 15); without any it is written as before, byte for byte. An older console refuses format 3 and leaves the file alone.
The state would come back by itself from the sources (tried: control 5 of section 8), but the player would see his brook run in anew each time he comes home; two bytes a cell are worth it.

### 2.5 Where it runs

In the console's core, once a tick, in a budget of its own, for bounded and endless worlds alike. The cart says which blocks they are and reads what happened. Section 5.

---

## 3. The rule

A cell is a **wall** (solid, or the other liquid), a **source**, or **free** (air, a plant, running liquid of this kind). `nb(c, d)`: the neighbour over side d, 0 to 5: +x, -x, +z, -z, down, up. Outside a bounded world: wall.
In an endless one land that is not here is **unknown**: nothing comes from it and nothing goes to it.

```
value(c), c free:                                         # 0 dry .. 64
    if up(c) is a source, or runs with value > 0:  64     # it falls
    best = 0
    for d in 0..3:  n = nb(c, d)
        v = 64 if n is a source, its value if it runs, else 0
        if v - cost(c) > best and rests(n) and ways(n) has the side toward c:  best = v - cost(c)
    return best

cost(c):  open = 64 / (reach + 1);  k = sides of c (0..3) that are not walls
    k <= 2: channel     k == 3: open / 2     k == 4: open          (channel 0: always open)

rests(n):  down(n) is a wall, or is full; a source also on a source          # else it falls and gives nothing sideways

ways(n):                                                   # a mask of sides
    for each free side d: walk outward over free cells of the layer, up to 4 steps (the side itself is step 1)
        a cell whose down is a source, or is free and lies in no hollow, is a drop: a[d] = the nearest one
    no drop:  every free side                              # no way down: it spreads (over a hollow, too: it falls in, and when the hollow is full it goes on over it)
    else:     every side with the smallest a[d]            # where it can fall soonest

basin(c) = every free cell reached from c by steps sideways and down
hollow:    a basin of at most `hollow` cells that fits into 32 x 32 blocks. It leads nowhere
c is full  if  its basin is a hollow and
               (some cell of c's layer in that basin has value > 0, or a full cell stands over the layer)
```

**Why there is one settled state, whatever happened before.** `basin`, `cost` and `ways` hang on blocks and sources alone. A value comes from above or from a larger value beside it, so nothing feeds itself. What is full changes only
one thing: water over it rests instead of falling in, and spreads; and the first water that comes over a hollow comes there without its help. Three forms of the rule that look as good failed here (section 10):
in two of them water held itself up, once in thousands of states; in the third it never came to rest.

**A wave**, every `ticks` ticks a liquid (both on one clock: 48 is four times 12, so slag's writes fall on water's):

```
1. list = the cells to look at, sorted by y, x, z, each once; at most 256 a tick, the rest in the next ticks, all against the state before the slice.
   A liquid that gives light comes to or leaves at most 3 cells a tick (a wave of slag has 48 ticks for it)
   v = value(c). A side of c is unknown and v is less than before: it keeps what it had
   v > 0 and a cell of the other liquid beside, over or under it, and this liquid sets: the cell becomes the block both make
   v > 0 and c was free: the block of running liquid is written; a plant there is told as washed away. v = 0, not full, not rising: air again
   every cell that changed: itself and its six neighbours go on the next list
2. for the wet cells of the list, the lowest first: measure the basin. Closed and wet: the lowest layer of it that is not full rises. Full but not fed any more, or open: it sinks
   A deep part of a hollow that is filling, where nothing runs yet, is held and asked again; a layer that rises and that nothing asks for any more sinks from where it is
   A rising layer remembers every cell that asked for it (one a layer over it): the last one is asked again each wave, all of them when it has ended
   The ways of step 1 and the hollows of step 2 measure at most 1,536 cells a tick together; what is left waits for the next tick
3. a layer that rises gains 32 eighths of a cell a wave, shared by its cells; at eight eighths it is full. One that sinks loses an eighth a wave (both only looks: the rule sees "full" or "not")
4. fullness changed: its cells and their neighbours, and what stands over them, go on the list
```

**As built, every stage of a wave keeps to the budget of a tick** (`kFlowTickUnits`): looks, hollows measured, layers that begin to rise or sink, the step of the layers. Each does one piece of work a tick in any case (a basin, a
layer), the rest waits. Between two ticks the cart may write, so a layer leaves cells alone that are no longer free: a block one puts into a hollow while it fills stays. Where a hollow fills beside the other liquid, that one
sets, as it does where water runs to it.

**What puts cells on the list from outside.** The cart's writes are noted and looked at once, at the beginning of the next tick (a keg is up to eight calls of `vox_ball`): the changed cells and their neighbours at once. And because a
block can matter far from where it is (a hole four blocks away turns a brook, a dam closes a hollow, a tunnel at its foot opens it), **all that runs in the pieces within three of the change is looked at again**, up to six
pieces a wave. That is exact, not a guess: a hollow is at most 32 blocks wide and a way four long, so nothing farther than 48 blocks can change. A piece that comes in counts as such a change, too; besides, its changed cells and,
over its borders, changed cells beside a source are looked at. The land's own water beside the land's own air is never set going by this; only a change beside it does.

**Ties.** Values have none (a maximum). Cells are taken in the order y, x, z of the window; a layer's jobs by their lowest cell; both liquids want the same free cell: the first one defined is served first in a tick and has it.
Everything is whole numbers. Two machines with the same input do the same in the same tick, as long as their pieces arrive in the same tick; where the store is slower they differ for a moment and settle the same.

**When the list is full** (8,192 cells): the cell is left out and its piece is marked; a marked piece is looked through, column by column, whenever the list has room. It must hold what one column can put on it several times over (448 cells); the test runs with a list of 200 in small worlds.
**The edge of the made land:** running water waits there; a hollow that reaches it is not closed. When the land has come, the borders are looked at.
**A piece goes to sleep** when it leaves the window (128 blocks). Nothing else needs to sleep: a settled flood costs nothing.

---

## 4. Data and code

| What | Where | Size |
|---|---|---|
| state of a running cell | `State::xl` | 0, the array is there |
| rows for the chip, and for bodies and `vox_draw` through `flow_level` | `g_map` rows 320 to 575 (`kFlowRow0`) | 256 KB, three times on the chip |
| "only the flow changed it" | `Win::flowed`, a bit a cell | 2 KB a piece that has running cells |
| lists, jobs, leaks | `Kind` | under 100 KB |
| which cells are known to have a way out, or to lie in a hollow; the ways of 1,024 cells | `g_open`, `g_shut`, `g_memo`, until a block changes | 280 KB a liquid |

Files: `console_vox_flow.{hpp,cpp}` (about 950 lines); `console_vox_window.cpp` (`win_flow_note`, edits with states); `console_vox_region.cpp` (format 3); `console_vox_gpu.cpp` (rows, `water_cell`, the eye); `shader_glsl.cpp`
(`e_vox_water`, `vox_run`); `console_body.cpp` (wet by height, the push); `console_vox.cpp` (the writers tell it; `vox_draw`); `console_device.cpp` (the words). Both hosts: the texture is 576 rows high instead of 320, nothing else.

---

## 5. The words

```ember
// blocks on flat ground 1..7 | ticks a block 4..255 << 4 | largest hollow 0..1024 << 12 | a channel's cost of 64 << 24 | largest pond that runs out 0..3000 << 28 | tell every arrival << 40
vox_flow(water, running_water, 7 | (12 << 4) | (512 << 12) | (1 << 24) | (1200 << 28) | (1 << 40), 0);
vox_flow(slag, running_slag, 3 | (48 << 4) | (2 << 24) | (1 << 40), water | (clinker << 8));      // slag sets to clinker beside water
```

| Word | Does | Units |
|---|---|---|
| `vox_flow(source, running, how, meets) -> i64` | from now on `source` runs as `running`. Two liquids a cart. After `vox_new` or `vox_endless`, before the first piece. The running block must be a liquid (flag 1); the source may be a solid block (slag one stands on). 0: refused | 16 |
| `vox_level(x, y, z) -> i64` | 0 none; else the height in eighths, + 16 it falls, + 32 a source, the way it runs << 8 | 2 |
| `vox_dip(x, y, z) -> i64` | a bucket: the source's block, or 0. Of running water it takes without loss; of a still basin or a source it takes a source, unless two others stand beside it. Slag only at its source | 200 |
| `flow_next() -> i64`, `flow_was() -> i64` | the next place where a plant was washed away, a block was made or (bit 40) the liquid came to, -1: none; and what stood there | 2, 1 |
| in a shader: `vox_run(h) -> i64` | the height of running liquid at a hit in eighths, the way it runs << 4 | a read |
| `body_size(.., flags + 32)` | running liquid carries this body, 1.6 blocks a second | |

A cart that writes the running number itself gets a cell without a source: it is dry a wave later.

**A hostile cart, as built.** A tick of the running starts no work beyond 200,000 units (1.1 ms on the handheld); what it used beyond 100,000 is taken from the cart's next tick, at most a tenth of it. A full list is sorted once
and then only marks pieces; the changed cells of a piece that comes in are looked at in portions; a piece that goes out does no looking at all. Worst ticks [H]: many boxes 2.5 ms, thousands of single cells 2.6, slag and
water mixed 2.7, sixty-four hollows of 961 cells filled in one tick 7.4 (seconds, before the layers were cut into portions). Ponds are put off by a busy tick three turns at most, and what was missed is made up for.
`vox_flow` refuses what would make a liquid out of itself: a product that is a source or runs, a block with two parts. The liquids belong to their world: after `vox_new` or `vox_endless` nothing runs until the cart says so
again. Files: format 3 is checked as formats 1 and 2 are (a state may be any byte: the rule looks at it and repairs it).

**The lists a word must be entered in** (8 places) are named in `plan_LONG_LAND.md` 7. Done here: `native_is_overridable`, the two counts in the tests. As built: all of them.

---

## 6. The game

**Blocks:** 125 RUNNING WATER, 126 RUNNING SLAG (127 is the cart in the satchel since `ll-track`). Neither can be dug, placed or carried; a pick goes through them as through water. Every `== B_WATER` in the game means one of three things and becomes one of three
functions: `is_water(v)` (wet, drowns, douses: 25 places), `B_WATER` (a source: ice of the year, reeds, the boat's three blocks of depth), `!is_water(below)` (ground to stand on: creatures, Wicks, things that fall). The rough
version has done the first in the picture, the pot, the kegs, walls and placing.

| What | Rule | State |
|---|---|---|
| **Digging beside water** | the cell becomes air and the console lets the water in. (`water_beside ? B_WATER : B_AIR` stays for the old worlds) | rough version |
| **Bucket** | USE on water or slag within four blocks takes it, USE again pours it out in front of the face one points at. Two more things in the satchel (BUCKET OF WATER, BUCKET OF SLAG); until wave 4 has numbers for them the content is one word in the save's section FLOW, and the label at the hand names it. X or the button that places; the look goes on through running water to the spring behind it | `fl_use_bucket`, content in a global |
| **What running water pushes** | player, creatures, Wicks, dropped things (flag 32). The boat takes a tenth of its push as drift, so one steers against a current and can let oneself be carried down a canal (as built: 1.2 blocks a second the way the water runs) | done |
| **What it puts out** | the pot in the hands by the old rule (chest deep, or no bank near); a pot set down, a blaze, a rushlight, a lit hearth beside or under it. A cairn's fire never (a tower's bowl is the goal; losing it to a neighbour's ditch would be hateful) | done, looked at only in part |
| **What it washes away** | crosses: reeds, crops, sprouts, the set-down pot. They lie as heaps where they stood. Lamps hold, as do doors: a closed door is a wall to water, an open one is a wall too (the console lets liquid only into air and plants) | done |
| **Slag** | an ember a second and a shove back for who stands in or on it; lights leaves, reeds, thatch and kegs beside each cell it comes to; light 12; clinker where it meets water, with steam (three puffs, 90 ticks) and a hiss; it crackles where it comes to, within 14 blocks, and throws back three blocks | done |
| **A keg at a bank, a dug channel, a cave under a river** | nothing to add | looked at |
| **What a creature thinks of it** | paths: running water is no ground (`vox_path` must take a liquid by its height: under two eighths one walks through). Rimers do not cross running water: a moat is a wall against them, and the first reason to dig one | slag: done (nothing that walks steps into it); water: to build |

**The towers of the Fens.** The pool can be let out: a shaft or a ditch to anything lower. Cost for the ways to the bowl, from the shore, blocks at hand [W, from the tool table and the pool's 7 blocks]: causeway about 15 s; swim
and dry off at a fire there about 45 s; the boat 0 if one came in it; draining: 25 to 45 blocks of ditch or two kegs, and 86 s of waiting. **So draining is never the cheapest and the balance rule** (no answer under half of the
second best) **is kept only if it gives something the others do not:** the dry bed holds clay and what fell in. Proposal: 8 CLAY and one old thing by `flow_next`-free count of emptied sources, given once a pool.

**The towers of the Cinderlands.** The land stands there with slag that has never been touched: rings at the bowl's height, one block outside the tower's head. The first block somebody digs or puts beside them sets it going, and it runs
down the tower. That is right and must be looked at with the owner: clinker by a bucket on the ring first is the careful way. "Lead the slag into the bowl" is a bucket of slag poured on it: a source is taken from the ring.
(As built, 2027-01-01: the slag chokes a flame, so one of three answers is needed, and the block one puts down to get there is what sets the slag going. A bot plays all three: `plan_LONG_LAND.md` 5.2b.)

**A house flooded by mistake.** Shut the leak: a cellar of 7 x 7 x 5 is dry 14 seconds later, by itself. What cannot be found can be dammed: every block put into the water shortens it. Nothing the water did destroys a block of a
house. A bucket poured out by mistake is taken up again where it was poured: the source is the one cell that does not move (its surface is still while all others run).

**The three old worlds** keep their water: `vox_flow` is called for the Long Land only. Afterwards they can have it with the same call after `vox_base()`; the core runs in bounded worlds (the test's first half), the packed form of
their saves keeps the numbers but not the states, so a brook runs in anew when a world is loaded. To be looked at then: the wide island's sluice (its pool is drained by the game), ice by the calendar, the digging rule above.

**How one learns it without a word** (the rule of the land is frozen: what is new here the game sets by `vox_set` when one comes near for the first time, or it waits for rule 2). The first river has a bank where one digs loam for the bridge anyway: the hole fills before one's feet. The hut on the way north stands beside a dry ditch that ends one block short of the
brook. A Kettle's terrace pool runs down the steps when its rim is broken. The bucket's picture shows what it holds. In the Cinderlands a tongue of black clinker lies where a pool once met slag.

---

## 7. Budgets

| | Limit | Measured |
|---|---|---|
| looks a tick | 256 cells, 3 that a liquid with light comes to or leaves | most at once: 306 on the list (nine streams down a hill) |
| cells measured a tick, for ways and hollows together | 1,536; a wave that needs more goes on in the next tick | a keg 721 in all, nine streams 15,544 in 81 waves |
| a tick that works, mean / worst [H] | 1.0 / 5.0 ms | in the game: a keg every six seconds at one bank 1.6 / 6.6 (the fourth, with three bays near it that are all looked at again: **over the limit**, day 1), the hill 0.73 / 2.2, the Fens' pool 1.9 / 7.6. By itself: a keg 0.43 / 1.7, three 0.48 / 0.8, a bucket on open ground 1.1 / 3.5 |
| the tick after a blast (the looks that follow it) [H] | 3 ms | keg 1.7 |
| light | in the above | water next to nothing (0.1 ms a keg). **Slag is the dear one: a lamp a cell, 0.6 ms each**; nine streams at once were 5.4 ms a tick on average, 9.9 at worst; with at most three cells a tick 1.1 and 3.0, a tower of the Cinderlands with slag down three sides 0.7 and 2.5, both at 60 pictures a second |
| sent to the chip, mean / most a tick [PC] | 32 / 256 KB | keg 4 / 71, three kegs 4 / 156, nine streams 18 / 246 |
| the picture [H] | 59.5 a second, no second under 57 | keg 60.7, hill 60.4, Cinderlands 60.7, no second under 59. The Fens' pool, off, on, off in turn: 59.2, 60.3, 59.6. **That view is at the edge without any of this:** one run of 110 s stood at 58 to 59 with nothing running, and the first layer that went cost it one second at 55 |
| text of `land` | + 3,000 bytes | + 2,414 |
| units | not the cart's | keg: about 1,500 a wave |

The dearest tick of the keg tour is 10.3 ms in all (blast, light, loot, looks), of the hill 4.8.

---

## 8. Tests and controls

`vox_flow_test` (in the tree): a plain model of section 3 works the settled state out from nothing by sweeping all cells until nothing changes; the engine comes from wherever it was. Random holes, walls, balls, buckets and dams,
a third of them in the middle of a flood. After every settling each cell equal: block, value, full; and the light equal to a relight.

| Part | Checked |
|---|---|
| bounded worlds: reach 7 with hollows of 512, 40 and none, reach 3 | 2,200 settled states a run |
| endless: over borders of pieces and regions, the player goes away and comes back, the console is switched off in the middle, water that waits at the edge of the land | 350 states a run; what is stored is the player's own cells, the wet ones, the washed ones, nothing else |
| far-off changes: a hole four steps from a source; a dam where no water has come; a hollow that grows at its foot; one dug wider at its foot and at its rim at once | |
| ponds: 300 cells run out in 2,246 ticks, a river gives for ever, a pond nobody touched is not written | |

**Controls** (`--knob N`): a list of 200 cells must not be noticed, and is not. What runs near a change not looked at again: noticed. What was known of the hollows kept over a change: noticed. A piece that comes in changes nothing
beside it: noticed.
Land that is not here taken for a wall: noticed. The state not stored: not noticed, by design (it comes back from the sources).

**What the test found late**, each once in 600 to 20,000 states, so it must stay long and take other seeds every night. Five were a look that was missing: a full hollow under a filling one that nobody asked again; a rising
layer that lost its feed; land that came in beside running water; a hollow that grew past its limit at its foot while its top stayed full; two layers that waited for the same lower one, of which only one was asked again.
Twice it was the rule itself, with two settled states (section 10). Eighteen
seeds of 40 worlds a part have passed since, 47,019 states in all, twelve of the seeds never used while building.

**To build:** `shader_core_vox_test` and `shader_gl_test`: 200 random cameras over a brook, a fall, a rising hollow, the eye in its own shallow cell, chip against processor; `vox_flow_test` for two liquids at once (the outcome
hangs on time there, so: no slag beside water anywhere, no source of water lost, each clinker told once); a cart in node that floods for an hour; `cairnlight_flow_test`: bucket, pot, blaze, crops, the cellar dry again, a save in the
middle of a flood; region files of format 3 in the fuzz; the web host's picture.

---

## 9. The order of building

| Day | What | Done when |
|---|---|---|
| 1 | **The core for good.** `console_vox_flow.cpp` read through and split (rule, hollows, pieces); what runs near a change looked at again in smaller portions (now up to 6.6 and 7.6 ms in one tick); slag's light only once a wave; the format 3 fuzz; the COST line | tests of 8, worst tick under 3 ms [H] |
| 2 | **The words:** the eight lists, the guide with a small cart ("a spring on a hill"), misuse lines, `vox_path` by height; the tests of pack and unpack for bounded worlds (looks after `vox_unpack`) | the lists' tests; a bot walks through a brook and round a river |
| 3 | **The picture:** chip against processor tests, the web module and its host looked at, joined with `ll-glass`, the pins renewed on purpose; land16 and the three tours, old and new in turn | no change in any picture without running liquid; section 7 holds |
| 4 | **The game, water:** every `B_WATER` in its right form, the bucket as two things, push for the boat, what is doused and washed, sounds of a brook and a fall (one voice, by the nearest running cell within ten blocks) | `cairnlight_flow_test`, water half |
| 5 (built) | **The game, slag** (first day of `ll-slag`): burns, lights, clinker, steam, the Cinderlands' tower played, the balance test for the three fires of wave 3 | a bot opens every tower in each of its ways |
| 6 | **The land as a teacher:** what section 6 says without words, the Fens' bed, tours in the final program; the old worlds if the owner wants them | the owner has played it |

---

## 10. Tried and dropped

| What | Why not |
|---|---|
| A hollow is closed when its floor holds, and a full layer under it counts as floor | two settled states: a wide layer over a deep hole far from the inlet holds itself up once it has been full. Found by the test after 5,600 states. Now only blocks and sources close a hollow |
| The nearest place to fall that is not full yet | water turns from the hole it has just filled to the next one, the first runs dry, and so on for ever |
| All places to fall up to the nearest that is not full | two states again: the full hole opens a second way, over which water comes round and holds it full (after 6,900 states). Now only blocks and sources say where water goes |
| Water counts as fed only while it touches a source | the deep part of a wide basin never fills |
| Levels 8 to 1 only | a ditch would end after seven blocks; the finer count (64) costs nothing |
| Two sources make a third | doubles sources; a flooded cellar would stay flooded; and beside an inner corner of a river an open floor fills without end |
| The still water of a hollow becomes sources when it is full | the same |
| Slag and water through one list | the periods differ; each has its own, on one clock |
| Water open to the light | every arrival would change the light behind it less, but its byte would then be the light's and the state would need a plane of its own; and still water is closed |
| A pond that loses four cells every 30 ticks | each time all that runs near it is looked at again: 26 ms of computing a second at the Fens' pool, 9.9 in one tick [H]. A layer at a time: 4 and 7.6 |
| Working out what exactly a change can reach (rings round it, hollows beside it, full layers over it) | right in the end, but three rules of its own, each with a hole the test found; looking at all that runs near by is one rule and not dearer |

## 11. Traps

1. **What a column's row says is for one y.** A row that is behind shows whole blocks for a picture or two; never holes.
2. `heights_reset` clears the rows, too: `flow_draw_all` puts the columns on the list again. A fresh texture holds 0, 0, 255, 0, and that must mean "nothing".
3. Water over a drop gives nothing sideways. A source that hangs in the air falls; it does not spread.
4. A change of the rule for one cell (`cost`, `rests`) needs the same change in the test's model. If a change can matter farther than 48 blocks then, `mark_near` must reach farther.
5. Nothing may hang on the order of a hash table: what is written and told goes through sorted lists (`std::map` in `hollows`), else the browser and the handheld tell the cart different things.
6. The land's own unsettled liquid (the rings of slag at the Cinderlands' towers) stays still only until something changes beside it. A piece that is looked through must not set it going: ask `win_cell_edited`.
7. `g_ground` must be raised by everything that writes a block: what is known of hollows and ways is kept from wave to wave.
8. The binary a test runs with and the carts it runs must be of one age: a cart with a new word does not load in an older program, and says only `rc=-1`.

---

## 12. Questions only the owner can answer

| | Question | Default |
|---|---|---|
| 1 | May a hole beside a river become a bay that stays, filled in seconds? (The other way: water falls in and only wets the floor.) | yes, it fills |
| 2 | Small ponds run dry when somebody opens them, rivers and lakes never. Where is the line? | 1,200 cells: every pool round a tower and on a terrace, no river |
| 3 | A ditch one block wide leads water some 50 blocks; on open ground it stays at seven. Right for you, or should water always end after seven? | 50 in a ditch |
| 4 | Slag that was never touched starts to run when one digs beside it: at the Cinderlands' towers it comes down the wall. Danger one learns, or too much? | it runs |
| 5 | Shall the three old worlds get running water after this is proven? Their towns were built without it. | no; only what is dug new, in the Long Land |
| 6 | Lamps stand in running water. Shall it put them out? | they hold; only naked flames go out |
