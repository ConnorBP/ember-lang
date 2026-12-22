# plan_GPU_SHADERS: real GPU shaders, written in Ember

**Status:** plan, 2026-12-22. Branch `feat/gpu-shaders` (worktree `/home/connor/ember-lang-gpu`, from `origin/master` `4fdf13db`).
Stage 0, the proof, is done and measured. Nothing below section 1 is built yet.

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

Contents: 1 the proof, 2 the API, 3 the compiler, 4 the hosts, 5 without a GPU, 6 safety, 7 stages and tests, 8 left out, 9 calls made and risks.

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

**Speed on the ANS13** (Mali-G31, 520 MHz; one picture drawn and waited for; milliseconds; `/home/connor/romi_work/gpu/ANS13.md`):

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
| `return -1;` | leave the pixel as it was |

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
| `walk(world, from, dir, reach)` | the first cell that is not 0, as a `Hit`: `id` (0 for none), `x y z`, `far`, `side` (0 top, 1 and 2 sides, 3 underside), `u v` (0 to 1 on the face) |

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

### 2.6 How it fits the drawing model

- **Order.** `shade` draws at the moment it is called. Sprites and text before it lie under it, those after it on top.
- **Colours** are masked with `& 15`, as everywhere. `lit` keeps its brightness above that, in bits 8 to 14 of the number.
- **`pal`** applies to a shader's colours, and **`light`** to pixels returned without `lit`, as for every drawing.
- **Depth** (`zmode`) is not touched by `shade` in the first version (8).
- **Price.** `shade` costs the tick `(w * h) / 16 + 64` units, about as much as a filled rectangle, on every machine. What the GPU does is limited separately (6.2).
- **At most 8 `shade` calls a frame.** Later ones draw nothing and say so once in the log.
- **Coarser pixels.** `@shader(1, 2)` works out one value for every pixel two rows high, half the work: the 160x72 the user chose for the block game. `@shader(2, 2)` is a quarter.

### 2.7 The names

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
| 2. Shaders | each `shade` draws its rectangle into one 160x144 picture `P` (two bytes: colour, brightness). If it reads the picture or can return -1, the cart's drawing so far is first merged over `P` into a second texture; `pget` reads that, and -1 copies it |
| 3. Merge | the cart's drawing goes over `P`: where it holds a 16, `P` shows. The output is two one-byte textures, colour and brightness |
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

**Big changes.** More than 256 KB in one frame, such as a new world, are sent at once and make one long frame (about 10 ms per MiB) rather than a torn picture. At start this happens behind the loading bar.

### 4.4 A cheaper look

The soft look works out 368,640 pixels with five texture reads each, keeps them in a texture, and copies that to the window over a frame already drawn there. Two cheaper ways are built in the proof:

| | How | Against today's picture |
|---|---|---|
| **B** | palette and brightness looked up once a cell in a 160x144 pass; the look drawn straight into the window; the frame only where the screen is not | the same: 0 of 255 on a real GPU, 1 on Mesa's software renderer |
| **C** | as B, and each cell worked out as four points (corner, two edges, inside) at 320x288, then spread with one read a pixel | mean difference 0.05 to 0.11 of 255, at most 19 at the edge of a halo |

![today's look and C, twice](gpu_shaders/look_today_and_cheap.png)

Left of each pair is today's look, right is C. **Round 2 waits in the device folder**; its times decide. B replaces today's look in any case, because the picture is the same and every game gains. C becomes the
handheld's default if it saves 2 ms or more over B; otherwise it is a step of the quality ladder.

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

- `shade` returns nothing, and there is no question to ask about the GPU, its speed or its absence.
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

The compiler adds up the worst case: every branch, every loop at its full number of turns, in nanoseconds of the ANS13's GPU as measured (1.1 a step, 2.2 a sine, 1.9 a read; a grid read counts as far, 20, once a loop).

- **More than 5,000 for one pixel** is an error with the lines that cause it (3.5).
- **More than 120 million for one frame**, over all `shade` calls, skips the calls that go over, with a line in the log. That is about 0.12 s on the ANS13 in the worst case: slow, not stuck.
- **More than 600 for one pixel** is a hint in the editor that the handheld may need coarser pixels.

Real shaders stop early, so the worst case is far above the usual: the voxel world is about 1,300 by this count (an estimate until the writer exists) and about 140 ns a pixel as measured.
The three limits are first values; stage 3 sets them from the writer's own counts.

### 6.3 Bands

A `shade` whose worst case is over 30 million is drawn in bands with a flush between them, so the driver can show other work in time. Three bands made the 160x144 voxel picture 2.1 ms slower on the ANS13 and
nine 8.5 ms, so ordinary shaders are drawn whole.

### 6.4 Quarantine

The same idea as `jit.booting`: before a cart's shader runs for the first time after a start, the host writes a marker, and removes it after 60 good frames. If the marker is still there at the next start, or the GPU context is lost while
a cart's shader runs twice in one session, that cart's shaders run on the CPU, and the player is told in one line. Updating the cart or the console clears it.

---

## 7. Stages and tests

| Stage | What it brings | Done when |
|---|---|---|
| **0. Proof** | `tools/gpu_proof`, the ANS13 numbers, this plan | done; round 2 (the cheaper looks, three copies) waits for its run |
| **1. Look and contexts** | look B, C if round 2 supports it; ES 3.0 and WebGL2 first; the merge step | every game's picture is equal to today's, and the ANS13's frame is measurably shorter |
| **2. Language** | the gaps of 3.2, `vec2` and `vec3`, `min max clamp mix`, the console's own maths, `@shader` with all checks and messages, the GLSL writer, the CPU version | the five examples draw on the CPU, equal on x64, ARM64 (QEMU), wasm and wasm2js |
| **3. Hosts** | `shade`, `lit`, `pget`, `sget`, globals and arrays on native and web; work limit and bands; Calm; program cache and loading bar; context loss | plasma, water, cave and warp on the ANS13 and in the browser, within 5.4 of the CPU picture |
| **4. Worlds** | `@grid`, three copies, `view`, `ray`, `walk` | the voxel example at 160x144 and distance 32 holds 60 frames a second on the ANS13 while a block changes every tick |
| **5. For strangers** | the controller (4.7), the CPU's pace on old devices, quarantine, hostile test shaders; the Market accepts shader carts and sets their minimum console version | until then the Market refuses `@shader` |
| **6. Teaching** | the guide page (2.1 fits on one), editor help and completion, the five examples as carts to remix | |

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
| Array changes: random writes through slices and functions, then GPU texture against the array | skip one 64-byte block in the comparison; skip one of the three copies |
| Look B: equal to today's at scales 2 to 6 | shift the gap by one pixel |
| Calm: a shader that alternates black and white brightens no faster than `cls` doing the same | apply gain 1 |
| Context loss, forced with `WEBGL_lose_context`: the picture returns, equal | do not resend the arrays |
| Hostile: 5,001 steps, doubling helpers, deep nesting, index -1 and 2^31, `INT_MIN / -1`; the largest legal shader at 8 calls | raise the limit and see the test's clock fail |
| The ANS13: `run_gpu.sh` with one script and no arguments, as in stage 0 | |

Continuous integration uses Mesa's software renderer (`EMBER_REQUIRE_GL=1`, as the display tests do) and headless Chromium with SwiftShader.

---

## 8. What the first version leaves out

- **Sprites behind a shader's walls.** The next thing to add, because a block game's creatures need it: a third return, `deep(c, light, far)`, and the merge step compares it with the pen depth of the sprite. Until then a game can `walk` from the
  eye to a creature and leave it out when something is in the way.
- **So Cairnlight keeps its C++ renderer for now.** The shader world of 2.5 lacks its creatures, its flowing light and its far layer. Light can already be a second `@grid` that the cart fills.
- **More than 160x144.** 320x288 made 43 frames a second on the ANS13, and the look is built around 160x144 cells.
- **Vertex shaders, triangles, compute, shaders that write a picture for the next shader.** `pget` and arrays cover the console's needs.
- **Jumping over empty blocks in `walk`.** Useful from distance 48 on; it needs a second texture kept in step.
- **Arrays of structs** in a shader. Use one array for each field.
- **`while`**, `f64`, 64-bit whole numbers, and extra arguments to `shade` (globals do that).

---

## 9. Calls made, and risks

**Small calls I made** (say so if one is wrong):

1. A shader's pixel comes as `f32`, not `i64`: nearly every example would convert it at once.
2. The colour is returned as a number and `lit` packs the brightness into it, so there is one return type.
3. Only an array's sides need a mark (`@grid`). Which arrays go to the GPU is worked out by the compiler.
4. Outside a grid is 0, not an error, in the game as well. Otherwise every ray walk needs six tests.
5. The first cell of a grid runs along x, then y, then z, like a tile map.
6. The look changes first (stage 1), before any shader feature, because it helps every game.

| Risk | Answer |
|---|---|
| Three copies do not avoid the driver's copying | painting (4.3); round 2 tells before stage 4 begins |
| The GPU has little room on the ANS13: 13.2 ms of 16.7 with today's look | stage 1 first; then the controller (4.7) |
| Only one Mali was measured, with one old driver (r13p0) | the program refuses nothing it does not need; the quarantine; `run_gpu.sh` for any other device |
| Two versions of each built-in (C++ and GLSL) drift apart | the random comparison test covers every built-in |
| The compiler changes in 3.2 touch all of Ember | they land alone, with the whole language suite, before any shader code |
| Phones with weak browsers | WebGL2 has been in every current browser for years; the CPU version covers the rest |
