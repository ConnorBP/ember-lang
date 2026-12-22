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

## 2. What a shader may use

`f32`, `i64` and `bool`; `+ - * /` and comparisons; `if`, `for` with fixed bounds (no `while`), `break`; `sin cos tan atan2 sqrt exp log pow abs min max clamp floor fract mix`; `pget`; your own functions (not recursive). It may also use `vec2` and `vec3` with `+ - *` and `/`, `.x .y .z`, `dot cross length normalize dist`, and **structs** (also as results, and global structs read as uniforms).

Numbers in a shader are `f32`: write `-1.0`, `x * 0.5`, `2.0 * 3.0` or `c ? 1.0 : 0.0` as they are (`-1.0f` means the same). Whole numbers are 32 bits, as on the graphics chip: a sum, product, shift or negation that passes 2,147,483,647 wraps round (a hash does what you expect), a shift count is taken from its low 5 bits, and a float too big for an int becomes the biggest int. The CPU does the same, so both pictures agree.

Where the CPU and the chip can differ: `sin`, `cos` and `tan` are exact enough up to about 500,000 (past that the CPU gives 0), `pow` of a negative number, `log` of a negative or zero, `atan2(y, 0)` and `tan` near its poles are undefined in GLSL and may give another answer on another chip, and dividing a whole number by zero gives 0 on the chip and a stopped pixel on the CPU.

Each pixel may cost about 8,000 steps. The console tells you when a shader is over that, with the lines whose loops multiply. Write fewer loop turns.

## 3. Reading a world: `@grid`

Mark a global array `@grid(w, h, d)` and read it as `world[x, y, z]`. The GPU gets the array as a texture, and uploads only the rows that changed. Reads outside the grid give 0 (on the GPU and on the CPU alike). Change the array in `@on_tick` as you always do.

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

A smaller version, in one page, is `console/examples/shaders/voxel.ember`. The others there are `plasma`, `water`, `warp` and `cave`.

## 5. Limits

- At most 8 `shade` calls a tick, 4 `@grid` or `u8` arrays read by shaders.
- Shaders read numbers only: no strings, no `u8[]` parameters except through `@grid`, and no writing to arrays or globals.
- A cart with a very heavy shader (the block world) needs the GPU. Without one (a browser with no WebGL2, a lost context, a chip that cannot build the shader) the CPU gives up after the first few pixels that run over their budget, draws those pixels in colour 0 and writes `THIS CART NEEDS A GRAPHICS CHIP` at the top left of the screen.

The pictures of this page are in `docs/guide/40-console/img/` (the Docs panel shows their names).
