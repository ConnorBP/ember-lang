# Block game Step 0 renderer spike: results (2026-12-21)

**Textures and light** were prototyped on top of candidate C on 2026-12-22, with ANS13 times: `TEXTURES_AND_LIGHT.md` beside this file.

Branch `feat/block-game-spike`. Plan: `docs/planning/plan_BLOCK_GAME_SPIKE.md`. The game is our own original game in the genre; the block
names here (Ashloam, Greyrock, Tidewater, ...) are working names, not final art.

## 1. Summary (for the user's decision)

**The cart-side renderers do not fit. The native primitive does, on the host and on the web.** The ANS13 is the one platform not yet measured, and 160x144 may well fail the 8.3 ms bar there (section 7).

| Candidate | Best setting that fits the 1M-unit tick | Frame rate | wasm p99 per tick (bar 4 ms) | Verdict (web) | Device |
|---|---|---|---|---|---|
| **A** cart per-pixel DDA | 80x72, d16, 24 ticks a frame (11.4M units a frame) | **2.5 fps** | 44.5 ms | FAIL | not measured; units p99 750k, fps decides |
| **B** cart per-column spans | 80 columns, d16, 5 ticks a frame (2.6M units a frame) | **12 fps** | 31.4 ms | FAIL | not measured |
| B at 30 fps (`b80_d16_k2`) | needs 1.3M units a tick | 30 fps | - | **TRAPS at tick 27** (budget exceeded) | - |
| **C** native `vox_draw` | 160x144, d16, one tick a frame | **60 fps** | **2.9 ms** | **PASS-60** | not measured; may be 9 to 38 ms, i.e. may FAIL 8.3 ms (section 7) |
| C, 160x144 d24 | same | 60 fps | 3.86 ms (loaded host) | PASS-60, marginal | not measured; likely worse than d16 |
| C, 160x144 d32 | same | 60 fps | 4.89 ms | FAIL the 4 ms bar (under the page's 8 ms limit) | not measured; likely worse than d16 |
| C, 80x72 d16 / d24, 160x72 d16 | | 60 fps | 0.56 / 1.16 / 1.57 ms | PASS-60 | not measured; 80x72 d16 is about 2.6 to 11 ms and 160x72 about 5 to 20 ms on the same ratio: not shown to fit |

Why: a tick's unit budget is the binding limit for cart code, and on the web a cart unit costs about 22 ns. A cart-side raycaster
spends about 2,000 units a ray (80x72, d16); the native charges about 5 units a ray. At the same units, the native does a 160x144 frame in 1.8 ms
on wasm where cart code needs 420 to 1,200 ms a frame.

**Device caveat (read before deciding).** C's time is native code, so it does not follow the unit count. Scaling the host JIT frame
(1.0 ms for c160_d16) by the plan's own host-to-device ratio (0.29 ns a unit on the host JIT, 2.7 to 11 ns on the ANS13: 9 to 38 times) gives
**9 to 38 ms for 160x144 d16, which may well fail the 8.3 ms bar**. 160x72 (0.54 ms host, 5 to 20 ms) and 80x72 (0.29 ms host, 2.6 to 11 ms)
are **not shown to be comfortable** either. That ratio is for script code; tight C++ may sit at the low end, but nothing here measures it.
**Round 2 on the device should run before the user is asked to accept the API or to pick a resolution.**

Recommendation: **C**, if the device run supports it and the user then accepts one console API change (five `vox_*` natives, section 7).
The decision for the user is in section 10. Renders are in section 6.

## 2. Environment

- **Commits** (branch `feat/block-game-spike`): plan `ae2482b`, `6a9864b`; harness and carts A and B `b2ff0a9`; candidate C, web modules and stamp, `pocket_host` switch `a1ae450` (`SPIKE ONLY (not for merge)`). Results and renders: the commit after these.
- **Host:** AMD Ryzen 7 7700X (16 threads), performance governor. **The host was heavily loaded by other work for the whole run: 1-minute load average 19 to 38** (read from `/proc/loadavg` before each JIT run; in `data/jit_*_r1.log`). Every time number is therefore noisy, not a bound (wasm times moved by up to 66% between runs, for example c80_d16 0.39 to 0.65 ms; a few later pinned reruns on a quieter host, load 9 to 20, are marked as such); unit counts and hashes are exact. JIT runs were pinned with `taskset -c 3`; node runs were not pinned.
- **Node** 22.16.0 (emsdk), emscripten 6.0.4. Web modules for A and B: the committed master modules (`3a12698`). For C: the spike-rebuilt modules (`web/console/ember_console*.js` at `a1ae450`, stamp matches `tools/console_inputs_hash.sh`).
- **Binaries:** `build_spike/console_run` (host x64 Release, JIT `jit-x64`), `build_ans13_spike/{ember_pocket_native,console_run}` (aarch64 old-glibc toolchain; md5 prefixes `60c71746`, `4a262921`), preview `console_run` from `ember-lang-ans13listen/build_ans13` (A and B under QEMU).
- **Device (ANS13):** not measured by the builder (section 9).

## 3. What was built

- `console/spike/blocks/src/`: `tables.ember` (generated sine table and palette), `world.ember` (64x32x64 world: value-noise terrain, water at 8, hill to 24, a cave with a skylight and ore, an overhang with a 3-deep ledge, four trees, a 5x5 hut, 16x16 chunks with tops, column run lists for B), `camera.ember` (8.8 fixed point, table trig, the 6-station flythrough as a pure function of the path index, manual mode on START), `hud.ember` (crosshair, targeted-face outline from one 6-block ray), renderers `r_dda.ember` (A), `r_col.ember` (B), `r_vox.ember` (C), `main.ember`.
- `console/spike/blocks/carts/bs_*.ember`: the 17 measured variants (generated by `tools/blockspike/make_variants.cjs`; name `<cand><res>_d<dist>[_e][_k<SLICES>][_s<STRIDE>]`). A and B load on master builds; C needs the spike natives.
- `console/core/console_vox.inc` (145 lines of C++, `SPIKE ONLY`): `vox_dims`, `vox_mat`, `vox_cam`, `vox_look`, `vox_draw`.
- `tools/blockspike/`: `make_variants.cjs`, `node_bench.cjs`, `run_host.sh`, `run_qemu.sh`, `render_sheet.sh`, `make_renders.sh`, `make_device_lists.sh`, `collect.cjs`, `summarize.cjs`, `gen_tables.cjs`. `console_run` gained `--units-out FILE` (per-tick units and ms).
- The carts load and run on the native JIT headless on x64: `EMBER_CONSOLE_JIT=1 build_spike/ember_pocket_native --headless ...` prints `backend: jit-x64`, runs `bs_a80_d16_k24_s16` for 600 ticks in 0.148 s (6.2 s on the interpreter, same `fb_fnv=ff2b510d`). All 17 carts also ran under `console_run --backend jit` (exit 3 on any fallback never happened).

## 4. Method and deviations from the plan (read these before the tables)

- **K (ticks a frame) is chosen from the K = 1 frame cost.** Smallest K that keeps every tick under 900,000 units over the flythrough, with K dividing the row (A) or column (B) count where possible. That rule gives a p99 above the 500k gate for A and B, so they also FAIL the p99 <= 500k units gate at those K; a K that met it would be 1.5 to 2 times larger and slower still.
- **Flythrough sampling.** `_s<N>` advances the path N frames per frame, so a 2-lap run is short enough to measure: A uses s16 or s32, B s4, C s4. The poses are multiples of 16, so s32 cannot reach pose P7 (624): in the `a160*` carts the P7 image is path 608 (the tick rounds down), not 624. Unit and time distributions are therefore over a 4 to 32 frame sample of the path, not every frame.
- **Candidate B loads in 26 ticks** (`LOADT`): its column run lists are built in the first ticks, because building them in `@entry` would exceed the 10M setup budget (entry is 6.42M units without them). Those ticks are excluded from the statistics. 117 columns have more than 5 runs; the lowest runs are dropped (they are the ones hidden under the ground).
- **Edges** (`_e`) are implemented only in C (one shade darker within 1/8 block of a face edge). A and B have no edges; not measured.
- **Fog:** the far quarter of the view uses each face's next darker shade; the dither flag of C is implemented but not used by a measured cart. Ground beyond the view distance is drawn as sky colour (haze), so on hilltops the horizon is bare.
- **View distance** is a step cap, not a metric distance: A and C stop after `3 * DIST / 2` cell crossings, B after DIST blocks of depth. The distances are close but not identical.
- **Task bar for time:** wasm p99 <= 4 ms is judged on node on this loaded host. The page's own limit is 8 ms.
- **wasm2js** ran only up to each cart's first pose tick (17 to 432 ticks), not the lap; the numbers include its start-up.
- **Parity** (section 5) compares the frame hash at each cart's first pose tick P1, and the units of every tick up to P1, on every platform. The full lap was compared between the x64 JIT and the expected hashes only. **For C the lap-end hash is not a parity test:** all eight C carts end their lap on an all-sky frame (`a1247798`), and a cart with `vox_draw(w)` replaced by `cls(6)` ends on the same hash. C's parity evidence is the P1 hash (a frame with content) and the 144-tick hash (`device/expectedP1.txt`, `expected144.txt`), plus the per-tick units, which differ by the native's charge. Checked: the `cls(6)` cart gives `b1173939` with max 35,426 and avg 34,133 units at tick 17, against `e109a6f3`, 156,065 and 122,454 for the real c160_d16.

## 5. Tables

### Units (authoritative: host x64 JIT, run 1; every platform charges the same)

| Variant | K | units/frame (mean) | tick mean | p50 | p99 | max | entry_units | fits 1M | p99 <= 500k |
|---|---|---|---|---|---|---|---|---|---|
| a160_d16_k144_s32 | 144 | 46,189,646 | 320,761 | 278,215 | 508,323 | 513,647 | 6,421,056 | yes | NO |
| a160h_d16_k72_s32 | 72 | 23,092,076 | 320,723 | 275,649 | 508,323 | 513,225 | 6,421,056 | yes | NO |
| a80_d16_k24_s16 | 24 | 11,377,897 | 474,079 | 463,899 | 748,603 | 753,091 | 6,421,056 | yes | NO |
| a80_d24_k36_s16 | 36 | 13,707,400 | 380,761 | 384,030 | 718,686 | 723,390 | 6,421,056 | yes | NO |
| b160_d16_k9_s4 | 9 | 5,146,674 | 571,853 | 568,439 | 840,974 | 870,964 | 6,421,056 | yes | NO |
| b160_d24_k14_s4 | 14 | 6,845,923 | 488,995 | 510,576 | 858,121 | 908,986 | 6,421,056 | yes | NO |
| b80_d16_k2_s4 | 2 | 1,999,824 | 999,912 | 999,912 | 999,912 | 999,912 | 6,421,056 | TRAP at tick 27 | n/a |
| b80_d16_k5_s4 | 5 | 2,595,240 | 519,048 | 511,212 | 754,125 | 775,689 | 6,421,056 | yes | NO |
| b80_d24_k7_s4 | 7 | 3,424,115 | 489,159 | 510,842 | 858,486 | 891,560 | 6,421,056 | yes | NO |
| c160_d16_k2_s4 | 2 | 151,872 | 75,936 | 71,583 | 104,502 | 104,596 | 6,423,861 | yes | yes |
| c160_d16_s4 | 1 | 124,061 | 124,061 | 111,192 | 177,122 | 177,126 | 6,423,861 | yes | yes |
| c160_d24_e_s4 | 1 | 145,754 | 145,754 | 126,298 | 236,391 | 238,842 | 6,423,861 | yes | yes |
| c160_d24_s4 | 1 | 145,754 | 145,754 | 126,298 | 236,391 | 238,842 | 6,423,861 | yes | yes |
| c160_d32_s4 | 1 | 160,378 | 160,378 | 136,766 | 282,740 | 283,405 | 6,423,861 | yes | yes |
| c160h_d16_s4 | 1 | 78,946 | 78,946 | 72,773 | 105,257 | 105,331 | 6,423,861 | yes | yes |
| c80_d16_s4 | 1 | 56,392 | 56,392 | 53,813 | 69,382 | 69,414 | 6,423,861 | yes | yes |
| c80_d24_s4 | 1 | 61,818 | 61,818 | 57,802 | 84,104 | 84,735 | 6,423,861 | yes | yes |

### Time: host x64 JIT (median of 3 runs, pinned `taskset -c 3`, two laps)

Recorded only (a sanity check); noisy, see the environment section. **The C rows are the median of 5 pinned reruns (2026-12-21, host load 9 to 20, `console_run --backend jit --timing`; the means varied by under 2% across the 5)**, replacing the builder's loaded-host figures, which did not reproduce (c160h_d16 was 0.336 ms mean, 0.546 p99; it is 0.539 and 0.829; c160_d16_k2 was 0.359 and 0.662; c160_d24_e was 1.075). The A and B rows are the builder's median of 3.

| Variant | K | ticks | ms/tick mean | p50 | p99 | max | >8.3 ms | >16.7 ms | ms/frame | fps if every tick ran at this speed | load ms |
|---|---|---|---|---|---|---|---|---|---|---|---|
| a160_d16_k144_s32 | 144 | 6912 | 0.058 | 0.046 | 0.101 | 19.028 | 0 | 0 | 8.37 | 0.4 | - |
| a160h_d16_k72_s32 | 72 | 3456 | 0.133 | 0.054 | 3.214 | 8.714 | 0 | 0 | 9.55 | 0.8 | - |
| a80_d16_k24_s16 | 24 | 2304 | 0.093 | 0.091 | 0.160 | 6.926 | 0 | 0 | 2.23 | 2.5 | - |
| a80_d24_k36_s16 | 36 | 3456 | 0.102 | 0.079 | 1.077 | 7.343 | 0 | 0 | 3.66 | 1.7 | - |
| b160_d16_k9_s4 | 9 | 3456 | 0.101 | 0.093 | 0.138 | 8.135 | 0 | 0 | 0.91 | 6.7 | - |
| b160_d24_k14_s4 | 14 | 5376 | 0.234 | 0.083 | 8.139 | 28.188 | 27 | 2 | 3.28 | 4.3 | - |
| b80_d16_k2_s4 | 2 | - (traps at tick 27) | - | - | - | - | - | - | - | - | - |
| b80_d16_k5_s4 | 5 | 1920 | 0.084 | 0.083 | 0.117 | 4.146 | 0 | 0 | 0.42 | 12.0 | - |
| b80_d24_k7_s4 | 7 | 2688 | 0.091 | 0.081 | 0.130 | 12.174 | 0 | 0 | 0.64 | 8.6 | - |
| c160_d16_k2_s4 | 2 | 768 | 0.531 | 0.468 | 0.825 | 0.839 | 0 | 0 | 1.06 | 30.0 | - |
| c160_d16_s4 | 1 | 384 | 1.021 | 0.893 | 1.557 | 1.586 | 0 | 0 | 1.02 | 60.0 | - |
| c160_d24_e_s4 | 1 | 384 | 1.321 | 1.161 | 2.236 | 2.272 | 0 | 0 | 1.32 | 60.0 | - |
| c160_d24_s4 | 1 | 384 | 1.294 | 1.105 | 2.248 | 2.314 | 0 | 0 | 1.29 | 60.0 | - |
| c160_d32_s4 | 1 | 384 | 1.452 | 1.218 | 2.761 | 2.787 | 0 | 0 | 1.45 | 60.0 | - |
| c160h_d16_s4 | 1 | 384 | 0.539 | 0.478 | 0.829 | 0.868 | 0 | 0 | 0.54 | 60.0 | - |
| c80_d16_s4 | 1 | 384 | 0.287 | 0.260 | 0.447 | 0.450 | 0 | 0 | 0.29 | 60.0 | - |
| c80_d24_s4 | 1 | 384 | 0.351 | 0.307 | 0.611 | 0.618 | 0 | 0 | 0.35 | 60.0 | - |

### Time: host x64 ThinIR interpreter (proxy for the web; the first pose tick only)

| Variant | K | ticks | ms/tick mean | p50 | p99 | max | >8.3 ms | >16.7 ms | ms/frame | fps if every tick ran at this speed | load ms |
|---|---|---|---|---|---|---|---|---|---|---|---|
| a160_d16_k144_s32 | 144 | 432 | 5.903 | 6.174 | 13.592 | 14.221 | 0 | 0 | 849.98 | 0.4 | - |
| a160h_d16_k72_s32 | 72 | 216 | 5.715 | 6.242 | 15.247 | 19.375 | 0 | 0 | 411.46 | 0.8 | - |
| a80_d16_k24_s16 | 24 | 120 | 8.285 | 8.110 | 12.293 | 12.420 | 0 | 0 | 198.85 | 2.5 | - |
| a80_d24_k36_s16 | 36 | 180 | 9.342 | 8.362 | 23.278 | 23.783 | 0 | 0 | 336.32 | 1.7 | - |
| b160_d16_k9_s4 | 9 | 153 | 11.873 | 12.353 | 16.343 | 16.873 | 0 | 0 | 106.85 | 6.7 | - |
| b160_d24_k14_s4 | 14 | 238 | 21.746 | 21.759 | 34.167 | 44.447 | 0 | 0 | 304.45 | 3.3 | - |
| b80_d16_k2_s4 | 2 | - (traps at tick 27) | - | - | - | - | - | - | - | - | - |
| b80_d16_k5_s4 | 5 | 85 | 8.222 | 8.089 | 9.895 | 9.895 | 0 | 0 | 41.11 | 12.0 | - |
| b80_d24_k7_s4 | 7 | 119 | 9.027 | 8.639 | 14.189 | 17.857 | 0 | 0 | 63.19 | 8.6 | - |
| c160_d16_k2_s4 | 2 | 34 | 0.399 | 0.415 | 0.552 | 0.552 | 0 | 0 | 0.80 | 30.0 | - |
| c160_d16_s4 | 1 | 17 | 1.126 | 1.135 | 1.461 | 1.461 | 0 | 0 | 1.13 | 60.0 | - |
| c160_d24_e_s4 | 1 | 17 | 1.008 | 0.983 | 1.532 | 1.532 | 0 | 0 | 1.01 | 60.0 | - |
| c160_d24_s4 | 1 | 17 | 1.366 | 1.434 | 1.793 | 1.793 | 0 | 0 | 1.37 | 60.0 | - |
| c160_d32_s4 | 1 | 17 | 1.475 | 1.522 | 1.889 | 1.889 | 0 | 0 | 1.47 | 60.0 | - |
| c160h_d16_s4 | 1 | 17 | 0.410 | 0.407 | 0.539 | 0.539 | 0 | 0 | 0.41 | 60.0 | - |
| c80_d16_s4 | 1 | 17 | 0.391 | 0.383 | 0.480 | 0.480 | 0 | 0 | 0.39 | 60.0 | - |
| c80_d24_s4 | 1 | 17 | 0.448 | 0.457 | 0.548 | 0.548 | 0 | 0 | 0.45 | 60.0 | - |

### Time: web wasm under node (warm lap, cold reload, measured lap, two laps total)

Noisy: node was not pinned and the host was loaded; the same cart moved by up to 66% between runs. Read the means as indicative, not as bounds. A quieter pinned 5-run median (load 9 to 20) of the c160_d16 full tick is 1.135 ms mean, 1.66 ms p99 (against 1.822 and 2.900 above).

| Variant | K | ticks | ms/tick mean | p50 | p99 | max | >8.3 ms | >16.7 ms | ms/frame | fps if every tick ran at this speed | load ms |
|---|---|---|---|---|---|---|---|---|---|---|---|
| a160_d16_k144_s32 | 144 | 6912 | 8.299 | 7.324 | 15.692 | 29.991 | 2941 | 53 | 1195.11 | 0.4 | 309 |
| a160h_d16_k72_s32 | 72 | 3456 | 12.796 | 11.146 | 31.146 | 48.875 | 2275 | 784 | 921.29 | 0.8 | 497 |
| a80_d16_k24_s16 | 24 | 2304 | 17.580 | 14.884 | 44.504 | 64.755 | 2112 | 875 | 421.91 | 2.4 | 299 |
| a80_d24_k36_s16 | 36 | 3456 | 15.856 | 13.018 | 43.452 | 68.833 | 2560 | 1226 | 570.80 | 1.7 | 274 |
| b160_d16_k9_s4 | 9 | 3456 | 11.570 | 12.108 | 17.518 | 30.082 | 2995 | 102 | 104.13 | 6.7 | 318 |
| b160_d24_k14_s4 | 14 | 5376 | 14.493 | 12.137 | 34.013 | 53.252 | 4427 | 1556 | 202.90 | 4.3 | 640 |
| b80_d16_k2_s4 | 2 | 0 | - | - | - | - | 0 | 0 | - | - | - |
| b80_d16_k5_s4 | 5 | 1920 | 13.368 | 11.556 | 31.442 | 40.609 | 1836 | 291 | 66.84 | 12.0 | 373 |
| b80_d24_k7_s4 | 7 | 2688 | 8.568 | 8.081 | 14.843 | 20.148 | 1250 | 5 | 59.98 | 8.6 | 211 |
| c160_d16_k2_s4 | 2 | 768 | 0.660 | 0.633 | 1.216 | 1.287 | 0 | 0 | 1.32 | 30.0 | 179 |
| c160_d16_s4 | 1 | 384 | 1.822 | 1.726 | 2.900 | 3.579 | 0 | 0 | 1.82 | 60.0 | 193 |
| c160_d24_e_s4 | 1 | 384 | 2.434 | 2.192 | 3.881 | 3.924 | 0 | 0 | 2.43 | 60.0 | 276 |
| c160_d24_s4 | 1 | 384 | 2.352 | 2.067 | 3.856 | 3.952 | 0 | 0 | 2.35 | 60.0 | 268 |
| c160_d32_s4 | 1 | 384 | 2.746 | 2.384 | 4.886 | 4.897 | 0 | 0 | 2.75 | 60.0 | 282 |
| c160h_d16_s4 | 1 | 384 | 1.136 | 1.072 | 1.572 | 1.578 | 0 | 0 | 1.14 | 60.0 | 273 |
| c80_d16_s4 | 1 | 384 | 0.392 | 0.388 | 0.559 | 0.583 | 0 | 0 | 0.39 | 60.0 | 167 |
| c80_d24_s4 | 1 | 384 | 0.769 | 0.735 | 1.164 | 1.178 | 0 | 0 | 0.77 | 60.0 | 263 |

### Time: web wasm2js under node (up to the first pose tick only; recorded, not a gate)

| Variant | K | ticks | ms/tick mean | p50 | p99 | max | >8.3 ms | >16.7 ms | ms/frame | fps if every tick ran at this speed | load ms |
|---|---|---|---|---|---|---|---|---|---|---|---|
| a160_d16_k144_s32 | 144 | 432 | 187.354 | 175.899 | 552.583 | 594.201 | 432 | 432 | 26979.05 | 0.0 | 4893 |
| a160h_d16_k72_s32 | 72 | 216 | 211.147 | 188.953 | 455.374 | 535.571 | 216 | 216 | 15202.60 | 0.1 | 6292 |
| a80_d16_k24_s16 | 24 | 120 | 288.716 | 275.317 | 560.873 | 578.445 | 120 | 120 | 6929.19 | 0.1 | 6973 |
| a80_d24_k36_s16 | 36 | 180 | 228.990 | 224.715 | 431.238 | 721.678 | 180 | 180 | 8243.62 | 0.1 | 6227 |
| b160_d16_k9_s4 | 9 | 153 | 454.441 | 443.273 | 849.528 | 958.741 | 153 | 153 | 4089.97 | 0.2 | 3296 |
| b160_d24_k14_s4 | 14 | 238 | 275.589 | 247.378 | 529.548 | 548.625 | 238 | 238 | 3858.24 | 0.3 | 5875 |
| b80_d16_k2_s4 | 2 | 0 | - | - | - | - | 0 | 0 | 0.00 | - | 6476 |
| b80_d16_k5_s4 | 5 | 85 | 219.455 | 206.657 | 411.244 | 411.244 | 85 | 85 | 1097.27 | 0.9 | 5505 |
| b80_d24_k7_s4 | 7 | 119 | 130.751 | 131.420 | 193.411 | 207.677 | 119 | 119 | 915.26 | 1.1 | 4125 |
| c160_d16_k2_s4 | 2 | 34 | 9.528 | 7.986 | 60.326 | 60.326 | 12 | 1 | 19.06 | 30.0 | 4292 |
| c160_d16_s4 | 1 | 17 | 13.560 | 9.370 | 60.590 | 60.590 | 14 | 2 | 13.56 | 60.0 | 4151 |
| c160_d24_e_s4 | 1 | 17 | 21.667 | 16.965 | 101.955 | 101.955 | 17 | 10 | 21.67 | 46.2 | 4763 |
| c160_d24_s4 | 1 | 17 | 21.304 | 17.255 | 94.571 | 94.571 | 17 | 10 | 21.30 | 46.9 | 4602 |
| c160_d32_s4 | 1 | 17 | 25.929 | 18.697 | 101.909 | 101.909 | 17 | 14 | 25.93 | 38.6 | 4607 |
| c160h_d16_s4 | 1 | 17 | 8.107 | 5.265 | 50.465 | 50.465 | 1 | 1 | 8.11 | 60.0 | 3521 |
| c80_d16_s4 | 1 | 17 | 6.131 | 3.169 | 30.079 | 30.079 | 2 | 2 | 6.13 | 60.0 | 2644 |
| c80_d24_s4 | 1 | 17 | 11.230 | 7.335 | 46.034 | 46.034 | 5 | 3 | 11.23 | 60.0 | 4675 |

### Parity (world FNV, framebuffer FNV at the first pose tick P1, units of every tick up to P1)

| Variant | P1 tick | world FNV (JIT) | P1 fnv JIT | interp | wasm | wasm2js | aarch64 JIT (QEMU) | units JIT vs interp |
|---|---|---|---|---|---|---|---|---|
| a160_d16_k144_s32 | 432 | - | 3c4cc75b | MATCH | MATCH | MATCH | MATCH (qemu_preview.txt) | MATCH |
| a160h_d16_k72_s32 | 216 | - | 95ddefab | MATCH | MATCH | MATCH | MATCH (qemu_preview.txt) | MATCH |
| a80_d16_k24_s16 | 120 | - | 3f8ae8ea | MATCH | MATCH | MATCH | MATCH (qemu_preview.txt) | MATCH |
| a80_d24_k36_s16 | 180 | - | a5489812 | MATCH | MATCH | MATCH | MATCH (qemu_preview.txt) | MATCH |
| b160_d16_k9_s4 | 179 | - | b3b6eb7a | MATCH | MATCH | MATCH | MATCH (qemu_preview.txt) | MATCH |
| b160_d24_k14_s4 | 264 | - | bb7b39ae | MATCH | MATCH | MATCH | MATCH (qemu_preview.txt) | MATCH |
| b80_d16_k2_s4 | 60 | - | - | not run | not run | not run | not run | MATCH |
| b80_d16_k5_s4 | 111 | - | 650871ff | MATCH | MATCH | MATCH | MATCH (qemu_preview.txt) | MATCH |
| b80_d24_k7_s4 | 145 | - | 53973a64 | MATCH | MATCH | MATCH | MATCH (qemu_preview.txt) | MATCH |
| c160_d16_k2_s4 | 34 | - | e109a6f3 | MATCH | MATCH | MATCH | MATCH (qemu_spike.txt) | MATCH |
| c160_d16_s4 | 17 | - | e109a6f3 | MATCH | MATCH | MATCH | MATCH (qemu_spike.txt) | MATCH |
| c160_d24_e_s4 | 17 | - | d1e93312 | MATCH | MATCH | MATCH | MATCH (qemu_spike.txt) | MATCH |
| c160_d24_s4 | 17 | - | 1eea7a25 | MATCH | MATCH | MATCH | MATCH (qemu_spike.txt) | MATCH |
| c160_d32_s4 | 17 | - | 482bc99d | MATCH | MATCH | MATCH | MATCH (qemu_spike.txt) | MATCH |
| c160h_d16_s4 | 17 | - | 2870379f | MATCH | MATCH | MATCH | MATCH (qemu_spike.txt) | MATCH |
| c80_d16_s4 | 17 | - | 13914fce | MATCH | MATCH | MATCH | MATCH (qemu_spike.txt) | MATCH |
| c80_d24_s4 | 17 | - | 80f54476 | MATCH | MATCH | MATCH | MATCH (qemu_spike.txt) | MATCH |

For the C rows the P1 hash is the evidence of drawing (a frame with content); the end-of-lap hash `a1247798` is an all-sky frame and proves nothing about C (section 4).

World FNV: every platform traces `4114704182` in `@entry` (x64 JIT, x64 interpreter and `ember_pocket_native` headless in the runs; wasm and wasm2js in the node logs `data/wasm*_*.json`). The aarch64 hashes match at P1, which they cannot do on a different world.

### Verdict inputs

| Variant | fps (60 / K) | units gate (max < 1M, p99 <= 500k) | wasm p99 <= 4 ms | wasm p99 ms | projected ANS13 ms/tick at p99 units x 2.7..11 ns (NOT measured; A and B only: it is cart script time) |
|---|---|---|---|---|---|
| a160_d16_k144_s32 | 0.4 | FAIL | FAIL | 15.69 | 1.4 .. 5.6 |
| a160h_d16_k72_s32 | 0.8 | FAIL | FAIL | 31.15 | 1.4 .. 5.6 |
| a80_d16_k24_s16 | 2.5 | FAIL | FAIL | 44.50 | 2.0 .. 8.2 |
| a80_d24_k36_s16 | 1.7 | FAIL | FAIL | 43.45 | 1.9 .. 7.9 |
| b160_d16_k9_s4 | 6.7 | FAIL | FAIL | 17.52 | 2.3 .. 9.3 |
| b160_d24_k14_s4 | 4.3 | FAIL | FAIL | 34.01 | 2.3 .. 9.4 |
| b80_d16_k2_s4 | 30.0 | TRAP | - | - | n/a (traps) |
| b80_d16_k5_s4 | 12.0 | FAIL | FAIL | 31.44 | 2.0 .. 8.3 |
| b80_d24_k7_s4 | 8.6 | FAIL | FAIL | 14.84 | 2.3 .. 9.4 |
| c160_d16_k2_s4 | 30.0 | pass | pass | 1.22 | n/a (native time, see section 7) |
| c160_d16_s4 | 60.0 | pass | pass | 2.90 | n/a (native time, see section 7) |
| c160_d24_e_s4 | 60.0 | pass | pass | 3.88 | n/a (native time, see section 7) |
| c160_d24_s4 | 60.0 | pass | pass | 3.86 | n/a (native time, see section 7) |
| c160_d32_s4 | 60.0 | pass | FAIL | 4.89 | n/a (native time, see section 7) |
| c160h_d16_s4 | 60.0 | pass | pass | 1.57 | n/a (native time, see section 7) |
| c80_d16_s4 | 60.0 | pass | pass | 0.56 | n/a (native time, see section 7) |
| c80_d24_s4 | 60.0 | pass | pass | 1.16 | n/a (native time, see section 7) |

## 6. Renders (`docs/planning/block_spike/renders/`, 3x PNG, 16 colours, 812 KB in all)

Every render is from the host `console_run` JIT at the pose ticks; the parity table shows every platform draws the same pixels.
Pose sheets: panels are A 80x72, A 160x144, B 80, B 160, C 80x72, C 160x144 (all d16).

| Sheet | What it shows | Reading |
|---|---|---|
| `sheet_P1.png` (walk) | a lagoon shore, a tree canopy close up, the cliff | A and C agree pixel for pixel in shape. B matches in columns but its pitch is a shear, so the tree and cliff sit higher. |
| `sheet_P2.png`, `sheet_P3.png` (hilltop turn) | mostly sky | The hill is above the terrain and the view distance is 16: far ground is haze (sky colour), so the horizon is bare. A fog colour for far ground is needed in the real game. |
| `sheet_P4.png` (vista) | the same, a larger bare area | as above |
| `sheet_P5.png` (cave) | the tunnel, ore, the skylight and a rock ceiling | **B draws the cave and the ceiling correctly** (bottom faces and the interval list work). B shows a few thin dark seams between spans that A and C do not have. |
| `sheet_P6.png`, `sheet_P7.png` (overhang) | the ledge's underside over water | all three show the underside; B has a ragged underside edge (its columns are 2 px wide at 80). |
| `sheet_P8.png` (down and up) | the hut | A and C true pitch; B sheared. |
| `sheet_pitch_extremes.png` | pitch -200 and about +175 | **B cannot look down: the shear clamp (+-56 rows) puts the whole ground off the screen at -200** (it shows sky), and at +175 the image is a different picture. A and C are correct. This disqualifies B for free-look unless pitch is limited to about +-30 degrees. |
| `sheet_edges.png` | C at d24, edges off and on | edges make blocks readable (grid on the water, brick lines on walls); the water grid is strong at the pixel level. A taste call for the user. |
| `strip_turn_c160_k2.png` | 8 consecutive frames of the fast turn (8 yaw units a frame) at 30 fps with half frames (even then odd columns) | completed frames show no interlace artefact. The hilltop view is bare terrain, so this is a weak test of the interlace; a busier turn (S1 or S4) would be better. |

Per-variant pose images are `<variant>_P1.png` .. `_P8.png`; pitch extremes `_X1`, `_X2`. `b80_d16_k2` has no renders: it traps at the real budget.

## 7. Candidate C: cost if shipped, and the charge calibration

- **Code:** 145 lines of C++ (`console/core/console_vox.inc`) plus a 65-line generated sine table and 14 lines of registration and `pocket_host` glue. Both web modules grow: wasm 4,160,423 to 4,170,971 bytes (+10.5 KB), wasm2js 6,032,851 to 6,055,021 bytes (+22.2 KB).
- **Charge:** `(pixels >> 4) + (ray steps >> 2)`. The rule from the plan: a native must not cost more wall time per unit than interpreted script (22 ns a unit on wasm).
  **Calibration, native isolated.** The first calibration divided whole-tick time by whole-tick units (7 to 17 ns a unit). That is wrong in both terms: a tick also
  runs cart code that is not the native's. A copy of each cart with `vox_draw(w)` replaced by `cls(6)` (the same camera, slice and HUD work) costs 33,840 units a tick
  (16,384 of them the free slice charge) and 0.07 to 0.10 ms on wasm. Subtracting it, the native alone is (wasm, node, `--warm`, 384 ticks):

  | Cart | native units a tick | native ms a tick (quiet, pinned) | ns a unit, quiet | ns a unit, loaded |
  |---|---|---|---|---|
  | c160_d16 | 90,221 | 1.07 | 11.8 | 19 (builder), 21.6 (reviewer), 22 (my one loaded run) |
  | c160_d24 | 111,914 | 1.32 | 11.8 | about 20 |
  | c160_d32 | 126,538 | 1.46 | 11.5 | about 21 |
  | c160h_d16 | 45,106 | 0.60 | 13.3 | about 22 |
  | c80_d16 | 22,552 | 0.31 | 13.9 | n/a |
  | c80_d24 | 27,978 | 0.38 | 13.5 | n/a |

  "Quiet" is the median of 5 interleaved pinned runs (2026-12-21, `taskset -c 3`, host load 9 to 20; four of the five runs agree within 1%, the fifth ran 1.85 times slower: the host
  is noisy). "Loaded" is the same arithmetic on the builder's and the reviewer's loaded-host data. **So the native costs about 12 ns a unit when the host is quiet and 19 to 22 ns under load.**
  The 22 ns script rate was itself measured under load, so the comparison is fair only like for like, but **shift 2 sits at the 22 ns line with no margin on a loaded host.**
  The old "all under 22, so the rule holds" conclusion is withdrawn: shift 2 is marginal. Options: shift 1 (about twice the units: c160_d16 would charge about 210k a tick,
  max about 300k, still far under 1M), or a per-ray term (a ray costs the same wherever it ends, a pixel-only shift does not see it). With the plan's starting shift of 3 the units would be
  about 0.55 times as many, so the native would cost about 22 ns a unit when quiet and 35 to 40 under load: over the rule. The same rule must be checked on the device (net native ms a tick over net
  native units, against the cart-script ns a unit of Round 1); nothing here measures it. The x64 interpreter proxy "9 ns against 24 for script" in the first calibration was also a whole-tick figure and is not isolated.
- **Units:** 56k to 160k a tick for a full frame (p99 69k to 283k): the budget is not the limit for C; wall time is.
- **ANS13 estimate (not measured; the earlier "5 to 10 ms" and "80x72 or 160x72 likely fit comfortably" are withdrawn):** the native loop is about 1.0 ms a frame at c160_d16 on the host JIT
  (median of 5 pinned runs: 1.02 ms mean, 1.56 p99). The plan's own device figures are 0.29 ns a unit for script on the host JIT against 2.7 to 11 ns a unit on the ANS13: a 9 to 38 times ratio.
  Applied to the host frame that gives **9 to 38 ms for 160x144 d16, against the 8.3 ms bar: it may well fail.** On the same ratio 160x72 (0.54 ms on the host) is about 5 to 20 ms
  and 80x72 d16 (0.29 ms) about 2.6 to 11 ms, so **neither is shown to be comfortable**; only the 80x72 lower end clearly fits. The ratio comes from script code (memory-bound, branchy), and
  tight native loops often scale less, but there is no number for that on this device. The earlier projected-ANS13 column of section 5 (units times the script rate) does not apply to native time and
  is now n/a for C. **Round 2 on the device settles it, and should run before the user is asked to accept the API or to pick a resolution** (sections 1 and 10). If the cost is close to the bar,
  two easy wins are known: `vox_put` does a `memset` for every 1x1 pixel, and each ray does two 64-bit divides.
- **Shipping steps:** the plan_RETRO_CONSOLE 2.5 table gets five rows; ABI note; the guide and IDE snippets; Market review of carts that use it; goldens; the JIT post-native budget check of plan_CONSOLE_JIT Stage 2; a decision on the 16,384-unit slice charge (a 131 KB world would pay it every tick for any cart; TODO.md).
- **API cost to weigh:** the native fixes the world layout (`(x * sz + z) * sy + y`, one byte a block, at most 256 per axis) and the face colours (top, x side, z side; the bottom face reuses the z side). Fixed-function: no textures, transparency or lighting.

## 8. Optimisation record for A and B (time boxes kept)

A, 80x72 d16, frame cost at the first flythrough frames: naive probe 24.1M (planner) -> inlined step loop, per-row precompute, packed bounds test, early world-top exit, step cap 9.46M -> a table in a global slice (a `const` array costs about N units a lookup; a `u8[]` slice costs 3) and sign and abs by bit tricks 9.0M -> short-circuit step chain 8.0M. The worst frame of the flythrough (the vista) is 17.3M. One step costs about 120 units: the three-way axis choice is 58, the packed bounds test 20, the voxel load 15. Bit-mask step selection cost more (94) than the branches. The time box rule (over 5M after optimising) applies: A stops here.
B, 80 columns d16: first working version 5.4M a frame -> face pre-rejection against the open-row extent 2.76M; flythrough worst 3.63M.
Neither reached a frame budget: A needs about 24 ticks, B about 5.

## 9. Not measured, and why

- **The ANS13, Rounds 1 and 2.** Builder agents must not SSH to the device. The device commands, copy manifest and expected hashes are in section 11; the builds are ready (`build_ans13_spike`). Device verdicts are therefore PENDING; the table in section 5 gives only a unit-based projection.
- **Per-tick time on the ANS13 for A and B** follows from units; their problem on the web and in frame rate, not units, so a device run is unlikely to change their verdict.
- **Full-lap parity on slow platforms:** wasm2js and the interpreter ran only to the first pose tick; QEMU to the first pose tick (it is parity, never speed).
- **wasm2js laps:** too slow (a frame of A is about 7 to 27 s); recorded to P1 only.
- **A real browser or a phone browser:** node only.
- **Edges in A and B; textures, transparent water, lighting, day and night, entities:** out of scope or not implemented.
- **Pixel-exact A versus C comparison:** C's bottom face reuses the z-side colour and its fog uses a fixed darker rule, so frames differ slightly; the geometry agrees.
- **Window-mode manual flight on the device or the web page:** manual mode (START) is implemented and was not exercised by an input script.

## 10. Recommendation and the decision for the user

Rule from the plan: the simplest candidate that is PASS-60 on the device and at least PASS-30 on wasm. Nothing is proven on the device
yet, but on the web only C passes, and A and B cannot reach 30 fps on any setting (A 2.5 fps, B 12 fps; B at 30 fps traps).

- **Recommended: C**, `vox_draw` native, but **the device number comes first**: the web number is 1.6 to 3.9 ms a tick at 160x144, and the device may be 9 to 38 ms (section 7), which would fail 8.3 ms. Run Round 2 (section 11) before the user is asked to accept the API or to pick a resolution; 160x72 and 80x72 are not shown to fit either.
- **The user decides, after Round 2:** (1) accept the five-native console API change (section 7), (2) the internal resolution (80x72 is cheaper and may be needed on the device; 160x144 may fail there), (3) edges on or off, (4) look limits (B's shear is rejected for free look).
- **If the device run shows c160 over 8.3 ms p99:** use c160h (160x72 drawn 1x2) or c80 if their device times fit (not shown), the `memset` and divide fixes of section 7, a charge shift of 1 or a per-ray term for the calibration, or the C2 column renderer in C++.
- **Fallbacks if C is declined:** B at 80 columns, 12 fps, with a pitch limit of about 30 degrees; or the 2D side view; or a raised tick budget for this game (a console contract change; A would still need 11M units a frame).
- **Engine follow-up found:** slicing a global array is charged size / 8 every time (16,384 units for this world); recorded in TODO.md.

## 11. Device commands (the main session runs these; do not SSH from an implementer agent)

Files to copy are in `docs/planning/block_spike/device/` (`carts_r1.txt`, `carts_r2.txt`, `ticks.txt`, `expected.txt`,
`expected144.txt`, `expectedP1.txt`). `expected*.txt` rows are `<id> <ticks> <fb_fnv> <max_units> <avg_units>` (from the host x64 JIT, `console_run` output). All carts are `console/spike/blocks/carts/bs_*.ember`. Nothing under `/storage/roms/ports/emberpocket/`
is touched and nothing is deleted.

**Copy manifest** (host to device, into `/storage/roms/ports/blockspike/`):

| Host file | Device name | Round |
|---|---|---|
| `/home/connor/ember-lang-ans13listen/build_ans13/ember_pocket_native` (md5 `cc53cc2b`) | `ember_pocket_native_jit` | 1 |
| `/home/connor/ember-lang-ans13listen/build_ans13/console_run` | `console_run` | 1 |
| `/home/connor/ember-lang-blocks/build_ans13_spike/ember_pocket_native` (md5 prefix `60c71746`) | `ember_pocket_native_spike` | 2 |
| `/home/connor/ember-lang-blocks/build_ans13_spike/console_run` (md5 prefix `4a262921`) | `console_run_spike` | 2 |
| `console/spike/blocks/carts/bs_*.ember` (Round 1: A and B; Round 2: all) | `scripts/` | 1, 2 |
| `docs/planning/block_spike/device/{carts_r1,carts_r2,ticks,expected,expected144,expectedP1}.txt` | same names | 1, 2 |

Round 1 carts (`carts_r1.txt`): every `bs_a*` and `bs_b*` cart, with N from `ticks.txt`:

| Cart | N (ticks for 2 laps) |
|---|---|
| bs_a80_d16_k24_s16 | 2304 |
| bs_a80_d24_k36_s16 | 3456 |
| bs_a160h_d16_k72_s32 | 3456 |
| bs_a160_d16_k144_s32 | 6912 |
| bs_b80_d16_k5_s4 | 1946 |
| bs_b80_d24_k7_s4 | 2714 |
| bs_b160_d16_k9_s4 | 3482 |
| bs_b160_d24_k14_s4 | 5402 |
| bs_b80_d16_k2_s4 | 794 (traps at tick 27 "budget exceeded": that is the result; `ember_pocket_native` exits 70 with no DONE line, `console_run` exits 0 and prints the trap, so this cart's expected rows apply only to `console_run`) |

Round 2 adds the C carts (all N = 384 except `bs_c160_d16_k2_s4` = 768): `bs_c80_d16_s4`, `bs_c80_d24_s4`,
`bs_c160h_d16_s4`, `bs_c160_d16_s4`, `bs_c160_d24_s4`, `bs_c160_d32_s4`, `bs_c160_d24_e_s4`, `bs_c160_d16_k2_s4`.
The C carts need the spike binary (they call `vox_*`); the preview binary refuses to load them.

**Round 1 script** (POSIX sh, from the plan, with the preview binary):

```sh
D=/storage/roms/ports/blockspike; cd "$D" || exit 1
S=$(mktemp -d)                                   # fresh saves dir for this batch; never deleted
{ date; uname -a; cat /proc/loadavg
  cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_governor /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq
  md5sum ember_pocket_native_jit console_run scripts/*.ember; } > env.txt 2>&1
export EMBER_CONSOLE_JIT=1
for C in $(cat carts_r1.txt); do
  N=$(sed -n "s/^$C //p" ticks.txt)
  for r in 1 2 3; do
    cat /proc/loadavg
    time ./ember_pocket_native_jit --headless --scripts-dir scripts --saves-dir "$S" --cart "$C" --ticks 0;  echo "rc=$?"
    time ./ember_pocket_native_jit --headless --scripts-dir scripts --saves-dir "$S" --cart "$C" --ticks "$N"; echo "rc=$?"
    ./console_run "scripts/$C.ember" --ticks "$N";                                                          echo "rc=$?"
  done > "run_$C.log" 2>&1
done
for C in $(cat carts_r1.txt); do                 # JIT proof: 144 ticks on the JIT, then on the interpreter, each with a --ticks 0 baseline
  for J in 1 0; do
    export EMBER_CONSOLE_JIT=$J
    time ./ember_pocket_native_jit --headless --scripts-dir scripts --saves-dir "$S" --cart "$C" --ticks 0;   echo "jit=$J t0 rc=$?"
    time ./ember_pocket_native_jit --headless --scripts-dir scripts --saves-dir "$S" --cart "$C" --ticks 144; echo "jit=$J t144 rc=$?"
  done
done > jit_proof.log 2>&1
```

**Round 2 script**: the same with `ember_pocket_native_spike` and `console_run_spike` in place of the two preview binaries, `carts_r2.txt`
in place of `carts_r1.txt`, and `console_run_spike "scripts/$C.ember" --backend jit --timing --ticks "$N"` (exits 3 on any fallback;
prints p50, p99 and the ticks over 16.7 ms). The Round 2 JIT-proof loop reads `carts_r2.txt` and has the same `--ticks 0` baseline.
Add one loop for the C carts at their first pose tick (the only run where a C hash proves the renderer drew something):

```sh
for C in $(grep '^bs_c' carts_r2.txt); do
  P=$(sed -n "s/^$C \([0-9]*\) .*/\1/p" expectedP1.txt)
  ./console_run_spike "scripts/$C.ember" --backend jit --ticks "$P"; echo "rc=$?"
  ./ember_pocket_native_spike --headless --scripts-dir scripts --saves-dir "$S" --cart "$C" --ticks "$P"; echo "rc=$?"
done > p1.log 2>&1
```

`ember_pocket_native_spike` prints `backend: jit-arm64 (<cart>)` or
`backend: interpreter (<reason>)` on stderr.

**What to check** (all from the plan, 7.5):
- Every `rc` is 0, except `ember_pocket_native` on `bs_b80_d16_k2_s4` (70, a trap, expected; `console_run` exits 0 there).
- `fb_fnv`, `max_units` and `avg_units` (the `ticks=` line of `console_run`) after N ticks equal `expected.txt`; after 144 ticks `expected144.txt`; at P1 `expectedP1.txt` (JIT and interpreter runs both). **For the C carts the lap-end rows of `expected.txt` all carry the same sky-frame hash `a1247798` and prove nothing about drawing**: judge C on `expectedP1.txt` and `expected144.txt` (distinct hashes), and on the units, which must equal the host's (a build that draws nothing charges about 34k units a tick, not 56k to 160k).
- **JIT proof, A and B only:** the `EMBER_CONSOLE_JIT=0` per-tick time is at least 5x the JIT run's, each as `(real(144) - real(0)) / 144` (the `--ticks 0` baseline removes load time and the 6.4M-unit `@entry`; without it the figure is wrong). **This check cannot pass for C**: nearly all of a C tick is native code that the interpreter runs at the same speed (host: bs_c160_d16_s4 1.06 ms a tick on the JIT against 1.14 ms on the interpreter net of baselines, 1.1x). For C the proof of the JIT is the `backend: jit-arm64` line and `console_run_spike --backend jit` not exiting 3.
- ms per tick = `(real(N) - real(0)) / N`, median of the 3 repeats. Quote medians and p99, never the max.
- For C also compute the isolated native cost (section 7): net native ms a tick over net native units, to compare with the script ns a unit measured in Round 1.
- Do not pass `--quiet`: the `DONE ... fb_fnv=` line is the hash.
- Optional, for a look on the real screen: the same command without `--headless` (manual mode: START toggles it, D-pad moves and turns, A/B rise and fall, SELECT+up/down pitches).

**Dry run done by the builder**: `bs_a80_d16_k24_s16` through the host `ember_pocket_native --headless` with `EMBER_CONSOLE_JIT=1`:
`backend: jit-x64`, 600 ticks in 0.148 s against 6.2 s with `EMBER_CONSOLE_JIT=0`, equal `fb_fnv=ff2b510d`. Every variant also
ran its first pose window on the aarch64 JIT under QEMU (parity table).

## 12. Raw data

`docs/planning/block_spike/data/`: `variants.txt`, per-variant `jit_*_r{1,2,3}.log` and `jit_*_r1.tsv` (tick, units, ms), `interp_*.log`,
`wasm_*.json`, `wasm2js_*.json`, `qemu_*.txt`, `tables.md` is folded into section 5. Regenerate with
`tools/blockspike/run_host.sh`, `run_qemu.sh` and `collect.cjs`.
