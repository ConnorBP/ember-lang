# Blocks that are not cubes: slabs, stairs, doors, shutters, ladders

Plan of 2026-12-26 for the builder. Everything below stands as a rough version on this branch (the engine, the native host, Cairnlight), was looked at by day, at evening and at night and
was measured on the handheld (a Mali-G31, **[H]**). What is left for the builder: section 9.

How it was measured: the whole picture as the player gets it (walk, colours in one pass with the display's first, bloom), waited for with `glFinish`, so the numbers are higher than a
tour's. The handheld's times wander by up to 1.5 ms from process to process: only compare inside one run, old and new in turn, several times.

## 1. In short

| | cubes (today) | shapes |
|---|---|---|
| a world without shapes, 16 views, median of 3 runs each in turn [H] | 13.81 ms | 13.84 ms |
| the same worlds, pictures | | 28 views byte for byte as before |
| forest, no shapes, 4 views, the same [H] | 14.03 ms | 14.26 ms |
| village: 3 houses, about 470 shaped cells that fill the picture, 8 views, median of 5 runs [H] | 13.40 ms | 15.03 ms |
| **the real game** walking round and through that village, 40 s, HUD and hand [H] | 60.0 pictures a second, draw + present 13.02 ms | **59.9**, 13.15 ms; at night 60.1, 13.97 ms |
| text of `land` / `sea` (64 KB is the limit) | 52,783 / 37,671 bytes | 53,085 / 37,973 bytes |
| chip against processor, 52 views with shapes | | equal in 46; in 6 a few borderline pixels, at most 37 colours of 23,040, all with the eye exactly on half a block (cubes: 35 from the same place) |

The wish was 0.6 ms for the village. **With `glFinish` it costs 1.6 ms; that wish is not met**, and no variant came
clearly lower (section 7). In the game itself the difference is 0.13 ms and the tour stays at 60, in the street, in a room, in the doorway and on the ladder. It is the tour that decides.

## 2. The one table

`kShapes[64]` in `console_vox.cpp`: one or two boxes a shape in sixteenths of a block. Both walks, `vox_draw`, `vox_pick`, the bodies, the light, the sun and the paths read it; nobody has a
second list. A block has a shape by bits 8 to 13 of its `vox_block` flags (number x 256).

`q` is a side **in the order the look turns**: 0 +z, 1 +x, 2 -z, 3 -x. So the way one looks is `((yaw + 512) >> 10) & 3`, and a quarter turn right is + 1.

| Number | Shape | Boxes (x, y, z in 1/16) | Closed to the light | To the sun |
|---|---|---|---|---|
| 0, 1, 2 | cube, cross, cube of loose stuff | as before | | |
| 4 | slab low | 0 0 0 to 16 8 16 | below | whole block |
| 5 | slab high | 0 8 0 to 16 16 16 | above | whole block |
| 8 + q | stairs, rising to q | slab low, and the upper half on side q | below, side q | whole block |
| 12 + q | panel on side q: a closed door, a shut shutter | 2 thick, 16 high | side q | whole block |
| 16 + q | leaf on side q: the same box | 2 thick, 16 high | side q | **nothing**: an open door, a ladder |
| 20 | post | 5 0 5 to 11 16 11 | | nothing |

- 2/16 is one texel: a door's edge shows exactly one column of its picture.
- "Closed" is worked out from the boxes (a side they cover wholly), never written by hand.
- The other numbers, and a liquid with a shape, are cubes. A shaped block gives no light (the emit bits are ignored, as for a cross).
- `Block` holds what the hot loops ask: `open` (light lives in the cell), `closed` (the mask), `thin` (the sun goes past).

## 3. How a ray meets them

**On the chip: the walk pass takes a shaped cell as a cube; a second pass, drawn only while a shaped cell is in view, tests the boxes.**

1. The first pass (`see_glsl`) is today's text but for two constants: a cut-out shape is not tested as a cube, and bit 30 of the hit says "shaped cell".
2. The second pass (`see_boxes_glsl`, `kSeeBoxGlsl`) writes the next of the three targets. A pixel without bit 30 is copied. Else: the boxes of that cell (`e_vox_box`); a clear texel lets
   the ray through; past the boxes the ray goes on in **one flat loop** (`e_vox_seek`): cell by cell, or by the whole column or group of 4 x 4 columns where the map of heights says it is free.
3. The boxes come from rows 167 to 172 of the look table (a nibble low, a nibble high less one; 15: no second box).
4. **The eye in a shaped cell** (an open door, a ladder): a walk never tries its first cell. The processor says so in camera value 23, `ec_vox_boxes()` is 2, the host leaves the first pass
   out and the flat loop does the whole walk from the eye. 16 views in and at the door: 13.55 ms, the dearest (from the
   doorway out over the open land) 16.8 [H].
5. `land` and `sea` know nothing of shapes. `vox_see` gives the exact place and side; `u`, `v` follow from the place, so a slab shows the lower half of the block's picture.

**A face inside its cell** (the top of a low slab, a step): bit 30 of the final hit, and the normal `h.out` then has the length **0.998**. The whole part of its numbers is 0, so
`ember_voxcs` reads the light from the block's own cell instead of the one in front. No shader's text had to learn anything. A face at the border of its cell is a face like a cube's.

**On the processor** the twins are `box_cell` and `seek` (`console_vox_gpu.cpp`), float operation for float operation; `vox_see` alone uses them. **A shader's own `walk(vox, ...)` and
`vox_clear` take a shaped block as a whole block, on both sides**: their text is today's, and so is their speed (section 7 says why).

`vox_draw` (no chip) and `vox_pick` share `ray_boxes` (`console_vox.cpp`), whole numbers only. Both look into the eye's own cell when it is shaped. A pick gives the block and the face of the
**box**: the top of a low slab is face 3 of its own cell. A ladder is aimed at by its gaps, too.

Far away nothing changes: "boxes only up to 24 blocks" saved nothing [H] and moved 85 to 120 pixels a view.

## 4. Light, shadow, corner shade, water

- **Lamp and sky light go through the cell, but not over a closed side**, in either direction (`crosses`, `around` in `console_vox_light.cpp`). The light of the cell lies in `xl`, as for a
  plant. So a slab roof is dark below and bright above, a closed door keeps the day out and shows the room's own light on its inner side, an open one lets the light in. The sky falls into the
  cell of a low slab and stops there (`sky_floor`).
- A change next to a closed side shuts the cell wholly first and opens it again with the new block (`change_closed`). 4,800 random edits: every cell equal to a plain flood, and to a relight.
- **The sun map** sees whole blocks: slabs, stairs and closed panels throw a full block's shadow, leaves and posts none. A face inside its cell is lit **as the whole block's face is**
  (`sunlit`: a top at the top of the cell, a side half a block further out). Without this every slab of a floor lies in its neighbour's shadow, and steps get dark wedges in the evening.
- **Corner shade** (`vox_light3`): shaped cells are air to it, they give none. A slab beside a wall gets the wall's shade. Looked at: nothing seems to float.
- **Water beside a shape** needs no rule: the cell stays dry, the water's side closes it, the foam runs along the edge. A jetty of slabs with a stair into the sea looks right from above, from
  the side and from under water. Liquids at heights stay out.

## 5. Bodies and paths

`console_body.cpp` no longer asks "is this cell solid" but "which box is in the way" (`each_box`, `blocked`). A whole cell is a box as well, so there is one rule.

- A step up is **exactly as high as what stands there**, at most one block: half a block onto a slab, twice half a block up a stair, no jump. `careful` counts half a block down as no edge.
- A body that is in a box (a door that opened onto it) is never held: only boxes its front newly enters stop it.
- In a world without shapes 400,000 random ticks are the same as with the old code in every number; among thousands of shaped cells no body was inside a box in 400,000 ticks.
- `vox_path`: an open door and a ladder are free cells; a low slab and a stair are places **in** their own cell (the body's feet are in it), else a creature on a slab finds no way.

## 6. The game

Ids 1 to 66 are used today, 127 is the most. Directions and states are ids of their own (67 to 97); the plain ids 33 to 37 stay the things in the satchel and are side 0. All of it is in
the new `shaped.ember`; `kin(id)` leads from any of them back to the thing, and hardness, tool, drop, name and undo go through it.

| Thing | Ids | Shape | Put down |
|---|---|---|---|
| STAIRS | 36, 67 to 69 | stairs | they rise the way you look |
| DOOR | 33, 70 to 72 closed; 73 to 80 open (2 x side + left or right) | panel, open: leaf | on your side of the opening; on or under another door as that one |
| SHUTTER | 34, 81 to 83; 84 to 91 | the same, cut-out | the same |
| LADDER | 35, 92 to 94 | leaf, cut-out | against the wall you point at |
| HALF BLOCK (slate) | 37, 95 | slab low, high | low on a top, high under a bottom, at a side by the height of the crosshair |
| **SLAB** (boards, new) | 96, 97 | slab low, high | the same |

- **A door swings** (`swing`): USE on it, or USE while looking **through** the open doorway. The doors of its kind right above and below swing with it, so a doorway two blocks high opens at one
  touch. It folds against the wall beside it, to the other side when a body stands there; when neither works, or somebody stands in the doorway, "it does not close" is said and nothing moves.
  Shutters do the same. The list of 16 open doors is gone (no more "too many").
- **Two halves make a whole:** a slab put to its other half becomes BOARDS, two half blocks SLATE.
- **Recipe:** SLAB, two from one BOARDS, at the workstone (row 36, group HOUSE); burns half as long as a board. SLAB is in the Builder's palette.
- **Ladder:** the panel is in the cell you stand in; `ladder_at` asks for the distance to the panel.
- **Shelter:** an open door and a ladder are no wall against wind and cold (`is_wall`, also at the cairn of the Teeth).
- The eye follows a step by the height really climbed (it was always a whole block).

**Old saves** load as they are. The header's version goes from 2 to 3; a world of version 1 or 2 gets its directions once, right after `vox_unpack` (`turn_old`): the runs of the packed changes
that hold a plain door, shutter, ladder or stair are walked, and each block is turned by its neighbours (a door across its opening, a ladder to the wall, a stair by the stairs above and below
it, then by the wall behind). It goes in slices while the loading picture stands (`turn_step`, 0.93 million units a tick at most): a world with 24,000 changed runs is done in 12 ticks. Doors
that stood open were air and an entry in the header's list: they come back as open leaves (`open_old`).

## 7. Tried and dropped (all [H], `glFinish`)

| Variant | Number | |
|---|---|---|
| boxes tested inside the walk's loops | **no shape in the world: 13.5 to 28 ms** | the text alone does it: the walk uses just the registers a thread has, one more thing kept and the chip runs half the threads |
| boxes tested behind the walk's loops, same program | no shape in the world: 13.5 to 21.4 | the same reason |
| boxes tested in `land` | cubes + 0.7 to 1.0, village + 5.0, program built in 4.5 s instead of 2.5 | |
| second pass, going on with the nested walk | village + 2.1 | one flat loop: + 1.2 |
| second pass writes only marked pixels, `land` reads a second target | 14.9 to 15.4 against 14.7 to 15.0 for copying | and + 0.2 in every world |
| the boxes as a constant table in the text | + 0.4 | rows of the look table are cheaper |
| the eye's cell as a second box test in the second pass | + 0.5 | now the pass walks alone (section 3.4) |
| boxes exact only up to 24 blocks | 0 | |
| flat loop as the whole first walk | forest and caves - 0.5 to - 1.2, open land + 1 to + 2, mean + 0.9 | worth another look one day |
| flat loop with the boxes in it, no second pass | village 14.8 | no better than two passes |
| **the boxes drawn as geometry** into the walk's target (shaped cells are air, the walk leaves its depth, the pixel tests the exact ray) | village 16.1: walking on through every roof + 0.95, triangles and depth + 0.65, pixels + 1.6 | equal to the processor to the pixel, but dearer |
| second pass by parts | copy 0.4, boxes 0.3, going on 0.6 | 1,000 to 2,000 of 23,040 pixels go on |

## 8. Traps

1. **Do not touch the first pass's text or put anything else into it.** It is pinned by measurement, not by a test. Any edit: `land16` on the handheld, three runs in turn.
2. A pixel program can come out 0.5 to 1.5 ms slower in one process than in the next. One run proves nothing.
3. A ray that begins again must not begin at a computed point near a cell's border: rounding puts it into the next cell, which is then never tried, and dots of sky shine through the wall. The
   flat loop goes from cell to cell by whole numbers. Keep it so.
4. The host that forgets the second pass shows cubes with the light of their own cell. **The web page does today** (step 1).
5. An open door is a block, not air: every `== B_AIR` and `> 0` that means "wall" or "free" goes through `is_wall`, `is_open` or `kin`.
6. `vox_block` in a running world: a block that becomes a shape or stops being one lights the world again, reads the columns and the sun again (`set_block`).
7. A walk over a whole save in one tick is over the budget: 7.7 million units for 73 KB of changes, 2 million are allowed, and the cart would stop at loading. A small test world does not show it.
8. The name `turned` is taken (hand_art.ember): the function is `facing_id`.

## 9. The order of building

| | What | Done when |
|---|---|---|
| 1 | **Web host** (`web/console/shader.js`, `seePass`): `ec_vox_boxes()` 0, 1, 2 and `ec_see_glsl_boxes(kind)` as `see_pass` and `see_draw` in `shader_gl.cpp`; the state goes into the key of the skipped pass; both modules | the house of the test equal to the processor in the browser; `passes` + 1 with shapes in view, unchanged without |
| 2 | **Endless worlds and the far map**: bit 30 and a second text for `see_glsl_endless` and `see_glsl_far` (place in the texture, wraps, the ready square as limit, on to the far map after a miss). Today the chip shows cubes there and the processor shapes | `shader_endless_test` and `vox_far_test` with shapes across a piece's border: chip = processor; the light over that border (`crosses` at the four places) |
| 3 | `boxes_in_view`: a count for each piece of 16 x 16 columns kept by `heights_sync` instead of adding up 65,536 bytes a picture | same answers over 10,000 random cameras |
| 4 | **Engine tests** (`shader_core_vox_test`): every shape from 200 places against an exact reference in double; rays at the corners of cells in a closed room (no hole in 200,000); the light against a plain flood after random edits; `closed` against the boxes; pick = walk; `vox_draw` sees what the walk sees | controls that must fail: two sides of the panel swapped; the flat loop begun at the middle of the way through a cell; `crosses` always true |
| 5 | **Body tests** (a copy of the old rule in the test): cubes: 100,000 ticks equal; shapes: 100,000 random ticks never in a box; up a stair and over slabs without a jump; careful on a stair; a door that opens onto a body lets it go | controls: stairs as cubes; a step always one block high |
| 6 | **Paths**: a creature comes up a stair, over a slab floor and through an open door, not through a closed one | control: leaves not free |
| 7 | `shader_gl_test`: the house by day and night, the open door, the eye in the door and on the ladder, the jetty, under water; `pocket_gl_counts`: a row with shapes in view | chip = processor within 0.5 % |
| 8 | **The game**: go through `shaped.ember` once; take the old door list out of `state.ember` and `main.ember` (the save keeps its zero); sprite 14 (the open door) goes; creatures at doors looked at; a sound of its own for a door; STAIRS are made of boards but painted as slate (make the recipe slate); the hint for the doorway; the block in the hand and the icons of stairs, slab, door (a cube today: at least the slab half high); `item_use` for SLAB; where a slab or a stair may be put at your own feet (today: nowhere in your cell) | `cairnlight_shapes_test`: steps, door both halves, close through the doorway, refuse, all put by the look, two halves, ladder up and off at the top, shelter with the door open and shut |
| 9 | **Saves**: a world of version 2 with a door (open and closed), shutter, ladder, a flight of stairs and half blocks; one of version 1; one with 70 KB of changes (the budget); save, load, the same ids; the satchel | control: `turn_old` left out |
| 10 | Guide: the table of section 2 with a picture, `vox_see` against `walk`, the closed sides, the sun; Cairnlight's page; `node tools/embed_console_docs.cjs` | |
| 11 | Records, on purpose: `shader_pins` (6 of 92 move: cairnlight, `sunlit`, `sun_view`, `far_view`), `jit_level0_golden`, the docs fuzz row, `gl_counts`, `node tools/build_web_carts.cjs`; `cairnlight_make_page_test` counts 36 recipes | |
| 12 | On the handheld: `land16`, forest and village in turn, three runs each; the tour round and through the village by day and night | the table of section 1 holds: no shapes at most + 0.3 ms, the tour at 60 |

**Done in the rough version:** the table, both walks in bounded worlds, `vox_draw`, the pick, light, sun, bodies, paths, the native host, all rules of section 6.

**Left out on purpose:** liquids at heights, posts and slate stairs in recipes, stairs upside down and round corners, double doors that open as a pair, flowing water.
