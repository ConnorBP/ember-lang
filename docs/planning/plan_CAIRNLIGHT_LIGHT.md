# CAIRNLIGHT: smooth light, block pictures far out, a real picture under water

Plan of 2026-12-26 for the builder. Three wishes: "pretty smooth lighting", "better under water shader with a distortion effect and god rays", "longer distance on shader
textures on blocks". Every technique below stands as a rough version in the cart on this branch (`console/carts/cairnlight/gpu.ember`), was looked at and was measured on the
handheld (a Mali-G31, **[H]**). What is left for the builder: section 7.

How it was measured: the whole picture as the player gets it (walk pass, the shader in one pass with the display's first, bloom, a 720 x 720 target), waited for with
`glFinish`, so the numbers are higher than a tour's. **The handheld's times wander: the same text came out at 13.2 and at 16.7 ms.** Only compare inside one run, old and new
in turn, several times, and take the median.

## 1. In short

| | today | rough version |
|---|---|---|
| land, 8 views of the day tour, median of 6 runs each [H] | 13.25 ms | 13.92 ms (+0.7; allowed +1.0) |
| under water, 12 views, mean / worst [H] | 16.98 / 18.9 ms | 13.1 / 15.7 ms (-3.9; +2 was allowed) |
| real tours, pictures a second in play [H] | 60 | 60 by day at 128 and 160, at dusk, at night with 48 lamps, forest at 160, the lake, the steep hill, under water |
| draw + present in those tours [H] | 12.9 to 13.8 ms | 13.2 to 14.1 ms |
| a block keeps its own family of colour (half of the pixels) up to | 52 blocks | 104 blocks |
| its texture keeps 60 % of its contrast up to | 80 blocks (stripes of the haze counted in), 1 % at 90 | 92 blocks |
| building the programs at the first start [H] | 2.72 s | 2.48 s while loading, 1.4 to 1.5 s half a second into the title, once per installed version |
| the game's own start, first time [H] | loading picture at 46 a second, steady 60 from second 14 | loading at 61, `sea` built in the title, steady 60 from second 12 |
| pixels that go A, B, A in a walk (8 walks) | 0.01 to 3.77 % | the same within 0.02 %, only turning on a high place 0.24 to 0.68 % (there is more to see) |
| chip against processor, 53 views | equal | equal but for at most 7 of 23,040 pixels in a view |

No new row in the options. PLAIN leaves out the beams and the net of light on the bed (and what it left out before).

## 2. What a player saw as short and stepped

- **The haze ate the pictures**, not `vox_skin`: it began at 24.8 blocks whatever the view distance, and its second step replaced every colour at once. From 56 blocks on 93 % of
  the pixels had lost their colour. The fade was three brightness steps, which showed as stripes on every hill.
- **The view distance itself costs next to nothing** [H]: 80 blocks 13.0 ms, 144 blocks 13.2, 176 blocks 13.2.
- **Sunlit land stood at the top of the scale**: by day the light adds up to 1.3 and was cut at 1.0, so corner shade and texel light vanished exactly where the sun shines.
- **Lamp light was brown dots of the screen's dither** on slate; dark colours (turf, slate) stopped getting brighter at their own full strength.
- Under water the walk alone cost 5 to 8 ms, because the map of heights counts water as solid.

## 3. The one idea behind it: light runs, hue steps

The picture has 16 colours but 100 steps of light. So every shader works out **how light a pixel is as one float (0 to 255) from the first line to the last**, and only at
the end divides by how light the chosen palette colour is. The **hue** comes from a table, always **at that very brightness**. A step of the hue is then hard to see, and there is no ring.

```shader
// b: how light the pixel is, 0 to 255; col its palette colour; f how much of it is haze (0 to 1); hc the haze's colour; spot 0 to 1, a hash of the place
b = mix(b, haze_light, f);
col = gl_tone[hc * 128 + min((f * 7.0 + spot) as i64, 7) * 16 + col] as i64;
if (b > (gl_tone[2048 + col] as i64) as f32) { col = gl_tone[2064 + col] as i64; }       // past its own full strength: the brighter neighbour
return deep(col, clamp(b * 100.0 / (gl_tone[2048 + col] as i64) as f32, 6.0, 100.0) as i64, dep);
```

- **The table** `GL_TONE` (112 numbers in `gpu.ember`) is made by `tools/make_cairnlight_tone.cjs` from the palette: for haze colour F, step k and colour c the palette colour
  nearest to the true mixture, at the mixture's own brightness; the colour itself and its family (greens, browns) are favoured, glowing colours are never taken. Rows: MIST, TIDE
  (the water, which takes red away first), SAND, TIMBER, EMBER, CINDER, and AMBER, which is no haze but "in a lamp's light" (red x 1.6, blue x 0.3).
- **Never work the table out in the game:** done in one tick it is over the tick's budget and the cart stops. The first rough version did that, and the picture tools did not see it, because they lift the limits.
- **`spot` lies still on the land**, not on the screen: `gl_spot(floor(h.at.x * q), ...)` with q = 8 (a texel) under 14 blocks, 4 to 28, then 1 (a whole block). Under water 8 up
  to 6 blocks, then 4; 8 throughout made three times as many pixels blink. The screen's dither (`dither`) stays only in the water seen from above.
- `gl_spot` is a hash of its own: `hash()` brings the console's whole noise into a program (6 KB of text).

## 4. The points of the brief

### 4.1 Under water: a program of its own, `sea`

`gl_draw` calls `shade(sea)` instead of `shade(land)` while the eye is under water. One call, one fused pass, 37.6 KB of text. `land` no longer knows the water from inside (52.8 KB, was 62.4).

| Part | Technique | Cost [H] |
|---|---|---|
| the walk | **engine**: the fourth byte of the map of heights holds the top of the ground without liquid; a walk pass that starts in liquid steps by it (`pass_walk`, `column_bytes`). Same hits to the bit | **-6.2 ms** for today's own picture (16.98 to 10.8) |
| bend | `vox_see` and `vox_ray` are asked at another pixel: no copy of the picture, distances and marks stay right | 0.1 ms |
| beams (god rays) | three sheets round the eye, no march | 1.9 ms |
| ceiling | a round window to the sky, mirrored dark water round it, the sun as a spot | in the rest |
| light on the bed | a net of two bent sines where the beam came through the surface, times `vox_sunlit` | in the rest |
| colours of the bed | section 3, row TIDE, f from the distance and a little from the depth | in the rest |

**Bend.** Whole pixels, up to 2.8 at the edges, none within 11 pixels of the middle, where one aims:

```shader
let amp: f32 = gl_bend * smoothstep(0.02, 0.55, mx * mx + my * my);                 // mx, my: -1 to 1 over the screen
let bx: f32 = clamp(floor(x + amp * sin(y * 0.11 + t * 1.5) + 0.5), 0.0, 159.0);
let by: f32 = clamp(floor(y + amp * 0.7 * sin(x * 0.085 + t * 1.2) + 0.5), 0.0, 143.0);
let d: vec3 = vox_ray(bx, by);
let h: Hit = vox_see(bx, by, gl_reach);
```

The hand, the bars and the texts are drawn afterwards and stay still. The marked block's outline is part of the bent picture and true where the crosshair is.

**Beams.** A beam is parallel to the sun, so all places at a fixed distance from the line "eye to sun" see it as a straight line. Three such sheets (2.2, 3.9 and 6.7 blocks) are
enough, and nothing has to be hidden by dither. `gl_shx`, `gl_shz` (worked out in the tick) are how far a beam goes sideways for a block down, bent by the water (1 to 1.33), so
beams stay steep in the evening. A `Hit` whose `at` is any place and whose `out` is zero asks `vox_sunlit` about that place: a raft or a rock above leaves a gap.

```shader
let vx: f32 = d.x - gl_shx * d.y;  let vz: f32 = d.z - gl_shz * d.y;               // the look, flattened along the beams
let s: f32 = rr / sqrt(vx * vx + vz * vz + 0.0001);                                 // where it meets the sheet of radius rr
let w: f32 = clamp((far - s) * 0.8, 0.0, 1.0) * clamp((tl - s) * 0.3, 0.0, 1.0);    // before what is seen, and fading out toward the surface
q.at = eye + d * s;
ray += w * smoothstep(0.6, 1.9, sin(px * 1.5 + t * 0.35 + 1.4 * sin(pz * 0.45 + t * 0.1)) + sin(pz * 1.7 - t * 0.28)) * vox_sunlit(q) * deeper_is_weaker;
```

**Ceiling.** Where the look meets the surface: `s = smoothstep(0.42, 0.80, d.y + 0.06 * swell)`; 1 is the window (light, TIDE at full strength, MIST on the crests), 0 the mirrored
dark water. It is one smooth brightness: no tiles, no ovals. The sun is a spot at `gl_wsun`, pulled about by the swell.

**The bed.** `f = 0.06 + 0.015 * depth + 0.072 * distance`: sand is sand beside you, grey blue at 6 blocks, water at 13. Blocks stay readable at 8 blocks.

### 4.2 Block pictures far out

- Reach by VIEW DISTANCE: **64, 128, 160** blocks (were 40, 80, 112), default 128. The save keeps its three old codes (140, 180, 212: `view_code`), so no save changes.
- `f = x * x * x` with `x = (far - 0.1 * reach) / (0.89 * reach)`: an eighth of the way half way out, under a half at three quarters. Only the last blocks take the horizon's colour.
- Land ends in the silhouette's colour (`far_c`, as before), **water in the sky's own**: a sea at sunset is no longer a black strip.
- The sky's hue and brightness are worked out once a pixel (`fc`, `fb`), for the sky in the look's direction, for land at the horizon. There were four copies of that text.
- **Engine:** a walk pass crosses 64 groups of 4 x 4 columns instead of 48 (`pass_walk`, `kSeeGroups`), otherwise 160 blocks have holes along the diagonal. A `walk` in a shader keeps its 48.
- `vox_skin`'s calm stays 1.2.

### 4.3 Smooth light

- **A soft knee instead of a cut:** `if (b > 0.6) { b = 1.25 - 0.4225 / (b + 0.05); }`. Below 0.6 nothing changes; at 1.3 it is 0.94, and the corners and texels show in the sun.
- **Warm light** is the AMBER row by seven steps, `min(warm * 10.0, 6.0) + spot`, instead of `warmed()` by the screen's dither.
- **The shadow's edge** is a quarter of a block soft (`kSunSoft` 6 to 4, `kSunSharp` 4 to 2 in `console_vox_sun.hpp`). 3 looked softer still, but then 3.24 % of the test's points differ from the exact ray; 3 % are allowed (now 2.87 %).
- The evening's gold and the shade's cooler hue keep their rules, with `spot` in place of the dither and with no light factor of their own (the brightness is kept by itself).

### 4.4 Water from above (2026-12-28, `gpu_water.ember`)

The first water was the product of two sines: equal ovals on a lattice. Now it is a mirror that its waves bend.

- **One sky.** The waves throw the look back and the one `sky_hue` / `sky_lvl` of a pixel is asked for that direction. Four flat tones by how much of the sky a slope shows (`Wave.tone`); the sun or the moon
  (`gl_shine`) lies on it where the thrown look meets it.
- **Length by the picture, not by the block.** `row` is how many blocks a row of the picture covers; the two ripples are 12 to 24 and 6 to 12 rows long and change over by halves (`o`, `f`). The long waves
  are gone where they are seven rows long. So nothing is finer than the picture, near or far.
- **One number for the kind of water**, `gl_wide` (`water_tick`): 64 places within 48 blocks, one looked at a tick. It only rules strengths (`gl_wind`, `gl_swell`), so nothing pops.
- **Foam lines** on wide water only: as wide as a pixel is across the crest (`c` in `water_waves`; seen along a crest a line of a fixed width in blocks was a thick bar), none within eight blocks.
- **Depth only tints**: four looks down the bent ray, each a small step of light, at a place the waves pull about (`sway`). A rule that cut the waves by depth was seen at once as a straight seam.
- **No folds.** A swell written as `1 - 2 * abs(sin)` has a slope that jumps at its crest: a crease across the river. `cairnlight_water_seam_test` looks for such jumps.
- **Price.** Water has a way of its own in `land`, beside the blocks' (no block picture, no sun, no shade of corners), and both meet before the sky, which stands behind the light and not before it: fewer
  numbers live at once. That gave back one to one and a half milliseconds and paid for the waves. One more number alive in `water_waves` can cost half a millisecond; measure every change in one cart that holds both versions.

## 5. Tried and dropped

| Technique | Number [H] | Why not |
|---|---|---|
| bending the finished picture in a second full pass with `pget` | +1.8 ms on land, +1.5 under water | the picture is no longer drawn in one pass; the light of a pixel drawn this tick cannot be read either. The gap (a `pget_light`: the chip has the number in the texture already) is not needed here; an open point for the shader system |
| beams as a march of 4 samples with the ordered dither | 3.1 ms | a crosshatch over the whole sea; 16 samples would look right |
| both looks in one program | builds in 4.2 to 4.4 s | building time grows faster than the text: two programs 2.48 + 1.41 s |
| half resolution, `@shader(2, 2)` | +1.9 ms | the chip still works out every pixel, only at the block's corner |
| reusing the picture before (`before_light`) | +1.5 ms | no fused pass while a cart reads it; and it smears when one turns |
| light worked out once a block face | not possible today | a grid's shader may not read the block world. The four light reads cost about 1.3 ms, so that is the most it could save, and the light inside a face would be flat again |
| the haze's hue by the screen's dither | | dots of another colour that crawl when one walks |
| the hue under water block by block | | sand and "stone" side by side near the eye: it looked like two kinds of block |
| leaving out the functions nobody calls (14 to 20 KB of a program's text) | saves 0.05 to 0.2 s of building | worth doing in the writer one day for the 64 KB limit, not for time (done 2027-01-01, `plan_GPU_SHADERS.md` 10.15) |

## 6. Traps

1. **Look at the loading picture's speed, too.** While the game loads, two pixels of `land` are drawn, but `vox_see` walks the whole screen for them: with `gl_reach` starting at 128 loading fell from 55 to 37 pictures a second. It starts at 2.0 and `gl_loading` sets it to 2.0 again at every loading (the title has set the whole view before another world is laid; found in review, `cairnlight_gpu_fix_test` reads the reach of the loading's call).
2. Every text that is shipped is measured (section "how"): two lines less can be slower.
3. `sea` is built by one 2 x 2 call in the corner of the title's picture (`gl_sea_t` 30), **after** `shade(land)`: a call that a later one covers is dropped by the console and builds nothing (the first rough version did that). Look for the line `SHADER 1 compiled` in the native program's output. Without it the first dive stands still for 1.4 s.
4. A clock that jumps needs up to 32 ticks until the sun map follows: do not photograph earlier.
5. A palette change: `node tools/make_cairnlight_tone.cjs`, then `node tools/bundle_carts.cjs`, then `node tools/build_web_carts.cjs`.

## 7. The order of building

| | What | Done when |
|---|---|---|
| 1 | Go through the rough shaders once: names, comments (the lines that still speak of three fog steps and of dither), `gl_hue` without its light nibble | same pictures, pins renewed |
| 2 | Tests that pin the old look: `cairnlight_wet_view_test` (the ceiling may be TIDE: the air meter has its own dark ground; "deeper is darker" for the same direction at the same hour), `cairnlight_gpu_fix_test` (the view under water is blue now, but not the open sky's picture) | both pass, and fail on the cart before |
| 3 | New `cairnlight_sea_test`: the bend (columns of an edge differ between two ticks at the screen's side, not within 11 pixels of the middle; HUD pixels never), the beams (light over the water changes by columns; under a raft of blocks it does not), the net on the bed, nothing of it with PLAIN | controls that must fail: `gl_bend` 0; `vox_sunlit` in the beams taken as 1; `gl_rays` 0 |
| 4 | New haze test: own colour family of the pixels between 80 and 88 blocks at the default setting at least 60 % (today 3, now 80), no step of the mean brightness over 6 of 255 between two neighbouring distances on a plain, blinking of a walk at most 0.1 % over the cart before | control: `f` replaced by three whole steps |
| 5 | Table: `node tools/make_cairnlight_tone.cjs --check` in the gate | control: one number changed |
| 6 | Engine: `shader_core_vox` has the fourth byte in its reference map; add a block that becomes a liquid (`heights_kinds_changed`), a wet walk against the walk without the byte (20,000 rays), a look of 160 blocks along the diagonal on both sides | controls: the byte not remade; 48 groups on one side only |
| 7 | `shader_gl_test`: add the scenes slope, bed, raft, evening and night under water; the view numbers in its text and in `tools/make_cairnlight_bench_carts.cjs` (64, 128, 160; the bench starts to play after 60 ticks of the title, so that `sea` is built) | chip = processor within 0.5 % |
| 8 | Guide `20-gpu-shaders.md`: `vox_see` at another pixel as a bend for nothing; 64 groups; walks under water are cheap; `vox_sunlit` for any place through a `Hit` of one's own; the shadow's edge; Cairnlight's two shaders | `node tools/embed_console_docs.cjs` |
| 9 | Records: `gl_counts` (one pass a picture on land as before; under water the same number), `jit_level0_golden`, the row of `docs_insert_fuzz_test`, `shader_pins` | renewed on purpose, with the reason |
| 10 | On the handheld: old and new in turn (six runs), all tours, the first start with an empty program store; then the web page with a module of its own | the table of section 1 holds |

**Status of the build (builder):** steps 2 to 9 are done, each test with the control that must fail (`cairnlight_sea_test`, `cairnlight_haze_test`, the liquid flip and the diagonal look in `shader_core_vox_test`, the tone table's `--check` in the gate). The under water ceiling now darkens with depth (the old "deeper is darker" check holds again). Step 1 is only the stale comments; `gl_hue` keeps its light nibble (the callers mask it off with `& 15`): taking it out changes the land's text, which means measuring the land again six times on the handheld, so it is left. Step 10: under water measured again on the handheld, four runs in turn (today's shader with the new walk 10.5 and 11.7 ms, `sea` 13.1 and 13.2, the start commit's 17.0); the land text was not touched, the web page and the fallback module were not run. The walks counted for shimmer stay the designer's numbers (no test: the pixels that go A, B, A in a walk need the picture tools, not the node module).

If time is left, in this order: hue row at the dusk's edge on water (EMBER specks between SAND and TIDE: let water take SAND or TIMBER only); creatures under water a step toward the water's colours (the hand's `HD_T_WATER` does it).

**Left out on purpose:** shapes of stairs and doors, new blocks, rules, saves.
