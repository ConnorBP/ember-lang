# GPU Shaders: a function for every pixel

A **shader** is a function that works out one pixel. You write it in Ember, mark it `@shader`, and call `shade(name)`. The console runs it for every pixel of the screen (or of a rectangle) **on the graphics card**, in WebGL2 in the browser and in OpenGL ES 3 on the handheld. You do not write GLSL and you do not touch a graphics API: the console turns the function into a shader for you. Where there is no GPU it runs the same function on the CPU, pixel by pixel; for an ordinary shader the picture is the same (see the end of section 2), but a heavy one (the block world) cannot run there and the screen says so.

![plasma, water, warp, cave](img/plasma.png)

## 1. The smallest shader

```shader
global t: f32 = 0.0;

@shader
fn plasma(x: f32, y: f32) -> i64 { return 11 + (sin(x * 0.08 + t) + sin(y * 0.1 + t) + sin((x + y) * 0.05 - t)) as i64; }

@on_tick
fn tick() { t += 0.05; shade(plasma); color(7); cursor(4, 4); text("PLASMA"); }
```

- A shader takes the pixel's `x` and `y` (as `f32`) and returns an `i64`: a palette colour 0..15.
- `lit(colour, brightness)` returns a colour **and** a brightness 0..100 (the console's light plane), so a shader can light and fade.
- Return a negative number to leave the pixel as it was.
- `shade(name)` fills the screen. `shade(x, y, w, h, name)` fills a rectangle. Draw with `rect`, `text` and the rest **before** it, and the shader can read what you drew with `pget(x, y)`; draw **after** it for a HUD (`light(100)` keeps it bright).
- The shader reads your **globals** (`t` above) as they were when you called `shade`. A shader never changes anything: it only returns a colour.
- `frame()` in a shader is the tick of its `shade` call (passed as a uniform on the GPU, matching the CPU), so a pattern can move without a global of its own (`hash(x as i64, y as i64, frame() / 8)`). In game code of a cart with a `@shader`, `frame()` still returns the console's tick count (1 during the first `@on_tick`).
- Draw the picture a shader reads with `pget` again every tick (`cls`, then your drawing, then `shade`). `pget(x, y)` inside a shader takes integer coordinates with the camera offset subtracted (0 off screen) and reads the picture **as you have drawn it so far this tick**; from game code, `pget` never sees pixels drawn by a shader (it returns 0 for them). Without the `cls` each tick's call would need the one before it, and after 8 ticks the newest calls draw nothing (the log says `more than 8 shade calls in one picture`). To read **the picture of the tick before**, a glow that lingers, a trail, ripples or fire, use `before(x, y)` and `before_light(x, y)` (section 5g): no `cls` and no `@grid` needed.

## 2. What a shader may use

`f32`, `i64` and `bool`; `+ - * /` and comparisons; `if`, `switch` (with `default`, `|` and `..=` labels, labels that share a body, and `break`: it behaves as in the game, and the chip gets an if chain), `for` with fixed bounds (no `while`), `break`; `sin cos tan atan2 sqrt exp log pow abs min max clamp floor fract mix smoothstep`; `dither(x: f32, y: f32) -> f32` (8x8 Bayer ordered-dither threshold returning `(0.5..63.5) / 64.0` from the low 3 bits of truncated `x` and `y`, clamped to `[-1e9, 1e9]` on the CPU; also available in game code of a cart with a `@shader`); `frame() -> i64`; `pget(x: i64, y: i64) -> i64`; your own functions (not recursive). It may also use `vec2` and `vec3` with `+ - *` and `/`, `.x .y .z`, `dot cross length normalize dist`, and **structs** (also as results, and global structs read as uniforms).

Numbers in a shader are `f32`: write `-1.0`, `x * 0.5`, `2.0 * 3.0` or `c ? 1.0 : 0.0` as they are (`-1.0f` means the same). Whole numbers are 32 bits, as on the graphics chip: a sum, product, shift or negation that passes 2,147,483,647 wraps round (a hash does what you expect), a shift count is taken from its low 5 bits, and a float too big for an int becomes the biggest int. The CPU does the same, so both pictures agree.

A number that is not a number (`0.0 / 0.0`, `sqrt` of a negative) has no whole number: `as i64` of it is the lowest whole number, -2147483648, on the CPU and on the chips measured (see the list of limits at the end), but a chip is free to do otherwise, so test `x == x` before you cast if it matters. Where the CPU and the chip can differ: `sin(x)`, `cos(x)` and `tan(x)` take radians (`f32`) and are exact enough up to about 500,000 (past that, `sin` and `cos` give 0 on the CPU and `tan`, computed as `sin(x) / cos(x)`, gives `NaN`); `pow` of a negative number, `log` of a negative or zero, `atan2(y, 0)` and `tan` near its poles (`pi/2 + k*pi`) are undefined in GLSL and may give another answer on another chip, and dividing a whole number by zero: `a / 0` and `a % 0` give 0 on the chip and on the CPU alike and the pixel goes on (for `i64`; a `u8`, `i32` or other width still stops a pixel on the CPU, so write `as i64` first). A fraction is not whole numbers: `x / 0.0` is infinity, as on every chip.

Each pixel may cost about 8,000 steps outside its loops that can end early. The console tells you when a shader is over that, with the lines whose loops multiply. Write fewer loop turns, or give the loop a way out (section 5b).

## 3. Reading a world: `@grid`

Mark a global array `@grid(w, h, d)` and read it as `world[x, y, z]`. The GPU gets the array as a texture, and uploads only the rows that changed. Reads outside the grid give 0 (on the GPU and on the CPU alike). A cell is a `u8`: write `let tile: i64 = world[x, y, z] as i64;`. Change the array in `@on_tick` as you always do. (A plain `cells[i]` on a global `u8` array works too, but keep `i` inside the array: outside it the chip reads 0 and the CPU version stops the pixel.)

```shader
@grid(128, 48, 128) global world: u8[786432];
```

Two things to know about big arrays in game code (not in shaders): every `world[i]` costs about the array's size divided by 8 units of your tick's budget, so touch many cells through a slice: `let wd: u8[] = world[..];` and then `wd[x, y, z]` (the console reads the slice as the same grid). Spread a big change (a lava lake) over several ticks.

## 4. A block world in 190 lines of shader

`console/examples/voxel` is the Cairnlight island drawn this way. **walk.ember** is the ray walk, a small library you can read: `view` builds a camera, `ray(eye, x, y)` gives the direction of a pixel, and `walk(world, from, dir, reach)` steps from block to block and returns a `Hit` (block, face, how far, where on the face).

```shader
let eye: View = view(vec3(px, py, pz), turn, tilt, 70.0, 160.0, 144.0);
let d: vec3 = ray(eye, x, y);
let h: Hit = walk(world, eye.pos, d, 34.0);
```

**look.ember** is the `@shader` that colours what `walk` found: the block's 8x8 picture, sun shadows from a height map, light from the sky and from up to four lamps, water ripples, fog with an ordered dither, and the sky with its sun and stars. The game code (`main.ember`) flies the camera with both sticks, digs with A, places with B, and the same `walk` finds the block you aim at.

![the voxel cart](img/voxel_cart.png)

A smaller version, in one page, is `console/examples/shaders/voxel.ember`. The others there are `plasma`, `water`, `warp`, `cave` and `lagoon` (clear water, built up in section 6).

## 4b. The console's own block world in a shader

A game built on the console's block world (`vox_new`, `vox_set`, `vox_draw`) can draw it with a shader instead of `vox_draw`: further, and with its own light. The shader sees the world as a ready-made grid called `vox`; nothing has to be copied or declared.

```shader
@shader
fn land(x: f32, y: f32) -> i64 {
    let d: vec3 = vox_ray(x, y);                                // this pixel's ray, from the camera of vox_cam and vox_look
    let h: Hit = walk(vox, vox_pos(), d, vox_dist());           // the first block it meets
    if (h.id == 0) { return lit(6, 100); }                      // sky
    let b: f32 = 0.25 + 0.75 * vox_glow(h);                     // the world's own light, with soft corners
    return deep(vox_paint(h), (b * 100.0) as i64, vox_depth(h));
}

@on_tick
fn tick() {
    // ... move the camera with vox_cam / vox_look, change blocks with vox_set ...
    if (gpu() > 0) { vox_view(); shade(land); }                 // a graphics chip draws the world
    else { vox_draw(); }                                        // the CPU draws it, 160 x 72
    vox_at(x, y, z); vox_spr(64, 256, 256, 0);                  // sprites are hidden behind land by their distance, in both cases
}
```

What a shader may use:

| Write | Meaning |
|---|---|
| `vox[x, y, z]` | the block id there, 0 for air and for outside the world |
| `walk(vox, from, dir, reach)` | the first block along `dir` (one long), as a `Hit`: `id` (0 for none), `x y z`, `far`, `side` (0 top, 1 x faces, 2 z faces, 3 underside), `u v`, `at`, `out`. `dir` must be one long: write `walk(vox, from, normalize(d), 64.0)` when you build the direction yourself (`vox_ray` and `ray` already give one long; a longer or shorter one is walked, but the rule for cut-out textures near the eye reads the length and goes wrong). At most 192 cells, and it stops at the world's edge and above its highest block. Water is passed from inside water; a block with holes lets the ray through its clear texels |
| `vox_see(x, y, reach)` | the first block this pixel sees, as the same `Hit`: `walk(vox, vox_pos(), vox_ray(x, y), reach)` with the walk drawn by the console in a pass of its own before your colours (a smaller program for the chip; the same picture). The pass is drawn for the whole screen once for each `shade` call that uses it, and is counted so: keep it to one or two calls a picture. It saves the chip's time and costs the processor a little for every picture: measure. CAIRNLIGHT's land uses it (a third less time on the handheld's chip). The pass crosses 64 groups of 4 x 4 columns (a `walk` in a shader keeps its 48): a look of 160 blocks along the diagonal is covered. **Ask it at another pixel to bend the picture**: `vox_see(x + dx, y + dy, reach)` and `vox_ray(x + dx, y + dy)` read the same pass at a place beside this pixel, so a wave, a shimmer or a lens needs no second pass over the picture and no copy of it (a second pass with `pget` costs 1.5 to 1.8 ms on the handheld, this nothing); keep the HUD for after, it is drawn on top. When the eye is in a liquid the pass is cheap: it walks over the ground under the water (a fourth byte of the map of heights holds the highest block that is not a liquid) and stops at the surface, with the very same hits **The coarse start:** in the native program the chip first draws a pass of 20 x 18 pixels that asks the map of heights how far every square of 8 x 8 rays is surely free, and the walk starts there (the same picture, 0.8 to 1.6 ms less on the handheld; `EMBER_VOX_AIM=0` turns it off, `EMBER_VOX_AIM=1` asks for the processor's table instead, which is what the web page may use). In an endless world the table ends at the ready cells and, with the eye in a liquid, at the highest block that is not one. **Shapes** (stairs, slabs, panels) are tested in a second pass that is drawn only while one is in view, in bounded worlds, in endless worlds and over the far map alike |
| `vox_behind(x, y, reach)` | `vox_see` for a world with glass and ice (shapes 33 and 34). **Glass:** the hit is what lies behind it. The first pane within 10 blocks bends the look (Snell, 1.5), all others are looked through straight; it ends 48 blocks behind the first pane. The frame (the picture's texels that are not clear) is hit as a block, at every distance. **Ice:** a miss; draw it from `pane`. The `Hit` needs `panes` (0 to 3 clear blocks met) and `pane`, the first one: block in bits 0 to 6, side 7 to 9, texel 12 to 17, 26 a texel is at least a pixel wide, 27 the top row, 28 and 29 the place along the face's diagonal (for streaks); of ice also 21 an outer edge and 22 to 25 its texel's colour. On a miss `out` is the direction for the sky, and behind ice `at` lies a block deep in it: a copy of the hit in that cell with `side` 4 gives `vox_glow_sky` and `vox_glow_lamp` the light from behind. On the handheld a window costs 1 to 3 ms, a wall right before the eye 7, ice nothing |
| `vox_paint(h)` | the colour of the block's own picture at the hit (0 to 15), the same textures as `vox_draw`. Far away, or looking along a face, it is the texture's main colour, as in `vox_draw`. Call it before the next `walk` |
| `vox_skin(h, calm)` | the block's own picture at every distance, as one number: `s & 15` is the colour, bits 4 to 7 its light (use `vox_skin_light(s)` for it, 0.5 to 1.875, and multiply your brightness by it), `s >> 8` (0 to 255) a soft noise of the place in waves of 8 blocks, on walls in level layers, for loose stuff and plants; a built thing has 128 everywhere (a tower whose rows of blocks differ in light is a tower of stripes): multiply your brightness by `0.8 + (s >> 8) as f32 * 0.0013` and a meadow gets lighter and darker patches, a cliff its layers. A `calm` of 0 or less gives the picture itself. Near, the colour is the texel of the 8 x 8 picture. Farther away it depends on the block. **Built things** (bricks, boards, glass, crates: every block that is not loose) live by their lines, and keep them: smaller pictures made by the console, sizes 8, 4, 2 and 1 along u and along v separately, in which a row or a frame of one colour is a line and fills its cells (at most half of them), softer the more it is wider than it was; lines that both halves of a block hold (the courses of a wall of stone, two to a block) are not drawn in size 2, they are in its light: one of them in every block would be stripes a block high; the other cells take the most frequent colour of their texels. The last and the first texel of a block fall into one cell, so a frame is as wide in size 4 as in size 8 and nothing jumps. From about four pixels a block on every second joint is left, then the mean colour. A hole (`.`) the ray did not go through shows the main colour at three quarters of its light, so the frame of a pane is seen at every distance. **Loose stuff** (`vox_block(id, side, top, flags + 512)`: turf, loam, sand, snow, and `+ 4` leaves) has no lines to keep, only the shares of its colours: one texel stands for a spot of 2, 4, 8 texels and on to 32 blocks, and every block shifts the picture by a hash of its place, so a field shows its specks in the right number at every distance and never turns into one flat colour. A spot is cut in four where it stands when one comes nearer, so nothing jumps. Farther away the specks come nearer in light to the rest, the rare ones go, and a little of the second colour comes into the main one. **A cross** (a plant) keeps its four quarters, leaves over root. `calm` is the least width of a texel in pixels when the size changes (1.2 to 1.3 is calm; 0.4 shimmers when you walk). Each block changes size at a distance of its own, so there is no ring. The cells of the far map (`h.land == 1`) show the pictures of the very blocks they stand for. `vox_paint` stays as it was; a cart that does not call `vox_skin` costs nothing. Call it before the next `walk`. The console makes the sheets only for a cart that calls it (the look table is 256 x 560 bytes, `ec_vox_info(12)` rows) and remakes them when a texture, a block or the palette changes |
| `vox_skin_light(s)` | the light of a `vox_skin` number (or of a byte of your own table in its format: colour in bits 0 to 3, light in bits 4 to 7, `(8 + (n & 7)) << (n >> 3)` sixteenths, so you can pick a neighbour colour with the same brightness from a `u8` array). A float, 0.5 to 1.875 |
| `vox_glow(h)` | the light there, 0 to 1. `vox_glow_sky(h)` and `vox_glow_lamp(h)` give sky light and lamp light apart |
| `vox_clear(p, d, reach)` | 1.0 when nothing stands between `p` and `reach` blocks away along the climbing ray `d` (the sun), 0.0 when a block does or `d` does not climb. It is exact: a pillar throws its whole shadow. From inside liquid, liquid does not block. Call it after the pixel's `walk` has been read (it costs about as much as a second walk; its declared cost is 12,000) |
| `vox_light3(h, soft1, soft2)` | light and corner shade of the hit's face from four reads, as a `vec3`: `x` the sky's light, `y` the lamps' light (as `vox_glow_sky` and `vox_glow_lamp`), `z` the corner shade 0 to 1 (how much of the cells beside the face are blocks). Liquid and the two block ids `soft1` and `soft2` (0 for none) cast no shade. Declared cost 2,500. |
| `vox_ray(x, y)`, `vox_pos()`, `vox_dist()`, `vox_eye()` | the camera of `vox_cam`, `vox_look` and `vox_sky`: the pixel's ray, the eye, the view distance and a `View` |
| `vox_depth(h)` | how far the hit is along the look axis (what `vox_spr` measures), of the last `walk`. Give every land pixel a `deep` (fog and all), or sprites show through |
| `deep(colour, brightness, d)` | `lit` with a distance `d`, so sprites drawn after the shader are hidden where the land is nearer |

In the game:

| Write | Meaning |
|---|---|
| `gpu()` | 0: nothing draws shaders but the console itself (headless, a browser without WebGL2, a shader that did not build, a lost context): use `vox_draw`. 1: a graphics chip draws. 2: it does, but the world is still being sent (the first start sends it to each of the chip's three copies, about 8 MB each; 2 lasts until all three are complete): show a loading picture. Ask every tick; the answer can change |
| `vox_view()` | the camera of this tick is known, so `vox_spr` and `vox_pick` work without a `vox_draw`. Returns 1 when there is a world |
| `away(d)` | what is drawn next stands `d` away (1/256 block, like `vox_at`): land nearer than that covers it. `away(-1)` ends it. After `vox_view()`, `vox_spr` does this by itself. Among draws that carry a distance the nearer one stays, whatever the order they were drawn in |

Remember: the two pictures are not the same size. `vox_draw` makes 160 x 72 rays, each two screen rows high; a shader works out every pixel of the 160 x 144 screen (for the same look, ask `vox_ray(x, 2 * (y / 2) + 0.5)`). The world may be 128 x 48 x 128 or 256 x 64 x 256 (4 MB); rays end at the highest block, so a low world is quick.

The world goes up to the graphics chip by itself, only what changed: a block costs one 2 KB row of a texture (three copies are kept, used in turn), a lamp at night the rows its light touches (about 180 KB in a 128 x 48 x 128 world, spread over a few frames), a new 4 MB world 4 MB for the first copy and the same again for the others. After a big change the world is dark until `vox_relight()` returns 1, exactly as it is for `vox_draw`: keep the loading picture until then.

The walk goes by columns: besides the cells the console keeps a map of heights (the highest block of every column and of every 4 x 4 group, and the free gap under the largest overhang), always 256 x 320 texels whatever the world's size, and sends only the rows a walk can read, three copies like the cells (1 KB a row; a 128-wide world owes 160 rows). A ray whose numbers are broken (infinity, NaN, a start outside the world's columns or under its floor) finds nothing. When a frame has one full-screen `shade` call that reads no picture and may leave no pixel, the console draws it in the same pass as the screen's first display pass (the colour table, the light and the colour index come out of one run); the picture is the same to the bit, and `EMBER_NO_FUSE=1` turns it off for a comparison.

### Water in CAIRNLIGHT's `land` shader

`console/carts/cairnlight/gpu.ember` draws the water seen from above in clear steps, with the palette's one blue and its neighbours (TIDE, LICHEN, SLATE, MIST, FROST and the ground's own colour), and every edge is worked out from the exact cell and the exact hit position, never from a count of steps of a search (a search's steps move when the camera does, and the shore then blinks):

- **Depth decides the colour.** From the surface hit the shader reads up to four cells of `vox[x, y - k, z]` along the ray bent downward (water bends it toward the vertical) and counts the water above the first block it meets. The water stays water at every depth: TIDE in three steps of brightness (by day about 78, 62 and 46 of 100), light and clear where it is shallow, with the ground's own colour showing through as a sparse ordered pattern (one pixel in four next to the shore, one in eight a block further out). The ground's colour comes from a small table by block id (`vox_paint` only knows the block that was hit). The reads are independent of one another; PLAIN reads no depth at all and only brightens the half cell beside the land.
- **Foam at the shore.** Three reads of the cells beside the hit (the two on the near edges and the diagonal) give the exact distance to the nearest land, along an edge or round a corner, so two shores meet without a gap. The width breathes slowly and a soft noise cuts it into two flat steps (FROST, MIST); PLAIN has no breathing and no noise.
- **Waves and glints.** Two sines bend each other and drift one way; crests are lighter and rough, troughs smooth. A glint shows only on a crest, as a dot far away and as a crosshatch that opens the nearer it is. Everything thresholded fades to flat with distance, so a walk does not make the water blink. By night there is no glitter except near a lamp.
- **Cost.** A water pixel never walks to the sun (a shadow of a wave has no use) and reads no corner shade, so a view full of water costs less than the flat water it replaces.

### CAIRNLIGHT's two shaders: `land` and `sea`

CAIRNLIGHT keeps two programs, because a program may be 64 KB and one full of both looks builds slower than two: `land` for the eye in the air, `sea` for the eye in water (`gl_draw` calls one of them). `sea` is built half a second into the title by a call on 2 x 2 pixels in a corner, **after** the call for `land` (a call that a later one covers is dropped and builds nothing), so the first dive does not wait 1.4 s.

- **Light runs, hue steps.** The 16 colours are fixed, but light has 100 steps a pixel. Both shaders work out how light a pixel is as one float from the first line to the last (haze, lamps, the evening's gold all mix as numbers), and take only the *hue* from a table at the very same brightness (`gl_tone`, made from the palette by `node tools/make_cairnlight_tone.cjs`, checked by `--check`). A step of hue at equal brightness is hard to see: no rings in the haze. Do not work the table out in the game: in one tick it is over the budget. A soft knee (not a cut at 1.0) keeps the texels and corners visible in full sun.
- **Block pictures far out.** The haze begins at a tenth of the chosen view and rises with the third power, so half way out it is an eighth: blocks keep their colour family to about 100 blocks at the default 128. A hue change is placed by a hash of a spot that lies still on the land (an eighth of a block near, a whole block far), never on the screen, so a walk does not make it blink.
- **Under water** the bend is `vox_see` at another pixel (up to 2.8 pixels at the sides, none within 11 pixels of the middle), the beams are `vox_sunlit` on three sheets round the eye, and the net of light on the bed is a sum of two bent sines where the sun reaches. The option LIGHT = PLAIN leaves beams and net out.

A shader that returns `-1` leaves the pixel as it was, so a second full-screen shader can lay land over a sky shader (CAIRNLIGHT does: `console/carts/cairnlight/gpu.ember`).

## 5a. Coarser pixels: `@shader(w, h)`

`@shader(2, 2)` works out one value for every 2 x 2 block of the screen (taken at the block's top left corner), a quarter of the work for a soft look. Each number is 1 to 4. The chip and the CPU version agree exactly (`console/examples/shaders/mist.ember`). A picture whose shaders together are too heavy (more than 800 ms by the console's count) is drawn in 2 x 2 blocks by itself on the CPU version, from the last call that fits, and a call that still does not fit is left out; the log says which (how a chip draws such a call is the host's part, see plan_GPU_SHADERS 10.9) (`mist is drawn in pixels of 2 x 2, the picture may take 950 ms`).

## 5b. Loops with a way out

```shader
for (let mut i: i64 = 0; i < 600; i += 1) {
    ...
    if (zx * zx + zy * zy > 4.0) { return lit(1 + i % 14, 100 - i / 4); }
}
```

A loop with a `break` or a `return` may be long even when its worst case is over 8,000 steps: the console then counts its turns while they run. Each turn takes its steps off a budget of 32,000 for the pixel, the same numbers on the chip and on the CPU, and when the budget is gone every loop ends, so both stop at the same turn (`console/examples/shaders/mandel.ember`; a turn costs about a nanosecond on the handheld). The work outside such loops still has to stay under 8,000 steps. A loop that can need more than 32,000 gives a warning with its line.

The program written out in full has to stay under 20,000 steps and 64 KB of text: both sides of every `if` and `?:` count, and a helper counts once for each place that calls it. Helpers that call each other from both sides of a `?:` double the program at each level, so the message names the helper that is used most.

## 5c. Noise and hashes that are the same everywhere

```shader
let hills: f32 = layers(4, noise(x * 0.05, y * 0.05));                            // 0 to 1
if (hash(x as i64, y as i64, frame() / 8) % 200 == 0) { return lit(7, 100); }     // a sparkle: hash is 0 to 65,535
```

`noise(x, y)` and `noise(x, y, z)` blend random values, `perlin(x, y)` and `perlin(x, y, z)` blend random slopes; both give 0 to 1. `layers(n, noise(...))` (or `perlin`) adds `n` from 1 to 6 layers, each twice as fine and half as strong, scaled back to 0 to 1. `hash(a, b)` and `hash(a, b, c)` give a whole number from 0 to 65,535. `hills(seed, size, x, z)` and `hills3(seed, size, x, y, z)` are value noise on whole places (blocks) with a lattice of 2^size blocks, 0 to 65,535, as far out as 32 bits go; of the seed the low 27 bits count.

They are made of whole numbers (a 32-bit hash for the corners, the place between them cut to 1/4096 and blended with whole numbers), so the same `x` and `y` give the same bits on a graphics chip, in the browser and on the CPU, and a game can use them in `tick` to make the same land its shader draws (`console/examples/shaders/clouds.ember`). The names exist in a cart that has a `@shader`; a function of your own with the same name keeps its meaning. A screen on the handheld: `noise` 0.26 ms, 3D and `perlin` 0.43, four layers 1.1.

## 5d. Counting bits

`bits(m)` is how many of the low 32 bits of a whole number are set; `low_bit(m)` is the index of the lowest one, or -1 when there is none. GLSL ES 3.00 has neither, so the console writes them out for the chip (about 1.9 and 1.0 ns); the CPU uses its own. The same numbers on both (`console/examples/shaders/bitfield.ember`).

## 5e. The highest block of a column

`vox_top(x, z)` is the y of the highest block of the column (x, z) of the console's block world, -1 for none or outside the world. It is one read of the map of heights the console keeps for its ray walk, in a shader and in `tick` alike (`console/tests/shaders/vox_top.ember`), so a sun map or a walk over the land needs no `vox_get` loop.

**Running liquid.** A cart that lets a liquid run (`vox_flow`, see Ember Pocket, "Water and slag that run") can read how high it stands in the cell a hit is in: `vox_run(h)` is the height in eighths of a block (1 to 8) plus, in bits 4 and up, the way it runs (1 to 8, in eighths of a turn from +z), and 0 where nothing runs. The console draws the lowered, leaning surface itself in its second pass; a shader that wants to shade the flow (foam on a fall, a ripple that follows the current) asks `vox_run`. A shader that never calls it costs nothing.

## 5f. Endless worlds in a shader

A cart that calls `vox_endless` can draw its world with a shader. The window of 256 x 256 columns is sent to the chip by pieces of 16 x 16 columns (one rectangle of 1,024 x 16 texels each, the cells and then their light), only the pieces that changed, within the same budget as any world; after a lost context or a cart that starts again the pieces go up again. Places in the shader are counted from home, the window's corner: `vox_pos()` and `h.x`, `h.z` are about 128 to 271, so the single-precision numbers of the chip stay exact at any distance and the picture equals the processor's. `vox_home(0)` and `vox_home(1)` give home's x and z as the low 32 bits (a whole number): `h.x + vox_home(0)` is the true place in 32-bit wrap arithmetic. Walks (the first walk, the walk pass of `vox_see`, the sun walk of `vox_clear`) end at the square of the ready land round the eye (`vox_ready()`, cut by the console to what the chip's copy holds), so an unfinished piece is never seen; the reach should be at most `vox_ready()` or the view simply ends there, hide the edge with haze. The text for an endless world is a second program of the same shader (the text of a bounded world is unchanged); the console makes it only for a cart that asks `vox_endless`, about 1.6% larger (`console/tests/shaders_vox/endless_view.ember`: 30,913 bytes bounded, 31,406 endless). The far map and the horizon are drawn too (`@far`); a shader that hashes or animates by place (spots, waves, a lamp's flicker) must use the true place, `h.x + vox_home(0)`, and a wave must have a whole number of turns in 256 blocks (a multiple of `2 * pi / 256`) with the window's corner taken modulo 256 or 1,024, or it jumps every time home moves 16 blocks (Cairnlight's `land` and `sea` do so).

Two cautions from writing `endless.ember`'s look. A function of yours named like a word of the console (`dither(x, y)`, the ordered dither, is one: use it) is not a mistake on the processor, which runs your function, but the chip refuses the picture (its program defines the word too, "function redefined"): if a shader draws on the processor and fails on the chip, look at the names first. And a shader that reads `frame()` (the example's water moves with it) is compared with the processor's picture at one frame only: the example's test fixes the time, because the chip's run and the processor's run draw at different frames.

### Living light in CAIRNLIGHT: lamps that move, shade and sparks on the horizon

- **Looks by shape number.** `vox_block` flags with a shape number of 32 (glowing texels only), 36 to 39 (the top picture slides toward a side) and 40 to 43 (both) are one more row of the look table (row 173 of `vox_look`; the kind byte gains the bit 128, "glows by texel", which `vox_kind(h)` reports). The cart's `land` shows full strength where `(kind & 128) != 0` and the texel's colour is AMBER, EMBER or FLAME. The processor draws the same sliding picture (`frame() / 12` texels; where the flags name a speed, `n * 65536`, `frame() / n`: row 174 of the table), so the chip and the processor stay equal. What moves is the place the picture is read at, block and texel, so far away the smaller pictures of `vox_skin` move as one piece too, a texel of the 8 x 8 picture at a time. 36 to 39 are built things (a belt keeps its lines, until from about 50 blocks on it is one colour), 40 to 43 loose stuff (slag keeps its specks and flows at every distance).
- **`lamp_moving(x, y, z, reach, strength)`** (`console/carts/cairnlight/long_light.ember`) offers a lamp for this tick: its true place in 1/256 block, the reach in blocks, the strength 1 to 15. Up to twelve are held, the best eight by strength over distance (with a bonus for the lamps already shown, so none flickers) go to the shader as eight packed uniforms; a lamp that is not offered any more fades over eight ticks. A picture with no lamp pays nothing (the shader branches on their number). In the Long Land the lantern in the hand is the first lamp and sways a little. The light is warm (the same warm row of the palette), falls softly with the distance and a little "faces the lamp".
- **The far map has four bytes a cell** (texture 256 x 288 of RGBA8UI): the height, the block, how much sun reaches the cell and a lamp. The third byte holds, in two nibbles, how steeply the land rises toward the light along the cart's fixed azimuth (sixteenths, 0 to 15) for the light coming from the + side and from the - side; the core refreshes two rows of it a tick, only where a height within 60 cells has moved. The fourth is the light (16 times 0 to 15) of a lamp that stands in the cell: from a light block (emit 8 or more) in the cell's columns while its piece is in the window (kept, like the height and the block, when the piece leaves, and in the piece's saved record), or from bits 16 to 19 of what `@far` returns (`far(h, block) + (light << 16)`). A `Hit` that has a field `farx: i64` gets, for a far cell, the third byte in bits 0 to 7 and a bit 256 for a lamp (`>= 8`); it is 0 elsewhere. `land` compares the nibble with the light's height for the evening's shade behind hills, and shows a lamp cell as AMBER at full strength at night.
- **The far map goes up in thin rectangles.** The core keeps a log of the texels that changed; `ec_far_rects(seen)` answers with a row (a new row of cells), a column of the cell rows one texel wide and 256 high (a new column), or runs of single texels, and `-1` when the host's stamp is too old (the whole map goes up). Both hosts take them with `UNPACK_ROW_LENGTH` set to 256. At a walk it is about 2 KB a picture.
- **The text a driver gets is short.** It holds the functions your shader reaches, with no notes, no `#line` lines and no spaces, brackets or digits that change nothing; the limit of 65,536 bytes counts that text. Comments and line breaks in your cart cost nothing; names stay as they are and count. To read a driver's log, start a native build with `EMBER_GLSL_TEXT=long` in the environment (the text as it is written), or with `EMBER_GLSL_LINES` (the same with a `#line` for every line of the cart); the pins of `console/tests/shader_pins.txt` are of the short text.
- **Coarse start on the web.** The web page draws the coarse start of the rays (the first pass's `aim`) by the chip too: a 20 x 18 texture of R32UI, three targets in turn, as the handheld does.

### The horizon: `@far` and `vox_see`

A cart with an `@far` function (see Endless worlds on the Ember Pocket page) keeps a far map of 256 x 256 cells of 4 x 4 blocks, and `vox_see(x, y, g_view)` (the reach in a global `f32`, up to 480) shows it after the real blocks. The map goes to the chip as a texture of 256 x 288 texels of four bytes (the height and the block of each cell, the sun and a lamp, then the highest height of each 8 x 8 cells to jump over); only the rectangles that changed go up (see Living light above), and a lost context sends it all again. The walk pass for such a cart is a text of its own (`ec_see_glsl_far`): the near walk to a distance of 96 blocks (a pixel's dither moves the end by up to 12, so the join is a sprinkle), then a walk over the cells (a height field, 160 steps at most). On the processor the same code runs in C++ (`__vox_seefar`), and the pictures are equal as for any pass. `h.land` is 1 for a point of the far map; see the Ember Pocket page for what `h` holds then.


## 5g. The picture of the tick before: `before` and `before_light`

```shader
@shader
fn glow(x: f32, y: f32) -> i64 {
    let lamp: f32 = 120.0 - dist(vec2(x, y), vec2(80.0 + 60.0 * sin(t), 72.0 + 40.0 * sin(t * 1.7))) * 7.0;
    let kept: i64 = before_light(x as i64, y as i64) * 94 / 100;     // what this pixel had last tick, a little dimmer
    let b: i64 = max(lamp as i64, kept);
    return lit(9 + b / 20, b);
}
```

`before(x, y)` is the **colour** (0 to 15) and `before_light(x, y)` the **light** (0 to 100) that the pixel at `x, y` had in the picture the player was shown at the end of the tick before, with everything drawn on it: other shaders, sprites, text and the HUD. It takes the same coordinates as `pget` (so a camera moves both alike); outside the screen it gives 0 and 0. A pixel that had no light of its own (a plain `rect`, `spr` or `text` drawn without `light`) has light 100. The shader of a lingering glow keeps part of it and adds the new light; a trail copies a pixel from beside it; fire passes heat from pixel to pixel, and a tunnel (video feedback: every pixel takes what was a little nearer the middle, turned a little, so two bright dots spiral outwards) reads the picture at a moved place (`console/examples/shaders/glow_trail.ember`, `fire.ember` and `tunnel.ember`, each under 20 lines).

- **The first tick is empty**: before the cart has shown anything (the first tick, after a cart starts again, after a hot swap, a reset or a lost graphics context) every pixel was colour 0 at light 0, whatever was on the screen. A glow therefore starts dark; a fire starts from its embers.
- **It is what was shown, not what this shader drew.** A sprite or a line of text drawn over the glow is in the picture before, so a moving sprite leaves a trail in the glow: draw the HUD after `shade` and let the shader write the colour you want to keep, or read a pixel that the HUD never touches. A tick in which you left `shade` out shows the plain picture, and that is the picture before.
- **Every tick counts.** A cart that reads `before` is drawn after every tick, also when the game is slow and catches up with two ticks for one frame; the chip and the processor then show the same pictures. `cls` first is not needed (the shader makes every pixel it covers), and a call that covers only a rectangle is drawn once, in its own tick, and keeps its pixels while they show (it does not run again on later ticks with a new picture before).
- **Whole numbers decide.** The colour and the light are whole numbers, so a shader made of whole numbers (`fire`) gives the same picture, cell by cell, on the chip, in the browser and on the processor, for as long as it runs. A shader that decides a pixel with `sin` or a distance can differ in the last bit between a chip and the processor in a few cells; the glow of a feedback shader does not grow from it.
- **Where it works.** `before` and `before_light` exist inside a shader (and the functions it calls); the game cannot read the picture (5.2 stays true) and the message says so. The processor's version works the whole picture out after every tick, so a cart that reads `before` and runs without a graphics chip pays for a full picture each tick: keep it light. The fused pass (a single full-screen shader with no `pget`) is not used while a cart reads `before`.
- **Limits.** The console keeps one picture of 160 x 144 whatever the cart does (and one more for each call a tick that has not been covered), a call that reads `before` costs what any call costs (at most 8 a picture, 800 ms by the console's count for all of them), and `before` is one read of the texture. A cart cannot fill memory or time with it: it never grows, never reaches another cart's picture (every cart starts from nothing), and the pace of the chip and the work limit apply as to any shader.

## 5h. Grids a shader fills: `@grid(w, h) @shader`, `fill` and `name[x, y]`

A shader can fill a **grid of numbers** that other shaders, and the same shader on the next tick, read. This is how water that moves, falling sand, a heat map or any "every cell looks at its neighbours" game is made, on the chip and on the processor alike.

```shader
@grid(160, 144) @shader
fn height(x: i64, y: i64) -> i64 {                 // one call for every cell
    return height[x, y] + speed[x, y];             // `height[...]` inside `height`: what the grid held before this fill
}
@on_tick fn tick() { fill(speed); fill(height); shade(view); }
```

- **Fill.** `@grid(w, h)` above a `@shader` function that takes `(x: i64, y: i64)` and returns `i64` or `f32` makes a grid of `w * h` cells with that name. `fill(name);` in `@on_tick` (or a function it calls) fills it: the function runs once for every cell and what it returns is the new cell. A cell is one 32-bit number: a whole number (wrapped to 32 bits as everywhere in a shader) or an `f32`. There are no vector or struct cells: put two numbers in two grids (the pond keeps `height` and `speed`), or pack them into one whole number.
- **Read.** `name[x, y]` in any shader (a picture shader, another filler) gives the cell. Outside the grid it reads 0 (on the chip and on the processor alike, however large the number). In its own filler it gives what the grid held **before** this fill, so a cell can look at all its neighbours in the old state without a second copy. A grid you fill with `f32` is read as `f32`, a whole-number grid as `i64`.
- **Order.** Every `fill` of a tick runs first, in the order called, then the shaders of `shade` read the result: `fill(a); fill(b);` lets `b` read the new `a`, and a `fill` called after `shade` in the same tick still comes first. A fill is made once for every tick that runs, however many frames are drawn.
- **Zero.** Every grid is 0 in the first tick of a cart and again after a restart, a hot swap, a reset or a lost graphics context (the same moments as `before`, 5g); after a lost graphics context the native program makes a new context, sends the programs, the world and the pictures again and the grids start from 0 (the web host does the same); when that happens a second time while one cart runs, the processor draws the cart's shaders from then on. The console's pause screen keeps the grids and the picture before. A fill of a tick that did not run is not made up.
- **Not allowed** (the message says which line): the game reading a grid (`name[x, y]` outside a shader), a shader calling `fill`, `shade(name)` of a grid shader, `pget`, `before` or the block world inside a grid shader, a grid shader with other parameters, two `@grid` lines on one shader. (A negative result is a cell like any other; a grid's shader may read your `u8` arrays, so the game can put heat or walls into an array and the shader takes them up.)
- **Limits** (a cart that goes beyond them is refused when it loads, with the number in the message): sides from 1 to 1024, at most 4 grids, 4 MB of cells together (1024 x 1024 is exactly one grid), at most 8 fills in a tick (the others do nothing, and the log says so). The work of all fills counts against the same 800 ms a picture may take by the console's count; a fill that would take more on the chip is left out, and on the processor the fills and the picture share one budget of 1,500 million units, each cell of a fill costing a fixed 256 units on top of its work (so 8 fills of a 1024 x 1024 grid are over it at once, while the pond, the sand and a 160 x 144 grid stay far below): over it, the log says the picture is too heavy and the fills and shaders stop for the rest of the cart. The 800 ms is the same for fills and `shade` together. Each grid is two textures of `w * h * 4` bytes on the chip.
- **Same everywhere.** A grid of whole numbers is the same, cell by cell, on the chip, in the browser and on the processor, for as long as the cart runs. With `f32` cells a `sin` or a division can differ in the last bit between chips, and a grid carries that difference on (a shader that reads such a grid should not decide a whole number on it unless it rounds).
- **In the examples.** `pond` (two grids, `height` and `speed`; arrows and A throw a stone in) and `sand` (one grid of types; A pours sand, B builds rock) are at the top of the shader examples. Note that `@grid(w, h, d)` on a global array (section 3) reads the game's own array; `@grid(w, h)` on a shader function makes a grid the shader fills.

## 5i. Shadows: `vox_sun` and `vox_sunlit`

```shader
@shader
fn land(x: f32, y: f32) -> i64 {
    let h: Hit = walk(vox, vox_pos(), vox_ray(x, y), 64.0);
    if (h.id == 0) { return lit(1, 100); }
    let s: f32 = vox_sunlit(h);          // 1 in the sun, 0 in shadow, soft between
    return lit(9 + (s * 5.99) as i64, 100);
}

@on_tick
fn tick() {
    vox_sun(600, 700, 250);              // the direction toward the light, in thousandths
    ...
}
```

`vox_sun(x, y, z)` (an `i64` direction in thousandths, any length, y up) tells the console where the light is; it returns 1 once a map for that direction is ready. In `tick`, the console sweeps the world once a row at a time and keeps, for every line of the light, the height where its shadow ends and one band (a crown or an arch) that it passes under. The map is a texture of 512 x 256 numbers, three copies like the world, and `vox_sunlit(h)` reads it: one lookup, two lines mixed, whatever the world's size. A cart that never calls `vox_sunlit` pays nothing.

![the same test world lit from four directions](img/sun_map.png)

The test world (`console/tests/shaders_vox/sun_view.ember`) lit from four directions: the shade of every hit in dark red, light ground in cream, as the chip draws it and as the processor draws it (the two are the same pictures).

Rules for an author:

- Call `vox_sun` every tick, with the same direction while the light does not move. A map takes 2 ticks the first time, 8 when the land changed and 16 when only the light moved; a new direction in the middle of a sweep does not throw it away unless the light jumped more than 3 degrees from the tick before (then the map starts again and the old one is shown until the new is ready).
- Keep the azimuth (the direction around the compass) fixed while a day passes, and let the height of the sun change: a sweep is made along one direction, so a light that turns round the compass starts a new map all the time and the shadows crawl. A sun that rises and sets in one upright plane costs nothing extra. Give that plane as fixed whole numbers and move the height alone (`vox_sun(1000, h, 420)`, with the sign of both turned for the other half of the day): two numbers that are each rounded by themselves (`sx * 1000`, `sx * 420`) let the plane swing by a thousandth from sweep to sweep, and every shadow's edge goes there and back several times a second.
- A shadow may climb at most 48 blocks for every block it travels along the light, so a sun higher than about 88.8 degrees (within a degree or so of straight overhead) is treated as if it stood at that slope.
- Digging and building are seen: the changed rows are swept again within 8 ticks. (In an endless world this is so within 48 blocks of the eye; land that changes farther away, as the pieces that come in while one walks, is swept within 16.) A block redefined as liquid or as a cross (a plant) counts as a change of land.
- `vox_sunlit` can ask about any place, not only a hit of the walk: copy a `Hit` and set its `at` (and `out` to zero), then `vox_sunlit(q)` says whether the sun reaches that point. CAIRNLIGHT's `sea` samples it along three sheets round the eye for the beams of light under water, and a raft of blocks above leaves a gap in them.
- The edge of a shadow is a quarter of a block soft (the map's two limits, 4 and 2 sixteenths of a block); the tests allow 3 % of their points to differ from the exact ray.
- Water (a liquid block) and plants (a cross block) do not shadow; every other block does. The map says what a point of the face sees; for a face turned away from the light, multiply by your own `dot(h.out, light)` (the tests ask only faces that look toward the light).
- In an endless world the map keeps the home it was swept from, and each call carries the difference, so a window that slides under a walk does not move the shadows; outside the 256 x 256 window the answer is 1.
- On the processor and on the chip the same number comes out (the test draws both and compares them); the processor reads the map the call was made with, so two calls in one tick can have two different suns.

Proof: `vox_sun_test` (60 random worlds, 12 directions, 167,000 points against an exact ray walk, controls that sweep from the wrong side, leave the bands out, or move the lines by one), `shader_gl_test --only-sun` (the chip against the processor in 8 directions, after a dig, one picture a tick, a lost context, an endless world at the seam, 100 million blocks out and after a walk of 300 blocks, and four controls), and the same pictures on the web in `web_shader_vox_page` and `web_shader_endless_page`.

## 5. Limits

- At most 8 `shade` calls a tick, 4 `@grid` or `u8` arrays read by shaders (the sprite sheet that `sget` reads counts as one of the 4).
- Shaders read numbers only: no strings, no `u8[]` parameters except through `@grid`, and no writing to arrays or globals.
- A plain array read (`cells[i]`) outside the array gives 0, on the chip and on the processor alike (a grid shader's `name[x, y]` too). That holds while a pixel or a cell is worked out; the same read in the game stops the game as it always did, also inside a function that a shader calls as well. Other things still stop a pixel on the processor (a loop that runs out, a division by zero of a number that is not an `i64`); the cart's log (the page's and the native program's log panel) then names the shader, the line and the reason once (`shader 's' (line 1): stopped on the CPU at pixel 16,0 (line 5: ... division by zero): its pixel is colour 0`) and the screen says `A SHADER STOPPED AT LINE 5`. The same log says once, with the shader's name and line, when more than 8 `shade` calls (or fills) are made in one picture, when a shader is drawn in pixels of 2 x 2 or left out because the picture would take too long
- A whole number made from `NaN` is the lowest whole number (-2147483648) and from `+inf` the highest (2147483520 as a float), on the processor as on the chips measured (Mesa and the handheld's Mali); a chip is free to do otherwise for NaN, so a shader that must not depend on it checks `x == x` first.
- A shader leaves a pixel to the game's drawing by returning a negative number: write it as `-1` or as the returned value itself (`return a - b;`, `return t ? 0 - 1 : c;`, `let c = a - b; return c;`). The game's pixel is kept for every returned value that may be negative, and that costs the chip extra passes over the picture. So keep a plain colour plainly 0 or more: a number, `lit(..)`, a `u8`, `clamp(c, 0, 15)`, `max(c, 0)`, `c & 15`, a comparison, a choice, sum, product, quotient or `%` of such values, a `let` (not `mut`) of one and a helper that returns only such values are all seen as that. A global, a parameter, a subtraction or a `mut` variable is not. What is kept is what the game drew in the same tick; the picture of the ticks before stays only under a shader that says `-1` itself (call `cls` every tick, or up to eight pictures are drawn on top of each other).
- A function that both the game and a shader call gives the shader's value for a `NaN` cast (-2147483648) in the game too, where the game alone gave 0 before; and an `i64` divided by zero (`/` or `%`) gives 0 there in the game too, where the game alone stopped; a function only the game calls is unchanged. A global whole number past 32 bits reaches a shader as the nearest 32-bit number (-2147483648 or 2147483647), on both sides.
- `sget(id, x, y)` reads one pixel of a sprite (0 to 15, or -1 where it is clear or outside the sprite), the same pixels `spr` draws; the sprite sheet is sent as one of the 4 arrays a shader may read, and only the rows that changed. `before(x, y)` and `before_light(x, y)` read the picture of the tick before (5g); keep the colours in a global array of `u8` and read it with `name[i]`. Mixing `f32` and `i64` in a sum, or giving a `u8` cell to an `i64`, says where to write `as f32` or `as i64`.
- A cart with a very heavy shader (the block world) needs the GPU. Without one (a browser with no WebGL2, a lost context, a chip that cannot build the shader) the CPU gives up after the first few pixels that run over their budget, draws those pixels in colour 0 and writes `THIS CART NEEDS A GRAPHICS CHIP` at the top left of the screen.
- The chip builds a shader when it is first drawn, and the picture waits for it: about 6 seconds on the handheld for a block world of 43,000 bytes, a few milliseconds from the second start on, when the built program was saved. To compare two versions, start each in a cart of its own, twice, without saved programs: in a cart with four to six such shaders one of them took 20 to 29 seconds, and the same text 6 in another run.

The pictures of this page are in `docs/guide/40-console/img/` (the Docs panel shows their names).

## 6. Clear, painted water in six steps (LAGOON)

`console/examples/shaders/lagoon.ember` draws a shore, a bay and open sea, with no picture stored: the sand, the rocks and the waves are formulas, and the water is **clear**: you see the ground through it. It is built in six steps. Each step is a whole program that runs by itself in `console/examples/shaders/lagoon/` (`lagoon_1.ember` to `lagoon_6.ember`), seen from above so every picture can be checked; the last section stands the camera at the water. The palette is the same in all of them: colours 0 to 6 are the water from deep to shallow, 7 and 8 foam, 9 to 11 wet and dry sand, 12 and 13 grass.

**Step 1: depth decides the colour.** The ground is one function: above 0 it is land, below 0 it lies under water. The deeper, the darker, in flat steps of the palette.

```shader
fn ground(x: f32, z: f32) -> f32 {
    let beach: f32 = -(x + 1.6 + sin(z * 0.8) * 0.8) * 0.55;          // the shore swings in and out
    let isle: f32 = noise(x * 0.3 + 5.0, z * 0.3) * 8.0 - 5.6;        // islands further out
    return max(max(beach, isle), -3.2);
}
// in the shader: the colour from the depth
let depth: f32 = -g;
return clamp(floor(6.5 - min(depth, 2.1) * 2.5), 0.0, 6.0) as i64;   // 6 light and shallow ... 0 dark and deep
```

![step 1: depth](img/lagoon_1.png)

Check: sand and grass on the left, light water at the shore, a dark pool in the middle, an island with a beach. Every band has a hard edge.

**Step 2: two waves that bend each other.** A slow noise bends the coordinates of a faster one, so the crests never run straight. A crest is a little shallower and lighter.

```shader
fn swell(x: f32, z: f32) -> f32 {
    let bend: f32 = noise(x * 0.5 + t * 0.25, z * 0.5) * 1.6;
    return noise(x * 0.9 + bend + t * 0.7, z * 1.3 + t * 0.35) * 0.6 + noise(x * 2.1 + t * 0.9, z * 2.6 - bend + t * 0.5) * 0.4;
}
```

![step 2: waves](img/lagoon_2.png)

Check: the bands now wobble and drift (`t` grows in `tick`); the edge of the dark pool breathes.

**Step 3: foam in flat steps along the shore.** Foam comes from the exact depth at this very pixel, `-ground(x, z)`, and a noise cuts it into two flat steps (colours 7 and 8) with no blending. Do not decide a shoreline from the last step of a search or a march: it jumps as soon as the camera moves.

```shader
let edge: f32 = 1.0 - clamp(first * 1.7, 0.0, 1.0);          // 1 at the shore, 0 six tenths out
let foam: f32 = edge * 1.15 - noise(wx * 3.0 + t * 0.5, wz * 3.4 - t * 0.3) * 0.75 + 0.1 * sin(t * 1.4 + wx * 0.7);
if (foam > 0.42) { return 8; }
if (foam > 0.24) { return 7; }
```

![step 3: foam](img/lagoon_3.png)

Check: a ragged white band with a paler band outside it follows every shore, and the sand just above the water is a darker wet strip that comes and goes.

**Step 4: light on the shallow ground.** Where two noises cross, their difference makes thin bright lines, the sun's net on the sand under the water. `smoothstep(1.6, 0.4, depth)` fades it from full in the shallows to nothing in deep water.

```shader
fn dance(x: f32, z: f32) -> f32 {
    let a: f32 = abs(noise(x * 1.9 + t * 0.6, z * 1.9 + t * 0.2) - 0.5);
    let b: f32 = abs(noise(x * 2.3 - t * 0.4, z * 2.1 + t * 0.5 + 7.0) - 0.5);
    return clamp(1.0 - (a + b) * 5.0, 0.0, 1.0);
}
let glow: f32 = dance(wx, wz) * smoothstep(1.6, 0.4, depth);
```

![step 4: light](img/lagoon_4.png)

Check: light threads crawl over the shallow water, none over the dark pools.

**Step 5: the ground seen bent through the waves.** Read the ground not under the pixel but where the look really lands: the wave's slope (two more `swell` reads, a little to the east and to the north) pushes the spot sideways, more the deeper the water. The light lines and the depth then wobble with the waves, as through real water.

```shader
let sx: f32 = swell(wx + 0.12, wz) - w;                       // the wave's slope
let sz: f32 = swell(wx, wz + 0.12) - w;
let bent: f32 = clamp(first, 0.0, 1.6) * 0.9;
let depth: f32 = max(-ground(wx + sx * bent * 3.0, wz + sz * bent * 3.0), 0.0) + (w - 0.5) * 0.25;
```

![step 5: bent ground](img/lagoon_5.png)

Check: the edges of the deep pools and the light threads now ripple instead of drifting rigidly.

**Step 6: glints on the crests.** The sun only shows on a crest that tilts toward it (`sx * 5.0 + sz * 3.0 > 0.5`, and high enough). A solid glint close up would be a blob, so a crosshatch of dots cuts it up (`a % 3 == 0 || b % 3 == 0`, with `a` and `b` the two diagonals of the pixel).

![step 6: glints](img/lagoon_6.png)

Check: a few white dots flash on the dark water and disappear again; none in the shallows near the shore.

**The camera.** `lagoon.ember` has the same three ideas as the steps, `ground`, `swell` and `dance` (with other scales, because the steps look straight down on a map), and adds a camera: each pixel's ray is intersected with the water level, a short search with a way out (section 5b) finds land that stands above the water (`for` with a `break`, at most 17 turns), the beach is wet, dry or grass by the exact height, the sky is a few flat clouds from `layers(2, noise(...))`, and far away the water mirrors the sky. Glints widen their crosshatch the nearer they are. It runs at 60 pictures a second on the handheld's chip. Without a chip the same function runs on the processor and draws the same picture, but a desktop PC needs about 35 ms for one picture of it (the test machine: 36 ms; the chip: 3.4 ms): a game that must be fast on every machine keeps its water small, as the river of LANTERN CROSS (a strip of 160 x 48) and the moat of ROMI'S CASTLE (112 x 24) do.

![LAGOON](img/lagoon.png)
