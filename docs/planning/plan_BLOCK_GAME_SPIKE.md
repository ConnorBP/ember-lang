# plan_BLOCK_GAME_SPIKE: Step 0 renderer feasibility spike for the block-building game

**Status:** plan, 2026-12-21. Branch `feat/block-game-spike` (worktree `/home/connor/ember-lang-blocks`, from
`origin/master` `3a12698`). Line references are to that commit.

**What the user asked for** (ROADMAP "New Game: 3D First-Person Block-Building Survival Sandbox"): "Let's make
Minecraft", in 3D first person, using the device's analog sticks. It is **our own original game in the genre** (mine,
gather, craft, build, survive the night) with its own name, blocks, creatures and look. Never Minecraft's name, block
names, textures, creatures or look. The block names in this spike are working names, not final art. On 2026-12-21 the
user said "get fucking cracking": they want visible progress fast, so the scope is tight and every claim is measured.

**What this spike decides:** which renderer the game can afford. The candidates are a cart-side raycaster, a cart-side
column renderer, and a native draw primitive in `console/core`. The spike measures each one on every platform, and
the user picks the approach from the results before the game is planned. It does not design the game, the stick input
extension or the world format.

---

## 0. Summary

- **Candidates** (section 3):
  - **A.** A cart-side per-pixel DDA voxel raycaster at 80x72 (drawn as 2x2), 160x72 (drawn as 1x2) and 160x144.
  - **B.** A cart-side per-column renderer: one ray per screen column, vertical spans, pitch by y-shear, at 80 and 160
    columns.
  - **C.** A prototype native primitive `vox_*` in `console/core`: a per-pixel DDA in C++, integer-only. It lives only
    on this branch, to be measured, and is never merged.
- **Test world** (section 4): 64 x 32 x 64 blocks in 16x16 chunks. It has a heightmap, water, a cave, an overhang,
  trees and a small hut, an original 16-colour block palette with face shading, a crosshair and a targeted-face
  outline.
- **Camera** (section 5): yaw, pitch and position in fixed point, plus a scripted flythrough that is a pure function of
  `frame()`. It has six stations: a typical walk, a full turn, a world vista, a cave, an overhang, and looking down and
  up. Eight fixed poses are used for renders and for slow platforms. A manual D-pad mode lets the user fly it.
- **Platforms** (section 7):
  - The web module under node: wasm and wasm2js, on the ThinIR interpreter.
  - The host x64 JIT: `console_run --backend jit --timing`.
  - aarch64 under QEMU, for parity only.
  - The ANS13, using commands the main session runs (7.5).
- **Calibration probe, already run** (section 2):
  - **The cost.** A naive cart-side DDA at 80x72 costs **24.1M units a frame**, 24 times the 1,000,000-unit tick
    budget. On the web interpreter one unit costs about **22 ns on wasm** and **273 ns on wasm2js**. On the host JIT it
    costs **0.29 ns**.
  - **The web limit.** At the wasm rate, a cart-side renderer that holds 60 Hz on the web must stay near **180k units
    a tick** (4 ms).
  - **The unit cap applies everywhere.** Every backend counts the same units and traps at the same count, so the
    budget binds on the JIT too. The device's speed does not lift it.
  - **A fixed floor.** Taking the world slice `g_vox[..]` costs 16,384 units every time, though nothing is copied
    (section 1).
  - **What follows.** Units are the deciding gate for A and B, and time is the deciding gate for C.
- **Pass bar** (section 8):
  - **PASS-60** means a full frame every tick.
  - **PASS-30** means a frame split over two ticks.
  - **Units:** at most 1,000,000 per tick (no trap), with a p99 of at most 500,000, which leaves half for the game.
  - **ANS13 JIT:** p99 at most 8.3 ms a tick.
  - **Web wasm:** p99 at most 4 ms a tick under node on the host.
  - wasm2js is recorded, but it is not a gate.
- **Deliverables:**
  - Spike carts and tools: `console/spike/blocks/`, `tools/blockspike/`.
  - The results doc `docs/planning/BLOCK_GAME_SPIKE_RESULTS.md`, with tables and renders (section 9).
  - A recommendation for the user to decide on.
  - First renders go to the user as soon as Round 1 has them (section 10).

## 1. Facts that decide the result

| Fact | Value | Source |
|---|---|---|
| Screen, palette, rate | 160 x 144, 16 fixed colours, 60 Hz fixed tick | plan_RETRO_CONSOLE 2.1, 2.2 |
| Tick budget | 1,000,000 units for `@on_tick`; 10,000,000 for `@entry`; `ec_set_limits(tick, setup, depth)` changes it, and no shipped frontend or `console_run` calls it | plan_RETRO_CONSOLE 2.1, 2.15; `console/core/console_abi.cpp:52` |
| How units are counted | **Statically per block, not per executed instruction.** A loop charges its body's whole static cost on every iteration, including untaken branches. A call charges the callee's whole body at entry. | `src/thin_lower.cpp:1031-1180`, `:1251`, `:2358`, `:5788-6121` |
| Fixed arrays | Indexing a global `u8[N]` directly charges N/8 units on **every** index, because it is a by-value aggregate. Take a slice once (`render(g_vox[..])`) and index the `u8[]`, which costs 1 unit. | `src/thin_lower.cpp:1043-1046`, `:1465`; guide `40-console/00-ember-pocket.md:792-800` |
| Native draw charge | `(pixels >> 4) + extra` per call, after the call (RC58) | plan_RETRO_CONSOLE 2.5 |
| Native shapes | At most 4 `int64` arguments, or a `u8[]` first followed by at most 2 ints, `int64`/void return | plan_RETRO_CONSOLE 2.5; `validate_native_shapes` |
| Units on every backend | Equal by construction: the interpreter and the JIT trap at the same step | plan_CONSOLE_JIT 4.3 |
| JIT on native | `console_run --backend interp\|auto\|jit` (`jit` exits 3 on fallback). The core default is the interpreter (`console/core/console_runtime.cpp:156-158`). **`pocket_host.cpp` on master never selects the JIT.** The device's `ember_pocket_native_jit` (md5 `cc53cc2b`, branch `scratch/ans13-listen`) is the prototype JIT, switched on by `EMBER_CONSOLE_JIT=1` | `console/tools/console_run.cpp:5-12`; plan_CONSOLE_JIT A.1; TODO.md line 275 |
| Web frame loop | Up to 4 ticks per animation frame. After **8 ms** of work in one animation frame the backlog is dropped, on both modules: a slow tick slows the game, it does not trap | `web/console/app.js:1919-1972` |
| Device | ANS13, RK3326, 4x Cortex-A35 at 1.296 GHz, EmulationStation running, so the device is loaded. The JIT cost 2.7 to 11 ns a unit on the shipped carts | plan_CONSOLE_JIT 0, 5.1 |

Language notes from the probe, for the implementer:
- Stores into a `u8` need `as u8` and loads need `as i64`.
- A big world is a zero-default global, `global g_vox: u8[131072];`.
- Pass the world as a `u8[]` parameter, taken once per tick.
- **Taking the slice is not free: `g_vox[..]` on a 131,072-byte global costs 16,384 units (size / 8) every time.**
  Measured with an empty tick: 3 units without it, 16,397 with it. Writes through the slice reach the global (checked
  on the interpreter and the JIT), so nothing is copied. The charge is a metering over-charge.
  - Taking it once a tick already uses 9% of the 180k web bar (section 2).
  - The charge grows with the world: a 512 KB world would cost 65,536 units a tick before any work.
  - A 1-unit charge for a view of a global array is a possible engine follow-up, outside this spike (TODO).
- Keep hot functions at 8 argument words or fewer: a slice is 2 words. ARM64 stack arguments work since PR #63, but
  they are slower.

## 2. Calibration probe (planner, 2026-12-21)

The files are `console/spike/blocks/probe/`:
- `dda_naive.ember`: 80x72 rays drawn as 2x2 `rect`s, at most 48 steps a ray, one call per ray, a 64 x 32 x 64
  world.
- `dda_row.ember`: the same renderer drawing one row a tick, so 72 ticks make a frame and every tick fits the budget.
- `node_probe.cjs`: a node runner for the web modules with a raised budget.

Conditions: host Ryzen 7 7700X, load average 2.8 to 3.5 (7.7 for the first wasm2js run), node 22.16 (emsdk). The web
modules are the ones committed at `3a12698`. The JIT and interpreter runs used
`/home/connor/ember-lang-consolejit-impl/build_host/console_run` pinned with `taskset -c 3`.

| Run | Units a tick (avg / max) | ms a tick, mean (p99) | ns per unit |
|---|---|---|---|
| `dda_naive` full frame, wasm, 10 ticks | 24,126,867 / 24,142,812 | 551 (553) | 22.8 |
| `dda_naive` full frame, wasm2js, 10 ticks (load 7.7) | same | 7,105 (7,199) | 295 |
| `dda_row`, wasm, 144 ticks | 349,958 / 513,866 | 7.67 (11.40) | 21.9 |
| `dda_row`, wasm2js, 144 ticks | same | 95.7 (145.6) | 273 |
| `dda_row`, x64 interpreter (`--backend interp`) | same | 8.33 (12.02) | 23.8 |
| `dda_row`, x64 JIT (`--backend jit`) | same | 0.102 (0.154) | 0.29 |
| `dda_row`, aarch64 JIT under QEMU (preview `console_run`, `EMBER_CONSOLE_JIT=1`) | same | not speed | - |

`@entry` world generation cost 2,066,302 units, out of a 10M setup budget. After 144 ticks of `dda_row` the
framebuffer hash is `9f0ec7b2` on wasm, wasm2js, the x64 interpreter, the x64 JIT and the aarch64 JIT under QEMU.

**The device command was dry-run under QEMU with the device's own binary.** The binary was
`/home/connor/ember-lang-ans13listen/build_ans13/ember_pocket_native`, md5 `cc53cc2b`, the same as the card's
`ember_pocket_native_jit`. It ran as `qemu-aarch64 -cpu cortex-a35` with the buster sysroot and the stub libraries of
`console/linux/test_qemu_oldglibc.sh`'s `make_stubs`, using
`--headless --scripts-dir scripts --saves-dir <mktemp -d> --cart bsprobe --ticks 144`:

| Run | rc | Output | Time |
|---|---|---|---|
| `EMBER_CONSOLE_JIT=1` | 0 | `DONE cart=bsprobe ticks=144 ... fb_fnv=9f0ec7b2`, plus `backend: jit (bsprobe)` on stderr | 0.19 s |
| `EMBER_CONSOLE_JIT=0` | 0 | the same hash | 9.2 s |

QEMU time is not device speed, but the 48x ratio with an equal hash is the kind of JIT proof 7.5 asks for.

What this means:
1. **A naive cart-side per-pixel raycaster needs 24x the budget.** Even a 10x optimisation leaves 80x72 over
   1,000,000 units. Candidate A stays in the spike to measure the gap after reasonable optimisations, under a time box
   (3.A).
2. **The web sets the bar for cart-side code.**
   - At about 22 ns a unit, the page's 8 ms work limit is reached at about 350k units on wasm. On wasm2js it is about
     29k units, which matches the ROADMAP's 28,000.
   - The 4 ms wasm bar of section 8 is about 180k units a tick.
   - On the device JIT, the 1M-unit cap binds before time does: 1M units at 2.7 to 11 ns is 2.7 to 11 ms.
3. **Units do not depend on the platform**, so the host JIT run gives the authoritative unit numbers. Every other
   platform must reproduce them as a parity check.

## 3. Candidates

All candidates share the world, camera, flythrough, palette, fog, crosshair and target code (sections 4 and 5). The
field of view and view distances are the same, so their renders can be compared pixel for pixel in kind. Render math is
integer only (fixed point and table trig), so framebuffer hashes match across x64, ARM64, wasm and wasm2js.

### 3.A Cart-side per-pixel DDA raycaster (true pitch)

- **Variants:** `a80` (80x72, each ray a 2x2 `rect`), `a160h` (160x72, 1x2) and `a160` (160x144, one `rect` or
  `pset` per pixel).
- **Optimisations to try, in order.** Record units after each.
  1. Inline the step loop into the pixel loop (no call per ray: the probe's call charged `cast`'s whole body each
     time).
  2. Precompute the ray direction per column and per row.
  3. Compute each ray's exit step count once, so the loop body tests one counter instead of six bounds.
  4. Exit to sky early when the ray is above the world's maximum height and rising.
  5. Cap steps at the view distance.
- **Time box:** half a day. If `a80` at d16 is still over 5,000,000 units a frame after these, stop optimising and
  record it.
- **Amortisation.** A runs at the real budget with the frame split over K ticks (section 6, `SLICES`). K is the
  smallest value that keeps every tick under 900,000 units. Its frame rate is 60/K.

### 3.B Cart-side per-column renderer (yaw exact, pitch by y-shear)

1. **Column march.** Each screen column casts one ray in the XZ plane. A 2D DDA walks the cells front to back, up to
   the view distance.
2. **Runs.** Each (x, z) column of the world is held as a run list: at most 4 solid runs of (y0, y1, material). The
   lists are built in `@entry` and rebuilt for one column when a block changes.
3. **Projection.** For each run in a visited cell, the renderer projects these to screen rows:
   - the near face, at the cell's entry distance, shaded by the axis the DDA crossed (x or z);
   - the top face, from exit to entry distance, when the run is below the eye;
   - the bottom face, when the run is above the eye. This covers cave ceilings and the overhang's underside.
   Each visible segment is one `color` and `rect(x, y0, column_width, h)`, charged by its pixels. An integer
   reciprocal table replaces per-edge division where that saves units.
4. **Occlusion.** Each screen column keeps a list of open row intervals, at most 4. The list starts as the whole
   column. A near run in mid-column splits an interval (the overhang case). A column finishes when no interval is open,
   or when every open interval can only see sky (above the world's top at that distance). The rest is filled with sky.
   If a column needs more than 4 intervals, merge conservatively and count the event. The results doc reports the
   count.
5. **Pitch.** Pitch is a vertical shift of the horizon row: `72 + focal * tan(pitch)`, clamped to plus or minus 56
   rows. Vertical lines stay vertical, which distorts at large pitch. The flythrough's pitch is clamped for B, and B's
   renders at the clamp show the distortion for the user to judge.
6. **Variants:** `b80` (80 columns, 2 px wide) and `b160`. The vertical resolution is always 144.

### 3.C Native primitive prototype (spike branch only; never merged)

A per-pixel DDA in C++ in `console/core`. It uses the same world layout, palette tables, field of view, fog and
flythrough as A, with integer math only. Its API fits the pinned native shapes:

| ember signature | Shape | Effect |
|---|---|---|
| `vox_dims(sx: i64, sy: i64, sz: i64)` | 3 ints, void | world size; index `(x * sz + z) * sy + y` |
| `vox_mat(id: i64, top: i64, side_x: i64, side_z: i64)` | 4 ints, void | colours of material `id` 1..255 (bottom = the darker side); 0 is air |
| `vox_cam(x: i64, y: i64, z: i64, yaw: i64)` | 4 ints, void | position in 1/256 block, yaw 0..1023 |
| `vox_look(pitch: i64, dist: i64, mode: i64, flags: i64)` | 4 ints, void | pitch -256..256, view distance 1..64 blocks, mode 0 160x144 / 1 80x72 as 2x2 / 2 160x72 as 1x2. Flags: bit 0 block edges, bit 1 fog dither, bit 2 half frame (draw only one column half, so `SLICES` = 2 works as in A and B), bit 3 which half (0 even columns, 1 odd) |
| `vox_draw(world: u8[]) -> i64` | slice, int | render into the framebuffer (the camera offset and `palmap` apply as for every draw); return the screen-centre pick `x \| y << 8 \| z << 16 \| face << 24`, or -1 for sky. If `len != sx * sy * sz`, draw nothing, return -2 and log one line |

- **Where it goes:**
  - The renderer is `console/core/console_vox.inc`, included by `console_device.cpp`, so `CMakeLists.txt` does not
    change.
  - Registration goes through `reg()`, after the music natives.
  - Check that `validate_native_shapes` accepts the shapes and that both JIT emitters call them. `text` already uses
    the slice-first shape.
- **Charge.** The charge is `(pixels >> 4) + (ray_steps >> S)`, starting at S = 3. The spike measures the native's ns
  per step on wasm and proposes an S that never makes the native cheaper per unit than interpreted script. The rule:
  units charged times the interpreter's wasm ns per unit must be at least the native's wasm time. A native must not
  become an unmetered way to burn a tick.
- **Optional C2**, only if C fails PASS-30 on the device at `c80`: the column renderer of 3.B in C++.

### 3.D Shared by all candidates

- **Crosshair.** A 5x5 plus at the screen centre in FROST (7) with a VOID (0) outline.
- **Target.** The cart casts one short ray (reach 6 blocks) from the eye. It outlines the targeted face by projecting
  its four corners and drawing `line`s. It is the same cart code for every candidate, measured as part of each.

## 4. Test world

- **Size and layout:**
  - 64 (x) by 32 (y, up) by 64 (z), which is 131,072 blocks of one `u8` material id.
  - It is held in `global g_vox: u8[131072];` with index `(x * 64 + z) * 32 + y`. y is fastest, so a column is 32
    contiguous bytes.
- **Chunks:**
  - 4 x 4 chunks of 16 x 16 columns.
  - Generation runs one chunk per call, so it can move across ticks later.
  - Each chunk keeps its maximum height, for the early-outs in A, B and C.
  - All of it must fit the 10M setup budget. The results doc records `entry_units`. The probe's simple version used
    2.07M.
- **Terrain:**
  - An integer value-noise heightmap from `seed()` with a fixed seed. Heights run 4..20.
  - Sea level is 8, with water.
  - One hill reaches 24, for the vista.
- **Cave.** A tunnel of radius 2 through the main hill. Its mouth is at walking height on the hillside, a second opening
  lets light into it, and ore shows in its walls.
- **Overhang.** A cliff over the water with a ledge 3 blocks deep and 4 blocks above the ground, open underneath, so
  bottom faces show.
- **Other features:**
  - Four trees: a trunk 4 to 5 high and a canopy blob.
  - A 5 x 5 hut of built blocks with a doorway, for flat player-built walls.
- **Proof of the same world.** `@entry` traces one FNV-1a over `g_vox` (`tracen`). Every platform must print the same
  value.

**Block palette (working names, original; spike only).** The faces are shaded top light, x sides mid, z sides darker,
bottom darkest. Colours are indices of the pinned palette.

| id | Working name | Role | top | side x | side z | bottom |
|---|---|---|---|---|---|---|
| 1 | Ashloam | topsoil | 12 AMBER | 11 BLAZE | 10 FLAME | 9 EMBER |
| 2 | Rustclay | subsoil | 10 FLAME | 9 EMBER | 8 CINDER | 8 CINDER |
| 3 | Greyrock | rock | 5 FOG | 4 STEEL | 3 SLATE | 2 DUSK |
| 4 | Glowdune | shore | 13 GLOW | 12 AMBER | 11 BLAZE | 10 FLAME |
| 5 | Tidewater | water (opaque in the spike) | 15 TIDE | 4 STEEL | 3 SLATE | 3 SLATE |
| 6 | Kindlewood | trunk | 11 BLAZE | 9 EMBER | 8 CINDER | 8 CINDER |
| 7 | Duskleaf | canopy | 3 SLATE | 2 DUSK | 1 NIGHT | 1 NIGHT |
| 8 | Sparkvein | ore | 14 SPARK | 13 GLOW | 12 AMBER | 11 BLAZE |
| 9 | Slatebrick | built block | 6 MIST | 5 FOG | 4 STEEL | 3 SLATE |

- **Sky:** day sky MIST (6), with a FROST (7) band at the horizon row.
- **Fog:** two bands from one table `colour[material][face][band]`. The far 25% of the view distance uses each face's
  next darker shade, and C may also dither it toward the sky (flag bit 1).
- **Edges** (knob `EDGES`): a 1-pixel darker line where a hit is within 1/8 block of a face edge. In B these are the
  y boundaries within a span, plus whole spans near an x or z edge. Edges are measured on and off.
- **Out of scope** (noted in the results with their likely cost): textures and patterns, transparent water, lighting,
  day and night, entities.

## 5. Camera and flythrough

- **Position:** x, y, z in 1/256 block (8.8 fixed point).
- **Angles:**
  - Yaw runs 0..1023 (1/1024 turn).
  - Pitch runs -PMAX..PMAX in the same units. A and C use true pitch with PMAX = 200, about 70 degrees. B uses the
    shear clamp of 3.B.
- **Field of view:** 70 degrees horizontally. The focal length is 80 / tan(35 deg), about 114 px at 160 wide and
  about 57 at 80 wide. Pixels are square.
- **Trig.** A 1024-entry sine table in 1.14 fixed point, as a `const` literal generated once by a script and
  committed. There is no float anywhere in render math.
- **Flythrough.** The path is a pure function of the path index
  `p = (((frame() - 1) / SLICES) * STRIDE) % 768`. It has 6 stations of 128 frames, with linear interpolation between
  keyframes:

| Station | Frames | What it exercises |
|---|---|---|
| S1 walk | 0-127 | eye height over the terrain toward the hills, pitch -10 deg: the typical play view |
| S2 turn | 128-255 | a full turn on a hilltop, 8 yaw units a frame: long horizon rays in every direction |
| S3 vista | 256-383 | on the 24-high peak, pitch 0, the whole world in view: the worst case |
| S4 cave | 384-511 | into the cave mouth and up to the ore wall: short rays, ceilings |
| S5 overhang | 512-639 | under the ledge looking out over the water, then pitching up to its underside |
| S6 down and up | 640-767 | pitch to -max at the hut, then to +max: the cheap extremes, and B's shear clamp |

- **Fixed poses for renders and slow platforms.** P1 = 64, P2 = 128, P3 = 192, P4 = 320, P5 = 480, P6 = 544,
  P7 = 624, P8 = 672. Each is a multiple of 16, so every `STRIDE` in {1, 2, 4, 8, 16} reaches it. Path index p is
  complete at tick `(p / STRIDE + 1) * SLICES`, and that is the dump tick.
- **Manual mode.** START toggles it.
  - Left and right turn.
  - Up and down move forward and back.
  - A and B rise and fall.
  - SELECT with up and down pitches.
  This is so the user can fly the world on the web page and on the device with today's 8 buttons. The stick extension
  is a separate step.

## 6. Spike carts, knobs and variants

- **Sources** in `console/spike/blocks/src/`:
  - `main.ember`
  - `world.ember`
  - `camera.ember` (table, path, manual mode)
  - `hud.ember` (crosshair, target)
  - `r_dda.ember` (A), `r_col.ember` (B), `r_vox.ember` (C)
- **Location.** Not in `console/carts`. Files at depth 1 there are embedded, hashed into `console/web_module_inputs.txt`
  and checked by the bundler. Nothing under `console/spike/` is an input, so A and B need no web rebuild, stamp or
  golden change.
- **Variant generation.** `tools/blockspike/make_variants.cjs` builds each variant in memory:
  - the shared parts;
  - a generated `knobs.ember` of `const`s;
  - the chosen renderer as `render.ember`.

  It bundles them with `web/console/cart_bundle.js` and writes `console/spike/blocks/carts/bs_<cand><res>_d<dist>[_e][_k<SLICES>][_s<STRIDE>].ember`.
  The carts are committed, so the main session can copy them to the device. A and B variants must compile on master
  builds (no `vox_*`).
- **Knobs** (`const`s):

| Knob | Values | Meaning |
|---|---|---|
| `REN` | 0 A, 1 B, 2 C | renderer |
| `RES` | 80x72, 160x72, 160x144 (A, C); 80 or 160 columns (B) | internal resolution |
| `DIST` | 16, 24 (A, B); 16, 24, 32 (C) | view distance in blocks |
| `EDGES` | 0, 1 | block edges |
| `SLICES` | 1 = 60 fps, 2 = 30 fps (alternate column halves), K = amortised | ticks per frame. The camera updates on slice 0 only, so a frame is coherent |
| `STRIDE` | 1; 8 for slow platforms | path frames advanced per frame |

- **Matrix** (about 20 variants):
  - **A:** `a80`, `a160h` and `a160` at d16, plus `a80` at d24. Each uses its K (3.A), and a `_s8` copy goes to the
    device and wasm2js.
  - **B:** `b80` and `b160` at d16 and d24, with edges off and on for the better of them. Add a `_k2` (30 fps) copy of
    whichever fails PASS-60.
  - **C:** `c80`, `c160h` and `c160` at d16, d24 and d32, with edges off and on at `c160` d24.

## 7. Measurement method

### 7.1 Common rules

- **Per tick:**
  - Units: mean, p50, p99, max.
  - Wall ms: mean, p50, p99, max, and the counts over 8.3 and over 16.7.
- **Per frame:** ms is the sum over its `SLICES` ticks, and fps is 60 / `SLICES` when every tick fits.
- **Also recorded:**
  - load time (compile, JIT, `@entry`) and `entry_units`;
  - the world FNV line;
  - the framebuffer FNV at each pose tick;
  - the 1-minute load average before every run.
- **Units.** The authoritative numbers come from the host JIT run. Every other platform must give the same units and
  hashes (the parity table). A difference is a bug to fix before any timing is used.
- **Warm-up.** Node first runs one full lap, reloads the cart cold (`ec_load(len, 1)`), then measures the second lap.
  The wasm interpreter tiers up independently of the cart. Native runs are not warmed; each is repeated 3 times and
  the median is quoted with the range.
- **Real budget.** Every run uses 1,000,000 units. The only exception is `node_bench.cjs --budget`, which measures a
  whole-frame (`SLICES` = 1) unit count for A once. A trap at the real budget is a result: report the tick and the
  units.

### 7.2 Web modules under node

- **Harness:** `tools/blockspike/node_bench.cjs <module.js> <cart> [--ticks N] [--warm] [--budget B] [--dump t,t --out DIR]`.
  It grows from `console/spike/blocks/probe/node_probe.cjs`.
- **Environment:** `export PATH=/home/connor/emsdk/node/22.16.0_64bit/bin:$PATH`.
- **Modules:** `web/console/ember_console.js` (wasm) and `web/console/ember_console_js.js` (wasm2js).
- **wasm2js runs** use the `_s8` variants (96 frames a lap), and each run is capped at about 2 minutes.
- **C** needs the spike branch's rebuilt modules (7.6). Before the rebuild, `vox_*` does not exist on the web.

### 7.3 Host x64 JIT

- **Build:**
  `cmake -S . -B build_spike -DCMAKE_BUILD_TYPE=Release -DEMBER_BUILD_POCKET_NATIVE=ON -DEMBER_POCKET_HEADLESS_ONLY=ON`,
  then `cmake --build build_spike --target console_run ember_pocket_native`.
- **Timing run:** `taskset -c 3 build_spike/console_run <cart> --backend jit --timing --ticks N --dump <pose ticks> --out DIR`.
  Exit 3 means it fell back to the interpreter, so the run is void.
- **Proxy run:** once per variant with `--backend interp`, as the native interpreter's proxy for the web.
- **Renders:** `--dump` writes 3x PPMs, and `pnmtopng` turns them into PNGs (7.7).

### 7.4 aarch64 under QEMU (parity, never speed)

- **Round 1** uses the preview build that is on the device:
  `EMBER_CONSOLE_JIT=1 qemu-aarch64 -cpu cortex-a35 -L ~/sysroots/debian-buster-arm64 -E LD_LIBRARY_PATH=$HOME/sysroots/debian-buster-arm64/usr/lib/aarch64-linux-gnu:$HOME/sysroots/debian-buster-arm64/lib/aarch64-linux-gnu /home/connor/ember-lang-ans13listen/build_ans13/console_run <cart> --ticks 144`.
  It prints `TIMING mean_ms max_ms` and the `fnv`.
- **The device command itself** (7.5) runs `ember_pocket_native` (SDL2). Under QEMU it also needs the stub libraries
  that `make_stubs` builds in `console/linux/test_qemu_oldglibc.sh` (lines 65-129); prepend their directory to
  `LD_LIBRARY_PATH`. Section 2 ran it this way. Dry-run every new device command like this before handing it to the
  main session.
- **Round 2** uses the spike's device build `build_ans13_spike` (7.6), with the same command, `--backend jit`. First
  run `bash console/linux/test_qemu_oldglibc.sh --build-dir build_ans13_spike`; that script is safe to run.
- **Pass condition:** units and hashes equal the host's.

### 7.5 ANS13 (the main session runs this; do not SSH from an implementer agent)

**Binaries:**
- **Round 1 (A and B carts), with no rebuild:**
  - the preview binary already on the card, `ember_pocket_native_jit` (md5 `cc53cc2b`, prototype JIT);
  - the preview `console_run` from `/home/connor/ember-lang-ans13listen/build_ans13/console_run`. With
    `EMBER_CONSOLE_JIT=1` it prints `TIMING mean_ms max_ms`, with no p99.
- **Round 2 (all candidates):** the spike build, copied as `ember_pocket_native_spike` and `console_run_spike`, so it
  can never replace the user's playable binary.
  - Its `pocket_host.cpp` has a spike-only switch: `EMBER_CONSOLE_JIT=1` calls `ec_set_backend(0)` before the first
    load, and a `backend: jit-arm64` or `backend: interpreter (<reason>)` line goes to stderr (`ec_stat(16)`,
    `ec_backend_reason`).
  - Its `console_run` has `--backend jit --timing` (p50, p99, over 16.7).
  - Round 2 re-runs the A and B carts too, so every candidate is compared on one binary.

**Layout:** a new folder `/storage/roms/ports/blockspike/` holding the binaries, `scripts/` (the `bs_*.ember` carts)
and the logs. `/storage/roms/ports/emberpocket/` is not touched. Nothing is deleted on the device.

**Copy manifest** (host to device, all into `/storage/roms/ports/blockspike/`):

| Host file | Device name | Round |
|---|---|---|
| `/home/connor/ember-lang-ans13listen/build_ans13/ember_pocket_native` (md5 `cc53cc2b`) | `ember_pocket_native_jit` | 1 |
| `/home/connor/ember-lang-ans13listen/build_ans13/console_run` | `console_run` | 1 |
| `/home/connor/ember-lang-blocks/build_ans13_spike/ember_pocket_native` | `ember_pocket_native_spike` | 2 |
| `/home/connor/ember-lang-blocks/build_ans13_spike/console_run` | `console_run_spike` | 2 |
| `console/spike/blocks/carts/bs_*.ember` (the round's carts) | `scripts/` | 1, 2 |
| `carts.txt`, `ticks.txt`, `expected.txt` (`<id> <N> <fb_fnv> <max_units> <avg_units>`, from the host runs) | same | 1, 2 |

The card already holds `emberpocket_test/cjit_r1/console_run3` (plan_CONSOLE_JIT A.4). It prints `TIMING2` with a
p99, but it predates stack arguments: a cart with a function over 8 argument words falls back to the interpreter
there. Use it in Round 1 only for carts whose functions all fit 8 words, and only when its run is much faster than the
`EMBER_CONSOLE_JIT=0` run.

**Commands** (POSIX sh; `time` is the shell's). Export the variable instead of prefixing it, so busybox `time` works
too:

```sh
D=/storage/roms/ports/blockspike; cd "$D" || exit 1
S=$(mktemp -d)                                   # fresh saves dir for this batch; never deleted
{ date; uname -a; cat /proc/loadavg
  cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq
  md5sum ember_pocket_native_jit console_run scripts/*.ember; } > env.txt 2>&1
export EMBER_CONSOLE_JIT=1
for C in $(cat carts.txt); do                    # carts.txt: one cart id a line, from the results doc
  N=$(sed -n "s/^$C //p" ticks.txt)              # ticks.txt: "<id> <ticks for 2 laps>" (1536 * SLICES / STRIDE)
  for r in 1 2 3; do
    cat /proc/loadavg
    time ./ember_pocket_native_jit --headless --scripts-dir scripts --saves-dir "$S" --cart "$C" --ticks 0;  echo "rc=$?"
    time ./ember_pocket_native_jit --headless --scripts-dir scripts --saves-dir "$S" --cart "$C" --ticks "$N"; echo "rc=$?"
    ./console_run "scripts/$C.ember" --ticks "$N";                                                          echo "rc=$?"
  done > "run_$C.log" 2>&1
done
for C in $(cat carts.txt); do                    # JIT proof: 144 ticks on the JIT, then on the interpreter
  for J in 1 0; do
    export EMBER_CONSOLE_JIT=$J
    time ./ember_pocket_native_jit --headless --scripts-dir scripts --saves-dir "$S" --cart "$C" --ticks 144; echo "jit=$J rc=$?"
  done
done > jit_proof.log 2>&1
```

**Rules:**
- **Do not pass `--quiet`:** the `DONE ... fb_fnv=` line is the hash.
- **Exit codes:** every `rc` must be 0. 70 is a trap: record it with the tick.
- **JIT proof.** The preview binary prints `backend: jit (<id>)` from the environment variable before `ec_load`, so
  that line shows intent, not the result. The proof is the paired `EMBER_CONSOLE_JIT=0` run of the same cart. Its
  per-tick time must be at least 5x the JIT run's, and its `fb_fnv` after the same tick count must be equal; run the
  JIT side for 144 ticks as well if needed. In Round 2, `console_run_spike --backend jit` exits 3 on any fallback,
  and `ember_pocket_native_spike` prints `backend: jit-arm64` from `ec_stat(16)` after the load. Round 2 uses
  `console_run_spike` with `--backend jit --timing` and `ember_pocket_native_spike` in place of the two preview
  binaries.
- **ms per tick** is `(real(N) - real(0)) / N`, using the median of the 3 repeats. Round 2's `console_run_spike`
  gives the p99.
- **Hashes:** `fb_fnv` after N ticks (and after 144 in the proof runs) must equal the host's value in `expected.txt`
  for the same cart and tick count.
- **Optional, for the user:** a windowed run in manual mode through a ports script, with the same command but no
  `--headless`, for a look on the real screen.

### 7.6 Building candidate C (spike branch only)

- **Commits.** Every commit that touches `console/core` or `console/native/pocket_host.cpp` for the spike has a subject
  starting with `SPIKE ONLY (not for merge):`.
- **Web modules.** `console/core` is a hashed input, so after the native lands:
  `source /home/connor/emsdk/emsdk_env.sh; export PATH=/home/connor/emsdk/node/22.16.0_64bit/bin:$PATH;`
  `bash tools/build_console_web.sh --no-test; bash tools/build_console_web.sh --fallback --no-test`. Then check
  `bash tools/console_inputs_hash.sh . wasm` and `... wasm2js` against `console/web_module_inputs.txt`, and commit
  the modules and the stamp on this branch.
- **Device build:**
  `cmake -G Ninja -S . -B build_ans13_spike -DCMAKE_TOOLCHAIN_FILE=console/linux/toolchain-aarch64-rk3326-oldglibc.cmake -DCMAKE_BUILD_TYPE=Release -DEMBER_BUILD_VST3=OFF -DEMBER_BUILD_POCKET_NATIVE=ON`,
  then `cmake --build build_ans13_spike --target ember_pocket_native console_run`. Then run the QEMU check of 7.4.
- **Not run on this branch:** `test_headless.sh`, `test_live_run.sh`, `test_qemu_aarch64.sh` and the web gate. The
  C commits never merge.

### 7.7 Renders

- **Source.** Every render comes from the host `console_run --dump` at the pose ticks. The parity table shows the
  device draws the same pixels.
- **Conversion.** PPM at 3x, then `pnmtopng`, into `docs/planning/block_game_spike/<variant>_<pose>.png`.
- **What gets made:**
  - one contact sheet per pose with every candidate side by side (ImageMagick `montage` or `convert +append`);
  - a strip of 8 consecutive frames during S2 for every `_k2` variant, to show the half-frame interlace;
  - edges off and on;
  - B at the shear clamp.
- **Size.** 16-colour PNGs are small. Keep the folder under about 3 MB.

## 8. Pass bar

A candidate passes on a platform when both gates hold over the whole flythrough.

| Gate | PASS-60 (`SLICES` = 1) | PASS-30 (`SLICES` = 2) |
|---|---|---|
| Units, every platform (identical) | max per tick at most 1,000,000 (no trap) **and** p99 at most 500,000 (half the budget left for the game) | the same per tick (a frame may cost up to 2x) |
| ANS13 JIT (the decisive platform) | p99 per tick at most 8.3 ms (half the tick) on the median of 3 runs. Ticks over 16.7 ms only as preemption noise (plan_CONSOLE_JIT 5.4: use the p99, never the max) | the same per tick |
| Web wasm under node, host x64 | p99 per tick at most 4 ms. That is half the page's 8 ms limit, which leaves 2x for a slower machine or a phone browser | the same per tick |
| Web wasm2js | **recorded, not a gate**. It "should" stay under the 8 ms page limit. A fail is reported for the user's decision, for example declining the game on the fallback module | - |
| Host x64 JIT | recorded (a sanity check; expected far under) | - |

- **Round 1 provisional pass.** Round 1 on the device has means only. A candidate passes there provisionally when its
  mean is at most 4.4 ms, which is 8.3 / 1.9, the worst p99-to-mean ratio in plan_CONSOLE_JIT 5.4. Round 2 confirms it
  with the p99.
- **Verdict per candidate:** PASS-60, PASS-30 or FAIL, separately for the device and the web (wasm). Readability is
  the user's judgement from the renders; the spike cannot settle it.
- **Recommendation rule:**
  - Recommend the simplest candidate that is PASS-60 on the device and at least PASS-30 on wasm.
  - If only C passes, recommend C and state its console API cost (9.7).
  - If a candidate passes the device but not the web, name that split plainly. Whether the game may be native-only is
    the user's decision.
  - If nothing passes, list the Step 0 fallbacks: a lower frame rate, a raised tick budget for this game (a console
    contract change), or the 2D side view.

## 9. Results doc: `docs/planning/BLOCK_GAME_SPIKE_RESULTS.md`

1. **Environment:**
   - commits of every binary and module;
   - host CPU and load averages;
   - node and emsdk versions;
   - device firmware, governor, frequency and load average;
   - the md5 of every binary on the device.
2. **Units table:** for each variant, units a tick (mean, p50, p99, max), `SLICES`, units a frame, `entry_units`, fits
   1M, and at most 500k at p99.
3. **Time tables**, one per platform (wasm, wasm2js, x64 JIT, x64 interpreter, ANS13 Round 1, ANS13 Round 2): ms a
   tick (mean, p50, p99, max, over 8.3, over 16.7), ms a frame, fps, load ms.
4. **Parity table:** world FNV, pose hashes and units on every platform, marked MATCH or DIFF.
5. **Verdict table:** PASS-60, PASS-30 or FAIL per candidate, for the device and the web, plus the wasm2js note.
6. **Renders:**
   - the eight pose sheets;
   - the fast-turn strips;
   - edges off and on;
   - B at the shear clamp;
   - one line per sheet on what reads well and what does not.
7. **Candidate C's cost if shipped:**
   - lines of C++;
   - size change of both web modules;
   - the calibrated charge and its ns-per-unit check;
   - the shipping steps: the plan_RETRO_CONSOLE 2.5 table, five new natives, the ABI note, the guide and IDE
     snippets, Market review of carts that use it, goldens, and the JIT post-native budget check of plan_CONSOLE_JIT
     Stage 2.
8. **Recommendation and the decision for the user,** with the fallbacks of section 8.
9. **Raw data:** TSV and logs in `docs/planning/block_game_spike/data/`.

## 10. Stages (Sonnet implements; one commit or more per stage)

| Stage | Work | Stop rule |
|---|---|---|
| S0 | `tools/blockspike/`: `make_variants.cjs`, `node_bench.cjs` (from the probe), `run_host.sh` (node wasm and wasm2js, `console_run` JIT and interpreter, QEMU parity, TSV into a `mktemp -d` dir), PPM to PNG | - |
| S1 | `src/` world, camera, table, path, manual mode, crosshair and target; a trivial flat-colour renderer to prove the harness end to end | world FNV equal on wasm, wasm2js, x64 and QEMU |
| S2 | A (3.A) | the half-day time box |
| S3 | B (3.B) | cave and overhang drawn correctly, or the artifacts recorded with renders |
| S4 | **Round 1 measurement:** host, node and QEMU for A and B; the device command list for the preview binary; first results commit with renders. **Send the pose sheets to the user right away (visible progress).** | - |
| S5 | C (3.C), `SPIKE ONLY` commits: the native, the web module rebuild and stamp, the pocket_host switch, the aarch64 build and the QEMU check | if `c160` is over 8.3 ms p99 on QEMU-derived estimates, still measure on the device |
| S6 | **Round 2 measurement:** all candidates on the spike build (host, node, QEMU, device commands) | - |
| S7 | final results doc, recommendation, TODO.md and ROADMAP updates | - |

- **Merging.** Merge-ready content goes on a docs branch: the plan, the results and renders, `console/spike/` and
  `tools/blockspike/`. None of that touches a hashed input. The `SPIKE ONLY` commits stay on `feat/block-game-spike`.
- **Bookkeeping.** After S4 and after S7, record the numbers in the ROADMAP section's Step 0 paragraph and in the TODO
  item. TODO items link ROADMAP anchors: re-map them when the ROADMAP grows.

## 11. Risks

- **The units model is static.** It charges untaken branches and whole callee bodies, so cart code can look expensive
  without running slowly, and cheap without running fast. The ns-per-unit column shows how units turn into time for
  each candidate. Do not trust units alone.
- **The two device JITs differ.** Round 1's prototype JIT is not master's Stage 1 JIT. Round 2 re-runs A and B on the
  spike build, so the final comparison is on one binary.
- **The device is loaded.** EmulationStation was using about 70% of one core in plan_CONSOLE_JIT 5.1. Record the load
  average, quote medians and the p99, never the max.
- **Node is not a phone browser.** The 4 ms bar keeps 2x for slower machines. A browser check of the page's own
  "units and ms" readout can follow if the user wants it.
- **wasm2js is about 12x slower than wasm per unit** (section 2). It is recorded on `_s8` variants and fixed poses
  only.
- **The pinned palette has no green.** The palette in 4 is an original warm and slate look by construction, and its
  readability is for the user to judge on the renders.
