# Textures and light for the block game: how hard, what it costs, what to ship first

2026-12-22. The user asked: "spec how hard it would be to add texturing and light shading to our block game". Screen chosen by the user:
160x72 pixels at 60 fps. Everything here is a prototype on `feat/block-game-spike`, which never merges. The numbers in section 2 were
measured on the user's ANS13.

## 1. The answer

**Not hard, and it fits.** On the ANS13 the finished look (textures, sky light, lamps, soft corners) draws in a median of **6.40 ms** and a p99
of **7.43 ms**, against 6.03 and 9.44 for the flat renderer it replaces. The worst frames got faster, because the new drawing code writes
whole rows where the old one wrote each pixel separately. That leaves 9 ms of a 16.7 ms frame even in the worst 1%, for the game and for showing the picture.

- **Textures are done already.** The block game's own renderer has 8x8 textures, face shading, fog and a lantern.
- **What is missing is light**: caves that are really dark, lamps that light the walls around them, and soft corners. That costs about
  **0.8 ms more at the median and nothing at p99**, no extra memory, about 200 lines in the renderer and no new native for the cart.
- **The best way to show a shade is not a darker colour and not dithering.** The console already has a light plane, a brightness from 0
  to 100 for every pixel, which seven of our games use through `light()`. With it a colour keeps its hue and gets smoothly darker.
- **A lamp costs 0.35 ms to place or take away**, once, in that tick. It does not drop a frame (section 4).

**Ship first:** the light map drawn through the light plane (caves and lamps), with soft corners in the same change. Section 6 is the list for the
builder.

Pictures, in `renders/` here and in `/home/connor/music_work/block_textures/`: `tl_sheet.png` (flat, textured, lit, combined, in both
palettes), `tl_shading.png` (today's look beside each way to show a shade), `tl_greys.png`, `tl_daynight.png`, `tl_textures.png`. In
`music_work` they have no `tl_` in the name.

## 2. What it costs

The same flythrough and pointer box in every cart. **ANS13**: mean of two rounds, performance governor, menu running
(`tl_data/ans13_r3.log`, all carts in `tl_data/ans13_table.md`). **x64 and wasm**: against `bt_flat` in the same run, from the fastest of 12 to 21 passes for
each frame, on a loaded PC. `bt_all` and `bt_all_own` do the same work and still differed by up to 9%
in the medians, so read those two columns as rough. All of it in ms: `tl_data/host_times.md`.

| Cart | What it draws | ANS13 p50 | ANS13 p99 | p50 against flat | x64 JIT p50, p99 | node wasm p50, p99 |
|---|---|---|---|---|---|---|
| `bt_flat` | the flat renderer the user chose | 6.03 | 9.44 | 1.00 | 1.00, 1.00 (0.28, 0.51 ms) | 1.00, 1.00 (0.62, 0.95 ms) |
| `bt_base` | the new kernel, all features off, same pixels | 4.69 | 8.82 | 0.78 | 0.96, 1.02 | 0.73, 0.73 |
| `bt_tex8` | + 8x8 textures | 5.33 | 7.54 | 0.88 | 1.07, 0.99 | 0.80, 0.74 |
| `bt_tex16` | + 16x16 textures | 5.24 | 7.31 | 0.87 | 1.08, 1.00 | 0.82, 0.74 |
| `bt_face` | + a brightness per face direction | 4.92 | 7.32 | 0.81 | 1.03, 1.01 | 0.79, 0.74 |
| `bt_dist` | + darker with distance | 5.06 | 7.36 | 0.84 | 1.05, 1.04 | 0.84, 0.75 |
| `bt_light` | + sky and lamp light | 5.16 | 7.31 | 0.86 | 1.28, 1.33 | 0.82, 0.75 |
| `bt_ao` | + soft corners | 5.46 | 7.33 | 0.91 | 1.21, 1.16 | 0.86, 0.78 |
| `bt_smooth` | + light, blended between cells | 5.84 | 7.49 | 0.97 | 1.23, 1.04 | 0.90, 0.75 |
| `bt_ramp` | light, corners, faces, as darker colours | 5.89 | 7.33 | 0.98 | 1.21, 1.05 | 0.89, 0.74 |
| `bt_plane` | the same in the light plane | 5.91 | 7.34 | 0.98 | 1.17, 1.02 | 0.88, 0.74 |
| `bt_lit` | all of the light, no textures | 6.04 | 7.68 | 1.00 | 1.22, 1.06 | 0.91, 0.75 |
| `bt_today` | the block game's look today, re-created here | 5.56 | 7.44 | 0.92 | 1.21, 1.08 | 0.87, 0.77 |
| `bt_first` | that, light plane and corners, no light map (see below) | 6.20 | 7.42 | 1.03 | 1.30, 1.05 | 0.93, 0.83 |
| **`bt_all`** | **everything: recommended** | **6.40** | **7.43** | **1.06** | 1.34 to 1.45, 1.07 to 1.25 | 0.95 to 1.04, 0.76 to 1.06 |
| `bt_all_play` | everything, and a block or lamp changes every 6 ticks | 6.23 | 7.66 | 1.03 | 1.29, 1.07 | 0.92, 0.80 |
| `bt_big_all` | everything, in a world of the game's size | 6.55 | 7.58 | 1.09 | 1.30, 1.03 | 0.92, 0.74 |

- Every row but `bt_flat` uses the new kernel, so `bt_base` is the line to add features to, and "+" means added to it alone.
- **What light adds to today's look:** `bt_all` less `bt_today` is +0.84 ms p50, +0.49 mean, 0.0 p99. The plan's light gate (plan_BLOCK_GAME 4.2) is
  1.0 ms at p99.
- The slowest frames are the ones that look up at open sky: every ray runs its full length and there is nothing to shade. That is why p99 hardly moves. The features cost
  most where blocks fill the view.
- `bt_big_all`: a 128 x 48 x 128 world costs 0.15 ms more than the small one.
- `bt_first` was changed after the device run: covered cells are darker now and fade to black. That adds a few operations a pixel. The new version is not
  timed on the device.
- **Not in these numbers:** showing the picture. With the light plane on, the display uploads a second 160x144 texture each frame.
- **My estimate was wrong, and the device replaced it.** Counting ARM instructions in QEMU matched the old kernel's device times to 0.5%, but put
  `bt_all` at 7.24 ms mean where the device took 6.28. The same method was within 5% for light updates.

**Memory**

| | Bytes |
|---|---|
| Light | **0**. It lives in the air cells (section 5). A separate array would be 786,432 for the game's world |
| 8x8 textures, 96 of them, with the half-detail copy | 12,384 |
| 16x16 textures, 96 more | 24,576 |
| Web modules | wasm +29.7 KB, wasm2js +62.3 KB, for the whole prototype with 16x16, dithers and test natives |

**The same picture everywhere.** Three frames of 30 carts, light plane included, are equal on the x64 JIT, the interpreter, wasm, the ARM64 JIT in
QEMU and the ANS13 (there `bt_first` in its earlier version). wasm2js was checked on three carts: `bt_flat`, `bt_first` and `bt_all`.

## 3. What was tried, and what to use

| Question | Tried | Use |
|---|---|---|
| Texture size | 8x8, 16x16 | **8x8.** Same cost, but at 72 rows a 16x16 texel is thinner than a pixel from 4 blocks away. While walking, 16x16 flickered 2.3 to 2.7 times as much |
| Where a texture ends | everywhere; within 8 blocks (today's rule); by apparent size (distance over the cosine of the viewing angle) | **By apparent size.** Pixels that flicker while walking: 1.19%, 1.06%, **0.74%** (0.15% with no texture). One multiplication a hit |
| Beyond that | flat colour; big shapes only, then flat | **Big shapes, then flat.** Hills keep their turf edges instead of turning solid red, with no more flicker |
| Showing a shade | darker colours, screen dither, dither fixed to the texels, light plane | **Light plane.** Darker colours look clean but run out: slate is nearly black after two steps. Screen dither lays a net over the picture. Texel dither looks like dirt on the texture |
| Darker with distance | everywhere; by missing sky light | **By missing sky light.** By day it made far hills black against a bright sky. In a cave it gives depth |
| Far end of a cave | fog in the horizon colour (today) or black | **Black** when little sky light reaches it. Today a cave ends in a bright net |
| Sky light | column cover (today: one step darker under a roof), flood fill | **Flood fill.** Light falls off over seven blocks into a cave. Cover makes a hard line at the roof's edge |
| Corners | three neighbour cells of the face, blended | **Yes.** The same three reads also blend the light between cells |

**Day and night.** Changing only the colours costs nothing to draw, but a night made that way looks like a blue day, and lamps stop mattering, because every pixel
of a colour changes alike. **Night has to be light:** the sky's share of the light goes down, lamps and lantern stay. It is also free, one table of 128 entries
rebuilt when the time changes. `palette_fade` (plan_CART_PALETTES) then adds a slight blue tint and the sky colours. See `tl_daynight.png`.

## 4. Light when a block changes

The light is repaired around the change, not made again. Checked against a full recalculation: 25,600 random changes, compared 40 times, always equal
(`bt_check_light`; it fails when lamps are left out of the repair).

| Change | Cells visited | ANS13 |
|---|---|---|
| Mine or place a plain block on open ground | about 20 | 0.001 ms |
| Lamp in the cave, place or take | about 620 | 0.09 ms |
| **Lamp under open sky, place or take** | **about 2,680** | **0.35 ms** |
| Close or open half of the cave's skylight | about 165 | 0.02 ms |
| The worst single change in the test world, of 20,360 tried | 3,266 | 0.43 ms (at the measured 0.13 us a cell) |
| All light of a 128 x 48 x 128 world, once after building it | | 29 ms |

**Question: does a lamp under open sky cost 14 ms?** No, and my cart's name caused that. `bt_edit_lampsky` places and removes the lamp **20 times in each tick**
(`EDITS = 20`), so 14.15 ms is 40 changes and one is 0.35 ms. `bt_all_play` is the direct proof: it flies while a block or lamp changes every 6
ticks, and its worst tick in either round was 7.79 ms, against 7.55 without changes. **No fix is needed for single changes.**

Only many changes in one tick would need care, for example a row of lamps lit at once or a big `vox_ball` in play. The simplest fix is then
to **spread the work**: keep the queue and visit at most 8,000 cells a tick, about 1 ms. The player would see the light open outwards over two or
three frames, which looks like a lamp catching. The others are worse: a smaller radius (14 to 10 is 2.4 times cheaper) makes every lamp weaker for good, and
updating only what is near leaves wrong light to be found later.

**Question: were the two slow ticks (18.51 in `bt_light`, 16.55 in `bt_all_ramp`) my code?** Almost certainly the device. The carts are deterministic: round 2 drew
exactly the same frames, and its worst ticks were 7.34 and 7.45. The drawing code allocates nothing and has no work that comes round now and then. The old
renderer shows such ticks too: 12.86 in `bt_flat` in this run, 15.49 in the first device run. The log does not say what took the time.
Adding `--units-out` to the script would show which tick it was. In the whole run one drawing tick of 17,664 took over 16.7 ms.

## 5. How it fits the real renderer

The block game's renderer (`console/core/console_vox.cpp`, natives 91 to 106) already has the world, 8x8 textures, face shading, cover, night, lantern, fog and a far
layer. Its cart darkens the whole view while the player is underground (`hud.ember`, `g_under`), which stands in for real light.

**The cell byte.** Ids use 0 to 63 and the top two bits are free. Air becomes `0x80 | lamp << 3 | sky`: lamp light 0 to 15, sky light 0 to 7. A face is lit by
the air cell in front of it, which the ray has just read, so there is no second array and no extra cache miss.

| Native | Change |
|---|---|
| `vox_block` | None in shape. Flags 16 to 128, already reserved for light 0 to 15, take effect |
| `vox_set`, `vox_box`, `vox_ball` | They repair the light. The two big ones mark it stale above some size, and the next `vox_draw` makes it again |
| `vox_sky` | `night` 0 to 3 is too coarse for a smooth dusk. Make it 0 to 15 **before the API is frozen** |
| `vox_draw` | Fills the light plane with a level per pixel. It writes 100 for glowing pixels today, so the path exists |
| `vox_get`, world hash, saves | Air stays 0 for the cart and for saved worlds. The light bits never leave the core |
| `vox_spr` | A creature takes the light of the cell it stands in |
| New, optional: `vox_light(x, y, z) -> i64` | The light at a cell, 0 to 15, so a creature can fear lamps and warmth can know a lit room |

**Units.** The rule is that a native costs no more than cart code, 22 ns a unit on wasm. A visited cell took 24 ns there, so charge **2 a cell**; the
worst change is then about 6,500 units. `vox_draw`'s planned charge still covers it.

**Not prototyped:** leaves with holes, the eye under water, sprites, the far layer, two draws in a tick. Leaves and water have no light of their own: use the last air cell the
ray passed, and the eye's own cell when it is in water.

## 6. For the block game's builder: what to take

Line numbers are for `console/core/console_vox_tl.inc` on this branch. Steps 1 to 5 give dark caves and working lamps.

1. **Air cells.** Start the world as `0x80`, not 0. Change every "is it air" test (`console_vox.cpp` 516 and 632, `rescan`, `m0`, `set`, `fill_region`) to `& 0x80`.
   `get` returns 0 for air. `world_hash` counts air as 0, so today's world hashes stay.
2. **The light engine.** Copy `VtLight` (159), `vt_relight` (223) and `vt_change` (279). Call `vt_change` from `set`. After `box`, `ball` and world building, mark the light
   stale and call `vt_relight` once before the next draw.
3. **Lamps.** Read the light from `vox_block` flags 16 to 128. Give the cairn's fire 15, a lamp 14, emberstone about 5.
4. **Shade at the hit.** Take the front cell (440), look its light up in the 128-entry table (`n_vt_env`, 113), add the face, the distance by missing sky
   light (443, 469), and take the smaller of that and the lantern. Fog goes to VOID where sky light is under 4 (480). This replaces `kShade` and
   the cover test, and with them the fixed shade table that is wrong for the new palette.
5. **Output.** Turn `glow[p]` from 0 or 1 into a level 0 to 100 (`V.level`) and always write it to the light plane. The HUD stays bright, because drawing
   without `light()` is at full level. In the cart, delete the `g_under` rule.
6. **Soft corners** (453 to 462): three more reads when the texture is close. They can wait for a second commit.
7. **Texture range** (419) and the big-shapes copy (92). Also separate.
8. **Tests.** Port `bt_check_light` as a unit test: random edits, then equal to a full relight. Add the light to the reference renderer. Control: leave out the
   `lamps` loop in `darken`.

**Art.** With real light, a texture's main colour is how it looks when lit. Slate drawn in SLATE stays nearly black beside a lamp. It wants a lighter
grey (section 7).

## 7. For the palette job: how few greys

- **With darker colours (ramps): none to spare.** Share of the picture that is solid VOID, over four views (two in caves, one under a ledge, one
  hillside): 15% with all seven greys, **30% without NIGHT, 51% without NIGHT and DUSK**. This agrees with plan_CART_PALETTES 7.1.
- **With the light plane: the dark greys are free.** The plane does the darkening, and VOID is 0.3% of the same views. Over the whole flythrough in the game's palette, NIGHT fills 0.00% of the
  picture and DUSK 1.71%. VOID, SLATE, FOG, MIST and FROST carry it, with DUSK for the specks.
- **So, if the light plane ships, give NIGHT's slot back to STEEL** (`4b5a70`, the grey that MOSS replaced) and draw slate in it. Lamps then visibly light a cave
  (last row of `tl_greys.png`). The night sky can be VOID and DUSK.
- In the console's palette the same flythrough uses NIGHT 0.00%, DUSK 0.00% and BLAZE 0.07%.
- The greens cover 2.9% of the flythrough here, inside the palette job's 2 to 6%. AMBER is on lamps and veins only.
- The second palette in the pictures is `block_game_palette.json` as of 2026-12-22 08:09, status "recommended". The textures are this prototype's own drawings, not that file's.

## 8. Work and risks

| Step | Size |
|---|---|
| Light map through the light plane (section 6, 1 to 5) | about 200 lines in the renderer, 20 in the cart, the reference renderer, two new tests, new goldens, both web modules, the guide |
| Soft corners | about 25 lines |
| Texture range and big shapes | about 20 lines, new goldens |
| Night in 16 steps with a tint | a few lines; the tint waits for `palette_fade` |

This prototype, with its measurements, took one agent a little over an hour. I expect the real one to be about the same again, most of it tests and goldens.

| Risk | What to do |
|---|---|
| The user may not like more than 16 shades on screen. The colours are still 16, but each has 101 brightness steps | It is a question of taste: show `tl_shading.png`. The ramps are the fallback, at the same cost |
| Showing the picture may cost more with the light plane | Not measured. Compare the draw time in the PERF lines (`EMBER_POCKET_PERF=1`) of Cinder Run, which uses it, and a game that does not |
| The real kernel is not this one: true distance and 4,096 angles | Run its own `vox_bench` before and after. The cost per hit should carry over |
| `vox_ball` or `vox_box` in play | The queue in section 4 |
| Goldens of the renderer change | Do it before more goldens are made on top |
| It drifts towards the game everyone knows | The blocks here are our own drawings: slanted tufts, stepped clefts, crossed bars over a flame. Grey turf, red earth, flame-coloured trees |

## 9. Run it again

```
node tools/blockspike/gen_textures.cjs && node tools/blockspike/make_tl_variants.cjs    # art, then the bt_* carts
cmake --build build_spike --target console_run
bash tools/blockspike/make_tl_sheets.sh OUT                                             # the pictures
bash tools/blockspike/run_tl_host.sh OUT 12 && node tools/blockspike/tl_summary.cjs OUT # x64 and wasm times
bash tools/blockspike/run_tl_shimmer.sh                                                 # flicker while walking
bash tools/blockspike/make_tl_device.sh DEVICE_DIR                                      # the folder for the ANS13
```

**Device:** copy `/home/connor/music_work/block_textures/device/` to `/storage/roms/ports/blocktex/` and run `sh blocktex_r3.sh` there (`ROUNDS="1 2"` for a short run). It ends with
`OK all frames are the host's`. To look at it in a window, after stopping the menu:
`EMBER_CONSOLE_JIT=1 ./ember_pocket_native_tl --fullscreen --border handheld --display soft --scripts-dir scripts --saves-dir saves --cart bt_look_day` (or `bt_look_night`). START switches
to flying by hand.

`bt_edit_*` carts repeat a change many times a tick: `lampsky` and `lampcave` 20 pairs, `shaft` 100, `ground` 200.
