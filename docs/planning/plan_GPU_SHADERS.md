# plan_GPU_SHADERS: real GPU shaders, written in Ember

**Status:** plan, 2026-12-22. Branch `feat/gpu-shaders` (a separate worktree, from `origin/master` `4fdf13db`).
Stage 0, the proof, is done and measured. A first build of stages 1 to 3 is on the branch (2026-12-22): `@shader`, `shade`, `lit`, `pget`, the maths names, the plan's messages, the GLSL writer, the CPU version, the native and web hosts; see `docs/ROADMAP.md` ("GPU Shaders, First Build") for what it covers and what is left (`vec2`/`vec3`, `@grid`, `view`/`ray`/`walk`, `soft`, `deep`/`away`, `vox`, `sget`, `noise`, bands, caches).

**What the user asked for** (2026-12-22): "What kind of simplified user friendly shader type api can we expose to our retro game engine to
make this voxel renderer possible in native ember?" and "To be clear I want ACTUAL gpu shaders, not multi core cpu calculation of visuals. How can
we expose some shader capability without the mess of raw native graphics apis".

**The answer in short.** A game marks an ordinary Ember function `@shader`. It takes a pixel and returns a palette colour. `shade(plasma)` draws it.
The console turns the function into a real fragment shader, sends along every global the function reads, and keeps the result on the GPU all the way to
the screen. The author never sees GLSL, buffers, uniforms, pipelines, contexts or uploads.

```ember
global t: f32 = 0.0;

@shader
fn plasma(x: f32, y: f32) -> i64 { return 11 + (sin(x * 0.08 + t) + sin(y * 0.1 + t) + sin((x + y) * 0.05 - t)) as i64; }

@on_tick
fn tick() { t += 0.05; shade(plasma); color(7); cursor(4, 4); text("PLASMA"); }
```

**The first customer is Cairnlight.** After playing it on the CPU renderer the user said (2026-12-22): "looking pretty decent. I think it needs a bit more view distance though and better
lighting". So the plan is shaped by that game: the whole 160x144 at a view distance of 32 or more, with a sun that casts shadows, soft lamps, water that catches the light and a sky that follows
the hour (1.1, 2.6, stage 5).

Contents: 1 the proof, 2 the API, 3 the compiler, 4 the hosts, 5 without a GPU, 6 safety, 7 stages and tests, 8 left out, 9 calls made and risks, 10 the system completed (2026-12-24: what is built next).

---

## 1. The proof: the voxel world by hand

`tools/gpu_proof/` holds the block spike's world as one hand-written GLSL ES 3.00 fragment shader: a ray walk through a 3D integer texture, 8x8
textures with a half-detail step, sky and lamp light with soft corners, face shading, fog, and an output of one palette index and one brightness per
pixel. The test world is 256 x 64 x 256 cells (4 MB). The top row of the picture is what the shader draws.

![the shader's pictures](gpu_shaders/proof_voxel.png)

**It is the same picture everywhere.** Twelve views, 23,040 pixels each, compared with Mesa's software renderer:

| Drawn by | Pixels with another colour | Pixels with another brightness |
|---|---|---|
| Mali-G31 (the ANS13) | 0 | 1, by one step |
| AMD Radeon, native and in Chromium (OpenGL and Vulkan) | 0 | 1, by one step |
| Chromium's software renderer (SwiftShader), WebGL2 | 0 | 0 |
| Control: fog starting at 0.74 instead of 0.75 of the distance | up to 154 in a view | up to 150 |

Against the spike's C++ renderer 0.3 to 6.6% of pixels differ, because the fog here goes by distance and there by steps.

**Speed on the ANS13** (Mali-G31, 520 MHz; one picture drawn and waited for; milliseconds; a work folder outside the repository):

| Picture and view distance | p50 | p95 | worst |
|---|---|---|---|
| 160x72, 16 | 2.36 | 2.85 | 3.06 |
| 160x72, 48 | 2.98 | 5.82 | 6.01 |
| 160x144, 16 | 3.73 | 4.38 | 4.67 |
| 160x144, 24 | 4.21 | 5.70 | 5.83 |
| 160x144, 32 | 4.35 | 7.40 | 7.56 |
| 160x144, 48 | 4.88 | 10.08 | 11.27 |
| 320x288, 16 | 10.93 | 13.42 | 13.59 |
| plasma, 160x144 | 0.91 | 1.26 | 1.67 |

The C++ renderer takes 5.8 to 6.4 ms of **CPU** at 160x72 and distance 16. The shader draws twice the pixels, further, and leaves the CPU to the game.

**On the real screen** with the soft look on, every 160x144 case held 60 frames a second, also at distance 48. 320x288 at distance 24 made 43.

**On this PC** (loaded with other work, so read these as rough): 0.12 ms at 160x144 and distance 24 on the AMD graphics built into the processor (2 compute
units), about 4 ms on Mesa's software renderer, about 7 ms on Chromium's.

**What the device taught us.** These four facts shape the rest of the plan:

1. **Today's screen look is the dearest thing on the GPU**, not the shader. Look and present take 11.4 ms when waited for. With the voxel world at 160x144
   the whole frame is 13.2 ms (p95 14.8, worst 17.2). A cheaper look frees more than any shader trick (4.4).
2. **Changing the world is the hard part.** Writing one cell into a texture that the GPU may still be reading costs 5.5 ms (up to 9.8), most
   likely because the driver copies the whole texture first: a cell and a whole region cost nearly the same. The whole 4 MB takes 305 ms as a 3D texture and 38 ms as a 2D one, which draws just as fast (4.3).
3. **Compiling takes 250 to 390 ms, and as long again the second time.** A saved program (10.7 KB) loads in 0.7 ms (4.5).
4. **Every GL frame also costs CPU time**: 3.8 ms of calls for today's look, 4.6 to 5.2 ms with a shader. That leaves the game about 11 ms a tick.

Three notes on reading the log. The `flow` column is not usable on the Mali, which skips pictures that nobody reads. The 11.4 ms include the 3.8 ms of calls, so the GPU's own
share is smaller; round 2 of the test separates them (4.4). And one extra pass over the 48 places had a single picture of 15.4 ms at distance 24, where the timed run had at most 5.8.

**Other measurements the plan uses:** a floating-point step costs 1.1 ns a pixel, a sine 2.2, a texture read near the last one 1.6 to 1.9, one far away 20. Jumping over
empty 4x4x4 blocks makes the typical frame a little slower and the slow ones faster (p95 at distance 48: 8.2 against 10.1 ms).

### 1.1 Cairnlight: further and better lit

Today the game draws 160x72 on the CPU at a view distance of 16, 20 or 24, with light blended between cells only near the eye, a sky of two colours and nothing that casts a shadow. Round 2 of the proof
(`tools/gpu_proof/light_frag.inc`) adds each part of a better light behind its own switch. For three places: today's light at distance 16, then all parts at distance 32 at noon, in the evening and at night.

![the light by the hour](gpu_shaders/lights.png)

| Part | How | Price on the ANS13 at 160x144, distance 32 |
|---|---|---|
| Smooth light everywhere | the blend of neighbouring cells, today only near the eye | not measured yet |
| Sun with real shadows | a second ray from the point to the sun, at most 32 cells; the edges follow the texels | not measured yet |
| 8 lamps, soft falloff | the distance to each lamp, worked out for every pixel; the light of the cells says whether it reaches there | not measured yet |
| One lamp casts shadows | one more ray, to the nearest lamp | not measured yet |
| Water | ripples from sines, glints of the sun, the sky's colour at flat angles | not measured yet |
| Water that mirrors the land | one more ray, from the water | not measured yet |
| Sky by the hour | colours by height, the sun, clouds, stars | not measured yet |
| All, without the two extra rays | | not measured yet |

**The prices are not measured yet.** Round 2 waits in the device folder with one script. On this PC's AMD graphics all parts together take about 0.15 ms where the plain world takes 0.12. The plain world took 4.4 ms on the ANS13 at this size and
distance (p95 7.4), and held 60 frames a second on the screen with today's look even at distance 48, so there is room for some of it; how much, round 2 says.

**What it takes to get there:**

1. **The screen look has to get cheaper.** That is under way on `feat/cheaper-look` (4.4).
2. **Rays end at the world's highest block.** The console knows it, so every ray towards the sky stops there. No work for the author.
3. **The world stays as it is.** 128 x 48 x 128 cells are 786 KB, inside the limits of 4.3, and the three copies carry the changes.
4. **Creatures behind hills.** The game's sprites must vanish behind the shader's blocks. That needs `deep` and `away` (2.1), so they move into the first version.
5. **The console's block world must be readable in a shader**, as the ready-made grid `vox` (2.6). Then the game keeps its world, its light engine, its creatures and its saves, and only `vox_draw()` changes.

The CPU gains too: `vox_draw` is most of the game's 6.6 ms a tick on the ANS13.

---

## 2. The API

### 2.1 The whole of it, on one page

**Draw with a shader**

| Write | Meaning |
|---|---|
| `@shader fn name(x: f32, y: f32) -> i64` | a function worked out for every pixel. `x`, `y` are the numbers you would give `pset` |
| `shade(name)` | draw it over the whole screen, now, in the usual drawing order |
| `shade(x, y, w, h, name)` | draw it in a rectangle. The camera moves it like any `rect` |
| `return 9;` | the pixel's palette colour, 0 to 15 |
| `return lit(9, 40);` | the colour with a brightness from 0 to 100, as `light(40)` would give it |
| `return deep(9, 40, d);` | the same with a distance `d` (blocks of view depth, `vox_depth(h)`), so that sprites can be hidden behind it |
| `return -1;` | leave the pixel as it was |
| `away(3200);` in the game | what is drawn next stands 12.5 blocks away (the number is 1/256 blocks, like `vox_at`): a shader's nearer pixels cover it. `away(-1)` ends that. `vox_spr` does it by itself after `vox_view()`. Among draws that carry a distance the nearer one stays, whatever the draw order |
| `gpu()` in the game | 0 no GPU path (headless, a browser without WebGL2, a shader that did not compile, a lost context), 1 the GPU draws, 2 the GPU draws but the world is still on its way up |
| `vox_view()` in the game | the camera of this tick is known without a `vox_draw`, so `vox_spr` and `vox_pick` work while a shader draws the world |

**What a shader can read**

| Write | Meaning |
|---|---|
| any global | numbers, vectors, structs and arrays go along by themselves, as they were when you called `shade` |
| `pget(x, y)` | the picture as it was when you called `shade` |
| `sget(id, x, y)` | a pixel of sprite `id`, or -1 where it is clear. Also works in the game itself |
| `frame()` | the tick number |

**Grids: arrays with two or three sides**

| Write | Meaning |
|---|---|
| `@grid(20, 18) global cave: u8[360];` | names the sides of an ordinary array: 20 wide, 18 high |
| `cave[x, y]`, `world[x, y, z]` | read or write a cell. Outside the grid reads 0 and writes do nothing |

**Numbers**

| Write | Meaning |
|---|---|
| `vec2(x, y)`, `vec3(x, y, z)` | `+ - * /` with another vector or a number; `.x .y .z`; `dot`, `length`, `normalize`, `cross` |
| `sin cos tan atan2 sqrt exp log pow abs floor ceil fract` | as usual, in `f32` |
| `min max clamp mix` | for `i64`, `f32` and vectors |
| `dither(x, y)` | an even pattern from 0 to 1: `if (fog > dither(x, y))` blends two colours the way old games did |
| `noise(x, y)`, `noise(x, y, z)` | smooth random hills from 0 to 1, the same everywhere |

**A camera and a world**

| Write | Meaning |
|---|---|
| `eye = view(pos, turn, tilt, 70.0);` | a `View`: where you stand, where you look (in radians), how wide you see (in degrees) |
| `ray(eye, x, y)` | the direction this pixel looks in, one long |
| `walk(world, from, dir, reach)` | the first cell that is not 0, as a `Hit`: `id` (0 for none), `x y z`, `far`, `side` (0 top, 1 and 2 sides, 3 underside), `u v` (0 to 1 on the face), `at` (the point, just outside the face), `out` (where the face looks) |
| `soft(glow, p)` | a grid's value at a point, blended with the cells around it: smooth light from a grid of light |
| `vox` | the console's own block world (`vox_new`, `vox_set`) as a grid, with `vox_paint(h)` (the block's drawing at a hit) and `vox_glow(h)` (its light there, 0 to 1, with soft corners) |

`view`, `ray` and `walk` are ordinary functions: the game uses the same `walk` to find the block the player points at.

**The rules, all of them:** a shader only works out a colour. It cannot change a global, draw, play a sound or call itself. Its loops need a fixed number of turns.
Whole numbers have 32 bits. The game can never see what a shader drew (5.2).

### 2.2 Water over a picture

![water](gpu_shaders/ex_water.png)

```ember
global t: f32 = 0.0;

@shader
fn water(x: f32, y: f32) -> i64 {
    let deep: f32 = y - 96.0;                                           // rows below the shore
    let sway: f32 = sin(y * 0.9 + t * 3.0) * (1.0 + deep * 0.08);
    if (sin(x * 0.21 + t) * sin(y * 0.7 - t) > 0.97) { return 7; }      // a glint
    return lit(pget((x + sway) as i64, (191.0 - y) as i64), 85 - deep as i64);   // the shore, upside down and darker
}

@on_tick
fn tick() {
    t += 0.016;
    cls(2);
    color(13); circ(116, 34, 13);                                       // moon, hills, hut: ordinary drawing
    color(3); circ(30, 118, 50); circ(100, 130, 48);
    color(4); rect(0, 92, 160, 4);
    color(10); rect(38, 80, 14, 12); color(12); rect(43, 84, 4, 5);
    shade(0, 96, 160, 48, water);                                       // then the lake
    color(7); cursor(4, 4); text("LAKE");                               // and text on top
}
```

### 2.3 A lit 2D cave

![cave](gpu_shaders/ex_cave.png)

```ember
@grid(20, 18) global cave: u8[360];                                     // 1 is rock
global lamp: vec2;

@shader
fn lamplight(x: f32, y: f32) -> i64 {
    let to: vec2 = lamp - vec2(x, y);
    let mut glow: f32 = 1.0 - length(to) / 80.0;
    for (let mut i: i64 = 1; i < 24; i += 1) {                          // walk towards the lamp
        let p: vec2 = vec2(x, y) + to * (i as f32 / 24.0);
        if (cave[(p.x / 8.0) as i64, (p.y / 8.0) as i64] != 0) { glow -= 0.12; }     // rock in the way
    }
    return lit(pget(x as i64, y as i64), 8 + (92.0 * max(glow, 0.0)) as i64);
}

@on_tick
fn tick() {
    if (btn(0)) { lamp.x -= 1.0; }
    if (btn(1)) { lamp.x += 1.0; }
    draw_cave();                                                        // tiles, as in any game
    shade(lamplight);
    color(7); cursor(4, 4); text("SCORE "); num(score);                 // the score stays bright
}
```

### 2.4 A warped screen

![warp](gpu_shaders/ex_warp.png)

```ember
@shader
fn warp(x: f32, y: f32) -> i64 {
    return pget((x + sin(y * 0.12 + t) * dizzy) as i64, (y + cos(x * 0.1 + t) * dizzy) as i64);
}

// in tick, after drawing everything:   if (dizzy > 0.0) { shade(warp); }
```

### 2.5 The voxel world

![voxel](gpu_shaders/ex_voxel.png)

```ember
@grid(64, 32, 64) global world: u8[131072];                             // 0 is air, else the sprite on the block
global me: vec3;
global turn: f32 = 0.75;
global eye: View;

@shader
fn blocks(x: f32, y: f32) -> i64 {
    let d: vec3 = ray(eye, x, y);                                       // where this pixel looks
    let h: Hit = walk(world, eye.pos, d, 32.0);                         // the first block on the way
    if (h.id == 0) { return (d.y > 0.15 + dither(x, y) * 0.1) ? 6 : 7; }     // sky
    if (h.far > 24.0 + dither(x, y) * 8.0) { return 7; }                // far blocks fade into it
    let c: i64 = sget(h.id, (h.u * 8.0) as i64, (h.v * 8.0) as i64);
    return lit(c, 100 - h.side * 14 - (h.far * 1.2) as i64);
}

@entry
fn boot() -> i64 {
    load_sprites();                                                     // 1 turf, 2 rock, 3 water: 8x8 sprites
    for (let mut x: i64 = 0; x < 64; x += 1) {
        for (let mut z: i64 = 0; z < 64; z += 1) {
            let hill: i64 = 9 + ((sin(x as f32 * 0.23) + cos(z as f32 * 0.31) + sin((x + z) as f32 * 0.13)) * 3.4) as i64;
            for (let mut y: i64 = 0; y < max(hill, 7); y += 1) {
                world[x, y, z] = (y == hill - 1) ? 1 : ((y < hill) ? 2 : 3);
            }
        }
    }
    me = vec3(23.0, 16.5, 9.0);
    return 1;
}

@on_tick
fn tick() {
    if (btn(0)) { turn -= 0.04; }
    if (btn(1)) { turn += 0.04; }
    if (btn(2)) { me = me + vec3(sin(turn), 0.0, cos(turn)) * 0.1; }
    eye = view(me, turn, -0.32, 70.0);
    shade(blocks);
    let aim: Hit = walk(world, me, ray(eye, 80.0, 72.0), 5.0);          // what the middle of the screen points at
    if (btnp(4) && aim.id != 0) { world[aim.x, aim.y, aim.z] = 0; }     // dig: nothing else to do, the GPU gets the change
    pset(80, 72, 7);
}
```

**These examples have been run.** `tools/gpu_proof/examples/` holds the five shader functions as Ember that today's console accepts, with stand-ins for the
new names, worked out on the CPU a few pixels a tick; the pictures above came from it. Three of them (plasma, water, warp) were also translated by hand with
the rules of section 3 and run in WebGL2: of 21,440 pixels compared, plasma differed in 1 on one GPU and in 0 on the other, water and warp in none.

### 2.6 Cairnlight's land

The same world with a sun, shadows and lamps. A shadow is one more `walk`, from the point towards the sun.

```ember
global eye: View;
global sun: vec3;                                                       // where it stands, one long
global day: f32;                                                        // 0 at night, 1 at noon
global lamps: vec3[8];                                                  // the nearest ones, picked in tick
const REACH: f32 = 32.0;

@shader
fn land(x: f32, y: f32) -> i64 {
    let d: vec3 = ray(eye, x, y);
    let h: Hit = walk(vox, eye.pos, d, REACH);
    if (h.id == 0 || h.far > REACH * (0.75 + dither(x, y) * 0.25)) { return sky(d, x, y); }
    let mut b: f32 = vox_glow(h) * (0.25 + 0.3 * day);                  // light from everywhere
    let facing: f32 = dot(h.out, sun);
    if (day > 0.0 && facing > 0.0 && walk(vox, h.at, sun, 32.0).id == 0) { b += (0.3 + 0.5 * facing) * day; }   // the sun, unless a block is in the way
    for (let mut i: i64 = 0; i < 8; i += 1) {
        let to: vec3 = lamps[i] - h.at;
        let near: f32 = max(1.0 - dot(to, to) / 100.0, 0.0);            // soft, and gone 10 blocks away
        b += near * near * max(dot(h.out, normalize(to)), 0.3);
    }
    return deep(vox_paint(h), (b * 100.0) as i64, vox_depth(h));
}

// in tick, in place of vox_draw():   vox_view(); shade(land);      vox_spr and vox_at then work as before, hidden behind the land by their distance
```

`sky(d, x, y)` is a helper of the game's own: colours by height and hour, the sun's disc, clouds from `noise`, stars. The pictures of 1.1 come from a hand-written version of this shader, not from this text.

### 2.7 How it fits the drawing model

- **Order.** `shade` draws at the moment it is called. Sprites and text before it lie under it, those after it on top.
- **Colours** are masked with `& 15`, as everywhere. `lit` keeps its brightness above that, in bits 8 to 14 of the number.
- **`pal`** applies to a shader's colours, and **`light`** to pixels returned without `lit`, as for every drawing.
- **Depth.** `deep` and `away` have their own distances. The older `zmode` buffer is not touched by `shade`.
- **Price.** `shade` costs the tick `(w * h) / 16 + 64` units, about as much as a filled rectangle, on every machine. What the GPU does is limited separately (6.2).
- **At most 8 `shade` calls a frame.** Later ones draw nothing and say so once in the log.
- **Coarser pixels.** `@shader(1, 2)` works out one value for every pixel two rows high, half the work: the 160x72 the user chose for the block game. `@shader(2, 2)` is a quarter.

### 2.8 The names

A console native always wins over a cart function of the same name, and existing carts already have functions called `shade` (Homefire) and `noise` (Cairnlight), and
variables called `lit` and `walk`. So **the names of this section exist only in a cart that has a `@shader` function or a `@grid` global.** In such a cart a function of its own with one of
these names wins, with a warning. Every cart that exists today compiles exactly as before, and a test pins that.

---

## 3. The compiler

### 3.1 Where it sits

`src/shader_glsl.{hpp,cpp}` takes the checked `Program` after `sema` and one `@shader` function, and returns GLSL ES 3.00 text, the list of what it reads, a cost and a
line map, or errors. By then constants, enums and `constexpr` calls are already literals and every expression has its type. It needs no GL and no console, so tests and the
command line can use it. `compile_inner` (`console/core/console_runtime.cpp`) calls it for each `@shader` after the lifecycle annotations. The errors go through the same
`DiagSink` as all others, so the editor marks the line while you type.

The same function is **also lowered as ordinary Ember code**, unchanged. That is what runs where there is no GPU (5).

### 3.2 Work needed in the language first

Trying the examples on today's compiler showed four gaps; closing them helps ordinary Ember too. `@grid` also needs annotations on globals and `g[x, y]` in the parser, which
both are errors today.

| Gap found | Fix |
|---|---|
| `f(eye.pos)` is refused: a struct argument must be a plain local, a literal or a call | `sema` puts the value in a hidden local first |
| `View { front: vec3(...) }` is refused: a nested struct field needs a local or a literal | the same hidden local |
| `-0.25` does not become an `f32` where one is expected, but `0.25` does | a minus sign, and sums of literals, adapt like the literal |
| Reading an element of a big global array through `g[..]` is charged by the array's size: 16,384 units for 131,072 bytes | charge 1; `g[x, y, z]` is charged as one native call |

**Vectors.** `vec2` and `vec3` are ordinary structs that the compiler adds, with their operators as ordinary Ember functions (`a + b` becomes `__vec3_add(a, b)`). So the
interpreter, both JITs and the web need nothing new, and the GLSL writer turns the same operators into GLSL's own. The existing `extensions/vec` types are handles into a
host table and are not available on the console, so nothing clashes there.

**`shade`** becomes two calls of shapes the console already has: `__shade(__shade_rect(x, y, w, h), slot)`. **`g[x, y, z]`** becomes `__grid_get(slot, x, y, z)` and
`__grid_set(__grid_at(slot, x, y, z), v)`. **`walk`** passes its numbers through a small hidden array, because natives take at most four.

### 3.3 From Ember to GLSL

| Ember | GLSL ES 3.00 |
|---|---|
| `f32` | `highp float` |
| `f64` | refused, except literals that adapt to `f32` |
| `i8` to `i64` | `highp int`. A literal or constant beyond 32 bits is an error |
| `u8` to `u64` | `highp uint`; a cast to `u8` or `u16` masks |
| `bool`, `vec2`, `vec3`, structs, enums | `bool`, `vec2`, `vec3`, a `struct`, `int` |
| fixed local arrays, up to 64 elements | arrays |
| `if`, `switch`, `match`, `?:`, `&&`, `\|\|` | the same, `switch` and `match` as `if` chains |
| `for (let mut i: i64 = A; i < B; i += C)` with constant `A`, `B`, `C`, `break`, `continue` | `for`, and `i` may not be changed in the body |
| helper functions, by value | functions, all names prefixed `e_` |
| `a / b`, `a % b` on whole numbers | guarded: 0 when `b` is 0; `%` as `a - b * (a / b)`, since GLSL leaves negative operands open |
| `a << n`, `a >> n` | `n & 31`; a literal 32 or more is an error |
| `x as i64` from `f32` | clamped to the 32-bit range, then `int()` |
| every local | set to 0 when declared |
| a number, vector or struct global | a member of one uniform block |
| an array global `a[i]` | `texelFetch` from an integer or float texture, 0 outside |
| `g[x, y, z]` | a bounds test, then `texelFetch` at `i = (z * h + y) * w + x`, texel `(i & 2047, i >> 11)` |
| `pget`, `sget`, `lit`, `dither`, `noise`, `ray`, `walk` | small fixed functions, written once by hand in GLSL and once in C++ |

What the plasma of the introduction becomes (this text has been compiled and compared, see 2.5):

```glsl
int e_plasma(float e_x, float e_y) {
  return 11 + int(sin(e_x * 0.08 + e_t) + sin(e_y * 0.1 + e_t) + sin((e_x + e_y) * 0.05 - e_t));
}
```

A `#line` before each statement keeps Ember's line numbers, so even a complaint from a graphics driver points at the cart's line.

**Whole numbers.** `i64` globals are sent as 32 bits. One that does not fit is clamped, with a line in the log. Sums that overflow 32 bits inside a shader wrap on the GPU and not on
the CPU. That can only change a picture, never the game.

### 3.4 Not in a shader

Changing a global, calling a native that is not in 2.1, recursion, `while` and `do`, loops without a constant limit, strings, slices, lambdas, function handles, `new`, `defer`, `try`,
`throw`, `yield`. Each has its own message.

### 3.5 Messages

| Written | Message |
|---|---|
| `score += 1;` in a shader | line 12: a shader can only work out a colour, it cannot change `score`. Change it in tick, before `shade` |
| `rect(...)` | line 9: `rect` draws, and a shader cannot draw. Return the colour of this pixel instead |
| `while (far < 40.0)` | line 14: a shader's loops need a fixed number of turns. Write `for (let mut i: i64 = 0; i < 64; i += 1)` and `break` when you are done |
| `i < steps` with a global | line 14: `steps` can change, so the loop has no fixed limit. Use a number or a `const` |
| `a` calls `b` calls `a` | line 20: `a` ends up calling itself (`a`, `b`, `a`), which a graphics chip cannot do |
| too much work | line 14: this shader may take 91,000 steps for one pixel; the limit is 5,000. The loops in lines 14 and 17 multiply: lower one of them |
| `shade(speed)` | line 31: `shade` needs the name of a function marked `@shader`; `speed` is a number |
| a wrong signature | line 5: a shader takes the pixel as `(x: f32, y: f32)` and returns `i64` |
| `@grid(20, 18)` on `u8[300]` | line 3: 20 times 18 is 360 cells, but `cave` has 300 |

---

## 4. The hosts

### 4.1 What the core hands over

The core stays free of graphics code. After a tick a host that can draw shaders reads:

- **the programs**: GLSL text, uniform layout, arrays read, flags (reads the picture, returns -1, uses `lit`), cost, a hash;
- **the frame's list**: for each `shade` the program, the rectangle, the camera, the `pal` table, and a copy of its globals; the picture under it only when the shader needs it;
- **the changes** to every array a shader reads.

`ec_shade_host(1)` says "I draw shaders". Without it the core draws them itself on the CPU, so an older host or a test needs no change. The new entry points are additions to the C ABI; none changes.

**The hole.** Where `shade` draws, the core writes the value 16 into its own framebuffer: "a shader's pixel shows here". A sprite drawn later overwrites it. That one byte settles all the layering,
and it keeps the framebuffer the same on every machine.

### 4.2 One frame on the GPU

| Step | What happens |
|---|---|
| 1. Changes | array changes go to textures (4.3) |
| 2. Shaders | each `shade` draws its rectangle into one 160x144 picture `P` (colour and brightness, and two bytes of distance for shaders that use `deep`). If it reads the picture or can return -1, the cart's drawing so far is first merged over `P` into a second texture; `pget` reads that, and -1 copies it |
| 3. Merge | the cart's drawing goes over `P`: where it holds a 16, `P` shows. Where a pixel was drawn under `away` and the shader's pixel is nearer, `P` shows too. The output is two one-byte textures, colour and brightness |
| 4. Look | the display shaders run on those two textures. They are exactly the two they read now (`u_idx`, `u_lvl`), so the looks need no change for shaders |

Nothing is read back. The merge and the two uploads it needs took 1.6 ms on the ANS13 when waited for. A frame without `shade` takes today's path, call for call.

**Drawing only when something changed** still works: a frame counts as new if the framebuffer, the list or an array changed.

**Calm mode** limits how fast the picture may brighten, from the mean light of the frame, and that is a safety feature. The CPU cannot see a shader's light, so the GPU works out the
mean itself: two small passes add up 32-bit whole numbers, and a 1x1 texture remembers the last frame. The gain is applied when the picture goes to the window; the look's output times
`sqrt(gain)` is what today's formula gives. It ships with the first host stage, not later.

### 4.3 Grids and arrays

**Finding the changes.** The core keeps a copy of what it last sent and compares, 64 bytes at a time, when `shade` is called. The author marks no change and may write through slices or functions
as always. All globals together are at most 1 MiB, so the comparison has a ceiling (estimated 0.5 ms on the ANS13; stage 4 measures it).

**Layout.** Every array is a 2D texture 2048 texels wide. The device drew from a 2D one as fast as from a 3D one and filled it eight times faster (measured at 4096 wide; 2048 is what every ES 3.0 device has).

**Sending the changes** without the 5.5 ms of section 1. The plan is **three copies of each array's texture, used in turn**: a frame writes only to the copy whose turn it is, which the GPU
finished reading two frames ago, so the driver has nothing to copy. Each change is written three times, once a copy. Neighbouring changes are joined into whole rows, and a small change is
sent as itself.

Round 2 of the device test measures this. If one cell then stays under 0.5 ms at p95 without a spike over 3 ms, this is the way. If not, the fallback is to paint the changes with the GPU (0.3 ms in
round 1, but one frame of 30 ms in 40), with one painting pass during loading, in case the spike belongs to the first use.

**The console's block world** (`vox`) needs no comparison: the core makes every change itself and knows where. Its cells already hold the light of the air, so one texture serves `walk` and `vox_glow`.

**Big changes.** More than 256 KB in one frame, such as a new world, are sent at once and make one long frame (about 10 ms per MiB) rather than a torn picture. At start this happens behind the loading bar.

### 4.4 A cheaper look

The soft look works out 368,640 pixels with five texture reads each, keeps them in a texture, and copies that to the window over a frame already drawn there. Two cheaper ways are built in the proof:

| | How | Against today's picture |
|---|---|---|
| **B** | palette and brightness looked up once a cell in a 160x144 pass; the look drawn straight into the window; the frame only where the screen is not | the same: 0 of 255 on a real GPU, 1 on Mesa's software renderer |
| **C** | as B, and each cell worked out as four points (corner, two edges, inside) at 320x288, then spread with one read a pixel | mean difference 0.05 to 0.11 of 255, at most 19 at the edge of a halo |

![today's look and C, twice](gpu_shaders/look_today_and_cheap.png)

Left of each pair is today's look, right is C. **The look itself is now a job of its own**, on `feat/cheaper-look` (a work folder outside the repository), which starts from these two. This plan only needs its result, and
one thing from it: the look must be able to start from two textures (colour, brightness) that are already on the GPU.

Their times on the ANS13 are part of round 2, for that branch to use.

### 4.5 Compiling and caching

- **Native.** Programs are saved with `glGetProgramBinary` beside the saves, named by a hash of the GLSL, the driver's name and its version. A file the driver refuses is thrown away and compiled again. At most 8 MB, oldest first.
- **First start of a game.** All its shaders compile before the first tick, behind the console's loading screen with a bar. On the ANS13 that is about 0.3 s for a voxel shader, once ever.
- **Web.** Browsers keep their own cache. `KHR_parallel_shader_compile` keeps the page alive where it exists.
- **While editing.** The running shader stays on until the new one is ready, so the picture never blinks. An error leaves the last good one running, as for the rest of the cart. Changing a number in a global needs no compile at all.

### 4.6 Contexts

| Where | Context | Otherwise |
|---|---|---|
| Native (`pocket_sdl_gl.cpp`) | OpenGL ES 3.0 asked for first | ES 2.0 as today, shaders on the CPU |
| Web (`display.js`) | `webgl2` asked for first; the display's own shaders run in it unchanged | `webgl` as today, shaders on the CPU |

One context does everything, because textures cannot cross contexts. When a context is lost, the page already falls back to 2D drawing; shaders move to the CPU for that time. On its return the programs are
built again and the core sends every array anew from its copies.

### 4.7 Keeping 60 frames

A small controller watches how long the GPU needs, from fences (`glFenceSync`), and never the game. When frames run late it makes the shader's pixels coarser (1x1, 1x2, 2x2), then draws the shader every other
frame, before the ladder drops the look's halo. It goes back up when there is room. The game cannot notice, and neither can a test: test runs always draw at full size.

---

## 5. Without a GPU

### 5.1 The same function on the CPU

Headless runs, tests, screenshots, share pictures, old devices and browsers without WebGL2 run the `@shader` function itself, on the JIT or the interpreter, pixel by pixel, into a separate picture that is merged as in 4.2.

- **Its own budget.** The work is not charged to the cart. On a screen the core works out as many pixels as fit in about 4 ms a frame: coarse pixels, and a new picture every few frames. When a picture is written to a
  file, it is always complete and at full size.
- **`walk` is C++ there.** In plain Ember a walk costs about 2.6 microseconds a pixel on this PC; by the ratio of the spike's measurements (about 21) that is over a second a frame on the handheld. The spike's C++ renderer does a whole 160x72 frame in about 6 ms.
- **Headless runs that write no picture skip the shader altogether**, so bots and tests stay as fast as now.

### 5.2 The game never sees the picture

GPUs round differently, so nothing a shader draws may reach the game. That holds by construction:

- `shade` returns nothing. The one question a cart may ask is `gpu()` (stage 5): 0 when the core draws the shaders itself, 1 or 2 when a graphics chip does. It exists so that a game with a
  CPU renderer of its own (`vox_draw`) can pick it when there is no GPU path. The answer is a fact about the machine, not about a picture, so a save, a score or a replay must not depend on it;
  the units a draw costs are the same either way. It may change during a run (a context lost, a shader that fails): ask every tick.
- `pget` in the game gives 0 where a shader's pixel shows. Only a shader's own `pget` sees it.
- `shade` costs the same units everywhere. The depth buffer and `zhidden` ignore it.
- A mistake inside a shader on the CPU (an index outside an array, a division by zero) never stops the game. The pixel is colour 0, and the log names the line once.

So saves, scores, replays and the framebuffer's hash are the same with a GPU and without one.

### 5.3 The same picture on every CPU

`sin`, `exp` and the others come from the system's library today and differ in the last bit between systems. The console gets its own versions, in plain C++ with only `+ - * /`, so **CPU pictures are equal bit for bit** on x64, ARM64 and both
web modules, and a test can pin their hash. No cart in the repository uses `f32` today, so no golden changes.

### 5.4 Comparing pictures in tests

| Compare | Rule | Measured in the proof |
|---|---|---|
| CPU with CPU | equal | - |
| GPU with CPU, colour | at most 0.5% of the pixels differ | 0 or 1 of 21,440 (2.5) |
| GPU with CPU, brightness | at most 0.5% differ by more than 2 steps | not measured; between GPUs 1 pixel of 276,480, by one step |

A shader that sits exactly on an edge (a colour changing where `sin` is exactly 0) can exceed this. The rule is for our example pictures, which are chosen without such edges.

---

## 6. Safety

Carts from the Market are strangers' code. **A cart never supplies GLSL**: it is Ember, and only our writer produces the text, from checked syntax, with every name prefixed and every number printed by us.

### 6.1 What a hostile shader could try

| Attempt | What stops it |
|---|---|
| Hang the handheld or the browser tab | the work limit (6.2), bands (6.3), and after a crash the quarantine (6.4) |
| Loop for ever | no loop without a constant limit gets through the compiler |
| Blow up the driver's compiler | at most 64 KB of GLSL, 64 functions, nesting of 64, and 4,000 operations with every call counted where it is made, so doubling helpers do not work |
| Read other programs' memory from the GPU | every index is tested before the read, every local starts at 0, and every texture is filled when it is made |
| Fill the memory | the 1 MiB limit on globals: about 3 MiB of textures with three copies |
| Find out about the machine, or send something out | 5.2: the game sees neither picture nor time; carts have no network |
| Flash the screen | Calm mode works on shaders too (4.2); a shader can do nothing here that `cls` cannot |
| Use a driver bug | the narrow subset, integer and nearest reads only, no blending, no shader-written buffers; the quarantine for the rest |

### 6.2 The work limit

(First plan. 10.1 replaces the three limits, 6.3 and 6.4.)

The compiler adds up the worst case: every branch, every loop at its full number of turns, in nanoseconds of the ANS13's GPU as measured (1.1 a step, 2.2 a sine, 1.9 a read; a grid read counts as far, 20, once a loop).

- **More than 5,000 for one pixel** is an error with the lines that cause it (3.5).
- **More than 120 million for one frame**, over all `shade` calls, skips the calls that go over, with a line in the log. That is about 0.12 s on the ANS13 in the worst case: slow, not stuck.
- **More than 600 for one pixel** is a hint in the editor that the handheld may need coarser pixels.

Real shaders stop early, so the worst case is far above the usual: the voxel world is about 1,300 by this count (an estimate until the writer exists) and about 140 ns a pixel as measured.
The three limits are first values; stage 3 sets them from the writer's own counts.

### 6.3 Bands

A `shade` whose worst case is over 60 million is drawn in bands with a flush between them, so the driver can show other work in time. Three bands made the 160x144 voxel picture 2.1 ms slower on the ANS13 and
nine 8.5 ms, so ordinary shaders are drawn whole.

### 6.4 Quarantine

The same idea as `jit.booting`: before a cart's shader runs for the first time after a start, the host writes a marker, and removes it after 60 good frames. If the marker is still there at the next start, or the GPU context is lost while
a cart's shader runs twice in one session, that cart's shaders run on the CPU, and the player is told in one line. Updating the cart or the console clears it.

---

## 7. Stages and tests

| Stage | What it brings | Done when |
|---|---|---|
| **0. Proof** | `tools/gpu_proof`, the ANS13 numbers, this plan | round 1 done; round 2 (a better light, three copies) waits for its run |
| **1. Contexts and merge** | ES 3.0 and WebGL2 asked for first; the merge step; the look started from textures. The cheaper look itself comes from `feat/cheaper-look` | every game's picture is equal to what that branch draws |
| **2. Language** | the gaps of 3.2, `vec2` and `vec3`, `min max clamp mix`, the console's own maths, `@shader` with all checks and messages, the GLSL writer, the CPU version | the five examples draw on the CPU, equal on x64, ARM64 (QEMU), wasm and wasm2js |
| **3. Hosts** | `shade`, `lit`, `pget`, `sget`, globals and arrays on native and web; work limit and bands; Calm; program cache and loading bar; context loss | plasma, water, cave and warp on the ANS13 and in the browser, within 5.4 of the CPU picture |
| **4. Worlds** | `@grid`, three copies, `view`, `ray`, `walk`, `soft`, `deep` and `away` | the voxel example at 160x144 and distance 32 holds 60 frames a second on the ANS13 while a block changes every tick |
| **5. Cairnlight on the GPU** | `vox`, `vox_paint`, `vox_glow`; the game's `land` and `sky` shaders; a setting for the parts of the light; the CPU renderer stays for machines without a GPU | at 160x144 and distance 32 with sun, lamps, water and sky it holds 60 frames a second on the ANS13 while playing, creatures hide behind hills, and its saves and bots give the same results as before. The user judges the look |
| **6. For strangers** | the controller (4.7), the CPU's pace on old devices, quarantine, hostile test shaders; the Market accepts shader carts and sets their minimum console version | the Market takes `@shader` carts since 2027-01-02 (the owner's decision; the limits of 10.1, the pace and the way back from a lost context were built) |
| **7. Teaching** | the guide page (2.1 fits on one), editor help and completion, the five examples as carts to remix | |

**Tests, each with a control that must fail.**

| Test | Control |
|---|---|
| Every existing cart: same units, same framebuffer hash, same diagnostics as before | register `shade` for all carts: Homefire must break |
| GLSL text of about 40 small functions against pinned text; each compiled on Mesa and in Chromium | swap one operator in the writer |
| Random shaders from the subset: GPU against CPU, by 5.4 | leave out the guard in `%` |
| Every message of 3.5, with its line number | |
| CPU pictures: one hash on x64, ARM64, wasm, wasm2js | use the system's `sin` |
| Layering: sprite, shade, sprite, shade that reads the picture, text; also outside the screen, with camera and `pal` | write 0 instead of 16 |
| The game sees nothing: a cart that hashes `pget`, units and `zhidden` gives one value with GPU, on the CPU and headless | let `pget` read the merged picture |
| Distances: sprites under `away` before, inside and behind a hill, and `vox_spr` against today's CPU picture | compare the wrong way round |
| Array changes: random writes through slices and functions, then GPU texture against the array | skip one 64-byte block in the comparison; skip one of the three copies |
| Calm: a shader that alternates black and white brightens no faster than `cls` doing the same | apply gain 1 |
| Context loss, forced with `WEBGL_lose_context`: the picture returns, equal | do not resend the arrays |
| Hostile: 5,001 steps, doubling helpers, deep nesting, index -1 and 2^31, `INT_MIN / -1`; the largest legal shader at 8 calls | raise the limit and see the test's clock fail |
| The ANS13: `run_gpu.sh` with one script and no arguments, as in stage 0 | |

Continuous integration uses Mesa's software renderer (`EMBER_REQUIRE_GL=1`, as the display tests do) and headless Chromium with SwiftShader.

### 7.1 Stage 5, the engine, as built

The game part (`land`, `sky`, the sun and lamps) is the next job; this is what the console gives it. All of it lives in `console/core/console_vox_gpu.cpp` (the C++ twins and the upload planner),
`shader_prep.cpp` (the names), `shader_glsl.cpp` (the GLSL twins), `console_shader.cpp` (the CPU version) and, for the picture, `console/display/shader_gl.cpp` and `web/console/shader.js`.

| Write in a shader | Meaning |
|---|---|
| `vox[x, y, z]` | the block id (0 for air and for outside the world). Writing is for the game, not a shader |
| `walk(vox, from, dir, reach)` | the first block along `dir`, a `Hit`. At most 192 cells, ending at the world's walls and at its highest block. Liquid is passed from inside liquid, a cut-out block lets the ray through its clear texels (as `vox_draw` does, near enough to see the texels) |
| `vox_paint(h)` | the block's own drawing at the hit: the texture of that face, 0 to 15. A texel is drawn while it looks big enough (the hit is nearer than 9 blocks times the cosine to the face); beyond that the texture's main colour, as `vox_draw` draws it. It uses the direction of the last `walk`: paint before the next walk |
| `vox_glow(h)`, `vox_glow_sky(h)`, `vox_glow_lamp(h)` | the light in front of the face, 0 to 1, blended with the neighbours in the face's plane (soft corners). Sky light and lamp light apart |
| `vox_ray(x, y)`, `vox_eye()`, `vox_pos()`, `vox_dist()` | the engine's own camera (`vox_cam`, `vox_look`, `vox_sky`): the ray of a pixel, the `View`, where the eye is, the view distance. For the same pixel as `vox_draw`'s ray `vox_ray(x, 2 * (y / 2) + 0.5)` |
| `vox_depth(h)` | the view depth of a hit (the distance along the look axis, not along the ray), the metric `vox_spr` uses, for `deep`. It uses the direction of the last `walk`, like `vox_paint`. Every land pixel must return `deep(...)`, a fogged one too, or sprites show through it |
| `deep(colour, brightness, d)` | `lit` with a distance, in blocks of view depth, kept to 1/128 block |

`Hit` and `View` are the console's own unless the cart defines its own (as the voxel example does): then the console's functions use the cart's field list (`id x y z far side u v at out`) and refuse another name with a message.
These names exist only in a cart that has an `@shader` and uses them, as 2.8 says. Three new natives for the game: `gpu()` 130, `away(d)` 131, `vox_view()` 132; all three are in `native_is_overridable`
(console_headless_test counts 42).

**Sprites hide behind land by distance, and the CPU never reads the GPU's depth.** The cheapest correct way: a shader hands back its depth in the two spare bytes of the colour target it already writes
(16 bits, 1/128 block, all ones for none). The core keeps, for every pixel a sprite drew over a shader's pixel, which `shade` call it covered (`hu`) and the sprite's own distance (`dz`, the same unit): two small planes,
written only once a cart used `away` or `vox_spr` over a shader, at every place that writes the picture (a later draw without a distance clears them, so a HUD over a hidden sprite is whole).
The merge pass the GPU already runs for `shade` then shows the sprite pixel where `dz < depth` and the land where `dz >= depth`. The CPU version of the same rule is in `resolve_pixels`. Nothing comes back from the GPU; the
planes cost 69 KB a frame, sent only when they exist. `vox_spr` after `vox_view()` skips the depth row of `vox_draw` (there is none) and writes its own distance; a sky-only sprite writes the largest one.

**The world on the GPU.** `vox` is the core's own cell array (a column's `sy` cells in a row of the world), in three R8UI textures 2,048 wide, used in turn. The core, not the host, plans the upload (`ec_vox_plan`): Since 2027-01-01 a host that says so (`ec_vox_rects(1)`) gets, in an endless world, only the rectangle of columns that changed of a piece (op kind 4) and only the sixteen-texel runs of the map of heights that changed (kind 5), and no piece that is still being made: `plan_LONG_LAND.md` 5.4b.
every writer of a cell stamps its 2,048-byte row, and only when a byte really changes (the relight rewrites a column with the same values and stamps nothing). A copy that is behind is filled; the picture switches to it
only when it is complete, so there is no tearing, and a frame never draws from a copy that is being written. The host carries the plan out (`ShaderGl::vox_frame`, `EPS` in `shader.js`) and may give a byte budget
(at least one row a frame, so a big change always ends); `ec_vox_info(8)` says whether the copy drawn from holds every change made before this frame, and `gpu()` answers 2 until it does and each of the three copies has been complete once (`ec_vox_info(11)`; 2026-12-25: the other two copies used to go up in the first second of play, 45 frames of 100 calls each, five ticks of up to 33 ms on the handheld).
A cart shows its loading picture while `gpu() == 2` (the shader draws an empty world meanwhile).

| Change | Sent (measured, Mesa, bytes and `TexSubImage2D` calls, over three copies) |
|---|---|
| one block | one row a copy: 2,048 bytes, 1 call each: 6,144 bytes, 3 calls |
| a lamp placed at night, light spreading over thousands of cells (emit 14) | the rows its light touches, once for each copy: 165,888 bytes in 3 calls in the 64 x 32 x 64 test world; **178,176 bytes in 78 calls in the 128 x 48 x 128 world** (26 runs of rows a copy, 58 KB a copy, spread over the frames by the budget). Taking the lamp away costs the same |
| a small box, a ball (radius 7) | 30,720 bytes in 15 calls; 24,576 bytes in 12 calls (128 x 48 x 128) |
| a box large enough to need a relight (5 x 6 x 5 in the test, one slice of light work) | 268,288 bytes in 119 calls (128 x 48 x 128), as the light of its surroundings is rewritten |
| `vox_unpack` of a saved world | 247,808 bytes in 109 calls for the test world's changes |
| a new 4 MB world (256 x 64 x 256) | 4,194,304 bytes in 1 call for the first copy; the other two follow in the background: 12 MB in all |
| a new 128 x 48 x 128 world | 786,432 bytes, 1 call, first copy (2,359,296 bytes, 3 calls for all three) |

(Sending the same bytes by a different route costs the same; nothing here is an estimate of the handheld. The ANS13 decides the budget: `EMBER_VOX_BUDGET` sets it on the native host, 512 KB a frame by default.)

**What was tested** (`shader_gl_test`, Mesa; `web_shader_vox_page.html`, Chromium on SwiftShader; each with a control that fails when the thing it checks is wrong):
the view of `vox_draw` against the shader for the same camera on flat light and flat colours (the CPU shader, the GPU shader and `vox_draw` agree except at edges, none inside a face; controls: a camera moved by a block, a changed
texture colour, a world without its ground); every kind of change (a block, a box, a ball, a lamp at night, a pack and unpack, a new world of the same and of another size) with the copy drawn from read back byte for byte on
every frame it is reported ready, and all three copies equal at the end (control: a copy that lacks a change differs); sprites in front of and behind a hill, the same numbers on the CPU and the GPU and as `vox_draw`'s depth row
(controls: a shader without `deep` shows the far sprite over the hill; a rectangle after the sprites leaves none of them); the 128 x 48 x 128 and 256 x 64 x 256 worlds, GPU against CPU.

### 7.2 Stage 5, the game, and where the 60 frames went (ANS13, 2026-12-23)

CAIRNLIGHT draws its world with one `@shader` (`land`; where a ray finds nothing it returns the sky's own colour, so there is no second full-screen shader). Measured on the ANS13 (Mali-G31, chip cooled, menu stopped,
`ans13_bench.sh`), walking a circle in the wide island, 160 x 144, view 40 (FAR), light FULL unless said. `EMBER_DRAW_TRACE=1` prints where the CPU time of a frame goes; the profile carts
(`tools/make_cairnlight_bench_carts.cjs`, `gl_off` bits in `gpu.ember`) switch one part of the shader off per 5 seconds. Frames are **GPU-bound** at every setting below 60: `draw_ms + present_ms` stays the same when
the CPU part shrinks, so the cost of a part is the change of the frame time, `1000 / fps`.

| Day, FAR, what is on | fps | frame ms | what the part costs |
|---|---|---|---|
| first build: exact sun walk (24 blocks), corner shade, lamps, two shaders | 27 to 31 | 32 to 37 | |
| one shader, exact sun walk | 31.8 | 31.4 | the sun walk: **8.0 ms** |
| the same without the sun | 42.8 | 23.4 | corner shade, lamps, flicker, fog, water, clouds: 3.8 ms over bare |
| bare (the walk and the paint, nothing else) | 51.0 | 19.6 | |
| sun by 12 sample points, 1.5 blocks apart | 38.0 | 26.3 | 2.9 ms |
| sun by 8 sample points, 2 blocks apart (**the default now**) | 39.0 | 25.6 | 2.2 ms |
| the same, light PLAIN (no corner shade, no flicker, sky-light estimate for the sun) | 45.5 | 22.0 | |
| the same, view 24 (NEAR) | 46.2 | 21.6 | the walk's reach: 4 ms |
| bare, view 24 | 58.5 | 17.1 | |

| Night, FAR, 48 lamps | fps | frame ms |
|---|---|---|
| no shader at all (the HUD and the display only) | 61.0 | 16.4 |
| bare | 56.8 | 17.6 |
| FULL, sun by samples | 52.5 | 19.0 |
| FULL without corner shade and lamp light | 53.8 | 18.6 |
| PLAIN | 55.5 | 18.0 |

Two engine findings came out of it. (1) A shader frame drew the display's passes twice: `ScreenModel::invalidate()` presents at once and `draw()` presents again; the pocket host now calls `mark_dirty()`
(`display_core.hpp`, `pocket_sdl.cpp`): the CPU part of a frame fell from 8.8 to 6.0 ms. It did not change the frame rate, which the GPU decides. (2) `ec_framebuffer()` was innocent; `model.draw` and `render`
(the uniforms, `TexSubImage2D` of the two planes, the merge passes) are 3.3 and 2.6 ms of CPU on this driver. What stands between this and a steady 60 is not tuning but the cost of a pixel: a no-shader frame is already
16.4 ms, and a ray walk through open air costs a fetch a cell. The next steps, in order of what they would give: a coarse occupancy map (bricks of 4 x 4 x 4 cells, kept and uploaded by the core like the cells) so
the sky rays and the sun rays skip empty space; a way to shade at half resolution (80 x 144 or 160 x 72) and let the merge pass double the pixels; a cheaper display (the ladder's passes). Each needs the core.
**The display's halo costs about 3 ms of GPU** (the bloom of glowing cells; `EMBER_SHADER_NOHALO=1`, same carts): day FULL with sample sun 42 instead of 39, day bare at view 24 60, night FULL 58 instead of 52.5, night no-shader 61. So night FULL holds nearly 60 with no halo; the halo is a look the display owns, so the choice (a cheaper halo on shader frames, e.g. at half size) is the display's. Until then FULL by day holds about 40 and by night about 52, PLAIN a few more; the setting LIGHT stays, and NEAR is the cheap view.

### 7.3 Cairnlight at a steady 60: the contract (ANS13, 2026-12-23)

**Where the time went, and what brings it down.** Measured on the ANS13 (Mali-G31 MP1, 520 MHz, chip cooled, menu stopped) on real captured frames of the game, not on vsync-limited frame rates: a bench program replays them, draws into a ring
of pictures and waits with `glFinish` at the end of a batch (the driver has no timer queries). On this chip **arithmetic is what costs, texture reads near each other are almost free**: about 225 cycles a pixel are 10 ms. So the cure is fewer
turns and fewer operations, not fewer reads, lower precision or smaller formats. The picture stays the same; the sun even gets its exact shadows back.

| 40 views along a tour of the island, day, view 40, FULL; ms, mean / worst view | the land pass alone | the whole frame, in flow |
|---|---|---|
| today, sun by 8 sample points | 15.8 / 22.0 | 20.1 / 27.4 |
| the new walk and code, sun by 8 sample points | 5.9 / 10.3 | 10.2 / 14.7 |
| the same, land pass fused with the merge and the colour table | | 8.9 / 12.3 |
| fused, **exact sun** (`vox_clear`), heights only | 6.4 / 12.6 | 9.4 to 9.6 / 14.1 to 14.3 |
| **exact sun, heights and gaps (`v_q2`, the design below)** | **6.7 / 10.1** | not measured; about 9.8 / 12 by the difference to the row above |
| the same algorithm in a tidier text (`v_p73`), run 12 | 11.0 / 16.2 | 12.8 / 16.9 fused, 16.2 / 22.4 not fused |
| today's exact sun (12 fixed views, the land pass) | 20.8 / 28.1 | |

**In the real console** (the shader swapped in, HUD, sprites, a block set or dug every 20 ticks, flying the tour at walking height and turning; frames a second after the first three seconds; today's build does 30 to 55 on the same tour):

| Shader | Day, view 40 | Day, view 56 | Night, 48 lamps |
|---|---|---|---|
| sun by sample points, heights only, not fused | **61 all along** (two runs, one second at 58) | | **61** |
| the same, fused | **61 all along** | | |
| exact sun, heights only (`v_y1`), fused | **61 all along** | 61, two seconds at 57 and 58 | **61 all along** |
| the same made exact on whole numbers (`v_q1`), another run | 61, dips to 53 to 58 at two places (that prototype sent the whole maps, 340 KB, for every dug block; most likely the cause, not proved) | | |
| the tidier text (`v_p73`), run 12 | **39 to 61: not steady** | 40 to 60 | 53 to 61 |

So 60 is reached and proved with `v_y1` and with the sampled sun. **It is not yet proved for the final form** (gap maps, guards): that is the first thing to measure.

| Part | Gain on the device (whole frame, mean of the views) | The picture | Work |
|---|---|---|---|
| **A. The walk by column heights** instead of cell by cell | walk alone 9.8 to 2.8 ms (12 views); 34.6 turns a pixel become 10.8 | equal; only rays that run exactly through an edge of a cell may choose the other neighbour | core map, planner, both hosts, GLSL and C++ twin |
| **B. `vox_light`**: sky light, lamp light and corner shade from the same 4 reads, instead of 11 | 2.05 ms | bit for bit | a native, GLSL and C++ twin, the cart |
| **C. The writer's own waste**: `const` names as numbers (they are uniforms today), the ordered dither without its loop, a hit kept as whole numbers and a struct, nothing worked out twice for the fog | together 2.5 to 3 ms (generated 8.1, now 5.5; written by hand 5.0) | bit for bit | writer, prelude, the cart |
| **D. The fused pass** | 1.0 to 1.3 ms of GPU and 1.5 ms of CPU calls | bit for bit (the window's bytes) | both hosts, the writer's `main` |
| **E. `vox_clear`**: exact sun shadows by a walk for climbing rays | costs 0.5 to 0.7 ms more than 8 sample points; a second full walk costs 1.5 | better than today: a pillar has its whole shadow, no speckled edges. Equal to today's exact walk | a native, GLSL and C++ twin, the cart |
| **F. The gap map** (what is free under a tree, an arch, a cave roof) | 0.2 dearer on the mean, **2.5 cheaper on the worst view** (a giant tree) | equal | two more bytes in A's map |

**Measured and left out** (do not build): bricks of 4 x 4 x 4 cells as 64-bit masks (6.8 against 2.8 ms for the walk; near the ground every brick is filled); a distance to the nearest filled brick on top (no more gain); cells stored brick by brick (slower);
masks for the sun's sample points (nothing); a sun map with a quick accept (nothing); `mediump` (nothing, tried on all of the light and colour arithmetic); an early end at the highest block near the eye (0.05 ms); a turn budget in the walk (0.2 ms, not needed, see "Limits");
the halo in three passes (0 ms in flow, and up to 10 of 255 away from the pinned look); shading every second pixel (not needed, and the ordered dither would break). The display alone costs 4.2 ms with the halo and 2.5 without; the last pass over the 640 x 576 window is most of it.

#### A. The map of heights

Two textures beside each of the three copies of the cells, always this size, whatever the world's size: **`u_vh`, RGBA8UI, 256 wide, 320 high**, the whole map, and **`u_vt`, R8UI, 256 x 320**, its byte r alone at the same places (added after run 12, because the measured shader read it that way; if one texture proves as fast, `u_vt` goes).

| Texel | What it is about |
|---|---|
| `(z, x)`, x and z 0..255 | the column (x, z) |
| `(gz, 256 + gx)`, 0..63 | the group of 4 x 4 columns `gx = x >> 2`, `gz = z >> 2` |

| Byte | A column | A group |
|---|---|---|
| r | `h`: 1 + the y of its highest block of any kind (water and reeds too), 0 for a column without a block. The same number as `State::cover` when that is fresh | the largest `h` of its columns |
| g | `g`: the top of the ground (y + 1 of a block, or 0) under the **largest** run of free cells below `h`; the lowest such run if two are equal; `h` when there is none | the largest `g` |
| b | `k`: the y of the block that hangs over that run; 255 when there is none | the smallest `k` |
| a | 0 | 0 |

A cell is free when its byte is 0 or has bit 7 (air). Outside the world every column is `0, 0, 255`. Free for a ray is therefore every y from `h` up, and every y from `g` to below `k`. For a group these hold for all of its columns at once (`g < k` is not required: then no ray passes the test).

**Who keeps it, and when.** The core, in `console_vox_gpu.cpp`: **one live map** on the CPU (327,680 bytes), `heights_sync()`. It goes over the cell rows whose stamp is newer than the last sync, works the columns that touch those rows out again from the cells themselves (not from
`cover`, which is stale while the light is not made), and for a column whose three bytes changed writes the texel, its group's texel, and marks map row `x` and map row `256 + gx` as owed to all three copies. A world whose height is not a divisor of 2,048 has columns
that lie in two rows: either row's stamp makes the column new. `gpu_plan()` calls it first, and so does the CPU walk when a cell changed since. A new world, a load and a device loss owe every row. `world_top()` becomes the largest r of the group rows.
Changes of light alone never change a texel; if the scan shows up in a profile, let the block writers (`console_vox.cpp`, `console_vox_pack.cpp`, `light_change`) stamp a second table and scan only that.

**The planner.** A new kind of operation, `kind 2`: upload map rows `row .. row + rows - 1` of copy `copy` (256 texels, 1,024 bytes a row of `u_vh`, and 256 bytes of `u_vt` from a second array `ec_vox_tops()`) from `ec_vox_heights()` (new, the live map). `kind 0` makes the map's texture together with the copy's. Neighbouring rows are joined like cell rows
(a gap of one). They come out of the same byte budget. **A copy is complete, and may be drawn from, only when it owes neither a cell row nor a map row**; that keeps a map and its cells of one moment. One dug block is at most 4 more calls and 2,560 bytes a copy, and none when the highest block and the gap stay.
Hosts: `ShaderGl::vox_frame`, `EPS` in `shader.js`: `TexSubImage2D(0, row, 256, rows, RGBA_INTEGER, UNSIGNED_BYTE)`, `NEAREST`, `CLAMP_TO_EDGE`; a blank map (every texel `0, 0, 255, 0`) while no copy is complete.

#### A, B, E. The GLSL of the prelude

**Read this first: on this chip the shape of the text decides, not only the work it does.** `v_q2.frag` measured 6.7 ms on the mean of the views and 10.1 on the worst (run 11). A tidier text of the same algorithm, `v_p73.frag` (one read of `u_vh` a turn kept in a `uvec4`, the hit copied into a global,
`clear` asking for water, the input tests, corner shade by flags), draws the same picture and measured **11.0 and 16.2** (run 12). It stood here in the first two commits of this section: **do not build from it.** Which of its changes costs the 4 ms is not known.
The likely reason is registers: a shader that needs more than half of them runs with half the threads. So: start from the text below, change one thing at a time, and measure each on the device; a folder with the steps between the two is ready (see "Open").

The text below is `v_q2.frag` with the map's names and layout and the guards marked (G). It gives the same picture as today's exact walk (63 views on Mesa), but **with the guards and this layout it has not been measured** (`v_s2.frag`). It still lacks the tests of `from`, `dir` and `reach` against infinity and NaN
that today's `e_vox_walk` begins with (`!(abs(x) < 1.0e6)`): they are needed for safety, before the first loop. It replaces `e_vhit`, `e_vox_walk` and `e_vox_h` in `kVoxGlsl`; everything else there stays. `e_vox_go` is the walk behind `walk(vox, ...)`: write its whole numbers into the cart's `Hit` as whole numbers. `e_vox_light3` goes after `e_vchan`; the measured shader compared the three neighbours with three ids instead of reading flags.

```glsl
// ---- the block world's walk by heights (CPU twin: console_vox_gpu.cpp; keep them equal operation for operation) ----
uniform highp usampler2D u_vt, u_vh;              // u_vt: the tops alone, read every turn; u_vh: the whole map, read only where the top does not free the way
int e_vox_cell(int i) { return int(texelFetch(u_vox, ivec2(i & 2047, i >> 11), 0).r); }
struct VHit { ivec3 c; int side, id; float t, u, v; };   // id: the block | its flags << 8
bool e_vox_near1(float t, vec3 d, int side) { return t < 9.0 * abs(side == 1 ? d.x : (side == 2 ? d.z : d.y)); }
bool e_vox_try(int i, ivec3 c, float t, int side, vec3 f, vec3 d, bool wet, inout VHit h) {
  int id = int(texelFetch(u_vox, ivec2(i & 2047, i >> 11), 0).r);
  if (id == 0 || id >= 128) return false;
  int kind = e_vlook(163, id);
  if (wet && (kind & 1) != 0) return false;
  vec3 q = f + d * t - vec3(c);
  h.u = clamp(side == 1 ? q.z : q.x, 0.0, 0.999);
  h.v = clamp((side == 1 || side == 2) ? 0.999 - q.y : q.z, 0.0, 0.999);
  if ((kind & 4) != 0 && e_vox_near1(t, d, side)) {
    int ti = e_vlook(side == 0 ? 162 : 161, id);
    if (ti < 160 && e_vlook(ti, int(h.v * 8.0) * 8 + int(h.u * 8.0)) == 255) return false;
  }
  h.c = c; h.side = side; h.id = id | (kind << 8); h.t = t;
  return true;
}
void e_vox_go(vec3 f, vec3 d, float reach, out VHit h) {
  h.id = 0; h.c = ivec3(0); h.side = 0; h.t = reach; h.u = 0.0; h.v = 0.0;
  ivec3 c = ivec3(floor(f));
  vec3 q = step(0.0, d), inv = 1.0 / (max(abs(d), vec3(0.000001)) * (q * 2.0 - 1.0));
  ivec2 st = ivec2(q.xz) * 2 - 1;
  bool up = d.y >= 0.0;
  float far = up ? min(reach, (float(u_vdt) - f.y) * inv.y) : reach;
  bool wet = (e_vox_kind(e_vox_get(c.x, c.y, c.z)) & 1) != 0;
  ivec2 g = c.xz >> 2, gn = (ivec2(u_vdx, u_vdz) + 3) >> 2;
  vec2 tg = (vec2(g << 2) + 4.0 * q.xz - f.xz) * inv.xz, dg = 4.0 * abs(inv.xz);
  float t = 0.0;
  int side = -1;                                  // -1: still in the cell the ray starts in, which is never a hit
  for (int i = 0; i < 48; i++) {                  // group by group, then column by column, then cell by cell
    float te = min(tg.x, tg.y);
    float hh = float(texelFetch(u_vt, ivec2(g.y, 256 + g.x), 0).r);
    float tH = (hh - f.y) * inv.y;
    bool in4 = up ? tH > t : tH < te;
    if (in4) { vec2 k = (vec2(texelFetch(u_vh, ivec2(g.y, 256 + g.x), 0).gb) - f.y) * inv.y; in4 = up ? !(k.x <= t && k.y >= te) : !(k.y <= t && k.x >= te); }
    if (in4) {
      float tc = up ? t : max(t, tH);
      ivec2 lo = g << 2;
      ivec2 p = clamp(ivec2(floor(f.xz + d.xz * tc)), lo, lo + 3);
      vec2 tx = (vec2(p) + q.xz - f.xz) * inv.xz, dx = abs(inv.xz);
      for (int j = 0; j < 8; j++) {
        float tn = max(min(tx.x, tx.y), tc);              // (G) max
        float hc = float(texelFetch(u_vt, p.yx, 0).r);
        float th = (hc - f.y) * inv.y;
        bool in1 = up ? th > tc : th < tn;
        if (in1) { vec2 k = (vec2(texelFetch(u_vh, p.yx, 0).gb) - f.y) * inv.y; in1 = up ? !(k.x <= tc && k.y >= tn) : !(k.y <= tc && k.x >= tn); }
        if (in1) {
          int y = min(int(floor(f.y + d.y * tc)), int(hc) - 1), s = side; float tt = tc;
          if (!up && th >= tc && c.y >= int(hc)) { y = int(hc) - 1; tt = th; s = 0; }
          if (s < 0) y = c.y;
          int base = (p.x * u_vdz + p.y) * u_vdy;
          for (int k = 0; k < 64; k++) {
            if (tt > far || y < 0) break;                       // (G) y < 0
            if (s >= 0 && e_vox_try(base + y, ivec3(p.x, y, p.y), tt, s, f, d, wet, h)) return;
            if (up) { y++; tt = (float(y) - f.y) * inv.y; s = 3; if (float(y) >= hc) break; }
            else { tt = (float(y) - f.y) * inv.y; y--; s = 0; }
            if (tt >= tn) break;
          }
        }
        if (tn >= te || tn > far) break;
        tc = tn;
        if (tx.x < tx.y) { p.x += st.x; tx.x += dx.x; side = 1; } else { p.y += st.y; tx.y += dx.y; side = 2; }
        if (uint((p.x ^ lo.x) | (p.y ^ lo.y)) > 3u) break;    // (G) rounding may say one more column: never look outside the group
      }
    }
    if (te > far) break;
    t = te;
    if (tg.x < tg.y) { g.x += st.x; tg.x += dg.x; side = 1; if (g.x < 0 || g.x >= gn.x) break; } else { g.y += st.y; tg.y += dg.y; side = 2; if (g.y < 0 || g.y >= gn.y) break; }
  }
}
float e_vox_clear(vec3 f, vec3 d, float reach) {
  ivec2 p = ivec2(floor(f.xz));
  if (p.x < 0 || p.y < 0 || p.x >= u_vdx || p.y >= u_vdz) return 1.0;
  vec2 q = step(vec2(0.0), d.xz), inv = 1.0 / (max(abs(d.xz), vec2(0.000001)) * (q * 2.0 - 1.0)), dx = abs(inv);
  ivec2 st = ivec2(q) * 2 - 1, g = p >> 2, gn = (ivec2(u_vdx, u_vdz) + 3) >> 2;
  float ivy = 1.0 / max(d.y, 0.000001), far = min(reach, (float(u_vdt) - f.y) * ivy), t = 0.0;
  vec2 tg = (vec2(g << 2) + 4.0 * q - f.xz) * inv;
  int side = -1;
  VHit h; int oy = int(floor(f.y));
  for (int i = 0; i < 48; i++) {
    float te = min(tg.x, tg.y);
    bool in4 = (float(texelFetch(u_vt, ivec2(g.y, 256 + g.x), 0).r) - f.y) * ivy > t;
    if (in4) { vec2 k = (vec2(texelFetch(u_vh, ivec2(g.y, 256 + g.x), 0).gb) - f.y) * ivy; in4 = !(k.x <= t && k.y >= te); }
    if (in4) {
      float tc = t;
      ivec2 lo = g << 2; p = clamp(ivec2(floor(f.xz + d.xz * tc)), lo, lo + 3);
      vec2 tx = (vec2(p) + q - f.xz) * inv;
      for (int j = 0; j < 8; j++) {
        float tn = max(min(tx.x, tx.y), tc), hc = float(texelFetch(u_vt, p.yx, 0).r);
        bool in1 = (hc - f.y) * ivy > tc;
        if (in1) { vec2 k = (vec2(texelFetch(u_vh, p.yx, 0).gb) - f.y) * ivy; in1 = !(k.x <= tc && k.y >= tn); }
        if (in1) {
          int y = side < 0 ? oy : int(floor(f.y + d.y * tc)), base = (p.x * u_vdz + p.y) * u_vdy, s = side; float tt = tc;
          for (int k = 0; k < 64; k++) {
            if (tt > far) break;
            if (s >= 0 && y >= 0 && e_vox_try(base + y, ivec3(p.x, y, p.y), tt, s, f, d, false, h)) return 0.0;
            y++; tt = (float(y) - f.y) * ivy; s = 3;
            if (float(y) >= hc || tt >= tn) break;
          }
        }
        if (tn >= te || tn > far) break;
        tc = tn;
        if (tx.x < tx.y) { p.x += st.x; tx.x += dx.x; side = 1; } else { p.y += st.y; tx.y += dx.y; side = 2; }
        if (uint((p.x ^ lo.x) | (p.y ^ lo.y)) > 3u) break;    // (G) rounding may say one more column: never look outside the group
      }
    }
    if (te > far) break;
    t = te;
    if (tg.x < tg.y) { g.x += st.x; tg.x += 4.0 * dx.x; side = 1; if (g.x < 0 || g.x >= gn.x) break; } else { g.y += st.y; tg.y += 4.0 * dx.y; side = 2; if (g.y < 0 || g.y >= gn.y) break; }
  }
  return 1.0;
}
// (goes after e_vchan) the light in front of a face from four cells: x the sky's, y the lamps' (as e_vox_light), z the corner shade 0..1. cs as e_vox_light's; two blocks (0: none) and liquid cast no shade
vec3 e_vox_light3(int cs, int soft1, int soft2) {
  float u = e_vuv.x, v = e_vuv.y;
  ivec3 p = ivec3((cs & 255) - 1, ((cs >> 8) & 255) - 1, ((cs >> 16) & 255) - 1), sa = ivec3(1, 0, 0), sb = ivec3(0, 0, 1);
  int side = (cs >> 24) & 255;
  float fa = u, fb = v;
  if (side == 1) { sa = ivec3(0, 0, 1); sb = ivec3(0, 1, 0); fb = 1.0 - v; }
  else if (side == 2) { sb = ivec3(0, 1, 0); fb = 1.0 - v; }
  if (fa < 0.5) sa = -sa;
  if (fb < 0.5) sb = -sb;
  int r0, ra, rb, rd;
  if (p.x > 0 && p.z > 0 && p.y > 0 && p.x < u_vdx - 1 && p.z < u_vdz - 1 && p.y < u_vdy - 1) {   // away from the world's walls: neighbours by offsets
    int i = (p.x * u_vdz + p.z) * u_vdy + p.y, oa = (sa.x * u_vdz + sa.z) * u_vdy + sa.y, ob = (sb.x * u_vdz + sb.z) * u_vdy + sb.y;
    r0 = e_vox_cell(i); ra = e_vox_cell(i + oa); rb = e_vox_cell(i + ob); rd = e_vox_cell(i + oa + ob);
  } else {
    ivec3 a = p + sa, b = p + sb, e = a + sb;
    r0 = e_vox_raw(p.x, p.y, p.z); ra = e_vox_raw(a.x, a.y, a.z); rb = e_vox_raw(b.x, b.y, b.z); rd = e_vox_raw(e.x, e.y, e.z);
  }
  bool aa = ra >= 128, ab = rb >= 128, ad = rd >= 128;
  vec2 own = r0 >= 128 ? vec2(e_vchan(r0, 0), e_vchan(r0, 1)) : vec2(0.0), dim = own * 0.8;
  vec2 la = aa ? vec2(e_vchan(ra, 0), e_vchan(ra, 1)) : dim, lb = ab ? vec2(e_vchan(rb, 0), e_vchan(rb, 1)) : dim;
  vec2 ld = (!aa && !ab) ? la : (ad ? vec2(e_vchan(rd, 0), e_vchan(rd, 1)) : dim);
  float wa = abs(fa - 0.5), wb = abs(fb - 0.5);
  vec2 l = own * (1.0 - wa) * (1.0 - wb) + la * wa * (1.0 - wb) + lb * (1.0 - wa) * wb + ld * wa * wb;
  bool ba = !aa && ra != 0 && ra != soft1 && ra != soft2 && (e_vox_kind(ra) & 1) == 0, bb = !ab && rb != 0 && rb != soft1 && rb != soft2 && (e_vox_kind(rb) & 1) == 0;
  bool bd = (ba && bb) || (!ad && rd != 0 && rd != soft1 && rd != soft2 && (e_vox_kind(rd) & 1) == 0);
  return vec3(l, (ba ? wa * (1.0 - wb) : 0.0) + (bb ? (1.0 - wa) * wb : 0.0) + (bd ? wa * wb : 0.0));
}
float e_dither(float x, float y) {      // the same numbers as today's loop
  int yi = int(y), xx = int(x) ^ yi;
  int v = ((yi & 4) << 3) | ((xx & 4) << 2) | ((yi & 2) << 2) | ((xx & 2) << 1) | ((yi & 1) << 1) | (xx & 1);
  return (float(v) + 0.5) / 64.0;
}
```

**Natives and names for the author** (they exist only in a cart with an `@shader`, as 2.8 says):

| Write in a shader | Meaning |
|---|---|
| `walk(vox, from, dir, reach)` | unchanged: same `Hit`, same rules for liquid and cut-out blocks |
| `vox_clear(p: vec3, d: vec3, reach: f32) -> f32` | 1.0 when nothing stands in the way of a **climbing** ray, exactly when `walk(vox, p, d, reach).id == 0`; else 0.0. A ray that does not climb (`d.y <= 0`) gives 0.0: light does not come from below. For the sun: `vox_clear(h.at, sun, 24.0)`. It does not touch the last walk's hit |
| `vox_light(h: Hit, soft1: i64, soft2: i64) -> vec3` | x the sky's light and y the lamps' light, exactly `vox_glow_sky(h)` and `vox_glow_lamp(h)`; z the corner shade 0 to 1, exactly the cart's `gl_corner(h)`. Liquid and the two named blocks cast no corner shade (0: none); Cairnlight names its reeds and its sprout |

Bindings: `__vox_hi(i) -> i64` (0 x, 1 y, 2 z, 3 side, 4 id, 5 kind) beside `__vox_h(i) -> f32` (3 far, 5 u, 6 v; the others go), `__vox_clear(7 x f32) -> f32`, `__vox_l3(cs, soft1, soft2)` which stores the three numbers and `__vox_l(i) -> f32` which reads them (a native returns one number; the GLSL writer may
emit `e_vox_light3` as one `vec3`). The Ember helper `vox_walk` in `shader_prep.cpp` takes its whole numbers from `__vox_hi` and works out `at` and `out` as today; `vox_kind(h)` of the last walk's hit may answer from `__vox_hi(5)`. Costs for the work limit: `__vox_walk` stays 12,000, `__vox_clear` 12,000, `__vox_l3` 2,500.

**The CPU twins** (`console_vox_gpu.cpp`) are the same text in C++ `float`, compiled with `-ffp-contract=off`, reading the live map. `chosen()` in `walk_fuzz.cpp` is `walk` already, operation for operation; `clear` and `light3` are the GLSL above with `std::floor`, `std::min`, `std::max` in the same order. A shader drawn by the CPU gets faster too.
The old cell walk stays in the test as the reference, not in the core.

#### C. The writer and the cart

- `Writer::ident` (`shader_glsl.cpp`): a global with `is_const` and a literal value (after folding) is written as the number, `f32` with a point, and is **not** a uniform. Cairnlight has 19 of them; its profiling switches (`gl_off`, `gl_half`, `gl_sn`, `gl_sstep`, `gl_sfar`) go away or become `const`.
- `gpu.ember`: `land` calls `vox_light` once, in place of `vox_glow_sky`, `vox_glow_lamp` and `gl_corner`; the sun is `vox_clear(h.at, gl_sun, gl_shadow)` for FULL, the sky-light estimate stays for PLAIN; the fog's direction, colour and brightness are worked out once, and only where `fogf > 0`.
- FULL with the exact sun and FAR (40) stay the defaults. FARTHEST (56) costs about 0.6 ms more.
- The reach is not cut for steep rays. A climbing ray ends early only above the world's highest block, so a tall cairn shows to its top.

#### D. The fused pass

**What it replaces:** for a frame with exactly one `shade` call that covers the whole screen, of a shader that neither reads the picture nor may leave a pixel (`ec_shader_info(k, 1) & 3` is 0): the shader's pass, the two merge passes (`resolve` for colour and for light) and the display's P0. One pass of 160 x 144 with **three colour attachments**:

| Location | Texture | Contents | Read by |
|---|---|---|---|
| 0 | a new `cells`, RGBA8, NEAREST | the shown colour and the self-cut, exactly what P0 writes | the window pass (P7), in place of `cells_` |
| 1 | today's `o_idx_` (RGBA8) | colour index in red | the halo's first pass (P1), Calm's read-back, tests |
| 2 | today's `o_lvl_` (RGBA8) | light 0..100 or 255 in red | the same |

P1 to P7 run unchanged. The generated `main`, compared fused and not fused, byte for byte (the shader's result stays the one packed number of `lit` and `deep`: a cart may keep it in a variable and choose between two, so it must not become globals; that would save only 0.15 ms):

```glsl
layout(location = 0) out vec4 o_col;
layout(location = 1) out mediump vec4 o_idx;
layout(location = 2) out mediump vec4 o_lvl;
uniform sampler2D u_fb, u_lp, u_hu, u_dz;      // the core's picture, its light plane, and the two away planes, as the merge pass has them
uniform mediump sampler2D u_lut;               // the display's 16 x 256 table
uniform int u_fuse, u_plane, u_away;
uniform float u_level;                         // the backlight level P0 would get
void main() {
  ivec2 p = ivec2(gl_FragCoord.xy);
  int fb = 16, hu = 0;
  if (u_fuse != 0) { fb = int(texelFetch(u_fb, p, 0).r * 255.0 + 0.5); if (u_away != 0) hu = int(texelFetch(u_hu, p, 0).r * 255.0 + 0.5); }
  bool over = fb < 16;                         // the cart drew over the shader here: HUD, text, a sprite
  int idx = fb, d16 = 65535, sidx = 0; float lvl = 255.0, slvl = 255.0;
  if (!over || hu >= 16) {                     // under an opaque HUD pixel the shader is not worked out at all
    int v = e_NAME(floor(gl_FragCoord.x) + u_view.x, floor(gl_FragCoord.y) + u_view.y);
    if (v < 0) { o_col = vec4(16.0 / 255.0, 1.0, 1.0, 1.0); o_idx = vec4(0.0); o_lvl = vec4(0.0); return; }   // leave the pixel: never in a fused call
    int dp = (v >> 16) & 32767, lb = (v >> 8) & 127, c = v & 15;
    d16 = dp == 0 ? 65535 : dp - 1;
    sidx = ((c < 8 ? u_pal0 : u_pal1) >> (4 * (c & 7))) & 15; slvl = lb > 0 ? float(lb - 1) : u_view.w;
    if (over) { vec4 z = texelFetch(u_dz, p, 0); if (int(z.r * 255.0 + 0.5) + 256 * int(z.a * 255.0 + 0.5) >= d16) over = false; }   // the sprite stands behind the land
  }
  if (over) { if (u_plane != 0) lvl = floor(texelFetch(u_lp, p, 0).r * 255.0 + 0.5); }
  else { idx = sidx; lvl = slvl; }
  if (u_fuse == 0) { o_col = vec4(float(idx) / 255.0, lvl / 255.0, float(d16 & 255) / 255.0, float(d16 >> 8) / 255.0); o_idx = vec4(0.0); o_lvl = vec4(0.0); return; }   // today's output
  o_idx = vec4(float(idx) / 255.0, 0.0, 0.0, 1.0);
  o_lvl = vec4(lvl / 255.0, 0.0, 0.0, 1.0);
  o_col = texture(u_lut, vec2((float(idx) + 0.5) / 16.0, ((lvl > 100.5 ? u_level : lvl) + 0.5) / 256.0));
}
```

- `u_fuse` keeps it **one program**: a compile takes 1.3 to 2.2 s on the handheld, so there must not be a second one. With 0 it draws a call as today (`o_idx` and `o_lvl` have no attachment then), so a second `shade` in a frame, a rectangle (the loading pixel) or a shader that may leave a pixel takes today's way without a stall.
- **Order.** The pass needs the display's table and level of *this* frame. Draw it from where the display draws P0 (a hook in `DisplayGl::passes`, `pipe.draw` on the web), not before the model has taken over the palette, or a palette change shows a frame late. Prepare the uploads (cells, map, the four planes) before.
- With Calm on, which reads the merged picture back before it knows the level, use today's way.
- **Carts without a shader, and every other frame: call for call as today.** Other shader carts with one full-screen `shade` gain the same 1.0 ms and 1.5 ms of CPU. The clear before the pass stays (the chip then does not load the old picture).
- WebGL2: `drawBuffers` with three attachments is core. Keep `u_fb` to `u_dz` on the units the merge pass uses; a shader has at most 16 samplers: `u_vox`, `u_vlook`, `u_vh`, `u_lut`, four planes and four arrays are 12.

#### Limits

- **A stranger's cart cannot make the walk long.** Not a counter bounds it but the way it goes: at most 48 groups, in each the columns the straight ray crosses, in each column the cells between two heights, each once. Fuzzed with zero, tiny, huge, infinite and NaN positions, directions and reaches: at most 205 turns (today's walk: up to 192).
  The static product of the loops is large, so the input tests at the start (`abs(x) < 1.0e6`) must stay.
- **No read outside.** The group loop ends when it leaves the map of groups; the column loop ends when it leaves its group, by whole numbers, because the sums of `t` may say one column more; cells are read only where `0 <= y < h`, and `h` is 0 outside the world, so a world whose sides are no multiples of 4 needs no further test. In the fuzz a build without the group test
  read outside the map at once, and one without `y < 0` read under the world's floor in columns without a block.
- The first cell is never a hit, also when the eye stands exactly on a whole number (`side == -1` marks it).
- Reach: 48 groups are about 136 blocks on the worst slant, as today's 192 cells.

#### Tests, each with a control that must fail

| Test | Control |
|---|---|
| **The walk against the old cell walk** (`walk_fuzz.cpp`, to become a ctest): 1.6 million rays in 400 random worlds of odd sizes with water, cut-outs, caves, whole-number starts and rays along an axis, and 10.5 million over a captured island. Measured: **0 differ**; 17 of 10.5 million run through an edge (two planes at the same `t`) and may choose the other neighbour | drop the group test: reads outside; take `h` one too low: hits missing |
| The live map after every kind of change (block, box, ball, lamp, pack and unpack, new world, a world 48 high) equals one made from nothing | do not stamp one writer |
| A copy is reported ready only when cells **and** map, read back from the GPU, equal the core's | forget `kind 2` for one copy: the picture tears (with a missing map up to 90% of the pixels differ) |
| `vox_clear(p, d, r)` equals `walk(...).id == 0` for climbing rays, also from inside water | pass liquid as solid |
| `vox_light` equals `vox_glow_sky`, `vox_glow_lamp` and the old `gl_corner` at every face of a test world, at its walls too | swap the two axes of one side |
| GPU against CPU by 5.4 on the test worlds and on Cairnlight's land by day, at dusk, at night, under water | the old map after a change |
| The window's bytes with `u_fuse` 1 and 0 are equal: HUD, a sprite before and behind a hill, a dimmed backlight, a palette change in the same frame | read the table before the palette is taken over |
| Every existing cart: same units, same framebuffer hash; carts without `shade`: same GL calls (`display_gl_recorder.hpp`) | |
| The ANS13: the tour carts, day, night and view 56, no second under 59 after the first five | (result in "Built and joined": day view 40 has one second at 58, day view 56 four at 56 to 58, the others none; every run has one bad second at the start of play) |

#### Built and joined (2026-12-23, `feat/cairnlight-fast`; what the four parts made, the final table)

The contract was built by four parts and joined here (core `feat/cf-core`, native `feat/cf-native`, web `feat/cf-web`, game `feat/cf-game`). What differs from the text above:

- **One map texture, one meaning of each byte.** `u_vt` and `ec_vox_tops()` are gone from the core, both hosts and the tests: the generated shader reads `u_vh` only (one RGBA read a turn), so a kind 2 operation is the 1,024 byte rows of `ec_vox_heights()` and a copy of a 64-wide world owes 80 rows, not 320. Byte r is 1 + the top, g the top of the ground under the largest gap, b the underside of what hangs over it, a 0; outside the world `0, 0, 255, 0`.
- **The walk** is the measured text of the planner (`v_n4`), written by the writer itself: the library's `walk(vox, ...)` becomes `S_Hit e_vox_walk(...)` built from a local `VHit`; a ray whose numbers are broken (|from| + |dir| + |reach| not below 1e6; `reach` is cut to 1e5 first), that starts outside the world's columns or under its floor, finds nothing and is not repaired. Declared costs: walk 12,000, `vox_clear` 12,000, `vox_light3` 2,500. `vox_light(h, ...)` of this plan is `vox_light3(h, soft1, soft2) -> vec3` in the shader language, because `vox_light(x, y, z)` is already the cell-light native. `ember_voxcs` packs 9 bits a field now (a face at x = 255 was dark).
- **The fused pass** is in both hosts (`EMBER_NO_FUSE=1` / `R.setFuse(false)` turn it off); the window's bytes equal the separate passes in every test scene. It is used only for one full-screen call that reads no picture and may leave no pixel, with no Calm.
- **The sun by 8 sample points is the default; the exact sun is a constant of the cart.** `vox_clear` is built, exact and tested (core, GPU against CPU), and gives whole shadows; but with it in the cart's shader the day tour on the handheld did not hold 59 (table below), with the sample points it does. `GL_SUN_EXACT` in `gpu.ember` is 0; with 1 the cart uses `vox_clear`. Hybrids (exact within 8 or 14 blocks, sampled beyond) and shorter reaches (12, 16 blocks) were measured and fell short as well. Why is not known: repeats of one cart differ by about 1 frame a second and `hy8` (58.6) beat `hy14` (57.2), so the data do not say whether the cost is the walk's presence in the program (registers, as the planner suspected for `v_p73`) or the pixels that use it.
- **The speed in the real console** (ANS13, old build `3859e05f` against this one, both on the same carts; in a work folder outside the repository; frames a second for every second, counted from the start of play, which is about 10 s after the process started, the cart's compile and its world's build coming first). Tours of the game, all FULL, 65 s of play; the table counts seconds 12 to 59 (48 seconds); the second 10 to 12 of each run are in the next list.

| Tour | Before: mean / lowest second / seconds under 59 | After: mean / lowest second / seconds under 59 |
|---|---|---|
| day, view 40 (the default) | 41.6 / 33 / 48 | **60.4 / 58 / 1** (two runs, the final build; 60.3 / 58 / 1) |
| day, view 56 | 38.1 / 28 / 49 | 59.9 / 56 / 4 |
| day, view 24 | | 60.8 / 59 / 0 |
| dusk, view 40 | 44.8 / 34 / 49 | 60.8 / 59 / 0 |
| night, 48 lamps, view 40 | 45.4 / 34 / 48 | 61.0 / 60 / 0 |
| day, view 40, PLAIN | | 61.0 / 60 / 0 |
| *controls and the road not taken* (day, view 40; the three before the last row were run on the build before the water's second round) | | |
| the same without the fused pass (`EMBER_NO_FUSE=1`) | | 55.9 / 49 / 39 (view 56: 54.2 / 48 / 43) |
| exact sun (`vox_clear`) instead of the sample points | | 57.5 / 52 / 29 (view 56: 55.9 / 50 / 38) |
| exact within 14 blocks, sampled beyond (`hy14`); within 8 (`hy8`); 26 seconds | | 56.2 / 52 / 20; 58.0 / 55 / 15 |
| exact sun, its reach 12 or 16 blocks instead of 24; 26 seconds | | 56.8 / 53 / 18; 56.5 / 52 / 18 |
| no sun at all (control); 26 seconds | | 60.8 / 60 / 0 |

The standing scenes (the carts `cl_<scene>_v<view>_<light>`, 26 s each, so 16 s of play):

| Scene (ANS13, seconds from the start of play at about 10 s: mean of seconds 10 to 19 / lowest second from 13 on / the second 10) | Before | After |
|---|---|---|
| day, view 24, FULL | 44.0 / 42 / 48 | 59.9 / 61 / 50 |
| day, view 24, PLAIN | 51.3 / 50 / 49 | 59.8 / 61 / 50 |
| day, view 40, FULL | 37.8 / 36 / 46 | 59.6 / 60 / 49 |
| day, view 40, PLAIN | 43.8 / 42 / 48 | 60.0 / 61 / 52 |
| day, view 56, FULL | 34.6 / 32 / 46 | 59.5 / 59 / 49 |
| day, view 56, PLAIN | 39.2 / 36 / 46 | 59.9 / 61 / 50 |
| night, 48 lamps, view 24, FULL | 47.1 / 46 / 47 | 59.7 / 61 / 48 |
| night, 48 lamps, view 24, PLAIN | 50.7 / 50 / 47 | 59.9 / 61 / 50 |
| night, 48 lamps, view 40, FULL | 40.8 / 39 / 46 | 59.5 / 61 / 46 |
| night, 48 lamps, view 40, PLAIN | 43.4 / 42 / 46 | 59.6 / 61 / 47 |
| night, 48 lamps, view 56, FULL | 36.7 / 34 / 45 | 59.7 / 61 / 48 |
| night, 48 lamps, view 56, PLAIN | 39.0 / 37 / 46 | 59.8 / 61 / 49 |
| dusk, view 40, FULL | 38.0 / 35 / 45 | 59.4 / 60 / 49 |
| forest, view 40, FULL | 40.6 / 38 / 49 | 59.6 / 59 / 51 |
| forest, view 56, FULL | 38.0 / 34 / 48 | 59.2 / 59 / 50 |
| cave, view 40, FULL | 55.7 / 53 / 51 | 59.5 / 61 / 49 |
| steep hillside, view 40, FULL | 42.4 / 39 / 46 | 59.8 / 61 / 50 |
| steep hillside, view 56, FULL | 39.1 / 35 / 44 | 58.4 / 59 / 48 |
| lake (water in view), view 40, FULL | - | 60.1 / 61 / 52 |
| lake (water in view), view 40, PLAIN | - | 60.1 / 61 / 52 |

The final build (with the shallow water of `feat/cf-game` d024764d) was measured again on five scenes and two tours: the lake 61 in every second but the start of play (52, 53), day, forest and steep hillside at view 40 the same (50, 51, 50 at the start of play, 58 to 61 after), the day tours at view 40 and 56 with a lowest second of 58 and 57 (59.9 to 60.3 on average).

- **What stays under 60 on the handheld.** (1) The first second of a cart: the driver compiles the shader, 2.7 s in one frame, before the first picture. (2) The second after it: 55 to 58 frames while the three copies of the world are sent (24 frames of 512 KB). (3) **The start of play**, in every run of every cart, old build and new: the second at about 10 s has 46 to 52 frames, and the next one or two 53 to 61 on the tours (day view 40: 50, 61, 59) while the old build is already on its way down (46, 39, 38). It was found by native: a tick of 20 ms (the light's first settling), 80 to 90 upload calls and about 470 KB a frame for a couple of frames, and 8 ms of `vox_frame`; a smaller upload budget (128 or 64 KB) did not help. Not removed; about 12 frames of 60 are lost once, 0.2 s.

#### Open

- **Settled by the join:** FULL's sun is the 8 sample points, because the exact sun did not hold 59 on the day tour (table above); the final text of the walk (core's `m1`, the writer's own) measured on the handheld, land pass alone, 40 views: 7.36 / 11.6 to 11.8 ms mean / worst against 7.4 / 11.5 asked (`v_q2` 6.64 / 9.9, `v_n4` 7.13 / 11.2). The land pass was not measured again after the water was added.
- The start of play (the second at about 10 s, 46 to 52 frames, see the list above) and the cart's first two seconds: not removed. Ideas: keep the program binary (`GL_OES_get_program_binary`) in the saves, so only the first start of a build pays the 2.7 s; send the two copies the picture does not need at a trickle; find out what the first tick of play does (the light's settling, 20 ms) and spread it.
- The exact sun as a light setting: if the cost is the walk's presence in the program, it needs its own `@shader` (the 300 lines of the land shader twice, or a way to name a shader with a compile-time switch); find out first (a bench of the generated land shader with and without the dead branch, the cf_text3 way). If it is built: `GL_SUN_EXACT` is the cart's constant.
- A kind 2 operation sends full rows of 256 texels; a world 64 or 128 wide uses a quarter or a half of each. `UNPACK_ROW_LENGTH` with the width of the world would send 256 or 512 bytes a row (the small-budget fills of `shader_gl_test` would take 2 to 3 times fewer frames); at the hosts' 512 KB a frame every change is drawn in the frame it is made anyway.
- On a host whose software GL contracts multiply-add into one fused operation (Mesa llvmpipe on a CPU with FMA, probably) the hit's `u` differs from the CPU twin in its low bits (shown on the host: the same pixels differ in `h.u * 2^24`), and a cart that cuts its light at a whole number (`pocket_shader_e2e`'s `vox_smoke`: `(0.3 + 0.7 * g) * 100` as an integer) shows it in 1,267 pixels of 307,200. The web (SwiftShader, no contraction) and Cairnlight (0 of 23,040 pixels, day and night) agree to the bit. Not repaired: GLSL ES 3.00 has no `precise`.

**Where the prototype is:** branch `scratch/cairnfast-proto`, folder `tools/glbench/` (its `README.md` names every file): `glbench.cpp` (the bench and its jobs), `walk_fuzz.cpp`, `lab/compose.py` and `step*.py` (they make each variant from the generated shader), the shaders `v_q2.frag` (measured best), `v_s2.frag` (the text above), `v_p73.frag` (slow), `v_y1.frag`, `v_opt.frag`,
`lab/mk_tour.cjs` (the tour carts) and the capture in `console/native/pocket_sdl.cpp` (`EMBER_CAP_DIR`). `EMBER_LAND_FRAG` and `EMBER_LAND_FUSED` there swap a shader into the real console (`console/display/shader_gl.cpp`). It is a prototype: do not merge it.

---

### 7.4 Plants as a cross of two planes (ANS13, 2026-12-23)

Flag 256 of `vox_block` (shape 1: a cross) draws a block as two upright planes from corner to corner of its cell, the block's side picture on each, a clear texel letting the ray through, no corner shade, no hard shadow, the light of the cell above. The walk tests the two planes inside `e_vox_try` (twin `try_cell`); the height and gap maps count the cell as filled, as before. A cross is air to the light: the relight and every repair let sky and lamp light through it, and its cell holds its own light in `State::xl`, so the plant and the faces beside, above and under it read their own cell. For the GPU the texture then has a second plane after the cells (when a block is defined as a cross; a world with none is laid out as before): the cells as the light sees them, a plant as the air it is with its light, made as each row is sent (`fill_light_row`). The light reads one texel in that plane (`e_vox_lo` is the offset), so it needs no read of its own for a plant (a first version read the plant's light with a second fetch whenever a block was met, `e_vox_fix`: +1 ms). Within 9 blocks both planes show their picture; beyond that a plane is the box round the picture's pixels, solid, in the picture's main colour (14 blocks was tried: 0.6 ms dearer in a field one stands in, nothing gained). Proved on 154,000 random rays against an exact reference in double (0 differ, a control that fails), on 23,040 rays GPU against the twin (0 differ in block, side, colour; distance and picture position within 1/4096 on 1 ray), and by the 20 look scenes of the game with its old cart on the old and the new module (0 of 20 differ, both renderers).

Measured on the ANS13 (cooled, menu stopped, the real console, mean of the seconds after the field is there; present time of the GPU, show_ms in brackets), old text and cart against new text and cart, within one run:

| View | old | new | difference |
|---|---|---|---|
| a day and a night meadow, no plant set by hand (40 views a tour) | 14.0 | 14.1 to 14.3 | +0.1 to +0.3 |
| the same tour through the island's own reeds | 14.1 | 15.0 | +0.9 |
| a field seen from outside, 26 to 56 blocks away | 13.8 | 13.8 | 0.0 |
| half the cells of 30 x 30 blocks planted, standing in it, reeds / five kinds / at night | 14.1 / 14.4 / 13.8 | 17.2 / 18.1 / 15.9 | +3.1 / +3.7 / +2.1 |
| 12 of 100 cells planted, standing in it (four runs) | 14.2 to 14.3 | 14.6 to 17.2 | +0.4 to +2.9 |

The cost is the rays that now go on through a hole (solid planes without a texel test cost the same as the cubes did, plants that let every ray through cost nearly all of it): the old cubes stopped each ray at the first plant. The runs differ by about 1 ms from one session to another for the same binary, so only the same run compares. The 0.6 ms budget for a field is kept only for a field seen from a distance.

Second round (ANS13, 2026-12-23, view 40, full light, cooled, menu stopped; frames a second, show_ms in brackets; every row from one run, five builds one after the other): (a) before the plants, (b) the plants (92faa92c), (c) plants with the light of the cell above, then the light at the source (9d5a7870), (d) the joined branch (a12f40d9), (e) the light of the plants in a second plane of the texture, so the light reads one texel and `e_vox_fix` is gone.

| Scene | a | b | c | d | e |
|---|---|---|---|---|---|
| day meadow, standing, natural plants | 60.1 (13.9) | 52.3 (16.1) | 50.6 (16.7) | 53.3 (15.5) | 56.0 (14.7) |
| night, standing, lamp, natural plants | 60.9 (13.7) | 59.4 (14.0) | 52.6 (15.8) | 57.4 (14.3) | 60.4 (13.6) |
| digging with the pick | 61.0 (13.7) | 60.6 (13.7) | 57.7 (14.4) | 58.1 (13.8) | 58.9 (13.7) |
| middle of a dense reed field (half the cells, 30 x 30) | 58.1 (14.4) | 47.3 (17.8) | 43.6 (19.4) | 44.0 (18.8) | 50.7 (16.3) |

What each step cost: the plants themselves (b), 1 to 3 ms in the day and in the field; the light of the cell above (c) another 0.6 to 2 ms (a second fetch for every block the light reads, a hit in every face); the light plane (e) takes 1 to 3 ms of that back, because one read gives both the cell and its light. It costs the upload of twice the rows when cells change (draw_ms +0.2 to +0.8; the row is copied and only the plants patched). Tried and not kept: the picture's texel test only within 5 blocks (a field 0.8 ms faster, the picture changes), 14 blocks (slower), a texture of two channels (the same bytes). A world with no plant in the same binary with the old shader text costs exactly what it did (60.2 against 60.4): the host has no fixed cost. The new shader text itself costs about 0.5 ms in the day view even in a world with no plant, and it does not matter which of the additions it is (the cross branch alone, the light changes alone, or the small side tests: 57.5 to 58.2 each, against 60.4 with none): the walk sits at an edge of the chip's register use, so that any addition to `e_vox_try` pays the same; taking two registers out of `e_vox_go` (`dg`, `gn`) did not move it. This is what is left of the loss to 60 in the open day views.

### 7.5 Block pictures that reach far: `vox_skin` (ANS13, 2026-12-25, `feat/cairnlight-look`)

What an author writes: `vox_skin(h, calm)` (the block's picture at every distance: colour in the low four bits, the light above) and `vox_skin_light(s)`; a block of loose stuff is `vox_block(id, side, top, flags + 512)`. Before, a block's 8 x 8 picture showed within 9 blocks and beyond that a face was one flat colour (on flat ground the picture stopped at 3.8 blocks).

How it is built.
- Core (`console_vox_gpu.cpp`): `skins()` makes for every texture a sheet of 15 x 15 texels in rows of 16 (sizes 8, 4, 2, 1 along u and v separately; size s starts at 16 - 2 s), the colour that most of the texels it stands for have (a tie goes to the colour rarer in the whole picture, so a joint stays a line), the light `mean + 0.6 x (cell mean - mean)` divided by the colour's own brightness (at most 1.875; 1.125 where the colour won a tie), as a byte, `(8 + (n & 7)) << (n >> 3)` sixteenths: exact on both sides. Sizes are picked by the width of a texel in pixels, times `calm`, times a hash of the block's place (0.8 to 1.175): no ring. The sheets are in rows 176 to 335 of the look table (256 x 336, `ec_vox_info(12)` rows; the hosts upload what the core says), made only for a cart whose shader calls `vox_skin` (`want_skin`) and remade when a texture, a block or the palette changes.
- Writer: `kVoxSkinGlsl` (`shader_glsl.cpp`) and the prelude's `vox_skin` (`shader_prep.cpp`, the true place through `vox_home`); `vox_skin_light` is also written for a cart that only reads its own table.
- Proof: `shader_core_vox` (sheets of 160 random textures and all of Cairnlight's; the pick against a plain version on 20,000 hits; controls: texels read one row down, u and v swapped), `shader_gl` (`shaders_vox/skin_view.ember`: chip against processor, three calms, control another calm; `skin_walk.ember`: at most 1.2 % of the pixels blink A, B, A on a walk, control calm 0.25), `shader_pins`.
- Measured on the handheld (one run each, 16 views of the land, ms mean / worst): today 10.62 / 12.65 and 10.73 / 12.66; with the block pictures at every distance 11.04 / 13.11; with the new shading alone 10.94 / 12.86; both 11.27 / 13.28 and 11.14 / 13.00 (before the sun map; the plan's sun map saves about 0.85). Two hue lines taken out: 11.21 / 13.24 (no cliff in this text). Cairnlight's pin: 58,375 bytes of the 64 KB allowed.
- Not proven: the browser (web module due), endless worlds (the loose shift uses `vox_home`; the endless test cart does not call `vox_skin`), plants beyond 9 blocks stay solid boxes.

#### 7.5b The surface stays (2026-12-27)

What was wrong: a small picture took the most frequent colour of its texels. Turf has four specks in 64 texels, sand four, loam five, so every vote went to the ground colour and the land was one flat colour from five to ten blocks on; a pane's frame and a wall's joints went the same way. Along flat ground nothing larger than a block was there to take over.

How it is now (`console_vox_gpu.cpp` `skins`, `loose_skins`, `patches`, `built_texel`, `skin`; `shader_glsl.cpp` `kVoxSkinGlsl`; the look table has 560 rows).
- Loose stuff is never voted on. One texel stands for a spot of 2 to 256 texels (32 blocks), the one in the spot's corner, so a spot is cut in four where it stands; the spot's block shifts the picture by a hash of its true place, so the shares of the colours are the picture's own at every distance. The hash needs its multiplication: without it neighbours along z had the same shift in 59 % of the cases and the specks stood in rows that ran to the horizon. Four sheets (rows 336 and on) with less and less difference in light; from about 45 blocks rare specks are only lighter or darker spots.
- Plants use the same sheets, any texel of one of four quarters, a hole filled with the colour most frequent in the rows beside it.
- Built things keep lines: a grid that lies half a cell before the block's edge, rows and frames of one colour as lines in at most half of the cells, light mixed toward the mean by the share they cover, every second joint below about four pixels a block. `e_vox_built(...) != 255` is the rule for frame or clear at every distance (a walk may ask it with the window's place).
- Soft patches (rows 496 and on, 128 x 128 blocks) come in bits 8 to 15 of the number: a meadow's light and dark parts, a cliff's layers.

Measured. Share of pixels on flat ground that stand out of their neighbourhood, before and now: 5 to 10 blocks 13.3 and 22.7 %, 10 to 20 1.7 and 29.3 %, 20 to 40 0.8 and 29.5 %, 40 to 80 5.4 and 29.7 %. Shimmer (a walk of a tenth of a block and a third of a degree a tick, share of the land's pixels that change visibly while they show the same block, mean of seven walks): 8.95 and 10.57 %; pixels that blink A, B, A: 2.55 and 2.66 %. Two walks where almost nothing was drawn before rise by more than a fifth: from above over the meadow 1.6 to 3.3 %, a village 5.5 to 8.1 %.

After the review (2026-12-28), from pictures at other places, hours and heights.
- A cairn tower was a zebra from 40 blocks on: its picture has two courses a block, so both cells of size 2 held a joint and one of them was drawn as a line, a stripe a block high, in another hue at dusk; the tower's dark band was lost among them. Lines that both halves of a block hold are not drawn in size 2 now, they are in the cells' light. A frame (one cell of two holds it) stays, so a pane is still known at 34 blocks. Beyond 110 blocks the same tower was striped by the patches, which differ from one row of blocks to the next on a wall: built things have no patches (128).
- From a tower straight down the meadow was camouflage, and the Fens were busy: far away 5 and 7 of 32 texels of the main colour took the second colour. Now 2 and 3.
- A calm below 0, or a hit behind the eye, gave another size on the processor than on the chip (the sign landed in the exponent): both give the picture itself now.

Measured after it: flat ground that stands out, 21.9, 22.2, 21.5 and 17.4 % in the four bands; shimmer 10.38 %, blink 2.65 %; from above 2.9 %, the village 7.7 %. What is left of the rise is walls at 12 to 20 blocks, which have a picture now and move with it; nothing was found that blinks on and off.

## 8. What the first version leaves out

- **More than 160x144.** 320x288 made 43 frames a second on the ANS13, and the look is built around 160x144 cells.
- **Vertex shaders, triangles, compute, shaders that write a picture for the next shader.** `pget` and arrays cover the console's needs. (The last one changed: 10.5; quads: 10.7.)
- **Jumping over empty bricks of 4 x 4 x 4 in `walk`.** In round 1 it helped only the slowest frames (p95 at distance 32: 6.3 against 7.4 ms). The way that pays is the map of column heights, 7.3.
- **Arrays of structs** in a shader, except `vec2` and `vec3`. Use one array for each field.
- **`while`**, `f64`, 64-bit whole numbers, and extra arguments to `shade` (globals do that).

---

## 9. Calls made, and risks

**Small calls I made** (say so if one is wrong):

1. A shader's pixel comes as `f32`, not `i64`: nearly every example would convert it at once.
2. The colour is returned as a number and `lit` packs the brightness into it, so there is one return type.
3. Only an array's sides need a mark (`@grid`). Which arrays go to the GPU is worked out by the compiler.
4. Outside a grid is 0, not an error, in the game as well. Otherwise every ray walk needs six tests.
5. The first cell of a grid runs along x, then y, then z, like a tile map.
6. Cairnlight keeps its world in the console's core and gets a shader for the picture only (`vox`), instead of moving its world into an array. That is the shortest way to what the user asked for.
7. Light on the GPU is worked out in the game's own shader, not by a hidden renderer, so every part can be changed or left out in Ember.

| Risk | Answer |
|---|---|
| Three copies do not avoid the driver's copying | painting (4.3); round 2 tells before stage 4 begins |
| The GPU has little room on the ANS13: 13.2 ms of 16.7 with today's look, before any better light | `feat/cheaper-look`; the parts of 1.1 can be left out one by one; then the controller (4.7) |
| Only one Mali was measured, with one old driver (r13p0) | the program refuses nothing it does not need; the quarantine; `run_gpu.sh` for any other device |
| Two versions of each built-in (C++ and GLSL) drift apart | the random comparison test covers every built-in |
| The compiler changes in 3.2 touch all of Ember | they land alone, with the whole language suite, before any shader code |
| Phones with weak browsers | WebGL2 has been in every current browser for years; the CPU version covers the rest |

---

## 10. The system completed

**Design, 2026-12-24.** The owner: "if it discovers edge cases our system cannot handle it should improve our shader system". In the order of what the block world and today's games gain; the times are from a bench on the ANS13.

**Three rules.** The 13 shaders in the repository keep their generated text byte for byte (a test pins the hashes), unless a measurement shows new text faster. What whole numbers decide is equal to the bit on chip and processor, the rest stays inside 5.4. New names follow 2.8 (only in a cart with a `@shader`; the cart's own function wins).
**Builders:** A: language, writer, CPU version. B: the hosts and all that is measured while running.

| | Part | Gain | Size, builder | Test, and the control that must fail |
|---|---|---|---|---|
| 10.1 | the work limit | far land by rays in plain Ember (today refused); shader carts in the Market | middle A, large B | carts at the cap: CPU equals GPU; a hostile set: no picture over 1 s. Control: no cap |
| 10.2 | saved programs, bar, contexts, Calm | Cairnlight stands still for 3 s at its start; a saved program loads in 1.3 ms | four times middle, B | the second start builds nothing, a cut file is refused, a forced loss gives the same picture, Calm as today within 1 of 255. Control: a key without the driver |
| 10.3 | arrays, sprites, the console's world | tile maps and height maps without packing by hand; shorter walks | middle A, small B | every type, both ends, outside; `sget` against `spr`, `vox_see` against `walk`. Control: one changed row not sent |
| 10.4 | noise, hash | land, clouds, water, sparkle; in the game about 10 units a point instead of 460 | small, A | 4,096 pinned values, pictures equal on chip, CPU and web. Control: another constant |
| 10.5 | a shader fills a grid | water, spreading light, sun maps, the last picture | large, A and B | four carts, 60 ticks, GPU against CPU cell by cell: equal. Control: the two copies not swapped |
| 10.6 | whole numbers | hashes, masks | small, `u64` middle, A | 100,000 random operations equal. Control: a shift count not masked |
| 10.7 | quads | open | large, nobody yet | |

### 10.1 The work limit

```ember
for (let mut i: i64 = 0; i < 120; i += 1) { if (step_on()) { break; } }       // usually 10 turns: allowed now, counted while it runs
@shader(2, 2) fn mist(x: f32, y: f32) -> i64 { ... }                          // coarser pixels by the author's choice (2.7)
```

**While compiling** (replaces 6.2). A worst case up to 8,000 steps a pixel is fine, as today. Above that, loops with a way out (`break`, `return`) are counted while they run: each turn takes its own steps off a budget of 32,000, the same numbers on chip and processor, and at 0 all loops end, so both stop at the same turn. Price: 0.8 ns a turn, 0.2 ms a screen for a walk of ten turns.
The work outside such loops stays under 8,000. The program written out in full (both sides of every branch, every helper where it is used) stays under 20,000 steps, which bounds the driver's compile time. All calls of one picture stay under 800 ms by count; what goes over is drawn in pixels of 2 x 2, else left out. (The count is careful: plain arithmetic ran about seven times faster.)

**While running** the host asks whether the GPU is done (`glFenceSync`, never waiting; 0.14 ms, so a good shader is asked once in 16 pictures):

| State | When | What happens |
|---|---|---|
| new | this program has no record of 60 good pictures here | a marker is written; drawn in bands of 50 ms by count |
| good | 60 pictures under 40 ms | marker away, record kept; today's path, call for call |
| slow | 6 in a row over 40 ms | pixels 1 x 2, 2 x 2, then every other picture; back up after 5 s with room |
| bad | one over 1 s | 2 x 2 and bands at once; a second time: off for this run |
| locked | the marker is still there at the next start, or two lost contexts | `gpu()` is 0 for this cart until cart, console or driver change, or TRY AGAIN |

**What is the chip's time (2026-12-28).** The limit must see the chip's work and nothing else. It had counted the driver's 4 to 7 s for building a large shader, so the first start of a cart after every update showed only every other picture: for seconds, or for the whole run in views of over 20 ms, because the way back asked for pictures under half the limit. A program built over a second late (a pass that comes into view) would have switched the shaders off. Now:

- A picture in which a program was built or loaded is not judged, nor one before it whose fence is still out. A shader that is really too slow is found one picture later.
- The host says when it turns to something else (`pace_leave`; web: `hostTurn`, `hostBusy`): a slow tick, a land being made, a load, a pause, a hidden page. That time is taken off, unless a look at the fence proves that the chip was still at work.
- From "every other picture" back to every picture: 5 s without a slow picture (40 ms), not without one over 20. Coarser pixels still need the 20, because finer ones double the work. A step up that does not hold doubles the wait for the next one, up to 40 s. A cart that had one bad picture can become good again; a second bad one turns it off as before.
- Web: a cart is named by all its shaders. It had been named by the shaders drawn so far, so after one cart was turned off the next carts stayed off, too, until the page was loaded again.
- `PERF` lines end with `skipped=N`: pictures shown again in that second. `frames` counts shown pictures, so before that number existed a run at half the pictures looked faster than a whole one. The program says `SHADER pace: every other picture` and `SHADER pace: every picture`.

The CPU version works 8 ms a shown picture and goes on in the next; runs that write a file are complete. The Market takes `@shader` carts since 2027-01-02. Still open: the processor's version in slices, for a browser without WebGL 2.

### 10.2 Saved programs, bar, contexts, Calm

```ember
if (gpu() == 2) { cls(1); text("LOADING"); return; }          // as today; also after a lost context
if (gpu() > 0) { vox_view(); shade(land); } else { vox_draw(); }
```

- **Native.** A file for each program beside the saves, its key made of the shader's text, the driver's name and version, and the console's build; used only if key, length and checksum match and the link is good, else built again. At most 8 MB, the oldest go first. Carts cannot name or write these files.
- **First start.** A second thread with a context of its own builds and hands over only the saved program, so a bar can move; the first tick waits for all programs. On the ANS13 that took 3.65 s, and none of the 221 pictures shown meanwhile took more than 17.1 ms. A driver that cannot: the main thread, behind BUILDING THE PICTURE.
- **Web.** The browser keeps its own cache. All programs start at load, `KHR_parallel_shader_compile` tells when they are ready; same bar.
- **A lost context.** Web: as built, plus a fresh canvas after 5 s without it. Native: the presenter is closed and opened, programs come from their files, the world is sent again.
- **Calm.** Two tiny whole-number passes add up the light on the chip, a third applies today's rule and hands the gain to the window pass. No read-back.

### 10.3 Arrays, sprites, the console's world

```ember
let c: i64 = sget(level[x as i64 / 8, y as i64 / 8] as i64, x as i64 & 7, y as i64 & 7);     // this pixel of a tile map: @grid(20, 18) global level: u8[360];
let h: Hit = vox_see(x, y, 40.0);                                                             // the first block this pixel sees, up to 40 blocks away
```

- **One texture of 32-bit words for all arrays that are not `u8`:** every number type (`i64` as its low 32 bits), `f32`, `u64`, vectors, structs. The limit of 4 arrays goes: a fifth `u8` array is read from it, too (1.7 ns a read instead of 1.4). Short `const` arrays become tables in the text (0.7 ns), `switch` an `if` chain.
- `sget(id, x, y)`: 0 to 15, -1 where the sprite is clear; in the game, too. The Map panel writes `@grid(w, h)` before its array.
- `soft(dark, x, z)` blends four cells (four reads: the chip's own filter differs between chips).
- `vox_top(x, z)`: the highest block of a column, in shader and game. `vox_see(x, y, reach)`: the engine finds the block whatever way is quickest (first by working out, for 20 x 18 squares, how far the air reaches: ten turns a pixel become under four at view 40). Cairnlight changes over only if the handheld shows a gain.

### 10.4 Noise that is the same on every chip

```ember
let hills: f32 = layers(4, noise(x * 0.05, y * 0.05));                             // 0 to 1; also noise(x, y, z), perlin(x, y), perlin(x, y, z)
if (hash(x as i64, y as i64, frame() / 8) % 200 == 0) { return lit(7, 100); }      // sparkle: 0 to 65,535
```

`noise` blends random values, `perlin` random slopes; each of the `layers` is twice as fine and half as strong. A 32-bit hash gives the corners, the place between them is cut to 1/4096 and blended in whole numbers: the same x and y give the same bits everywhere (tried for `noise` at 65,536 places on G31, AMD, Mesa and processor: 0 differ).
So the game may use them for its land, with the same numbers; `hills(seed, size, x, z)` and `hills3(seed, size, x, y, z)` take whole places as far out as 32 bits go. A whole screen on the G31: `noise` 0.26 ms, in 3D and `perlin` 0.43, four layers 1.1.

### 10.5 A shader that fills a grid

```ember
@grid(80, 72) @shader fn glow(x: i64, y: i64) -> f32 { return max(lamp_at(x, y), (glow[x - 1, y] + glow[x + 1, y] + glow[x, y - 1] + glow[x, y + 1]) * 0.24); }
// in tick: fill(glow); shade(cave);           in cave: let b: f32 = glow[x as i64 / 2, y as i64 / 2];
```

- `fill(name)` works out every cell; `name[x, y]` reads the result in any shader. A grid not filled again keeps what it holds (a sun map is made when the sun has moved).
- **Inside its own function `glow[x, y]` is what the grid held before this `fill`.** That one rule gives light that spreads, water and, with `@grid(160, 144)`, all that uses the picture before (keep each pixel's hit, look it up again). `pget` there is the picture at `fill`.
- **Several values:** the result is a number, `vec2`, `vec3` or a struct of up to four 32-bit numbers.
- **GPU:** whole-number targets of 1, 2 or 4 words, floats as their bits; ES 3.0 and WebGL2 can draw into those without an extension, into floats not. **CPU:** the same function into the same buffer when a picture is asked for. The game cannot read a grid (5.2).
- **Limits:** two sides up to 1,024, 4 MB together, 8 fills a picture. After a lost context a grid is 0: one that builds on itself must find its way from there.
- **Price:** 0.5 ms for 20 x 18, 0.7 for 160 x 144, 0.9 with four numbers a cell, nearly all of it calls: worth it for thousands of cells, not for hundreds.

### 10.6 Whole numbers for real

```ember
let m: u64 = brick[x / 4, z / 4];                            // 64 cells, one bit each
if (m != 0) { first = low_bit(m); many = bits(m); }          // the lowest set bit (-1: none), and how many are set
```

`i64`, `i32` and `u32` stay as they are: 32 bits, sums wrap, shift counts from their low 5 bits. A `u64` becomes a `uvec2` with `& | ^ ~ << >> == !=`, `bits` and `low_bit`; the processor uses the plain `u64` (today it has 32 bits on the chip and 64 on the processor, silently).
GLSL ES 3.00 has no bit count; written out, `bits` takes 1.9 ns, `low_bit` 1.0, a 64-bit shift 2.1. Division by 0 and a read outside an array give 0 on both sides (today the processor's pixel stops). Last in line, because walks through bit masks were slower than the map of heights (7.3).

### 10.7 Quads (a sketch)

```ember
@shader fn place(i: i64) -> Quad { return Quad { at: leaf_at[i], side: wind(i), up: vec3(0.0, 1.0, 0.0) }; }
// in tick: quads(400, place, bark);          bark(q: Quad, u: f32, v: f32) -> i64 colours it, deep() says what is in front
```

Instanced quads without vertex buffers, and a small rasteriser for the processor, whose edges cannot match a chip's to the bit. Built only if the research shows that meshes beat rays; a mesh of the console's own world would hide behind `vox_see`.

### 10.8 What the author reads

| Written | Message |
|---|---|
| too much work | outside its loops this shader may take 9,100 steps for one pixel; the limit is 8,000 / (warning) the loop in line 14 may need 57,040 steps; it ends after 32,000 |
| too big | written out in full this shader has 31,000 steps; the limit is 20,000. `blur` is used in 96 places |
| too heavy | log: `mist` is drawn in pixels of 2 x 2, the picture may take 950 ms; screen: THIS PICTURE IS TOO HEAVY HERE: DRAWN COARSER |
| locked | screen: THE GRAPHICS OF THIS CART STOPPED THE MACHINE LAST TIME: DRAWN WITHOUT THEM |
| `rocks[i]` on `T[..N]` | `rocks` grows and shrinks; a shader reads arrays of a fixed length. Copy what it needs in tick |
| `level[x, y]` with `f32` | a grid takes whole numbers: `level[x as i64 / 8, y as i64 / 8]` |
| a 17th texture | this shader reads 17 things and a chip has room for 16: ... Put two `u8` arrays into one |
| `spr(...)`, `rnd(10)` in a shader | `spr` draws; `sget(id, x, y)` gives one pixel of it / `rnd` is the game's dice; use `hash(x as i64, y as i64) % 10` |
| `noise(x)`, `layers(n, x)` | `noise` takes a place: `noise(x, y)` or `noise(x, y, z)` / `layers` takes a number from 1 to 6 and `noise(...)` or `perlin(...)` |
| `glow[3, 4]` in tick | `glow` is worked out on the graphics chip and the game cannot see it. Call `glow(3, 4)` for one cell |
| `shade(glow)`, `fill(land)` | `glow` fills a grid: `fill(glow)` / to fill a grid, `land` needs `@grid(w, h)` before `@shader` |
| `(x: f32, ...)`, three sides, five numbers | a shader that fills a grid takes the cell as `(x: i64, y: i64)` / fills two sides, not three / returns up to four numbers, `Far` has five |
| `m + 1` on `u64`, `0x9E3779B9` as `i64` | a shader can mask, shift and count a `u64`, not add to it; use `u32` / this number needs `u32` in a shader |

**Left out:** `while`, `f64`, 64-bit sums, fills with three sides, arrays over 1 MiB, compiled variants (two `@shader` functions that call one helper with `true` and `false` do it today).
**Waits for the research:** a block world that moves with the player, `walk` over a grid of heights.

### 10.9 Built by list A (2026-12-24, branch `feat/shader-complete`), and what B can rely on

| Part | Where | Words and numbers |
|---|---|---|
| A0 text pins | `console/tests/shader_pins_test.cpp`, `shader_pins.txt` | `shader_pins_test --repo ROOT` (`--update` after a change on purpose; `--file CART` prints size, cost, pixel size and counted loops of one cart) |
| A1 size count, picture sum, `@shader(w, h)` | `shader_glsl.cpp`, `console_shader.cpp` | `kShaderSizeLimit` 20,000 steps, `kShaderTextLimit` 64 KB, `kShaderFrameCostLimit` 800 ms by count; the picture sum drawn coarser or left out is decided in `n_shade`, in the order of the calls |
| A2 turn counter | `shader_glsl.cpp` (`e_left`), `console_shader.cpp` (`__turn`), `console_runtime.cpp` (`compile()` prepares a second time) | budget 32,000 steps a pixel (`kShaderTurnBudget`) |
| A6 noise | `console_noise.hpp` (C++ twin), `kNoiseGlsl` | `noise`, `perlin` (2D, 3D), `layers(n, noise(..))`, `hash`, `hills(seed, size, x, z)`, `hills3(seed, size, x, y, z)` (the seed's low 27 bits count: the native gets `seed * 32 + size`) |
| A8 (part) | `kBitsGlsl`, `n_bits`, `n_low_bit` | `bits`, `low_bit` on the low 32 bits |
| A4 (part) | `kVoxTopGlsl`, `n_vox_top` | `vox_top(x, z)` |

The core's calls a host may use, all new ones read-only:

- `ec_shader_info(k, 5)` the size written out in full (steps), `6` and `7` the pixel width and height of `@shader(w, h)` (1 when none), `8` 1 when loops are counted while they run (turn budget), 0 when not.
- `ec_shade_info(i, 14)` and `15`: the width and height of the pixel this call is drawn in (the author's, or 2 x 2 when the picture was too heavy by count).
- `ec_shade_limits()`: since the last call, bit 0 a call was drawn in 2 x 2, bit 1 a call was left out; clears. The log line is `console: `name` is drawn in pixels of 2 x 2, the picture may take N ms`.
- A shader with `@shader(w, h)` already draws the same picture on a host that draws the whole viewport: its GLSL takes the value at the corner of each block (`e_px = float(int(gl_FragCoord.x) / w * w) + u_view.x`). A host that wants the speed draws a smaller viewport and needs a text with `gl_FragCoord` read as the block's number (a change of the writer: ask list A).
- The native host binds the world's textures for a shader that reads only the map of heights (`vox_top`): one line in `ShaderGl::set_call_state`, and `u_vcam` is set only when `u_vox` exists.

Not built by A, in the order of the plan: A3 (the CPU version in 8 ms slices), A4 (`sget`, arrays of every number type in one texture, `soft`, `const` tables, `switch`, the texture count), A7 (a shader that fills a grid), A8 (`u64`, division by zero equal on both sides), A9's editor names. A5 (`vox_see`) went to list B by the main session. The JIT passes at most 3 float arguments and 4 whole-number ones to a native, and mixed whole-number and float arguments fail on it: that is why `layers` has one native for each `n` in 3D, why `hills3` takes `seed * 32 + size`, and why `layers` takes its number as an `f32` in 2D (a fix of the JIT would let the natives take what the words say).

### 10.10 Join and review (2026-12-24, `feat/shader-hosts` merged into `feat/shader-complete`)

| What | Where | Note |
|---|---|---|
| `frame()` outside a shader | `console_shader.cpp` (`g_frame`, `n_frame`) | -1 outside a pixel: the device's tick count; test in `shader_core_test.cpp` |
| the types of the console's own words | `shader_prep.cpp` (`infer_wide`, `wide`) | only for the processor: `wrap32` and `__sat` (no GLSL text); `console/tests/shaders/words32.ember` |
| the author's line for generated grid code | `shader_glsl.cpp` (`call_locs_`) | three rows in the bad-cart table |
| the picture sum with `vox_see` | `console_shader.cpp` (`n_shade`, `work`) | (23,040 - the call's pixels) x 12,000 added |
| the guard's strike | `shader_pace.hpp` (`shader_strikes.txt`, `armed()`), `shader_gl.cpp` (`pace_poll`), `web/console/shader.js` (`EPS.Guard`) | first stale marker: this run only; second: locked; a bad picture arms again |
| the walk pass's units on the web | `web/console/shader.js` (`seePass`, `setupCall`) | `newTex` binds on the active unit |
| Cairnlight | `console/carts/cairnlight/gpu.ember` | `vox_see(x, y, gl_reach)`; pin 50,230 bytes |
| the walk pass's cost for the processor (J14) | `shader_gl.cpp` (`see_pass`, `set_call_state`, `see_key_`, `aim_last_`), `web/console/shader.js` (`seePass`, `setupCall`) | one `Uniform1fv`, the pass left out while `SeeKey` (camera, origin, reach, aim, program, world count) stays, shared by calls with one key, the aim table sent when it changed; tests `see_skip_tests`, `web_shader_see_page`; `EMBER_SEE_SKIP=0`, `EMBER_SEE_CLEAR=0` for measuring |
| plain messages (J10) | `console_shader.cpp` (`shader_plain_message`), called from `console_runtime.cpp` for a cart with a shader | numbers of the wrong kind, a cell as a whole number, a whole array, `sget`, `walk` with five arguments; rows in the bad-cart table |
| `smoothstep` | `shader_prep.cpp` (generated like `deep`) | plain Ember, written only when the cart uses it; `console/tests/shaders/smoothstep.ember` compares chip and processor |
| a stopped pixel says why (J6, message only) | `console_shader.cpp` (`shade_note_stop`, `g_stop_for_label`) | the log and the screen name the line; `THIS CART NEEDS A GRAPHICS CHIP` only for the budget |
| `shader_gl_test --press MASK` | `console/tests/shader_gl_test.cpp` | buttons on every 16th tick, for carts that shade only in play |

Measured and open: `docs/ROADMAP.md`, "the Shader System: Join and Review". The handheld benches are folders `join_*` of the shader bench folder; the chip's own time comes from the research's `raybench` on dumps of the tour carts (the shipped text is the measured text, byte for byte).

### 10.11 The picture of the tick before: `before`, `before_light` (2026-12-25, `feat/shader-last-picture`; gap J5)

What an author writes: `before(x, y)` (colour 0..15) and `before_light(x, y)` (light 0..100, 100 where the pixel had none of its own) inside a shader: the picture shown at the end of the tick before, sprites, text and HUD included, same coordinates as `pget` (camera offset subtracted), 0 outside the screen. Nothing shown yet (first tick, cart start, hot swap, reset, lost context) reads colour 0 at light 0. The game cannot call them (unknown function, with a plain message). Examples: `console/examples/shaders/glow_trail.ember`, `tunnel.ember`, `fire.ember`; `console/tests/shaders/last_ripples.ember` (an exact whole-number test cart, no example).

How it is built.
- Core: `shade_end_tick()` (after `shade_compact()` in the tick) keeps the visible picture as `g_last` when the core draws the pixels itself; every `ShadeCall` that reads `before` holds a shared pointer to the picture before as it was when `shade()` was called (`last`) and a serial. A call that reads `before` is drawn ONCE in its own tick and keeps its pixels (the picture before changes every tick, so a later re-draw would differ); the CPU does the same through the call's own `last`. `ec_shade_epoch()` changes on load, reset and `ec_shade_forget()`; hosts clear their copy of the picture then. `ec_shade_each_tick()` tells a host the cart needs a picture after EVERY tick; `ec_shade_has_last()` says a tick has ended since the epoch changed (a frame before the first tick must not be kept).
- Chip (native `ShaderGl`, web `shader.js`): one RGBA target `last_` (r colour, g light) at 160 x 144, written by a third resolve channel after each render; the per-call targets are kept under the call's serial (slots) while the call shows; the fused pass is off while a cart reads `before`. A catch-up tick (two ticks in one frame) is drawn off screen (`offscreen` / `shadeTick`) so the picture of each tick is kept.
- Limits: the picture is fixed at 160 x 144 whatever the cart does; the calls are limited as before (8 a picture); a read costs one texture fetch; the step limit of a pixel applies (a loop of 100,000 reads is refused at load with the limit named); a cart never sees another's picture. On the processor a cart that reads `before` makes the core work the whole picture out after every tick (the lazy draw no longer applies), the same price as any cart whose framebuffer is read each frame.
- Proof: `shader_core_test` (core, hostile carts), `shader_gl_test --only-last` (Mesa: chip == processor over 70 to 130 pictures with a control that does not copy the picture, restart, hot swap, lost context, read_each both ways), `console/tests/web_shader_last_page.html` (Chromium on SwiftShader through the real renderer: the same plus resize, Calm, two ticks to a frame), `pocket_shader_e2e` (the real binary, GPU window against CPU window).
- Not done: float shaders (the glow) differ in the last bit in a few cells (tolerance in the tests); the filled grid (R2, 10.5) is next.

### 10.12 Grids a shader fills: `@grid(w, h) @shader`, `fill`, `name[x, y]` (2026-12-25, `feat/shader-filled-grids`; gap R2, 10.5 built)

As 10.5 with these decisions: one 32-bit cell per grid (`i64` wrapped to 32 bits, or `f32` as its bits); **no vector or struct cells yet** (two numbers go in two grids). The fills of a tick live in their own list (`g_fills`, at most 8), not in the 8 calls of the picture, and all run before the picture's calls; the accessors of fill `i` take `1048576 + i`. Limits: sides 1..1024, 4 grids, 4 MB together, fills counted against the 800 ms frame cost, the processor's version bounded by the picture's unit budget. A grid is 0 after load, hot swap, reset, `ec_shade_forget` and when a tick ends on another side than the tick before did (`ec_shade_host` changed and a tick ran; the flag going off and on again with no tick between, as for the pause screen, forgets nothing). The game cannot read a grid and a shader cannot `fill` (messages in `shader_build`); a grid shader may not use `pget`, `before` or the block world (a negative result is a cell's value); it may read `u8` arrays and the game's own `@grid` arrays, which the hosts upload for a fill as for a call.

- **Core** (`console_shader.cpp`): `GridBuf{w,h,cur,nxt}`, `run_fills()` writes `nxt` then swaps (the shader's own `name[x, y]` reads `cur`); runs at the end of every tick when the core draws (`g_any_grid && !g_host_draws`). ABI: `ec_shade_grid_count`, `ec_shade_grid_info(k, 0 w / 1 h / 2 float / 3 entry)`, `ec_shade_grid_cells(k)` (the processor's copy, tests), `ec_shade_fill_count` (0 once `ec_shade_fills_done()` was called, until the next tick), `ec_shader_info(k, 10)` = the grid index of a filler or -1, `ec_shade_reads_before`, `ec_shade_each_tick` (1 for `before` readers and grid carts).
- **GLSL**: each grid is `uniform highp usampler2D u_grid<k>` (units 1..4 on the native chip and the web chip), cells read with `texelFetch` (outside gives 0 on both sides); a filler replaces the picture outputs with `layout(location = 0) out highp uvec4 o_grid` and writes the cell (float bits through `floatBitsToUint`). A program that reads a grid is drawn unfused (the fused pass has its own units 0 to 4); one that also reads the block world is refused on the web chip (units 3 and 4) and drawn by the processor.
- **Hosts** (native `pocket_sdl.cpp`/`shader_gl.cpp`, web `render.js`/`shader.js`): after every tick `grid_frame(epoch, sizes)`, then `fill_grid(k, call)` for each fill in order (two R32UI textures each, ping-pong), then `ec_shade_fills_done()`, then the picture; on any failure the host calls `ec_shade_host(0)` and the core works the grids out from zero. A drawn frame without a tick makes no fill.
- **Tests**: `shader_core_test` (processor against a C++ model of the water for 130 ticks, hostile carts), `shader_gl_test` (chip against processor on Mesa over 130 pictures, cell by cell, in the grids and the picture, for `grid_water`, `pond`, `sand`; control: copies never swapped; restart, hot swap, lost context), `web_shader_grid_page` (the same through the page's own renderer in Chromium, plus Calm, resize and two ticks to a frame), `shader_pins_test` (existing shaders keep their GLSL byte for byte).
- **Open**: vector and struct cells; the web chip does not make up fills of ticks the app skips under load (clamped catch-up); native lost-context recovery is step 3.

### 10.13 A lost context in the native program, J6, J7 (2026-12-25, `feat/shader-lost-context`)

- **Lost context** (`pocket_sdl_gl.cpp` `GlPresenter::recover`, `pocket_sdl.cpp` `recover_gl`): the loop asks once a frame (`glGetGraphicsResetStatus` where it exists, else `glGetError() == GL_CONTEXT_LOST`). On a loss the core is told `ec_shade_host(0)`, `ec_shade_forget()` and `ec_vox_gpu_reset()`; the old objects are dropped; a new context is made for the same window (ES 3.0, else 2.0, three tries); the display, ShaderGl, the saved-program cache and the pace are brought up again, the border is laid out again, `shade_prog` is reset (programs are linked again from the saved files or the text on the next frame), and the host takes over again (`ec_shade_host(1)`). The second loss while one cart runs leaves the cart's shaders to the processor (`lost_n` in `recover_gl`, as the web pace does; `EMBER_TEST_LOSE_CONTEXT=12,20` in `test_shader_native.sh`). With ES 2.0 only, the processor's picture goes through the display. If no context can be made the program says so and ends with code 3 (the window has no other way to draw; the flat SDL path is chosen at start only). Test hook `EMBER_TEST_LOSE_CONTEXT=N`: the program drops its context at tick N (a CPU run forgets what the chip would have lost); `console/linux/test_shader_native.sh` compares the chip with the processor after the loss for `grid_water` (grids), `last_halves` and `last_drift` (the picture before) and has a control (a loss on the chip alone changes the window). The Mesa software driver never reports a loss, so the real trigger is untested; the recovery code is the tested one.
- **J6**: a plain `cells[i]` of a global `u8` array inside shader code (the functions marked `@shader` and what they call) is rewritten for the processor to `ember_arr_get_cells(i)`, a console function that reads 0 outside the array; the GLSL writer turns that call back into the text of today (`e_a_..(i)`), so every pinned shader text is unchanged byte for byte (`shader_pins_test`). Game code reading arrays is untouched, also in a helper that a shader calls as well: `ember_arr_get_NAME` gives 0 outside the array only while a pixel or a cell is worked out (`__in_px()`), otherwise it makes the plain read, which stops the game as before (review of 2026-12-25; test "shared helper" in `shader_core_test`). Messages that name `cells[...]` still do.
- **J7**: measured on the handheld (Mali-G31, `romi_work/shaders/j7_1`) and on Mesa: both give the same picture (colour_fnv 70600fc5): a NaN cast to a whole number is -2147483648, -inf the same, +inf 2147483520 (the chip's `int(clamp(x, lo, hi))`). So the processor follows the chips (`__sat` of the cast: NaN -> lowest) and the GLSL text did not have to change. Other GPUs (the web) may differ for NaN: the guide says so.

### 10.14 The sun map (2026-12-25)

- What: `vox_sun(x, y, z)` (a game word, `i64` thousandths: the console's native shapes take no three floats to a whole number) and `vox_sunlit(h)` (a shader word). The core (`console/core/console_vox_sun.cpp`) sweeps the world along the light's main axis in slices of 2 (the first map or a jump of more than 3 degrees from the call before), 8 (changed land) or 16 (only the sun moved) ticks, into three buffers (shown, worked on, resting). A texel (R32UI, 512 x 256) holds the height where the shadow leaves a row on the sun's side (1/64 block) and one band, crown or arch (1/16). Rises are capped at 48 (a cap of 64 overflowed the 16-bit heights near the zenith and drew a dark blip).
- Decisions: keep the azimuth fixed (a turning light restarts the sweep); the jump is the angle between this call's direction and the previous call's, not the last finished map's; a call keeps its own map (`ec_shade_sun`), so the processor and the chip draw the one a call was made with; the native `vox_sunlit(x, y, z)` takes the normal from a native set before it (`__vox_sunn`), because the processor's natives take three numbers at most (the web interpreter has no shape for six).
- Host: `ec_sun_rows(buf, which)`, `ec_sun_data(buf)`, `ec_sun_sent(buf)`, `ec_sun_resend()`; native `ShaderGl::sun_upload`, web `shader.js` (a texture unit shared with the far map, which only the walk pass reads; a blank texture while there is no map); after a lost context `ec_vox_gpu_reset` sends every row again.
- Kern: the row work of a sweep (the columns gathered by planes, the step of a line class through a row, the packing of the words) is in `console/kern/kern.hpp` (plain twin, NEON on AArch64), whole numbers of 16 bits only; `kern_test` proves both against the passes as first written (57,768 checks under QEMU), and `vox_sun_test` hashes the whole map of four lights, the same bytes on x64 and on AArch64 with NEON.
- Handheld (ANS13, Cairnlight carts of the bench, the sun map in a scratch copy of the cart, the cart in the repository unchanged): the sweep of the 256 x 256 island took 5.7 to 5.9 ms with the plain loops and 3.1 ms with the kern rows (2.9 to 3.3 over three carts and two runs); a land change spreads it over 8 ticks (about 0.4 ms a tick), the first map over 2. The frames a second are the cart's own: 60.0 mean at views 40, 80 and 112, with and without the sun map; the same two short dips (44 to 49 in the second the world is loaded and in the one after the tour's first leg) are in the carts without the map and in the 24 December reference tour alike, so "no second under 59 after loading" is not met by either.
- Proof: see the guide, 5i. Not proven: a world wider than the window of an endless world; the sweep is 3.1 ms, not under 3; the pictures of the join (the real game's look) belong to the builder of the textures and shading.

### 10.15 The short text (2027-01-01, `feat/ll-shader-room`)

Cairnlight's two long programs stood at 64,170 and 65,036 of 65,536 bytes, with belts, cooling slag, rings on the water and drifting rivers still to come. Room was made in the writer, for every cart.

**What the two texts were made of** (bytes; the parts add up):

| | `land`, bounded world | `land`, endless world |
|---|---|---|
| the text as the writer wrote it | 64,170 | 65,036 |
| functions nobody calls (the walk, `vox_clear`, `paint`: a cart with `vox_see` needs none of them) | 9,116 | 9,357 |
| indentation and spaces that separate nothing | 11,877 | 12,026 |
| brackets that change nothing | 2,950 | 2,980 |
| digits past what the f32 needs (`0.600000024` is `0.6`) | 2,173 | 2,173 |
| **what the driver gets now** | **38,054** | **38,500** |
| free of 65,536 | 27,482 | 27,036 |
| of that text: the cart's `land` / its other functions / the console's helpers / declarations and `main` | 9,879 / 16,432 / 7,453 / 4,294 | 9,879 / 16,895 / 7,490 / 4,239 |
| still in it: the letters of our own names | 11,423 | 11,480 |

Repeated text was not the trouble: a helper stands in the text once however often it is called.

**What was built.** `console/core/shader_text.cpp`, the last step of every text, one pass over its tokens without recursion (0.5 ms for 64 KB at the desk):
1. Functions that `main` does not reach go, with the macros, globals and structs only they name. Names count, not overloads, so a function may stay that could go, never the other way. Uniforms stay, used or not.
2. Spaces, line ends and brackets go where the tree stays the same: `(a * b) + c` and `(a - b) - c` lose theirs, `a - (b - c)` and `a + (b + c)` keep them (the order of a sum of floats is part of the picture).
3. `fmt_float` writes the fewest digits that read back as the same f32, by way of an f64 or not.
4. The console's own passes of `vox_see` get step 1 only (20 to 35 KB, now 9 to 21): they are near no limit, and tests edit their text.

`main`, `e_pget` and the declarations of uniforms and outputs stay letter for letter: `ShaderGl::add_program`, `fused_reads_planes` and `shader.js` look for pieces of them. `EMBER_GLSL_TEXT=long` in the environment of a native build gives the text of before, byte for byte (the old pins pass); `reached` does step 1 only. `EMBER_GLSL_LINES` means `long`.

**Decided against.**
- *Short names* would give about 7,500 bytes more. There is room without them, a driver's log stays readable, and the proof below works because the names are the same. It is the next reserve.
- *A higher limit.* The 65,536 is ours: neither WebGL2 nor GLES names a length, and the saved programs and the web module's strings have none either. It bounds how long a stranger's cart can keep a driver busy; with the short text a cart already gets about 1.7 times the program into it. `kShaderSizeLimit` (20,000 steps) is untouched and is the limit that guards the time.
- *`.5` and `1.`* instead of `0.5` and `1.0`: about 750 bytes, not needed.

**The pins of 97 shaders were renewed.** Rule 1 asks for a measurement that the new text is faster; this is a stronger one, that it is the same program:
- **The driver gets the same text.** A browser's front end (ANGLE) parses a shader and writes its tree out again for the driver below. For all 97 pinned shaders and the console's 15 passes that output is equal, letter for letter, from the long and from the short text, on its GL and on its Vulkan side: `node tools/gpu_proof/same_program.cjs OLD_DIR NEW_DIR`. Control: one pair of brackets less in `land` is found.
- **The trees are equal by a second parser** (`shader_text_test`, in CI): every shader of the repository, and 20,000 random functions. Control: one more pair of brackets taken out of the short text is another tree in 13,708 of 13,708 cases.
- **The pictures are equal.** Cairnlight at 23 places (meadow, lookout, lake, night with lamps, cave, reeds, under water by day, dusk and night, the far land, its lamps and its shade, lamps that move, a village by day and night, glass and ice by day and night) at three view distances, by the chip (Mesa) and by the processor: 138 pictures, 0 of 3,179,520 pixels differ in colour or light. `SEQ=cairn CL_VIEW_OUT=DIR shader_gl_test --repo .`, once with `EMBER_GLSL_TEXT=long`.

**Building time.** Chromium on SwiftShader, medians of six fresh browsers: front end 22 to 19 ms and 20 to 18 ms for the two long programs; the rest (link and a first picture, about 330 ms each) is the same, as it must be: it is the same program. On the handheld the front end is a small part, too: leaving out the uncalled functions was measured there once at 0.05 to 0.2 s of the about 6 s a first start builds. Shorter than that only a smaller program gets. Measured there on 2027-01-01 with no saved programs: `land` in 5.62 s (5.65 before), `sea` in 1.65 s (1.69): no gain to speak of. Later starts show the land after 2.3 s as before; the ride keeps its 60 pictures a second, and three of its pictures are the same to the last colour. Loading the cart takes what it took: the new step costs 1.4 ms at the desk for Cairnlight's four texts, and in 15 loads each on one core no difference is seen (65.3 ms both times for the part of the load that holds the writer).

| Bytes | before | now |
|---|---|---|
| Cairnlight `land` / `sea`, bounded | 64,170 / 36,582 | 38,054 / 19,544 |
| Cairnlight `land` / `sea`, endless | 65,036 / 37,474 | 38,500 / 20,016 |
| Romi's Castle, two shaders | 10,684 / 9,874 | 3,688 / 3,213 |
| Lantern Cross | 13,365 | 5,450 |
| Drift Rock | 5,578 | 3,952 |
| Room 404 | 5,003 | 3,782 |
| Wyrm Grid | 3,968 | 3,012 |
| Kiln Stack | 3,804 | 3,189 |
| Prism Break | 3,042 | 2,332 |
| `examples/voxel`, `examples/shaders/lagoon` | 13,328, 14,094 | 10,465, 8,113 |

### 10.16 Names that meet (2027-01-01, `fix/core-round`)

A name of the game stands in the chip's text as `e_` and the name, as the console's own do. Two functions `f` in two namespaces, a function `imod`, a local `lit`, a local `hero_x` beside the field `hero.x`: each of them met another name, and the driver refused the text or took the wrong thing. The writer now notes who has which name (functions with the types of their parameters, since GLSL tells those apart), compares them with one another and with what the console's part of the text declares outside its functions (`Writer::find_clashes`), and writes the shader once more with a mark (`_x` and eight digits made of the whole name) on those that met. Every other text is the same to the letter, so the pins stay and a handheld keeps its built programs. Names with a beginning of their own for the game were built first and taken back for that reason. Test: `console/tests/shaders/names.ember` on the chip and on the processor, and "names" in `shader_core_test`.
