# plan_RETRO_CONSOLE: Ember Pocket (WASM retro console) + LAST EMBER (original endless runner)

Status: implementation spec, 2026-12-07, revised after a feasibility review (section 10). This document is
**the contract** the three parallel implementation groups follow. The user's design brief (handheld shell, 16-colour 4-bit palette with ember tones on
blue-greys, CRT/LCD post-process, live coding with inline errors, sandboxed console API, an original endless
runner written entirely in ember) is the authority on look and feel. Where this spec and the brief disagree
on look and feel, the brief wins; on interfaces, this spec wins.

The user asked for "that working WebASM demo of the dino game". "Dino game" is the user's nickname for the
endless runner. The user's own brief forbids recreating the Chrome dinosaur game (see section 1.3). Nobody
writes a dinosaur, cactus, pterodactyl, desert, ducking mechanic, that game's art, HUD, layout or name.

Paths written `$SCRATCH/...` or `$SESSION_FIXKIT/...` are the author's local scratch folders, which are
not in the repository: set SCRATCH and SESSION_FIXKIT, or write the literal paths, before running a
block that uses them.

Repo root (`REPO/` below): the root of this repository
(branch `claude/wasm-retro-console`). **Nobody commits, pushes or switches branches.**
**HARD RULE: never run `arch -x86_64` or any x86_64 binary on this Mac.** Every binary here is arm64 or WASM-under-node.

Evidence used (read-only references, called `SCRATCH_E/` and `SCRATCH_R/`):

- `SCRATCH_E/` = `$SESSION_FIXKIT/console_plan/scratch_experience/`
  (working prototype of the device + natives + migration: `proto_console.cpp`; the arm64 runner `proto_native`;
  the validated carts `last_ember.ember`, `hello.ember`; `console_font.inc`; `render_frames.py`; frame sheets).
- `SCRATCH_R/` = `$SESSION_FIXKIT/console_plan/scratch_runtime/`
  (`proto/build_web.sh`: the link line that was verified in Chromium; `proto/console_wasm.cpp`: ABI shape;
  `thin_interp.patch`: source of the trap-location hunks).
- The two proposals in `$SESSION_FIXKIT/console_plan/proposal_runtime.md` and `proposal_experience.md`.

Measured on this Mac with the experience prototype (`proto_native`, arm64, stock interpreter), LAST EMBER,
3000 ticks, seed 0xC0FFEE: `@entry` 1,099 units; average 48,157 units/tick; peak 276,548 units/tick (a few
burst frames); 159 audio events; hi-score saved. WASM with native wasm exceptions runs the interpreter
3.7x to 5x faster than the current JS-exception build (0.2 to 0.3 ms per game tick). These numbers are
**pre-spec**: native budget charging (2.5) changes unit counts slightly, so peak, average and checksums are
**re-measured at integration** (section 6) and never hard-coded before then. The pinned `std` input script
(2.20) was run exactly as typed in 4.C.4 against the prototype cart: no trap, peak 262,839 units, average
45,034, best score 499 saved; frame 20 title, 600 play, 1800 and 2399 SNUFFED OUT (the idle tail forces it),
3600 play again. The 700-tick idle run dies (best score 295 saved) and the `hello` script runs clean.

---

## 0. Contents

1. Overview, architecture, decisions, originality
2. Pinned interfaces (constants, palette, framebuffer, input, natives, sprites, font, audio, RNG, saves, log,
   timing and traps, lifecycle and hot reload, diagnostics, C ABI, carts, interpreter change, game contract,
   `console_run` CLI, scripted inputs, golden file)
3. Files and ownership (groups A, B, C; generated files; must-not-touch)
4. Group specs with "done when" checklists
5. Test plan
6. Waves and integration (artifact probe, golden, browser play-test, publish)
7. Risks and mitigations
8. Delta versus the prototypes (who re-validates what)
9. Pre-decided contingencies
10. Changes after review

---

## 1. Overview

### 1.1 What ships

- **Ember Pocket (model EP-16):** a web page that draws a fake handheld console (old Game Boy proportions, no
  Nintendo marks) around a fixed **160x144** framebuffer of 16-colour palette indices, integer-scaled with
  nearest-neighbour. A WebGL lit display (a Screen picker: Off, Crisp, Soft LCD, Warm glow: cell grid, vignette, halos on the real
  lights, and a backlight the cart can set) with a Canvas2D fallback. A live-coding editor beside (desktop) or under (phone) the console
  recompiles 450 ms after typing stops and hot-swaps the running program without a page reload. Compile
  errors show inline (gutter mark, line tint, message bubble) while the last good build keeps running.
  Runtime traps show their source line.
- **The console core:** portable C++17 (`console/core/`) that compiles ember source with the normal frontend
  and runs it in the ThinIR interpreter (`src/thin_interp.cpp`) with per-call budget and depth limits. The
  only natives are the 47 console natives in 2.5 plus the pure `ext_math` natives. The same core builds
  natively (headless ctest, the `console_run` tool) and under Emscripten (the page module and the same test
  under node).
- **LAST EMBER:** an original endless runner written entirely in ember (`console/carts/last_ember.ember`). You
  are the last ember of a campfire blown into a rainy night. Hop puddles and ice shards, dodge rain drops and
  sleet, eat kindling to burn brighter (heat 1..3 is your health and score multiplier). Variable-height jump,
  a mid-air flare (double jump), fast drop, speed ramp, score and best score (persistent), pause, game over
  ("SNUFFED OUT") and restart ("RELIGHT"). Past 20,000 points the storm rises in four tiers (faster, more
  kinds of hazard, scarcer kindling, 4.C.2a). Plus a short starter cart `console/carts/hello.ember`.

### 1.2 Architecture

```
 web/console/ (static files; group B)                                 console/ (group A, carts group C)
 +--------------------------------------------------------+          +------------------------------------------------+
 | index.html   shell markup, toolbar, panels, cheat sheet|          | core/console_abi.cpp     extern "C" ec_* (2.15)|
 | console.css  all styles, light/dark custom properties  |  C ABI   | core/console_runtime.cpp compile, migrate,     |
 | app.js       loader, 60 Hz loop, input, persistence,   |--------->|                          lifecycle, tick, diag |
 |              hot-reload UX, LED, trap overlay, reboot  | i32/ptr  | core/console_device.cpp  framebuffer, pen,     |
 | render.js    WebGL lit | Canvas2D fallback            | HEAPU8   |   sprites, font, input, audio queue, RNG,      |
 | audio.js     WebAudio synth fed by the event queue     | HEAP32   |   saves, log, the 47 natives, budget charging  |
 | editor.js    textarea + highlight overlay + errors     |          | carts/last_ember.ember, carts/hello.ember (C)  |
 | ember_console.js     GENERATED by group A (wasm)       |          |   embedded into the module at build time       |
 | ember_console_js.js  GENERATED by group A (wasm2js)    |          +-----------------------+------------------------+
 +--------------------------------------------------------+                                  | tokenize, parse,
                                                                                             | assign_script_slots,
 native: build/console_headless_test, build/console_run (same core, same ABI)                | natives, layouts, sema,
 node:   build_wasm_console/console_headless_test.js (same test), console_abi_test.cjs       | globals, initializers,
         (drives the shipped single-file module exactly as app.js does)                      | lower_function per fn
                                                                                             v
                                               src/ (ember frontend + ThinIR interpreter; A adds trap location only)
```

### 1.3 Originality constraint (binding on group C, checked at integration)

LAST EMBER must not recreate the Chrome dinosaur game. Not allowed: a dinosaur or any reptile, cacti or plants
as hazards, pterodactyls or birds, a desert, ducking, a monochrome grey ground line with bumps, a top-right
`HI 00000 00000` five-digit zero-padded score pair, a "GAME OVER" + restart-arrow screen, or that game's name.
Required: flame protagonist whose size is its health, water/cold hazards in blue-grey and TIDE, rainy night
setting, kindling pickups, flare double jump, SNUFFED OUT / RELIGHT wording, HUD as in 4.C.3. The shell must
not use Nintendo or Game Boy names or logos.

### 1.4 Decisions (one line of why each)

| Topic | Decision | Why |
|---|---|---|
| Game | LAST EMBER (experience prototype cart) | richer and closer to the brief's 1-bit night look with ember highlights; ran 3000 ticks with no trap |
| Native API | the experience prototype's 32 natives (41 with the 7 depth natives and `backlight`, `light` of 2.5): pen colour (`color`) and text cursor (`cursor`) state, at most 4 args | every shape fits the interpreter's native dispatcher at HEAD, and the cart is already written against it |
| Interpreter change | trap source location only (no new native arities) | runtime errors can be marked on their line; measured 2 to 3% cost; the arity hunks are not needed |
| Exceptions in WASM | native wasm EH (legacy) through a new `EMBER_WASM_EH` cache variable, default `js` | 3.7 to 5x faster interpreter; the existing `build_wasm` tree is unchanged |
| Module packaging | `MODULARIZE` + `SINGLE_FILE` + `SINGLE_FILE_BINARY_ENCODE=0`, factory `createEmberConsole` | one pure-ASCII file, no wasm MIME type or charset dependence; this exact link line ran in Chromium |
| Fallback module | wasm2js + JS EH build `ember_console_js.js` (factory `createEmberConsoleJS`), always shipped | covers a CSP that blocks wasm compilation and browsers without wasm EH |
| C ABI | `extern "C"` exports taking/returning only `int` or pointers; core-owned buffers; tab-separated diagnostics | no BigInt, no malloc/free from JS, trivial parsing |
| Hot reload | per-global migration keyed by qualified name + type string + size + plain-data + struct-layout fingerprint of the innermost element type (fixed-array levels peeled); `const` globals never copied | adding a global keeps the run; an edited const takes effect; shape changes (including a field reorder inside `Haz[8]`) reset only what changed |
| Lifecycle | `@entry` on a cold start, `@on_reload` after a hot swap, `@on_tick` every frame | matches `docs/LIFECYCLE.md` section 4 |
| Limits | 2,000,000 units per `@on_tick` (raised from 1,000,000 on 2026-12-22 from the ANS13 measurements, `ember_console.hpp`), 10,000,000 per `@entry`/`@on_reload`, call depth 256 | 7x over LAST EMBER's peak; a runaway loop trapped after about 15 to 30 ms (wasm EH) or about 400 ms (wasm2js, after JIT warm-up; a 10,000,000-unit setup budget about 4 s) on desktop at the old 1,000,000-unit limit (measured, corrected 2026-12-07); at 2,000,000 expect about twice that (an estimate, not measured), once, after which ticking stops. Both builds use the same budgets, so a cart traps at the same point on either |
| Native work | natives charge `pixels_written >> 4` plus per-native extras to the same budget | one limit with a clear trap message, and runaway native work stays bounded |
| Palette, font, sprites | experience prototype palette (VOID..TIDE), 3x5 font (ASCII 32..126), hex-art sprites | validated renders; the cart uses them |
| Audio | event queue of 5 x int32 records, 32 per call from the cart (+ 8 music slots, 2.8), waves square/pulse25/triangle/saw/noise | fits 4-arg natives (`voice` + `tone`); simple WebAudio synth |
| RNG | xorshift32, reseeded from the host seed at every cold start | deterministic tests, varied play in the page |
| Saves | 64 int32 slots per cart (plan_CART2_LIFESIM 2.1), hi-score in slot 0, persisted per cart in localStorage, which belongs to one address (origin). The Saves panel moves them as save files (4.B.14) | saves survive reloads, edits and cart switches, and a save file carries them to another address or browser |
| Cart delivery | carts embedded into the module at build time; page reads them with `ec_cart_*` | one shipped file, no fetch, and the ABI test checks exactly the text the page runs |
| Page tech | classic scripts, no external JS, Google Fonts stylesheet only, textarea + overlay editor | works from `python3 -m http.server`, offline (with font fallbacks) and as an artifact |
| Renderer | a CPU-built colour table (16 colours x 256 RGBA rows; rows 0..100 are the backlight levels, 128+r the bloom emission), a 6-pass WebGL1 pipeline (two bloom levels, an LCD cell grid) with four small render targets (two at 80x72, two at 40x36), and a Canvas2D fallback that reads the same table (plan_DISPLAY.md, built) | one source of truth for the picture (`tools/display/display.js`); with the look off it is byte-exact with the table; the passes are skipped when the look does not need them |
| Verification | native ctest + the same test under node + node ABI test on the shipped module + golden written at integration | proves native == WASM == page path without a browser |
| Wave-1 test carts | while `console/tests/golden.txt` is absent, A's tests gate on frozen copies of the prototype carts and run C's live carts for information only; from integration on (golden present) the shipped carts gate | C's in-progress edits can never fail A's build, and the shipped game source is still what the final test compiles and runs |
| Cart publishing | C edits a private work copy and publishes to `console/carts/` only after a green run, by an atomic `mv` | the embedded carts are never half-edited |

---

## 2. Pinned interfaces

### 2.1 Constants

| Name | Value |
|---|---|
| Screen | 160 x 144, 1 byte per pixel, palette index 0..15 |
| Palette entries | 16 |
| Sprite bank | 64 slots (`id` 0..63), each up to 32 x 32 |
| Audio events | at most 32 records from the cart per call window (one `ec_tick`, `ec_load` or `ec_reset`), plus at most 8 slots for the music sequencer in a tick window (it queues at most 6); load and reset windows hold cart records only (2.8) |
| Save slots | 64 x int32 (plan_CART2_LIFESIM 2.1) |
| Source size cap | 1,048,576 bytes (UTF-8) |
| Compiled size | reported, not capped: `ec_stat(14)` code ops, `ec_stat(15)` literal bytes (2.15) |
| Globals block cap | 1,048,576 bytes |
| Tick budget (`@on_tick`) | 2,000,000 units (1,000,000 until 2026-12-22) |
| Setup budget (`@entry`, `@on_reload`) | 10,000,000 units |
| Max call depth | 256 |
| Log buffer | 8,192 bytes; trace lines truncated to 200 bytes |
| Diagnostics | at most 50 error records per load, then one overflow record |
| Default seed (if the host never sets one) | 0xC0FFEE (12648430) |
| Frame rate | fixed 60 Hz (16.667 ms) in the host |

### 2.2 Palette (pinned; index, name, hex, role)

| # | Name | Hex | Role |
|---|---|---|---|
| 0 | VOID | `#0b0e14` | outlines, panels, darkest |
| 1 | NIGHT | `#151b27` | sky (the "paper" of the 1-bit look) |
| 2 | DUSK | `#212a3a` | far hills, clouds, unlit pips |
| 3 | SLATE | `#323e53` | ground, hill rims, lightning sky |
| 4 | STEEL | `#4b5a70` | rain, pebbles, puddle floor |
| 5 | FOG | `#71819a` | secondary text, smoke, ice shade |
| 6 | MIST | `#a5b2c4` | ground line, ice body, lit clouds |
| 7 | FROST | `#dde5ee` | main text, ice highlights |
| 8 | CINDER | `#3e1316` | burnt base, text shadow |
| 9 | EMBER | `#8e1d19` | deep red |
| 10 | FLAME | `#d4401c` | red-orange |
| 11 | BLAZE | `#f47b1b` | orange |
| 12 | AMBER | `#ffb53d` | amber, title |
| 13 | GLOW | `#ffe38b` | yellow core |
| 14 | SPARK | `#fff8e7` | yellow-white hottest core |
| 15 | TIDE | `#4b9bc9` | water: drops, puddles |

0..7 are a blue-grey ramp, 8..14 the fire ramp, 15 the one cool accent. **Bloom weights per colour are look-preset data (4.B.5, plan_DISPLAY.md section 6), not part of the palette contract.**
`ec_palette_rgba()` returns these 16 colours as 64 bytes `{r, g, b, 255}` in index order. The renderer
always takes colours from `ec_palette_rgba()`. CSS (swatches, shell accents) may use the hex values above.

### 2.3 Framebuffer

`uint8_t fb[160*144]`, row-major, y down, origin top-left, byte = palette index 0..15 (values above 15 never
occur). Address from `ec_framebuffer()`, stable for the life of the instance. JS must take a fresh
`M.HEAPU8` view after every call into the module (memory growth replaces the buffer):
`M.HEAPU8.subarray(p, p + 23040)` where `p = M._ec_framebuffer()`. Checksum: FNV-1a 32 over the 23,040
bytes (offset basis 2166136261, prime 16777619).

### 2.4 Input bits

| Bit | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 | 13 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Button | LEFT | RIGHT | UP | DOWN | A | B | START | SELECT | X | Y | L1 | R1 | L2 | R2 |

`ec_tick(buttons)` latches `buttons & 0xFF` at the start of the tick: `btn_prev = btn_now; btn_now = buttons`.
`ec_tick_ex(buttons, lx, ly, rx, ry)` (docs/planning/plan_CONSOLE_STICKS.md) latches `buttons & 0x3FFF` and the four stick
axes, each clamped to -127..127, per call; `ec_tick(b)` is `ec_tick_ex(b & 0xFF, 0, 0, 0, 0)`. A cold start zeroes the axes and a hot
swap keeps them. `stick(n, axis)` reads them (2.5).
`btn(b)` = bit b of `btn_now`. `btnp(b)` = bit b of `btn_now & ~btn_prev`. `b` outside 0..13 gives false. The
host ORs in "tapped since the last tick" bits (4.B.6), so a tap shorter than one tick still reaches one tick.

### 2.5 Console natives (pinned)

**C rule (WASM-critical):** every C parameter is `int64_t`, or a `uint8_t*` immediately followed by `int64_t len`
for an ember `u8[]` (only as the first parameter). Every C return is `int64_t` (also for ember `bool`, as
0 or 1) or `void`. A C native declared with `int`, `bool` or `int32_t` works on arm64 and **traps in WASM**
with a signature mismatch, so group A registers natives only through this helper:

```cpp
// console/core/console_device.cpp
template <class T> constexpr bool kArgOk = std::is_same_v<T, int64_t> || std::is_same_v<T, uint8_t*>;
template <class R, class... A>
static void reg(std::unordered_map<std::string, ember::NativeSig>& m, const char* name,
                R (*fn)(A...), ember::Type ret, std::vector<ember::Type> params) {
    static_assert(std::is_same_v<R, void> || std::is_same_v<R, int64_t>, "native return must be void or int64_t");
    static_assert((kArgOk<A> && ...), "native params must be int64_t or uint8_t* (+ int64_t len)");
    // Runtime checks (abort() on violation; they run once at registration):
    //  - ret.is_void() == std::is_void_v<R>
    //  - if a uint8_t* appears it is the FIRST C param, followed by int64_t, and params[0] is a u8[] slice
    //  - C arity == ember word count (a slice counts 2)
    //  - m.count(name) == 0 (no silent override of an ext_math name)
    ember::NativeSig s; s.name = name; s.fn_ptr = reinterpret_cast<void*>(fn);
    s.ret = std::move(ret); s.params = std::move(params); m[name] = std::move(s);
}
```

Types: `I = type_i64()`, `B = type_bool()` (return only), `V = type_void()`,
`U8S = make_slice(std::make_shared<Type>(make_prim(Prim::U8)))`. A string literal passes to a `u8[]`
parameter directly (validated).

**Drawing model.** The device has a pen colour (default 7), a camera offset (default 0,0), a text cursor
(x, y, newline-return x; default 0,0,0), a text scale (default 1) and a palette remap table `palmap[16]`
(default identity). Every framebuffer write stores `palmap[c & 15]`. Every coordinate-taking draw call
except `cls` subtracts the camera. Clamping happens **before** any arithmetic: positions to [-4096, 4096],
sizes to [0, 4096], `line` endpoints to [-1024, 1024], `circ`/`circb` radius to [0, 200], `cursor`/`camera`
to [-4096, 4096], `textscale` to [1, 4]. Off-screen pixels are skipped (clipping), never an error.

**Depth (opt-in).** The device also holds a hidden depth buffer `zb[160*144]` of 0..255 (bigger is nearer), a
mode `zm = m & 15` (default 0), a pen depth and a sprite depth map per sprite id. With `zm == 0` no draw
reads or writes any of it and every byte and charge is identical to a device without depth. With `zm != 0`
every on-screen pixel of `pset`, `line`, `circb`, `spr`, `rect`, `rectb`, `circ` and the glyphs of `text`,
`num` and `numz` computes a depth and runs the predicate below (`cls` and the cold-start reset write the
framebuffer directly and never use depth). Bit flags: 1 WRITE (store the depth), 2 FRONT (pass where
`z >= zb`), 4 BEHIND (pass where `z < zb`), 8 NOCOLOR (never write the framebuffer); neither 2 nor 4 means no
test. For an on-screen pixel (sx, sy), with `ax = int(zax - cam_x)` fixed once per native call, `d = sx - ax`
and all arithmetic in int32:

```
pen = zz - (d < 0 ? sgn(kl) * ((-d * |kl|) >> 4) : sgn(kr) * ((d * |kr|) >> 4))
z   = clamp(pen + (off == DOT ? 0 : off), 0, 255)          // off = the sprite map digit, else 0
if (zm & 6) { behind = z < zb[i]; if (behind) ++zhid; if (!(zm & (behind ? 4 : 2))) skip pixel }
if ((zm & 1) && off != DOT) zb[i] = z
write the colour unless (zm & 8)
```

Ties pass FRONT (a later equal-depth draw wins, as in painter order); BEHIND is the exact complement.
`zdepth(z)` sets `zz` (clamped -4096..4096) and both slopes to 0; `ztent(x, z, kl, kr)` sets `zax`, `zz`,
`kl`, `kr` (each clamped -4096..4096; slopes are in 1/16 depth unit per pixel); the later of the two wins and
the camera is read at draw time. Only the final per-pixel value is clamped to 0..255.

**Budget charge.** Each drawing native counts the pixels it touches (`px`: every on-screen pixel that reaches
the depth predicate, whether or not a depth test lets it through; transparent sprite pixels are not touched;
in mode 0 this equals the bytes written), and at the end
of the call charges `units = (px >> 4) + extra` to the active call's `budget_remaining` (saturating at 0).
When it reaches 0 the interpreter traps right after the native returns with
`budget exceeded (work charged by native 'NAME')` (the existing RC58 path in `thin_interp.cpp`). The
natives reach the active `context_t` through a file-static pointer the runtime sets only for the duration
of an interpreter call.

| ember signature | C signature | Semantics | Extra charge |
|---|---|---|---|
| `cls(c: i64)` | `void(int64_t)` | fill all 23,040 pixels with `palmap[c&15]`; ignores the camera | 0 (px = 23040 gives 1440) |
| `color(c: i64)` | `void(int64_t)` | pen = `c & 15` | 0 |
| `pset(x: i64, y: i64, c: i64)` | `void(int64_t,int64_t,int64_t)` | one pixel with colour `c` | 0 |
| `pget(x: i64, y: i64) -> i64` | `int64_t(int64_t,int64_t)` | stored index at (x-camx, y-camy); 0 off-screen | 0 |
| `rect(x: i64, y: i64, w: i64, h: i64)` | `void(int64_t x4)` | filled rectangle, pen colour; `w<=0 or h<=0` draws nothing | 0 |
| `rectb(x: i64, y: i64, w: i64, h: i64)` | `void(int64_t x4)` | 1-px outline, pen colour | 0 |
| `line(x0: i64, y0: i64, x1: i64, y1: i64)` | `void(int64_t x4)` | Bresenham, both ends inclusive, pen colour | `steps >> 4` |
| `circ(x: i64, y: i64, r: i64)` | `void(int64_t x3)` | filled: spans where `dx*dx+dy*dy <= r*r+r`; r=0 is one pixel | `r >> 2` |
| `circb(x: i64, y: i64, r: i64)` | `void(int64_t x3)` | midpoint-circle outline | `r >> 2` |
| `sprite(data: u8[], id: i64) -> i64` | `int64_t(uint8_t*,int64_t,int64_t)` | define sprite `id` from hex art (2.6); 1 ok, 0 rejected (slot unchanged, one log line) | `len >> 3` |
| `spr(id: i64, x: i64, y: i64, flags: i64)` | `void(int64_t x4)` | draw sprite at top-left (x,y); flags bit0 flip-x, bit1 flip-y, bit2 double size (2x2 blocks); transparent pixels skipped; bad or empty id draws nothing | 0 |
| `cursor(x: i64, y: i64)` | `void(int64_t,int64_t)` | text position; also sets the newline-return x | 0 |
| `textscale(s: i64)` | `void(int64_t)` | text scale 1..4 | 0 |
| `text(s: u8[]) -> i64` | `int64_t(uint8_t*,int64_t)` | draw at the cursor in the pen colour, advance the cursor; returns the new cursor x (2.7) | `bytes >> 2` |
| `textw(s: u8[]) -> i64` | `int64_t(uint8_t*,int64_t)` | pixel width at the current scale: widest line, no trailing gap; 0 if empty | `bytes >> 2` |
| `num(v: i64) -> i64` | `int64_t(int64_t)` | decimal at the cursor (`-` for negatives), advance; returns new cursor x | 0 |
| `numz(v: i64, digits: i64) -> i64` | `int64_t(int64_t,int64_t)` | zero-padded to `digits` (clamped 1..19), sign before padding | 0 |
| `pal(c: i64, to: i64)` | `void(int64_t,int64_t)` | `palmap[c&15] = to&15` for all later writes | 0 |
| `palreset()` | `void()` | identity remap | 0 |
| `camera(x: i64, y: i64)` | `void(int64_t,int64_t)` | subtract (x,y) from later draw coordinates | 0 |
| `btn(b: i64) -> bool` | `int64_t(int64_t)` | held this tick | 0 |
| `btnp(b: i64) -> bool` | `int64_t(int64_t)` | pressed this tick and not the previous tick | 0 |
| `stick(n: i64, axis: i64) -> i64` | `int64_t(int64_t, int64_t)` | native 90: analog stick `n` (0 left, 1 right), axis 0 X, 1 Y (down positive), -127..127 after the frontend deadzone; any other `n` or `axis` gives 0 | 0 |
| `vox_new(sx: i64, sy: i64, sz: i64) -> i64` | `int64_t(int64_t x3)` | native 91 (plan_BLOCK_GAME 1.2, 1.9; guide "Blocks"): an empty block world held by the core, `sx`/`sz` 16..256, `sy` 16..64, at most 1,048,576 cells; returns the cells or 0 (refused, one log line, the old world stays) | `cells >> 6` |
| `vox_get(x: i64, y: i64, z: i64) -> i64` | `int64_t(int64_t x3)` | native 92: the block, 0 for air or above the world, -1 beside or below it | 1 |
| `vox_set(x: i64, y: i64, z: i64, id: i64) -> i64` | `int64_t(int64_t x4)` | native 93: put block 0..63; the old block or -1 | 1 + rescanned cells `>> 3` |
| `vox_box(a: i64, b: i64, id: i64, over: i64) -> i64` | `int64_t(int64_t x4)` | native 94: fill the box between cells `a` and `b` (`x \| y << 8 \| z << 16`), `over` -1 or the one block to replace; cells changed | 1 + columns + cells visited `>> 4` |
| `vox_ball(c: i64, r: i64, id: i64, over: i64) -> i64` | `int64_t(int64_t x4)` | native 95: the same for a ball, `r` in quarter blocks 0..64; cells changed | as `vox_box` |
| `vox_tex(art: u8[], t: i64) -> i64` | `int64_t(uint8_t*,int64_t,int64_t)` | native 96: texture 0..95 from exactly 8 x 8 hex art, `.` a hole; 1 ok, 0 rejected (one log line) | `len >> 3` |
| `vox_block(id: i64, side: i64, top: i64, flags: i64)` | `void(int64_t x4)` | native 97: the look of block 1..63: side and top textures, flags 1 liquid, 2 glow, 4 holes, 8 not a target, 16..128 light (reserved) | 1 |
| `vox_cam(x: i64, y: i64, z: i64)` | `void(int64_t x3)` | native 98: the eye in 1/256 block | 1 |
| `vox_look(yaw: i64, pitch: i64, dist: i64, flags: i64)` | `void(int64_t x4)` | native 99: yaw mod 4,096, pitch clamped to -1,000..1,000, distance 4..32 blocks, flag 1 far hills | 1 |
| `vox_sky(high: i64, low: i64, night: i64, lamp: i64)` | `void(int64_t x4)` | native 100: sky colours, night 0..3, lantern radius | 1 |
| `vox_mark(cell: i64, crack: i64, c: i64)` | `void(int64_t x3)` | native 101: outline and cracks 0..8 on one cell; -1 clears | 1 |
| `vox_draw() -> i64` | `int64_t()` | native 102: the view at 160x72 rays over the whole 160x144 screen (follows `pal()` and the light plane, ignores `camera()` and `zmode()`); 1, or 0 without a world | `(160 * 144 >> 4) + 11,520 + (steps >> 1) + (far lookups >> 1)` |
| `vox_pick(reach: i64) -> i64` | `int64_t(int64_t)` | native 103: the crosshair's block within `reach`, `cell + (face << 24)` or -1 | 1 + steps |
| `vox_at(x: i64, y: i64, z: i64)` | `void(int64_t x3)` | native 104: the anchor of the next `vox_spr` | 1 |
| `vox_spr(id: i64, w: i64, h: i64, flags: i64) -> i64` | `int64_t(int64_t x4)` | native 105: an upright picture in the world, hidden by nearer blocks; pixels drawn | 1 + columns + pixels `>> 4` |
| `vox_icon(id: i64, x: i64, y: i64, flags: i64)` | `void(int64_t x4)` | native 106: block `id` as an 8x8 (flag 1: 16x16) icon at screen x, y; follows `camera()` | pixels `>> 4` |
| `voice(wave: i64, vol: i64)` | `void(int64_t,int64_t)` | voice for later `tone`/`beep`: wave clamped 0..4 (since 2027-01-01 8..12: the same waves as soft tones), vol 0..15; default (0, 8) | 0 |
| `tone(f0: i64, f1: i64, ms: i64)` | `void(int64_t x3)` | queue a note sliding f0 to f1 Hz with the current voice (2.8); f clamped 20..20000, ms 1..2000; dropped if 32 already queued | 0 |
| `beep(f: i64, ms: i64)` | `void(int64_t,int64_t)` | `tone(f, f, ms)` | 0 |
| `rnd(n: i64) -> i64` | `int64_t(int64_t)` | uniform-ish in [0, n): `xorshift32() % n`; 0 if `n <= 0` | 0 |
| `seed(s: i64)` | `void(int64_t)` | `rng = uint32_t(s)`, or 0x12345678 if that is 0 | 0 |
| `frame() -> i64` | `int64_t()` | ticks since the last cold start; 1 during the first `@on_tick` | 0 |
| `save(slot: i64, v: i64)` | `void(int64_t,int64_t)` | slot 0..7 (others ignored), value clamped to int32, sets the dirty flag | 0 |
| `load(slot: i64) -> i64` | `int64_t(int64_t)` | slot value; 0 for slots outside 0..7 | 0 |
| `trace(s: u8[])` | `void(uint8_t*,int64_t)` | append one log line (2.11) | 0 |
| `tracen(v: i64)` | `void(int64_t)` | append the decimal value as one log line | 0 |
| `zmode(m: i64)` | `void(int64_t)` | depth mode `m & 15`: 1 write, 2 FRONT test, 4 BEHIND test, 8 no colour; 0 = off (default) | 0 |
| `zclear(z: i64)` | `void(int64_t)` | fill `zb` with `clamp(z, 0, 255)`, zero `zhid`; ignores the camera and the mode | 0 (px = 23040 gives 1440) |
| `zdepth(z: i64)` | `void(int64_t)` | pen depth `clamp(z, -4096, 4096)`, both slopes 0 | 0 |
| `ztent(x: i64, z: i64, kl: i64, kr: i64)` | `void(int64_t x4)` | pen depth `z` at draw column `x`, falling `kl/16` per pixel to the left and `kr/16` to the right; all four clamped -4096..4096 | 0 |
| `zsprite(data: u8[], id: i64) -> i64` | `int64_t(uint8_t*,int64_t,int64_t)` | depth map for sprite `id`, same size, hex digits are offsets (nearer), `.` is 0 with no depth write (2.6); 1 ok, 0 rejected (old map kept, one log line) | `len >> 3` |
| `zget(x: i64, y: i64) -> i64` | `int64_t(int64_t,int64_t)` | stored depth at (x-camx, y-camy); 0 off-screen | 0 |
| `zhidden() -> i64` | `int64_t()` | pixel visits of tested draws (`zm & 6`) with `z < zb`, drawn or not, since the last `zclear` or cold start; overlaps count twice; a pure query | 0 |
| `backlight(level: i64)` | `void(int64_t)` | native 40: screen backlight `clamp(level, 0, 100)` into `disp[1]` (default 100); the host shows each colour channel as `(c * L + 50) / 100`; never touches `fb`; the last value in a tick wins; kept on hot swap and trap, reset on cold start (plan_DISPLAY.md 1.1) | 0 |
| `light(level: i64)` | `void(int64_t)` | native 41: the draw light, `level < 0` = ambient (255), else `min(level, 100)`; the first call opts in (memset `lp` to 255, `disp[2] = 1`); every later framebuffer write (the 4 store sites) also stores the draw light in the hidden plane `lp`; a pixel with a light level shows at it whatever the backlight (plan_DISPLAY.md 1.2) | 0 |

**Music natives 42-47** (plan_MUSIC_KIT 2.3 and 2.4 hold the tune text, the sequencer and the lifecycle; the
sequencer itself is not a native and charges 0 units per tick):

| Native | C shape | Effect | Extra charge |
|---|---|---|---|
| `music(tune: u8[]) -> i64` | `int64_t(uint8_t*,int64_t)` | parse the text (1..4,096 bytes) and copy it into the console; 1 if this tune now plays, 0 if the text was rejected (one log line; the music plays on as it was). The same name keeps its step with the new rows; another name, or nothing playing, starts at step 0 and clears a pause | `len >> 3` (a rejected text too) |
| `music_stop()` | `void()` | stop and forget the tune and any running duck; queued notes ring out; the next `music()` starts at step 0 | 0 |
| `music_pause(on: i64)` | `void(int64_t)` | `on != 0` freezes the sequencer (no records; step, tick, arpeggio and duck counter kept); `0` resumes on the next sequencer run; nothing while no tune plays | 0 |
| `music_volume(v: i64)` | `void(int64_t)` | music loudness 0..15, default 15: every music record's volume becomes `vol * v / 15`, and a record at 0 is not queued; effects are not touched | 0 |
| `music_duck(ms: i64)` | `void(int64_t)` | the arpeggio and drums rest for `ms * 3 / 50` ticks (0..10,000 ms; under 17 ms nothing); acts only on a playing, unpaused tune | 0 |
| `music_pos() -> i64` | `int64_t()` | the step played last, 0 .. `bars * 16 - 1`, or -1 when stopped or before the first step | 0 |

Plus every `ext_math` native, registered by `ext_math::register_natives` unchanged (pure functions; for
example `sqrt sin cos tan atan atan2 exp log floor ceil abs round` on f32, the `*_f64` set, `min_i64 max_i64
clamp_i64 abs_i64`). **No other native is registered** (the 47 console natives are the 41 rows before the music table,
`backlight` and `light` of plan_DISPLAY being 40 and 41, and the six music natives of that table as 42-47): no io, string (so no f-strings), array, map, sync,
lifecycle, gc, vec/quat/mat or test asserts. That is the whole FFI surface of the sandbox.

**Shape validator.** `ember::console::debug::validate_native_shapes(std::string* why)` walks the registered
table and checks every native against the shapes `call_native_typed` supports at HEAD (`src/thin_interp.cpp`
lines 544-693): all-int arity 0..4 returning int/bool/void (arity 0..2 may also return f32/f64, arity 3 too);
slice-first `(P,I)` int/void, `(P)` int, `(P,I,I)` int/void; all-f64 arity 1..3 (3 returns f64 only);
all-f32 arity 1..3; the listed mixed I/F shapes; F->I; D->I. The headless test asserts it returns true.

### 2.6 Sprite format (pinned)

`sprite(data, id)` parses `data` as rows of characters:

- Rows end at `\n` or `\r`. Spaces and tabs anywhere are ignored, so indented raw strings work. Empty rows are
  skipped (so the raw string's leading and trailing newlines vanish).
- `0`-`9`, `a`-`f`, `A`-`F` are palette indices; `.` is transparent (stored as 255). Any other character
  rejects the sprite with a log line such as `sprite 3: bad char 'g' (use 0-9 a-f or .)`.
- Every row must have the same width (`sprite 3: row 2 has 7 px, expected 8`). Width and height 1..32.
  `id` 0..63 (`sprite: id 64 out of range 0..63`). `len > 8192` rejects. Returns 1 ok, 0 rejected (old slot
  contents untouched).
- Sprites persist across hot swaps and are cleared only by a cold start. Carts define sprites in a function
  called from both `@entry` and `@on_reload`, so edited pixel art appears without a restart.
- A sprite may carry a depth map set by `zsprite(data, id)`: the same row format and the same size as the
  sprite; `0`-`f` are offsets added to the pen depth (nearer) and `.` is offset 0 with no depth write. Rejected
  (return 0, one log line, old map kept) for a bad id, empty input, `len > 8192`, a bad char, ragged rows, more
  than 32 rows or columns, an empty sprite slot (`zsprite 3: sprite 3 is empty`) or a size that differs from
  the sprite (`zsprite 3: map is 6x3, sprite 3 is 8x8`). A successful `sprite(..., id)` clears map `id`; a
  rejected one does not. Maps persist across hot swaps and are cleared by a cold start. `spr` reads the map at
  the same flipped source cell as the art, so flips and double size apply to it.

**Canonical layout (shipped carts).** Every sprite block in `console/carts/*.ember` uses the canonical layout, and
`ide_sprite_test.cjs` gates it (plan_SPRITE_EDITOR 2.1, 6.1 item 1): `r"""` ends the opener line; one row per line, no
blank lines between rows; every row has the same indent and the same width (1 to 32 characters); rows hold only `0-9`,
lowercase `a-f` and `.`, with no spaces inside; the file has LF line endings; the closing `"""` sits on its own line
after only spaces or tabs. The device still accepts any body this section allows, and the pixel editor still opens it;
only the shipped carts are gated. A block that is not canonical is rewritten by the first stroke on it (status
`reformatted sprite <id> to one row per line`).

Example (validated):

```ember
sprite(r"""
    ..dd..
    .dccd.
    dceecd
""", 0);
spr(0, x, y, 0);
```

### 2.7 Font and text (pinned)

3x5 glyphs in a 4x6 cell, ASCII 32..126. Lowercase draws as uppercase. Bytes outside 32..126 draw as `?`.
At scale s each glyph pixel is an s x s block and the advance is `4*s`. `\n` sets x back to the
newline-return x (the last `cursor()` x) and adds `6*s` to y. `text` leaves the cursor after the last glyph,
so consecutive `text`/`num` calls continue on the line. 40 x 24 characters fit at scale 1. Validated values:
`textscale(2); textw("LAST EMBER") == 78`; `cursor(0,0); numz(42, 6) == 24`; `cursor(0,0); text("HI") == 8`.

Glyph table (copy verbatim into `console/core/console_font.inc`; original glyph set, no third-party font):

```cpp
// 3x5 glyphs for ASCII 32..126 (index = ch - 32). Row r (0 = top) is
// bits [3*(4-r)+2 .. 3*(4-r)]; within a row bit 2 = left pixel.
// Lowercase maps to uppercase. Original glyph set (no third-party font).
static const uint16_t kFont3x5[95] = {
    0x0000, 0x2482, 0x5a00, 0x5f7d, 0x3c9e, 0x52a5, 0x2aab, 0x2400,
    0x1491, 0x4494, 0x0aa8, 0x05d0, 0x0014, 0x01c0, 0x0002, 0x12a4,
    0x7b6f, 0x2c97, 0x62a7, 0x628e, 0x5bc9, 0x798e, 0x39ef, 0x7292,
    0x7bef, 0x7bce, 0x0410, 0x0414, 0x1511, 0x0e38, 0x4454, 0x6282,
    0x2be3, 0x2bed, 0x6bae, 0x3923, 0x6b6e, 0x79a7, 0x79a4, 0x396b,
    0x5bed, 0x7497, 0x126a, 0x5bad, 0x4927, 0x5fed, 0x6b6d, 0x2b6a,
    0x6ba4, 0x2b73, 0x6bad, 0x388e, 0x7492, 0x5b6f, 0x5b6a, 0x5bfd,
    0x5aad, 0x5a92, 0x72a7, 0x6926, 0x4889, 0x324b, 0x2a00, 0x0007,
    0x4400, 0x2bed, 0x6bae, 0x3923, 0x6b6e, 0x79a7, 0x79a4, 0x396b,
    0x5bed, 0x7497, 0x126a, 0x5bad, 0x4927, 0x5fed, 0x6b6d, 0x2b6a,
    0x6ba4, 0x2b73, 0x6bad, 0x388e, 0x7492, 0x5b6f, 0x5b6a, 0x5bfd,
    0x5aad, 0x5a92, 0x72a7, 0x3593, 0x2492, 0x64d6, 0x09c8,
};
```

Glyph draw: for row r in 0..4 and column c in 0..2, if `(g >> (3*(4-r) + (2-c))) & 1` fill an s x s block
at `(x + c*s, y + r*s)` in the pen colour.

### 2.8 Audio event record and queue protocol (pinned)

Record = 5 x `int32_t`, in this order: `[0] wave` (0 square, 1 pulse 25%, 2 triangle, 3 saw, 4 noise),
`[1] f0_hz` (20..20000), `[2] f1_hz` (20..20000), `[3] ms` (1..2000), `[4] vol` (0..15).
The queue holds at most 40 records: the cart's first (at most 32; `tone`/`beep` drop the 33rd as before), then the
music sequencer's (at most 6 per tick, in 8 reserved slots). It is **cleared at the start of every `ec_tick`,
`ec_load` and `ec_reset`**, filled by `tone`/`beep` during that call and, in a tick, by the sequencer after
`@on_tick`, and drained by JS right after the call:
`p = M._ec_audio_ptr(); n = M._ec_audio_count();` record i field k = `M.HEAP32[(p >> 2) + i*5 + k]`.
`ec_audio_music()` returns the index of the first music record: records `[ec_audio_music(), ec_audio_count())` are
music, the rest are the cart's; in a load or reset window it equals `ec_audio_count()`. The read recipe is
unchanged. JS copies the records out (`.slice()`) before the next call.

### 2.9 RNG (pinned)

xorshift32: `x ^= x << 13; x ^= x >> 17; x ^= x << 5;` on `uint32_t rng`; `rnd(n) = (int64_t)(x % (uint64_t)n)`.
At every cold start (2.13) `rng = host_seed`, or 0x12345678 if that is 0. `host_seed` is set with
`ec_set_seed(int)` and defaults to 0xC0FFEE. Hot swaps keep the RNG state. Tests always use 0xC0FFEE. The
page calls `ec_set_seed(((Math.random() * 0x7fffffff) | 0) | 1)` before **every** cold start (boot, Reset,
cart switch, keep-state off), so each run deals different hazards.

### 2.10 Saves and hi-score persistence (pinned)

64 x int32 slots at `ec_saves()` (stable address; JS reads and writes them through `M.HEAP32[(p >> 2) + slot]`).
`save()` clamps to int32 and sets a dirty flag; `ec_saves_dirty()` returns 1 once after any `save()`, then 0.
Cold starts do **not** clear the slots. Convention for carts: **slot 0 = best score**, read in `@entry` with
`load(0)`, written with `save(0, best)` when beaten.
Page side: localStorage key `ember-pocket:v1:saves:<cartId>` holds a JSON array of up to `ec_save_count()` integers (64; plan_CART2_LIFESIM 2.3; the page never shrinks it). The page
writes them into the slots **before** the cart's first cold load and before every cart switch, and
persists them whenever `ec_saves_dirty()` returns 1 (checked after every tick, load and reset). Storage
is wrapped in try/catch with an in-memory fallback; without storage the best score lasts for the session.

**Per address.** localStorage belongs to one origin (scheme, host and port). So `http://localhost:8766`,
`http://localhost:8767`, `http://127.0.0.1:8766`, the deployed site, each preview link and the artifact each keep
their own saves. The page writes slots into the module only before a cold start: boot, cart switch, reboot, and the
4.B.14 restart (`writeSaves`, then `ec_reset`). Moving saves between addresses is the save file's job (4.B.14).
User report 2026-12-08: a HOMEFIRE house "lost" after the page moved to a new port; most likely still at the old address.

### 2.11 Log (trace)

`trace`/`tracen` append `line\n` to an 8 KiB buffer (lines truncated to 200 bytes; tabs and CR become spaces).
When the buffer is full, `[log full]\n` is appended once and later lines are dropped until `ec_log_clear()`.
Sprite parse errors also go here. JS reads `M.UTF8ToString(M._ec_log_ptr(), M._ec_log_len())` after each
tick/load/reset and then calls `M._ec_log_clear()`.

### 2.12 Timing, limits and traps (pinned)

- The host calls `ec_tick` at a fixed 60 Hz (4.B.7). One `ec_tick` = latch input, clear the audio queue,
  `frame++`, then one call of `@on_tick` with a fresh budget of the tick budget, then the music sequencer step.
  The sequencer charges 0 units; `music()` charges `len >> 3`; a tick that traps runs no sequencer step.
- Each host call creates the interpreter context as `examples/ember_wasm.cpp` does: `budget_remaining`
  = the budget for that call, `max_call_depth` = 256, `last_trap = None`, `catch_depth = 0`,
  `has_checkpoint = false`, and runs `interpret_thin_i64_safe(fn, dispatch, ctx, &ectx, nullptr, 0, &trapped)`.
  No GC attach (the console registers no gc natives and lowers with `use_gc_env = false`).
- Units used = budget - `budget_remaining` after the call (`ec_stat(1)` for ticks, `ec_stat(13)` for setup).
- **On a trap:** status becomes TRAPPED; a `trap` diagnostic record is appended (2.14) with the trapping
  line/col from `interp_last_trap_loc()` (2.17) and message `<phase>: <trap_reason_str>[: <last_error>]`
  where phase is `@entry`, `@on_reload` or `@on_tick`. When `last_error` already starts with
  `trap_reason_str`, the message is `<phase>: <last_error>` (no doubled reason), e.g.
  `@on_tick: budget exceeded` or `@on_tick: budget exceeded (work charged by native 'cls')`. The framebuffer keeps whatever was drawn.
  `ec_tick` then returns 1 without running anything, until one of:
  - `ec_resume()` (allowed when the trap came from `@on_tick` or `@on_reload`; refused after an `@entry` trap),
  - a successful `ec_load` (FRESH or PRESERVED; clears the trap),
  - `ec_reset()`.
- An `@entry` declared to return an integer or bool that returns `<= 0` "declines to start": status IDLE,
  trap phase 0 (`ec_stat(12) == 0`), one **non-blocking** record
  `warn\t<entry line>\t<entry col>\t@entry returned <v>: the program declined to start` (kind `warn`, so the
  editor never shows it as a compile error; line/col = the entry's `FuncDecl.loc`, see 2.14), and `ec_load`
  returns -2. A `void @entry` never declines.

### 2.13 Lifecycle and hot reload (pinned)

Annotations (resolved with `get_annotated_functions`; each checked with `host_signature_ok(fd, HostThunk::Void)`;
`@on_reload` is not checked by sema, so the core checks it):

- `@entry` (optional): runs once per **cold start**.
- `@on_reload` (optional): runs after every **hot swap**, never on a cold start.
- `@on_tick` (optional but expected): runs every frame. If absent the load succeeds with a
  `warn\t0\t0\tno @on_tick function: nothing runs each frame` record and status IDLE (an `@entry` can still
  draw a still picture).
- More than one function with the same annotation is a compile error at the **second** function's
  `FuncDecl.loc` (2.14: the body's `{`): `load\t<line>\t<col>\tmore than one @on_tick function`.

`ec_load(len, flags)` algorithm (`flags` bit 0 = FORCE_COLD):

```
diag.clear(); audio.clear(); kept = added = reset = 0
nm = compile(src)                     // 2.14 records on failure
if !nm: return -1                     // the old program, its state and status are untouched
cold = (flags & 1) || no current module || the current module's @entry trapped or declined
if !cold: migrate(old, nm)            // below; may append `reset` records
install nm as the current module (the old one is destroyed after migration)
build_id++; trap cleared; status = RUNNING if nm has @on_tick else IDLE; max_tick_units = 0
if cold:
    reset_device(host_seed)           // fb = 0, pen 7, camera 0, cursor 0, textscale 1, palmap identity,
                                      // all sprites empty, btn_now = btn_prev = 0, voice (0,8), frame = 0,
                                      // rng = seed, depth cleared (zm 0, pen depth 0, zb 0, zhid 0, no depth
                                      // maps), disp = {1, 100, 0, ...}, light plane off (lp all 255, draw light 255),
                                      // music state (below). Saves untouched.
    if @entry: call it with the setup budget
        trap      -> status TRAPPED, trap phase 1 (@entry); return -2
        declined  -> status IDLE, trap phase 0, the `warn` record of 2.12; return -2
    return 0                          // FRESH
else:                                 // device state (fb, sprites, pen, camera, cursor, palmap, rng, frame and all
                                      // depth state: mode, pen depth, buffer, counter, maps; the display block: backlight, plane on, plane bytes and draw
                                      // light) is kept, and it is also kept after a trap
    if @on_reload: call it with the setup budget
        trap      -> status TRAPPED, trap phase 2 (@on_reload); return -2   (ec_resume allowed)
    return 1                          // PRESERVED
```

`migrate(old, new)`: for each `GlobalDecl g` of `new.prog.globals`, in order:

1. If `g.is_const`: skip (not counted). The new initializer value always wins for consts.
2. `key = g.ns.empty() ? g.name : g.ns + "::" + g.name` (always the qualified key in `gb.offsets/sizes/types`).
3. If `key` is absent in the old module, **or was a `const` in the old module**: `added++` (keeps its new
   initializer value; a const's bytes are never copied into a mutable global).
4. Else copy `size` bytes from the old store to the new store (bounds-checked against both stores) **iff all**
   of these hold, and then `kept++`:
   - `old_type->to_string() == new_type->to_string()`;
   - the sizes are equal;
   - `plain(old_type)` and `plain(new_type)`;
   - **leaf identity, looking through fixed arrays:** peel the fixed-array levels from both types in
     lockstep (`while (ni->array_len > 0 && ni->elem && oi->array_len > 0 && oi->elem)`), requiring equal
     `array_len` at every level and the same depth on both sides. Then require the two leaves to agree on
     `prim`, `enum_name` and `struct_name`. `to_string()` prints only a typed enum's or struct's **name**, so
     without this a same-name `struct S` to `enum S` swap (or back), or a change of an enum's backing type
     (`enum E : i32` to `enum E : u32`), would copy old bytes into the new meaning.
   - **struct layout:** if **either** leaf has a non-empty `struct_name`, require equal **plain layout
     fingerprints** of the two innermost struct types. `plain_fingerprint` (`console/core/console_runtime.cpp`) is a bottom-up Merkle hash,
     memoized per struct name for the whole `migrate()` call, so a swap stays linear in the struct table even
     with thousands of distinct roots. Per field, in declaration order, it mixes the length-prefixed field
     name, the offset, every fixed-array length, the prim, the length-prefixed enum name and the nested
     struct's own fingerprint. It covers everything `struct_layout_fingerprint` (`src/sema.cpp`) covers for
     plain types, so a same-size field reorder, a retype (including `i64` to a typed enum, or one typed enum
     to another) or a renamed field changes it.

   Otherwise `reset++` and, for the first 32 resets only, append `reset\t<line>\t<col>\t<key>` (later resets
   are counted in `reset`/`ec_stat(9)` but get no record; the page shows `and <n> more`), where line/col is the **`global` keyword of
   the declaration**, not `g.loc`. (`GlobalDecl.loc` is the terminating `;`, which for a multi-line
   initializer such as LAST EMBER's `hz: Haz[8] = [ ... ];` is on the closing `];` line.) Find it in the
   source the core compiled: convert `g.loc` to a byte offset, then take the **last** match before that
   offset of the keyword `global` (preceded by start-of-text or a non-identifier byte), one or more
   whitespace bytes (space, tab, CR, LF), then `g.name` (the unqualified name) followed by a non-identifier
   byte; report the match's 1-based line and byte column. If there is no match, use `g.loc`. The backward
   scan stops at the end of the previous global declaration, so each lookup costs only that declaration's
   length (no quadratic hot swap).

Why the peel matters: `Haz[8]` has the type string `Haz[8]` and a size that does not change when two `i64`
fields of `Haz` swap places; without the peeled fingerprint the old bytes would be copied into the new layout
and every value would land in the wrong field.

`plain(t)`: false if null, slice, lambda, fn handle, cross-module handle, or a non-empty `struct_name` with
`prim != Void` (an opaque handle); fixed array: peel with the same loop and test the innermost type; by-value
struct (`prim == Void`, non-empty `struct_name`): every field plain (via the layout table, memoized per
struct name for the whole `migrate()` call; no depth cut-off, since the pre-sema guard already caps struct
nesting at 256, and a defensive depth-512 check answers false without caching); everything else (integers,
bool, floats, enums) true.

`ec_reset()`: restart the current module from scratch **without recompiling**: copy the module's initial
globals image (a copy of the store taken right after `eval_global_initializers`, before any migration) back
into the store, then the cold-start branch above. Returns 0, -2, or 2 if there is no module (with a
`load\t0\t0\tnothing to reset` record).

**Music (plan_MUSIC_KIT 2.4 holds the full table).** Music state resets with the device on a cold start (stopped,
unpaused, volume 15, no duck, the bad-text ring empty). A hot swap keeps it, empties the bad-text ring and applies
the ghost rule before `@on_reload`: a source that no longer holds the playing tune's `tune <name>` stops the music
(unpaused, duck cleared, volume kept), as `music_stop()`. `music_duck` acts only on a playing, unpaused tune. A failed
compile leaves it untouched.

**What a creator sees** (put in the docs): a hot swap keeps the current values of all non-const globals.
Function bodies, `const` values and sprite art (via `@on_reload`) change immediately. A changed initializer
(`global speed: i64 = 384` to `400`) takes effect only after Reset. Changing a global's type, size or
struct layout resets just that global; this includes adding, removing, reordering or retyping a field of a
struct used in a fixed array (editing `struct Haz` resets `hz: Haz[8]`), changing an enum's backing type, and
turning a struct into an enum of the same name (or back). Keep state you want kept in plain
values and fixed arrays (`T[N]`), never slices.

### 2.14 Diagnostics (pinned; produced by the core, parsed by `editor.js` and the tests)

UTF-8 text, one record per line: `<kind>\t<line>\t<col>\t<message>\n`

| kind | Meaning | Blocks the load? |
|---|---|---|
| `lex` | tokenizer error (`LexResult.err_line/err_col/error`) | yes |
| `parse` | each `ParseResult.errors[i]`; if the list is empty, `err_line/err_col/error` | yes |
| `sema` | each `SemaResult.errors[i]` (line, col, msg) | yes |
| `load` | host-level problems: annotations, `@on_reload` signature, `link` declarations, coroutines (`yield`), source/globals size, layout errors, no functions | yes |
| `lower` | `lower_function` returned no blocks: at `fn.loc`, message `cannot lower <fn>: <non_serializable_reason>` | yes |
| `internal` | a `std::exception` escaped the pipeline (`compile error: <what>`) or anything else (`internal compiler error`) | yes |
| `warn` | each `SemaResult.warnings[i]`, the missing-`@on_tick` notice (2.13) and the declined-`@entry` notice (2.12) | no |
| `reset` | one per global reset by a hot swap (message = qualified name), at most 32; `ec_stat(9)` has the full count | no |
| `trap` | a runtime trap (2.12) | n/a |

- `line`/`col` are 1-based; `col` counts **bytes** of the UTF-8 source line; `0` means unknown.
- **Where function-level records point:** records about a whole function (sema's
  `cannot be called by the host`, duplicate annotations, the `@on_reload` signature, coroutines, `lower`, the
  declined `@entry`) use `FuncDecl.loc`, which the parser sets to the body's opening `{` (`src/parser.cpp`
  `parse_func`). In normal formatting that is on the `fn` line; the column is the `{`'s. Fixtures put the `{`
  on the `fn` line. `reset` records point at the `global` keyword (2.13).
- Tabs, CR and LF inside a message become spaces.
- After 50 error records, one more record `load\t0\t0\t(<n> more errors)` and the rest are dropped.
- `ec_diag_*` holds the records of the last `ec_load`/`ec_reset` plus a `trap` record appended by a later
  trap. `ec_resume()` removes `trap` records. A load is failed iff any blocking record is present.
- Specific `load` messages: `link is not available in the console` (non-empty `prog.links`, at the first
  link's loc), `no functions in the cart` (1,1), `source too large (<n> bytes, max 1048576)` (0,0),
  `globals too large (<n> bytes, max 1048576)` (0,0).
- **Host-call signatures.** Sema already rejects a bad `@entry`/`@on_tick` signature as
  `sema\t<l>\t<c>\t@<ann> function '<name>' cannot be called by the host: <why>` (`src/sema.cpp`, the TS6
  loop). Sema does not check `@on_reload`, so the core checks it with
  `host_signature_ok(fd, HostThunk::Void, &why)` and emits the **same message shape**:
  `load\t<l>\t<c>\t@on_reload function '<name>' cannot be called by the host: <why>` at `FuncDecl.loc`.
  (`<why>` is the text `host_signature_ok` produces, e.g.
  `takes 1 parameter(s), expected 0 (a host-called function must be fn() -> void|int|bool)`.) One regex,
  `cannot be called by the host`, therefore matches all three annotations (4.B.8).
- **Coroutines.** After sema succeeds, the core rejects every `FuncDecl` in `prog.funcs` (lambda bodies
  included) with `is_coroutine` set (sema sets it on any function containing `yield`) as
  `load\t<l>\t<c>\tyield/coroutines are not available on the console (fn '<name>')` at `FuncDecl.loc`. The
  console registers no coroutine natives, so without this check such a cart compiles and then traps at run
  time with `native '__ember_coro_yield' not bound`. (A yielding `@on_tick` or `@entry` is already rejected by
  sema as `it is a coroutine body`, so the pipeline never reaches this check for it.)
- `import` lines are not resolved by the core (no `resolve_imports`); the parser reports them as a `parse` error. Once multi-file carts land, the page resolves imports before `ec_load` (`web/console/cart_bundle.js`) and the core still sees one source.

JS parsing (pinned, used by `editor.js`, `app.js` and `console_abi_test.cjs`):

```js
function parseDiag(text) {
  const out = [];
  for (const row of text.split('\n')) {
    if (!row) continue;
    const a = row.split('\t');
    out.push({ kind: a[0], line: (+a[1]) || 0, col: (+a[2]) || 0, msg: a.slice(3).join(' ') });
  }
  return out;
}
const ERROR_KINDS = new Set(['lex', 'parse', 'sema', 'load', 'lower', 'internal']);
```

Routing in the page (pinned): a record is a **compile error** (gutter dot, bubble, error count) iff its kind is
in `ERROR_KINDS`. `warn` records go to the Log panel only (with a "line N" link when line > 0), never to the
gutter or the error count. `reset` records feed the PRESERVED status line (4.B.9). `trap` records drive the
trap marker and overlay.

### 2.15 C ABI (pinned): `console/core/console_abi.cpp`, declared in `console/core/ember_console.hpp`

Every export is `extern "C"`, takes and returns only `int` (i32) or pointers (never `int64_t`, which would
be a BigInt in JS), and is marked `EMSCRIPTEN_KEEPALIVE` under `__EMSCRIPTEN__` through
`#define EC_API extern "C" EMSCRIPTEN_KEEPALIVE` (plain `extern "C"` natively). The same file compiles
natively, so the native test drives the exact ABI. **All memory is owned by the core; JS never allocates or
frees.** JS calls every export directly as `M._ec_name(...)` (no ccall/cwrap).

| Export | C signature | Meaning / JS use |
|---|---|---|
| `ec_abi_version` | `int(void)` | returns `1` |
| `ec_width`, `ec_height` | `int(void)` | `160`, `144` (JS reads them; never hard-codes) |
| `ec_palette_rgba` | `const uint8_t*(void)` | 64 bytes `{r,g,b,255}` x 16: `M.HEAPU8.slice(p, p + 64)` |
| `ec_framebuffer` | `const uint8_t*(void)` | 23,040 bytes (2.3) |
| `ec_src_buffer` | `char*(int len)` | core-owned writable buffer with room for `len` bytes, valid until the next `ec_src_buffer` call; returns 0 if `len < 0` or `len > 1048576`, and is **never null for `0 <= len <= 1048576`** (the backing store always holds at least 1 byte, e.g. `std::vector<char>` resized to `max(len, 1)`, so an emptied editor still loads and gets `no functions in the cart`). JS: `M.HEAPU8.set(utf8Bytes, p)` |
| `ec_load` | `int(int len, int flags)` | compile the first `len` bytes of that buffer. `flags` bit 0 = FORCE_COLD. Returns `0` FRESH, `1` PRESERVED, `-1` COMPILE_ERROR (old program untouched), `-2` SETUP_TRAP or declined. `len` greater than the buffer gives -1 with `load\t0\t0\tbad source length` |
| `ec_tick` | `int(int buttons)` | one frame (2.12): `0` OK, `1` TRAPPED, `2` IDLE (no module, no `@on_tick`, or declined) |
| `ec_tick_ex` | `int(int buttons, int lx, int ly, int rx, int ry)` | `ec_tick` with bits 0..13 and the two sticks; the same return values |
| `ec_resume` | `int(void)` | clear a tick or `@on_reload` trap and its `trap` records; returns the new status (`ec_stat(4)`) |
| `ec_reset` | `int(void)` | cold restart of the current module (2.13); returns 0 / -2 / 2 |
| `ec_set_seed` | `void(int seed)` | host seed for the next cold start (2.9) |
| `ec_set_limits` | `void(int tick_budget, int setup_budget, int max_depth)` | a value `<= 0` keeps the current one; depth clamped to 1..1024 |
| `ec_diag_ptr`, `ec_diag_len` | `const char*(void)`, `int(void)` | `M.UTF8ToString(p, len)`, records per 2.14 |
| `ec_log_ptr`, `ec_log_len`, `ec_log_clear` | `const char*(void)`, `int(void)`, `void(void)` | 2.11 |
| `ec_audio_ptr`, `ec_audio_count` | `const int32_t*(void)`, `int(void)` | 2.8 |
| `ec_audio_music` | `int(void)` | index of the first music record in the audio window (2.8) |
| `ec_saves`, `ec_saves_dirty` | `int32_t*(void)`, `int(void)` | 2.10 |
| `ec_stat` | `int(int which)` | see below; unknown `which` returns 0 |
| `ec_cart_count` | `int(void)` | number of embedded carts (2.16) |
| `ec_cart_name_ptr`, `ec_cart_name_len` | `const char*(int i)`, `int(int i)` | cart id, e.g. `last_ember` (out of range: empty string, length 0) |
| `ec_cart_src_ptr`, `ec_cart_src_len` | `const char*(int i)`, `int(int i)` | the cart's source bytes |
| `ec_display` | `const uint8_t*(void)` | a 16-byte block owned by the core, stable for the module's life: [0] layout 1, [1] backlight 0..100, [2] light plane on (0/1), [3..15] 0. Added after ABI 1 (`ec_abi_version` stays 1); the page feature-detects it. No `ec_stat` selector |
| `ec_light_plane` | `const uint8_t*(void)` | the light plane `lp`: 23,040 bytes, 0..100 or 255 = ambient; read only while `ec_display()[2] == 1` |

`ec_stat(which)`:

| which | Value |
|---|---|
| 0 | frame counter (ticks since the last cold start) `& 0x7fffffff` |
| 1 | units used by the last `@on_tick` |
| 2 | max units used by any `@on_tick` since the last load or reset |
| 3 | framebuffer FNV-1a `& 0x7fffffff` |
| 4 | status: 0 RUNNING, 1 TRAPPED, 2 IDLE |
| 5 | current tick budget (saturated to int) |
| 6 | result code of the last `ec_load` / `ec_reset` |
| 7 | globals kept by the last PRESERVED load (0 otherwise) |
| 8 | globals added by it |
| 9 | globals reset by it |
| 10 | build id (count of successful loads, including resets) |
| 11 | line of the current trap (0 if none or unknown) |
| 12 | phase of the current trap: 0 none, 1 `@entry`, 2 `@on_reload`, 3 `@on_tick` |
| 13 | units used by the last `@entry` / `@on_reload` call |
| 14 | compiled code ops of the installed module: ThinIR instructions plus one terminator per block, over every function (comments, whitespace and names never count) |
| 15 | string literal bytes the installed module keeps (sprite, tune and text literals; raw-string indentation included) |
| 16 | the backend of the current module: 0 interpreter, 1 JIT x86-64, 2 JIT AArch64 (plan_CONSOLE_JIT 4.8) |
| 17 | the block world's hash (plan_BLOCK_GAME 1.10): FNV-1a over its three sizes and every cell, `& 0x7fffffff`; 0 when the cart has no world. The tests and `console_run` (`vox world=`) compare it across platforms |

14 and 15 are read from the installed module: 0 before any load; a cold load, a hot swap and an `@entry` trap or decline (rc -2) report the new module; a failed load (rc -1, including `source too large`) and `ec_reset` leave them unchanged. An unknown selector (16 and up) is 0.

Every name above, prefixed with `_`, goes into `-sEXPORTED_FUNCTIONS`. Runtime methods exported:
`HEAPU8,HEAP32,UTF8ToString`.

**JS calling pattern (pinned; `app.js` and `console_abi_test.cjs` do exactly this):**

```js
const M = await createEmberConsole();               // ember_console.js; createEmberConsoleJS for the fallback
const enc = new TextEncoder();
function load(src, flags) {                          // flags: 0 keep state if possible, 1 FORCE_COLD
  const bytes = enc.encode(src);
  const p = M._ec_src_buffer(bytes.length);
  if (!p) return { rc: -1, diag: parseDiag('load\t0\t0\tsource too large\n') };
  M.HEAPU8.set(bytes, p);                            // always the current M.HEAPU8
  const rc = M._ec_load(bytes.length, flags);
  return { rc, diag: parseDiag(M.UTF8ToString(M._ec_diag_ptr(), M._ec_diag_len())) };
}
function framebuffer() { const p = M._ec_framebuffer(); return M.HEAPU8.subarray(p, p + 160 * 144); }
function audio() { const p = M._ec_audio_ptr() >> 2, n = M._ec_audio_count(); return M.HEAP32.slice(p, p + n * 5); }
function cartSource(i) { return M.UTF8ToString(M._ec_cart_src_ptr(i), M._ec_cart_src_len(i)); }
```

Never cache a `HEAPU8`/`HEAP32` view or a subarray across calls into the module.

**Abort.** A wasm `RuntimeError`, an `Aborted(...)` or a JS `RangeError` (browser stack exhaustion) is not a
C++ exception and leaves the instance unusable. App-side recovery is pinned in 4.B.10.

### 2.16 Carts (pinned)

Embedded at build time, in this order (explicit list, not a glob):

| index | id (file stem) | file | page title |
|---|---|---|---|
| 0 | `last_ember` | `console/carts/last_ember.ember` | LAST EMBER (default cart) |
| 1 | `hello` | `console/carts/hello.ember` | HELLO |

The page derives the title from the id: uppercase, `_` to space. The page never fetches cart files; it reads
them with `ec_cart_src_*`. `console/core/console_carts.hpp` (A) declares:

```cpp
#pragma once
namespace ember::console {
struct EmbeddedCart { const char* name; const char* src; int len; };
extern const EmbeddedCart kEmbeddedCarts[];
extern const int kEmbeddedCartCount;
}
```

The generated TU (3.A, `console/embed_carts.cmake`) emits byte arrays (not string literals: MSVC caps string
literal tokens around 16 KB), each followed by a terminating `0x00` that is not counted in `len`.

### 2.17 Interpreter change (pinned; group A; trap source location only)

`src/thin_interp.hpp`:

1. In `struct InterpTrap`, after `std::string detail;` add
   `Loc loc{0, 0};   // source line/col of the trapping instruction (0 = unknown)`.
2. Before the closing `} // namespace ember` add:
   ```cpp
   // The source location (1-based line/col; 0/0 = unknown) of the instruction that raised the last trap
   // caught by a top-level entry point on this thread. Valid right after an entry point reported a trap.
   Loc interp_last_trap_loc();
   ```

`src/thin_interp.cpp`:

1. After `thread_local LiteralArena* t_lit_arena = nullptr;` add `thread_local Loc t_interp_trap_loc{0, 0};`.
2. In `interpret_thin_impl`, immediately before the main `while (true) {` block walk, add
   `const ThinInstr* cur_instr = nullptr;  // for the trap's source location` and `try {`.
   Right after `const ThinInstr& in = blk.instrs[ii];` add `cur_instr = &in;`.
   After the closing brace of that `while (true)` loop (before the `// unreachable` comment) add:
   ```cpp
   } catch (InterpTrap& t) {
       // The innermost frame stamps the location; outer frames rethrow it unchanged.
       if (t.loc.line == 0 && cur_instr) t.loc = cur_instr->loc;
       throw;
   }
   ```
3. In `run_top_level`: in `catch (const InterpTrap& t)` add `t_interp_trap_loc = t.loc;` after
   `record_interp_trap(ectx, t);`; in `catch (const std::exception& e)` add `t_interp_trap_loc = Loc{0, 0};`.
4. At file end, inside `namespace ember` (outside any anonymous namespace):
   `Loc interp_last_trap_loc() { return t_interp_trap_loc; }`

Do **not** apply `SCRATCH_R/thin_interp.patch` as a whole: it also adds native arities 5 and 6 and rewrites
the include line. Only the hunks above. A trap raised by a function-entry check (before any instruction
of the callee) is stamped by the caller frame with the call instruction's line. In-language `try`/`catch`
is unaffected.

`tests/thin_interp_test.cpp` gains two cases using that file's existing compile helpers: a bounds trap on a
known line reports `interp_last_trap_loc().line` equal to that line; the same trap two script calls deep
reports the callee's line.

### 2.18 Game contract (pinned between C's carts and A's tests)

LAST EMBER (`console/carts/last_ember.ember`) must keep:

- `global g_mode: i64` with **0 = TITLE, 1 = PLAY, 2 = OVER** (pause is a separate flag, not a mode);
  `global g_score: i64` (current run); `global g_hi: i64` (best).
- TITLE to PLAY on `btnp(A)` or `btnp(START)`.
- OVER to PLAY on `btnp(A)` or `btnp(START)` once the OVER screen has been up for at least 40 ticks.
  **OVER stays OVER until then:** no timeout or attract mode that returns to TITLE (or anywhere else) from
  OVER. (The `std` check "after tick 2399, `g_mode == 2`" comes at least 337 ticks after the idle death.)
- **Idle death invariant:** in PLAY, **unpaused**, with no buttons held, the player is snuffed out (mode 2)
  within 600 ticks, from any reachable state. No invincibility, autoplay or idle protection. (While paused
  nothing advances, so the invariant does not apply; START is the only pause control, and the `std` script
  presses START only on the title screen.)
- On reaching OVER with `g_score > g_hi`: `g_hi = g_score; save(0, g_hi)`. `@entry` sets `g_hi = load(0)`.
- `@entry` returns `1`; `@on_reload` re-runs the sprite definitions; integer-only state (no f32/f64); no
  slices in mutable globals; zero error records when compiled (`warn` records are printed by the tests and
  cleaned up at integration, because `proto_native` does not show warnings to C).
- Peak `@on_tick` cost under the `std` input script (2.20) at most 400,000 units in `proto_native` during
  the parallel phase and at most 500,000 units in the final core (the headless test enforces 500,000).

LAST EMBER also has music (G1; plan_MUSIC_KIT 11.3): a title tune and a play tune, silence in game over, and the music
pauses with the game's own pause (START). It never changes what the game draws, saves or sounds: `golden.txt` and the
cart's own audio records are as without it. The cart never reads `music()` or `music_pos()`.

HELLO (`console/carts/hello.ember`): at most 60 lines; `@entry`, `@on_tick` **and `@on_reload`**; defines
its sprite in `fn load_sprites()`, called from **both** `@entry` and `@on_reload`, so editing
its pixel art hot-updates as its header promises (2.6); uses `sprite`, `spr`, `text`, `btn`, `btnp`, `tone` or
`beep`, `rnd` and `pal`; zero error records; under the `hello` input script it runs 120 ticks with no trap and
leaves at least 2 distinct palette indices on screen.

### 2.19 `console_run` CLI (pinned; native tool built by A, used by the integrator and by C after integration)

```
console_run <cart.ember> [--ticks N] [--seed S] [--input std|hello|none|"t:mask,t:mask,..."]
            [--dump "t,t,..." --out DIR] [--swap FILE@TICK] [--quiet]
```

Defaults: `--ticks 3600 --seed 12648430 --input none`. Input entries `t:mask` set the mask from tick `t`
(1-based, inclusive) until the next entry. Output lines:

```
load rc=<rc> build=<id> entry_units=<u>
<diag records, verbatim>
LOG t<tick> <trace line>                     (omitted with --quiet)
SWAP t<tick> rc=<rc> kept=<k> added=<a> reset=<r>
TRAP t<tick> <trap record>
dump t=<tick> fnv=<8 hex>                    (writes DIR/frame_<tick>.ppm: palette applied, 3x nearest)
ticks=<n> max_units=<m> avg_units=<a> audio=<total events> saves0=<v> fnv=<8 hex>
```

Exit code 0 ok, 70 trap, 2 compile error or bad usage. PPM frames convert for viewing with
`sips -s format png frame_600.ppm --out frame_600.png`.

### 2.20 Scripted inputs (pinned; identical in `console_headless_test`, `console_run` and `console_abi_test.cjs`)

`std` (3,600 ticks), as `t:mask` changes (an entry may also be `t:mask:lx:ly:rx:ry`, mask bits 0..13 and axes -127..127; plan_CONSOLE_STICKS 7):

- `30:64, 31:0` (START tap: TITLE to PLAY);
- for t = 100, 150, ..., 1450: `t:16, (t+12):0` (A held 12 ticks every 50);
- nothing from 1462 to 2399 (the idle tail: forces a game over by construction);
- `2400:16, 2412:0` (RELIGHT);
- for t = 2450, 2500, ..., 3550: `t:16, (t+12):0`.

Checks tied to it: after tick 40, `g_mode == 1`; after tick 2399, `g_mode == 2`; after tick 2420,
`g_mode == 1`; at the end, save slot 0 `> 0`.

`hello` (120 ticks): `10:2, 40:0, 50:16, 51:0, 60:32, 61:0`.

### 2.21 Golden file (pinned format; content written only at integration)

`console/tests/golden.txt`:

```
# Written by console_headless_test --write-golden at integration. Do not hand-edit.
last_ember seed=12648430 input=std tick=600 fnv=xxxxxxxx
last_ember seed=12648430 input=std tick=1800 fnv=xxxxxxxx
last_ember seed=12648430 input=std tick=3600 fnv=xxxxxxxx
hello seed=12648430 input=hello tick=120 fnv=xxxxxxxx
```

**As built (since integration).** The golden file is required. With it absent, `console_headless_test` prints
`golden absent (<path>): run --write-golden to create it` and exits 1, and `console_abi_test.cjs` fails the same
way; neither test falls back to a determinism-only run. Any mismatch fails and prints the new values. Native and
node runs compare against the same file, which proves native == WASM.

- The test prints `carts: live` (or `carts: live (homefire: info until golden)` before the golden had a
  `homefire` line). The embedded live carts (`ec_cart_src_*`) always gate; HOMEFIRE gates once the golden has a
  `homefire` line or `--write-golden` is given (CART2 2.7).
- `--golden PATH` (both tests; default `<REPO>/console/tests/golden.txt`) selects the file that is read, or
  written by `--write-golden`. `--write-golden` never compares; it writes the file only if every gated
  section passed, and exits non-zero otherwise.

**Wave 1 only (removed at integration).** While the golden file was absent, the tests ran in a `frozen` cart
mode: they gated on verbatim copies of the prototype carts (`console/tests/fixtures/proto_last_ember.ember` and
`proto_hello.ember`) and ran the live carts for information only, printing `LIVE (info): <check>: <detail>`.
Group A never created `console/tests/golden.txt`; integration wrote it (section 6 step 3), deleted the frozen
copies and the frozen mode with them, so **the final tests compile and run the shipped game source**.

---

## 3. Files and ownership

Three groups work **in parallel on disjoint files**. A file not listed for a group is read-only to it.
The cart files are seeded by **C's first action** (4.C.1: an idempotent copy of the two prototype carts);
A never creates them and, if they are absent when it first builds, waits and retries (4.A.1).
After seeding, **C edits only a private work copy outside the repo** and publishes to `console/carts/` only
after a green 4.C.6 run, with an atomic `mv` (4.C.4). So the cart files A embeds are always complete and green,
and A's gating tests use frozen fixtures anyway until integration (2.21 cart mode).
Integration (3.D, section 6) is owned by no group and runs after all three finish.

### 3.A Group A "host" (C++ core, Emscripten wrapper, CMake, tests, build script)

| File | Notes |
|---|---|
| `src/thin_interp.hpp`, `src/thin_interp.cpp` | 2.17 only |
| `tests/thin_interp_test.cpp` | 2.17 test cases |
| `console/core/ember_console.hpp` | constants (2.1), `EC_API` macro, the ABI declarations (2.15), `namespace ember::console::debug` |
| `console/core/console_internal.hpp` | state shared by the device and runtime TUs |
| `console/core/console_carts.hpp` | 2.16 |
| `console/core/console_font.inc` | 2.7, verbatim |
| `console/core/console_device.cpp` | framebuffer, palette, pen/camera/cursor/palmap, sprites, font, input latch, audio queue, RNG, saves, log, the depth buffer, the display block and light plane, the 47 natives with `reg()`, budget charging, shape validator |
| `console/core/console_runtime.cpp` | compile pipeline, module, migration, lifecycle, tick, diagnostics, initial globals image, reset |
| `console/core/console_abi.cpp` | the `ec_*` exports |
| `console/embed_carts.cmake` | generates the carts TU |
| `console/tools/console_run.cpp` | 2.19 (native only) |
| `console/tests/console_headless_test.cpp` | 5.1 |
| `console/tests/console_abi_test.cjs` | 5.3 |
| `console/tests/fixtures/*.ember` | 5.1 fixtures, including the frozen cart copies `proto_last_ember.ember` and `proto_hello.ember` (2.21; verbatim copies of the `SCRATCH_E` carts) |
| `console/tests/golden.txt` | A owns the code that writes it; A **never creates the file** in the repo; the content is written at integration (6) |
| `CMakeLists.txt` | **only group A edits it** (4.A.2) |
| `tools/build_console_web.sh` | 4.A.3 |
| `.gitignore` | add `/build_wasm_console` and `/build_wasm_console_js` |
| `.gitattributes` (new) | `web/console/ember_console*.js -diff linguist-generated=true` |
| `web/console/ember_console.js`, `web/console/ember_console_js.js` | **generated** by `tools/build_console_web.sh`; nobody edits them by hand |

A may create the `web/console/` directory itself (`mkdir -p`, done by `tools/build_console_web.sh`) so the
module copy never depends on B having started.
A must not touch: `web/console/*` (other than creating the directory and writing the two generated files),
`console/carts/*`, `docs/guide/*`.

### 3.B Group B "page" (everything in `web/console/` except the generated modules)

| File | Notes |
|---|---|
| `web/console/index.html` | markup: header, console shell, screen, controls, toolbar, editor host, status bar, Log and Console API panels, script tags |
| `web/console/console.css` | all styles: page, shell, controls, toolbar, editor, panels; light/dark custom properties |
| `web/console/app.js` | `EP.App`: module loader with fallback, 60 Hz loop, input, persistence, hot-reload UX, LED and status, trap overlay, cart menu, abort recovery |
| `web/console/render.js` | `EP.Render`: the lit display (WebGL) + Canvas2D fallback |
| `web/console/display.js`, `web/console/display_presets.js` | byte copies of `tools/display/display.js` and `presets.json` (the LUT, the GLSL, the looks) |
| `web/console/audio.js` | `EP.Audio`: WebAudio synth |
| `web/console/editor.js` | `EP.Editor`: textarea + highlight overlay + gutter + diagnostics + hints |
| `web/console/dev/mock_console.js` | dev-only mock of the module (4.B.11); never published |
| `web/console/README.md` | serve, rebuild, controls, browser floor |

B must not touch anything outside `web/console/`, and must not create or edit `web/console/ember_console.js`
or `web/console/ember_console_js.js` (A's build output; B may read them).

### 3.C Group C "game" (carts and creator docs)

| File | Notes |
|---|---|
| `console/carts/last_ember.ember` | the default game (starts as C's copy of `SCRATCH_E/last_ember.ember`, 4.C.1) |
| `console/carts/hello.ember` | the starter cart (starts as C's copy of `SCRATCH_E/hello.ember`, 4.C.1) |
| `docs/guide/40-console/00-ember-pocket.md` | the console API reference and cart guide for script authors (4.C.5) |
| `docs/guide/00-index.md` | add exactly one link line to the new page; nothing else |

C must not touch anything else, must not run `cmake`/`ninja` or build in any `build*` directory, and runs
carts only with `SCRATCH_E/proto_native` during the parallel phase (4.C.4). C's private work directory
`C_WORK` (4.C.4; outside the repo) is not a repo file. Within `console/carts/`, C writes only by the
publish step of 4.C.4 (a temporary `console/carts/.<stem>.tmp` renamed over the cart).

### 3.D Integration-owned

After the three groups finish: `console/tests/golden.txt` content, deleting the frozen fixtures
`console/tests/fixtures/proto_*.ember`, the artifact publish, the browser play-test, and seam fixes in any
file (one agent, sequentially). `docs/planning/plan_RETRO_CONSOLE.md` is
edited only to record integration results.

---

## 4. Group specs

### 4.A Group A: host

#### 4.A.1 Work order (so B and C are unblocked early)

1. Record baselines **before editing `src/`**: `thin_interp` ctest result, the `tests/run_wasm_tests.sh`
   PASS/FAIL counts on `build_wasm`, and the full native `ctest` failure list after a full
   `cmake --build build` (commands in 4.A.5).
2. **Before the first configure**, make every source named in 4.A.2(c) exist, because CMake's generate step
   fails on a target whose listed source is missing. Create these compiling stubs now and replace them in
   step 4: `console/tests/console_headless_test.cpp` and `console/tools/console_run.cpp`, each
   `int main() { return 0; }`; `console/tests/console_abi_test.cjs` containing `process.exit(0);`. Also copy
   the frozen fixtures (2.21): `mkdir -p console/tests/fixtures && cp "$SCRATCH_E/last_ember.ember"
   console/tests/fixtures/proto_last_ember.ember && cp "$SCRATCH_E/hello.ember"
   console/tests/fixtures/proto_hello.ember` with `SCRATCH_E` set to the absolute path in this document's
   header (then `cmp` both against the sources).
   Then write the core, ABI, carts embedding, CMake and build script. Run `tools/build_console_web.sh --no-test`
   as soon as `ember_console_web` links, so `web/console/ember_console.js` exists for B as early as possible
   (the script creates `web/console/` if B has not yet). The build embeds `console/carts/last_ember.ember` and
   `hello.ember`, which C copies in during its first minute; if they are absent, keep writing code and retry
   the build later. **Never create or edit the cart files.**
3. Apply 2.17 and its tests; rebuild.
4. Replace the stubs: write `console_run`, the headless test and fixtures, and the node ABI test.
5. Build the wasm2js fallback once (`--fallback`) and run the ABI test against it.
6. Final regression runs (4.A.5).

#### 4.A.2 CMake (exact)

**(a)** Next to `option(EMBER_WASM_INTERP ...)` (around line 42):

```cmake
# Ember Pocket console (docs/planning/plan_RETRO_CONSOLE.md): exception model for every WASM TU.
#   js   = Emscripten JS exceptions (default; the existing build_wasm tree is unchanged)
#   wasm = native wasm exceptions (legacy proposal; ~4x faster interpreter; Chrome 95+/Firefox 100+/Safari 15.2+)
set(EMBER_WASM_EH "js" CACHE STRING "WASM exception handling: js or wasm")
set_property(CACHE EMBER_WASM_EH PROPERTY STRINGS js wasm)
option(EMBER_CONSOLE_WASM2JS "Build the console web module as pure JS (wasm2js); needs EMBER_WASM_EH=js" OFF)
```

**(b)** At the start of the existing `if(EMBER_WASM_INTERP)` block (around line 2235):

```cmake
    if(EMBER_WASM_EH STREQUAL "wasm")
        set(EMBER_WASM_EH_COMPILE -fwasm-exceptions -sWASM_LEGACY_EXCEPTIONS=1)
        set(EMBER_WASM_EH_LINK    -fwasm-exceptions -sWASM_LEGACY_EXCEPTIONS=1)
    elseif(EMBER_WASM_EH STREQUAL "js")
        set(EMBER_WASM_EH_COMPILE -fexceptions)
        set(EMBER_WASM_EH_LINK    -fexceptions "-sEXCEPTION_CATCHING_ALLOWED=['*']")
    else()
        message(FATAL_ERROR "EMBER_WASM_EH must be js or wasm")
    endif()
    if(EMBER_CONSOLE_WASM2JS AND NOT EMBER_WASM_EH STREQUAL "js")
        message(FATAL_ERROR "EMBER_CONSOLE_WASM2JS needs EMBER_WASM_EH=js")
    endif()
```

Then replace every literal `-fexceptions` in that block's `target_compile_options` calls with
`${EMBER_WASM_EH_COMPILE}`, and the two link options `"-fexceptions"` and
`"-sEXCEPTION_CATCHING_ALLOWED=['*']"` of `ember_wasm` with `${EMBER_WASM_EH_LINK}`. With the default `js` the
generated build lines are identical to today's.

**(c)** After the `endif() # EMBER_WASM_INTERP (the WASM CLI)` line, at the end of the file, outside both
existing conditionals:

```cmake
# ===========================================================================
# ---- Ember Pocket retro console (docs/planning/plan_RETRO_CONSOLE.md) -----
# ===========================================================================
add_library(ember_console_core STATIC
    console/core/console_device.cpp
    console/core/console_runtime.cpp)
target_include_directories(ember_console_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/console/core)
target_link_libraries(ember_console_core PUBLIC ember ember_frontend ember_ext_math)
if(EMBER_WASM_INTERP)
    target_compile_definitions(ember_console_core PUBLIC EMBER_WASM_INTERP)
    target_compile_options(ember_console_core PRIVATE ${EMBER_WASM_EH_COMPILE})
endif()

set(EMBER_CONSOLE_CARTS
    ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/last_ember.ember
    ${CMAKE_CURRENT_SOURCE_DIR}/console/carts/hello.ember)
set(EMBER_CONSOLE_CARTS_CPP ${CMAKE_CURRENT_BINARY_DIR}/console_carts.cpp)
string(REPLACE ";" "|" EMBER_CONSOLE_CARTS_ARG "${EMBER_CONSOLE_CARTS}")
add_custom_command(OUTPUT ${EMBER_CONSOLE_CARTS_CPP}
    COMMAND ${CMAKE_COMMAND} -DCARTS=${EMBER_CONSOLE_CARTS_ARG} -DOUT=${EMBER_CONSOLE_CARTS_CPP}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/console/embed_carts.cmake
    DEPENDS ${EMBER_CONSOLE_CARTS} ${CMAKE_CURRENT_SOURCE_DIR}/console/embed_carts.cmake
    VERBATIM)
add_library(ember_console_carts STATIC ${EMBER_CONSOLE_CARTS_CPP})
target_include_directories(ember_console_carts PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/console/core)

add_executable(console_headless_test
    console/tests/console_headless_test.cpp console/core/console_abi.cpp)
target_link_libraries(console_headless_test PRIVATE ember_console_core ember_console_carts)
enable_testing()
add_test(NAME console_headless COMMAND console_headless_test --repo ${CMAKE_CURRENT_SOURCE_DIR})
set_tests_properties(console_headless PROPERTIES TIMEOUT 600)

if(NOT EMBER_WASM_INTERP)
    add_executable(console_run console/tools/console_run.cpp console/core/console_abi.cpp)
    target_link_libraries(console_run PRIVATE ember_console_core ember_console_carts)
else()
    target_compile_options(console_headless_test PRIVATE ${EMBER_WASM_EH_COMPILE})
    target_link_options(console_headless_test PRIVATE ${EMBER_WASM_EH_LINK}
        -sENVIRONMENT=node -sNODERAWFS=1 -sEXIT_RUNTIME=1 -sALLOW_MEMORY_GROWTH=1
        -sSTACK_SIZE=4MB -sSTACK_OVERFLOW_CHECK=1)
    # add_test on an executable target prepends CMAKE_CROSSCOMPILING_EMULATOR (node) automatically.

    if(EMBER_WASM_EH STREQUAL "wasm" OR EMBER_CONSOLE_WASM2JS)
        add_executable(ember_console_web console/core/console_abi.cpp)
        target_compile_options(ember_console_web PRIVATE ${EMBER_WASM_EH_COMPILE})
        target_link_libraries(ember_console_web PRIVATE ember_console_core ember_console_carts)
        set(EC_EXPORTS "_ec_abi_version,_ec_width,_ec_height,_ec_palette_rgba,_ec_framebuffer,_ec_src_buffer,_ec_load,_ec_tick,_ec_resume,_ec_reset,_ec_set_seed,_ec_set_limits,_ec_diag_ptr,_ec_diag_len,_ec_log_ptr,_ec_log_len,_ec_log_clear,_ec_audio_ptr,_ec_audio_count,_ec_saves,_ec_saves_dirty,_ec_save_count,_ec_stat,_ec_cart_count,_ec_cart_name_ptr,_ec_cart_name_len,_ec_cart_src_ptr,_ec_cart_src_len,_ec_display,_ec_light_plane,_ec_audio_music")
        set(EC_COMMON_LINK -sMODULARIZE=1 -sENVIRONMENT=web,node -sALLOW_MEMORY_GROWTH=1
            -sINITIAL_MEMORY=32MB -sSTACK_SIZE=4MB -sSTACK_OVERFLOW_CHECK=1 -sFILESYSTEM=0
            "-sEXPORTED_FUNCTIONS=${EC_EXPORTS}" "-sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP32,UTF8ToString")
        if(EMBER_CONSOLE_WASM2JS)
            set_target_properties(ember_console_web PROPERTIES OUTPUT_NAME ember_console_js SUFFIX ".js")
            target_link_options(ember_console_web PRIVATE ${EMBER_WASM_EH_LINK} ${EC_COMMON_LINK}
                -sWASM=0 -sEXPORT_NAME=createEmberConsoleJS)
        else()
            set_target_properties(ember_console_web PROPERTIES OUTPUT_NAME ember_console SUFFIX ".js")
            target_link_options(ember_console_web PRIVATE ${EMBER_WASM_EH_LINK} ${EC_COMMON_LINK}
                -sSINGLE_FILE=1 -sSINGLE_FILE_BINARY_ENCODE=0 -sEXPORT_NAME=createEmberConsole)
        endif()
        add_test(NAME console_abi
            COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR}
                    ${CMAKE_CURRENT_SOURCE_DIR}/console/tests/console_abi_test.cjs
                    $<TARGET_FILE:ember_console_web> ${CMAKE_CURRENT_SOURCE_DIR})
        set_tests_properties(console_abi PROPERTIES TIMEOUT 300)
    endif()
endif()
```

The `ember_console_web` link flags are the runtime prototype's `SCRATCH_R/proto/build_web.sh` line, which was
run in Chromium (296 us/tick, matching checksum), plus the new exports. The wasm2js variant is derived from
`SCRATCH_R/proto/build_fallbacks.sh`, which verified `-fexceptions -sEXCEPTION_CATCHING_ALLOWED=['*'] -sWASM=0`
on the node headless program (2.5 MB, pure ASCII, about 1.5 ms per tick); the MODULARIZE web variant is new
and is proven by the `console_abi` test in the `build_wasm_console_js` tree. The project's Release flags supply
`-O3` to compile and link. The console code is C++17 and must also compile with MSVC (no GNU extensions).

`console/embed_carts.cmake` (exact):

```cmake
# Usage: cmake -DCARTS="a.ember|b.ember" -DOUT=console_carts.cpp -P embed_carts.cmake
string(REPLACE "|" ";" _carts "${CARTS}")
set(_arrays "")
set(_table "")
set(_i 0)
foreach(_f IN LISTS _carts)
    get_filename_component(_stem "${_f}" NAME_WE)
    file(READ "${_f}" _hex HEX)
    string(LENGTH "${_hex}" _hexlen)
    math(EXPR _len "${_hexlen} / 2")
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," _bytes "${_hex}")
    string(APPEND _arrays "static const unsigned char kCart${_i}[] = {${_bytes}0x00};\n")
    string(APPEND _table "    {\"${_stem}\", reinterpret_cast<const char*>(kCart${_i}), ${_len}},\n")
    math(EXPR _i "${_i} + 1")
endforeach()
file(WRITE "${OUT}" "// GENERATED by console/embed_carts.cmake from console/carts/*.ember. Do not edit.\n#include \"console_carts.hpp\"\nnamespace ember::console {\n${_arrays}extern const EmbeddedCart kEmbeddedCarts[] = {\n${_table}};\nextern const int kEmbeddedCartCount = ${_i};\n}\n")
```

#### 4.A.3 `tools/build_console_web.sh` (exact behaviour)

```bash
#!/usr/bin/env bash
# Rebuild the Ember Pocket web module(s) into web/console/. Run from anywhere.
#   tools/build_console_web.sh [--fallback] [--no-test]
#     (default)    build_wasm_console    (wasm EH)  -> web/console/ember_console.js
#     --fallback   build_wasm_console_js (wasm2js)  -> web/console/ember_console_js.js
#     --no-test    build and copy the module only; do not build or run the console tests
# The module is copied BEFORE the tests run (so the page gets it early); the script still exits
# non-zero when the tests fail.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# Homebrew defaults only when present (Linux CI and other hosts keep their own PATH/python):
[ -d /opt/homebrew/bin ] && export PATH="/opt/homebrew/bin:$PATH"
[ -z "${EMSDK_PYTHON:-}" ] && [ -x /opt/homebrew/bin/python3 ] && export EMSDK_PYTHON=/opt/homebrew/bin/python3
FALLBACK=0; RUN_TESTS=1
for arg in "$@"; do
  case "$arg" in
    --fallback) FALLBACK=1 ;;
    --no-test)  RUN_TESTS=0 ;;
    *) echo "usage: $0 [--fallback] [--no-test]" >&2; exit 2 ;;
  esac
done
if [ "$FALLBACK" = 1 ]; then B="$ROOT/build_wasm_console_js"; EH=js;   W2J=ON;  OUT=ember_console_js.js
else                         B="$ROOT/build_wasm_console";    EH=wasm; W2J=OFF; OUT=ember_console.js; fi
mkdir -p "$ROOT/web/console"
emcmake cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=em++ -DEMBER_WASM_INTERP=ON \
      -DEMBER_WASM_EH=$EH -DEMBER_CONSOLE_WASM2JS=$W2J -B "$B" "$ROOT"
cmake --build "$B" --target ember_console_web
cp "$B/$OUT" "$ROOT/web/console/$OUT"
# ASCII-only: delete tab, LF, CR and 0x20..0x7e; anything left is a bad byte (tool-independent; a UTF-8-aware
# grep such as ugrep passes a '[^[:print:]]' check vacuously).
if [ "$(LC_ALL=C tr -d '\11\12\15\40-\176' < "$ROOT/web/console/$OUT" | wc -c)" -ne 0 ]; then
  echo "ERROR: non-ASCII or control bytes in web/console/$OUT" >&2; exit 1; fi
ls -l "$ROOT/web/console/$OUT"
echo "serve: python3 -m http.server 8765 -d \"$ROOT/web/console\""
rc=0
if [ "$RUN_TESTS" = 1 ]; then
  cmake --build "$B" --target console_headless_test
  (cd "$B" && ctest -R '^console_' --output-on-failure) || rc=$?
  if [ "$rc" != 0 ]; then
    echo "ERROR: console tests failed in $B (web/console/$OUT was still updated)" >&2; fi
fi
exit "$rc"
```

Since the final review (10.3, finding 8) the script also writes the build-input stamp: after the ASCII check it
runs `bash "$ROOT/tools/console_inputs_hash.sh" "$ROOT" <eh|wasm2js>` and the module's
`git hash-object --no-filters` id (each captured and checked before anything is written; a failure stops the
script loudly), then replaces only that module's line in `console/web_module_inputs.txt`. It warns when an
untracked file sits among the hashed inputs (the stamp would not reproduce in CI). The block above is the
original pinned body; the committed script is the reference for the stamp lines.

#### 4.A.4 Core implementation notes (A-internal; the contracts are section 2)

- Pipeline = `compile_source` in `examples/ember_wasm.cpp` with these differences: size check first;
  `tokenize(src, "<cart>")`; every parse error recorded; reject `prog.links`; no `resolve_imports`; natives =
  console (via `reg()`) + `ext_math::register_natives` and nothing else; empty `OpOverloadTable`;
  `prog.string_xor_key = 0`; sema warnings become `warn` records; globals layout checked against 1 MiB;
  `eval_global_initializers` with `gic.string_alloc_fn = nullptr` (a string global becomes a clean sema or
  initializer error, verified by the runtime prototype; nothing calls a null pointer); `CodeGenCtx` exactly as
  `ember_wasm.cpp` (`use_context_reg`, `emit_budget_checks`, `emit_depth_checks` true, `use_gc_env` false,
  `fn_allowlist` from `build_fn_allowlist`); `g_globals_for_codegen` set only during lowering and reset by an
  RAII guard on every path; the whole pipeline in `try { } catch (const std::exception&) { } catch (...) { }`.
- Snapshot the store right after `eval_global_initializers` as the module's initial globals image (for
  `ec_reset`).
- Annotation resolution: `get_annotated_functions(prog, "entry" / "on_tick" / "on_reload")`; duplicates and
  signature failures per 2.13 / 2.14.
- Single instance: device and current module are file-static in the core; the ABI is the only API. Test and
  tool helpers live in `namespace ember::console::debug`:
  `bool read_global_i64(const char* qualified_name, int64_t* out)` (reads an i64/bool/i32 scalar global of the
  current module), `int mutable_global_count()`, `bool validate_native_shapes(std::string* why)`.
- Do not link `ember_ext_gc`, `ember_ext_string` or any other extension into the console.
- All drawing loops are bounded by the 2.5 clamps; no recursion in natives.

#### 4.A.5 Done when (A runs every command; all from `REPO/`)

- [ ] Baselines recorded (step 1), commands:
      `cmake --build build && (cd build && ctest -R '^thin_interp$' --output-on-failure)`;
      `PATH=/opt/homebrew/bin:$PATH cmake --build build_wasm --target ember_wasm && PATH=/opt/homebrew/bin:$PATH /bin/bash tests/run_wasm_tests.sh "$PWD/build_wasm" /opt/homebrew/bin/node | tail -5`;
      `(cd build && ctest -j8 2>&1 | tail -30)` (every binary in `build/` is arm64; no CMake test invokes
      `arch` or an x86_64 slice).
- [ ] Native: `cmake -S . -B build && cmake --build build` (all targets, so every test links the patched
      interpreter) then `(cd build && ctest -R 'console|thin_interp' --output-on-failure)`: all pass. The
      `console_headless` output starts with `carts: frozen (golden absent; ...)`.
- [ ] Golden writer exercised outside the repo:
      `G=$(mktemp -d)/golden.txt && build/console_headless_test --repo "$PWD" --golden "$G" --write-golden && build/console_headless_test --repo "$PWD" --golden "$G"`
      both exit 0 (the second compares against the file the first wrote), and `test ! -e console/tests/golden.txt`.
      These two runs are in `live` mode, so they gate on C's live carts. If the only failures are in sections
      3-7 on a live cart and they reproduce with `SCRATCH_E/proto_native` on the same cart file, A reports
      this item as **deferred to integration (C issue)**, does not change core code, and is still done.
- [ ] `FR=$(mktemp -d) && build/console_run console/tests/fixtures/proto_last_ember.ember --input std --dump 600,2399,3600 --out "$FR"`
      exits 0; the three PPMs convert with `sips` and show play (600), the SNUFFED OUT panel (2399) and
      play again (3600).
- [ ] **Failure triage (binding):** if 5.1 section 2 (embedded == on-disk carts) fails, C probably published
      between the build and the test: re-run `cmake --build` and the ctest once before investigating.
      `LIVE (info)` lines never fail A's tests; copy them into A's report for integration and do not change
      core code because of them. A gated failure on the frozen fixtures is A's to fix unless it also
      reproduces with `SCRATCH_E/proto_native` on the same fixture file.
- [ ] WASM (wasm EH): `tools/build_console_web.sh` succeeds (both `console_headless` and `console_abi` pass
      under node), `web/console/ember_console.js` exists, is ASCII-only, and is under 2 MB.
- [ ] Fallback: `tools/build_console_web.sh --fallback` succeeds; `web/console/ember_console_js.js` exists.
- [ ] Interpreter regression: `PATH=/opt/homebrew/bin:$PATH /bin/bash tests/run_wasm_tests.sh "$PWD/build_wasm" /opt/homebrew/bin/node`
      and the same with `"$PWD/build_wasm_console"` report the **baseline PASS count** (after
      `cmake --build build_wasm` and `cmake --build build_wasm_console --target ember_wasm`).
- [ ] `PATH=/opt/homebrew/bin:$PATH cmake --build build_wasm && (cd build_wasm && ctest --output-on-failure)`:
      same result as before (the default `js` tree is otherwise unchanged).
- [ ] Full native `cmake --build build && (cd build && ctest -j8)`: same failure list as the baseline.
- [ ] `test ! -e console/tests/golden.txt` (A never leaves a golden in the repo; 2.21).
- [ ] `git status` shows only files from 3.A (plus whatever B and C own).

### 4.B Group B: page

#### 4.B.1 Artifact and static-hosting rules (binding)

- `index.html` begins with `<!DOCTYPE html>`, then `<meta charset="utf-8">`,
  `<meta name="viewport" content="width=device-width, initial-scale=1">`, `<title>Ember Pocket</title>`, and
  right after the title:
  `<meta name="claude:search" content="A tiny 160 by 144 handheld game console you program in the ember language, right in the page. Play Last Ember, an endless runner where a small flame hops puddles and ice shards on a rainy night, or edit its code and pixel art and watch the game change live. Looks like a retro pocket console with a d-pad, A and B buttons and an LCD-style screen effect.">`
- The only external resource is one Google Fonts stylesheet, as a single `<link rel="stylesheet">` in
  `<head>` (no `@import`, no `preconnect` links):
  `https://fonts.googleapis.com/css2?family=Archivo:ital,wght@0,600;0,800;1,800&family=JetBrains+Mono:wght@400;600&display=swap`
  with system fallbacks pinned in CSS (`ui-sans-serif, system-ui, sans-serif` and
  `ui-monospace, SFMono-Regular, Menlo, Consolas, monospace`), so the page is correct offline. No external
  scripts. Everything else uses relative paths to the artifact's own files. No other `http://` or `https://`
  text appears in `index.html` or `console.css` (inline SVG carries no `xmlns` attribute; HTML5 does not need
  it).
- Classic scripts only (no ES modules), each an IIFE attaching to `window.EP`. JS files are **ASCII-only**
  (write non-ASCII text such as `·` as escapes). Script tags at the end of `<body>` in this order:
  `display_presets.js`, `display.js`, `render.js`, `audio.js`, `editor.js`, `saves.js`, `phone_shell.js` (right before
  `app.js`), `app.js`. `app.js` loads the module (4.B.2).
- Colours are CSS custom properties, in exactly four blocks of `console.css`:
  1. `:root { color-scheme: light; <every light token> }`;
  2. `@media (prefers-color-scheme: dark) { :root { color-scheme: dark; <every dark token> } }`;
  3. `:root[data-theme=light] { color-scheme: light; <every light token> }`;
  4. `:root[data-theme=dark] { color-scheme: dark; <every dark token> }`.

  "Every token" means the **complete** column of the 4.B.4 colour table plus the nine `--hl-*` syntax
  colours of 4.B.8: blocks 3 and 4 restate the full set, never only `color-scheme`. The artifact viewer may set
  `data-theme=light` while the OS is dark (or the reverse); `:root[data-theme=...]` (specificity 0,2,0) beats
  the media block's `:root` (0,1,0), so the explicit theme wins whole, with no mixed tokens. Rule for the rest
  of `console.css`: **every colour that differs between the themes is a token** from these blocks.
  Theme-independent literals are allowed: the 16 palette hex values of 2.2 (swatch classes `.pal-0` ..
  `.pal-15`, the FLAME gutter dot and amber trap triangle of 4.B.8, the red/amber status chips of 4.B.9),
  black or white with alpha (shadows, the 18% scanlines of 4.B.5, "12% darker" pressed states via
  `filter: brightness(0.88)` or a black overlay), and `transparent`.
- No `alert`, `confirm`, `prompt` or `window.open`. The downloads are the save-file export (4.B.14) and the cart files of 4.B.17 (`.ember` and
  `.cart.json`): a user click, a `Blob` and a temporary `<a download>`, revoked 60 s later. The file reads are the save-file import and the
  cart import (4.B.17), each through `<input type=file>` with a size check before reading. `navigator.share` only inside a click, and
  `CompressionStream` only to make a link, feature-detected (4.B.17). Confirmations are in-page popovers or the page's own dialog.
- `navigator.storage.persist()` only in a click handler, feature-detected, with rejections caught.
- localStorage access only through a `store.get/set` wrapper with try/catch and an in-memory `Map` fallback.
- The AudioContext is created only inside a user-activation event handler (`pointerdown`,
  `pointerup`, `touchend`, `click`, `keydown`; see 4.B.12), in try/catch. It is resumed there, or once without a
  gesture when the page comes back (visible, `pageshow`, window `focus`) or an interruption ends.
- `navigator.clipboard.writeText` only in a click handler, with a select-all fallback.
- The hashes used are plain names, all debug switches read once at boot: `#mock` (dev mock module),
  `#js` (skip the primary module and load the pure-JS fallback), `#no-webgl` (force the 2D renderer) and
  `#nostore` (make `store` behave as if localStorage threw: in-memory only), plus a `#share=` fragment (4.B.17) read at boot and on
  `hashchange`. A share fragment cannot be combined with a debug hash; `?js=1` is the query form of `#js` for that case.
  `history.replaceState` removes a fragment that has been saved or closed.
- Two dev query parameters are read once at boot, next to the hash (`QS = new URLSearchParams(location.search)` in
  `app.js`): `?even=1` (even tick timing) and `?mfirst=1` (music gives up voices first; it also shows the toolbar's
  Music switch). Both are off by default (plan_MUSIC_KIT 2.7). They combine with each other and with every hash:
  `index.html?even=1&mfirst=1#js`. The README has a table of them below the hash table.
- Nothing may widen a 360 px viewport: `*{box-sizing:border-box;min-width:0}`, `body{overflow-x:clip}`,
  the editor scrolls internally, toolbars wrap.

#### 4.B.2 Module loading (pinned)

`app.js` injects module scripts itself (no static `<script src="ember_console.js">`):

1. If `location.hash === '#mock'`: load `dev/mock_console.js`, factory `createEmberConsole`. If it is `#js`,
   go straight to step 3.
2. Else load `ember_console.js` and call `createEmberConsole()`. While waiting, the screen shows a
   "LOADING" state drawn in HTML over the screen area.
3. If the script fails to load or the factory promise rejects (no WebAssembly, CSP, no wasm EH): load
   `ember_console_js.js` and call `createEmberConsoleJS()`; the status line notes
   `running the pure-JS console (slower)`.
4. If that fails too: show an in-screen panel "This browser can't run the console" with the reason; the
   editor still works for reading code.

#### 4.B.3 Layout

- **Desktop (>= 980 px):** a modest header (title "Ember Pocket", one line "A 160x144 handheld you program in
  ember, live."), then a two-column grid `grid-template-columns: auto minmax(420px, 1fr)`, max width 1240 px,
  gap 32 px. The console column is `position: sticky; top: 16px`. The editor column holds the toolbar, the
  editor (height `max(560px, console column height)`), the status bar and the panels.
- **600-979 px:** stacked: console centred (at most 80vh tall), toolbar, editor (70vh), status bar, panels.
- **< 600 px, and a coarse-pointer phone in landscape below 500 px tall (the phone shell, `web/console/phone_shell.js`):**
  a single screen that never scrolls (`100dvh`, `overflow: hidden`, `overscroll-behavior: none`; the `<html>` class
  `ph`). The console fills it and the shell is sized from the height, not only the width:
  `--sw = min(width - 12 px, (area height - 12 px) / 1.5846)`, so on a short phone it is narrower than full width
  (with the bar top-aligned, see below; this replaces "full width at every viewport height"). The header, footer
  and Code chip are gone. Only inner parts scroll: the code, the lists and the docs.
  - The editor is a full-height sheet that slides over the console (no animation under reduced motion). Its header
    has a close button, a slot for the name of the open file (`.ph-slot`, it follows the tabs), a Find button, a Files button (the Files sheet; an error or the stopped
    build in a file other than the open one puts the tab row's small count or "!" mark on it) and an overflow menu (Find, Go to, Sprite,
    Music, Undo, Redo, Docs and Pause or Run; with the floating button the whole menu). The title slot is what shrinks (ellipsis) when the bar is short of room; the
    "Go to error" pill, which the bar shows only while the key strip does, gives its words up for a "!" below 420 px wide so that Find, Files and More never leave the bar. The status line sits at
    the bottom of the sheet: a tap on it, or on its "Go to error" button, puts the caret on the first error. The cart
    keeps running under the sheet.
  - Files (a cart of two or more files): one row of tabs under the sheet header, scrolling sideways, each tab at least
    40 px tall, the active tab kept in view, with the changed dot and the error badge of the desktop strip but no close x (every file stays a tab); a cart of
    one file spends no row on it. A tap on a tab shows that file and leaves the soft keyboard as it was. The file list
    (open, New file, Rename, Duplicate, Delete) is the Files sheet, opened from the editor header's Files button in both layouts; it
    fits without page scroll and the name field being edited (New file or Rename) stays in view with the keyboard up.
    A Log link with a file ("util.ember:3") switches to that tab, puts the caret on the line and shows that Log row's
    message while that error is still current (else the line's current one), also for a second error on the same line; Go to error opens the file with the first error (the one
    on screen if it has any); the n/m count of the bubble stays per file, as on the desktop. The Log's links and the
    bubble's arrows have touch targets of 36 to 40 px; the error dot's reaches the width of the gutter.
  - The soft keyboard: when the visual viewport is at least 120 px shorter than the layout viewport (and the page is not
    pinch-zoomed), every sheet is placed inside the visual viewport (`--ph-kb-t`, `--ph-kb-b`, `html[data-ph-kb]`), so
    the header stays in reach (the editor, the panel sheets, the menus and the sprite editor). The editing key strip
    (pinned to the visual viewport, 44 px) sits above the keyboard, and the status line sits just above the strip; in
    landscape the status line is hidden while the strip shows (the room is a few lines of code), and then the editor
    ends above the strip, so the last line of a file scrolls clear of it. With the keyboard up the status line keeps no
    home-indicator padding, and it gives way to Find and Go to while their field has focus. Find takes two rows (the
    field with Previous, Next and Close; then Replace, the options and the count) and Go to is as tall as the editor
    area, never past the keyboard; showing Replace reveals the current match again. The caret line is
    revealed again each time the room changes, and so is a field low in a panel or menu sheet (the Files name field being
    renamed, the Saves text): the sheet's own scroller brings it above the keyboard and the page itself never scrolls. When
    the visual viewport is under 300 px high (`html[data-ph-tight]`: a landscape keyboard, a small phone with its
    toolbar) the file tab row and the status line give way to the header's "Go to error" pill; the Files sheet is one
    tap away. The viewport meta does not set `interactive-widget`; a layout viewport
    that shrinks for the keyboard is followed by the fixed sheet. Documented, not observed here (no device): Chromium
    on Android honours `interactive-widget` (the default is `resizes-visual` since Chrome 108) and iOS Safari ignores
    it, so on an iPhone the keyboard only shrinks the visual viewport. Both paths are tested with a simulated visual
    viewport and a shrunk layout viewport; the iPhone trial decides the rest. The code is 16 px, since iOS zooms the
    page when a field under 16 px is focused. Long lines scroll sideways. The line-number gutter grows with the line
    count (`--ed-digits`, at least three digits) so the error dot sits beside the digits, never over them. A message
    bubble shows only after a jump to an error (a tap on the dot, the status line or the pill) and closes at the next
    edit (typed or from the key strip), so it does not cover the lines being fixed. It is hidden with `visibility`, so
    it keeps its size and is placed clear of the error line even when it was never shown. In landscape with the strip
    shown, the header carries a "Go to error" pill in place of the hidden status line. The sprite editor follows the
    visual viewport like the other sheets. Below 340 px the status pill reads "Go to".
  - iOS Safari, from field reports and WebKit bug reports (no WebKit and no device here, so none of it is observed;
    `phone_check` runs an iPhone user agent at DPR 3 in Chromium, with `Emulation.setSafeAreaInsetsOverride` giving
    `env(safe-area-inset-*)` real values: portrait with the toolbar collapsed or standalone (top inset, 34 px home
    indicator) and expanded (none), landscape with the island on the left, on the right and on both sides):
    - Safe area, also while it changes. The insets are read on every viewport change, including the ones the layout
      waits out (a sheet open or a field focused), so a turn between the two landscapes, or Safari's toolbar
      minimising, moves the header and the menus at once. Every control and label of the console and of each sheet, the editor with its key strip and the
      sprite editor lies inside the insets (the check walks the DOM and clips to scroll containers; content that
      scrolls clear of the indicator counts). The menu sheets pad by the side insets and end above the home indicator (the
      inset is the sheet's own padding: the last row of a scrolling menu is cut at the band, not drawn under it); the
      strip and the sprite editor pad by all of them, and a strip left up without a keyboard stays above the home indicator. A top inset in landscape is
      dropped (iOS 26.1 reported 20 pt there; no control needs it). With a bottom inset the landscape shell is a few px
      smaller so SELECT's tap zone ends above the indicator. The insets are read from a probe element (a custom
      property holding `env()` can read 0, WebKit 274773).
    - Tint. With the bar, `html` and `body` paint the bar's colour, opaque (Safari 26 tints its bars from them); the
      page keeps its own background over them, so nothing on screen changes. The floating layout keeps the page
      colour, and there is no `theme-color` (Safari 26 ignores it; older versions would tint the top as well).
    - Heights. `100vh` precedes `100dvh` as a fallback, but the page height is `--ph-h`: `innerHeight`, or the visual
      viewport's bottom edge when that is more than 3 px higher with no keyboard and no pinch zoom (iOS 26 reports an
      `innerHeight` that reaches under the open floating toolbar). The sheets stop above that strip as above a
      keyboard; their height cap is measured from the layout viewport (`--ph-vh`, `innerHeight`), so the strip is not
      taken off twice. It is measured again on a visual viewport resize or scroll, `resize`, `orientationchange`, `pageshow`
      and `focusout`; a page scrolled by iOS goes back to the top once focus leaves a field.
    - Focus zoom and gestures. Every text field is 16 px on a coarse pointer (the code surface, Find, Go to, the
      Files name field, Saves, the sprite fields, the selects); the viewport meta has no `maximum-scale`. The page has
      `touch-action: manipulation` and `overscroll-behavior: none`, the touch chrome no callout or text selection,
      and hover styles sit behind `(hover: hover)` so a tap leaves no sticky hover.
    - Floor: iOS 16.2, from reading the CSS and JS (not a tool): `color-mix` (16.2, used on 88 lines; below it surfaces
      lose their colour), `@container` and `overflow-x: clip` (16.0), `inert` (15.5), `:has`, `dvh`, `:focus-visible`
      (15.4). The page JS uses no lookbehind, `at()`, `structuredClone` or `Object.hasOwn`; the wasm module needs legacy
      wasm exceptions (15.2) and the pure-JS module takes over without them.
    - Only a device settles: the Dynamic Island and home indicator zones as WebKit reports them, the Safari 26 tint, the
      floating toolbar's `innerHeight`, `offsetTop` after the keyboard closes (reported not reset on 26.0), and that
      focusing the code surface does not zoom. Not done: a `viewport` `interactive-widget` (iOS ignores it).
  - Saves, Log, Docs and Music open as full-height sheets with their real panels; the menu opens as a bottom sheet
    (the Screen and Revert popovers are rows inside it). Opening a sheet pushes a history state (no URL change);
    Back or Esc closes the top sheet, and focus returns to the shell once none is open. Inner layers go first
    (a popover row, the saves question, the find bar, the sprite editor). History states carry a per-load id: after a
    reload or a restored tab the old states count as no sheet, so the close controls and Esc still work.
  - **Chrome by height** (`EP.Phone.layout`, thresholds in `EP.Phone.T`, re-evaluated on resize and orientation change,
    not on a same-width resize (the soft keyboard) while the editor is open or a text field has focus; a change of
    chrome waits while the More sheet or the editor menu is open, so its controls stay in place; the console
    behind the menu takes the new shell size at once, and a bar that no longer fits is hidden):
    - **bar**: Play, Code (with an error badge), Saves, Docs and More; 58 px plus the bottom safe-area inset. In
      portrait the shell is centred above it when at least 40 px lie between SELECT's tap zone (16 px below its
      drawn edge) and the bar. Otherwise it is top-aligned (`html[data-ph-place=above-top]`): at least `SHELL_MARGIN`
      (6 px, shared by the script and, as `--ph-margin`, the style sheet) from the top, and it shrinks only as
      far as that band needs. Once it is full width, the spare height eases it down (top offset `--ph-top`: most
      of the spare height goes above the shell, a little stays between SELECT and the bar), so it meets the
      centred layout at the same top offset, with no jump, at the height where centring starts to clear the band
      (about 30 px at 393x740, about 50 px where centring starts). The bar needs a shell at least 300 px wide, a
      shown bar keeps it down to 280 px, so a browser toolbar sliding in and out near the edge does not flip the
      chrome (390 px wide: a bar from 590 px tall, kept down to 559 px). The menu is the More sheet: cart picker,
      Play/Pause, Reset, Keep state, Screen, Sound and volume, Log, Music, Copy and Revert, under a header with
      the status light and the cart name.
    - **float**: when even the top-aligned shell would be under 300 px wide, and always in landscape: no bars, the
      console as large as it fits, and a floating Code button that never overlaps the shell (beside the shell when
      the side gutter is at least 128 px, as in landscape phones, otherwise a 68 px band under it).
      The menu is inside the editor sheet's overflow menu, in the same groups with Saves and Docs added.
  - The page uses `viewport-fit=cover`; the safe-area insets are read once per layout and applied to the page, the
    bar, the sheets and the floating button.
- Panels below the status bar, as `<details>`: **Saves** (4.B.14), then **Log** (trace lines plus compile and swap messages, newest
  last, capped at 200 lines, with Clear) and **Console API** (static cheat sheet built from 2.5: every native
  with signature and one-line description, the button table, the 16 palette swatches with index and name,
  and a six-line "how a cart works": `@entry`, `@on_tick`, `@on_reload`, sprites, hot-reload rules,
  budget). Clicking a swatch inserts its hex digit at the editor caret.
- The panels below the status bar are now, in order, **Saves**, **Log**, **Docs** (`#apiPanel`) and **Music**
  (`#musicPanel`, right after `#apiPanel`; plan_MUSIC_KIT 4.2). The Music panel builds nothing at boot: opening it
  loads `music_kit.js` and then `ide_music.js`, each once.
- Footer: one line, "Ember Pocket runs ember's ThinIR interpreter compiled to WebAssembly."

#### 4.B.4 The shell (Ember Pocket EP-16)

HTML/CSS with small inline SVG details (no `xmlns` attributes, 4.B.1); portrait handheld with old Game Boy
proportions; no Nintendo or Game Boy names or logos.

- Body: rounded rectangle with the big bottom-right curve (`border-radius: 16px 16px 90px 20px` at phone
  scale), vertical gradient `--body-hi` to `--body`, an inset top highlight and a soft drop shadow.
- Bezel (`--bezel`) around the screen with `border-radius: 10px 10px 36px 10px`. A stripe row above the
  screen: the **power LED** (6 px dot + radial glow) at left, two thin lines in `--stripe-1` (FLAME) and
  `--stripe-2` (AMBER), and the label **"16-COLOUR · 160×144"** (small caps-free text, `--label`).
- Under the bezel: wordmark **"Ember"** (Archivo italic 800) + **"POCKET"** (Archivo 800, letter-spaced),
  model **"EP-16"**, and the tagline **"have some fun with it"** (lowercase, `--sub`).
- Controls (real `<button>` elements with `aria-label`s, at least 44 px targets): a cross d-pad (one element;
  direction from pointer position), A and B round buttons in `--ab` (A right and higher), SELECT and START
  pills rotated -24 degrees with labels, and a slanted 6-slot speaker grille bottom-right.
- Pressed state `.down`: `translateY(1px)`, 12% darker, inset shadow; applied for touch, mouse **and**
  keyboard presses so the buttons mirror the keys.
- Screen area: the canvas centred in the bezel on a VOID-coloured well; the trap overlay, pause overlay and
  loading text are HTML layered over it.
- Colour custom properties:

  | var | light | dark |
  |---|---|---|
  | `--page` | `#e4e6ea` (light grey) | `#121316` (very dark grey) |
  | `--body` / `--body-hi` | `#c3c7cf` / `#d6d9df` | `#24262b` / `#32353c` |
  | `--bezel` | `#3a4254` | `#161a22` |
  | `--ink` (wordmark) | `#1e2a52` | `#e9b26a` |
  | `--sub` | `#4b5568` | `#9aa3b2` |
  | `--dpad` | `#1d2028` | `#0c0e12` |
  | `--ab` | `#a3242b` | `#b5302a` |
  | `--pill` | `#6b7280` | `#4b5160` |
  | `--led-on` / `--led-off` | `#ff6a2a` / `#3a1416` | same |
  | `--text` / `--muted` | `#1b1f27` / `#5b6475` | `#e6e8ec` / `#9aa3b2` |
  | `--accent` | `#d4401c` | `#ffb53d` |
  | `--ed-bg` / `--ed-text` | `#f6f7f9` / `#1f2633` | `#0f131b` / `#c9d3df` |
  | `--stripe-1` / `--stripe-2` (bezel stripe lines) | `#d4401c` / `#ffb53d` | same |
  | `--label` (bezel label) | `#a5b2c4` | same |
  | `--led-pause` / `--led-trap` | `#ffb53d` / `#ff2a2a` | same |

  Blocks 3 and 4 of 4.B.1 restate every row of this table and the nine `--hl-*` tokens of 4.B.8.

- **Power LED = console status:** RUNNING: `--led-on` with a subtle flicker (opacity 0.85-1.0 every 90-160 ms);
  PAUSED: `--led-pause` steady at 50%; compile errors while the last build runs: `--led-on` plus an amber ring on the
  status chip; TRAPPED: `--led-trap` blinking at 2 Hz; IDLE or not loaded: `--led-off`. Under
  `prefers-reduced-motion` no flicker or blink (steady colours).
- On a cart switch the canvas does a 240 ms "power cycle" (CSS `scaleY` 1 to 0.02 to 1); none under reduced
  motion.

#### 4.B.5 Renderer (`render.js`)

Superseded by `docs/planning/plan_DISPLAY.md` (built; section 4 there is the contract). Summary:

Interface: `EP.Render.create(canvas, overlayEl) -> { setPalette(rgba64), draw(fb, disp), setScreen(name), setFloor(n), setCalm(on), setLevel(n), resize(availCssW, availCssH) -> { s, cssW, cssH }, invalidate(), frame(now, drew), isGL }`. `disp` is `{ level, plane }` from `display()` in app.js (the `ec_display` block; `plane` is the 23,040-byte light plane or null).

- **Integer scale in device pixels:** unchanged (`s = max(1, floor(min(availCssW * dpr / 160, availCssH * dpr / 144)))`; every game pixel is exactly s x s device pixels).
- **The colour table (LUT).** Built on the CPU in `tools/display/display.js` (copied byte for byte to `web/console/display.js`): 16 colours x 256 rows RGBA; row r (0..100) is the shown colour `(P * eff(r) + 50) / 100`, row 128 + r the bloom emission. Rebuilt only when the look, the player floor or the palette changes; a backlight change is one uniform. At level 100 and floor 0, row 100 is `ec_palette_rgba()`, so the look Off is the palette exactly.
- **WebGL1 pipeline:** upload `u_idx` (160x144 LUMINANCE), `u_lut` (16x256) and, while the light plane is on, `u_lvl` (160x144 LUMINANCE); P1 emit (80x72), P2/P3 9-tap Gaussian (level 1), P4/P5 (40x36, level 2), P6 composite (4 fetches, 5 with the plane; cell gap, screen-add bloom with self-cut, vignette, `u_gain`). All targets are RGBA8; an incomplete FBO falls back to a 1x1 black bloom texture. FX off returns the LUT colour early (times `sqrt(u_gain)`, a no-op at 1.0), byte-exact.
- **Looks (player prefs `screen`, `floor`, `calm`):** Off / Crisp / Soft LCD (default) / Warm glow, in `presets.json`; `fx` migrates (`false` -> off, `true` -> the default). Calm limits (slew 8 per frame, half bloom, rising-flash gain) and the quality ladder (it learns the screen's own rate: a 30-frame mean over max(20 ms, 1.25 x the learned floor) tries the bloom off, where the mean drops up to 3 hitches, intervals over 2.5 x the window's median, but keeps double vsyncs, and the first 60 intervals after a reset are ignored; the trial is checked against a fresh window back at the start level, and the cheapest level is kept only when it is faster by max(2.5 ms, 15%); a trial that is not restores the look and makes that cadence the floor, which decays slowly (to the median of ten blocks) when the page is fast again, and after three such failures in a row the ladder rests until a reset, a cart load or the tab coming back into view; step-up probes bring the look back) are in plan_DISPLAY.md 7.2 and 8. The renderer draws only when the bytes, level, plane, prefs or size changed.
- **Canvas2D fallback** (no WebGL, shader/link failure, `webglcontextlost`, `#no-webgl`): `px32[i] = lut32[L * 16 + fb[i]]` from LUT rows 0..100 (byte-exact with GL FX off; `L` is the plane value when it is set, else the backlight), plus the cell grid, drawn once into a canvas of device pixels with the screen's box, and a CSS radial vignette (`overlayEl`). No bloom in 2D.
- `webglcontextrestored` rebuilds the GL objects and switches back. The look persists.

#### 4.B.6 Input

- **Keyboard** (`event.code`; active only when `document.activeElement` is `document.body`, the shell, or
  an element inside the shell; ignored elsewhere so toolbar buttons and the editor keep their keys):
  ArrowLeft/KeyA LEFT, ArrowRight/KeyD RIGHT, ArrowUp/KeyW UP, ArrowDown/KeyS DOWN, KeyZ/KeyJ/Space A,
  KeyX/KeyK B, Enter START, ShiftLeft/ShiftRight SELECT. `preventDefault` on these keys in that state (stops
  page scrolling). Esc in the editor moves focus to the console (the shell is `tabindex=0`,
  `role=application`, with an `aria-label` that lists the keys). Clicking the screen focuses the console;
  the shell has focus after boot. While the shell has focus it shows a 2 px `--accent` outline.
- **Pointer** (touch, mouse, pen) on the shell controls: `touch-action:none; user-select:none;
  -webkit-touch-callout:none`; `contextmenu` prevented; each `pointerdown` calls `setPointerCapture` and
  records `pointerId -> bits`; `pointerup`/`pointercancel` clear them. The d-pad maps the pointer position
  relative to its centre: a direction is on when its component exceeds 25% of the half-size (diagonals
  allowed); `pointermove` updates it. Multi-touch works (d-pad + A).
- **Sticks, extra buttons, gamepad, mouse look** (plan_CONSOLE_STICKS 4, 6): KeyC/KeyV X/Y, KeyQ/KeyE L1/R1, KeyR/KeyF L2/R2; W A S D is also the
  left stick and the arrows the right stick (full deflection, opposite keys cancel). The first connected `standard` Gamepad API pad plays
  (A B X Y L1 R1 L2 R2 as bits 4 5 8 9 10 11 12 13, SELECT 8 and START 9 as bits 7 and 6, buttons 12..15 the D-pad), its four axes go through the
  4.1 deadzone formula, and the left stick still sets the D-pad bits past 12,000. Optional pointer-lock mouse look (off by default, `ep.mouseLook`)
  adds `round(movement * 4)` to the right stick, the left button is R2 and the right button L2. The frame loop calls `_ec_tick_ex` when the module has it.
- **Tap latch:** `held = keyboardBits | OR(pointerBits)`; every press event also does `latched |= bit`;
  each tick sends `held | latched`, then `latched = 0`.

#### 4.B.7 Main loop (pinned)

```js
let acc = 0, last = performance.now();
function frame(now) {
  acc += Math.min(now - last, 250); last = now;
  const t0 = performance.now();         // when this callback started doing work
  let steps = 0;
  while (acc >= 1000 / 60 && steps < 4) {
    if (canTick()) {                    // loaded, not paused, not trapped, not idle, document visible
      const rc = safe(() => M._ec_tick(held() | latched)); latched = 0;
      afterCall();                      // drain audio (2.8), log (2.11), persist saves if dirty (2.10)
      if (rc === 1) onTrap();
    }
    acc -= 1000 / 60; steps++;
    if (performance.now() - t0 > 8) { acc = 0; break; }   // a heavy cart runs at most one tick per frame:
  }                                                       // the editor on the same thread stays responsive
  if (steps === 4) acc = 0;             // a long stall drops time instead of spiralling
  if (steps) renderer.draw(framebuffer());
  requestAnimationFrame(frame);
}
```

The 8 ms cut-off is checked after each tick, so every frame that owes a tick runs at least one. A legal cart near
the 2,000,000-unit budget costs about 30 to 60 ms per tick (wasm EH) or about 800 ms (wasm2js), twice the figures measured at 1,000,000 units (15 to 30 ms and about 400 ms); it then runs slower
than 60 Hz instead of stalling the page for 4 ticks per frame. LAST EMBER costs about 0.14 ms per tick (wasm EH,
max 0.55 ms) and 0.58 ms (wasm2js, max 2.7 ms), so it never reaches the cut-off.

`document.hidden` stops ticking and suspends audio; on return `last = performance.now()`, audio gets one `resume()`
(the gesture handlers go back on, 4.B.12). Pause stops ticking
but keeps drawing (HTML "PAUSED" overlay). A perf readout on the right of the status bar shows
`ec_stat(1)` units per tick (as `48k u`) and JS-measured ms per tick, updated 4 times a second. The status text of a successful load or hot swap carries the compiled size in ops after the compile time (`. 32.5k ops`, `ec_stat(14)`; after "restarted" on a crash reboot), and the compile and hot-swap log lines add the exact ops and literal bytes (`ec_stat(15)`); both are left out while `ec_stat(14)` is 0. The user picked this over a separate status-bar readout (2026-12-10).

#### 4.B.8 Editor (`editor.js`)

Interface: `EP.Editor.create(root, { onChange(src), onCompileNow(), onReset(), onEscape() }) ->
{ getValue(), setValue(src), setDiagnostics(records), setTrap(line, msg), clearTrap(), focus(),
jumpTo(line, col), insertAtCaret(text) }`.

- DOM: `.ed > .ed-gutter + .ed-view > (pre.ed-hl + div.ed-marks + textarea.ed-in)`. The `pre` and the
  `textarea` share font (JetBrains Mono, fallbacks), size (13.5 px at >= 600 px wide; 16 px below 600 px so
  iOS does not zoom on focus), `line-height: 20px` (22 px below 600 px), `tab-size: 4`, padding and
  `white-space: pre`. The textarea has `color: transparent`, a visible
  `caret-color`, `spellcheck=false autocapitalize=off autocomplete=off autocorrect=off wrap=off`. On the
  textarea's `scroll`, translate the `pre`, the marks layer and the gutter (Y only) to match.
- Highlighting (regex tokenizer, stateful across lines for block comments and raw strings): classes `kw`
  (`if else while do for switch case default break continue return match in`), `decl` (`let mut const
  global struct enum fn defer`), `type` (`bool i8 i16 i32 i64 u8 u16 u32 u64 f32 f64 void`), `ann`
  (`@entry @on_tick @on_reload @event`), `str`, `num`, `com`, `nat` (any 2.5 native name), `const`
  (`[A-Z][A-Z0-9_]+`). Colours in `console.css` (dark/light): kw `#ffb53d`/`#b3420e`, decl `#f47b1b`/`#c2410c`,
  type `#4b9bc9`/`#1f6f9e`, str `#e6cf8a`/`#8a6400`, num `#ff8c5a`/`#c2410c`, com `#71819a`/`#6b7a8f` italic,
  nat `#dde5ee`/`#111827` 600, ann `#d4401c`/`#b91c1c`, const `#a5b2c4`/`#334155`. These are the nine
  theme tokens `--hl-kw --hl-decl --hl-type --hl-str --hl-num --hl-com --hl-nat --hl-ann --hl-const` (dark value
  first above), declared in all four colour blocks of 4.B.1; the highlight classes read only the tokens.
- **Sprite swatches:** inside a raw string whose non-blank lines all match `^\s*[0-9a-fA-F.]+\s*$`, each hex
  digit renders with its palette colour as the background (digit drawn in a contrasting colour at 60%
  opacity), `.` dim. Pixel art reads as pixel art while editing.
- Re-highlight the whole text on each input if it takes under 4 ms for the 720-line cart (measure with
  `performance.now()`); otherwise re-highlight only the changed line range plus block-state carry.
- Editing: Tab / Shift-Tab indent or dedent the selection through `document.execCommand('insertText')` (so
  native undo works) with a `setRangeText` fallback; block edits over 40 lines or 4000 characters use
  `setRangeText` and clear undo history (accepted 2026-12-07; stated in the editor hint). Measured on Chrome
  (2026-12-08): a 41-line `insertText` blocks the main thread for about 160 ms, and a bare textarea doing the
  same call takes about 130 ms, so the cost is the browser's. That one-off stall on an explicit block edit is
  accepted in exchange for keeping undo; lowering the threshold to 10-15 lines still costs about 55 ms.
  Re-highlighting is
  coalesced to at most once per animation frame, so a multi-line `insertText` that fires one `input` event
  per line costs one highlight, not one per line; Enter keeps indentation (+4 spaces after `{`); `}`
  dedents; Ctrl/Cmd+/ toggles `//`.
- **Errors inline:** take the error records (kind in `ERROR_KINDS`, 2.14; `warn` records never reach the
  gutter, they go to the Log only), keep the first per line, convert the byte column to a
  UTF-16 index by walking the line. Gutter: an 8 px FLAME dot on error lines, an amber triangle on the trap
  line. Line tint `color-mix(in srgb, var(--accent) 12%, transparent)`. A wavy underline under the token at
  the column (the `\w+` run, or one character). **One message bubble** in the marks layer under the first
  error line (above it if the caret is on that line) showing `line 4:5 · <message>` and the hint on a second
  line, with previous/next arrows through the errors. Records with line 0 go only to the status bar and Log.
- **Friendly hints** (`EP.Editor.hintFor(msg, cartFnNames) -> string|null`, the only hint logic):

  | message regex | hint |
  |---|---|
  | `missing native 'string_` | "There are no strings or f-strings on this console: draw numbers with `cursor(x, y); num(v)` or `numz(v, digits)`." |
  | `unknown function '(\w+)'` | "Did you mean `<name>`?" (Levenshtein <= 2 over native names and the cart's `fn` names, case-insensitive), else "See Console API." |
  | `expects (\d+) arg` | show the native's signature and description from the cheat-sheet table |
  | `suffix` | "Write `5 as u8`, not `5u8`." |
  | `cast from 'bool'` | "Use `b ? 1 : 0`." |
  | `must be an array literal` | "Pass the raw string straight to `sprite(...)` inside a function." |
  | `cannot be called by the host` | "`@entry`, `@on_tick` and `@on_reload` take no parameters and return nothing, an integer or a bool." |
  | `coroutines are not available` | "`yield` needs coroutines, which the console does not have: keep state in globals and advance it each tick." |
  | `same-type operands` | "Cast one side with `as`; integer literals are i64." |
  | `budget exceeded` (trap) | "This frame ran more than 2,000,000 steps: an endless loop, or too much drawing?" |
  | `stack overflow` (trap) | "Recursion deeper than 256 calls." |
  | `bounds` (trap) | "An array index was outside the array." |
  | `division by zero` (trap) | "Divided by zero." |

#### 4.B.9 Hot-reload UX, toolbar and status (pinned behaviour)

- Every editor `input` restarts a **450 ms** debounce, then `load(src, keepState ? 0 : 1)`. Ctrl/Cmd+Enter
  and Ctrl/Cmd+S compile now; Ctrl/Cmd+Shift+Enter is Reset. The compile runs between frames (JS is single
  threaded), so the swap is atomic between ticks. Before any cold load the page calls `ec_set_seed` (2.9).
- Result handling (status-line texts, with `·` as the separator):
  - `0` FRESH: `restarted · build #<id> · <ms> ms · <ops> ops`
  - `1` PRESERVED: `hot-swapped · build #<id> · <ms> ms · <ops> ops · kept <k>` + ` · new <a>` if a > 0 + ` · reset <r>:
    <names>` if r > 0, each name a link that jumps to its declaration (from the `reset` records).
    If `r > (k + r) / 2` add "most state was reset: press Reset for a clean start".
  - `-1`: `<n> error(s) · still running build #<id>` (or `· nothing running yet`); errors go to the editor.
  - `-2`: if `ec_stat(12) != 0`, the trap overlay (below); if `ec_stat(12) == 0` (a declined entry; status
    IDLE), the status line `@entry declined to start` and no overlay. The declined notice arrives as a `warn`
    record (2.12), so it goes to the Log, never to the editor gutter.
  - IDLE after a successful load: `idle · add an @on_tick function to run every frame`.
- Status chip (left of the status line): `LIVE` (accent), `ERRORS` (amber), `TRAP` (red), `PAUSED`, `IDLE`,
  `STOPPED` (the console crashed twice within 2 s and waits for Reboot, 4.B.10; LED off).
- **Keymap info button** (user request, 2026-12-07): a small round `?` button on the handheld shell (inside
  the element that keeps game keys live, so clicking it never steals the keys) opens a keymap card on hover,
  keyboard focus, click or tap; Esc, a second click/tap or a click outside closes it. It lists: D-pad =
  arrows or W A S D; A = Z, J or Space; B = X or K; START = Enter; SELECT = Shift; on touch screens, the
  on-screen buttons; and the editor keys (Tab / Shift-Tab indent, Ctrl/Cmd+/ comment, Ctrl/Cmd+S compile now,
  Esc back to the console). Theme tokens only, no horizontal scroll at 375 px, never covers the editor.
- **Status line `reset` names:** at most 32 `reset` records arrive (2.13); when `ec_stat(9)` is larger, append
  `and <n> more` (plain text, not a link).
- **Trap:** stop ticking (never re-trap 60 times a second), LED blinks red, the screen overlay shows
  `TRAP · <message>` and `line <L>` (link to the editor) with **Resume** (only when `ec_stat(12)` is 2 or 3)
  and **Reset**; the editor marks the trap line from the `trap` record; the hint appears. Editing to a fixed
  source hot-swaps and clears the trap automatically.
- **Toolbar:** cart picker (LAST EMBER, HELLO; each cart keeps its own draft and saves), Saves (after the cart picker; opens the Saves panel), Run/Pause, Reset,
  Keep state (checkbox, default on), Screen (a picker: Off, Crisp, Soft LCD, Warm glow; Floor; Calm), Sound (mute toggle + volume slider), Copy code, Revert to
  original (in-page confirm: "Replace your edits to <cart> with the original? This can't be undone.").
- **Reset button:** `load(editorText, 1)`; if that returns -1, call `ec_reset()` (restart the last good build)
  and keep the errors shown.
- **Cart switch:** persist the current draft and saves (unless another tab replaced them: 4.B.14 guard), write the new cart's saves into the slots, cold-load
  the new cart's draft (or its original from `ec_cart_src_*`), put its text in the editor.
- **Persistence keys:** `ember-pocket:v1:draft:<cartId>` (source, saved 1 s after the last edit),
  `ember-pocket:v1:saves:<cartId>` (2.10), `ember-pocket:v1:saves-prev` (a save file of what the last import, clear or
  put-back replaced, with a `change` field), `ember-pocket:v1:saves-stamp:<cartId>` (a token renewed whenever the
  panel replaces that cart's saves; the stale-tab guard), `ember-pocket:v1:prefs` =
  `{"cart":"last_ember","keep":true,"fx":true,"muted":false,"vol":0.7}`. A boolean `music` (default true) is
  saved with them; it belongs to `?mfirst=1` (the Music switch), and without that parameter it has no effect.
- Boot order: create the module (4.B.2), read prefs, write the cart's saves into `ec_saves`,
  `ec_set_seed`, `load(draft || original, 1)`, start the loop. If the saved draft fails to compile, load the
  original cart and keep the draft text in the editor with its errors shown.
- **Hung-compile guard** (2026-12-07): before every `ec_load` (boot or edit) write
  `ember-pocket:v1:compiling` = `{"cart":<id>,"len":<n>,"hash":<FNV-1a of the source>}` and remove it when
  the call returns. At boot, if the key is present and the saved draft for that cart has the same length and
  hash, the draft is assumed to hang the compiler: move it to `ember-pocket:v1:stuck:<cartId>` (never
  deleted silently), boot the original cart, and show a notice with a **Restore stuck draft** action (puts the
  text in the editor without auto-compiling until the next edit or Ctrl+S). Remove the marker either way.
  Restore rules (final review, 2026-12-08; `putInEditor` in `app.js`):
  - **Nothing written is lost silently.** Before any text replaces the editor's, pending keystrokes are saved; the
    replaced text goes to `ember-pocket:v1:prev:<cartId>` unless it equals the cart original, the incoming text or
    the stuck copy. A real older backup is appended below a `// ---- older backup ----` line, never overwritten.
    The Log offers **Restore my earlier edits** (a swap: the text it replaces is kept the same way).
  - **Stuck text never compiles by itself.** Whenever text equal to the stuck copy enters the editor (Restore, a
    swap, any link), it is held uncompiled and not saved as the draft until an edit or Ctrl+S; it never enters a
    backup. The stuck key is removed when that text's compile returns (with or without errors: it no longer hangs).
    Revert clears the pending state first, so it never removes the stuck key.
  - **Log links are bound to their text.** Restore and Discard compare the stored key with the text the line was
    written for; on a mismatch they change nothing and say the line is out of date. A link for another cart
    switches carts the way the cart picker does (saving that cart's edits and saves first).
  - **Discard** asks once in the page: the confirming click counts only 500 ms or more after the first, and the
    link disarms after 4 s. Keyboard activation works.
  - Ordinary restored text is saved as the draft at once (not at the next 1 s timer).

#### 4.B.10 Abort recovery (pinned)

Every call into the module goes through `safe(fn)` (try/catch). On a throw (wasm `RuntimeError`, `Aborted`,
JS `RangeError`):

1. stop the loop; show "console crashed, rebooting" on the screen;
2. create a fresh instance with the same factory;
3. write the current cart's saves into the new instance;
4. cold-load the **last source that loaded successfully**;
5. resume the loop.

At most one reboot per 2 s. If a second crash comes within 2 s, stay stopped, show the error with a
"Reboot" button, and keep the editor text untouched.

#### 4.B.11 Dev mock (`web/console/dev/mock_console.js`)

Defines a global `createEmberConsole()` returning a Promise of an object that implements **every** export
in 2.15 over its own `HEAPU8` (`new Uint8Array(1 << 21)`), `HEAP32` (same buffer) and
`UTF8ToString(p, len)` (TextDecoder). Behaviour: draws a palette test card (16 bars) with a square moved by
the d-pad; A queues a `tone`, B calls "save" (sets slot 0, dirty); a source containing the text `ERROR` fails
with a `parse` record at that line and column; a source containing `TRAP` traps 60 ticks after loading with
a `trap` record at that line; two placeholder carts (`last_ember`, `hello`) with short sources. It exists so
B can build and check every UI flow before A's module exists. It is never loaded without `#mock` and is never
published.

#### 4.B.12 Audio (`audio.js`)

Interface: `EP.Audio.create(opts) -> { unlock(fresh), play(events: Int32Array, frame, musicFrom), clock(), setMuted(b), setVolume(v), suspend(), resume() }`; `unlock(true)` drops the context and builds a new one.

- At boot `app.js` adds one handler to `window` for each of `pointerdown`, `pointerup`, `touchend`, `click`
  and `keydown`, with `{ capture: true, passive: true }`. Each event calls `unlock()`: create the
  AudioContext if there is none, then `ctx.resume()` (both in try/catch). The handlers come off while
  `ctx.state === 'running'` and go back on whenever the context stops running (`suspended`, `interrupted`,
  `closed`) and whenever the page comes back (visible, `pageshow` with `persisted`, window `focus` while visible, the
  end of an interruption); the code tries `resume()` once on a return, without a gesture. A closed context is
  replaced, and a context whose clock stood still is replaced, only inside a gesture (never in `play()`, never on a
  timer). After a return the first gesture 1 s or more after the context runs again compares the clock with wall
  time (a quarter or less: build a new context; one renewal per return; a gap over 10 s judges nothing). On iOS
  WebKit the clock check is replaced by a rule: the first gesture after a return always builds a new context, once
  per return, with no wait and no clock test (`renewOnReturn`: an iPhone, iPad or iPod user agent, or
  `MacIntel` with more than one touch point and WebKit's `ongesturestart`, which keeps desktop Chromium's touch
  emulation out). The user reported (2026-12-10, an iPhone with Safari) that after the
  page sleeps no "tap to enable sound" note shows, so the context says `running`, and only a reload brings the
  sound back; WebKit has contexts that say `running` and are silent, including with a moving clock (WebKit bug
  283419), which a clock check cannot see, and ones with a frozen clock (bugs 263627, 276016). A touch
  `pointerdown` is not activation there, so the new context resumes on the `touchend` or `click` that follows
  (the handlers stay on until it runs). A return is visible, `pageshow` with `persisted`, focus while visible or the
  end of an interruption; boot is not a return. (On phones a touch `pointerdown` does not count as user activation; `pointerup`,
  `touchend` and `click` do, so the first tap on a console button unlocks sound.) The Sound control's click
  also calls `unlock()`; while the note is up, or on the first press after a return with `renewOnReturn` (the
  context says `running` there, so no note shows), it only unlocks and does not flip mute. While the state is not
  `running` after a gesture, the Sound control shows "tap to enable sound".
- Graph: voices to a master `GainNode` (`volume * 0.6`, default volume 0.7) to a `DynamicsCompressor` to the
  destination.
- For each record (2.8) at `t = ctx.currentTime + 0.012`, `dur = ms / 1000`:
  - square/triangle/saw: `OscillatorNode` of that type; pulse 25%: a `PeriodicWave` built once from
    `b_n = 2/(n*pi) * sin(n*pi*0.25)`, n = 1..32 (real part zero); noise: a looping 1 s white-noise
    `AudioBuffer` (built once) with `playbackRate = clamp(f/440, 0.05, 4)`, through a `BiquadFilter` lowpass at
    `min(f*6, 12000)`.
  - pitch: `setValueAtTime(f0, t)`; if `f1 != f0`, `exponentialRampToValueAtTime(f1, t + dur)` (noise ramps
    the playback rate).
  - envelope: gain 0, linear ramp to `(vol/15) * 0.25` at `t + 0.003`, hold until `t + 0.7*dur`, then
    `exponentialRampToValueAtTime(0.0001, t + dur)`; `stop(t + dur + 0.02)`.
  - at most 8 voices (stop the oldest). Two options, off by default (plan_MUSIC_KIT 2.7, 11.2). `?even=1`: `app.js`
    passes the console's frame counter for tick calls only, and a record starts at `anchorT + (frame - anchorF) / 60`
    (re-anchored when that time is in the past, more than 100 ms ahead, or the frame went backwards); only the voices
    still sounding at the new start count toward the 8. `?mfirst=1`: `app.js` passes `ec_audio_music()` as `musicFrom`;
    when a ninth voice starts, the oldest music voice is stopped if one sounds (a new music note finding eight
    effects is itself stopped), else the oldest voice; the toolbar's Music button (`#btnMusic`, hidden without the
    parameter, text `Music` or `Music off`, `aria-pressed` true when off) drops the music records and leaves the
    cart's own sounds. With neither option the calls are exactly those of the text above.
- Tab hidden: `suspend()`; visible: one `resume()` and the gesture handlers on (4.B.12).

#### 4.B.13 Done when (B)

- [ ] `for f in web/console/*.js web/console/dev/*.js; do node --check "$f"; done` passes.
- [ ] `grep -nE 'alert\(|confirm\(|prompt\(|window\.open\(' web/console/*.js` finds nothing;
      `grep -noE 'https?://[^" )]*' web/console/index.html web/console/console.css | grep -v 'https://fonts.googleapis.com/css2'`
      prints nothing (so no `xmlns`, no preconnect, no stray URLs; 4.B.1);
      `grep -c 'fonts.googleapis.com/css2' web/console/index.html` prints 1;
      `for f in web/console/*.js web/console/dev/*.js; do n=$(LC_ALL=C tr -d '\11\12\15\40-\176' < "$f" | wc -c); [ "$n" -eq 0 ] || echo "NON-ASCII $f"; done`
      prints nothing (the `tr` form, because the agent shell's `grep` may be the UTF-8-aware ugrep, which passes a
      `[^[:print:]]` check vacuously).
- [ ] Theme blocks: `grep -cE 'data-theme="?(light|dark)"?\]' web/console/console.css` is at least 2,
      and each of the four colour blocks of 4.B.1 defines every 4.B.4 token and every `--hl-*` token (check by
      listing the `--` names per block).
- [ ] **Browser checks.** If the Browser pane (or another browser tool) is not available to B, report every
      item below as **deferred to integration** and stop after the node and grep checks above. Otherwise:
- [ ] Serve: `python3 -m http.server 8765 -d web/console` (from `REPO/`, run in the background), open
      `http://127.0.0.1:8765/#mock` in the Browser pane:
      shell renders in dark and light (`resize_window` colorScheme), and also with the OS scheme dark plus
      `document.documentElement.dataset.theme = 'light'`, and OS light plus `'dark'` (every token switches;
      no mixed colours), keys and on-screen buttons light up and
      move the square, the `ERROR` and `TRAP` flows show inline errors, the LED states and the overlay,
      every Screen look renders, `#no-webgl` uses the 2D path, no console errors, and at the mobile preset (375 px)
      `document.documentElement.scrollWidth <= innerWidth` and the touch controls work.
- [ ] Once `web/console/ember_console.js` exists (A's output): `http://127.0.0.1:8765/` shows the LAST EMBER
      title within 2 s, plays with the keyboard, a body edit hot-swaps with "kept", a syntax error marks its
      line while the game keeps running, and the best score survives a page reload. If the file is still
      absent when everything else is done, report this item as **deferred to integration**. B never builds
      the module and never copies a prototype module into `web/console/`.
- [ ] Reset the viewport to desktop afterwards; stop the server.
- [ ] **Save files (4.B.14).** Node and grep: `bash tools/check_console_web.sh .` exits 0;
      `node console/tests/saves_logic_test.cjs .` prints `saves_logic_test: PASS`;
      `git diff --quiet -- console/core console/carts` exits 0 (page-only change); `src="saves.js"` appears once, above
      `app.js`; `grep -n 'persistSaves()' web/console/app.js` lists only the definition and three guarded call sites;
      `grep -n 'localStorage' web/console/saves.js` prints nothing; `createObjectURL` appears in `app.js` only in the
      export handler and `storage.persist()` only in the keep button's handler. Browser items: 5.5 step 7.

#### 4.B.14 Saves panel: save files and persistent storage (2026-12-08)

Why: saves live in localStorage, which belongs to one origin (2.10). A user who moved to a new port or preview
address saw the progress "wiped"; it was most likely still at the old address (confirmed by opening that address).
Nothing in the repo history or the current `app.js` deletes a saves key. The page-only fix is a **Saves** panel
(`<details id="savesPanel">` before Log, plus a toolbar **Saves** button after the cart picker). The pure logic is
`web/console/saves.js` (`EP.Saves`: build, read, plan, names; no DOM, no storage, no clock), tested by
`console/tests/saves_logic_test.cjs` and run by `tools/check_console_web.sh`. No change to `console/core` or the carts.

- **Actions:** Export save file; Import save file; Clear (cart) saves; Put back previous saves; Copy or paste save
  text (the same file as text, for framed copies that block downloads or file pickers); Ask the browser to keep saves
  (`navigator.storage.persist()` from its click only; `persisted()` at boot decides whether the line shows;
  `estimate()` is not used, because a cart's slots are under 1 KB). One line says saves belong to this browser at
  this address; with nothing saved it adds a hint that saves made at another address are still there.
- **Format (version 1)**, file `ember-pocket-saves-YYYY-MM-DD-HHMM.json`, ASCII:

  | Field | Written as | Read rule |
  |---|---|---|
  | `format` | `"ember-pocket-saves"` | must equal this |
  | `version` | `1` | whole number >= 1; `> 1` is the newer-format error. Bump only for a change an older reader would misread |
  | `saved` | ISO time (UTC) | optional; cut to 64 chars, non-printable become `?`; shown as local `YYYY-MM-DD HH:MM` |
  | `change` | only in the page's own previous-saves copy: `import`, `clear`, `put-back` | optional; ignored on import |
  | `carts` | non-blank shipped carts, page order | array of at most 64 |
  | `carts[].id` | cart id | `^[a-z][a-z0-9_]{0,31}$`; a duplicate is an error |
  | `carts[].title` | page title | ignored |
  | `carts[].slots` | int32s, trailing zeros cut | array of at most 64 whole numbers in -2147483648..2147483647 |

  ```json
  { "format": "ember-pocket-saves", "version": 1, "saved": "2026-12-08T14:03:11.000Z",
    "carts": [ { "id": "last_ember", "title": "LAST EMBER", "slots": [499] } ] }
  ```

  The file holds no host or address. Reading is strict and all or nothing (one bad entry rejects the file); a BOM is
  removed, `1e3` reads as 1000, unknown fields are ignored, at most 65536 chars (`File.size` is checked before
  reading). Errors are shown as `Could not import <name>: <error>.` with these `<error>` texts:
  `it is not text`; `it is too big to be a save file (over 64 KB)`; `it is not a save file (not valid JSON)`;
  `it is not an Ember Pocket save file`; `its format version is missing or not a whole number`;
  `it was made by a newer Ember Pocket (save format N); this page reads format 1`; `it has no list of carts`;
  `it lists more than 64 carts`; `cart entry N is not an object`; `cart entry N has a bad cart id`;
  `it lists ID twice`; `ID: its slots are not a list`; `ID: more than 64 slots`;
  `ID: slot J is not a 32-bit whole number` (J is 0-based).
- **Import** replaces, per ticked cart, the whole array; unticked carts and ids the page does not ship are untouched
  (unshipped ids are named in the message). It asks first (a question inside the panel, never `alert`, `confirm` or
  `prompt`) when a row replaces non-blank saves here or is the running cart; every row has a checkbox, all ticked,
  and Replace is disabled while none is ticked. Otherwise it applies at once.
- **Put back previous saves** swaps back what the last import, clear or put-back replaced (one copy, `saves-prev`,
  written before every change). It always asks, lists every row without checkboxes (a partial put-back would drop the
  unticked carts' copy) and shows the date and kind of the change.
- **Restart rule.** After a change to the running cart: `writeSaves(cartId)`, note the stamp, seed, `ec_reset()`
  (restarts the last good build cold, so `@entry` reads the new slots), then the usual result handling. Never
  `coldLoadCart` (it reloads the editor) and never `compile` (it would compile held stuck text). Nothing is
  persisted from the heap first: the module's slots are older than the new ones. The log text after `ec_reset` and
  before `afterCall` supplies up to two lines shown as `<T> said: ...` (HOMEFIRE traces `save: not readable, starting
  a new home` for a save it rejects). Export reads storage only (storage is current after every module call).
- **Stale-tab guard.** Each tab keeps `savesStamp`, the value of `saves-stamp:<cartId>` when storage last went into
  its module (cold load, reboot, restart). Every write of the running cart's saves (`afterCall`, cart picker,
  `putInEditor`) first checks `savesFresh()`; if the stamp changed, the write is skipped and the tab restarts its cart
  from storage (`queueAdopt`), and a `storage` listener does the same at once. Not covered: tabs running a page from
  before this change; the questions say to close or reload other tabs first.
- **Text path:** nested `<details>` **Copy or paste save text**, with the same `read`/`plan`, question and 65536 cap.
- **Storage health:** `savesDurable()` is false when localStorage is absent or a saves key is in `memOnly`; the address
  line and summary then say saves last only until the page closes, and the keep line is hidden.
- **Robustness:** the panel works only when `EP.Saves` and every panel element exist (`SAVES_UI`); a cached old
  `index.html` or an artifact copy without `saves.js` boots with the panel hidden.
- **Copy** is pinned by the implementation (`index.html`, `app.js`); the summary reads `(nothing saved at this
  address)`, `(HOMEFIRE, LAST EMBER)` or `(kept only until this page closes)`; the Log records each action as an `ok` line.
- **Test hook:** `EP.App.step(bits, n)` runs ticks through the frame loop's own path (ignoring pause and page
  visibility); a background tab never ticks. `EP.App.savesText()` returns the export text.
- **Cart rule:** a shipped cart that changes its save layout must read the old layout (migrate) rather than discard
  it, because a save the cart rejects is zeroed by the next new game.
- My carts (4.B.17) are carts of the page, so the panel, the save file (`MAX_CARTS` counts them) and Put back cover them; a save file that names a
  `my_` cart the visitor does not have is skipped like any unknown cart.
- Out of scope: code drafts in the save file, cloud sync, saving HOMEFIRE progress since its last autosave.

#### 4.B.15 Embed mode (2026-12-11)

The page can be framed by another site (the portfolio's project card and project page). `embed=1` turns the mode on; `cart=<name>`,
`view=game|code`, `shell=1`, `muted=1`, `link=0` and `frame=WxH` are read only then (parameters and defaults: `web/console/README.md`, Embedding). `embed`
is on for 1, true, yes, on or a bare `embed`. A plain `?cart=<name>` on the normal page opens that cart, which is what the open link uses.

- **Parsing and layout are pure** (`web/console/embed.js`, tested by `console/tests/embed_test.cjs`). The cart is looked up in the list the
  module reports, never in a list in the page, so a new cart needs no change here. An unknown name falls back to the first cart with a
  visible note and a Log line.
- **Nothing touches storage:** `store.ls()` returns null in embed mode, so prefs, drafts, saves and the compile marker live in memory only and the
  page's own prefs and drafts are neither read nor changed.
- **No phone shell:** `EP.Phone.create` is skipped, so a card-sized frame never enters app mode, and the boot-time focus on the shell is
  skipped so the frame does not take focus from its parent. The width media rules of 4.B.3 would still apply to a narrow frame, so the embed
  rules sit under `html.embed`, which outranks them where both set a property, and the shell width is set from `layoutEmbed()` in app.js.
- **Layouts** (`html.embed-game`, `embed-side`, `embed-stack`): game only fills the frame; the code view puts the editor beside the screen
  when the frame is at least 1.25 times as wide as tall, below it otherwise, and tries the other when the first has no room. Room means the
  screen at one device pixel per cell plus an editor of 320 by 120 after about 130 px for the toolbar, tabs and status bar; with none the
  frame shows the game only. The screen is a whole number of device pixels per cell, its box rounded up to a whole CSS pixel because the
  renderer measures integers. The toolbar stays on one row, and drops Find, Undo, Redo and Revert when the editor is under 640 px wide.
  The frame is always the iframe's own size (`frame=` only applies outside an iframe). The page never scrolls.
- **Open link:** "Open in Ember Pocket" opens `?cart=<id>` on the full page in a new tab, over the screen on hover in the game view and in
  the status bar in the code view; hidden in tiny frames and by `link=0`, since a sandbox without `allow-popups` blocks it.
- **Sound (2026-12-11, changed):** independent of the embed mode: on as on the normal page, `muted=1` (true, yes, on) starts it off, `muted=0`
  still accepted. The existing audio wake starts it on the first click, tap or key inside the frame, also in a cross-origin sandboxed iframe.
  In the bare game view the Sound button sits over the screen, hidden until hover (always shown on touch screens) and not at all in a frame
  under 360 by 240.
- **Whole handheld (`shell=1`, also full, true, yes, on):** `html.embed-shell` keeps the shell body, stripe, controls and grille, and
  drops the "?" keys button and its card (the card does not fit a frame) and the brand block: the Ember Pocket wordmark moves into the
  bezel stripe, and the controls block is shorter (Sound and Full page above the d-pad, START and SELECT between the d-pad and A and B).
  The speaker grille is shorter and sits further in (bars 9u tall, 2u from the right and 0.75u from the bottom of the controls) so that
  every bar, rounded ends included, stays inside the 25u corner arc with at least 0.5u to spare.
  `EP.Embed.plan(view, w, h, dpr, shell)` sizes the handheld from the screen: the most whole device pixels per cell such that the handheld
  (screen box / 0.792 wide, at most 1.33 times that tall, 12 px margins: the 2x step needs a 564 px frame, the 1x handheld 296) fits;
  game view centres it on the page's own background, code view puts it beside (wide) or above (tall) the editor. Frames too small for a
  screen of 160 px, or a code view with no room for handheld and editor, fall back to the bare plan, so a card that asks for `shell=1` still
  gets its screen. Sound and the open link sit in a row above the d-pad (the link reads "Full page"), or in the toolbar and status bar in the
  code view.
- **Check:** `tools/page_check/embed_check.mjs` frames the page from a same-origin parent with `sandbox="allow-scripts allow-same-origin"
  tabindex="-1"` at 1280x720 scaled to a 320x180 card and at 320x180 and 400x225 unscaled, and with `allow="clipboard-write; fullscreen"`
  at project sizes, including short, narrow and fractional-ratio frames. It seeds localStorage first and asserts it is unchanged
  afterwards, also after typing in the editor, and that the keys still reach the console after a click on Sound. Its shell frames check
  the handheld's size, place and parts, the buttons holding the console's input bits with a mouse and a touch, no two hit areas
  overlapping, the START and SELECT labels clear of the shell's edge, and every painted control (each grille bar as a rotated rectangle
  with rounded ends, the pills, A, B, the d-pad arms, the labels) inside the shell body's rounded outline, corner arcs included, the
  grille bars with 0.5u to spare (`tools/page_check/shell_outline.mjs`); it also runs WARMLINGS in the handheld and loads each embed with
  nothing stored to assert that localStorage still has no key, with and without `shell=1`. Its sound section frames the page from a second
  origin in a browser that lets sound start only after a click and reads sound on after the first click, off with `muted=1`, and no
  storage written.
- **A cart in the fragment (4.B.17).** `?embed=1&view=game#share=...` runs the shared cart instead of `cart=`, in the same memory-only mode: nothing is
  stored and the code view is editable in memory. "Open in Ember Pocket" then carries the fragment to the full page, which opens it as a preview.
  A payload that does not check out shows the embed note ("This shared cart could not be opened: ...") and the default cart.
- Later, not built: embedding by market game id once a market backend exists.

#### 4.B.16 The editor's tools across the files of a cart (phase F3, 2026-12-11)

A cart of two or more files (tabs, `cart_bundle.js`, `cart_files.js`) keeps the tools of the one-file editor, and each now looks at every file.
`EP.Sym.setCartSource(fn)` is the one seam: `fn()` returns `{ active, entry, files: [{ path, text }] }` (null for one file; the active file's
text is the editor's), and `app.js` supplies it from the session. A cart of one file takes the old code path unchanged.

- **Symbol index.** `EP.Sym.indexFor(text)` indexes the active text as before (`syms`, `bodies`, `toks`, `starts` are the active file's, so
  everything that works on offsets is untouched) and adds `all` (the symbols of every file in cart order, each with `path`), `byName` with
  names from every file (the active file first) and `others` (`{ path, text, idx }`). Each other file is indexed once per text and kept per
  path, so an edit re-indexes the active file only. Offsets and lines of a symbol are in its own file.
- **Go to symbol, go to definition, Back.** The picker lists `all`, with the file beside the line for a row of another file (`util.ember:8`).
  Enter on it, F12 or Ctrl/Cmd+click on a use opens that tab (`openAt`) and puts the caret on the line; the status line reads
  `jumped to clamp (util.ember:8) - Back to main.ember:5` and the Back link returns to that file and line. `defAt` returns `path` and `line`
  for a function, global, const, struct, enum, enum member or struct field defined in another file.
- **Import lines.** F12 or Ctrl/Cmd+click on a line the bundler honours as an import (`EP.Nav.importAt`, the bundler's own `importRefs`)
  opens the file it names, with the same Back link. A name that is no file of the cart says so in the status line and goes nowhere.
- **Completion and hints.** Completion (names, types, struct fields after a dot, method sugar), signature help and the hover card use the
  names of every file, and the doc line of one defined elsewhere starts "in util.ember: ". The did-you-mean hint of an unknown function (the
  editor bubble and the trap card) reads function names from every file.
- **Sprite tool.** `usedIds` counts the sprite ids of every file, so a New sprite gets the lowest id free in the whole cart; a const id
  (`sprite(r"""...""", GEM)`) resolves through consts of every file; an id used twice names the other file (`also defined at art.ember line 10`).
  The byte budget is the size of the whole bundle (`EP.Sym.bundleExtra`: the other files and the import markers, kept while the other files stay the
  same), not the active text. Edits still go to the active file in one `ext.apply`.
- **Music panel.** The tune list is the active file's tunes, then those of the other files with their file name. Open on one of those shows its
  tab first, so Update in code writes into the file the tune lives in. A new tune name must be free in every file, and "start it" never adds a
  second `@entry` or `@on_reload`: with a hook or a music call in another file it places the tune without them.
- **Copy cart** (the Share menu's Copy section on the desktop, see 4.B.17; the phone's More menu; only for two or more files) copies the bundle the compiler is sent, markers included (a file no
  import reaches is not in it), so it
  runs as one `.ember` and a later import splits it again (`CartBundle.split`). Copy still copies the file on screen. Find stays per file.
- **Cost.** The index of four files with 4,000 lines in all, every file re-indexed (the worst case; an edit re-indexes one file): the median was
  3.2 to 8.3 ms and the best of 25 runs 2.1 to 3.2 ms, at a machine load of 8 to 17 shared with other jobs, so the 5 ms of the plan is met by the
  best runs and not by the median under load; an edit of one file takes about 1 ms. `ide_cart_files_test.cjs` prints the minimum, median and
  maximum with the load and, like every timing in `tools/check_console_web.sh`, does not gate on 5 ms (it guards only against 50 ms). The bundle
  byte count is computed once per change of the other files.
- **Checks.** `console/tests/ide_cart_files_test.cjs` (one section per tool, in `tools/check_console_web.sh`) and
  `tools/page_check/crossfile_check.mjs` (the real page on a three-file cart; pictures `f3_*.png`).
- **Constraints for the sharing work (phase F4; built, see 4.B.17).** A shared link or an imported file is untrusted: its text reaches the DOM only through
  `textContent`, file names go through `CartBundle.validName`, sizes are capped before decoding, nothing is sent anywhere, the cart is kept in the
  URL fragment (never the query), and a shared cart opens as a read-only preview that never replaces the visitor's drafts or saves without a choice
  ("Save as my cart"). The README names an iOS Safari 16.2 floor and `CompressionStream` arrived in Safari 16.4, so a share link must not depend on it:
  the link holds a plain encoding (base64url of the JSON) or a small inflate written in the page, and the page feature-detects.

#### 4.B.17 Sharing, import and export, My carts (phase F4, 2026-12-11)

A cart travels as text. Everything a link or file carries is untrusted, so it is decoded and checked by `web/console/cart_share.js`
(`EP.CartShare`, pure, tested by `console/tests/cart_share_test.cjs`), reaches the DOM only through `textContent`, and opens as a read-only
preview. The look of the menu lives in one section at the end of `console.css`, so another look can replace it.

- **Formats, one schema.** Project file `<slug>.cart.json` = `{ format: "ember-cart", v: 1, title, id?, entry: "main.ember", files: { path: text }, tabs?, active? }`;
  one `<slug>.ember` = the bundle the compiler is sent (a file nothing imports is left out; the project file keeps it); the link payload is the
  project without `id`, `tabs` and `active`. `readProject` is the one validator: 1 to 32 files, every name through `CartBundle.validName`, text
  only, `main.ember` present, at most 1,048,576 bytes and 65,536 lines in all (a link of newlines froze the editor, review round 1); unknown keys are
  dropped and the result is a fresh object. A decoded link's `id` is blanked: a link never names a cart of this browser. The test for a link in
  pasted text looks only at what stands before `#share=`, with groups that cannot overlap (the first version backtracked for seconds).
- **The link.** `<base>#share=1.<z|p>.<bytes>.<fnv1a 8 hex>.<base64url>`. `z` is raw DEFLATE, `p` plain; `bytes` is the length of the UTF-8 JSON and
  the check is the FNV-1a of those bytes (it catches a link a chat app cut, it is no signature). The cart is in the **fragment**, which a browser
  never sends to a server. Reading is synchronous and capped before it decodes: the fragment at most 65,536 characters, the declared size at most
  1,179,648, the inflate output stops at the declared size (a bomb stops there), then fatal UTF-8, `JSON.parse`, `readProject`. Each failure has
  one plain reason and nothing of a failed link is used. A shipped cart without edits shares as `<base>?cart=<id>`: the visitor gets their own draft.
- **iOS Safari 16.2.** `CompressionStream` arrived in Safari 16.4, so the page reads every link with its own `inflateRaw` (about 110 lines, tested
  against node's zlib at every level, fixed and stored blocks included) and never needs `DecompressionStream`. The no-compression path was run in
  Chromium with `CompressionStream` and `DecompressionStream` deleted; it has not run on a real Safari 16.2. `CompressionStream('deflate-raw')` is
  feature-detected and only used to make a link; without it the link is plain, about 3.6 times longer, and holds about 22 KB of source, so on
  Safari 16.2 and 16.3 the menu says a large cart "cannot be packed" and offers the file. Safari's own URL limit (reported at 64,000 to
  80,000 characters by secondary sources) is **not verified**: it is an iOS Simulator check, not run in this phase.
- **Size.** `LINK_MAX` is 32,000 characters for the whole link as made (base address included): up to 2,000 fits anywhere, up to 32,000 is a long link
  (some chat apps cut past 2,000), above that Copy link is disabled with the reason, no embed code is offered, and the file actions lead. Measured: HELLO
  1,037 characters, LAST EMBER 12,886, HOMEFIRE edited 74,242 (too big). The reader accepts up to 65,536, so the cap can double later.
- **Base address.** Top-level on http or https the page's own address, so a preview deploy shares preview links; framed (the claude.ai artifact) the
  constant `SITE` in `cart_share.js`.
- **The preview.** A link opens as cart id `#link`, which is no shipped, My cart or save id. Its keys (`draft:`, `fdraft:`, `files:`, `saves:`, `saves-stamp:`,
  `prev:`, `stuck:`) are routed by `store` into a memory map and never reach localStorage, whatever a tool forgets to check; it is not in `carts`, and
  `prefs.cart` never names it. The editor is read-only, file operations and Revert are hidden and refused, and a banner (the Code sheet, and a line in
  the phone's More sheet) offers **Save as my cart** and **Close preview**. Save as writes a new My cart (the slots saved while previewing go with
  it) and checks `store.durable` before registering; a name that clashes asks Replace (the old project is kept as `prev:<id>:cart` and offered back in
  the Log) or Save as a copy. The fragment is then removed with `history.replaceState` after the phone shell's sheets unwind, and the link is
  remembered as consumed so Back or `hashchange` does not reopen it; Back from the link closes the preview, and Forward back to a spent link clears
  the address and says it was closed. A link pasted into an open tab opens a preview after the cart on screen is saved. A link with no tab list opens
  a tab for every file (the first 8); the editor says why it is read-only (the Sprite and Music tools quote it), a key pressed in it pulses the
  banner and sets the status line, and the phone key strip stays hidden. Clear in the Saves panel while previewing touches only memory: the
  previous-saves copy is built from the visitor's own carts and left alone when the list is empty.
- **A link that hung the compiler.** The marker for cart `#link` is not cleared at boot: when it matches the incoming bundle nothing compiles, and
  the page offers **Run it anyway** and **Close preview**; `clearCompiling` puts the held marker back, so a reload shows the notice again. The
  marker is `ember-pocket:v1:compiling` = `{ cart: '#link', len, hash }` in localStorage while a preview compiles (no source, a length and a hash);
  the banner therefore says the preview's code is not kept, not that nothing is.
- **My carts** (`web/console/my_carts.js`). Id `my_<slug>` (it passes the save file's `^[a-z][a-z0-9_]{0,31}$`; a clash gets `_2`), title free text through
  `cleanTitle` (controls, bidi, zero-width removed, 48 units), registry `ember-pocket:v1:mycarts`; stored by CartStore like any cart, whose original is
  the empty text (Revert is hidden, the changed dot is off, a My cart that does not compile shows its errors instead of running an original). The
  registry moves to `bad:mycarts` when it does not parse, keys with no entry are listed as recovered, files are written before the entry and the
  entry is removed first. New cart starts from HELLO's code or a copy of the cart on screen; Rename keeps the id; Delete asks, offers Download
  project first, keeps the last deleted cart in `trash:my` and the Log and the status line offer Put back; only that cart can come back (`putBack(id)` checks the
  trash), and an older Put back link is marked "no longer kept" when a newer delete replaces the trash. Embed mode reads no storage, so My carts never show there.
- **Import.** File input or Paste (a link, a project file or source); the size is checked before reading (2,097,152). A project file's `id` clashes
  only with a cart of mine (a shipped cart's id and a link's id are ignored), anything else by the slug of the title against My carts; a title that
  equals a shipped cart's gets " copy". The choice is Import as a copy (listed first, with the focus) or Replace (an outline button): the project it
  replaces is kept, and a copy of the cart's saves goes to Put back previous saves (change `replace`) because the new code can write to them at once.
  The Log offers the kept project once, and the status line carries Restore the project. A refused file or paste is explained in the page's dialog.
  Dialogs sit at z-index 90, above every phone layer, so they work from the More sheet; a name field must not be blank for the primary button.
- **Embed code.** The iframe snippet is 480x432 (Game) or 1000x600 (Game and code) with `?embed=1&view=...[&muted=1][&shell=1][&link=0]` and the fragment; the title
  goes into an attribute escaped for `& < > "`. Sound on is checked by default and writes nothing (`muted=0` is never written), sound off writes `&muted=1`; Whole console
  (off by default) writes `&shell=1` and makes the frame 1280x720, the size the README recommends for the handheld in either view. No `sandbox`, no `tabindex`. A cart too big for a link cannot be embedded (no server to fetch it from).
- **Checks.** `cart_share_test.cjs`, `my_carts_test.cjs` (in `tools/check_console_web.sh`) and `tools/page_check/share_check.mjs` (the real page, both
  modules, a second empty profile for the links: read-only preview with storage compared byte for byte, Save as, conflicts, no `CompressionStream`,
  too big, a cut link, hostile links, injection through a title and code, `hashchange`, embed, the embed code (each choice's address and size, and the Whole console snippet loaded in a frame on another origin), downloads and imports back, the hung marker, `?cart=`,
  My carts, the phone sheets, review rounds 1 and 2 (conflicts after Rename, the menu at 980 x 800 and at 700 and 860 wide, a long title, a web address, the phone chip and notice): dialogs from the More sheet, hover contrast, put back after two deletes, Replace and the saves, Clear in a preview, a link
  of newlines, Back and Forward). Not run: Safari in the iOS Simulator, and the claude.ai artifact (downloads, file input, clipboard, `navigator.share`).
- **Toolbar layout B (decided 2026-12-12).** Share takes Copy's slot: `#btnCopy` and `#btnCopyCart` stay in the page (the phone's More sheet adopts them) and
  are not displayed in the desktop toolbar, and Copy code and, for several files, Copy whole cart are the first section of the Share menu (hidden on a phone,
  where the sheet keeps its own buttons). Both give the toolbar's "Copied" on their button. In the desktop toolbar Share's button holds a hidden "Copy", so its box is Copy's in any font and the toolbar wraps
  where it did on the build before Share: `share_check` puts Copy back in Share's slot on the same page and compares the row of every item at every width from 600 to
  1600 px in 1 px steps at 800 and 1000 px high, in the font the page loads (the web font when online); the same comparison with the system fallback font, against the
  build before Share, was run by hand on 2026-12-12 with no differences. The phone sheet's Share holds only its label, centred (`phone_check`, More and the landscape
  editor menu, light and dark). Below 980 px the menu anchors to the toolbar and spans its width. The menu is capped to the room below it and scrolls inside; opening it
  scrolls the page only when under 320 px is left below it and the menu is taller than that, so the whole menu is in the window with Share still visible (on a phone the menu opens after the whole button row). Focus stays on an embed
  choice just changed; moving focus out of the menu, or switching the cart, closes it; the link and the embed code keep the cart the menu was opened on.
  When the browser refuses the clipboard, the button says "Not copied", the Log says why, and Copy link and Copy whole cart show the text in a dialog with the
  focus in it and all of it selected. Tab and Shift+Tab stay inside any of the menu's dialogs.
- **Picker width.** `#cartPick` is capped at 14em with an ellipsis on the desktop toolbar, not in the embed (the phone More sheet picker fills its row), so one long My cart title does not widen the toolbar; the shared preview no longer adds
  " (preview)" to its option (the banner says it). Rendered widths 129 to 182 px, and 130 px at most in an embed's code view, so a long shared title does not squeeze Pause, Reset and Sound; this touches the same toolbar rows as the item above.
- **Titles.** One helper compares lower-cased titles across shipped and My carts. Save as and Import ask Replace or copy when a My cart already has that
  title (whatever id it was first given); a copy, a new cart and Rename never make two carts of one title (" 2", " 3"), and Rename says so on the status line.
- **Review round 2, smaller.** The More sheet title follows Rename, Delete and Put back; on a phone Delete opens a dialog with Put back, and a shared preview
  shows a "Shared: X - Save" chip over the Play view. The Share menu lists This browser second, loses its 640 px cap and fades at the bottom when it scrolls.
  A bare web address is refused as an import, and text with no fn, struct or global asks first. A link's tab list keeps each file once, file names are at most
  64 characters, and a cart whose JSON passes the cap gets no link (the file works). The New sprite form and the Music Insert name the file when the
  sprites or the tune of that name are in another file (the form does not yet apply its edit to another file). A used Restore line in the Log ends with "(restored)".
  Left as they were: the status line after Restore the project, and a link closed in the same tab (it asks for a reload).
- **Review round 3.** A link's tab list is read in one pass with a seen set, and only its first 128 entries are looked at, so a hostile list decodes in
  under 200 ms (cart_share_test and cart_store_test pin it for links and stored manifests). The 64-character name cap is for links, project files, source imports and New file
  (`Bundle.shareableName`; the New file error says the limit); a stored cart keeps any name the old rule allowed. The phone "Shared: X - Save" chip is 44 px,
  in token colours, and keeps "Save" whole: in bar chrome the layout reserves a 52 px band above the bar and the shell centres over it, in float chrome the
  chip sits left of the Code button (below) or in the side column (side); share_check pins that it covers no pad control at four sizes. Put back restores a
  title another cart has taken as "X 2" and says so, and a new cart never takes the id the trash holds. Pasting the stock link `?cart=<shipped id>` opens that
  cart; an untitled import is "Imported cart", "Imported cart 2" and asks nothing; the phone delete notice's second button reads "Keep it deleted". The Music
  Insert button looks in the open file first; the New sprite hint is one sentence and an "Open util.ember at load_sprites" link follows it; the Share menu fade is
  a shadow that adds no height.
- **Review round 3.1.** The bundler keeps at most 50 rows of each kind and ends with one row that counts the rest ("and N more import cycles"; an import row
  keeps `ok` false), the Log shows at most 5 warnings and the editor marks at most 200 errors, so a link with thousands of cycle or broken import lines
  opens as fast as a plain file (share_check pins it against a comment-line control). A link that cannot be read opens the "Cannot open this link" dialog
  and clears its fragment, on a desktop and on a phone. Duplicate and New file stay within 64 characters; a stored cart with a longer name gets no link,
  embed code or project download, and the Share menu names the file to rename (Download .ember still works). Source imports with a long name are refused,
  long text is refused before it is split, and `?cart=` only counts on this site's own address. Delete shows the Put back notice on a desktop too. A title
  that ends in a number of up to 6 digits counts on from it ("HELLO copy 3"; a longer number is part of the name, and the tries are bounded by the number of carts). Music Update works when another file holds a tune of that name, and a new tune that clashes
  names the file. The sprite hint link is a 44 px button and closes the editor quietly. On a phone the chip drops "Shared:" before it cuts the title, and
  the New cart choices are 44 px.
- **Review round 3.2.** A shared or imported title with a huge trailing number can no longer hang the page when it is copied twice. JSON text of a link or an
  import is scanned once before it is parsed (depth over 8, or more than about 450 separators, is "not an Ember Pocket cart"), so nested or swarming JSON is
  refused in a few milliseconds. A cart with a file name over 64 characters offers no Download project in the Delete dialog, which says to rename the file.
  The file-name message ends with what to do: "rename it to share this cart" in the link section, "rename it to download the project" in the Files row and the
  refusal. Put back from the notice, the Log or the status line opens the cart it restored. A link that cannot be read at boot leaves the focus on the dialog.
- **Node 20.** The earlier rounds saw the DevTools link of a browser stop answering on node 20 at a hostile link. The cause was Chrome's stderr: `cdp.mjs`
  never read it, the pipe filled with console messages and Chrome blocked in write(). It drains the pipe now, and share_check passes on node 20.18.1
  (node 20 has the WebSocket client behind `--experimental-websocket`, so share_check runs itself again with that flag). `cdp.mjs` waits
  `CDP_ANSWER_MS` (default 300 s; anything but a positive number a timer can hold gives the default) and names the method and the 1-minute load when a call gets no answer.
- **Review round 4.** The branch is rebased on the released embed series (compact handheld `shell=1`, sound on by default, `muted=1`). A project file whose JSON
  is too deep or too busy is refused as "not an Ember Pocket cart" like a link, instead of being read as source. The embed code follows the released parameters (above),
  and the toolbar takes layout B.
- **Docs block.** The multi-file `onNavigateFiles` sits beside `openAt`; the one-file `onNavigate` in the cheat-sheet block is byte for byte as at
  12c9b70 so the Docs rewrite merges; delete it after that lands.

#### 4.B.17b Two windows with the same cart (2027-01-01)

Two tabs, or the installed app beside a tab, share one browser storage. Before this the one that stored last wrote over the other without a word.
`web/console/two_windows.js` (`EP.TwoWindows`, pure) stands between the store and `CartStore`: every text is written through it.

- **What the user sees.** What is typed in one window is stored a second later, when it compiles, and when the window is left (`blur`); the others hear of it
  by the storage event. A window in which nothing was typed shows the new text (one undo step, the caret stays at its words) and compiles it, so that the code can
  stand in one window and the game in another. Nothing is said then. Typed in both before either heard of the other: one text stays, the other is a kept
  project (`prev:<id>:cart.<n>`, `other: true`), and each window says it in one line over the page with **Bring it back** and in the Log with Restore and Discard.
- **Before every write** `settle()` compares the store with what this window last read or wrote, file by file. Different files of one cart are simply joined. A file that was
  removed there and typed in here stays. The list of files (`files:<id>`) is written only after that, so it never forgets a file of the other window.
- **Who knew what.** `who:<id>` holds for each file the hash of the stored text, the window that wrote it, how many writes of each window it builds on (`w`) and how many were put
  aside (`k`), for the last twelve windows. It is written before the text. So a window can tell a text that was built on its own from one whose writer never saw it. No record that fits
  (a page from before this, a write cut off in between): what this window showed is kept.
- **The same moment.** Two windows are two processes with their own view of the storage: both can look, see nothing new and write (eight of eight tries in `windows_check`). Each then gets the
  event of the other's write; the one whose text stays finds a text in it that it never saw and puts it aside, and the other one does the same with its own.
- **Copies do not pile up.** A longer text takes the place of the shorter one it grew from, the same text is kept once, also when both windows keep it in the same moment (the number in its key is made of the text). A text from the other window of which a part is cut out by the first
  write here leaves one spare copy for a cart, with a line in the Log only.
- **No room.** The other text is not written over: what is typed here stays in this window, the line says so, and it is tried again with each later write. Files are not added, renamed or removed then.
- **A cart deleted in the other window** stays on screen; typing in it or **Keep it** stores it whole and lists it again. The list of My carts follows the other windows. The same when the whole storage was cleared, without a line.
- **The hung-compile guard.** Text from another window is taken over only when that window is through with compiling the cart. A page that starts while the other one compiles still takes the draft for a hung
  one; the other one runs, sees it and stores it again. A restored stuck draft is held: nothing is taken over under it. Its stuck copy goes only when it is that copy that compiled.
- **Not covered.** A page from before this, still open and typed in after every window of the new page is closed, writes over the text as it always did. Two windows that end in the same few milliseconds in which both wrote.
- **Checks.** `console/tests/two_windows_test.cjs` (random windows over a modelled storage: sleep, reloads, kills at any write, a full store; every word is looked for) and
  `tools/page_check/windows_check.mjs` (two real tabs), both with the page as it was before as the control, which loses texts.
- **Cost.** One look with nothing to store 0.2 ms, storing a text of 930,000 characters 10.5 ms instead of 4.6 (the hash), never at a key press.

#### 4.B.18 The shipped carts as several files (2026-12-12)

User request: split the carts into multi-file projects for better code organization and readability. HOMEFIRE (6,048 lines), LAST EMBER (959) and
WARMLINGS (4,385) are now directories of parts; HELLO is too small.

- **Source of truth.** `console/carts/<id>/main.ember` plus flat part files. `tools/bundle_carts.cjs [--check] [REPO]` writes the committed
  `console/carts/<id>.ember` with `web/console/cart_bundle.js` (the bundler the page uses; no second implementation). `--check` exits 1 for a stale or
  missing bundle and 2 for a directory that is not a well-formed cart (a bundler row, a part nothing imports, a name that is not a cart file name, a CR, no
  final newline, an import line that would not split back). A cart with no directory is left alone. The build still embeds the committed bundles (the
  explicit list in `CMakeLists.txt` and `console/embed_carts.cmake` are unchanged); `tools/console_inputs_hash.sh` hashes the bundles only
  (`find console/carts -maxdepth 1`), `.gitattributes` keeps the parts LF, and `tools/check_console_web.sh` runs `--check` and
  `console/tests/bundle_carts_test.cjs`. A change to a part needs the tool and then `tools/build_console_web.sh`.
- **The split is mechanical.** `main.ember` is the header comment and one `import "part.ember";` line per part, each under a one-line comment saying what the
  part holds; the parts are consecutive line chunks cut at section banners, in the old order. Proof, for both carts: the bundle with its marker lines and
  `main.ember`'s own lines removed is the old file less its header, byte for byte; the same module compiles the old text and the new bundle to the same
  `ec_stat(14)` and `(15)` (LAST EMBER 4565 ops, 3362 literal bytes; HOMEFIRE 38573 ops, 20105 literal bytes) and the same frame hashes, and the goldens of
  `console/tests/golden.txt` hold on the native headless test and on both modules. The bundle differs from the old file only by comment lines (the markers,
  the part comments and LAST EMBER's header, which now says which file holds `SPEED_CAP`, `tint_flame()` and the shard art), so the line numbers moved:
  tests find lines by text now (`docs_ui_test`).
  WARMLINGS is cut the same way into 18 parts of 49 to 396 lines (`constants`, `state`, `sprites_board`, `sprites_wave2_lane`, `sprites_wave3`, `board`,
  `cascade`, `goals_phases`, `tips`, `draw_board`, `mantel_album`, `wishes_results`, `lane_basket_helpers`, `sound_saves`, `draw_results_album`,
  `draw_lane_basket`, `lifecycle`, `tunes_boot`); no cut falls inside a sprite or tune block or a raw string. Its bundle with the marker lines and
  `main.ember`'s own lines removed is the old file from line 16 on, byte for byte; both texts compile to 26231 ops and 13622 literal bytes and give the frame
  hashes 4a5028cd at 6000 and 3f6cc1b1 at 12000 on both modules. Its header now says which file holds `tint_friend()`, the treat art and the `LV_` tables.
- **The page.** The cart list is built from the embedded text: `CartBundle.split` turns a bundle into `origFiles` ({ path: text }, entry first, in import order;
  it is used only when the files bundle back to the very same text) and a cart with no markers stays one file, so HELLO is unchanged and every load
  still sends the cart's own bytes. `orig` stays the text of the entry. `cart_store.js` takes the original as a string or as the files: a file is not stored while it
  equals the original, a cart with an original of several files and no manifest is that original, and the first draft of its entry writes the manifest (so a stored
  entry is never mistaken for a one-file draft that an older page kept: that has no manifest and opens as one file, which only Revert cart can put back whole). A
  project of one file, or with a part removed, keeps its manifest. Revert file works on every file that has an original, Revert cart puts back every file (and
  opens `main.ember` alone), the Files dot marks any changed file, and an unedited shipped cart is the stock cart for Share (`?cart=`) whatever its file count.
- **Tests.** `bundle_carts_test.cjs` (the tool: bundle, `--check`, a stale or missing bundle, malformed directories, the hash), `cart_store_test.cjs` (an original of
  several files: nothing stored, one edit, the first draft, an older draft, deleted and renamed files, the stuck guard), and page checks in `files_check`
  (`split`: the list, every file opens, an edit hot-swaps and stores one part, an error maps to its part and line, Revert file and Revert cart, main edited alone, an
  older one-file draft), `crossfile_check` (`shipped`: Go to, F12 and Copy whole cart over the parts), `share_check` (`stock`) and `embed_check`.

#### 4.B.19 Progressive Web App (2026-12-13)

User request: "add Progressive Web App compatibility": Ember Pocket installs as an app and runs offline on the deployed site, without breaking anything else.

- **Staged site only.** `web/console/` is unchanged: no manifest, no head tags, no worker, no registration anywhere in its scripts (a dev server, every page check and the
  artifact mirror therefore never meet a worker, and cannot be served stale files). `tools/stage_console_site.sh` (so `build_pages_site.sh`, `pages.yml` and the CI dry run)
  runs `tools/pwa/stage_pwa.py` twice: `before` copies `manifest.webmanifest`, `icons/` and `sw_template.js` (as `sw.js`) into the staged site and adds to `index.html`
  the manifest link, a theme colour per colour scheme (the light and dark `--bezel`), `mobile-web-app-capable`, the Apple home-screen tags (status bar `black`, so the
  page's safe-area padding is not drawn under a translucent bar), a 192 `rel=icon`, the `apple-touch-icon`, and, before `</body>`, one inline script (the text of
  `tools/pwa/pwa_register.js`, which `pwa_site_test` lints); the content hash is then taken over all of it, so the version covers the icons, the manifest and the
  injection. `after` fills the two constants of `sw.js`. The tool resolves `tools/pwa/` from its own location, so `tools/test_stage_console_site.sh`'s fake roots work.
- **Registration.** `navigator.serviceWorker.register('sw.js')` (relative, so a subpath host works), feature-detected and in a try/catch, after `load`; only on `https:` or
  `http:` on localhost, 127.0.0.1 or [::1]; never when `window.top !== window.self` and never when `EP.Embed.parse(location.search)` says embed (one definition of "embed").
  Neither `skipWaiting` nor `clients.claim` is ever called: the page that installs the worker is not taken over, and a new version takes over when the app is next opened.
- **Manifest.** `id`, `start_url` and `scope` are `./`, name Ember Pocket, short name Ember, `display` standalone, `orientation` any, `background_color` `#121316` (the dark
  `--page`), `theme_color` `#161a22` (the dark `--bezel`: a manifest holds one colour; the tags above follow the colour scheme), icons 192 and 512 (purpose any, a rounded
  tile) and a full-bleed maskable 512, plus the 180 `apple-touch-icon` (opaque, iOS rounds it). The icons are drawn by `node tools/pwa/make_icons.cjs` (node and zlib
  only) from the flame of the page's own wordmark, on the handheld's dark bezel, with the page's palette; `--check` compares the committed PNGs with what it draws.
- **Service worker** (`tools/pwa/sw_template.js`). `VERSION` is the staged content hash, the same value as `<meta name="ember-build">`; the cache is `ember-pocket-<VERSION>`.
  The precache is every staged file except `sw.js` and the wasm2js fallback: 38 files, 3,212,191 bytes today (`ember_console.js` is 1,824,943 of them); the 3,204,909 byte
  `ember_console_js.js` is cached the first time it is used (only when its `?v=` is the worker's own version), so a browser that never needs it never downloads it twice.
  Keys are exactly what the page asks for: `.js` and `.css` as `<name>?v=<stamp>` (no `ignoreSearch` anywhere, and matching only in this worker's own cache), the page as
  the scope URL (not `index.html`: Cloudflare Pages redirects `/index.html` to `/`, and a redirected response cannot answer a navigation), icons and the manifest plain.
  - *install* fetches each entry with `cache: 'reload'`, refuses a redirect or an error status, and refuses a server page whose stamp is not `VERSION` (a deploy still
    propagating); on any failure it deletes the half-filled cache and the old worker stays.
  - *activate* deletes every `ember-pocket-*` cache but its own.
  - *fetch*: non-GET, other origins, the worker's own file and paths outside the scope are left to the browser. A navigation to the scope root or its `index.html` goes to the
    network first, any query intact (`?cart=`, `?embed=`, `?link=`, a `#share=` fragment never reaches a worker), and falls back, on a network failure or a 5xx, to the
    cached page keyed by pathname alone, so a cart link works offline; the network answer is never written into the cache (an old worker would store a new page whose
    stamped scripts it does not hold). Everything else is cache first and goes to the network on a miss.
  - *An old page after a new worker took over.* A page keeps its worker while it is open (no `skipWaiting`), so the normal case never arises. If it does (a developer
    skips waiting, or a page that was open when the first worker installed), the old page's stamped lazy loads (`ide_docs_ui.js?v=<old>`) miss in the new cache and go to the
    network, which has the file under that name: they are answered, not 404, and not cached. The worker never makes up a response.
  - Known limit: a navigation waits for the network (no timeout), so on a very slow connection the cached page is not used until the request fails.
- **`_headers`** (`build_pages_site.sh`): every existing rule is kept. `sw.js` is always revalidated by the existing `/*.js` rule; Pages joins the values of every matching
  rule with a comma, so it gets no rule of its own. `/manifest.webmanifest` detaches the default `Content-Type`, sets `application/manifest+json` and the same revalidation.
- **Docs.** An "Install it as an app" paragraph on the Ember Pocket guide page (and so in the Docs panel: `ide_docs_data.js` regenerated), a Progressive Web App section in
  `web/console/README.md`. Saves are per address; Safari keeps a Home Screen app's storage apart from the browser's, so the paragraph points at Export and Import.
- **Tests.** `console/tests/pwa_site_test.cjs` (run by `tools/check_console_web.sh`): the unstaged page holds none of it; the staged manifest (members, colours that are in
  `console.css`, icons listed), every icon a valid PNG of its stated size (tile corners transparent, maskable and apple opaque), the head tags, `sw.js` (syntax, version equals the
  stamp, every entry a staged file, every other staged file covered, everything `index.html` loads and every lazy part named in `app.js` present, no fallback module, no
  `skipWaiting`), the version following a changed file, the `_headers` rules, and the worker's routing in a fake scope (install refused for a wrong page or a missing file and
  leaving no cache, activate pruning, navigation online, offline by pathname with every query, 5xx, outside paths left alone, cache first, the fallback module cached once, an
  older stamp not cached, a miss with no network failing as a network error). `tools/page_check/pwa_check.mjs` runs the worker in headless Chrome (header: how, and what
  offline means there): unstaged, embed and framed pages register nothing; install, no takeover, manifest and installability errors, the cache equals the list; a controlled load
  takes no script from the server; offline (the server drops every connection and counts, and the page target is offline with its HTTP cache off, so no web font loads) the page, `?cart=` links, an embed, the Docs and Music parts and the cached wasm2js
  module work and only navigations reach the server; a new deploy installs and waits, the open page keeps its files, closing the app activates it and deletes the old cache, an
  old stamp falls back to the network. Not in `check_console_web.sh` or CI, like the other page checks.
- **Correction (2027-01-02).** On the public site the worker of this plan was never installed from 2026-12-15 on: `admin/index.html` had come into the precache list, and Pages redirects it. Since then
  `agent/` and `admin/` stay out of the list, files are asked for with `no-cache`, and the test hosts follow the rules of the public one; what the worker does today: `plan_WEB_RUNTIME.md`, section 4.
- **Not covered.** A real Cloudflare Pages deploy (since 2027-01-02: `tools/page_check/live_worker_check.mjs`, by hand after a go-live), Safari and iOS standalone mode (the tags follow Apple's documentation), and the browsers' own install prompts.

### 4.C Group C: game, starter cart, docs

#### 4.C.1 Start (first action, before reading anything else)

Seed the published cart files and your private work copies, idempotently (group A's build embeds the
published files, so do this first). `C_WORK` is a directory **outside the repo**: use
`<your own session scratchpad>/c_work`, written as the same literal absolute path in every later command
(shell variables do not survive between Bash calls).

```bash
cd REPO        # the repository root
E=$SESSION_FIXKIT/console_plan/scratch_experience
C_WORK=/ABSOLUTE/PATH/OF/YOUR/SCRATCHPAD/c_work        # replace once; reuse the literal path everywhere
mkdir -p console/carts "$C_WORK"
[ -f console/carts/last_ember.ember ] || cp "$E/last_ember.ember" console/carts/last_ember.ember
[ -f console/carts/hello.ember ]      || cp "$E/hello.ember"      console/carts/hello.ember
[ -f "$C_WORK/last_ember.ember" ] || cp console/carts/last_ember.ember "$C_WORK/last_ember.ember"
[ -f "$C_WORK/hello.ember" ]      || cp console/carts/hello.ember      "$C_WORK/hello.ember"
```

The seeded prototype carts are the first published (green) state. From now on **edit only the `$C_WORK`
copies**; `console/carts/` changes only through the publish step of 4.C.4. Then read the carts, the 2.5 table,
2.18, 2.20 and 1.3.

#### 4.C.2 LAST EMBER: design to keep and finish

The prototype already implements (keep all of it): heat 1..3 flame sprites (8x12, 8x9, 8x6, two flicker
frames each), coal, drop, shard, flake, kindle and a seamless 32x10 hill tile; fixed point 1 px = 256;
ground `GY = 120`, player x `PX = 24`; jump velocity -922 with variable height (gravity 33 while rising with
jump held, 56 otherwise, 120 with DOWN; early release clamps `vy` to -358); flare once per airtime (-742);
speed 384 to 768 sub-px per frame (+1 every 10 frames); spawner `roll = rnd(10 + tier*6)` with tiers from
distance (puddle, ice shard, rain drop with a landing warning that becomes a puddle, double puddle, sleet
flake, shard + drop combo); kindle pickups (+1 heat up to 3, +25 x heat); hits cost heat with 60 frames of
invulnerability, flicker and an 8-frame screen shake; heat 0 is SNUFFED OUT; lightning with thunder;
title (attract scenery, 2x flame, LAST EMBER at scale 2 in AMBER with an EMBER shadow, blinking PRESS A,
help lines); pause on START; game-over panel with SNUFFED OUT, score, best, blinking NEW BEST!, and
"A: RELIGHT" after 40 frames; SELECT toggles a hitbox overlay; a step sequencer for jingles; sound cues
(jump square 330 to 660 Hz 90 ms; flare triangle 520 to 1040 Hz 110 ms; land noise 180 to 120 Hz 30 ms quiet;
hit hiss noise 1800 to 300 Hz 260 ms; snuffed square 392 to 98 Hz 600 ms; splash noise 900 to 500 Hz 40 ms;
thunder noise 70 to 40 Hz 900 ms; milestone pulse 1568 Hz 40 ms; pause pulse 880 to 440 Hz 60 ms).

#### 4.C.2a The storm: LAST EMBER past 20,000 points (2026-12-11)

Reason: a player who passed 20,000 reached 77,000 with little effort, because speed stopped at 768 after 64 s,
the hazard mix stopped changing after about 25 s, and a kindling (+1 heat) came every 5.0 to 7.8 s, about 860
points each. Everything below is gated on the score through `storm_tier()`; tier 0 is the old code with the same
`rnd` calls in the same order, so a run is identical to the cart before the storm until its score passes 20,000.

| Tier | From | Cue | Speed cap | Patterns drawn | Kindling every | In seconds at the cap |
| --- | --- | --- | --- | --- | --- | --- |
| 0 | 0 | | 768 | the old `spawn()` | 900 + rnd(500) px | 5.0 to 7.8 |
| 1 | 20,000 | GALE | 896 | 8 | 1600 + rnd(600) px | about 9 |
| 2 | 30,000 | SLEET | 1024 | 11 | 2400 + rnd(800) px | about 11.7 |
| 3 | 45,000 | SQUALL | 1088 | 14 | 3200 + rnd(1000) px | about 14.5 |
| 4 | 60,000 | TEMPEST | 1152 | 17 | 4000 + rnd(1200) px | about 17 |

- **Speed:** the cap is `SPEED_CAP + SPEED_CAP * TIER_BOOST / 12` (boost 0, 2, 4, 5, 6) with today's +1 per 10
  frames, so each tier eases in, and the header's "try 400" and "try 1100" still work. At 1152 a hazard is in view
  478 ms before it reaches the flame, and a full jump covers 225 px, more than the 160 px view: short and medium
  hops become the skill.
- **Variety:** `spawn_late()` draws one of the first N of 17 patterns (each tier keeps the old ones): puddle,
  shard, drop, double puddle, flake, shard + drop, shard pair, wide puddle (tier 1); shard with a flake arriving
  over it, puddle with a flake over it, flake pair (tier 2); ice spire (two stacked shards), hail, rain pair
  (tier 3); puddle-shard-puddle run, shard then hail, puddle then spire (tier 4). The one new hazard is the
  hail (`K_HAIL`, sprite `S_HAIL` 5x5, 3x3 hitbox): it bounces 27 px and its shadow marks the ground line.
  Gap after a pattern: `span + 60 + rnd(40 + 20 * tier) + speed * 14 / 256` px.
- **Taper:** kindling spacing in the table. In points at a full flame about 860 each today, about 3,400 at
  TEMPEST. Tier 4's spacing is the floor and does not grow, so a careful player always climbs back
  (heat 1 to 3 in 18 to 52 s of clean play at TEMPEST, 9 to 18 s before).
- **Cue:** when a tier starts: lightning flash, thunder, and a 120-frame banner (the tier name at scale 2 and
  "THE STORM RISES"), drawn under the hazards. It uses no `rnd`.
- **Measured (bots, `console/tests/last_ember_storm_test.cjs`):** identical screen and state on every tick below
  20,000 points (golden FNVs unchanged); every pattern repeated back to back at 1152 is cleared with no hit,
  also with a 200 ms reaction time; a solver that sees only the screen reaches 100,000 with no hit. A bot
  cruising on fixed distances from 20,000 (habit N2: jump 18 px out, hold 9 frames) is the measure of "little
  effort". On 30 fresh seeds the base cart's N2 passed 40,000 on 17 and 77,000 on 6, median 45.7k; the storm's
  passed 40,000 on 5 and 77,000 on 0, best 49.6k. The test plays N2 on three seeds where the base cart's N2
  coasts (it reaches the test's 60,000 cap on all three) and gates the storm's N2 under 60,000: it dies at
  28,476, 38,465 and 21,979, and the best of 64 seeds is 49.3k. The base cart passing is a control, so the gate
  does tell the storm from the base cart on those seeds, though the seeds are chosen for it: across
  seeds the two overlap and the base cart's N2 often outlives the storm's. N1 (jump 10 px out) dies at 20,300 to 24,000 on the storm cart, but it
  dies within 2,000 points of 20,000 on the base cart with only the speed cap raised to 832 or 896, so it
  shows what a speed change alone does and nothing about the storm; the full run (`LAST_EMBER_FULL=1`) prints it without a gate.
  Giving N2 its timing in frames (distances scaled by speed over 768, row `N2_scaled`) it passes 40,000 on 15 of
  30 seeds, 77,000 on none, best 51.5k. Up to about 45,000 the storm presses through speed and scarcer kindling:
  per 1,000 points that bot is hit no more often in GALE and SLEET than on the base cart. The new patterns raise
  its hit rate from SQUALL on. The ice spire's top shard sits 20 px above the ground line, not 24, so a player
  with a 400 ms reaction time takes no hit on it at 1024 and a few at 1088. Whether GALE feels different enough
  is for play to say; the tiers are unchanged.
  How hard it is for a player who adapts is not measured: play it.
- **Soften if 20,000 feels abrupt:** `TIER_BOOST[1]` 1 instead of 2, or GALE drawing only the older patterns.
  Keep the new patterns at the later tiers.

#### 4.C.3 Required changes

1. **HUD (originality, 1.3):** replace the zero-padded `000135` / `HI 000000` pair. Top-left: a small flame
   icon (a 5x6 sprite) plus the score as a plain number (`num`), FROST. Top-right: `BEST <n>` with `num`, FOG.
   Heat pips stay under the score. The title shows `BEST <n>`; the game-over panel shows `SCORE <n>` and
   `BEST <n>`. No five- or six-digit zero padding anywhere.
2. Keep every 2.18 contract item (mode values, start/relight inputs, idle death within 600 ticks, save slot 0,
   `@entry` returns 1, `@on_reload` re-runs `load_sprites()`, integer-only, no slice globals, no errors).
3. Header comment: what the game is, the controls, and three live-coding invitations (change the speed cap
   const, recolour the flame with `pal`, redraw the ice shard).
4. Keep update and draw phases separate: nothing drawn before `draw_world()` calls `cls`.
5. Peak cost: find what causes the ~260K-unit burst frames in the prototype run and reduce them if a cheap fix
   exists; in any case peak <= 400,000 units in `proto_native` under `std`.
6. Polish within the API is welcome (have some fun with it): e.g. a two-frame squash on landing, sparks on
   flare, a steam puff on a hit. No new natives; no f-strings; no strings except literals passed to natives.
   Polish must not break 2.18: **OVER stays OVER** until `btnp(A)`/`btnp(START)` after 40 ticks (no attract
   mode or timeout back to TITLE), and the idle-death invariant holds whenever the game is unpaused.
7. **HELLO** (2.18): move the `sprite(...)` call out of `@entry` into `fn load_sprites()`, call it from
   `@entry` and from a new `@on_reload fn reload() { load_sprites(); }`, so editing HELLO's pixel art
   hot-updates as its header comment promises. Stay within 60 lines.

#### 4.C.4 Iteration loop (no build directories) and publishing

Work on the `$C_WORK` copies only (4.C.1). Every run below reads `$C_WORK`, never `console/carts/`:

```bash
E=$SESSION_FIXKIT/console_plan/scratch_experience
C_WORK=/ABSOLUTE/PATH/OF/YOUR/SCRATCHPAD/c_work        # the same literal path as in 4.C.1
OUT=$(mktemp -d)
STD="30:64,31:0"; for t in $(seq 100 50 1450); do STD="$STD,$t:16,$((t+12)):0"; done
STD="$STD,2400:16,2412:0"; for t in $(seq 2450 50 3550); do STD="$STD,$t:16,$((t+12)):0"; done
$E/proto_native "$C_WORK/last_ember.ember" 3600 "$STD" "20,600,1800,2399,3600" $OUT | grep -v '^LOG'
python3 $E/render_frames.py $OUT/sheet.png $OUT/frame_20.raw $OUT/frame_600.raw $OUT/frame_1800.raw $OUT/frame_2399.raw $OUT/frame_3600.raw
```

(Run from `REPO/`. `proto_native` prints `ERR <stage> <line>:<col> <msg>` on compile errors,
`TRAP at tick N` on traps, `HEAVY t=<n> used=<units>` for frames over 120K, and a final
`ticks= max_used= avg_used= audio_events= saves0= fnv=` line. Look at `$OUT/sheet.png` with the Read tool:
frame 2399 must show the SNUFFED OUT panel. This exact block was run on the prototype cart while writing the
spec: no trap, peak 262,839, saves0 499.) Idle-death check:
`$E/proto_native "$C_WORK/last_ember.ember" 700 "30:64,31:0" "700" $OUT` must end with `saves0=` > 0
(the first death always sets a best score above 0). `proto_native` implements exactly the 2.5 natives and
signatures, seeds 0xC0FFEE and increments the frame before `@on_tick` like the final core. It differs in two
ways that do not affect C's runs: it caps fill rate instead of charging pixel work to the budget (so unit
counts rise slightly in the final core: that is why the bound is 400K here and 500K in the test), and its
hot-swap migration does not skip consts (C does not test hot swaps with it).
Hello check: `$E/proto_native "$C_WORK/hello.ember" 120 "10:2,40:0,50:16,51:0,60:32,61:0" "120" $OUT`.

**Publishing (binding).** Publish a cart only after every **pre-publish** item of 4.C.6 is green on its
`$C_WORK` copy. Publish as often as useful, but never a cart that is not green. Each publish is an atomic
rename, so group A's build never embeds a half-written file (the embed list names only the two `.ember`
files, so the `.tmp` name is never embedded). Run from `REPO/`:

```bash
cp "$C_WORK/last_ember.ember" console/carts/.last_ember.tmp && mv console/carts/.last_ember.tmp console/carts/last_ember.ember
cp "$C_WORK/hello.ember"      console/carts/.hello.tmp      && mv console/carts/.hello.tmp      console/carts/hello.ember
cmp "$C_WORK/last_ember.ember" console/carts/last_ember.ember && cmp "$C_WORK/hello.ember" console/carts/hello.ember
```

#### 4.C.5 Docs: `docs/guide/40-console/00-ember-pocket.md`

For script authors, accurate to this spec (copy tables from section 2, do not paraphrase numbers):

1. What Ember Pocket is: 160x144, 16 colours, 60 Hz, sandboxed (no files, no strings, no network).
2. A cart's shape: `@entry`, `@on_tick`, `@on_reload`; the hot-reload rules from 2.13 "What a creator sees".
3. Screen and palette (the 2.2 table), pen, camera, `pal`.
4. Every native from 2.5 with its ember signature and a one-line description, grouped: screen, sprites, text,
   input, sound, other; plus the `ext_math` names (read `extensions/math/ext_math.cpp`).
5. Sprites (2.6) and text/font (2.7).
6. Input bits and the page's keyboard and touch mapping (4.B.6).
7. Sound: `voice`/`tone`/`beep`, the five waves.
8. Random numbers, `frame()`, saves and the slot-0 best-score convention.
9. Limits: 2,000,000 units per tick, 10,000,000 per setup call, depth 256, natives charging pixel work, what a
   trap looks like and how Resume/Reset work.
10. Language tips for carts: integer fixed point; no literal suffixes (`5 as u8`); `b ? 1 : 0` instead of
    `bool as i64`; enums (`E::A` of a plain `enum E { A, B }` is an integer constant; `enum E : i64 { ... }`
    makes a distinct type); no f-strings (use `num`/`numz`); no `yield`/coroutines; slice globals must be array
    literals, so pass raw strings straight to `sprite`; fixed arrays of structs for pools.
11. "Your first cart": a walk through `hello.ember`.
12. "Remix LAST EMBER": where the tuning consts, sprites and spawner live.

Add one line to `docs/guide/00-index.md` linking `40-console/00-ember-pocket.md`.

#### 4.C.5b The Docs panel interface (`web/console/ide_docs_ui.js`)

The Docs panel is a handbook with four tabs, built on first open (nothing is loaded or built before):

- **Start**: the shape of a cart and a first cart, with Insert.
- **Reference**: every native in groups (Screen, Sprites, Depth, Text, Input, Sound, Other, Math) with its signature,
  a short description from the editor's own tables and the long text from the guide; Buttons and Palette widgets.
- **Guide**: all pages of `docs/guide/` in sections (the section "Ember outside the console" starts folded), with
  page titles, a rail of the open page's sections that follows the scroll, breadcrumbs, previous and next.
- **Keys**: the editor's keys as keycaps, one row per action.

Shared parts: a search over natives, guide text and keys (`/` focuses it; Up, Down, Enter and Esc work); code is
coloured with the editor's own lexer, with sprite swatches and hex chips; terms in code and inline code
(natives, keywords, annotations) show a card on hover (a tap on touch): a native's has Reference, Guide and Insert, a keyword's, annotation's or type's has a short passage from its guide section (its table row, else the first paragraph that names it, inside code for a word that is also plain English) and a link to that section, and the card follows its term while the view scrolls;
quotes led by NOTE, WARNING, TIP, STALENESS or CORRECTED become labelled callouts; examples that run in a cart
get Insert and every example gets Copy. Insert goes through the editor (Undo takes it back), on a line of its own below
the end of the caret's statement with that line's indentation, in the cart's own indent (a tab stays a tab; a native gets its `;`
and its first parameter selected); the place is read from the code with strings and comments blanked. A native call or a
snippet goes inside a function: a caret in a string, a comment or sprite art counts from its end, a call split over lines is
finished first, a line that ends in a return, break or continue (even `x(); return; // note`, even with comment lines
below it) gets the statement above it, the whole else chain after an `if` (any mix of `} else {` and `else if` on a line of
its own, a blank line between) is passed before the statement goes in, a caret on the line that closes its function, before its `}`, puts the
statement above that line, one level in, a caret before the brace of `} else {` goes at the end of the branch that closes
there, a next line that opens with an operator (or `catch`) continues the statement above it, and with the caret between
top-level items the statement joins the end of the `@on_tick` body. A function that shares a line with its header (a one-line
function, a one-line `@entry`, a one-line `@on_tick` that ends in `return`) keeps the statement in itself, never in another
function: it goes on a line of its own after the caret's statement, or above the first `return`, `break` or `continue` up to
it, and a caret in a block inside such a function is refused ("put the caret on a line of its own inside the function").
What Insert guarantees: its place is checked by a guard, then its text is compile-checked. The guard reads the cart
the way `src/lexer.cpp` does in one scan (continued and f-strings, raw strings only where a token starts, comments that never close,
no char literals; one scan of HOMEFIRE is 1.3 to 2 ms in node, and the Docs warm it twice 1.5 s after they build, so the first
Insert on a phone is not the slow one) and requires that the text lands in live code, at a statement boundary of the
caret's own innermost function, or for a declaration between two top-level items. Insert refuses a statement, with "put the caret on an empty line inside a named function's body" after a
reason that is true for the caret ("the caret is inside a lambda", "the caret is not inside a function body"), when the caret is in any
lambda body (`fn(...)`, `fn[](...)`, `fn[&k](...)`, at any depth), on a named function's header (its annotations, the `fn` line, parameter
lines, the return type, comments between the header and its brace, the part of `} fn b1() {` after the brace), on a line after a function's
`}`, in data braces, or in the arguments of a call that holds a lambda (its statement has no clear end). No placement rule serves those carets; the `@on_tick` fallback stays only for a caret between top-level items. A plan
that fails is re-placed once inside the caret's function, in its innermost statement block, then in its body, and refused that is true for the caret when that fails too (a one-line
lambda or function body: "open its body onto lines"); an exception in the guard refuses the Insert, so nothing unchecked goes through. A
block's kind is read from its header with the insides of brackets dropped, so a lambda in a condition does not make the `if` a function. In a
cart with a lex error, a `{` that never closes, a `}` that closes nothing or a `(` or `[` that does not pair inside its braces, Insert refuses a statement and a declaration alike ("the cart has a
syntax error (line N): fix it, then Insert"; "a { on or after line N never closes"; "the } on line N closes nothing"; "the bracket on line N does not pair"), as it does for a comment or string
that never closes, because the compile check cannot see a new error there and the scan's braces cannot be trusted. A statement is never put
inside or right after a statement that has no `;` (`a = 2 }`). The compile check covers types, names and
scopes; in a cart that already stops at a parse error, with its brackets paired, it can miss a new error (the parser recovers at the top level only, so some
new parse errors are still caught), and Insert then goes ahead with the message `not compiled: the cart has a syntax error`. The note stays in
the status line until the text is edited, Undo included, so that it outlives the compile result on a phone; while it shows, the phone's status
line wraps so that every word of it can be read. The guard's limits: it does not
choose the nicest line (inside the right function the place comes from the text rules, or from the end of the statement that holds the
caret; an Allman `try` caret goes after the whole try and catch), it does not re-place a declaration (it refuses, with "move the caret to an
empty line between two declarations" or "outside every function"), it does not type-check, and it refuses a statement for a caret in a lambda or on a header,
where one would fit. It trusts the scan's braces only when they balance, and refuses otherwise. docs_check's hover-timing check (the card stays
while the pointer is on it) can fail once under heavy load; a re-run passes. Its cost
is one scan of the cart per Insert, node 1.3 to 2 ms on HOMEFIRE and, in a headless shell at 6x CPU throttle, 2 to 16 ms from the third
scan in a page on (the first two take 14 to 26 ms, hence the warm-up); `planInsert` itself is memoized per cart text and takes about 0.3 ms
on HOMEFIRE. Before anything moves, the cart with the text at its planned
place (a native's parameters filled with simple values of their types) is compiled in a second instance of the module, so
the running game is never replaced; if that adds an error the cart did not already have, nothing is inserted and the message
says it does not fit at the caret; the same text is then compiled in a function of its own at the end of the cart (a declaration at
its end) under a name no file uses, and when that works the message says so ("It does compile in a function of its own"), and when it
fails too the caret is not the reason and the message says the text does not compile in this cart (a probe function returns nothing,
so an example that returns a value fails there as in a void caret function; no curated example does). If the second instance cannot be
made the placement rules above decide alone. The check is a compile of the whole cart on the main thread: one compile (a second one for
any cart that already has errors, to tell the cart's own from the text's; one more when a refusal is tested in the probe function), a stall in the page of about 110 to 160 ms for
HOMEFIRE with the wasm module and 0.35 to 0.7 s with wasm2js (measured by `docs_check`), and the second instance holds another 32 MB. A worker is possible (the find
panel makes one from a Blob) but not cheap: it would import `cart_bundle.js`, `cart_files.js` and the module by absolute
URL, which can fail on `file:` pages and under a strict CSP, so the main-thread path would have to stay as the fallback, with a
message protocol and a second 32 MB instance in the worker; the stall is one task, so the check stays on the main thread. Insert refuses, with the code unchanged: a
statement with no function to hold it, a caret in a struct or enum body, in a `switch` body or in a `match` body (inside
an arm block that spans lines it is fine; an arm written on one line is refused), a declaration inside a function, and a declaration of a name the cart has. A declaration goes outside every function,
below the caret's line, or above the whole group when the caret is on a function header, a bare annotation or a comment
that belongs to the declaration below it; one whose name the cart already declares is refused with the line. The result shows
in the Docs, as a message with Undo and Show in code; Undo takes back the insert only while the text is as the insert left it,
and the message closes at the next edit and shows the error count of the next compile. A refusal says where the caret has to be
and offers Go to code, and on a phone it leaves the sheet open (a successful Insert closes it onto the code, shows no message,
and reopening the sheet puts each tab back where it was scrolled). When the editor is out of sight the keys stay in the Docs,
also after Insert from a card. An example is offered only when it compiles in a console cart (13 of the 45 that would otherwise have Insert show sized
integers, `string`, `@obf_keyed`, or a declaration with a statement after it, which has no place in a
cart; `docs_examples_test` compiles each example in a fixture cart, where Insert would put it, and fails with the fitting list
kept in `ide_docs_ui.js`, so nothing is compiled to decide it at run time), every call in it is a native or defined in it, it is not a grammar
schematic (`...`, `param`, `rettype`), its comments do not say it fails (`compile error`, `trap`) and it does not assign to a name
it does not declare, and a whole cart (one with its own `@entry` or `@on_tick`) is offered Copy alone; no example shows under
two groups of the Reference; search takes key chords with or without the plus (`ctrl+z`), finds the note about the game keys, and lists natives
that match only by description after the guide; code in the Docs never shows ligatures, so `->` and `<=` read as typed; F12 in the editor opens a native in Reference or a keyword in its guide section; the last tab and page are
remembered. On a phone the tab row sticks to the top of the sheet, the rail is a row of chips (Pages opens the
list), the Reference chip and the Guide outline row follow the scroll, the search field is 16 px, targets are 44 px and the card sits above the bottom bar.

The pure parts (model, search, cards, outline) are `EP.DocsUI.pure` and tested by `console/tests/docs_ui_test.cjs` (and
`docs_examples_test.cjs` for the examples, and `docs_insert_fuzz_test.cjs` for Insert: every caret of every shipped cart and of the
fixtures in `console/tests/fixtures/docs_insert/` is placed, judged by two separate models of the cart (one reads it as `src/lexer.cpp` does and
checks live code, statement boundary and the caret's own function, lambdas and header lines included; the other checks where in the block the
statement went), and the placements of the fixtures whose baseline compiles are compiled with a marker call; it takes many minutes, so CI runs it as
the job `console-docs-insert-fuzz` (45 minutes) and `tools/check_console_web.sh` runs it unless `CONSOLE_WEB_SKIP_DOCS_INSERT_FUZZ` is set, as the Cloudflare Pages build
(`tools/build_pages_site.sh`, 20 minutes at most) does: that job gates every push and pull request);
`tools/page_check/docs_check.mjs` drives the real panel on both modules, at 1280x900 and 390x844. The look is one
block of `ide_docs.css` scoped by `data-look`, so another look can replace it. That file is loaded with the panel's
script the first time the panel opens, so the first page load carries none of the Docs styles. Document text still reaches the DOM only
through `createTextNode`/`textContent` (`ide_md.js` keeps the one escaped lexer sink). Left for later: an F12 chip in
the editor card, docking Docs beside the code, a quick-start page, one verified example per native, "Try in cart".

The panel replaces the viewer of 4.E.10 (`EP.Md.viewer`, `#docsGuide`, the `#nat-<name>` ids and `opts.initial`); the
rules that stay are kept in the panel: a guide whose pages do not match `EP.DOCS.version` (`EP.Md.stamp`) shows the
stale line under the tabs, the version and page count end every guide page, a build that finds no pages stops with
"The guide has no pages." (the panel says "The docs could not be shown." and that line, and the Log gets `docs: ` and it), and a tab whose render throws shows "This page could not be shown.", calls `opts.log` with
`docs: <page path, or the tab>: <message>` and keeps the rail working. A build that throws removes its half-built interface, and a
later open starts clean and hides the plain Keys table again. F12 and More keys scroll the panel into view when it
opened below the visible area; on a phone every jump lands below the pinned tab row and chip rail.

#### 4.C.6 Done when (C)

**Pre-publish (on the `$C_WORK` copies; all green before any publish of 4.C.4):**

- [ ] The 4.C.4 `std` run: no `TRAP`, no `ERR`, `max_used <= 400000`, `saves0 > 0`; the sheet shows title
      (frame 20), play (600), the SNUFFED OUT panel (2399; 1800 may already be game over) and play again (3600).
- [ ] Idle-death run ends with `saves0 > 0`; hello run has no `TRAP`/`ERR`.
- [ ] `grep -nE 'HI 0|numz\(g_(score|hi), *[56]\)' "$C_WORK/last_ember.ember"` finds nothing;
      `grep -ciE 'dino|cactus|cacti|pterodactyl|desert' "$C_WORK"/*.ember` prints 0 for every file.
- [ ] `grep -cE '^global (g_mode|g_score|g_hi): i64' "$C_WORK/last_ember.ember"` prints 3;
      `wc -l < "$C_WORK/hello.ember"` prints at most 60; `grep -c '^@on_reload' "$C_WORK/hello.ember"` prints 1
      and `grep -c 'load_sprites()' "$C_WORK/hello.ember"` prints at least 3 (definition + two calls).

**Post-publish (on the repo files, after the final publish):**

- [ ] `cmp "$C_WORK/last_ember.ember" console/carts/last_ember.ember && cmp "$C_WORK/hello.ember" console/carts/hello.ember`
      succeeds, and `ls -a console/carts` shows no `.tmp` file.
- [ ] `grep -ciE 'dino|cactus|cacti|pterodactyl|desert' console/carts/*.ember docs/guide/40-console/*.md`
      prints 0 for every file.
- [ ] Every native name in 2.5 appears in the docs page with its signature
      (`for n in cls color pset pget rect rectb line circ circb sprite spr cursor textscale text textw num numz pal palreset camera btn btnp voice tone beep rnd seed frame save load trace tracen zmode zclear zdepth ztent zsprite zget zhidden; do grep -qF "$n(" docs/guide/40-console/00-ember-pocket.md || echo MISSING $n; done` prints nothing).
- [ ] `git status` shows only 3.C files changed by C.

---

## 5. Test plan

### 5.1 Native headless test (`console/tests/console_headless_test.cpp`, ctest `console_headless`)

`console_headless_test --repo <REPO> [--golden PATH] [--write-golden]`. The same source runs natively and
under node (WASM trees). It calls only the `ec_*` ABI plus `ember::console::debug`. Each section resets with a
cold load and clears the save slots through `ec_saves()`. It first prints its **cart mode** (2.21): in
`frozen` mode (golden absent, wave 1) sections 3-7 gate on `fixtures/proto_last_ember.ember` and
`fixtures/proto_hello.ember`, and sections 3, 4 and 6 are then repeated on the embedded live carts for
information only (`LIVE (info): ...` lines, never a failure); in `live` mode (golden present, or
`--write-golden`) sections 3-7 gate on the embedded live carts, which is the shipped game source. "The cart"
below means the gating cart of the current mode. Sections:

1. **Shapes:** `validate_native_shapes()` is true; the registered table contains exactly the 47 console
   natives plus the `ext_math` set.
2. **Embedded carts:** `ec_cart_count() == 2`, names `last_ember`, `hello`; each embedded source equals the
   file under `<REPO>/console/carts/` byte for byte (catches a stale embed).
   Always gating in both modes. On failure, rebuild and re-run once before investigating (4.A.5 triage).
3. **Carts compile:** both gating carts load FRESH (`rc 0`) with zero error records; any `warn` records are
   printed (integration removes them from the live carts before writing the golden).
4. **LAST EMBER `std` run** (seed 0xC0FFEE, 3,600 ticks, 2.20): every tick returns 0 (no trap); the 2.20 mode
   checks via `debug::read_global_i64("g_mode")`; save slot 0 `> 0` at the end; `ec_stat(2) <= 500000`; every
   framebuffer byte `<= 15`; every tick's `ec_audio_music() <= 32` and `ec_audio_count() <= 40` (the cart window
   plus the music window) and the total `>= 50`; FNV at ticks 600, 1800, 3600 recorded.
5. **Determinism:** a second identical run gives the same three FNVs; with the golden present they must
   match it (2.21). `--write-golden` (live mode) writes the file from this run plus the hello run, and only if
   every gated section passed.
6. **HELLO run** (`hello` script, 120 ticks): no trap; at least 2 distinct indices on screen; FNV at 120.
7. **Hot swap on the gating LAST EMBER cart:** after 500 `std` ticks, `ec_load` of the identical source returns 1 with
   `ec_stat(7) == debug::mutable_global_count()`, `ec_stat(8) == 0`, `ec_stat(9) == 0`; `frame()` continues
   (`ec_stat(0) == 500`, then 501 after one more tick); 300 more ticks with no trap.
8. **Migration fixtures** (A-owned, `fixtures/swap_*.ember`). Every global has an initializer (the parser
   requires one). Base `fixtures/swap_base.ember`, exactly:
   ```ember
   struct P { x: i64; y: i64; }
   struct Q { u: i64; v: i64; }
   const K: i64 = 5;
   global a: i64 = 1;
   global arr: i64[4] = [0, 0, 0, 0];
   global p: P = P { x: 0, y: 0 };
   global qs: Q[2] = [
       Q { u: 0, v: 0 },
       Q { u: 0, v: 0 }
   ];
   global k_seen: i64 = 0;
   global q_seen: i64 = 0;
   @on_tick
   fn tick() {
       q_seen = qs[0].u;
       a += 1; k_seen = K; qs[0].u += 1; qs[0].v += 100;
   }
   ```
   Each swap fixture is the base with one change. Load the base, run 10 ticks (`a == 11`, `qs[0].u == 10`,
   `qs[0].v == 1000`), then load the swap:
   - `swap_const` (K = 9): rc 1, `a` continues from 11, after one tick `k_seen == 9` (const not copied);
   - `swap_add` (adds `global b: i64 = 7;`): rc 1, added 1, `b == 7`, `a` kept;
   - `swap_type` (`a` becomes `i32`, initializer `1`): rc 1, reset 1, one `reset` record with message `a`, line =
     the line of `global a` in the fixture and **col 1** (the `global` keyword, not the `;`), `a` back to 1;
   - `swap_struct` (`P` gains a field `z: i64` and the initializer gains `z: 0`): `p` reset, everything else
     kept;
   - `swap_struct_array` (`struct Q { v: i64; u: i64; }`: Q's two fields swap places, same size, same type
     string `Q[2]`): rc 1, `ec_stat(9) == 1`, `ec_stat(7) == debug::mutable_global_count() - 1`, exactly one
     `reset` record, with message `qs` and the line of `global qs` (the first line of the four-line
     declaration, **not** its `];` line); after one tick `q_seen == 0` (a wrong copy would give 1000, the old
     `v` read as the new `u`). The test finds every expected line by searching the fixture text for
     `global <name>`, never by a hard-coded number;
   - FORCE_COLD reload: rc 0, `a == 1` after zero ticks, `ec_stat(0) == 0`.
9. **Compile-error fixtures** (`fixtures/err_*.ember`): each returns -1, the previously loaded program keeps
   ticking (status and frame continue), and the first record has the pinned kind and the exact line of the
   offending token (A writes the fixture and pins its line; col > 0 for `lex`/`parse`/`sema`):
   lex error, parse error, unknown function (`sema`), wrong arity (`sema`), two `@on_tick` (`load` at the
   second), `@on_reload` with a parameter (`fixtures/err_reload_param.ember`: `@on_reload` then
   `fn r(x: i64) {`, plus an empty `@on_tick`; `load`, message per 2.14), `link "x.em" as x;` (`load`), `import "x";` (`parse`),
   a 300,000-byte source (`load`, line 0), an f-string (`sema` mentioning `string_`).
10. **Trap fixtures:** out-of-bounds index on a known line gives tick rc 1 and a `trap` record **with that
    line** (needs 2.17), `ec_stat(11)` equal to it, `ec_stat(12) == 3`, the next tick returns 1 with no new
    record, `ec_resume()` then ticks again; `while (true) {}` traps `budget exceeded` in under 200 ms
    (native); unbounded recursion traps `stack overflow`; an unbounded `rect(0, 0, 160, 144)` loop traps
    with `work charged by native 'rect'`; a trap in `@entry` gives load -2, phase 1, and `ec_resume()` keeps
    status 1; `@entry` returning 0 gives -2, status 2, `ec_stat(12) == 0`, no blocking record, and exactly one
    `warn` record at the entry's line containing `declined to start`; a trap in `@on_reload` gives
    -2, phase 2, and `ec_resume()` recovers; loading a fixed source after a tick trap gives rc 1 and status 0.
11. **Sandbox:** each of `print_i64(1)`, `file_read_bytes("x")`, `string_from_slice("a")`, `array_new(8, 1)`,
    `gc_collect()`, `thread_spawn()`, `register_routine(&f, 0)` gives a `sema` record naming the function as
    unknown, at the call's line. Coroutines: `fixtures/err_yield.ember` (`fn gen() -> i64 { yield 1; return 2; }`
    called from `@on_tick` as `let x: i64 = gen();`) returns -1 with a `load` record at `gen`'s line containing
    `coroutines are not available on the console` (without the 2.14 check it would compile and trap with
    `native '__ember_coro_yield' not bound`). `fixtures/err_reload_param.ember` (from section 9) gives the
    message `@on_reload function 'r' cannot be called by the host: takes 1 parameter(s), expected 0 ...`.
12. **Device probe** (`fixtures/device_probe.ember`: its `@entry` stores results with `save()`, the test reads
    `ec_saves()`): `textscale(2); textw("LAST EMBER") == 78`; `cursor(0,0); numz(42, 6) == 24`;
    `cursor(0,0); text("HI") == 8`; `sprite("c", 0) == 1`; an indented raw-string sprite returns 1; a ragged
    sprite, a `g` character, 33 columns and id 64 each return 0 and add a log line; after
    `color(7); rect(-5, -5, 400, 400)` `pget(159, 143) == 7`; `line(-1000000000, 0, 1000000000, 5)`,
    `spr(0, -40, -40, 7)` and `circ(80, 72, 100000)` return without trapping; `pal(7, 12)` then `pset` stores
    12; `rnd(0) == 0`, `rnd(1) == 0`; `save(1, 5000000000)` stores 2147483647; 40 `tone` calls in one tick queue
    exactly 32 records with every field in range.
13. **Input:** a tick with A held, then held again, then released, then pressed: `btnp(4)` is true exactly on
    the first and fourth ticks (probe cart records into saves).
14. **No GC needed:** `fixtures/lambda.ember` with a local lambda and an `&fn` handle call runs 10 ticks with
    no trap.
15. **ext_math smoke:** `fixtures/ext_math_all.ember` calls each `ext_math` native once (A writes it from
    `extensions/math/ext_math.cpp`) with no trap.
16. **Report:** average us per tick of the `std` run and `ec_stat(2)`, printed (informational).

### 5.2 Same test under node

The WASM trees build `console_headless_test.js` from the same source; ctest `console_headless` runs it under
node with `NODERAWFS`. It proves the natives' C signatures match in WASM (signature mismatches trap only
there) and, against the golden, that native and WASM framebuffers are identical.

### 5.3 Node ABI test (`console/tests/console_abi_test.cjs <module.js> <REPO> [--golden PATH]`, ctest `console_abi`)

Loads the shipped module the way the page does (`const factory = require(modulePath); const M = await factory();`,
which works for both `ember_console.js` and `ember_console_js.js`), using only the 2.15 calling pattern. It
applies the 2.21 cart mode (it never writes a golden): it prints `carts: frozen ...` or `carts: live` first.
In `frozen` mode the gating LAST EMBER source is `<REPO>/console/tests/fixtures/proto_last_ember.ember`, read
with `fs` and loaded through the pinned `load()`; the embedded live cart's load and `std` run are repeated
for information only (`LIVE (info): ...`). In `live` mode the gating source is the embedded cart
(`cartSource(0)`).

- `ec_abi_version() == 1`, 160 x 144, the palette bytes equal 2.2;
- carts: count 2 and the names (always gating); the gating LAST EMBER source loads with rc 0 and no records;
- the `std` run through `_ec_tick(mask)` on the gating source: no trap; JS-computed FNV at 600/1800/3600
  equals `ec_stat(3)` (masked) and the golden when present; save slot 0 > 0 via `HEAP32`;
- reload of the same source returns 1 with `ec_stat(9) == 0`; a broken source returns -1 with a parseable
  `parse` record and line > 0, and the game keeps ticking;
- every audio record field is in the 2.8 ranges, the cart window `ec_audio_music() <= 32` and the whole window
  `ec_audio_count() <= 40` on every tick, and `_ec_audio_music` is exported; views are re-derived after each call;
- the module file is pure ASCII (no byte > 0x7e, no control byte other than tab/newline/CR), for both
  `ember_console.js` and `ember_console_js.js` (wasm2js output was checked ASCII in the prototype);
- prints ms per tick (warning only if over 2 ms).

### 5.4 Regression of existing suites (group A)

`thin_interp` ctest with the new cases; `tests/run_wasm_tests.sh` on `build_wasm` (JS EH) and on
`build_wasm_console` (wasm EH) with the baseline PASS count; `build_wasm` ctest; full native ctest against the
baseline failure list.

### 5.5 Browser play-test (integration; Browser pane on `python3 -m http.server 8766 -d web/console`)

Run at desktop width and at the mobile preset (375 x 812), in light and dark. Reset the viewport afterwards.

1. **Load:** no console errors; the shell and LED appear; LAST EMBER title animates within 2 s;
   `document.documentElement.scrollWidth <= innerWidth` at 375 px. Themes: with `resize_window` colorScheme
   dark run `document.documentElement.dataset.theme = 'light'`, and with colorScheme light set `'dark'`: the
   whole page switches (page, shell, editor and syntax colours), with no mix of light and dark tokens; then
   `delete document.documentElement.dataset.theme`.
2. **Play:** Z/Space/Enter and arrows; touch A and d-pad slide at 375 px; hold versus tap jump heights
   differ; flare works once per airtime; a hit costs heat with flicker and a hiss; SNUFFED OUT then RELIGHT;
   reload the page and BEST persists.
3. **Live coding:** change a flame pixel in the sprite art: the sprite changes and the score keeps counting;
   type the complete line `rectt(0, 0, 4, 4);` inside `tick` (a bare `rectt(` is only a parse error): gutter
   dot, squiggle, bubble "Did you mean `rect`?", game keeps running; fix it: LIVE and "kept N"; swap two
   `i64` fields of the hazard struct (`struct Haz` in the prototype; same size): the status lists its pool
   (`hz`) as reset, and the "reset" link jumps to the `global hz` line, not the `];` line; change a `const`
   speed cap: takes effect with state kept; Reset restarts; switch to HELLO and back: each cart keeps its
   draft; in HELLO, edit a sprite pixel: it changes without Reset (its `@on_reload`).
4. **Traps:** insert `while (true) {}` into `tick`: the game stops once, the LED blinks red, the overlay shows
   the line, Resume and Reset work, the hint shows. Insert an out-of-bounds index: its line is marked.
5. **Renderer:** each look (Off, Crisp, Soft LCD, Warm glow); bloom only where its weights say; Off = the exact
   palette; `#no-webgl` shows the backlight and the cell grid (`/#mock-bl` sweeps the backlight on the mock); browser zoom 125% and 150% re-pick the integer scale with no blurry pixels.
   The quality ladder: on a 30 Hz display (iOS Low Power Mode) the look stays full after at most one bloom-off trial (a trial and its
   check, about 2 s), and `EP.App.renderer().status().ladder` shows `F` near 33.3 and `tried` 1 (plan_DISPLAY.md 8).
6. **Audio:** silent until the first gesture, then cues play; mute and volume work; a hidden tab is silent.
   On a real phone, if one is available (the Browser pane's mobile preset sends mouse events, so it cannot
   show this): sound plays after the first tap on a console button.
   Sleep and return: after a hide and show, and after the browser suspends the context, one tap brings the
   sound back (`tools/page_check/audio_wake_check.mjs`; on an iPhone the first tap after a return builds a new
   context, which a real phone must confirm).
7. **Persistence:** drafts survive a reload; Revert asks in-page; open `/#nostore` and confirm the page boots,
   plays and hot-swaps with no console errors (storage falls back to memory).
   **Save files (4.B.14), all in a background tab of its own on test-only ports (never the user's address):**
   boot summary and address line; saving through `EP.App.step`; export name and content; import with the question
   and checkboxes; put back as a swap; clear; rejections leave storage unchanged; the text path; `#nostore`; two tabs
   and the stale-tab guard; crash then import; layout at 360x640 and 375x812; keyboard order. Manual test on the real
   module (ports 8790 and 8791): A) save in HOMEFIRE, reload, continue; B) export, remove the key, import, continue,
   and the same at a fresh origin; C) import into a different cart set, untick, a rejected HOMEFIRE save, put back.
8. **Fallback module:** open `/#js` (reload the tab after changing the hash) and confirm the pure-JS module
   runs the game, hot-swaps and shows the "pure-JS console" note.
9. **Accessibility:** tab order, focus rings, 44 px targets, aria-labels; reduced motion stops LED flicker.
   **Calm mode** (the `calm` pref, on by default under `prefers-reduced-motion`): the shown backlight slews by at most 8 per presented frame, bloom is halved and a rising flash is limited (plan_DISPLAY.md 7.2); in `/#mock-bl`, press Reset at the dim end of the sweep: with Calm on, the 30-to-100 jump takes 9 presented frames. A phone profile at 3x and 7x is still open (plan_DISPLAY.md 8).

---

## 6. Waves and integration

**Wave 1 (parallel):** groups A, B, C (sections 4.A, 4.B, 4.C). C's first action seeds the cart files.

**Wave 2 (integration, owned by no group; one agent, sequential, after all three report done):**

0. **Artifact CSP probe:** publish a private throwaway artifact page whose inline script reports
   `WebAssembly.instantiate(new Uint8Array([0,97,115,109,1,0,0,0]))` OK/FAIL, `WebAssembly.validate` of a tiny
   module containing a legacy `try` block, a WebGL1 context, an AudioContext created in a click handler, and a
   localStorage write/read. Record the result here. Branches are pre-decided in section 9.
1. Confirm C's carts are final (4.C.6 green, published, `cmp` clean). Compile both carts with
   `build/console_run` and remove any `warn` records from the carts. Re-check the originality list (1.3).
   Copy any `LIVE (info)` lines from A's report and resolve them in the carts.
2. `tools/build_console_web.sh --no-test` and `tools/build_console_web.sh --fallback --no-test` (re-embed the
   final carts and copy both modules; no tests yet, because an existing golden may be stale).
3. Write the golden **before** any test run, then delete the frozen fixtures, then test every tree:
   `cmake --build build --target console_headless_test console_run`;
   `build/console_headless_test --repo "$PWD" --write-golden && rm -f console/tests/fixtures/proto_last_ember.ember console/tests/fixtures/proto_hello.ember`
   (one command: the fixtures are deleted only if the golden was written; `--write-golden` runs in live mode
   and exits non-zero, writing nothing, if any gated section fails; fix the carts or core and repeat);
   `(cd build && ctest -R console --output-on-failure)`; `tools/build_console_web.sh`;
   `tools/build_console_web.sh --fallback` (each runs its `console_headless` and `console_abi` against the
   new golden). All pass, every test prints `carts: live` (native == WASM == wasm2js on the shipped carts).
4. Record the measured peak/average units, us per tick and checksums in this document (section 8).
5. Browser play-test 5.5 on the static page. Tuning changes go to the carts only, then repeat steps 1 to 5
   (step 3 rewrites the golden first, so a stale golden never fails a run).
6. **Deploy target (user decision, 2026-12-07): a static host such as GitHub Pages or Cloudflare Pages, not a
   claude.ai artifact.** `web/console/` must work as plain static files served from a subpath (for example
   `https://<user>.github.io/ember-lang/console/`): relative URLs only, no server rewrites, no special headers
   (no threads, so no COOP/COEP), and the committed generated modules mean no build step is needed on the host.
   Integration prepares the deploy but does not run it: a GitHub Actions Pages workflow that uploads
   `web/console/` minus `dev/`, plus README instructions for GitHub Pages and for Cloudflare Pages (output
   directory `web/console`, no build command). Turning Pages on and pushing are the user's call.
   **Version-stamped URLs (2026-12-10).** The staging rule (`tools/stage_console_site.sh`, so also
   `tools/build_pages_site.sh`) stamps every local script and stylesheet URL in the staged `index.html` with
   `?v=<10 hex of a hash of the staged files>` and writes the same stamp to `<meta name="ember-build">`;
   `loadScript` in `app.js` appends it to the lazily loaded files. A host that caches `.js` longer than `_headers`
   asks (the zone's browser cache TTL on ember.segfault.site gave max-age=14400) can then never pair a new page
   with old scripts. The staging script verifies that each reference carries the stamp and exists. The repo page and
   the dev servers have no meta tag and load unstamped.
   **Also publish a claude.ai artifact (user decision, 2026-12-07).** Republish slug
   `<artifact-slug>` (title "Ember Pocket"; it currently holds the capability probe)
   with `publish_files`, mode `replace`: every file `tools/stage_console_site.sh` selects from `web/console`, unstamped
   (not `dev/`, not the README), and update the
   `claude:search` meta for the real page. Then repeat the 5.5 checklist on the artifact URL and give the user
   the link. If the host reports that a file could not be reviewed (the generated modules are large minified
   JS), the version cannot be opened outside the user's organization: say so plainly. The user reported that
   Web Audio worked in the probe.
   The 4.B.1 artifact rules stay: they are a strict subset of what a static host allows.
   The frame may block downloads (the Saves panel's text path covers it), and a copy without `saves.js` boots with the
   Saves panel hidden.

---

## 7. Risks and mitigations

| # | Risk | Mitigation |
|---|---|---|
| 1 | The artifact CSP blocks WebAssembly compilation | integration CSP probe (section 6 step 0); the wasm2js fallback is always shipped and auto-loaded (4.B.2); if even that fails, ship the static page only and tell the user |
| 2 | Browsers without legacy wasm EH (Safari < 15.2) | the same fallback path |
| 3 | A native's C type differs from its registration: traps only in WASM | `reg()` static_asserts + runtime checks, the shape validator, and the full headless test under node |
| 4 | Mixed EH flags in one WASM tree fail to link | one variable pair applies to every TU; separate build dirs; the default `js` tree is untouched |
| 5 | The interpreter edit regresses something | additive hunks only; `thin_interp` cases; both WASM acceptance runs and the full native ctest against baselines |
| 6 | Runaway loops or native work (huge text, sprite or rect loops) stall the page | clamps bound each call; pixel work is charged to the budget, so a loop traps after one budget's worth of work: measured 15 to 30 ms per budget-exhausting tick with wasm EH (17.7 ms native) and about 400 ms with wasm2js (a whole 10M setup budget, e.g. a runaway `@on_reload`, about 4 s per hot swap on the fallback; accepted, budgets stay equal across builds); ticking stops at the trap; the 4.B.7 loop stops catching up after 8 ms, so even a legal heavy cart runs one tick per frame instead of stalling the editor |
| 7 | Browser stack exhaustion (RangeError) or a wasm abort kills the instance | depth 256 under a 4 MB wasm stack (validated under node `--stack-size=600`); pinned reboot recovery (4.B.10) |
| 8 | Hot swap keeps stale state the user expected to change | consts never copied; type/size/layout changes (struct layouts checked through fixed arrays) reset only that global; status lists resets with links to the `global` line; Reset button and Keep-state toggle; documented |
| 9 | Golden churn while the game is tuned | golden written only at integration; invariants carry the safety before then |
| 10 | Float `ext_math` results differ native versus WASM | carts used for checksums are integer-only (2.18) |
| 11 | Parallel agents collide on build directories | only A runs cmake/ninja; C uses `proto_native`; B serves files only |
| 12 | B has no real module early | A creates stub sources before the first configure and runs `tools/build_console_web.sh --no-test` as soon as the module links (it creates `web/console/` itself); B develops against the mock (4.B.11) |
| 13 | Phone performance unmeasured | 0.2-0.3 ms per tick on desktop leaves a large margin; the perf readout shows units and ms per tick |
| 14 | 1.2 MB (and 2.5 MB fallback) generated JS in the repo | marked `linguist-generated`, rebuilt only by the script |
| 15 | Main-thread compile pauses | about 12 ms warm for the 720-line cart in WASM; 450 ms debounce; 1 MiB source cap. Compile time is linear in code ops, up to about 0.8 ops per source byte for generated code (5 to 12 s on node 20 for a dense 1 MiB cart), so untrusted embeds need their own bound |
| 16 | `localStorage` missing in the artifact frame | `store` wrapper with an in-memory fallback |
| 17 | Line/col are UTF-8 byte columns | the editor converts per line; carts are ASCII |
| 18 | C's in-progress cart edits break A's build or tests (A embeds and tests the same files) | C edits a private copy and publishes only green carts by atomic rename (4.C.4); A's gating tests use frozen prototype copies until integration (2.21); `LIVE (info)` lines report live-cart problems without failing A; section 2 races are retried once (4.A.5) |
| 19 | The artifact host cannot review the large generated modules, so the version cannot be shared outside the organization | not testable before publishing; tell the user (section 6 step 6); the page still works for the owner and as static files |
| 20 | B's subagent has no browser tool | B's node and grep checks still run; browser items are reported as deferred and done in 5.5 at integration (4.B.13) |
| 21 | Phone GPUs run `mediump` as fp16, which misrounds game-pixel edges | `highp` when available, game-pixel position from `gl_FragCoord` (4.B.5); not measurable here, so the 5.5 check on a phone is best-effort |
| 22 | Phones do not count a touch `pointerdown` as user activation, so audio stays suspended | unlock on `pointerup`, `touchend`, `click` and `keydown` too, until running (4.B.12); confirmed on a real phone in 5.5 step 6 when one is available |
| 23 | Struct field reorders inside fixed arrays corrupt migrated state | fingerprint of the innermost element type after peeling arrays (2.13); `swap_struct_array` fixture (5.1 section 8) |
| 24 | An import replaces progress | a question with per-cart checkboxes; Put back previous saves swaps back (4.B.14) |
| 25 | A stale tab writes its old slots over an import | per-cart stamp guard (new-code tabs); a warning in the questions (old-code tabs) |
| 26 | The artifact frame blocks downloads | a framed note and the text path (4.B.14) |
| 27 | A save file from a newer page | refused by `version` |
| 28 | A cart version bump zeroes old saves | the 4.B.14 cart rule (migrate, never discard); Put back covers imports only |
| 29 | GPU variance: bloom is float GPU work, so there is no FX-on golden (the look Off is byte-exact) | FX on is tested against `ref.py` with a tolerance (mean abs diff < 0.05, max <= 4); SwiftShader only so far (plan_DISPLAY.md 13) |
| 30 | Phone GPU cost of the 6-pass pipeline is unmeasured | the automatic ladder, Off skips the passes, redraw only on change; profile one low-end phone at 3x and 7x |
| 31 | Carts can strobe brightness (`backlight`, `light`) | dim only (no value above 100), Calm slew and the rising-flash limiter, flash colours do not bloom; user drafts with `fn backlight` or `fn light` are hijacked or broken, so the release note says so |
| 32 | Phones and sleeping laptops stop the AudioContext (`suspended`, `interrupted`, `closed`, or `running` with a frozen clock, or silent with a moving one on iOS), and a one-way unlock leaves no way back | the gesture handlers go back on when the context stops or the page returns, one `resume()` on a return, a closed or stopped context is rebuilt in a gesture, and on iOS WebKit the first gesture after a return always builds a new one (4.B.12); confirm on a real iPhone (WebKit 263627, 276016, 283419) |

---

## 8. Delta versus the prototypes (and who re-validates)

| Item | Prototype | This spec | Re-validated by |
|---|---|---|---|
| Native table (32 + 7 depth) | experience `proto_console.cpp` | the prototype's 32 names and signatures, plus the 7 depth natives of 2.5 | A (shape validator, node test) |
| Native work bound | fill-rate cap 4M px | budget charge `px >> 4` + extras | A (trap fixture); integration re-measures peaks |
| Budgets | tick 1M, entry 20M, depth 256 | tick 2M (1M until 2026-12-22), setup 10M, depth 256 | A |
| Migration | experience (no const skip; struct arrays compared by type string only) | + skip `is_const`; struct fingerprint through fixed arrays; `reset` records at the `global` keyword | A (5.1 section 8, incl. `swap_struct_array`) |
| Trap location | not in experience; runtime patch | trap-location hunks only (2.17) | A (thin_interp cases, 5.1 section 10) |
| Audio record | experience 6 ints `[f0,f1,ms,wave,vol,0]` | 5 ints `[wave,f0,f1,ms,vol]` | A + B |
| ABI | experience JSON + malloc; runtime TSV | runtime-style TSV, core-owned buffers, `ec_tick(buttons)`, `ec_reset`, carts | A (node ABI test) + B |
| Carts delivery | experience `carts.js`; runtime embed | CMake byte-array embed, `ec_cart_*` | A (5.1 section 2) |
| GC / string libs | experience links ext_gc + ext_string | not linked; `string_alloc_fn = nullptr` | A (lambda fixture, sandbox fixture) |
| Missing `@on_tick` | runtime: error | warn + IDLE | A |
| Declined `@entry` | runtime rule (`load` record) | kept; the record is kind `warn` (non-blocking, not a compile error in the editor) | A (5.1 section 10) |
| Coroutines | compile, then trap at run time (`__ember_coro_yield` not bound) | rejected at load (`load` record) | A (5.1 section 11) |
| HELLO sprite | defined in `@entry` only | `load_sprites()` from `@entry` and `@on_reload` | C |
| Duplicate annotations | experience 0:0 | at the second function's loc | A |
| HUD | zero-padded `HI 000000` | `BEST <n>`, plain numbers | C, integration (1.3) |
| Link flags | runtime `build_web.sh` (Chromium-verified) | same + new exports | A, integration |
| Measured numbers | 276,548 peak, 48,157 avg, `d16e3249` @3000 | **measure at integration** | integration (record here) |

Integration results: (to be filled in at wave 2: peak units, average units, us/tick native/node/browser,
golden checksums, artifact URL, CSP probe result.)

---

## 9. Pre-decided contingencies (browser-only unknowns)

1. **Artifact CSP blocks wasm** (integration probe FAIL on instantiate): the shipped `ember_console_js.js` is
   loaded automatically; if the probe also shows scripts from the artifact's own files failing, publish
   nothing and give the user the static-page instructions (`python3 -m http.server 8765 -d web/console`).
2. **Legacy wasm EH not validated** in the probe browser: same automatic fallback; note it in the status line.
3. **Unbounded recursion overflows the browser's native stack before depth 256** (RangeError in 5.5 step 4
   with a recursion fixture): the reboot path recovers; then lower the default depth to 128 with
   `ec_set_limits(0, 0, 128)` from `app.js` at boot and record it here.
4. **Highlighting slower than 4 ms per keystroke** on the full cart: switch to changed-range re-highlighting
   (4.B.8) before integration.

---

## 10. Changes after review

A feasibility review of this spec reported 2 major and 12 minor problems. Each fix below was checked against
the code or by running the plan's pipeline (the critic harness and `build/ember_cli`, arm64).

| # | Severity | Problem | Fix (where) |
|---|---|---|---|
| 1 | major | Migration compared fixed arrays of structs (`hz: Haz[8]`, `pt: Part[16]`) by type string and size only, so a same-size field reorder copied old bytes into the new layout | peel fixed-array levels and compare `struct_layout_fingerprint` of the innermost element type; `plain()` peels the same way (2.13); new `swap_struct_array` fixture with its own struct `Q`, so only `qs` resets (the review's version reused `P`, which would also reset `p`) (5.1 s8); docs and 5.5 step 3 updated. `fp_struct` (`src/sema.cpp`) mixes field names and offsets in order, so the reorder is detected |
| 2 | major | C edited the cart files that A embeds and tests during the whole parallel phase | C edits a private `C_WORK` copy and publishes only green carts by atomic `mv` (3, 4.C.1, 4.C.4, 4.C.6 split into pre- and post-publish); A's tests gate on frozen prototype copies while `golden.txt` is absent and report live carts as `LIVE (info)` (2.21, 5.1, 5.3); `--write-golden` forces live mode; A never creates the golden in the repo (4.A.5); triage rules (4.A.5); integration writes the golden before any test and deletes the frozen copies (section 6) |
| 3 | minor | A could not hand B an early module: missing sources break CMake generate, ctest ran before `cp`, `web/console/` might not exist | stub sources before the first configure (4.A.1); the build script creates `web/console/`, copies the module before testing, adds `--no-test`, and still exits non-zero on test failure (4.A.3); 3.A allows the `mkdir` |
| 4 | minor | `GlobalDecl.loc` is the terminating `;` (on the `];` line for multi-line initializers); `FuncDecl.loc` is the body's `{` | `reset` records point at the `global` keyword, found by a backward scan with a `g.loc` fallback (2.13); function-level record locations documented (2.14); fixtures assert line and column (5.1 s8) |
| 5 | minor | The declined-`@entry` record was kind `load`, which the editor shows as a compile error | kind `warn`; record routing pinned (2.12, 2.14, 4.B.8, 4.B.9, 5.1 s10) |
| 6 | minor | Two hint rows never fired | the core's `@on_reload` message now matches sema's `@<ann> function '<name>' cannot be called by the host: <why>` (2.14); the `untyped` enum row is deleted (an untyped enum compiles), with a coroutine hint row added (4.B.8); the docs' enum tip is corrected (4.C.5) |
| 7 | minor | Shader at `mediump` derived game pixels from the varying; fp16 phone GPUs misround | `highp` when available; game-pixel position from `gl_FragCoord` and a new `u_h` uniform; `v` kept for the vignette only (4.B.5) |
| 8 | minor | Audio unlock only on the first `pointerdown`/`keydown`, which is not user activation for touch | unlock on `pointerdown`, `pointerup`, `touchend`, `click` and `keydown` until running (4.B.1, 4.B.12); phone check in 5.5 step 6 |
| 9 | minor | Catch-up loop could run 4 near-budget ticks per frame (120 to 400 ms); "traps in about 5 ms" understated | stop catching up after 8 ms (4.B.7); measured 15 to 30 ms (wasm EH) and about 100 ms (wasm2js) recorded (1.4, risk 6) |
| 10 | minor | `data-theme` overrides were not required to restate the full token set | four pinned colour blocks, each with the complete token set plus the nine `--hl-*` tokens; the remaining hard-coded shell colours become tokens (4.B.1, 4.B.4, 4.B.8); cross-theme checks (4.B.13, 5.5 step 1) |
| 11 | minor | The game contract allowed an OVER-to-TITLE timeout, the idle-death invariant ignored pause, and HELLO's sprite never hot-updated | OVER stays OVER; the invariant applies while unpaused; HELLO gets `load_sprites()` called from `@entry` and `@on_reload` (2.18, 4.C.3, 4.C.6) |
| 12 | minor | A `yield` function called from `@on_tick` compiled and then trapped with an internal-sounding message | the core rejects every `is_coroutine` function after sema as a `load` record (2.14); `err_yield` fixture (5.1 s11) |
| 13 | minor | Exactness gaps: fixtures without initializers, `ec_src_buffer(0)` possibly null, `xmlns` failing the URL grep, `rectt(` giving a parse error | fixtures have initializers (5.1 s8); `ec_src_buffer` is never null for `0..262144` (2.15); inline SVG has no `xmlns` and the grep filters only the font URL (4.B.1, 4.B.4, 4.B.13); the play-test types `rectt(0, 0, 4, 4);` (5.5 step 3) |
| 14 | minor | Unrecorded process risks: artifact file review of the large modules; no browser for B | risks 19 and 20 (section 7); section 6 step 6 tells the user; 4.B.13 defers browser items when no browser is available |

Also fixed while revising (not in the review):

- The ASCII checks used `LC_ALL=C grep '[^[:print:][:space:]]'`. In the agents' shells `grep` is ugrep, which
  is UTF-8 aware and printed 0 on this spec (which contains `·` and `×`), so the check passed vacuously. Both
  the build script (4.A.3) and B's done-when (4.B.13) now use `LC_ALL=C tr -d '\11\12\15\40-\176' | wc -c`.
  It was checked: 0 on an ASCII file, non-zero on `·`, DEL and control bytes. The other pinned greps give the
  same results in ugrep and `/usr/bin/grep`.
- The 4.B.1 token rule is "every colour that differs between themes is a token". Theme-independent literals
  (palette hex values, black or white with alpha) stay allowed, so the rule does not contradict the literal
  colours pinned in 4.B.4, 4.B.5, 4.B.8 and 4.B.9.
- The pinned migration fixtures (5.1 section 8) were compiled with the critic harness: all four compile, and
  `qs`'s `GlobalDecl.loc` is 10:2 while its `global` keyword is on line 7.
- The rewritten `tools/build_console_web.sh` was dry-run with stub `cmake`/`emcmake`/`ctest`. It copies the
  module before testing, still exits with ctest's code when the tests fail, rejects a non-ASCII module, and
  exits 2 on an unknown flag.


### 10.2 Integration review (2026-12-07)

An Opus review of the integrated change looked through three lenses: sandbox, CI portability and the page.
It reported 23 findings. 19 were confirmed and 4 refuted:
- MinGW stack depth;
- static-analysis scope;
- the 200 ms timing check;
- CRLF units.

The owners fixed them, and integration then pinned these decisions (edited in place above):

- 2.12: no doubled trap reason.
- 2.13:
  - an old `const` counts as added;
  - at most 32 `reset` records;
  - linear-time keyword lookup.
- 2.14: the `reset` row now states the cap.
- 4.A.3: the Homebrew defaults are conditional.
- 1.4, 4.B.7 and risk 6: the wasm2js figure is corrected to about 400 ms per tick budget. The budgets stay the
  same on both builds, so a cart behaves the same on either.
- 4.B.3: phones get the full-width console at any height. Superseded: phones are a single screen without page scroll
  (the phone shell), and the shell is fitted to the height; in portrait it hugs the top above the bar when the
  centred one would leave SELECT too little room (user pick, 2026-12-10), and on taller phones eases down from the
  top with the spare height (user answer, 2026-12-10).
- 4.B.8: the block-edit undo trade-off is accepted, and highlighting is coalesced per frame.
- 4.B.9 and 4.B.10:
  - the `STOPPED` chip;
  - the keymap info button (user request);
  - the `and <n> more` resets text;
  - the hung-compile guard.
- **Sema:** the root cause of the compile-time freeze is fixed in `src/sema.cpp`, not only by the console's
  pre-sema size guard. `type_contains_callable` used to expand struct trees exponentially. It is now one
  linear pass per `Checker`: seed every struct that has a field whose element-stripped type is a fn handle
  or lambda, then propagate over reversed struct-field edges. A query is a strip plus a set lookup, so the
  answer does not depend on query order. The struct table is constant for a whole `sema()` call, and the
  set lives and dies with the `Checker`.

  Behaviour change: any type from which no callable is reachable now answers false. That covers
  self-referential structs (through slices) and acyclic chains deeper than the old depth-64 cut-off, which
  used to answer true as an artifact of the cut-off. Zero-initialising such a value is safe. Pinned in
  `tests/sema_fix_test.cpp`.
- **Hot-swap migration** is linear too (round 3): `plain()` and the layout comparison are memoized per
  struct name for the whole `migrate()` call (2.13). A 3700-global swap went from 15.7 s to 0.05 s native.
- **CI:** a job runs the node ABI gate on the committed `web/console` modules, so broken modules fail CI, not
  only a manual Pages deploy. A module that is stale against its sources is caught by the build-input stamp of
  10.3.

### 10.3 Final review (2026-12-08)

A final adversarial review of the whole change (Opus finders, two skeptics per finding) confirmed 9 findings.
Sonnet fixed them and Opus rechecked each owner; a second short round closed the rechecks' minor leftovers.

| # | Severity | Problem | Fix | Where |
|---|---|---|---|---|
| 0 | major | Top-level globals were compared with `to_string()`, which prints only a typed enum's or struct's name, and the fingerprint ran only when the new side was a struct: a same-name struct to enum swap, or an enum backing change, copied old bytes | lockstep peel; the leaves must agree on `prim`, `enum_name` and `struct_name`; fingerprint when either side is a struct; four headless fixtures | 2.13 |
| 1 | minor | A typed-enum fixed array (`E[2]`) is unusable in sema (pre-existing, shared front end) | documented only (guide "Enums" tip; backlog B-F8) | guide |
| 2 | major | Restore stuck draft silently replaced the current draft and dropped unsaved keystrokes | backup key `prev:<cart>` and the restore rules | 4.B.9 |
| 3 | minor | A double-click defeated Discard's two-click confirm | 500 ms confirm guard, 4 s disarm | 4.B.9 |
| 4 | minor | Revert after Restore removed the stuck copy and logged a false "compiled" line | Revert clears the pending state first | 4.B.9 |
| 5 | minor | A cross-cart Restore switched carts without saving the current cart's edits | links switch carts like the cart picker | 4.B.9 |
| 6 | minor | The two-column keymap card covered only part of the short-landscape band | `(min-width:600px) and (max-width:979px) and (max-height:699px)` | 4.B.9 |
| 7 | minor | A CRLF checkout (Git for Windows default) broke the golden parser and the carts' embed check | `.gitattributes` `eol=lf` for carts, fixtures, golden, the stamp and `tools/*.sh`; the parser splits on `\r?\n` | 4.A.3 |
| 8 | major | A module stale against `console/core` or `src/` passed CI and would deploy | **build-input stamp**: `tools/console_inputs_hash.sh <repo> <mode>` hashes (via `git hash-object --path`, so CRLF and LF checkouts agree) every `src/*.cpp` except `src/import.cpp`, `extensions/math/*.cpp`, the headers under `src`, `extensions`, `thirdparty/ed25519` and `console/core`, `console/core/*.cpp`, the carts, `CMakeLists.txt`, `console/embed_carts.cmake`, both tool scripts and the build mode. `tools/build_console_web.sh` writes `console/web_module_inputs.txt` (`<module> <inputs-hash> <module-blob-id>`, outside `web/console` so Pages never serves it); `tools/check_console_web.sh` fails on a missing, malformed or mismatched stamp, a module whose bytes differ from the recorded blob, or a hash it cannot compute (fail closed). An untracked input also makes the stamp unreproducible in CI, and the message says so | 4.A.3, 6 |

Rejected or deferred from the leftover rechecks (all minor, accepted): an edit to restored stuck text made within
the 450 ms debounce before a link click is saved without compiling (it compiles at the next boot; the guard then
catches it again if it hangs); discarding the stuck copy while its text is in the editor forgets that the text
hangs (same recovery); GNU coreutils portability of the hash script is reasoned and cross-checked with an
independent Python hash, not run on Linux.

### 10.4 Save files (user report, 2026-12-08)

- The cause: per-origin storage across ports and preview addresses (likely; confirmed by opening the old address). A
  HOMEFIRE save-version bump was ruled out (`HF_VERSION` was added once, at version 1), and nothing in the page deletes
  a saves key.
- The fix is the Saves panel, 4.B.14: export and import of a versioned save file, per-cart choice, Put back previous
  saves, Clear, a text path, the stale-tab guard, and `navigator.storage.persist()` from a click.

---

## 11. Later (user requests, 2026-12-07; not part of this build)

- **Advanced web IDE features.** To be scoped in its own plan. Candidates:
  - several files or tabs per cart;
  - find and replace;
  - autocomplete and hover docs for the console natives;
  - go-to-definition;
  - a sprite and palette editor;
  - a frame-step debugger with a watch view of globals;
  - cart export, import and share links. Save files are done (4.B.14). Next: code drafts in the save file (an optional
    `drafts` field: additive, still format 1, with its own size cap and the 4.B.9 backup rules); a HOMEFIRE
    save-more-often change (cart only; `flush_save` writes only changed words).
- **MCP integration.** An MCP server lets an LLM drive game generation. Its tools:
  - load and compile a cart;
  - read diagnostics;
  - run N ticks with scripted input (2.20);
  - grab frames;
  - hot-swap.

  The server also exposes a compact quick-reference resource. It covers the EMBER language subset the console
  accepts and the console environment: the natives (2.5), palette (2.2), input bits (2.4), limits (2.12) and
  lifecycle (2.13). `console_run` (2.19) and the C ABI (2.15) are the natural backends.

## State of the boxes (checked 2026-12-26)

28 boxes of this plan are done, although they were never ticked: Console core, web page and first carts since bb260d48; console_headless_test, console_abi_test, check_console_web.sh. Some boxes are overtaken (Homebrew paths; golden.txt now exists on purpose).
