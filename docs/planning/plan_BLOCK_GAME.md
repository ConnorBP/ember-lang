# plan_BLOCK_GAME: CAIRNLIGHT, a first-person block-building survival game for Ember Pocket

**Status:** plan, 2026-12-22. Branch `feat/block-game` (worktree `ember-lang-blockgame`), from `feat/console-analog-sticks`
(17f2c05). Line references are to that commit. Nothing here is built yet.

**What the user decided:**

- 3D first person.
- "Utilize the additional joysticks on our device for this one."
- The renderer: "B: 160x72 at 60 fps", picked from measurements on their ANS13 (RK3326).
- "get fucking cracking". So the first thing built is a small game they can play, not the whole design.

**What the user has complained about in our other games:** unclear goals, no sign of what is next, sparse and monotonous
rooms, puzzles that are not real decisions. Section 2.2 and the slice's gates (section 3.6) turn each of these into a check.

**Contents:** 0 Summary. 1 The renderer (console API). 2 The game. 3 The first playable slice. 4 Stages. 5 Tests and
controls. 6 Budgets. 7 Risks. 8 User decisions. 9 Evidence.

---

## 0. Summary

| Topic | Choice |
|---|---|
| Working name | **CAIRNLIGHT** (cart id `cairnlight`). Alternatives: STOKEHOLD, LONGDUSK |
| Premise | The sun is failing over an ash-grey island. Four old fire-towers (cairns) are cold. You mine, build and craft to relight them, and the nights between are cold and not empty |
| World | One finite island, 128 x 48 x 128 blocks, generated from a seed, one byte a block, **held by the console core, not by the cart** |
| Renderer | 16 new natives, `vox_*` (91 to 106). 160x72 rays, each drawn as two rows, view distance 16. 8x8 block textures, automatic shading by face, cover, night and lantern, and a far layer of hill silhouettes |
| Controls | Left stick moves, right stick looks, R2 mines, L2 places, A jumps. Mouse and keyboard on the web. The D-pad, A, B and SELECT alone can finish the game |
| First slice | One hand-checked island, eleven blocks, no enemies, no crafting, **no saving**. A six-step goal: climb the cold cairn with your own steps, bring an emberstone out of the cave across the water, light it |
| Saving | A built world does not fit in today's save slots (64 numbers, 256 bytes). The console's save system must grow: one 128 KB block of bytes per cart (section 2.9). It is built after the slice |
| ANS13 budget | Whole tick p50 at most 8.0 ms, p99 at most 12.0 ms |

**The order:** merge what this branch depends on, build the renderer natives and measure them on the device, build the
slice, **stop until the user has played it**. The save system may be built while they play.

### 0.1 What this plan depends on

1. `feat/console-analog-sticks` (this branch's base): `stick(n, axis)` and buttons 8 to 13. Not merged yet. Its ANS13
   deadzone check is still open.
2. `feat/console-jit-default` (not in this base). It brings three things the game needs: carts on the JIT by default on
   native builds, the `EMBER_POCKET_PERF` timing lines, and the budget check right after a native returns. Without the
   last one, a `vox_draw` that uses up the budget traps at a different line on the JIT than on the interpreter (1.9).

---

## 1. The renderer as a permanent console API

### 1.1 What the spike settled, and what changes

The spike (`feat/block-game-spike`, `docs/planning/block_spike/RESULTS.md` there) proved that cart code cannot draw the
view (2.5 to 12 fps) and that a native raycaster can. Its C++ was marked not for merge. The ideas are kept and the code is
written again, with these changes:

| Spike | Permanent API | Why |
|---|---|---|
| The cart owns the world and passes `g_vox[..]` | The core owns the world | The slice costs size / 8 units each time: 16,384 for the spike's world, 98,304 for this one. It would also use 768 KB of the cart's 1 MB of globals |
| Three resolutions and a half-frame mode | 160x72, drawn as double rows. Nothing else | The user picked it. One mode is one set of tests |
| View distance counted in cell crossings | A true distance in blocks | The spike's limit was 24 blocks straight ahead and about 14 on a diagonal, so the fog edge moved as you turned |
| Three flat colours a block | Two 8x8 textures a block and automatic shading | Flat faces of one material merge into a blob (spike sheet `sheet_edges.png`) |
| Fog is the sky colour, so a hilltop shows nothing | Fog plus a far layer of hill silhouettes | See 1.8 and panels 3 and 4 of the look sheet |
| 1,024 steps in a full turn | 4,096 | One old step moves the picture 0.7 pixels, so a slow turn would move unevenly. As a quarter wave, the finer table is no bigger |

**The look sheet:** `docs/planning/block_game/look_prototype.png`, from a planning probe (`kernel_probe.cpp` beside it).
It is a rough island, not the game's art, but the pixels come from the planned kernel in the console's 16 colours.

**Three findings from the probe that shaped this design:**

- See-through water made by skipping every second pixel looks like noise. **Water is opaque from outside.**
- A texture whose main colour is within two shade steps of VOID turns solid black in shade. **Rule: a block's main colour
  is one of 2 to 7 or 10 to 15.** EMBER (9) is allowed for loam only, and CINDER (8) only for specks.
- An early exit above the world's highest block saved nothing. It is not in the design.

### 1.2 The natives

All follow the house rule: `i64` arguments (at most four), or one `u8[]` plus at most one `i64`; they return `i64` or
nothing. Every shape below is already supported by `call_native_typed` and `validate_native_shapes`.

**Units.** Positions and sizes are in 1/256 block. Angles are 4,096 to a full turn. Yaw 0 looks along +z and 1,024 along
+x. Positive pitch looks up. `y` is up.

**A cell** is one number, `x | y << 8 | z << 16`, each part 0 to 255. `vox_pick` returns it and `vox_box`, `vox_ball` and
`vox_mark` take it.

| # | Native | What it does |
|---|---|---|
| 91 | `vox_new(sx: i64, sy: i64, sz: i64) -> i64` | Makes an empty world and drops the old one. Returns the number of cells, or 0 if the size is refused (1.3) |
| 92 | `vox_get(x: i64, y: i64, z: i64) -> i64` | The block at a cell, 0 for air. Above the world is 0. Beside or below it is -1, so a cart can treat the edge as solid |
| 93 | `vox_set(x: i64, y: i64, z: i64, id: i64) -> i64` | Puts block `id` (0 to 63) and returns the old one, or -1 if nothing was written |
| 94 | `vox_box(a: i64, b: i64, id: i64, over: i64) -> i64` | Fills the box between cells `a` and `b`, both included. `over` -1 fills everything; 0 to 63 replaces only that block. Returns the cells changed |
| 95 | `vox_ball(c: i64, r: i64, id: i64, over: i64) -> i64` | The same for a ball around cell `c`, radius `r` in quarter blocks (0 to 64), clipped to the world |
| 96 | `vox_tex(art: u8[], t: i64) -> i64` | Texture `t` (0 to 95): exactly 8x8, in the `sprite()` text format. `.` is a hole. Returns 1, or 0 with one log line |
| 97 | `vox_block(id: i64, side: i64, top: i64, flags: i64)` | How block `id` (1 to 63) looks: the texture of its four sides, the texture of its top, and flags (below). The bottom uses the side texture |
| 98 | `vox_cam(x: i64, y: i64, z: i64)` | The eye. Clamped to the inside of the world |
| 99 | `vox_look(yaw: i64, pitch: i64, dist: i64, flags: i64)` | Where it looks. Pitch clamps to -1,000 to 1,000, distance to 4 to 32 blocks. Flag 1 turns on the far layer |
| 100 | `vox_sky(high: i64, low: i64, night: i64, lamp: i64)` | Sky colour overhead, colour at the horizon (also the fog), darkness 0 to 3, and the radius of the light you carry |
| 101 | `vox_mark(cell: i64, crack: i64, c: i64)` | Outlines one cell in colour `c` and draws cracks at stage 0 to 8. A cell of -1 clears it |
| 102 | `vox_draw() -> i64` | Draws the view over the whole screen. Returns 1, or 0 when there is no world |
| 103 | `vox_pick(reach: i64) -> i64` | What the crosshair points at within `reach`: `cell + (face << 24)`, or -1. Faces: 0 -x, 1 +x, 2 bottom, 3 top, 4 -z, 5 +z |
| 104 | `vox_at(x: i64, y: i64, z: i64)` | Where the next `vox_spr` stands (the middle of its feet) |
| 105 | `vox_spr(id: i64, w: i64, h: i64, flags: i64) -> i64` | An upright picture in the world, hidden by nearer blocks. Returns the screen pixels drawn, 0 when hidden (1.6) |
| 106 | `vox_icon(id: i64, x: i64, y: i64, flags: i64)` | Block `id` as an 8x8 icon at screen x, y. Flag 1 draws it 16x16. For the hotbar |

**`vox_block` flags:**

| Bits | Meaning |
|---|---|
| 1 | Liquid. Opaque from outside, invisible while the eye is inside a liquid. `vox_pick` passes through it |
| 2 | Glowing. Never shaded, and lit at level 100 when the cart uses `light()` |
| 4 | Holes. A ray passes through `.` pixels (leaves, glass, grates). Without this flag `.` draws as the texture's main colour |
| 8 | Not a target. `vox_pick` passes through it |
| 16 to 128 | How far the block lights its surroundings, 0 to 15. **Reserved:** stored now, takes effect in Stage 5 |

**A frame, in the order a cart calls it:**

```
vox_cam(x >> 4, eye_y >> 4, z >> 4);     // the cart keeps finer positions than the renderer needs
vox_look(yaw, pitch, 16, 1);
let hit: i64 = vox_pick(5 * 256);        // this frame's camera, so the outline never lags
vox_mark(hit < 0 ? -1 : hit & 0xffffff, crack, 7);
vox_sky(6, 7, night, 6 * 256);
vox_draw();
vox_at(ix, iy, iz); vox_spr(3, 128, 128, 0);   // creatures and dropped items
draw_hud();                              // the ordinary natives, at the full 160x144
```

### 1.3 World storage and limits

- The core allocates in `vox_new` and frees in `device_reset`. A cart that never calls `vox_new` pays nothing.
- **Limits:** `sx` and `sz` 16 to 256, `sy` 16 to 64, and at most 1,048,576 cells. Anything else is refused: one log line,
  returns 0, and the old world stays.
- **Layout:** `(x * sz + z) * sy + y`, one byte a cell. A column is contiguous, which suits generation and the height map.
  Block ids use 0 to 63; the top two bits are reserved and always 0.
- **Beside the cells** the core keeps one byte per column: the height of its highest block that is not liquid. `vox_set`,
  `vox_box` and `vox_ball` keep it current. It drives cover shading and the far layer.
- **Memory** for 128 x 48 x 128: 786,432 bytes of cells and 16,384 of heights. The save stage adds a 98,304-byte changed
  map, and the light stage 393,216 bytes. The web heap starts at 32 MB and can grow.

### 1.4 The kernel

One ray a pixel over 160x72, integer arithmetic only, stepping from cell to cell. The probe compared a plain version with
the version below over 1,440 camera poses on two world sizes: **0 of 33,177,600 pixels differed each time**.

1. **Once per draw:** the view axes from the sine table, the eye's cell index, and the index strides `sz * sy` and `sy`.
2. **Per pixel, from a table built once:** the length of its ray, from an integer square root. It turns "16 blocks" into a
   limit on the ray's parameter, so the distance is round at no cost per ray.
3. **Per ray, one limit:** the smallest of the view distance and the points where the ray leaves the world on each axis.
   The loop then needs no bounds test. This took the probe's full kernel from 0.412 to 0.314 ms on the host.
4. **The loop:** advance the nearest axis, stop if past the limit, move the index by a stride, load one byte, repeat while
   it is 0.
5. **On a hit:** block flags, texture (within 8 blocks; past that the texture's most common colour, which stops distant
   textures from shimmering), shade, mark, fog.
6. **Output:** two framebuffer rows through `pal()`, and one 16-bit distance along the view for `vox_spr`.

**Shade.** One fixed table darkens a colour along its own ramp: 7 to 0 through the greys, 14 to 8 to 0 through the fires,
and TIDE to STEEL. The level is the sum of:

- the face: top and x sides 0, z sides 1, bottom 2;
- cover: 1 if the air in front of the face is below its column's highest block. This one lookup makes caves dark and puts
  shade under trees and roofs;
- `night`, 0 to 3, cancelled inside the `lamp` radius and reduced by one up to 1.5 times that radius.

**Fog.** The last quarter of the distance goes to the horizon colour in a checker, then fully.

**Sky.** Two colours with a checkered band between them, by the ray's true height above the horizon.

### 1.5 The HUD and the other natives

`vox_draw` fills all 160x144 pixels. The cart then draws its HUD with `rect`, `text`, `spr` and `vox_icon` at full
resolution. `vox_draw` follows `pal()` and the light plane, and ignores `camera()` and `zmode()`. It does not write the
`zmode` depth buffer. All of this goes in the guide.

### 1.6 Creatures, dropped items and signs: `vox_spr`

- `id` 0 to 63 is a sprite from the ordinary bank. 64 to 159 is block texture `id - 64`, so a dropped block needs no art.
- `w` and `h` are its size in the world. It always faces the camera and is tested against the distance of every pixel.
- It is shaded like a block standing there: night, cover and lantern.
- Flags: 1 mirrors it, 2 draws it at full brightness, and 4 draws it only where the view shows sky or far layer. Flag 4 is
  for the sun, the moon, and the light and smoke above a cairn, which must be visible beyond the view distance.
- Calls after `vox_draw` in the same tick only. Before it they draw nothing and return 0.
- Sprites do not hide each other by distance: the cart draws far ones first. With at most 16 on screen that is a short sort.

### 1.7 Picking

`vox_pick` steps the exact centre ray with the same rules as `vox_draw`. Placing uses the face: the new block goes in the
cell on that side. Whether the player's own body is in the way is the cart's check.

### 1.8 The far layer

At distance 16 a hilltop shows only fog (panel 4 of the look sheet). With flag 1, the core walks the column heights along
169 directions from the view distance out to 56 blocks, takes the steepest in each, and fills sky pixels below that line
with the `high` sky colour (panel 3). It costs about 3,200 height lookups a frame, about 2% on the host. It is
off when the pitch is steeper than 600 of 1,024, where the line would bend. Trees and towers count, so a tall cairn shows on the
horizon.

### 1.9 Cost in units, bad arguments, traps

**The charge for `vox_draw`: `(pixels >> 4) + rays + (steps >> 1)`**, plus one unit per two height lookups. The spike used
`(pixels >> 4) + (steps >> 2)`, and its review found that marginal. The rule is that a native may not take longer per unit
than cart code does, which is about 22 ns a unit on wasm.

| Charge | Units at 160x72, d16 (spike data) | wasm ns a unit, quiet | wasm ns a unit, loaded | Verdict |
|---|---|---|---|---|
| spike: steps >> 2 | 45,000 | 13.3 | about 22 | no margin |
| **steps >> 1 plus one a ray** | **100,000 mean, about 153,000 p99** | **about 6** | **about 10** | about twice the margin |

- On the ANS13 this is about 60 ns a unit against 2.7 to 11 for cart code. So a cart that spent its whole budget on
  drawing would take about 60 ms and then trap: slow but bounded. A normal cart draws once.
- Stage 1 repeats the calibration with the finished kernel, with the native isolated as in RESULTS.md section 7. If the
  loaded figure is over 15 ns a unit, the step term becomes `steps` with no shift.

| Native | Charge |
|---|---|
| `vox_get`, `vox_cam`, `vox_look`, `vox_sky`, `vox_mark`, `vox_at`, `vox_block` | 1 |
| `vox_set` | 1 + column cells rescanned >> 3 |
| `vox_box`, `vox_ball` | 1 + columns + (cells visited >> 4) |
| `vox_new` | cells >> 6 (12,288 for this world) |
| `vox_tex` | bytes >> 3 |
| `vox_pick` | 1 + steps |
| `vox_spr`, `vox_icon` | pixels visited >> 4, plus 1 per column |

**Bad arguments never trap.** Numbers clamp where the table says so. A bad id, cell or texture does nothing and returns its
"nothing" value. A block with no texture draws in MIST, so a mistake is visible. The first misuse of each native writes one
log line and later ones are silent, so a loop cannot fill the log.

**The only trap is the budget**, as for every native: `budget exceeded (work charged by native 'vox_draw')`, at the same
line on every backend once `feat/console-jit-default` is in.

### 1.10 The same picture everywhere

- Integers only. The sine table is a checked-in quarter wave (1,025 values) with a generator and a `--check` mode. The
  ray-length table uses an integer square root, not the probe's `sqrt`.
- No shift of a negative value outside one helper, which the tests cover on every platform.
- x64 and ARM64 (interpreter and JIT), wasm and wasm2js must match in framebuffer hash, world hash and units on every tick.
- `console_run` prints `vox_fnv=` when a world exists, so a world that differs is caught even when the view does not show it.

### 1.11 Hot reload, reset and saves

| Event | World, textures, block looks, camera |
|---|---|
| Hot swap while editing | Kept, like sprites. `@on_reload` registers textures and blocks again, so edited art shows at once. `vox_new` belongs in `@entry` only: calling it on reload would erase the world. The guide says so |
| Reset, cold start, cart switch | Freed |
| Saves | The renderer saves nothing. Section 2.9 adds what a cart needs to save a world |

### 1.12 Where the code goes

New files: `console/core/console_vox.cpp`, `console_vox.hpp`, `console_vox_sin.inc`. Its own file, because
`console_device.cpp` is already 1,195 lines. Registered in `register_console_natives`. The renderer adds no `ec_*` export.

**The pins to move, all in Stage 1** (the list `stick` needed, from plan_CONSOLE_STICKS section 8):

- `CMakeLists.txt`, `console_internal.hpp` (the count of natives), and `kConsole[90]` in `console_headless_test.cpp`.
- `web/console/editor.js`, `ide_lex.js`, the guide's new "Blocks" section, and `ide_docs_data.js` regenerated (286,680
  bytes today against a cap of 327,680).
- `docs_ui_test.cjs`, plan_RETRO_CONSOLE 2.5, and both `EMBER_NATIVES` lists (`tools/market/ai_reviewer.cjs`,
  `functions/api/v1/[[route]].js`).
- Both web modules and `console/web_module_inputs.txt`.
- The runtime version stays 1.2.0 until a Market cart uses a new native, by the same rule as `stick`.

---

## 2. The game

### 2.1 Name, setting and tone

**CAIRNLIGHT.** A cairn is a stack of stones that marks a way; here it is a tower with a fire bowl on top. The name says
what you do: stack stone, carry light. Alternatives: **STOKEHOLD** (the place where a ship's fires are fed) and
**LONGDUSK**. None has been checked against stores or trademarks. That must happen before a Market release.

The sun over the island is guttering. The people who kept the cairns are gone, and what they left is worth finding:
half-walls, a jetty, a store of bricks. You wake at the foot of a cold cairn with an empty satchel. It is a quiet game about
making a cold place warm, in the same world of embers as Last Ember and Homefire.

**Originality (binding).** Our own name, world, blocks, creatures, recipes, screens and music. Nothing borrows another
game's name, invented block names, creatures, textures, look or sounds, in the cart, the docs or the commits. Crafting is a
plain list, there is no hunger bar, and the palette is blue-grey ground, red earth and flame-coloured trees.

### 2.2 The player always knows what is next

| Complaint | The answer | How it is checked |
|---|---|---|
| Unclear goals | One goal line is always on screen, as an order with a count: `TAKE LOAM 3/8` | A test walks every state of the goal chain and fails on an empty line |
| No sign of what is next | A marker at the screen edge points to the goal with its distance. SELECT opens the **Ledger**: done, now, next | The marker is checked against the goal's position from 100 random places |
| What can I do? | A prompt by the crosshair names the action and the button you are really using (`R2 MINE`, `L2 PLACE`), until you have done it three times | A bot checks each prompt appears, and stops |
| Sparse, monotonous places | Authored places are stamped onto the generated land. On every route the game sends you along, the next place is at most 14 blocks away, inside the view distance | A test measures the gap along each route |
| Puzzles that are not decisions | Each cairn is an open problem with at least two solutions that cost different things (2.7) | One bot per solution must succeed |

### 2.3 Blocks

Every block is a full cube. Sixteen colours have no green and no brown, so the island does not pretend to: that is where
the look comes from.

| Block | Look (main colour, specks) | Where | Use |
|---|---|---|---|
| **Turf** | FOG with STEEL and MIST; red earth shows on its sides | the ground | drops loam |
| **Loam** | EMBER with FLAME and CINDER | under turf | quick to dig, weak walls |
| **Slate** | SLATE with STEEL and DUSK | hills, underground | strong walls |
| **Shoresand** | GLOW with AMBER | beaches | falls when unsupported (Stage 6); melts to glass |
| **Water** | TIDE with MIST | sea, lakes | slows you, chills you |
| **Cinderwood** | STEEL bark with EMBER cracks, AMBER rings | trees | boards, tools |
| **Emberleaf** | FLAME with BLAZE, with holes | trees | kindling |
| **Emberstone** | SLATE with glowing AMBER and SPARK | caves | the island's fuel |
| **Cairnstone** | MIST with FOG joints | cairns | cannot be broken |
| **Keel** | VOID with NIGHT | the bottom layer | cannot be broken |
| **Cairnfire** | SPARK, glowing | lit bowls | the goal |
| Later: Board, Slate brick, Tinstone, Glass, Rime, Hardwater (ice), Undercrag, Leafmat, Lamp, Hearth, Workstone, Shutter | | | 23 blocks in all, about 40 of the 96 textures |

The slice has the first eleven; the last row comes later. Each texture is checked for main colour (1.1) and by eye on a sheet that shows
every block at five distances, in day, in shade and at night.

### 2.4 The world

- **128 x 48 x 128.** Walking across takes about 30 seconds in a straight line. It is finite and the sea explains the edge:
  past the shelf a current pushes you back. **An endless world is not possible here**: the world must fit in memory and in
  a save.
- Water level 14, ordinary land up to 24, the central peak up to 40. Low relief is deliberate, because the clear view is 16
  blocks.
- **Made in the cart from a seed:** two layers of noise under an island shape, columns filled with `vox_box`, caves carved
  with `vox_ball`, then veins, trees and the authored places.
- **Measured** (`worldgen_units_probe.ember`): 439 units a column, 7.2M for the island. That leaves little of the
  first call's 10M limit for caves and places, so it runs 8 rows a tick at about 450,000 units: 16 ticks, then a few for caves
  and places. The player sees the island being drawn as a map, under half a second on wasm by the 22 ns rate.
- **Regions (Stage 6),** each a quarter of the island with its own ground, light and cairn: the Meadows (south), the
  Drowned Flats (east), the Teeth (north), the Rime Shelf (west), and the peak in the middle.
- **Water stays where it is.** A cell you empty next to water, or under it, fills. So you can wall water out and dig a dry
  hole, and nothing has to simulate a flow.

### 2.5 The loop

**Mine, gather, craft, build, survive.** A day is about 8 minutes: 5 of light, half a minute of dusk, 2 of night, half a
minute of dawn. By day you gather, go further and build. Dusk is announced: the music changes, the sky turns and the goal
line says so. At night you are in a lit shelter, or underground, or you took a risk.

**One meter, WARMTH** (10 embers), instead of health plus hunger. You lose it in the open at night, in water, and to
creatures. You regain it near a fire, and slowly under a roof with a lamp. It gives one question all the time: **is this
worth the heat?** Emberstone is what makes it a decision, because the same stone feeds lamps, better tools and the cairns.

**At zero your ember goes out.** You wake at dawn by the last fire you lit. Your satchel lies where you fell, marked on the
Ledger. Nothing you built is lost, and the game does not end.

**Crafting** is one list at a Workstone. Every row shows what you have against what it needs, and what it is for. Rows you
cannot make yet are shown with what is missing, so the list is also a plan. About 14 recipes: three grades of pick, spade,
boards, bricks, glass, lamp, hearth, shutter, warm coat, bedroll, leafmat, kindling, storage chest.

### 2.6 Creatures (Stages 5 and 6)

Few, each asking for a different answer. All are sprites of our own drawing.

| Creature | What it does | What you do about it |
|---|---|---|
| **Tuft**, a round ash-coloured grazer, by day | Flees. Gives down for the coat if you come slowly, nothing if you chase it | Patience against speed |
| **Rimer**, a tall slow figure of frost, at night | Takes warmth by touch. Will not step into lamplight. Cannot climb two blocks | Light, walls or height |
| **Snuffer**, a pale moth | Ignores you, flies to lamps and puts them out | Put lamps behind glass, or accept the loss |
| **Gnawl**, a cave grub | Eats through loam, sand and boards, not slate | Better walls, or bait it away |

At most six are active. Rimers and Snuffers come only at night, and Gnawls live only below ground.

### 2.7 The cairns: the long goals

| Cairn | The problem | At least two answers |
|---|---|---|
| First (Meadows) | The bowl is five blocks up, the fuel is across water | Bridge, swim, or walk round; any stair you like |
| Drowned (Flats) | The bowl is under water | Ring it with a wall and dig the inside dry, or build a shaft down from above |
| Teeth | On a 20-block pillar where gusts push you off open steps | A walled stair outside (much stone) or a tunnel up inside (time, better pick) |
| Rime | Sealed under ice and loose sand, with Snuffers about | From above, shoring the sand, or a long lamp-lit tunnel from the side |
| **Great** (the peak) | Needs all four, and one long night of defence that you can see coming | What you build in the days before |

After the first cairn, the next ones are open in any order. A lit cairn shows as a column of light from anywhere on the
island, so progress is visible and you can find your way by it.

**The end:** the Great Cairn burns, the sun steadies and the sky colours change for good. The island stays yours to build on.
**Long Night** is then offered: endless nights that get harder, with nights survived as the global scoreboard's `main`
board (`lb_*`). The story has no score.

**Deeds** are optional building aims in the Ledger, for example a warm room with a roof, a lamp and a hearth. Each unlocks a
decorative block.

### 2.8 Controls

**The cart works out which layout you use and shows its names in every prompt.** Any stick movement or button 8 to 13 means
STICKS. D-pad bits for 6 ticks with both sticks at 0 mean D-PAD. The fold rule (plan_CONSOLE_STICKS 2.3) makes this safe,
because a folded stick always has a non-zero axis as well. The pause screen can fix it to either.

| Action | ANS13 and gamepads | Keyboard and mouse (web) | D-pad only (touch shell, simple pads) |
|---|---|---|---|
| Walk | left stick | W A S D | up and down |
| Look | right stick | arrows, or the mouse with Mouse look on | left and right turn; SELECT + up or down tilts |
| Mine (hold) | **R2** | F key, or left click | A (hold) |
| Place | **L2** | R, or right click | B |
| Jump, swim up | A | Space or Z | SELECT + A. One-block steps are climbed automatically |
| Careful step: never walk off an edge | B (hold) | X key (hold) | always on while B is held |
| Choose block | L1, R1 | Q, E | SELECT + left or right |
| Use (later) | X | C | A, when pointing at something usable |
| Craft and satchel (later) | Y | V | in the pause menu |
| Ledger | SELECT | Shift | tap SELECT |
| Pause, settings | START | Enter | START |

- **Mine and place are on the triggers** because L1 with R1 within 6 ticks is the native screen-look chord. A chord by
  accident only changes the chosen block.
- SELECT with START leaves the cart on native builds, so nothing is bound to it. The Ledger opens when SELECT is released
  without another button.
- **Look:** full stick turns about 210 degrees a second. The response is part linear, part squared: fine near the centre
  without swallowing one-pixel mouse moves, which arrive as a stick value of 4. Speed and inverted look are in the pause
  menu. Tuned on the device.
- **Mouse look is off by default on the page** and this game is much better with it. A new cart header line,
  `// @cart.input: sticks`, makes the page offer it once when the cart loads. It is a small web change, in Stage 2.

### 2.9 Saving: the console's save system must grow

**What there is:** 64 slots of 32 bits a cart, 256 bytes. That holds settings, the seed, the goal step, the satchel and
where you stand. **It cannot hold what you built.** One changed block needs about 26 bits, so even all 64 slots would
remember about 60 blocks.

**What we store:** the seed and the changes. The island is generated again on loading, then the changes are applied.

- The core keeps one "changed" bit a cell from the moment the cart says the island is finished.
- Changes are written as gaps and runs, about 1 to 4 bytes a block. A wall or a tunnel packs well, single scattered blocks
  do not. In the worst case 128 KB holds about 32,000 changes.
- **The consequence, stated plainly:** the generator is part of the save format. Once saves exist it may never change for an
  old island. A cart update that improves generation gives it a new number, and old islands keep loading through the old code.

**The new console feature (Stage 3): one block of bytes per cart, up to 131,072**, beside the 64 slots, which do not change.
Any cart may use it.

| # | Native | What it does |
|---|---|---|
| 107 | `vox_base()` | From now on, changes are recorded |
| 108 | `vox_pack(dst: u8[]) -> i64` | Writes the changes; returns the bytes used, or minus the bytes needed if `dst` is too small |
| 109 | `vox_unpack(src: u8[]) -> i64` | Applies them. Checks everything first and changes nothing if the data is bad (-1) |
| 110 | `blob_save(data: u8[]) -> i64` | Hands the bytes to the host. Returns the length, or 0 if too big |
| 111 | `blob_load(dst: u8[]) -> i64` | Copies the stored bytes; returns the stored length |
| 112 | `blob_status() -> i64` | 0 nothing yet, 1 being written, 2 written, 3 failed. So the game says SAVED only when it is true |

- **Native:** a new file beside the `.epsav`, with a header and a checksum, written to a temporary name and renamed. It is
  written on its own thread, because a slow card would otherwise stop the game. The `.epsav` format does not change.
- **Web:** its own localStorage key, as text, about 175,000 characters at the limit. Browsers usually allow about 5 MB for
  the whole site, so a full or blocked store reports 3 and the page says so. The save-file export and import must carry it,
  so the 64 KB limit in `saves.js` rises.
- **When:** every 60 seconds if something changed, and at every fire lit, goal reached and pause. So leaving through the
  menu chord loses at most a minute.
- **When it is full:** a warning at 80%. At 100% the game refuses to change untouched blocks and says why. Putting ground
  back as it was frees space.

### 2.10 Music and sound

- Our own tunes in the music kit: a sparse day tune, a dusk cue, a low night tune, a cave tune, a cairn-lighting piece and
  the ending. `music_section` moves between them on the bar, so night falls in time with the music.
- Mining, footsteps and landing sound different on earth, stone, wood and sand. That is information as well as texture:
  hollow ground sounds hollow.
- Each creature is heard before it is seen.

---

## 3. The first playable slice

**One sentence:** wake at a cold tower, learn to dig and stack by climbing it, fetch an emberstone from a cave across the
water, and light it.

### 3.1 What is in it

| Asked for | In the slice |
|---|---|
| Walk, jump, look with both sticks | Yes, with keyboard, mouse and D-pad layouts. Swimming is slow, with no other penalty |
| Collide | A body 0.6 wide and 1.7 high, moved one axis at a time against `vox_get` |
| A generated world with hills, water, trees and a cave | The full-size island from one fixed, hand-checked seed, the same for everyone. Eight authored places |
| Mine a block, carry it, place it | Cracks show progress. The block pops out as a small item, flies to you and lands in the hotbar |
| A hotbar | 8 slots with an icon and a count, up to 50 a slot |
| A visible first goal | The six steps of 3.2, with the goal line, the marker, the prompts and the Ledger |
| Day and night tint | Yes. It is only the arguments of `vox_sky`, a few units a tick. No danger at night |
| Sound | Two tunes (day, underground), and effects for steps, mining, placing, pickup and goals |

### 3.2 The goal

The first frame shows the cairn 10 blocks ahead.

| Step | The line on screen | What it teaches, or asks |
|---|---|---|
| 1 | `REACH THE COLD CAIRN` | Moving and looking |
| 2 | `TAKE LOAM 0/8` | Mining and picking up |
| 3 | `BUILD STEPS UP TO THE BOWL` | Placing. The bowl is five blocks up and jumps reach one. Any stair counts |
| 4 | `THE BOWL IS EMPTY. FOLLOW THE SMOKE` | **A choice.** The cave mouth is in sight across a lake. Bridge it (dry, costs blocks), swim (free, slow, from a low beach only), or walk round (long, past two ruins, one with a cache of slate) |
| 5 | `DIG OUT AN EMBERSTONE` | The dark, your lantern, veins that glow. Three veins, the nearest in plain sight, the richest deepest |
| 6 | `SET IT IN THE BOWL` | The way back is yours to choose |

**The payoff:** the bowl catches, the light climbs, the tune changes, a column of fire stands in the sky and can be seen
from the whole island, and three thin smokes show where the other cairns are. The Ledger reads
`THE FIRST CAIRN BURNS. THREE ARE STILL COLD.` Then the screen says that this is the end of this build and that you can keep
building.

You cannot get stuck: the cairn and the bottom layer cannot be broken, every other block can, and an emberstone placed in
the wrong spot can be dug out again.

### 3.3 The eight places

The cairn and its fallen wall; the beach with a broken jetty; the lake with a small islet; a hollow giant cinderwood; a
roofless hut with twelve slate blocks to take; the smoking cave mouth; the cave's glowing hall, with a shaft of daylight; a
lookout hill with a stone seat, from which both the cairn and the cave's smoke can be seen.

### 3.4 The screen

- Crosshair in the middle, the pointed-at block outlined, the prompt beside it.
- Goal line at the top left; the marker with its distance at the screen edge.
- The hotbar in the bottom 14 rows, drawn over the view.
- **The title screen says `THIS BUILD DOES NOT SAVE`.** So does the pause menu.

### 3.5 Out of scope until the user has played it

**Saving of any kind. Crafting, tools and the Workstone. Warmth, damage and dying. All creatures. Lamps that light their
surroundings. The other three cairns, the regions and the ending. Falling sand. New or random islands. The scoreboard, the
Market release and the bootloader icon art. View distances beyond the one the device run picks. Threads in the renderer.**

If the user does not like moving, looking, mining and placing, nothing in that list would save the game. That is why the
stop is here.

### 3.6 The slice is done when

1. Bots finish the goal in all three layouts, and by all three routes of step 4. The D-pad bot uses bits 0 to 7 only.
2. The tests of section 5 pass, each with its control seen to fail.
3. Section 6's budgets hold on the host and the web, and the main session's ANS13 run confirms the device rows.
4. A reviewer who has not read this plan plays from the title with the scripted harness and screenshots only, and can say at
   every step what to do next.
5. The renders of the eight places, by day, at dusk and at night, are ready for the user to look at.

### 3.7 What we ask the user after playing

1. Do the sticks feel right: speed, the centre, which button does what?
2. Is it smooth on the device?
3. Did you ever not know what to do next? Where?
4. Can you tell the blocks apart, by day and in the cave?
5. Is digging and placing pleasant enough to do for hours?

---

## 4. Stages

Each stage ends with a commit, both web modules rebuilt and stamped if their inputs changed, the scratch copy of the web
gate at rc 0 with no `::error`, and TODO and ROADMAP updated. **The main session does all device runs**; builders do not SSH.

| Stage | Content | Gate |
|---|---|---|
| **0. Base** | Merge or rebase onto `feat/console-analog-sticks` and `feat/console-jit-default`. Bring the spike's plan and RESULTS.md over as documents only | The branch builds; existing goldens unchanged |
| **1. Renderer** | Section 1: the 16 natives, the reference renderer in the tests, the guide, the pins, and a `vox_bench` cart with a fixed flight over a real-sized island | Tests 5.1. The charge calibration. **ANS13 run A** (4.1) |
| **2. The slice** | Section 3, the page's offer of mouse look, the cart in the built-in list | 3.6. Then **stop: the user plays it** |
| **3. Saving** (may run while the user plays) | Section 2.9: the byte block on native and web, the natives 107 to 112, export and import | Tests 5.3. ANS13: a save causes no tick over 16.7 ms |
| **4. Slice, second pass** | What the user said. Saving switched on in the cart | The user again |
| **5. Survive** | Warmth, dusk and night, hearth, lamps that light their surroundings (the reserved flag bits), Workstone and recipes, Tuft and Rimer | The light gate (4.2). A first night can be survived in three ways, one bot each |
| **6. The island** | Four regions, the Drowned, Teeth and Rime cairns, Snuffer and Gnawl, falling sand, Deeds | Two solutions a cairn by bots. Places at most 14 blocks apart on every route |
| **7. The end** | The Great Cairn, the long night, the ending, Long Night with its scoreboard | A complete run by bots; the board follows the scoreboard rules of the other carts |
| **8. Ship** | Icon, bootloader, guide page, Market link, a name search, final goldens, QEMU | The usual cart checklist, and the user's yes |

### 4.1 ANS13 run A

`console_run --backend jit --timing`, three runs each, on the `vox_bench` flight:

- view distances 16, 20 and 24, each with and without the far layer;
- world heights 48 and 64, because a 64-byte column fits a cache line but its strides may clash in the 32 KB cache;
- frame, world and unit hashes equal to the host's.

Then in a window with `EMBER_POCKET_PERF=1`, for the drawing and presenting time. **I found no recorded
measurement of it on this device.**

**The rule for the view distance:** the largest of 16, 20 and 24 whose p99 is at most 10.5 ms. If 16 itself is over, try in
this order: textures within 6 blocks instead of 8, an opaque hotbar so that the bottom rows cast no rays, two threads (4.3),
and last a distance of 14.

### 4.2 The light gate

Lamps need a light value per cell and one more lookup per ray. It is accepted if it adds at most 1.0 ms at p99 on the
device. If not, a lamp stays a bright block with a glow picture drawn by `vox_spr`. The creatures' fear of lamps is a rule
in the cart and works either way.

### 4.3 Threads, only if needed

Rows are independent, so the frame can be split into bands with identical pixels and units. On a quiet host, two bands took
0.64 of the time and three 0.46. **On a loaded host the p99 rose to about 4 ms from under 1**, because a band waits for a
busy core, and EmulationStation holds most of one core on this device. So threads are a measured fallback, not the plan.

---

## 5. Tests and controls

A **control** is a one-line change that must make the named check fail. The builder applies each once, sees it fail, reverts
it, and lists the results in the commit message.

### 5.1 Renderer (`console_headless` and `console_headless_jit`; node on wasm and wasm2js; QEMU)

| Check | Control |
|---|---|
| `vox_draw` equals a plain reference renderer in the test, pixel for pixel, over 500 random poses in three worlds | leave the world-exit limit one step late |
| The golden frames really show something: at least 30% of pixels are blocks, with at least 5 colours. (The spike's lap-end hash was an empty sky and proved nothing) | replace the draw with `cls(6)` |
| Frame hash, world hash and units are equal on x64 and ARM64, interpreter and JIT, wasm and wasm2js | build the length table with floating point and one value off |
| Turning on the spot, a block at 15.5 blocks is visible and one at 17 is not, at 64 headings | count cell crossings instead |
| Cover, night, lantern and glow: one hand-made scene for each, exact colours | drop the cover term |
| `vox_pick` equals the reference on 1,000 poses, with the right face, through water | swap faces 0 and 1 |
| A sprite behind a wall is hidden, beside it half hidden, in front whole; flag 4 only on sky | skip the depth test |
| `vox_box` and `vox_ball` equal cell-by-cell loops, and column heights equal a full rescan after 10,000 random edits | do not lower the height when the top block goes |
| Every native with out-of-range arguments: no crash, no change, one log line (also under ASan and UBSan) | drop the cell check in `vox_box` |
| Too many draws in a tick trap at the same line on every backend, naming `vox_draw` | charge nothing |
| Hot swap keeps the world, reset frees it, a cart without `vox_new` allocates nothing | free in the hot swap |
| Existing goldens are byte-identical | none: a stage gate |

### 5.2 The slice (`console/tests/cairnlight_test.cjs`, and bots like the ones for Steamworks and Updraft)

| Check | Control |
|---|---|
| Bots finish in each layout and by each route | remove the cave marker |
| 100,000 ticks of random input: the body is never inside a block and never outside the world | move two axes at once |
| Blocks are conserved: mined equals carried plus placed plus lying about | drop an item when a slot is full |
| The goal line is never empty, and the marker points at the goal | clear the line at step 4 |
| The island: dry spawn facing the cairn, a walkable way to the cave, three veins that can be reached, places at most 14 apart on each route | move one place by 10 blocks |
| The world hash is the same on every platform | none: parity |
| D-PAD and STICKS are recognised, including a folded left stick | ignore the axes |
| Units a tick over a full bot run | none: a budget row |

### 5.3 Saving

| Check | Control |
|---|---|
| Pack and unpack give the same world for 200 random edit sets, from none to full | drop the last run |
| Damaged data (every byte flipped in turn, every length cut) is refused and changes nothing | apply before checking |
| Existing `.epsav` files and web saves read exactly as before | change the slot count |
| A full or blocked browser store reports 3 and the game does not say SAVED | always report 2 |
| Export and import carry the block; an old save file still imports | leave the block out of the export |
| Saves from a frozen generator still load after the generator changes | reuse the old number |

---

## 6. Budgets

| What | Budget | What it rests on |
|---|---|---|
| `vox_draw` units | mean about 100,000, p99 about 155,000 | the spike's step counts under the new charge |
| Cart units a tick in play | mean at most 60,000, p99 at most 120,000 | 22 ns a unit on the web: 120,000 is 2.6 ms |
| Whole tick, units | p99 at most 300,000, max under 500,000 | the limit is 1,000,000 |
| Loading | at most 700,000 units a tick, about 25 ticks | 449,623 a tick measured for the terrain part |
| **ANS13 tick** | **p50 at most 8.0 ms, p99 at most 12.0 ms, at most 1 tick in 1,000 over 16.7** | below |
| ANS13 tick, draw and present together | p99 at most 16.7 ms | **unknown until run A** |
| Web tick, wasm | p99 at most 5 ms under node | the page gives up catching up at 8 ms |
| wasm2js fallback | recorded, not a gate. **Expect slow motion** | the spike's 160x72 took 8 ms mean there, before the game |
| Cart source | slice at most 90 KB, whole game at most 260 KB | Homefire is 233 KB; the limit is 1 MB |
| Compiled cart | slice at most 16,000 code ops, whole game at most 45,000 ops and 40,000 literal bytes | the existing cart limit (CART2 2.12) |
| Cart globals | at most 256 KB, including the 128 KB save buffer | the limit is 1 MB |
| Web modules | the renderer adds at most 30 KB to wasm, 60 KB to wasm2js | the spike added 10.5 and 22.2 |

**Where the ANS13 numbers come from.** Measured on the device: the spike's 160x72 at distance 16 took p50 6.06 ms, p99 9.41
ms, with no tick over 16.7. Only distance 16 was measured at this resolution. The rest is an **estimate** from the probe's
ratios on an x64 host, which may not carry over to this CPU:

| | Host cost against the spike's kernel | ANS13 p50, estimate | ANS13 p99, estimate |
|---|---|---|---|
| Distance 16, everything on | 1.14 to 1.2 | about 7 ms | 10 to 11 ms |
| Distance 20 | 1.3 to 1.4 | about 8 ms | 12 to 13 ms |
| Distance 24 | 1.4 to 1.5 | about 9 ms | 13 to 14 ms |

Cart code adds up to 1.3 ms at p99 (120,000 units at 11 ns, the slowest rate measured on the device). So distance 16 is
expected to fit with little to spare, and 20 or 24 only if run A is kinder than the estimate.

---

## 7. Risks

| Risk | What we do |
|---|---|
| The real kernel is slower on the device than the ratios say | Run A comes before the game is built. The fallbacks are ordered in 4.1 |
| Presenting takes too long on the device | Measured in run A. If tick and present do not fit together, the lower distance is the first lever |
| 16 blocks feels short-sighted | Far layer, low hills, columns of light and smoke, places within 14 blocks. The user judges it in the slice |
| It plays badly with a D-pad | It has its own bot and its own layout, and the pause menu can force it |
| The save format freezes the generator too early | Saving goes into the cart only in Stage 4, after the user has seen the island |
| Too much engine, too little game | Stage 1 has no optional parts: threads, lamps and the save natives are later stages |
| It drifts towards the game everyone knows | 2.1 is binding, and the final review checks names, art, screens and sounds against it |

---

## 8. What the user decides

The build goes ahead on the defaults.

| # | Question | Default |
|---|---|---|
| 1 | The name | **CAIRNLIGHT**. Or STOKEHOLD, or LONGDUSK. Not yet checked for clashes |
| 2 | One WARMTH meter instead of health and hunger? | **Yes** |
| 3 | A finite island of 128 x 128 blocks. An endless world cannot fit | **Yes** |
| 4 | The first build does not save and has no enemies, so that you can play it sooner | **Yes** |
| 5 | Give the console a 128 KB save block per cart, for this and later games | **Yes**, built after the slice |
| 6 | The colours: blue-grey ground, red earth, flame-coloured trees (`look_prototype.png`) | **Yes** |

---

## 9. Evidence

- **Spike:** branch `feat/block-game-spike`, `docs/planning/block_spike/RESULTS.md`. Device log:
  `/home/connor/ANS13_tools/blockspike_r2c.log` (medians of three runs, hashes equal to the host's).
- **Planning probe** (2026-12-22, `docs/planning/block_game/`): `kernel_probe.cpp`, `look_prototype.png`,
  `worldgen_units_probe.ember`. Host: Ryzen 7 7700X, g++ 12.2 -O2, 720 poses walking round a 128 x 48 x 128 island, five
  passes.

| 160x72, mean ms | One run, quiet host (load about 1.6) | Median of five, busy host (load 8 to 17) |
|---|---|---|
| Spike kernel, d16 | 0.276 | 0.472 |
| Planned kernel, d16, textures and cover | 0.314 | 0.549 |
| The same with the far layer | not run | 0.561 |
| d20 / d24 | 0.358 / 0.396 | 0.698 / 0.695 |
| d16 in two / three bands | 0.200 / 0.146 | 0.735 / 0.839 |

- The quiet column is the one the ratios use, with the range widened by the fastest of the busy runs. Both runs had the
  rejected see-through water switched on. The probe starts new threads every frame, which a real version would not.
- The probe's far layer, night shading and sky are the ones on the sheet. Its marks, sprites, icons and HUD do not exist yet.
- **Not measured by this plan:** anything on the ANS13, anything on wasm, and any cart code other than terrain generation.

## Addendum from the main session (2026-12-22): the game gets its own palette. Binding for the renderer and the slice

The user approved the look sheet ("Block game looks awesome!") and wants the ember look kept, with the hardly used colours replaced so there is more range,
above all "some green, maybe a darker muted green". The palette is specified in /home/connor/ember-lang-palette/docs/planning/cart_palettes/
(block_game_palette.json, block_game_compare.png; plan_CART_PALETTES.md). The user picked CAIRNLIGHT on 2026-12-22 ("yes use Cairnlight"); it has two
muted greens (slots 4 and 14) and a wood brown (slot 11).

1. **The shade table must be the cart's to set before the vox_* API is final.** kShade in console_vox.cpp assumes the console palette. Keep it as the
   default, and add a native that sets the 5 x 16 table (or takes it with the block definitions), with bad input rejected like the other vox_* natives, reset
   on launch and reload, included in the frame-hash tests, and a control that fails when the table is ignored. The JSON's "shade" field is an example.
2. **The first playable slice ships in the console's palette of today** if per-game palettes have not merged by then. Write the cart so that changing to its
   own palette is a change of tables (colours, textures, shades, glow) and not of code: keep them together in one source file.
3. **Green marks something:** water, shelter, old stone, cave mouths. It never replaces the grey turf.
4. Slot 14 carries the cairnfire on the look sheet. In the new palette that job moves to amber with a white heart, so use a named constant for it.

## Addendum 2 from the main session (2026-12-22): real light, measured on the ANS13

/home/connor/ember-lang-blocks/docs/planning/block_spike/TEXTURES_AND_LIGHT.md (branch feat/block-game-spike; section 6 is the list for this game's builder)
prototyped sky light, lamps and soft corners. On the ANS13, everything together draws in 6.40 ms at the median and 7.43 ms at p99, against 6.03 and 9.44 for
flat colours. Changing a block or a lamp costs about 0.35 ms. Light is kept in unused bits of the air cells and shown through the console's light plane.
1. **Now, before the vox_* API is final:** widen `night` in `vox_sky` from 0-3 to 0-15, and keep room in the block flags for lamp brightness.
2. **The first playable slice does not wait for this.** It ships with the look it has.
3. **The next stage after the slice** is the light: air cells store their light, `vox_set` updates it, the world is lit once after it is built (29 ms), hits
   are shaded by the air cell in front of them, and the cart's own `g_under` darkening goes. Textures stay 8x8: 16x16 costs the same but flickers 2.3 to 2.7
   times as much while walking.
4. Not measured: the cost of showing the light plane on the device's screen, and the light inside this renderer.

## Addendum 3 from the main session (2026-12-22): the user played the renderer trial

"We need physics. Also you are not using both the left and right joystick when it is available! ... We aim for a playable game. Oh also the grass is glowing like it is toxic waste
which is kind of distracting". They had the trial, not this slice. So for this slice, check above all that both sticks work from the first second on a pad that has them (without having
to find a setting), that walking, falling, jumping and landing feel solid, and that the on-screen help shows the stick layout as soon as the frontend reports sticks, not only after
one is moved (the review sheet shows the D-pad text on a stick device until a stick moves). Nothing but fire, lamps and emberstone may glow; when the game moves to its own palette, the
greens must carry glow 0.
