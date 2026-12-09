# Ember Pocket display frame set

All frames come from the repo's `build/console_run` (built at HEAD 60ffd6a, run read-only), seed 0xC0FFEE
(12648430, console_run's default), and are the console's real 160x144 framebuffer of palette indices.
Regenerate everything with `bash tools/display/frames/make_frames.sh`
(it first re-cuts the scratch carts from the repo's current homefire.ember with `carts/make_carts.py`, which fails
loudly if a patch anchor moved; another workflow is editing homefire.ember, so expect to re-cut).

## Files per frame

| File | What it is |
|---|---|
| `NAME.idx` | **the frame**: 23,040 raw bytes, row-major, 160 per row, y down, one palette index 0..15 per pixel, no header |
| `NAME_1x.png` | the same frame as an exact 160x144 indexed (P-mode) PNG with the 16-colour palette |
| `NAME.png` | a 6x nearest-neighbour view (960x864) with a label bar under it (so not pixel-exact in size: use `.idx` or `_1x.png` for data) |
| `NAME.run.txt` | the console_run command, its output (load line, `dump t=.. fnv=..`, `--watch` values) and an index histogram |

Shared: `palette.json` (index, name, hex, rgb, relative luminance, whether the FX shader glows it), `dump.py` (the
dump tool), `sheet.py` (labelled nearest grids), `make_frames.sh`, `carts/` (scratch carts), and the sheets
`home_compare.png` (5x: day, dusk, night, night_raw), `home_t3000_pair.png` (5x: the F3 frame with and without the
remaps), `last_ember_set.png` (5x: a, b, flash, hit) and `crate_strip.png` (6x crops of x 56..111, y 36..79).

### The dump tool
`python3 dump.py NAME CART TICK [--input SPEC] [--saves-in PATH] [--seed S] [--watch NAMES] [--label TEXT] [--scale K]`
runs `console_run CART --ticks TICK --dump TICK`, reads the 3x PPM (palette already applied), takes the top-left
pixel of each 3x3 block, maps RGB back to the index through `palette.json` (the 16 colours are distinct, so this is
exact), and **asserts that the FNV-1a of the recovered indices equals the fnv console_run printed** for that tick.
Every frame below passed that check; `hello`, `last_ember_t1800` and `last_ember_t3600` also reproduce the
repo goldens (console/tests/golden.txt) and `home_night_t3000` reproduces the headless F3 pin `20cdf305`.
Note: `--watch name[i]` in console_run reads 8 bytes at offset 8*i, so `u8[]` arrays come back packed 8 per value
(tmp/decode.py unpacks them).

## The frames

| Frame | Cart | Input | Tick | fnv | How it was made | On screen |
|---|---|---|---|---|---|---|
| `home_day` | homefire.ember (unmodified) | save `console/tests/fixtures/homefire_v1_day4_cot.txt` via `--saves-in`; `30:16,31:0` (A = CONTINUE) | 240 | a50aee96 | plain run | 15:17 day 4 (a rain day, `g_ev` 8); the 5x5 cottage: crate, workbench, cot (turned), armchair, rag rug, TIN LAMP, stool; Wick awake at the workbench (tile 3,0); rain; HUD + needs bar |
| `home_dusk` | `carts/homefire_dusk1100.ember` | same | 240 | 0f1a48c9 | clock jump: `g_min = 1100; g_night = phase_of(g_min); g_lkey = -1;` added at the end of `@entry` after the save loads; ~17 game minutes then run | 18:37 dusk (`g_night` 1): DUSK/CINDER glow band behind the walls; tiles away from Wick and the lamp in half light |
| `home_night` | `carts/homefire_night1250.ember` | same | 240 | fb163d7e | same jump with 1250 | 21:07 night (`g_night` 2): VOID sky, rain, moon icon, window `pal(TIDE, NIGHT)`; TIN LAMP lit (`lamp_off` 0); Wick awake at the workbench, his radius-2 pool lit; far corner dark |
| `home_night_t3000` | homefire.ember (unmodified) | same save; `30:64,31:0` (START) = the headless F3 script | 3000 | **20cdf305** (F3 pin) | a real 3000-tick run, no jump | 19:07 night (just past 19:00 = 1140), Wick asleep on the cot (`w_state` 3, object 2) with a Z bubble; crate and workbench dark, lamp pool lit |
| `home_night_raw` | `carts/homefire_night1250_raw.ember` | same as home_night | 240 | c0daec41 | the 1250 jump **plus** `pal_half()` and `pal_dark()` emptied and `shade()` returning `c` | the home_night state with every room tile drawn lit. Differs from home_night in 2,312 pixels, all inside the room (bounding box x 40..119, y 32..98). Differs from home_day only by: sky NIGHT->VOID (15,583 px), the window's TIDE->NIGHT (18 px, homefire.ember:2590, kept because it is not a remap of the light state), and the clock digits / sun->moon icon (top-left HUD) |
| `home_dusk_raw` (extra) | `carts/homefire_dusk1100_raw.ember` | same | 240 | f91f4d4e | dusk jump + remaps off | dusk sky band, room fully lit |
| `home_night_t3000_raw` (extra) | `carts/homefire_t3000_raw.ember` | F3 script | 3000 | 0da1c4fb | remaps off only (no jump) | the F3 state (same `g_min`, Wick asleep, same positions) fully lit |
| `last_ember_a` | last_ember.ember | `std` | 1200 | 60470e3c | plain run | play: heat-3 flame (FLAME..SPARK), trailing sparks, a "+50" popup, rain, hills, ground, a TIDE puddle |
| `last_ember_b` | last_ember.ember | `std` | 2700 | dc0e7a5d | plain run | steady play: heat-2 flame on the ground line, a puddle, the usual NIGHT sky |
| `last_ember_flash` (extra, transient) | last_ember.ember | `std` | 2517 | e6e6f736 | plain run | a lit frame of a lightning flash: the sky strobes SLATE for 4 of 5 ticks with one dark tick between (lit at 700, 701, 703, 704 and 2516, 2517, 2519, 2520 in this run): sky SLATE (20,218 px), clouds MIST, flame in the air |
| `last_ember_hit` (extra, transient) | last_ember.ember | `std` | 3200 | 9ad78165 | plain run | the red hit flash, 2 ticks on a hit and 4 on game over: `cls(CINDER)` (16,531 px), flame blinking (invulnerable) |
| `last_ember_t1800` (extra) | last_ember.ember | `std` | 1800 | d54e71b9 (golden) | plain run | the SNUFFED OUT game-over panel over the scene |
| `last_ember_t3600` (extra) | last_ember.ember | `std` | 3600 | 02ffd5dc (golden) | plain run | play, the flame hidden by the hit blink (`g_inv` 31) |
| `hello` | hello.ember | `hello` | 120 | 0a5150f3 (golden) | plain run | NIGHT background, FROST/FOG text, the AMBER/GLOW/SPARK spark sprite, STEEL status bar "FRAME 120" in AMBER |

`std` and `hello` are console_run's built-in scripts (console/tools/console_run.cpp:35-48); the frame-set flash and
hit ticks are transient extremes (a 4-of-5-tick strobe and a 2-tick flash), not typical frames.

### State at the HOMEFIRE frames (console_run `--watch`)

| Frame | g_min | g_night | Wick (w_state, w_obj, tile) | lamp_off | g_fstyle, g_wstyle |
|---|---|---|---|---|---|
| home_day | 917 | 0 | 2 (using), 1 workbench, (3,0) | 0 | 0, 0 |
| home_dusk (+ raw) | 1117 | 1 | same | 0 | 0, 0 |
| home_night (+ raw) | 1267 | 2 | same | 0 | 0, 0 |
| home_night_t3000 (+ raw) | 1147 | 2 | 3 (asleep), 2 cot, (1,3) | 0 | 0, 0 |

The raw carts also make `shade()` return its input (the task asked only for `pal_half`/`pal_dark`); with
`g_fstyle == 0 && g_wstyle == 0` here, `shade()` is never reached with a style remap, so that change has no effect
on these frames. Simulation state is identical with and without the remaps (same watch values, `w_hidden` 0).

### The room and its light state (decoded from `c_*`, `tlev`, `lmap`)

Room origin `g_ox, g_oy = 80, 56`, `g_n = 5`. Each sprite is drawn in the light state of its anchor cell (c_x1, c_y1).

| Item | Sprite at | Size | Cells (anchor = second) |
|---|---|---|---|
| 0 CRATE (S_K_CRATE) | (72,47) | 16x17 | (0,0) |
| 1 WORKBENCH | (80,49) | 24x23 | (1,0)-(2,0) |
| 2 COT (turned) | (40,58) | 24x22 | (0,3)-(0,4) |
| 3 ARMCHAIR | (56,52) | 16x20 | (0,2) |
| 4 RAG RUG (flat) | (64,72) | 32x16 | (2,2)-(3,3) |
| 5 TIN LAMP (light r1) | (104,60) | 16x20 | (4,0) |
| 6 STOOL | (80,61) | 16x15 | (2,1) |

`tlev` per tile (rows y 0..4, columns x 0..4; 0 lit, 1 half, 2 dark) and the static light map `lmap` (lamp only;
Wick's own light is added in `refresh_light`):

```
lmap (all frames)   home_day     home_dusk    home_night   home_night_t3000
0 0 0 1 2           0 0 0 0 0    0 0 0 0 0    1 0 0 0 0    2 1 2 1 0
0 0 0 0 1           0 0 0 0 0    1 0 0 0 0    2 1 0 0 0    1 0 1 2 1
0 0 0 0 0           0 0 0 0 0    1 1 0 0 0    2 2 1 0 1    0 0 0 1 2
0 0 0 0 0           0 0 0 0 0    1 1 1 0 1    2 2 2 1 2    0 0 0 0 1
0 0 0 0 0           0 0 0 0 0    1 1 1 1 1    2 2 2 2 2    0 0 0 1 2
```

So night here is a per-tile pattern of three levels around two light sources (the lamp at (4,0) and Wick),
not one global level.

### The crate (the user's note: its top should match its front at night)

S_K_CRATE (homefire.ember:713-731): top AMBER (`c`), left face FLAME (`a`), right face EMBER (`9`), outline and
slats CINDER (`8`). Read from the `.idx` files at the crate pixels still visible in home_day (the workbench covers
part of the right face):

| Crate part (px) | home_day (state lit) | home_dusk (lit) | home_night (half) | home_night_t3000 (dark) | *_raw |
|---|---|---|---|---|---|
| top AMBER (36) | AMBER | AMBER | AMBER | **EMBER** | AMBER |
| left face FLAME (25) | FLAME | FLAME | **EMBER** | **CINDER** | FLAME |
| right face EMBER (12) | EMBER | EMBER | EMBER | **CINDER** | EMBER |
| slats CINDER (51) | CINDER | CINDER | CINDER | **VOID** | CINDER |

This follows `HALF_MAP`/`DARK_MAP` (homefire.ember:2467-2468) exactly: AMBER is kept at half and only drops to
EMBER at dark, while FLAME/EMBER drop to EMBER/CINDER. Relative luminance of the top against the left face is AMBER:FLAME 3.1x by day,
AMBER:EMBER 8.2x at half (the top gets relatively brighter), EMBER:CINDER 4.3x at dark (the right face is EMBER by
day, so top:right face is 8.2x lit and at half). The root causes: one remap state per sprite (the anchor cell), and
`HALF_MAP` keeps AMBER while it darkens FLAME. See `crate_strip.png`.
