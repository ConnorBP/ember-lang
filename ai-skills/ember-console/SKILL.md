---
name: ember-console
description: Build, debug, optimize, and package games for the Ember Pocket (EP-16) and Ember Pocket Plus (EP-16+) retro game console in Ember. Covers the 160x144 60 Hz runtime, console-specific Ember subset, all 160 natives (including spr_fit, palettes, depth buffer, light plane), @shader GLSL ES 3.00 GPU shaders, vox_* bounded & endless voxel/block worlds with shapes, physics and running liquids, dynamic music & S3-S5 mix (pad triads, filters, reverb, glue, kick ducking), saves/blobs, leaderboards, cart bundling, and headless/web testing. Use when creating or editing Ember Pocket games/carts or shaders.
---

# Ember Pocket Game Console & Engine Skill (Runtime `1.3.0`)

Reference for creating games ("carts") for **Ember Pocket (`EP-16`)** and **Ember Pocket Plus (`EP-16+`)**. Pair with [`ember-language`](../ember-language/SKILL.md) for core language syntax.

With the agent kit (`ember-kit.mjs`, no clone of the repository): sections 1 to 6 hold as they are; section 7 and the links into `docs/` are for work inside the repository. The same guide is searched with `node ember-kit.mjs docs "words"`.

---

## 1. Platform Specs & Cart Lifecycle

| Spec | Value |
|---|---|
| Resolution | **160 × 144** (`kScreenW = 160`, `kScreenH = 144`), 16 palette colors (`0..15`; `.` in a sprite's text is transparent) |
| Frame rate | **60 Hz** fixed tick |
| Tick budget | **`2,000,000` units** (`kDefaultTickBudget`; setup `@entry`: `10,000,000`, call depth: `256`) |
| Cost guides | Handheld ANS13 JIT: ~`5.4 ns/unit`; web WASM: ~`1.3 ns/unit`; web interpreter: ~`22 ns/unit` |
| Sprites | `64` slots (`0..63`), max `32×32` px |
| Audio queue | `32` SFX records + `12` music records per tick (`kMusicEvents = 12`, max 9/tick with pad triad) |
| Saves | `64` `i32` slots (`save`/`load`) + `16` big blob slots up to `128 KiB` each (`blob_*`) + endless world regions (`2 MiB` / region, `64 MiB` total) |
| Max source / globals | `1,048,576` bytes (`1 MiB`) each |
| Runtime version | `1.3.0` (`runtime_version()` returns `10300`) |
| Shells | `pocket` (`EP-16`: D-pad, A/B, Start/Select) or `plus` (`EP-16+`: adds dual analog sticks, X/Y, L/R shoulders) |

### Cart Header Metadata (first 32 lines / 4,096 bytes)
```ember
// @cart.title: My Game
// @cart.author: Author
// @cart.tag: arcade
// @cart.version: 1.0.0
// @cart.version_code: 1
// @cart.min_runtime_version: 10300
// @cart.shell: pocket   // or: plus (selects EP-16+ dual-stick shell)
```

### Entry Points
```ember
@entry
fn boot() -> i64 {
    // Load sprites, palette, tune, and saved state here.
    return 1;   // MUST return >= 1! (0 or negative prevents the cart from starting.)
}

@on_tick
fn tick() {
    // Called 60 times/second. Update state and draw the entire frame.
}

@on_reload
fn reload() {
    // Optional: runs after a live hot-swap (globals are preserved!).
}
```

### Minimal Playable Cart Template
```ember
// @cart.title: Tiny Hopper
// @cart.version: 1.0.0
// @cart.shell: pocket

global gx: i64 = 76;
global gy: i64 = 100;
global vy: i64 = 0;

@entry
fn boot() -> i64 {
    sprite("..66..\n.6776.\n676676\n677776\n.6666.\n..66..", 0);
    return 1;
}

@on_tick
fn tick() {
    if (btn(0)) { gx -= 2; }          // Left  (0 left 1 right 2 up 3 down 4 A 5 B 6 start 7 select)
    if (btn(1)) { gx += 2; }          // Right
    if (btnp(4) && gy >= 100) {       // A pressed
        vy = -6;
        voice(0, 8);
        tone(300, 620, 90);
    }
    vy += 1;
    gy += vy;
    if (gy > 100) { gy = 100; vy = 0; }
    gx = clamp_i64(gx, 0, 154);

    cls(0);
    color(2);
    rect(0, 106, 160, 38);
    spr(0, gx, gy, 0);
    cursor(4, 4);
    textscale(1);
    color(15);
    text("TINY HOPPER");
}
```

---

## 2. Console-Specific Ember Rules & Gotchas

The console runs the shared compiler front end **without** `io`, `string`, `array`, `vec`, `quat`, `mat`, `thread`, `coroutine`, `gc`, or `call_raw`. It registers **only** the 160 console natives + `ext_math` + built-in containers (`T[..N]`, `T[..]`, `map[K]V`).

- **No `string` handle type, no f-strings, no string `+`:** string literals are `u8[]` passed straight to natives (`text("HP "); num(hp);`).
- **No `mut` on parameters:** write `fn f(x: i64)` (parameters are assignable without `mut`).
- **No `auto` keyword:** use `let x = 5;` or `let mut y = 5;`.
- **No integer suffixes (`3u`, `0xFFu8`):** write `3 as u32`, `0xFF as u8`.
- **No `as bool` or `bool as i32`:** write `n != 0` and `b ? 1 : 0`.
- **Array sizes:** top-level `const SIZE: i64 = 8; global buf: u8[SIZE];` works (zero-filled; `= 0` is a compile error "global initializer type mismatch", write `= [0; SIZE]` to say it); **local** `const` as array size does not parse. Literal OOB index on a fixed array is a **compile error**; variable/`const` index traps at runtime.
- **Method-call sugar works only on natives & built-in container ops** (`k.abs_i64()`, `xs.push(v)`), not on user-defined free functions.
- **No mutable global slices:** store fixed arrays `u8[N]`, bounded lists `T[..N]`, growable lists `T[..]`, or `map[K]V`.
- **No `vec2`/`vec3`/`quat`/`mat4` handles outside `@shader`:** `@shader` functions get their own built-in `vec2` and `vec3` value types.
- **Overridable natives:** natives added after runtime `1.2.0` (e.g. `stick`, `palette*`, `vox_*`, `spr_fit`, `thing_*`, `flow_*`, `gpu`, `away`) are automatically dropped if your cart defines a function of the same name.
- **Hot-swap preservation:** editing a cart live keeps all `global` values; `@on_reload` lets you re-register sprites or react to changes.
- **Plain ASCII only** in text on the screen: the font has no other letters (lowercase is drawn as uppercase, anything else as `?`).
- **Multi-file carts:** place `main.ember` + flat part files (`^[a-z0-9_-]+\.ember$`, max 64 chars) in `console/carts/<id>/`, imported via exact `import "part.ember";` lines.

---

## 3. Complete Console Native Reference (160 natives + `ext_math`)

### Screen, Drawing & Palettes
```ember
cls(c: i64)                                 // fill screen with palette index 0..15
color(c: i64)                               // set draw pen color
pset(x: i64, y: i64, c: i64)                // draw pixel
pget(x: i64, y: i64) -> i64                 // read framebuffer pixel 0..15
rect(x: i64, y: i64, w: i64, h: i64)        // filled rectangle
rectb(x: i64, y: i64, w: i64, h: i64)       // rectangle outline
line(x0: i64, y0: i64, x1: i64, y1: i64)    // Bresenham line
circ(x: i64, y: i64, r: i64)                // filled circle
circb(x: i64, y: i64, r: i64)               // circle outline
pal(c: i64, to: i64)                        // draw color c as color `to` (0..15) from now on; clear pixels are `.` in the sprite, never a color
palreset()                                  // restore identity palmap
camera(x: i64, y: i64)                      // subtract (x, y) from draw coordinates
backlight(level: i64)                       // screen backlight 0..100
light(level: i64)                           // light of what is drawn next, 0..100 (-1 = follow the backlight again; the first call enables the light plane)
palette(data: u8[]) -> i64                  // set 16-color cart palette (hex rows + optional *1..*6 glow / warmth)
palette_fade(data: u8[], t: i64) -> i64     // blend from base palette toward target (t: 0..256, 256 = the target)
palette_set(i: i64, rgb: i64)               // set single palette entry 0..15 (0xRRGGBB)
palette_ui(slot: i64) -> i64                // query UI color index matching current palette
```

### Sprites
```ember
sprite(data: u8[], id: i64) -> i64          // load sprite id 0..63 (rows of hex 0-f or '.', max 32x32)
spr(id: i64, x: i64, y: i64, flags: i64)    // flags: 1 flip-x, 2 flip-y, 4 double size (2x)
sget(id: i64, x: i64, y: i64) -> i64        // unflipped, pre-palmap pixel 0..15 or -1 (also readable in @shader!)
spr_fit(id: i64, x: i64, y: i64, w: i64, h: i64, flags: i64)
// Draw sprite id stretched to w x h (0..4096) at top-left (x, y), nearest texel, clipped,
// respects palmap/light/camera/depth. flags: 1 flip-x, 2 flip-y, 8 checkerboard sieve.
```

### Text (3×5 Pixel Font)
```ember
cursor(x: i64, y: i64)
textscale(s: i64)                           // 1..4
text(s: u8[]) -> i64                        // draw text at the cursor (4 px a letter), returns the cursor's x after it
textw(s: u8[]) -> i64                       // measure width without drawing
num(v: i64) -> i64                          // draw signed decimal, returns the cursor's x after it
numz(v: i64, digits: i64) -> i64            // zero-padded decimal (digits 1..19)
```

### Input (`btn` / `btnp` / `stick` / `pad_caps`)
```ember
btn(b: i64) -> bool                         // held
btnp(b: i64) -> bool                        // just pressed this tick
stick(n: i64, axis: i64) -> i64             // n: 0 left, 1 right; axis: 0 X, 1 Y; returns -127..127
pad_caps() -> i64                           // bitmask of available controls
```
Button bits: `0` Left, `1` Right, `2` Up, `3` Down, `4` A, `5` B, `6` Start, `7` Select, `8` X, `9` Y, `10` L, `11` R, `12` L2, `13` R2, `14..17` physical D-pad alone (Up/Down/Left/Right), `18` L3, `19` R3.
`pad_caps()` bits: `0` left stick, `1` right stick, `2` X/Y, `3` shoulders, `4` triggers, `5` D-pad, `6` stick clicks, `7` keyboard, `8` mouse, `9` touch.

### Depth Buffer (2.5D / Layer Sorting)
```ember
zmode(m: i64)                               // bit flags: 1 WRITE, 2 FRONT (z >= zb), 4 BEHIND (z < zb), 8 NOCOLOR
zclear(z: i64)
zdepth(z: i64)
ztent(x: i64, z: i64, kl: i64, kr: i64)     // slanted depth plane (slope kl/16 left, kr/16 right of column x)
zsprite(data: u8[], id: i64) -> i64         // per-pixel sprite depth map (0..15 or '.')
zget(x: i64, y: i64) -> i64
zhidden() -> i64                            // pixels rejected by depth test
```

### SFX, RNG, Saves, Logging & Lifecycle
```ember
voice(wave: i64, vol: i64)                  // wave: 0 sq, 1 pulse, 2 tri, 3 saw, 4 noise; + 8: a soft tone (swells and fades, up to 10000 ms: wind); vol: 0..15
tone(f0: i64, f1: i64, ms: i64)             // sweep f0 -> f1 Hz (20..20000), duration 1..2000 ms
beep(f: i64, ms: i64)                       // constant-pitch tone
rnd(n: i64) -> i64                          // 0..n-1
seed(s: i64)
frame() -> i64                              // monotonic tick counter
save(slot: i64, v: i64)                     // slot 0..63 (i32)
load(slot: i64) -> i64
trace(s: u8[])                              // log line (web Log panel / stderr)
tracen(v: i64)                              // log integer
leaving() -> i64                            // 1 while the host waits to close the cart: blob_save now (only slots this run has loaded, saved or found empty)
blob_save(data: u8[], arg: i64) -> i64      // slots 0..15, up to 128 KiB each; arg = slot + 16 * length in bytes! length 0 empties the slot; returns the save's number, 0 refused
blob_load(dst: u8[], slot: i64) -> i64      // the stored length, 0 none, minus the length if dst is too small; works in @entry, too
blob_info(slot: i64, what: i64) -> i64      // states: 0 none, 1 writing, 2 stored, 3 failed, 4 damaged
```

A big save, whole (`blob_save` takes the length with the slot, in one number):
```ember
// @cart.title: Big Save
global sv: u8[16];
global gold: i64 = 0;

fn store() {
    for (k in 0..4) { sv[k] = ((gold >> (8 * k)) & 255) as u8; }
    blob_save(sv[..], 0 + 16 * 16);             // slot 0, 16 bytes
}
fn restore() {
    if (blob_load(sv[..], 0) != 16) { return; }   // nothing stored yet (0), or not ours
    gold = 0;
    for (k in 0..4) { gold |= (sv[k] as i64) << (8 * k); }
}

@entry
fn boot() -> i64 { restore(); return 1; }       // (a game with a menu: in CONTINUE; NEW GAME over an old save calls store() once)

@on_tick
fn tick() {
    if (btnp(4)) { gold += 1; }
    if (frame() % 1800 == 0 || leaving() != 0) { store(); }   // every half minute, and when the console closes the game
    cls(1); color(15); cursor(4, 4);
    text("GOLD ");
    num(gold);
}
```

### Music & Dynamic Audio
```ember
music(tune: u8[]) -> i64                    // parse & play tune text (returns 1 ok, 0 rejected + log line)
music_stop()
music_pause(on: i64)
music_volume(v: i64)                        // master music volume 0..15
music_duck(ms: i64)                         // duck arp & drums for ms
music_pos() -> i64                          // current step or -1
music_lane(lane: i64, vol: i64)             // lane 0 lead, 1 bass, 2 arp, 3 drums, 4 pad, -1 all; vol 0..15 (<0 -> 15)
music_tempo(tps: i64)                       // override ticks/step 2..30 (<=0 restores default)
music_transpose(semi: i64, mode: i64)       // semi -24..24, mode 0..7 (-1 default)
music_vary(lane: i64, every: i64, for_bars: i64, mode_seed: i64)   // lane 0..3
music_section(name: u8[], quantized: i64) -> i64
music_queue(tune: u8[]) -> i64              // bar-quantized swap
music_cue(tune: u8[], quantized: i64) -> i64 // one-shot stinger, returns to main tune
music_filter(lane: i64, cut: i64, res: i64) // lane 0..2 (-1 all); cut 20..20000 (0,0 off; <0 tune default); res 0..15
```

### Leaderboards, Launcher & Market
- **Leaderboards:** `lb_available()`, `lb_status()` (`0` idle, `1` busy, `2` ready, `3` error), `lb_board(name)`, `lb_fetch(board)`, `lb_submit(tag, score)` (tag 3–8 `[A-Z0-9_-]`), `lb_count()` (up to 50 in core), `lb_rank(i)`, `lb_score(i)`, `lb_draw_name(i, x, y)`, `lb_name_char(i, pos)`, `lb_my_rank()`.
- **What a board counts** is said in comment lines at the top of the game, beside the `// @cart.` lines (first 32 lines of the entry file, before any `import`): `// @board NAME KIND "LABEL" [from N] [to N]`.
  - `// @board main time "BEST TIME" from 900`: a time in ticks (60 a second), 1 or more, the shortest first, shown as `1:30.00` in the Market. Send the ticks as they are.
  - `// @board shots fewest "FEWEST SHOTS"`: a number, the lowest first. `// @board wild points "WILD CUP" to 9000`: a number, the highest first.
  - `NAME` as in `lb_board()`; `LABEL` is what players read (1 to 16 plain ASCII characters, each different); `from` and `to` are the lowest and highest value the game can give, anything else is refused. At most 12 boards.
  - With such lines the game has these boards **only**: name `main` too if it is used. Without them: bare numbers, the highest first, and every board whose name stands in quotes in the code.
  - Do not turn a time into a number that grows (`100000 - ticks`): the Market then shows points.
- **Launcher / Market / Version:** `runtime_version()`, `runtime_draw_version(x, y)`, `cart_count()`, `cart_draw_name(i)`, `cart_name_w(i)`, `cart_has_icon(i)`, `cart_load_icon(i, slot)`, `cart_draw_icon(i, x, y)`, `cart_launch(i)`, `cart_launch_name(name)`, `market_*`.

### Math (`ext_math`)
- `f32`: `sqrt`, `sin`, `cos`, `tan`, `atan`, `atan2`, `exp`, `log`, `floor`, `ceil`, `abs`, `round`, `pow`, `fmod`, `min_f32`, `max_f32`, `clamp_f32`, `lerp_f32`.
- `f64`: `sqrt_f64`, `sin_f64`, `cos_f64`, `tan_f64`, `asin_f64`, `acos_f64`, `atan_f64`, `atan2_f64`, `hypot_f64`, `exp_f64`, `log_f64`, `log2_f64`, `log10_f64`, `floor_f64`, `ceil_f64`, `abs_f64`, `round_f64`, `trunc_f64`, `pow_f64`, `fmod_f64`, `min_f64`, `max_f64`, `clamp_f64`, `lerp_f64`.
- `i64`: `abs_i64`, `min_i64`, `max_i64`, `clamp_i64`, `sign_i64`.

---

## 4. GPU Shaders (`@shader`)

Ember compiles `@shader` functions to **GLSL ES 3.00** (WebGL2 in browser, OpenGL ES 3 on native/handheld) with an automatic **CPU fallback** that runs the exact same function when no GPU is present.

```ember
global t: f32 = 0.0;

@shader                       // or @shader(2, 2): a coarse pixel block 1..4, faster on handhelds
fn plasma(x: f32, y: f32) -> i64 {      // the pixel comes in as f32 x, y; the result is a palette colour 0..15
    return 11 + (sin(x * 0.08 + t) + sin(y * 0.1 + t) + sin((x + y) * 0.05 - t)) as i64;
}

@on_tick
fn tick() {
    t += 0.05;
    shade(plasma);              // the whole screen; shade(x, y, w, h, plasma) fills a rectangle
    color(7); cursor(4, 4); text("PLASMA");   // drawn after: on top
}
```

### Rules & Features
- **Annotations:**
  - `@shader` or `@shader(w, h)` (coarse block `1..4`).
  - `@grid(w, h) @shader` — fills a GPU `R32UI` grid (`1..1024`, max `4` grids, `4 MiB` total cells, `8` fills/tick).
  - `@grid(w, h, d)` on a global `u8[]` array to expose it as a texture (max **`4` shader arrays**, `2048` cells/row; `sget`'s sprite sheet counts as 1 of the 4; OOB reads return `0`).
- **Types inside shaders:** `f32`, `i64` (32-bit wrap on GPU!), `bool`, structs, **`vec2`**, **`vec3`** (`+ - * /`, unary `-`, `dot`, `length`, `normalize`, `cross`, `dist`). `smoothstep(a, b, x)` and `deep(c, b, d)` synthesize on demand.
- **Uniforms:** scalar globals read inside the shader automatically become uniforms (`f32`, `i64` clamped to 32-bit, `bool`).
- **Shader builtins:** `lit`, `dither`, `frame`, `fract`, `mix`, `min`, `max`, `clamp`, `abs`, `sin`, `cos`, `tan`, `atan2`, `exp`, `log`, `pow`, `pget`, `before`, `before_light`, `hills`, `hills3`, `noise`, `perlin`, `hash`, `layers` (1..6), `bits`, `low_bit`, `fill` (tick only), `shade` (tick only).
- **Sprites in front of shaders (`away`/`deep`):** call `away(dist)` before drawing a sprite over a shader region; the GPU compares sprite view depth (`1/256` block) against the shader's `deep()` output so sprites correctly occlude behind walls/terrain without reading depth back to CPU.
- **Check GPU presence:** `gpu()` returns `1` when GPU shaders are active, `0` on CPU fallback, `2` while a chip draws but the block world is still being sent to it (so ask `gpu() > 0`).
- **Hard limits:**
  - Max `8` `shade` calls per frame (`kMaxShadeCalls = 8`)
  - Max `8,000 ns/px` cost limit (`600 ns/px` hint, suppressed for `vox` shaders)
  - Max `800 ms` total frame shader cost, `32,000` loop turns (with `break`/`return`), `20,000` inlined steps, `65,536` bytes GLSL text.
- **Full guide:** [`docs/guide/40-console/20-gpu-shaders.md`](../../docs/guide/40-console/20-gpu-shaders.md).

---

## 5. Voxel / Block World Engine (`vox_*`)

### Bounded & Endless Worlds
- **Bounded:** `vox_new(sx, sy, sz)` — `sx, sz` in `16..256`, `sy` in `16..64`, max `4,194,304` cells (`4 MiB`). Up to `128` block IDs (`1..127`), `160` 8×8 textures (`0..159`).
- **Endless:** `vox_endless(seed)` — `256×64×256` rolling window over `16×16` chunks, wide coordinates `x, z` in `[-2^27, 2^27-1]`, `y` in `0..126`, backed by `@land` (chunk generator), optional `@far` (1024-block far map), optional `@wake` (waking persisted entities), and automatic `32×32`-piece region saves (`2 MiB`/region, `64 MiB` total).

### Core Natives
```ember
// Setup & blocks
vox_new(sx, sy, sz) -> i64          // bounded world
vox_endless(seed) -> i64            // endless world (uses @land)
vox_tex(art: u8[], t: i64) -> i64   // 8x8 texture slot 0..159
vox_block(id, side, top, flags)     // block 1..127; flags: 1 liquid, 2 glow, 4 holes, 8 no-target,
                                    // bits 4..7 emit (0..15), bits 8..13 shape (0 cube, 1 cross,
                                    // 2 loose, 4/5 low/high slab, 8..11 stairs, 12..15 closed panel,
                                    // 16..19 open leaf/ladder, 20 post; looks of a cube: 32 only glowing
                                    // colours glow, 36..39 the top picture slides, 40..43 both);
                                    // n * 65536: a sliding picture's ticks a texel, 1..15 (none: 12)
// Editing & querying
vox_get(x, y, z) -> i64
vox_set(x, y, z, id) -> i64
vox_box(a, b, id, over) -> i64      // fast fill (relights modified region)
vox_ball(c, r, id, over) -> i64
vox_light(x, y, z) -> i64
vox_sun(x, y, z) -> i64
vox_relight() -> i64
vox_pack(dst: u8[], at: i64) -> i64 / vox_unpack(src: u8[], at: i64) -> i64   // the changes since vox_base, for a save
vox_base()                          // start recording changes: once, when the world is built
vox_tidy() -> i64                   // pack one changed chunk (every few ticks, so that a save is quick); returns how many are left

// Camera, draw, pick & sprites
vox_cam(x, y, z)
vox_look(yaw, pitch, dist, flags)   // yaw & 4095, pitch -1000..1000, dist 4..32 (shader sprite_dist 4..128)
vox_sky(high, low, night, lamp)     // night 0..15
vox_mark(cell, crack, c)
vox_draw() -> i64
vox_pick(reach) -> i64              // companion: vox_face(), vox_view(), at(x,y,z)
vox_spr(id, w, h, flags) -> i64     // id 0..63 sprite, 64..223 texture (id-64)
vox_icon(id, x, y, flags)           // id 1..127 a block; 128..255 a picture alone (vox_block gives it one; no cell takes the number)
vox_model(m, lo, hi, tex)           // adds a box to model m (0..7, 16 boxes each), corners in 1/16 block, x | y << 8 | z << 16, + 128 each
vox_body(m, turn, light) -> i64     // draws model m where vox_at says; turn = yaw + (pitch << 16) + (roll << 32); returns its pixels

// Physics bodies (up to 48) & pathing
body_set(i, x, y, z); body_size(i, w, h, flags); body_vel(i, vx, vy, vz);
body_step(i) -> i64;  body_get(i, what) -> i64;
// body flags: 1 steps-up, 2 careful, 4 floats, 8 no-weight, 16 curtain, 32 carried by running liquid
// step return bits: 1 ground, 2 hitX, 4 hitZ, 8 hitHead, 16 wet, 32 eyesWet, 64 steppedUp, >>8 fallen quarter-blocks
vox_path(cell, r) -> i64; vox_toward(x, y, z) -> i64;

// Running liquids (two at most; for this world only: say it again after vox_new / vox_endless, before the first land)
vox_flow(source, running, how, meets) -> i64   // source: the still block you write; running: a block (flag 1) only the console writes
//   how: reach 1..7 | ticks a block 4..255 << 4 | largest hollow that fills 0..1024 << 12 | channel cost of 64 << 24
//        | largest pond of the land that runs dry << 28 | 1 << 40: flow_next tells every place it comes to
//   meets: the other liquid's source | the still block both make << 8 (0: none)
vox_level(x, y, z) -> i64           // 0 nothing, else height 1..8 | 16 falls | 32 a source | way it runs << 8 (1..8: +z, +z+x, +x, ...)
vox_land(n) -> i64                 // before vox_endless: this world uses land rule n (at most @land's newest) for land nobody changed; 0 the newest
vox_dip(x, y, z) -> i64             // a bucket: the source's block or 0; takes a lone source, running water without loss
flow_next() -> i64; flow_was() -> i64   // next place washed away, set or (bit 40) come to, -1 none; what stood there
// All that runs is worked out from sources and solid blocks: same blocks, same water. Never write the running block yourself.

// Endless worlds & persistent things
vox_ready() -> i64; vox_saved() -> i64; vox_unsaved(x, z) -> i64;   // ticks the land there has unsaved changes: 0 stored, 1 << 40 never
vox_world(id) -> i64; vox_world_erase(id) -> i64;
vox_world_count() -> i64; vox_world_nth(i) -> i64;
thing_put(kind, x, y, z, a, b, c, d) -> i64; thing_get(id, field) -> i64;
thing_set(id, field, value) -> i64; thing_del(id) -> i64;
thing_near(x, z, r, kind) -> i64; thing_nth(i) -> i64;
```

### Voxel Shader Builtins (auto-injected when `@shader` uses `vox`)
`Hit` (adds `land: i64` when `@far` is defined; a `Hit` of your own may have `farx: i64`: sun and lamp of a far cell), `View`, `vox[x,y,z]`, `walk(vox, from, dir, reach)` / `vox_walk`, `vox_see(x, y, reach)`, `vox_paint(h)`, `vox_skin(h, calm)`, `vox_skin_light(s)`, `vox_sunlit(h)`, `vox_kind(h)`, `vox_depth(h)`, `vox_glow(h)`, `vox_glow_sky(h)`, `vox_glow_lamp(h)`, `vox_clear(p, d, reach)`, `vox_light3(h, soft1, soft2)`, `vox_pos()`, `vox_dist()`, `vox_ray(x, y)`, `vox_eye()`, `vox_top(x, z)`, `vox_run(h)` (running liquid at a hit: height 1..8 | way << 4), `vox_home(i)`.

---

## 6. Dynamic Audio & Music Mix (S1–S5)

Music is plain text passed to `music(r"""...""")`. Tunes without the new keywords sound byte-for-byte identical to legacy tunes.

### Tune Syntax & Limits
- Max tune text: `4,096` bytes; **max `16` words a line**: a header with every option is refused ("too many words on the line"), leave out what is the default.
- Up to `8` bars (`| ` divider every 16 steps, `17*bars - 1` chars/row), `4` alt `section`s (5 total with `main`), `16` `order` entries.
- Header & `section` options:
  - `tps 2..30` (default `8`) | `key C..B|0..11` | `mode major|dorian|phrygian|lydian|mixolydian|minor|pentatonic|minor_pentatonic`
  - `lead <wave> <1..15>` (default `square 8`) | `bass <wave> [1..15]` (default `triangle 10`) | `pad <wave> [1..15]` (default `triangle 6`)
  - `glide 0..1000` ms (default `60`)
  - Waves: `square`, `pulse`, `triangle`, `saw`.
- Row lanes (all optional except `chords` on `main`):
  - `lead`: `0-9`, `a-e`, `.` (hold), `~` (slur/slide into next note), `-` (rest)
  - `bass`: `r` (root), `t` (3rd), `f` (5th), `o` (octave), `.`, `-`
  - `arp`: `2`, `3`, `4` (ticks/note), `.`, `-`
  - `drums`: `0-7`, `.` (`1` kick, `2` snare, `4` hat — bitwise sum)
  - `pad`: `0-6` (triad degree), `c` (follows bar chord), `.`, `-` — octave 3–4, dedicated **3-slot voice pool** (never cuts SFX!)
  - `chords`: 1–8 digits `0-6` (one per bar)
- Directives (per tune or per `section`):
  - `filter <lead|bass|arp> <howl|howl_hp|howl_late|cascade|cascade12|prism|prism_bp|squelch|off> [cut 20..20000] [res 0..15] [env 0..15] [dec 1..5000] [drive 0..15] [key 0..15]`
  - `fallback <wave> [1..15]` — bass fallback when filter is unavailable or safety-cut
  - `vary <lead|bass|arp|drums> every <1..64> [for <0..64>] [mode <scramble|motif|ornament|fill|drift|0..4>] [seed <0..9999>]`
  - `reverb <size 0..15> <damp 0..15> <mix 0..15>` — single shared room reverb (`reverb_room.ember`; default sends `lead=5, bass=0, arp=4, pad=10, drums=2`, kick skipped)
  - `send <lead|bass|arp|pad|drums> <0..15>` — override per-lane reverb send
  - `glue <off|gentle|warm|punch> [mix 0..15]` — music-bus-only compressor (`bus_glue.ember`; default mix `15`)
  - `duck <amount 0..15> [rel 20..500]` — kick-triggered sidechain ducking (default rel `140` ms)
  - NOTE for agents: the editor's Music tab reads all of these lines, and what one hears there is what the game plays, `pad`, `reverb`, `send`, `glue` and `duck` too.
  - `order SEC[:BARS] ...`

### Example Tune Using Pad, Filter, Reverb, Glue & Kick Ducking
```ember
music(r"""tune demo tps 6 key A mode minor lead saw 7 bass saw 9
filter bass squelch cut 320 res 10 env 9 dec 160 drive 4
reverb 8 6 6
glue warm 12
duck 8 140
lead   0...2.4.7...4.2.|0...4.2.0...----
bass   r.r.r.r.o.r.f.r.|r.r.r.r.t.r.o.f.
pad    c...............|c...............
drums  1.4.2.4.1.4.2.4.|1.4.2.4.1.4.2.6.
chords 05""");
```

**Critical invariant:** SFX always bypass `reverb_room` and `bus_glue`, and pads use their own 3-voice pool so SFX are never cut.

### Audio Tooling
- Balance analyzer: `node tools/music_balance.cjs --cart <id>` (measures LUFS/RMS, masking, bass overtones using real `filter_modules.js` WASM modules).

---

## 7. Packaging, Registration & Testing Checklist

1. **Create cart folder:** `console/carts/<id>/main.ember`, flat part `.ember` files, and `console/carts/<id>/icon.bmp` (24×24, 24-bit uncompressed BMP).
2. **Register cart:** add `console/carts/<id>.ember` to `EMBER_CONSOLE_CARTS` in `CMakeLists.txt`.
3. **Bundle & generate web copies:**
   ```bash
   node tools/bundle_carts.cjs
   node tools/build_web_carts.cjs
   ```
4. **Rebuild & stamp web modules:**
   ```bash
   bash tools/build_console_web.sh --no-test
   bash tools/build_console_web.sh --fallback --no-test
   ```
5. **Test natively & on web:**
   - Run via `console_run` (built with `-DEMBER_BUILD_POCKET_NATIVE=ON -DEMBER_POCKET_HEADLESS_ONLY=ON`) to check tick units (`COST` line), traps, saves, and audio hashes.
   - Check music balance with `node tools/music_balance.cjs --cart <id>`.
   - Run safe web gate (`CONSOLE_WEB_PART=K/5` on a scratch copy of `tools/check_console_web.sh`).
6. **Further reading:**
   - [`docs/guide/40-console/00-ember-pocket.md`](../../docs/guide/40-console/00-ember-pocket.md)
   - [`docs/guide/40-console/10-dynamic-audio.md`](../../docs/guide/40-console/10-dynamic-audio.md)
   - [`docs/guide/40-console/12-cart-market.md`](../../docs/guide/40-console/12-cart-market.md)
   - [`docs/guide/40-console/13-develop-locally.md`](../../docs/guide/40-console/13-develop-locally.md)
   - [`docs/guide/40-console/20-gpu-shaders.md`](../../docs/guide/40-console/20-gpu-shaders.md)
